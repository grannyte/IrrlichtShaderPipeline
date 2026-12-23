// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CD3D12PipelineLibrary.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_
#include "os.h"
#include "CD3D12Helpers.h"
#include <d3dcompiler.h>

namespace irr
{
	namespace video
	{
		namespace
		{
			//! To be raised whenever SPSOKey or fillD3D12PipelineDesc() change meaning: a saved key
			//! would otherwise name another pipeline.
			const u32 PipelineFormat = (8u << 16) | (u32)sizeof(SPSOKey);

			//! A pipeline no run asked for in this many is forgotten.
			const u32 MaxAge = 20;

			//! Private data of a root signature: the hash of its serialized form.
			const GUID RootSignatureHashGuid =
				{ 0x5d1c0b7e, 0x2f0a, 0x4a35, { 0x9b, 0x61, 0x0c, 0x4e, 0x7a, 0x93, 0x18, 0xd2 } };

			u64 hashBlob(ID3DBlob* blob)
			{
				return blob ? hashPipelineBytes(blob->GetBufferPointer(), blob->GetBufferSize()) : 0;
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

			template <class T>
			void put(std::vector<u8>& out, const T& value)
			{
				const u8* bytes = reinterpret_cast<const u8*>(&value);
				out.insert(out.end(), bytes, bytes + sizeof(T));
			}

			template <class T>
			bool take(const std::vector<u8>& in, size_t& offset, T& value)
			{
				if (in.size() - offset < sizeof(T))
					return false;
				memcpy(&value, in.data() + offset, sizeof(T));
				offset += sizeof(T);
				return true;
			}
		}

		ComPtr<ID3DBlob> CD3D12PipelineLibrary::getSavedForm(ID3DBlob* shader) const
		{
			ComPtr<ID3DBlob> stripped;
			if (File.isEnabled() && shader && SUCCEEDED(D3DStripShader(shader->GetBufferPointer(), shader->GetBufferSize(),
				D3DCOMPILER_STRIP_DEBUG_INFO, &stripped)) && stripped)
				return stripped;
			return shader;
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

		void CD3D12PipelineLibrary::init(ID3D12Device2* device, const DXGI_ADAPTER_DESC1& adapter,
			const io::path& directory)
		{
			Device = device;
			Stop = false;
			File.init(directory, "d3d12", adapter.VendorId, adapter.DeviceId, PipelineFormat);
			if (!File.isEnabled())
				return;

			D3D12_FEATURE_DATA_SHADER_CACHE support = {};
			if (FAILED(Device->CheckFeatureSupport(D3D12_FEATURE_SHADER_CACHE, &support, sizeof(support))) ||
				!(support.SupportFlags & D3D12_SHADER_CACHE_SUPPORT_LIBRARY))
			{
				os::Printer::log("CD3D12PipelineLibrary: not supported by this adapter, pipelines are not saved",
					ELL_WARNING);
				File.init(io::path(), "", 0, 0, 0);
				return;
			}

			std::vector<u8> content;
			if (File.read(content))
				load(content);

			ComPtr<ID3D12Device1> device1;
			if (FAILED(Device->QueryInterface(IID_PPV_ARGS(&device1))))
				return;
			// An updated driver or another adapter refuses the blob: the recipes stay good, everything is
			// compiled again and saved in a new library.
			const HRESULT hr = LibraryBlob.empty() ? E_FAIL :
				device1->CreatePipelineLibrary(LibraryBlob.data(), LibraryBlob.size(), IID_PPV_ARGS(&Library));
			if (FAILED(hr))
			{
				if (!LibraryBlob.empty())
				{
					c8 text[32];
					snprintf(text, sizeof(text), "0x%08lx", (unsigned long)hr);
					os::Printer::log("CD3D12PipelineLibrary: the saved pipelines are compiled again, the library is refused",
						text, ELL_INFORMATION);
				}
				for (auto& entry : Entries)
					entry.second.Stored = false;
				LibraryBlob.clear();
				Library.Reset();
				if (FAILED(device1->CreatePipelineLibrary(nullptr, 0, IID_PPV_ARGS(&Library))))
					Library.Reset();
			}
		}

		void CD3D12PipelineLibrary::load(const std::vector<u8>& content)
		{
			size_t offset = 0;
			u64 librarySize = 0;
			u32 count = 0;
			if (!take(content, offset, librarySize) || librarySize > content.size() - offset)
				return;
			LibraryBlob.assign(content.begin() + offset, content.begin() + offset + (size_t)librarySize);
			offset += (size_t)librarySize;
			if (!take(content, offset, count))
				return;
			for (u32 i = 0; i < count; ++i)
			{
				SPSOKey key;
				SEntry entry;
				u8 stored = 0, elements = 0;
				if (!take(content, offset, key) || !take(content, offset, entry.Age) ||
					!take(content, offset, stored) || !take(content, offset, elements))
					return;
				entry.Stored = stored != 0;
				for (u8 e = 0; e < elements; ++e)
				{
					SInputElement element;
					u8 length = 0;
					if (!take(content, offset, length) || content.size() - offset < length)
						return;
					element.SemanticName.assign(reinterpret_cast<const char*>(content.data()) + offset, length);
					offset += length;
					if (!take(content, offset, element.Desc))
						return;
					element.Desc.SemanticName = nullptr;
					entry.Layout.push_back(element);
				}
				Entries.emplace(key, std::move(entry));
			}
			KnownFromFile = Entries.size();
		}

		void CD3D12PipelineLibrary::save()
		{
			ComPtr<ID3D12Device1> device1;
			if (!File.isEnabled() || !Library || FAILED(Device->QueryInterface(IID_PPV_ARGS(&device1))))
				return;

			for (auto& entry : Entries)
			{
				SEntry& e = entry.second;
				const u32 age = e.Used ? 0 : e.Age + 1;
				Changed = Changed || age != e.Age;
				e.Age = age;
				if (e.Age > MaxAge)
					Rebuild = true;
			}
			if (!Changed && !Rebuild)
				return;

			// Nothing can be taken out of a library: a new one gets what this run has at hand, and
			// what it has not is compiled again when it is next needed.
			if (Rebuild)
			{
				ComPtr<ID3D12PipelineLibrary> fresh;
				if (FAILED(device1->CreatePipelineLibrary(nullptr, 0, IID_PPV_ARGS(&fresh))))
					return;
				for (auto& entry : Entries)
				{
					SEntry& e = entry.second;
					e.Stored = e.PSO && e.Age <= MaxAge &&
						SUCCEEDED(fresh->StorePipeline(getPipelineName(entry.first).c_str(), e.PSO.Get()));
				}
				Library = fresh;
			}

			const SIZE_T size = Library->GetSerializedSize();
			std::vector<u8> out;
			put(out, (u64)size);
			const size_t start = out.size();
			out.resize(start + size);
			if (FAILED(Library->Serialize(out.data() + start, size)))
			{
				os::Printer::log("CD3D12PipelineLibrary: the pipelines could not be serialized", ELL_WARNING);
				return;
			}
			const size_t countAt = out.size();
			u32 count = 0;
			put(out, count);
			for (auto& entry : Entries)
			{
				const SEntry& e = entry.second;
				if (!e.Stored || e.Age > MaxAge || e.Layout.size() > 255)
					continue;
				put(out, entry.first);
				put(out, e.Age);
				put(out, (u8)e.Stored);
				put(out, (u8)e.Layout.size());
				for (const SInputElement& element : e.Layout)
				{
					const u8 length = (u8)(element.SemanticName.size() < 255 ? element.SemanticName.size() : 255);
					put(out, length);
					out.insert(out.end(), element.SemanticName.begin(), element.SemanticName.begin() + length);
					D3D12_INPUT_ELEMENT_DESC desc = element.Desc;
					desc.SemanticName = nullptr;
					put(out, desc);
				}
				++count;
			}
			memcpy(out.data() + countAt, &count, sizeof(count));
			if (!File.write(out.data(), out.size()))
				os::Printer::log("CD3D12PipelineLibrary: the pipeline cache file could not be written", ELL_WARNING);
		}

		void CD3D12PipelineLibrary::shutdown()
		{
			{
				std::lock_guard<std::mutex> lock(Mutex);
				Stop = true;
				Jobs.clear();
			}
			JobAdded.notify_all();
			for (std::thread& worker : Workers)
				worker.join();
			Workers.clear();
			if (!Device)
				return;
			if (File.isEnabled())
			{
				c8 text[96];
				snprintf(text, sizeof(text), "%u compiled, %u loaded, %u of them in the background",
					Statistics.Compiled, Statistics.Loaded, Statistics.Prepared);
				os::Printer::log("CD3D12PipelineLibrary: pipelines", text, ELL_INFORMATION);
			}
			save();
			Entries.clear();
			KnownFromFile = 0;
			Library.Reset(); // before the memory it reads
			LibraryBlob.clear();
			Device.Reset();
		}

		CD3D12PipelineLibrary::SStatistics CD3D12PipelineLibrary::getStatistics() const
		{
			std::lock_guard<std::mutex> lock(Mutex);
			return Statistics;
		}

		ComPtr<ID3D12PipelineState> CD3D12PipelineLibrary::create(const SPSOKey& key,
			const SD3D12PipelineInputs& inputs, bool& stored)
		{
			ComPtr<ID3D12PipelineState> pso;
			const std::wstring name = getPipelineName(key);
			const bool compute = isCompute(key);
			D3D12_COMPUTE_PIPELINE_STATE_DESC computeDesc = {};
			D3D12_GRAPHICS_PIPELINE_STATE_DESC graphicsDesc = {};
			if (compute)
			{
				computeDesc.pRootSignature = inputs.RootSignature;
				computeDesc.CS = { inputs.VS->GetBufferPointer(), inputs.VS->GetBufferSize() };
			}
			else
				fillD3D12PipelineDesc(graphicsDesc, key, inputs);

			if (stored && Library)
			{
				const HRESULT hr = compute ?
					Library->LoadComputePipeline(name.c_str(), &computeDesc, IID_PPV_ARGS(&pso)) :
					loadGraphics(Library.Get(), name.c_str(), graphicsDesc, key, pso);
				if (SUCCEEDED(hr))
				{
					std::lock_guard<std::mutex> lock(Mutex);
					++Statistics.Loaded;
					return pso;
				}
				logD3D12Failure("CD3D12PipelineLibrary: a saved pipeline does not match, compiling it", hr, Device.Get());
				pso.Reset();
			}

			const HRESULT hr = compute ?
				Device->CreateComputePipelineState(&computeDesc, IID_PPV_ARGS(&pso)) :
				createGraphics(Device.Get(), graphicsDesc, key, pso);
			if (FAILED(hr))
			{
				logD3D12Failure(compute ? "CD3D12PipelineLibrary: CreateComputePipelineState" :
					"CD3D12PipelineLibrary: CreateGraphicsPipelineState", hr, Device.Get());
				return ComPtr<ID3D12PipelineState>();
			}

			const bool mismatch = stored;
			if (Library && !stored)
				stored = SUCCEEDED(Library->StorePipeline(name.c_str(), pso.Get()));
			std::lock_guard<std::mutex> lock(Mutex);
			++Statistics.Compiled;
			Changed = true;
			Rebuild = Rebuild || (Library && mismatch);
			return pso;
		}

		ComPtr<ID3D12PipelineState> CD3D12PipelineLibrary::obtain(const SPSOKey& key,
			const SD3D12PipelineInputs& inputs)
		{
			std::unique_lock<std::mutex> lock(Mutex);
			SEntry& entry = Entries[key];
			entry.Used = true;
			while (entry.State == EState::Creating)
				EntryReady.wait(lock);
			if (entry.State == EState::Ready)
				return entry.PSO;

			// Idle, or queued: the thread that comes to that job finds it taken.
			entry.State = EState::Creating;
			if (entry.Layout.empty())
				for (UINT i = 0; i < inputs.InputElementCount; ++i)
				{
					SInputElement element = { inputs.InputElements[i].SemanticName, inputs.InputElements[i] };
					element.Desc.SemanticName = nullptr;
					entry.Layout.push_back(element);
				}
			bool stored = entry.Stored;
			lock.unlock();
			ComPtr<ID3D12PipelineState> pso = create(key, inputs, stored);
			lock.lock();
			entry.Stored = stored;
			entry.PSO = pso;
			entry.State = pso ? EState::Ready : EState::Idle;
			lock.unlock();
			EntryReady.notify_all();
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
			const ComPtr<ID3DBlob> vs = getSavedForm(inputs.VS), ps = getSavedForm(inputs.PS),
				gs = getSavedForm(inputs.GS), hs = getSavedForm(inputs.HS), ds = getSavedForm(inputs.DS);
			SD3D12PipelineInputs saved = inputs;
			saved.VS = vs.Get();
			saved.PS = ps.Get();
			saved.GS = gs.Get();
			saved.HS = hs.Get();
			saved.DS = ds.Get();
			SPSOKey content = key;
			content.VSHash = (size_t)hashBlob(saved.VS);
			content.PSHash = (size_t)hashBlob(saved.PS);
			content.GSHash = (size_t)hashBlob(saved.GS);
			content.HSHash = (size_t)hashBlob(saved.HS);
			content.DSHash = (size_t)hashBlob(saved.DS);
			content.StreamOutputHash = (size_t)hashStreamOutput(inputs);
			content.RootSignatureHash = (size_t)rootSignature;
			return obtain(content, saved);
		}

		ComPtr<ID3D12PipelineState> CD3D12PipelineLibrary::getCompute(ID3D12RootSignature* rootSignature,
			ID3DBlob* computeShader)
		{
			u64 rootSignatureHash = 0;
			if (!computeShader || !isKnown(rootSignature, rootSignatureHash))
				return ComPtr<ID3D12PipelineState>();
			SPSOKey key;
			key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED;
			const ComPtr<ID3DBlob> saved = getSavedForm(computeShader);
			key.VSHash = (size_t)hashBlob(saved.Get());
			key.RootSignatureHash = (size_t)rootSignatureHash;
			SD3D12PipelineInputs inputs;
			inputs.RootSignature = rootSignature;
			inputs.VS = saved.Get();
			return obtain(key, inputs);
		}

		void CD3D12PipelineLibrary::prepare(ID3D12RootSignature* rootSignature, ID3DBlob* vertexShader,
			ID3DBlob* pixelShader, ID3DBlob* geometryShader, ID3DBlob* hullShader, ID3DBlob* domainShader)
		{
			u64 rootSignatureHash = 0;
			if (!KnownFromFile || !vertexShader || !isKnown(rootSignature, rootSignatureHash))
				return;
			SJob job;
			job.RootSignature = rootSignature;
			job.VS = getSavedForm(vertexShader);
			job.PS = getSavedForm(pixelShader);
			job.GS = getSavedForm(geometryShader);
			job.HS = getSavedForm(hullShader);
			job.DS = getSavedForm(domainShader);
			const size_t vs = (size_t)hashBlob(job.VS.Get()), ps = (size_t)hashBlob(job.PS.Get()),
				gs = (size_t)hashBlob(job.GS.Get()), hs = (size_t)hashBlob(job.HS.Get()),
				ds = (size_t)hashBlob(job.DS.Get());

			std::lock_guard<std::mutex> lock(Mutex);
			if (Stop)
				return;
			size_t added = 0;
			for (auto& it : Entries)
			{
				const SPSOKey& key = it.first;
				SEntry& entry = it.second;
				// The previous run only; stream output is left to the draw, its declaration is not saved.
				if (entry.State != EState::Idle || entry.Age || key.VSHash != vs || key.PSHash != ps ||
					key.GSHash != gs || key.HSHash != hs || key.DSHash != ds || key.StreamOutputHash ||
					key.RootSignatureHash != (size_t)rootSignatureHash)
					continue;
				entry.State = EState::Queued;
				job.Key = key;
				Jobs.push_back(job);
				++added;
			}
			if (!added)
				return;
			// A quarter of the machine: whoever registers shaders is usually compiling others.
			const size_t quarter = std::thread::hardware_concurrency() / 4;
			const size_t threads = quarter < 1 ? 1 : quarter > 4 ? 4 : quarter;
			while (Workers.size() < threads && Workers.size() < Jobs.size())
				Workers.emplace_back(&CD3D12PipelineLibrary::work, this);
			JobAdded.notify_all();
		}

		void CD3D12PipelineLibrary::work()
		{
			::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			std::unique_lock<std::mutex> lock(Mutex);
			for (;;)
			{
				while (!Stop && Jobs.empty())
					JobAdded.wait(lock);
				if (Stop)
					return;
				const SJob job = Jobs.front();
				Jobs.pop_front();
				SEntry& entry = Entries[job.Key];
				if (entry.State != EState::Queued)
					continue; // a draw was faster
				entry.State = EState::Creating;
				bool stored = entry.Stored;

				// The entry is this thread's until it leaves the Creating state.
				std::vector<D3D12_INPUT_ELEMENT_DESC> layout;
				for (const SInputElement& element : entry.Layout)
				{
					layout.push_back(element.Desc);
					layout.back().SemanticName = element.SemanticName.c_str();
				}
				SD3D12PipelineInputs inputs;
				inputs.RootSignature = job.RootSignature.Get();
				inputs.VS = job.VS.Get();
				inputs.PS = job.PS.Get();
				inputs.GS = job.GS.Get();
				inputs.HS = job.HS.Get();
				inputs.DS = job.DS.Get();
				inputs.InputElements = layout.data();
				inputs.InputElementCount = (UINT)layout.size();
				lock.unlock();
				ComPtr<ID3D12PipelineState> pso = create(job.Key, inputs, stored);
				lock.lock();
				entry.Stored = stored;
				entry.PSO = pso;
				entry.State = pso ? EState::Ready : EState::Idle;
				if (pso)
					++Statistics.Prepared;
				EntryReady.notify_all();
			}
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
