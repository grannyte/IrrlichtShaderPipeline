// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Every pipeline of a device, shared by the immediate driver and its deferred contexts and kept
// between two runs in an ID3D12PipelineLibrary when SIrrlichtCreationParameters::
// PipelineCacheDirectory is set. Pipelines are identified by content (shader bytecode, root
// signature, fixed state, input layout), where CD3D12PSOCache, the per-context cache in front of
// this one, goes by address.
//
// The pipelines a shader was drawn with in the previous run are created on background threads as
// soon as that shader is registered again (see prepare()), so the first draw finds them ready.

#ifndef __C_D3D12_PIPELINE_LIBRARY_H_INCLUDED__
#define __C_D3D12_PIPELINE_LIBRARY_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <dxgi.h>
#include "CD3D12PSOCache.h"
#include "CPipelineCacheFile.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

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

		class CD3D12PipelineLibrary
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

			//! Creates in the background what the previous run used these shaders for.
			void prepare(ID3D12RootSignature* rootSignature, ID3DBlob* vertexShader, ID3DBlob* pixelShader,
				ID3DBlob* geometryShader = nullptr, ID3DBlob* hullShader = nullptr, ID3DBlob* domainShader = nullptr);
			void prepareCompute(ID3D12RootSignature* rootSignature, ID3DBlob* computeShader)
			{
				prepare(rootSignature, computeShader, nullptr);
			}

			//! Lets pipelines built on `rootSignature` be told apart by its content. Without it they
			//! are not shared nor saved.
			static void identify(ID3D12RootSignature* rootSignature, ID3DBlob* serialized);

			//! Pipelines created so far, by where they came from (diagnostics and tests).
			struct SStatistics
			{
				u32 Compiled = 0;
				u32 Loaded = 0;		//!< from the file of the previous run
				u32 Prepared = 0;	//!< of the two above, those created in the background
			};
			SStatistics getStatistics() const;

		private:
			struct SInputElement
			{
				std::string SemanticName;
				D3D12_INPUT_ELEMENT_DESC Desc;
			};

			enum class EState { Idle, Queued, Creating, Ready };

			struct SEntry
			{
				EState State = EState::Idle;
				ComPtr<ID3D12PipelineState> PSO;
				std::vector<SInputElement> Layout;
				bool Stored = false; //!< the library has a pipeline of this name
				bool Used = false;	//!< asked for by a draw or a dispatch in this run
				u32 Age = 0;		//!< runs since it was last used
			};

			struct SKeyHash
			{
				size_t operator()(const SPSOKey& key) const { return key.computeHash(); }
			};

			struct SJob
			{
				SPSOKey Key;
				ComPtr<ID3D12RootSignature> RootSignature;
				ComPtr<ID3DBlob> VS, PS, GS, HS, DS;
			};

			//! A compute pipeline has no fixed state: its key holds the shader (as VSHash) and the root
			//! signature, and a topology no graphics pipeline has.
			static bool isCompute(const SPSOKey& key)
			{
				return key.TopologyType == D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED;
			}
			/** `shader` as pipelines are built from it. When they are saved that is without its debug
			information, which is different each time the same source is compiled: the library only
			returns a pipeline for exactly the bytes it was created from. */
			ComPtr<ID3DBlob> getSavedForm(ID3DBlob* shader) const;
			//! False when identify() was not called for it.
			static bool isKnown(ID3D12RootSignature* rootSignature, u64& outHash);

			ComPtr<ID3D12PipelineState> create(const SPSOKey& key, const SD3D12PipelineInputs& inputs, bool& stored);
			ComPtr<ID3D12PipelineState> obtain(const SPSOKey& key, const SD3D12PipelineInputs& inputs);
			void work();
			void load(const std::vector<u8>& content);
			void save();

			ComPtr<ID3D12Device2> Device;
			CPipelineCacheFile File;
			//! What Library reads from: it does not copy.
			std::vector<u8> LibraryBlob;
			ComPtr<ID3D12PipelineLibrary> Library;

			//! Guards all below. References to entries stay valid, none is removed before shutdown().
			mutable std::mutex Mutex;
			std::condition_variable EntryReady;
			std::condition_variable JobAdded;
			std::unordered_map<SPSOKey, SEntry, SKeyHash> Entries;
			std::deque<SJob> Jobs;
			std::vector<std::thread> Workers;
			SStatistics Statistics;
			size_t KnownFromFile = 0; //!< entries prepare() may have to look for
			bool Stop = false;
			bool Changed = false;	//!< the file no longer says what this run knows
			bool Rebuild = false;	//!< the library holds a pipeline that does not match its name
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
#endif
