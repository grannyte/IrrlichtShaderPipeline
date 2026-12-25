// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CD3D12PipelineLibrary.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_
#include "os.h"
#include "CD3D12Helpers.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			//! To be raised whenever SPSOKey, SD3D12PipelineLayout or fillD3D12PipelineDesc() change meaning: a
			//! saved key would otherwise name another pipeline.
			const u32 PipelineFormat = (9u << 16) | (u32)sizeof(SPSOKey);

			//! Private data of a root signature: the hash of its serialized form.
			const GUID RootSignatureHashGuid =
				{ 0x5d1c0b7e, 0x2f0a, 0x4a35, { 0x9b, 0x61, 0x0c, 0x4e, 0x7a, 0x93, 0x18, 0xd2 } };

			u64 hashBlob(ID3DBlob* blob)
			{
				return blob ? hashPipelineBytes(blob->GetBufferPointer(), blob->GetBufferSize()) : 0;
			}

			//! Copies descriptions along with the names they point to.
			template <class T, class N>
			void copyNamed(const T* from, UINT count, std::vector<N>& to)
			{
				for (UINT i = 0; i < count; ++i)
				{
					N named = { from[i].SemanticName ? from[i].SemanticName : "", from[i] };
					named.Desc.SemanticName = nullptr;
					to.push_back(named);
				}
			}

			//! The descriptions again; they point into `from`. A stream output gap has no name.
			template <class T, class N>
			std::vector<T> getDescs(const std::vector<N>& from)
			{
				std::vector<T> to;
				for (const N& named : from)
				{
					to.push_back(named.Desc);
					to.back().SemanticName = named.SemanticName.empty() ? nullptr : named.SemanticName.c_str();
				}
				return to;
			}

			template <class N>
			void writeNamed(CPipelineWriter& out, const std::vector<N>& all)
			{
				out.put((u32)all.size());
				for (const N& named : all)
				{
					out.putText(named.SemanticName);
					out.put(named.Desc);
				}
			}

			template <class N>
			bool readNamed(CPipelineReader& in, std::vector<N>& all)
			{
				u32 count = 0;
				if (!in.take(count))
					return false;
				for (; count; --count)
				{
					N named;
					if (!in.takeText(named.SemanticName) || !in.take(named.Desc))
						return false;
					named.Desc.SemanticName = nullptr;
					all.push_back(named);
				}
				return true;
			}
			u64 hashStreamOutput(const SD3D12PipelineInputs& inputs)
			{
				if (!inputs.SOEntryCount)
					return 0;
				u64 h = hashPipelineBytes(inputs.SOStrides, inputs.SOStrideCount * sizeof(UINT));
				for (UINT i = 0; i < inputs.SOEntryCount; ++i)
				{
					const D3D12_SO_DECLARATION_ENTRY& e = inputs.SOEntries[i];
					const u32 fields[5] = { e.Stream, e.SemanticIndex, e.StartComponent, e.ComponentCount, e.OutputSlot };
					h = hashPipelineBytes(fields, sizeof(fields), h);
					if (e.SemanticName)
						h = hashPipelineBytes(e.SemanticName, strlen(e.SemanticName), h);
				}
				return h ^ (inputs.DisableRasterization ? 1 : 0);
			}

			std::wstring getPipelineName(const SPSOKey& key)
			{
				wchar_t name[24];
				swprintf(name, 24, L"%016llx", (unsigned long long)key.computeHash());
				return name;
			}

			//! One entry of a pipeline stream.
			template <D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Kind, class T>
			struct alignas(void*) SStreamEntry
			{
				D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Type = Kind;
				T Value = {};
			};

			//! A pipeline as a stream, the only description with the depth bounds test, several views and mesh shaders.
			//! This is what both kinds of pipeline have.
			struct SPipelineStream
			{
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, ID3D12RootSignature*> RootSignature;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE> PS;
				//! A library does not find a mesh shader pipeline again without it.
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY, D3D12_PRIMITIVE_TOPOLOGY_TYPE> Topology;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND, D3D12_BLEND_DESC> Blend;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK, UINT> SampleMask;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER, D3D12_RASTERIZER_DESC> Rasterizer;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1, D3D12_DEPTH_STENCIL_DESC1> DepthStencil;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY> Targets;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, DXGI_FORMAT> DepthFormat;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, DXGI_SAMPLE_DESC> Samples;

				SPipelineStream(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const SPSOKey& key)
				{
					RootSignature.Value = desc.pRootSignature;
					PS.Value = desc.PS;
					Topology.Value = desc.PrimitiveTopologyType;
					Blend.Value = desc.BlendState;
					SampleMask.Value = desc.SampleMask;
					Rasterizer.Value = desc.RasterizerState;
					const D3D12_DEPTH_STENCIL_DESC& depth = desc.DepthStencilState;
					DepthStencil.Value = { depth.DepthEnable, depth.DepthWriteMask, depth.DepthFunc, depth.StencilEnable,
						depth.StencilReadMask, depth.StencilWriteMask, depth.FrontFace, depth.BackFace, key.DepthBounds };
					memcpy(Targets.Value.RTFormats, desc.RTVFormats, sizeof(desc.RTVFormats));
					Targets.Value.NumRenderTargets = desc.NumRenderTargets;
					DepthFormat.Value = desc.DSVFormat;
					Samples.Value = desc.SampleDesc;
				}
			};

			struct SVertexPipelineStream : SPipelineStream
			{
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, D3D12_SHADER_BYTECODE> VS;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DS, D3D12_SHADER_BYTECODE> DS;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_HS, D3D12_SHADER_BYTECODE> HS;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_GS, D3D12_SHADER_BYTECODE> GS;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_STREAM_OUTPUT, D3D12_STREAM_OUTPUT_DESC> StreamOutput;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT, D3D12_INPUT_LAYOUT_DESC> InputLayout;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_IB_STRIP_CUT_VALUE, D3D12_INDEX_BUFFER_STRIP_CUT_VALUE> StripCut;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VIEW_INSTANCING, D3D12_VIEW_INSTANCING_DESC> Views;

				SVertexPipelineStream(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const SPSOKey& key)
					: SPipelineStream(desc, key)
				{
					VS.Value = desc.VS;
					DS.Value = desc.DS;
					HS.Value = desc.HS;
					GS.Value = desc.GS;
					StreamOutput.Value = desc.StreamOutput;
					InputLayout.Value = desc.InputLayout;
					StripCut.Value = desc.IBStripCutValue;
					static const D3D12_VIEW_INSTANCE_LOCATION slices[D3D12_MAX_VIEW_INSTANCE_COUNT] = { { 0, 0 }, { 0, 1 }, { 0, 2 }, { 0, 3 } };
					if (key.ViewCount)
						Views.Value = { key.ViewCount, slices, D3D12_VIEW_INSTANCING_FLAG_ENABLE_VIEW_INSTANCE_MASKING };
				}
			};

			struct SMeshPipelineStream : SPipelineStream
			{
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS, D3D12_SHADER_BYTECODE> AS;
				SStreamEntry<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS, D3D12_SHADER_BYTECODE> MS;

				SMeshPipelineStream(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const SPSOKey& key)
					: SPipelineStream(desc, key)
				{
					AS.Value = desc.HS;
					MS.Value = desc.VS;
				}
			};

			//! Calls `use` with the stream for `key`.
			template <class T>
			HRESULT withStream(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const SPSOKey& key, const T& use)
			{
				if (key.Mesh)
				{
					SMeshPipelineStream stream(desc, key);
					return use(D3D12_PIPELINE_STATE_STREAM_DESC{ sizeof(stream), &stream });
				}
				SVertexPipelineStream stream(desc, key);
				return use(D3D12_PIPELINE_STATE_STREAM_DESC{ sizeof(stream), &stream });
			}

			HRESULT createGraphics(ID3D12Device2* device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const SPSOKey& key,
				ComPtr<ID3D12PipelineState>& out)
			{
				if (!key.needsStream())
					return device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&out));
				return withStream(desc, key, [&](const D3D12_PIPELINE_STATE_STREAM_DESC& stream)
				{
					return device->CreatePipelineState(&stream, IID_PPV_ARGS(&out));
				});
			}

			HRESULT loadGraphics(ID3D12PipelineLibrary* library, const wchar_t* name,
				const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const SPSOKey& key, ComPtr<ID3D12PipelineState>& out)
			{
				if (!key.needsStream())
					return library->LoadGraphicsPipeline(name, &desc, IID_PPV_ARGS(&out));
				ComPtr<ID3D12PipelineLibrary1> library1;
				const HRESULT hr = library->QueryInterface(IID_PPV_ARGS(&library1));
				if (FAILED(hr))
					return hr;
				return withStream(desc, key, [&](const D3D12_PIPELINE_STATE_STREAM_DESC& stream)
				{
					return library1->LoadPipeline(name, &stream, IID_PPV_ARGS(&out));
				});
			}


		}

		void SD3D12PipelineLayout::write(CPipelineWriter& out) const
		{
			writeNamed(out, Inputs);
			writeNamed(out, Outputs);
			out.putAll(OutputStrides);
			out.put(DisableRasterization);
		}

		bool SD3D12PipelineLayout::read(CPipelineReader& in)
		{
			return readNamed(in, Inputs) && readNamed(in, Outputs) && in.takeAll(OutputStrides) &&
				in.take(DisableRasterization);
		}

		void CD3D12PipelineLibrary::identify(ID3D12RootSignature* rootSignature, ID3DBlob* serialized)
		{
			if (!rootSignature || !serialized)
				return;
			const u64 hash = hashBlob(serialized);
			rootSignature->SetPrivateData(RootSignatureHashGuid, sizeof(hash), &hash);
		}

		bool CD3D12PipelineLibrary::isKnown(ID3D12RootSignature* rootSignature, u64& outHash)
		{
			UINT size = sizeof(outHash);
			return rootSignature && SUCCEEDED(rootSignature->GetPrivateData(RootSignatureHashGuid, &size, &outHash)) &&
				size == sizeof(outHash);
		}

		void CD3D12PipelineLibrary::setShaders(SPSOKey& key, const SShaders& shaders, u64 rootSignatureHash)
		{
			key.VSHash = (size_t)hashBlob(shaders.VS.Get());
			key.PSHash = (size_t)hashBlob(shaders.PS.Get());
			key.GSHash = (size_t)hashBlob(shaders.GS.Get());
			key.HSHash = (size_t)hashBlob(shaders.HS.Get());
			key.DSHash = (size_t)hashBlob(shaders.DS.Get());
			key.RootSignatureHash = (size_t)rootSignatureHash;
		}

		ComPtr<ID3D12PipelineLibrary> CD3D12PipelineLibrary::createLibrary(const std::vector<u8>& content, HRESULT& result) const
		{
			ComPtr<ID3D12PipelineLibrary> library;
			ComPtr<ID3D12Device1> device1;
			result = Device->QueryInterface(IID_PPV_ARGS(&device1));
			if (SUCCEEDED(result))
				result = device1->CreatePipelineLibrary(content.empty() ? nullptr : content.data(), content.size(), IID_PPV_ARGS(&library));
			return FAILED(result) ? ComPtr<ID3D12PipelineLibrary>() : library;
		}

		void CD3D12PipelineLibrary::init(ID3D12Device2* device, const DXGI_ADAPTER_DESC1& adapter,
			const io::path& directory)
		{
			Device = device;
			LibraryBlob = open(directory, "d3d12", adapter.VendorId, adapter.DeviceId, PipelineFormat);
			if (!isSaving())
				return;

			D3D12_FEATURE_DATA_SHADER_CACHE support = {};
			if (FAILED(Device->CheckFeatureSupport(D3D12_FEATURE_SHADER_CACHE, &support, sizeof(support))) ||
				!(support.SupportFlags & D3D12_SHADER_CACHE_SUPPORT_LIBRARY))
			{
				os::Printer::log("CD3D12PipelineLibrary: not supported by this adapter, pipelines are not saved",
					ELL_WARNING);
				disableSaving();
				return;
			}

			HRESULT result = S_OK;
			if (!LibraryBlob.empty())
				Library = createLibrary(LibraryBlob, result);
			if (Library)
				return;
			// An updated driver or another adapter refuses the blob: the recipes stay good, everything is
			// compiled again and saved in a new library.
			if (FAILED(result))
			{
				c8 text[32];
				snprintf(text, sizeof(text), "0x%08lx", (unsigned long)result);
				os::Printer::log("CD3D12PipelineLibrary: the saved pipelines are compiled again, the library is refused",
					text, ELL_INFORMATION);
			}
			forgetSaved();
			LibraryBlob.clear();
			Library = createLibrary(LibraryBlob, result);
		}

		bool CD3D12PipelineLibrary::writeNative(CPipelineWriter& out, bool last, bool expired)
		{
			std::lock_guard<std::shared_mutex> lock(LibraryMutex);
			// Nothing can be taken out of a library: a new one gets what this run has at hand, and
			// what it has not is compiled again when it is next needed.
			HRESULT result = S_OK;
			if (last && expired)
			{
				const ComPtr<ID3D12PipelineLibrary> fresh = createLibrary(std::vector<u8>(), result);
				if (fresh)
				{
					forgetSaved();
					forEach([&](const SPSOKey& key, const ComPtr<ID3D12PipelineState>& pso, bool& saved, bool kept)
					{
						saved = kept && SUCCEEDED(fresh->StorePipeline(getPipelineName(key).c_str(), pso.Get()));
					});
					Library = fresh;
				}
			}
			if (!Library)
				return true; // the recipes alone
			const SIZE_T size = Library->GetSerializedSize();
			out.Content.resize(size);
			result = Library->Serialize(out.Content.data(), size);
			if (FAILED(result))
				logD3D12Failure("CD3D12PipelineLibrary: Serialize", result, Device.Get());
			return SUCCEEDED(result);
		}

		void CD3D12PipelineLibrary::shutdown()
		{
			close("CD3D12PipelineLibrary: pipelines");
			clear();
			Library.Reset(); // before the memory it reads
			LibraryBlob.clear();
			Device.Reset();
		}

		CD3D12PipelineLibrary::Creator CD3D12PipelineLibrary::getCreator(const SShaders& shaders)
		{
			return [this, shaders](const SPSOKey& key, const SD3D12PipelineLayout& layout, SPipelineOrigin& origin)
			{
				return create(key, layout, shaders, origin);
			};
		}

		ComPtr<ID3D12PipelineState> CD3D12PipelineLibrary::create(const SPSOKey& key, const SD3D12PipelineLayout& layout,
			const SShaders& shaders, SPipelineOrigin& origin)
		{
			ComPtr<ID3D12PipelineState> pso;
			const std::wstring name = getPipelineName(key);
			const bool compute = isCompute(key);
			D3D12_COMPUTE_PIPELINE_STATE_DESC computeDesc = {};
			D3D12_GRAPHICS_PIPELINE_STATE_DESC graphicsDesc = {};
			const std::vector<D3D12_INPUT_ELEMENT_DESC> inputElements = getDescs<D3D12_INPUT_ELEMENT_DESC>(layout.Inputs);
			const std::vector<D3D12_SO_DECLARATION_ENTRY> outputs = getDescs<D3D12_SO_DECLARATION_ENTRY>(layout.Outputs);
			if (compute)
			{
				computeDesc.pRootSignature = shaders.RootSignature.Get();
				computeDesc.CS = { shaders.VS->GetBufferPointer(), shaders.VS->GetBufferSize() };
			}
			else
			{
				SD3D12PipelineInputs inputs;
				inputs.RootSignature = shaders.RootSignature.Get();
				inputs.VS = shaders.VS.Get();
				inputs.PS = shaders.PS.Get();
				inputs.GS = shaders.GS.Get();
				inputs.HS = shaders.HS.Get();
				inputs.DS = shaders.DS.Get();
				inputs.InputElements = inputElements.data();
				inputs.InputElementCount = (UINT)inputElements.size();
				inputs.SOEntries = outputs.data();
				inputs.SOEntryCount = (UINT)outputs.size();
				inputs.SOStrides = layout.OutputStrides.data();
				inputs.SOStrideCount = (UINT)layout.OutputStrides.size();
				inputs.DisableRasterization = layout.DisableRasterization;
				fillD3D12PipelineDesc(graphicsDesc, key, inputs);
			}

			const bool mismatch = origin.Saved && Library;
			if (mismatch)
			{
				std::shared_lock<std::shared_mutex> lock(LibraryMutex);
				const HRESULT hr = compute ?
					Library->LoadComputePipeline(name.c_str(), &computeDesc, IID_PPV_ARGS(&pso)) :
					loadGraphics(Library.Get(), name.c_str(), graphicsDesc, key, pso);
				if (SUCCEEDED(hr))
				{
					origin.Loaded = true;
					return pso;
				}
				logD3D12Failure("CD3D12PipelineLibrary: a saved pipeline does not match, compiling it", hr, Device.Get());
				pso.Reset();
			}

			const HRESULT hr = compute ? Device->CreateComputePipelineState(&computeDesc, IID_PPV_ARGS(&pso)) :
				createGraphics(Device.Get(), graphicsDesc, key, pso);
			if (FAILED(hr))
			{
				logD3D12Failure(compute ? "CD3D12PipelineLibrary: CreateComputePipelineState" :
					"CD3D12PipelineLibrary: CreateGraphicsPipelineState", hr, Device.Get());
				return ComPtr<ID3D12PipelineState>();
			}
			if (mismatch)
				setMismatch();
			else if (Library)
			{
				std::shared_lock<std::shared_mutex> lock(LibraryMutex);
				origin.Saved = SUCCEEDED(Library->StorePipeline(name.c_str(), pso.Get()));
			}
			return pso;
		}

		ComPtr<ID3D12PipelineState> CD3D12PipelineLibrary::getGraphics(const SPSOKey& key,
			const SD3D12PipelineInputs& inputs)
		{
			u64 rootSignature = 0;
			if (!isKnown(inputs.RootSignature, rootSignature))
			{
				D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
				fillD3D12PipelineDesc(desc, key, inputs);
				ComPtr<ID3D12PipelineState> pso;
				const HRESULT hr = createGraphics(Device.Get(), desc, key, pso);
				if (FAILED(hr))
					logD3D12Failure("CD3D12PipelineLibrary: CreateGraphicsPipelineState", hr, Device.Get());
				return pso;
			}
			const SShaders shaders = { inputs.RootSignature, inputs.VS, inputs.PS, inputs.GS, inputs.HS, inputs.DS };
			SPSOKey content = key;
			setShaders(content, shaders, rootSignature);
			content.StreamOutputHash = (size_t)hashStreamOutput(inputs);
			SD3D12PipelineLayout layout;
			copyNamed(inputs.InputElements, inputs.InputElementCount, layout.Inputs);
			copyNamed(inputs.SOEntries, inputs.SOEntryCount, layout.Outputs);
			layout.OutputStrides.assign(inputs.SOStrides, inputs.SOStrides + inputs.SOStrideCount);
			layout.DisableRasterization = inputs.DisableRasterization;
			return obtain(content, layout, getCreator(shaders));
		}

		ComPtr<ID3D12PipelineState> CD3D12PipelineLibrary::getCompute(ID3D12RootSignature* rootSignature,
			ID3DBlob* computeShader)
		{
			u64 rootSignatureHash = 0;
			if (!computeShader || !isKnown(rootSignature, rootSignatureHash))
				return ComPtr<ID3D12PipelineState>();
			const SShaders shaders = { rootSignature, computeShader };
			SPSOKey key;
			key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED;
			setShaders(key, shaders, rootSignatureHash);
			return obtain(key, SD3D12PipelineLayout(), getCreator(shaders));
		}

		void CD3D12PipelineLibrary::prepareCompute(ID3D12RootSignature* rootSignature, ID3DBlob* computeShader)
		{
			u64 rootSignatureHash = 0;
			if (!isSaving() || !computeShader || !isKnown(rootSignature, rootSignatureHash))
				return;
			const SShaders shaders = { rootSignature, computeShader };
			SPSOKey key;
			key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED;
			setShaders(key, shaders, rootSignatureHash);
			prepare(key, SD3D12PipelineLayout(), getCreator(shaders));
		}

		void CD3D12PipelineLibrary::prepareGraphics(ID3D12RootSignature* rootSignature, ID3DBlob* vertexShader,
			ID3DBlob* pixelShader, ID3DBlob* geometryShader, ID3DBlob* hullShader, ID3DBlob* domainShader)
		{
			u64 rootSignatureHash = 0;
			if (!isSaving() || !vertexShader || !isKnown(rootSignature, rootSignatureHash))
				return;
			const SShaders shaders = { rootSignature, vertexShader, pixelShader, geometryShader, hullShader, domainShader };
			SPSOKey key;
			setShaders(key, shaders, rootSignatureHash);
			prepare(key.getShadersHash(), getCreator(shaders));
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
