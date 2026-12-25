// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// The pipelines of a D3D12 device, see CPipelineStore. The native part of the file is an
// ID3D12PipelineLibrary, where a pipeline goes by the hash of its key.

#ifndef __C_D3D12_PIPELINE_LIBRARY_H_INCLUDED__
#define __C_D3D12_PIPELINE_LIBRARY_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <dxgi.h>
#include "CD3D12PSOCache.h"
#include "CPipelineStore.h"
#include <shared_mutex>

namespace irr
{
	namespace video
	{
		//! What a graphics pipeline is built from besides its SPSOKey.
		struct SD3D12PipelineInputs
		{
			ID3D12RootSignature* RootSignature = nullptr;
			ID3DBlob* VS = nullptr;
			ID3DBlob* PS = nullptr;
			ID3DBlob* GS = nullptr;
			ID3DBlob* HS = nullptr; //!< HS and DS only exist together.
			ID3DBlob* DS = nullptr;
			const D3D12_INPUT_ELEMENT_DESC* InputElements = nullptr;
			UINT InputElementCount = 0;
			const D3D12_SO_DECLARATION_ENTRY* SOEntries = nullptr;
			UINT SOEntryCount = 0;
			const UINT* SOStrides = nullptr;
			UINT SOStrideCount = 0;
			bool DisableRasterization = false;
		};

		//! The part of it a SPSOKey only has the hash of and no shader brings: all after DS.
		struct SD3D12PipelineLayout
		{
			template <class T> struct SNamed
			{
				std::string SemanticName;
				T Desc;		//!< its own SemanticName is null
			};
			std::vector<SNamed<D3D12_INPUT_ELEMENT_DESC>> Inputs;
			std::vector<SNamed<D3D12_SO_DECLARATION_ENTRY>> Outputs;
			std::vector<UINT> OutputStrides;
			bool DisableRasterization = false;

			void write(CPipelineWriter& out) const;
			bool read(CPipelineReader& in);
		};

		class CD3D12PipelineLibrary : public CPipelineStore<SPSOKey, SD3D12PipelineLayout, ComPtr<ID3D12PipelineState>>
		{
		public:
			~CD3D12PipelineLibrary() { shutdown(); }

			//! Reads the file of the previous run, if any. Without a directory only the sharing between
			//! contexts is left.
			void init(ID3D12Device2* device, const DXGI_ADAPTER_DESC1& adapter, const io::path& directory);

			//! Stops the background threads, writes the file and releases every pipeline.
			void shutdown();

			/** \brief The pipeline for these inputs: shared, loaded or compiled, in that order.
			Blocks for as long as that takes; another thread creating the same one is waited for.
			\return null on failure, already logged. */
			ComPtr<ID3D12PipelineState> getGraphics(const SPSOKey& key, const SD3D12PipelineInputs& inputs);
			ComPtr<ID3D12PipelineState> getCompute(ID3D12RootSignature* rootSignature, ID3DBlob* computeShader);

			//! Creates in the background what earlier runs used these shaders for.
			void prepareGraphics(ID3D12RootSignature* rootSignature, ID3DBlob* vertexShader, ID3DBlob* pixelShader,
				ID3DBlob* geometryShader = nullptr, ID3DBlob* hullShader = nullptr, ID3DBlob* domainShader = nullptr);
			//! Creates it in the background when pipelines are saved: there is only one for a shader.
			void prepareCompute(ID3D12RootSignature* rootSignature, ID3DBlob* computeShader);

			//! Lets pipelines built on `rootSignature` be told apart by its content. Without it they
			//! are not shared nor saved.
			static void identify(ID3D12RootSignature* rootSignature, ID3DBlob* serialized);

		private:
			//! What a pipeline needs until it is created.
			struct SShaders
			{
				ComPtr<ID3D12RootSignature> RootSignature;
				ComPtr<ID3DBlob> VS, PS, GS, HS, DS;
			};

			//! A compute pipeline has no fixed state: its key holds the shader (as VSHash) and the root
			//! signature, and a topology no graphics pipeline has.
			static bool isCompute(const SPSOKey& key)
			{
				return key.TopologyType == D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED;
			}
			//! False when identify() was not called for it.
			static bool isKnown(ID3D12RootSignature* rootSignature, u64& outHash);
			static void setShaders(SPSOKey& key, const SShaders& shaders, u64 rootSignatureHash);

			Creator getCreator(const SShaders& shaders);
			ComPtr<ID3D12PipelineState> create(const SPSOKey& key, const SD3D12PipelineLayout& layout,
				const SShaders& shaders, SPipelineOrigin& origin);
			virtual bool writeNative(CPipelineWriter& out, bool last, bool expired) _IRR_OVERRIDE_;
			ComPtr<ID3D12PipelineLibrary> createLibrary(const std::vector<u8>& content, HRESULT& result) const;

			ComPtr<ID3D12Device2> Device;
			//! What Library reads from: it does not copy.
			std::vector<u8> LibraryBlob;
			ComPtr<ID3D12PipelineLibrary> Library;
			//! Alone while it is serialized, shared to load and store.
			std::shared_mutex LibraryMutex;
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
#endif
