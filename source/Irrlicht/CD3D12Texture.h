// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// D3D12 2D textures and render target textures.
//
// State tracking: unlike vertex/index buffers (upload heap, always GENERIC_READ), a
// texture's resource state actually changes over the course of rendering (shader
// resource <-> render target <-> copy dest). States, one per subresource, is therefore a
// member of the texture object itself rather than a separate global tracker - sufficient as
// long as a given resource is not recorded on two command lists in parallel. A deferred
// recording has its own, see CD3D12Driver::SRecordedStates.
//
// Notes on current coverage:
// - ETCF_CREATE_MIP_MAPS is honored for the IImage-loading constructor: a full mip chain
//   is created (MipLevelCount, see computeMipLevels()) and filled via a pixel-shader blit
//   (CD3D12Driver::createMipGenPipeline()/getOrCreateMipGenPSO(), not a compute shader).
//   lock()/unlock() accept a mipmapLevel != 0. regenerateMipMapLevels() reruns the same
//   blit chain from the current mip 0. The empty/render-target texture constructor
//   (size-based) stays at 1 mip level unless a single-sample colour target asks for mipLevels != 1.
// - ECOLOR_FORMAT -> DXGI_FORMAT mapping covers ECF_A8R8G8B8, ECF_R8G8B8 (promoted to
//   DXGI_FORMAT_R8G8B8A8_UNORM, alpha forced to 0xFF since there is no 24-bit DXGI
//   equivalent; ColorFormat becomes ECF_A8R8G8B8 after creation, cf.
//   CD3D11Texture::createTexture()), ECF_R5G6B5, ECF_A1R5G5B5, the floating point formats
//   R16F/G16R16F/A16B16G16R16F/R32F/G32R32F/B32G32R32F/A32B32G32R32F, and the
//   block-compressed family ECF_DXT1-5 (+ the sRGB twins), ECF_BC4_U/S, ECF_BC5_U/S,
//   ECF_BC6_U/S, ECF_BC7_U/S. Not covered: R10G10B10A2/R11G11B10_FLOAT/R9G9B9E5 (no
//   corresponding ECOLOR_FORMAT value exists). An unsupported format fails with a clear
//   message rather than silently producing a corrupt texture.
// - .dds loading via the IImage* constructor mirrors CD3D11Texture: an image the loader
//   flagged compressed (IImage::isCompressed(), i.e. block-compressed, a wide format, a cube
//   map, an array or a volume) bypasses the ECOLOR_FORMAT path entirely and goes to a
//   dedicated DDS loader (DDSTextureLoader.h/.cpp on D3D11, DDSTextureLoader12.h/.cpp
//   here) operating directly on the raw file bytes (CImage::CompressedSize): DDS_HEADER/
//   DX10 header parsed, D3D12 resource created with the full mip chain/array slices/cube
//   faces, uploaded per-subresource (UPLOAD heap + CopyTextureRegion, same mechanism as
//   uploadArraySlices()). 1D textures (DDS_HEADER_DXT10::resourceDimension ==
//   TEXTURE1D) are rejected explicitly - E_TEXTURE_TYPE has no 1D equivalent in this
//   engine.
// - lock()/unlock(): ETLM_WRITE_ONLY, ETLM_READ_ONLY and ETLM_READ_WRITE are all real
//   paths - READ_WRITE does a GPU->CPU readback, copies the result into a CPU-writable
//   UPLOAD resource, and re-uploads it on unlock() (a full round trip is required because
//   a D3D12_HEAP_TYPE_READBACK resource must stay in D3D12_RESOURCE_STATE_COPY_DEST
//   permanently and cannot be reused as a copy source for the write).
// - 2D array / cube / cube array / 3D textures are supported via the
//   core::array<IImage*>& constructor, built from N already-loaded 2D images (one per
//   slice/face/Z-layer) rather than from already-uploaded ITexture* the way
//   CD3D11Texture(array<ITexture*>*, ...) does - CPU pixels are used directly rather than
//   recombining ITexture* sources (file loading itself is CNullDriver's). ETT_3D_ARRAY has no
//   hardware equivalent (no D3D API supports an array of 3D textures) and is treated as
//   ETT_3D (same behavior as CD3D11Texture::createTexture(), which uses
//   NumberOfArraySlices as depth in both cases). No mip chain for this path
//   (MipLevelCount always 1, unlike the plain IImage* constructor above). No
//   render-target view for these types either (image-array construction is
//   shader-read-only; rendering into an individual cube face is a separate, unhandled
//   need). The render-target-texture-array path (dimension2d<u32>& constructor below,
//   renderTarget=true, arraySlices > 1) is covered separately, see below.
// - The empty/render-target texture constructor (dimension2d<u32>&) accepts
//   arraySlices > 1 (TextureType becomes ETT_2D_ARRAY, RTV = whole-array view, see
//   getTargetView(), SRV whole-array handling already exists in
//   createShaderResourceView()'s ETT_2D_ARRAY branch). Intended use: a geometry shader
//   writing SV_RenderTargetArrayIndex routes each primitive to its own slice in a single
//   draw (stereo VR rendering, offline atlas baking). Combined with sampleCount > 1 this
//   is rejected (CD3D12Driver::addRenderTargetTexture() falls back to a single slice with
//   a warning) - same scope choice as D3D11 (CD3D11Texture doesn't support MSAA+array
//   either). The auto-managed depth/stencil (checkRTTDepthBuffer()) stays single-slice:
//   setRenderTarget() does not bind a DSV for an ETT_2D_ARRAY target (parity with
//   CD3D11Driver::setRenderTarget(), which makes the same choice for the same reason).
// - Depth formats are supported (IsDepth, typeless resource + DSV, see getTargetView());
//   the back buffer's depth and the pooled single-slice RTT depth stay driver-managed.

#ifndef __C_DIRECTX12_TEXTURE_H_INCLUDED__
#define __C_DIRECTX12_TEXTURE_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <d3d12.h>
#include <wrl/client.h>
#include <memory>
#include <mutex>
#include <vector>
#include <irrArray.h>
#include "ITexture.h"
#include "CD3D12Helpers.h"
#include "CTiledResourceHelpers.h"
#include "CTextureRegionHelpers.h"
#include "CSharedTextureHelpers.h"
#include "CSubresourceStates.h"
#include "CTransientTargetHelpers.h"
#include "IImage.h"

namespace irr
{
	namespace video
	{
		using Microsoft::WRL::ComPtr;

		class CD3D12Driver;
		struct SDDSTexture12Result;
		struct STextureViewDesc;

		//! Converts an Irrlicht color format to a DXGI format. Returns DXGI_FORMAT_UNKNOWN
		//! (and logs an error) for formats not currently supported.
		DXGI_FORMAT getD3D12ColorFormat(ECOLOR_FORMAT format);

		class CD3D12Texture;

		//! Each target holds it. Those that are not in use wait in the state they are drawn to in.
		struct SD3D12TransientBlock : STransientBlock
		{
			ComPtr<ID3D12Heap> Heap;	//!< Null while the targets are measured.
			UINT64 Alignment = 0;
			std::mutex Mutex;
			std::vector<CD3D12Texture*> Targets;	//!< With a resource. Behind the mutex.
		};

		class CD3D12Texture : public ITexture, private IDeviceObject
		{
		public:
			//! Standard texture, created from an image (normal loading path).
			CD3D12Texture(IImage* image, CD3D12Driver* driver, u32 flags, const io::path& name);

			//! Empty texture (e.g. a shader write target) or render target texture.
			//! renderTarget=true => initial state D3D12_RESOURCE_STATE_RENDER_TARGET + RTV
			//! preallocated in the driver's RTV heap; otherwise PIXEL_SHADER_RESOURCE + SRV.
			//! sampleCount > 1 => the RTV resource itself is multisampled (no SRV on it
			//! directly, see the ResolvedResource comment below); sampleCount == 1 (default)
			//! is the plain single-sample case.
			//! arraySlices > 1 => a real render-target-texture-array (TextureType becomes
			//! ETT_2D_ARRAY, RTV = a view covering all N slices at once, see
			//! getTargetView()) so a geometry shader writing
			//! SV_RenderTargetArrayIndex can route each primitive to its own slice in a
			//! single draw. Combined with sampleCount > 1 is unsupported (rejected upstream
			//! by CD3D12Driver::addRenderTargetTexture()). arraySlices == 1 (default) is the
			//! plain single-slice case.
			//! unorderedAccess=true => the resource also gets ALLOW_UNORDERED_ACCESS +
			//! a UAV, so a compute shader can write it via
			//! CD3D12Driver::dispatchComputeShaderToTexture(); ignored (with a warning)
			//! when combined with renderTarget=true, since the render-target path never
			//! needs it here. Same non-RT/non-depth state (COPY_DEST) as the plain
			//! empty-texture case - transitionTo() moves it to UNORDERED_ACCESS on first
			//! compute write.
			//! mipLevels != 1 (0 = full chain) gives a single-sample colour render target a mip
			//! chain, filled by regenerateMipMapLevels(). A depth buffer or a volume (type ETT_3D, its
			//! depth in arraySlices) takes one above 1, filled by drawing to it.
			CD3D12Texture(CD3D12Driver* driver, const core::dimension2d<u32>& size,
				const io::path& name, ECOLOR_FORMAT format, bool renderTarget,
				u32 sampleCount = 1, u32 sampleQuality = 0, u32 arraySlices = 1,
				bool unorderedAccess = false, E_TEXTURE_TYPE type = ETT_2D, u32 mipLevels = 1, bool readSamples = false,
				const std::shared_ptr<SD3D12TransientBlock>& block = nullptr);

			//! 2D array / cube / cube array / 3D texture (depth = images.size() for
			//! ETT_3D), built from N already-loaded 2D images (one per slice/face/Z-layer).
			//! See the file header comment for details (ETT_3D_ARRAY treated as ETT_3D, no
			//! mipmaps, no RTV). Raw .dds slices of an ETT_2D_ARRAY keep their own mip chains.
			CD3D12Texture(const core::array<IImage*>& images, CD3D12Driver* driver,
				E_TEXTURE_TYPE type, const io::path& name);

			//! Combines N already-uploaded textures (each ETT_2D, typically loaded
			//! individually via CD3D12Driver::getTexture(filename) - one per cube face or
			//! array slice, same role as CD3D11Texture(const array<ITexture*>*, ...)) into a
			//! single D3D12 array/cube resource. Copies GPU->GPU directly per subresource
			//! (CopyTextureRegion resource-to-resource, no intermediate CPU buffer): unlike
			//! the D3D11 equivalent (Map/memcpy with a manually computed pitch via
			//! IImage::getBitsPerPixelFromFormat(), which is wrong for block-compressed
			//! formats other than BC6/BC7), this copy works correctly for any format since
			//! D3D12 handles subresource copy semantics itself. Precondition (checked by the
			//! caller, CD3D12Driver::getTexture()): all surfaces share the same size,
			//! DxgiFormat, and mip level count.
			CD3D12Texture(const core::array<ITexture*>& surfaces, CD3D12Driver* driver,
				E_TEXTURE_TYPE type, const io::path& name);

			//! Compute-writable ETT_3D texture with mipLevels mips and a UAV per mip.
			CD3D12Texture(CD3D12Driver* driver, const core::vector3d<u32>& size,
				const io::path& name, ECOLOR_FORMAT format, u32 mipLevels);

			//! Tiled texture: a reserved resource, its tiles mapped by CD3D12Driver::updateTileMappings().
			//! mipLevels 0 = the full chain, which the caller fills: mips are never generated for it.
			CD3D12Texture(CD3D12Driver* driver, const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, u32 mipLevels, u32 arraySlices, bool renderTarget, STiledTextureTag);

			//! A view, see IVideoDriver::createTextureView(). `desc` went through checkTextureView().
			CD3D12Texture(CD3D12Texture* texture, const STextureViewDesc& desc);

			virtual ~CD3D12Texture();

			//! The texture a view is of, which has the states and everything else but the descriptors. Otherwise this.
			const CD3D12Texture* getOwner() const { return Owner ? Owner : this; }
			//! A range of this in terms of getOwner().
			SSubresourceRange getOwnerRange(const SSubresourceRange& range = SSubresourceRange()) const
			{
				return Owner ? range.within(Part) : range;
			}
			//! Whether this shows something of a range of `other`.
			bool overlaps(const CD3D12Texture* other, const SSubresourceRange& range = SSubresourceRange()) const
			{
				return getOwner() == other->getOwner() && getOwnerRange().overlaps(other->getOwnerRange(range));
			}

			//! CD3D12Driver::addTransientTargets(): the constructor given a block has only added its size to it.
			//! This makes the resource, in the heap.
			bool placeInBlock() { return createResource(true); }
			//! What a transient target shares, null for every other texture.
			SD3D12TransientBlock* getTransientBlock() const { return getOwner()->Block.get(); }
			//! Takes over the memory of the block. Not for a view.
			void startTransient(ID3D12GraphicsCommandList* cmdList);

			//! Shape and tile mappings of a tiled texture; null for every other one.
			STiledTextureRecord* getTiledRecord() const { return Tiled.get(); }

			virtual void* lock(E_TEXTURE_LOCK_MODE mode = ETLM_READ_WRITE, u32 mipmapLevel = 0, u32 layer = 0,
				E_TEXTURE_LOCK_FLAGS lockFlags = ETLF_FLIP_Y_UP_RTT) _IRR_OVERRIDE_;
			virtual void unlock() _IRR_OVERRIDE_;
			virtual void regenerateMipMapLevels(void* mipmapData = 0) _IRR_OVERRIDE_;
			//! Mips of slices [firstSlice, firstSlice + sliceCount) only; no-op without a mip chain.
			virtual void regenerateMipMapLevels(u32 firstSlice, u32 sliceCount) _IRR_OVERRIDE_;

			//! The real sizes of the resource, for the region calls.
			STextureShape getShape() const;

			//! CD3D12Driver::beginTextureReadback()
			struct SReadbackSlot
			{
				ComPtr<ID3D12Resource> Buffer;	//!< kept for the next copy that fits
				UINT64 Capacity = 0;
				UINT RowPitch = 0;
				STextureRegionLayout Layout;
				bool Started = false;
				//! The copy has run once `Fence` reaches `Value`: that of the uploads, or of the recorder.
				ComPtr<ID3D12Fence> Fence;
				UINT64 Value = 0;
				bool OnUploadFence = false;
				SRecordingToken Recording;		//!< from a deferred context: holds the value instead
			};
			SReadbackSlot Readbacks[4];

			//! CD3D12Driver::addSharedTexture(). The memory is a simultaneous access texture: always in COMMON
			//! between two submissions, whichever device used it.
			struct SSharedMemory
			{
				ComPtr<ID3D12Resource> Memory;
				ComPtr<ID3D12Fence> Fence;
				SSharedHandles Handles;
				u64 Last = 0;
			};
			std::unique_ptr<SSharedMemory> Shared;

			ID3D12Resource* getResource() const { return Resource.Get(); }
			UINT getMipLevelCount() const { return MipLevelCount; }

			//! False if the GPU resource could not be created (ECOLOR_FORMAT with no DXGI
			//! equivalent, CreateCommittedResource failure, device removed...). Constructors
			//! cannot otherwise signal failure; any caller that just constructed one must
			//! check this and discard the object rather than publish it - otherwise
			//! lock()/getResource()/a draw's binding end up operating on a null Resource.
			bool hasDeviceResource() const { return Resource != nullptr; }

			//! Records the barriers that bring the range to newState. No-op if it is there already, among other
			//! read states as well.
			//! `opening` is for the states a recording starts from: exactly those, as its barriers name them, and with
			//! the sample positions the depth has by then instead of those the recording leaves.
			void transitionTo(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState,
				const SSubresourceRange& range = SSubresourceRange(), const SSamplePositions* opening = nullptr);

			//! Whether some of the range is in a state that `state` is not part of.
			bool needsTransition(D3D12_RESOURCE_STATES state, const SSubresourceRange& range = SSubresourceRange()) const;

			//! To call before a pending or upload scope that moves this to `newState`: submits what the
			//! open scene recorded with it when that has to run first (see CD3D12Driver::orderAfterScene()).
			void orderAfterScene(D3D12_RESOURCE_STATES newState, const SSubresourceRange& range = SSubresourceRange());

			SD3D12SceneUse& getSceneUse() { return const_cast<CD3D12Texture*>(getOwner())->SceneUse; }
			//! See CD3D12Driver::getBindlessIndex(). A view has its own.
			UINT BindlessIndex = ~0u;
			//! Whether a shader can read all of it by index in these states, its own or those of a recording.
			bool isBindlessReady(const CSubresourceStates<D3D12_RESOURCE_STATES>& states) const;
			//! The state for that. A shader reads the averaged copy of a multisampled target; the samples stay
			//! behind in the state they were averaged in.
			D3D12_RESOURCE_STATES getBindlessState() const
			{
				return ResolvedResource ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : getSampledState();
			}

			//! The state to be read by shaders in. A shader reads the depth plane only, and the depth test
			//! may do so at the same time.
			D3D12_RESOURCE_STATES getSampledState() const
			{
				return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
					(IsDepth ? D3D12_RESOURCE_STATE_DEPTH_READ : D3D12_RESOURCE_STATE_COMMON);
			}
			SSubresourceRange getSampledRange() const
			{
				return SSubresourceRange(0, SSubresourceRange::Rest, 0, SSubresourceRange::Rest, 0, IsDepth ? 1 : SSubresourceRange::Rest);
			}

			//! Of one subresource, the first of the range. Not for a view, as the next two.
			D3D12_RESOURCE_STATES getCurrentState(const SSubresourceRange& range) const { return States.get(range); }
			//! The state a deferred recording leaves the range in, once it is submitted.
			void setSubmittedState(D3D12_RESOURCE_STATES state, const SSubresourceRange& range) { States.set(range, state); }
			const CSubresourceStates<D3D12_RESOURCE_STATES>& getStates() const { return States; }

			bool hasRenderTargetView() const { return getOwner()->RTVHandle.ptr != 0; }
			//! RTV over one mip and some slices (depth slices of a volume), or DSV of a depth texture,
			//! kept as long as the texture. A null handle, logged, when the heap is full.
			//! `readOnly` has the D3D12_DSV_FLAGS of a depth texture.
			D3D12_CPU_DESCRIPTOR_HANDLE getTargetView(u32 mip, u32 firstSlice, u32 sliceCount, u32 readOnly = 0);
			//! What drawing to that part touches.
			SSubresourceRange getTargetRange(u32 mip, u32 firstSlice, u32 sliceCount) const;
			//! Slices of an array / faces of a cube; depth for ETT_3D. 1 for a plain 2D texture.
			UINT getArraySliceCount() const { return NumberOfArraySlices; }

			//! True if this texture is a depth buffer (decided by FORMAT, not the caller:
			//! addRenderTargetTexture(ECF_D32/D24S8/...) produces a DSV, never an RTV). Such
			//! a texture binds as setRenderTarget()'s depth-stencil target, not as a color
			//! target.
			bool isDepthTexture() const { return IsDepth; }
			bool hasDepthStencilView() const { return getOwner()->DSVHandle.ptr != 0; }
			//! Actual DXGI format of the resource, needed so CD3D12Driver::setRenderTarget()
			//! can fill SPSOKey::RTVFormats[] with the effective format of each bound target
			//! (a render target texture can differ from DXGI_FORMAT_R8G8B8A8_UNORM, see
			//! addRenderTargetTexture()).
			DXGI_FORMAT getDxgiFormat() const { return DxgiFormat; }

			bool hasShaderResourceView() const { return HasSRV; }
			D3D12_CPU_DESCRIPTOR_HANDLE getShaderResourceView() const { return SRVHandle; }
			UINT getSRVHeapIndex() const { return SRVHeapIndex; }

			//! True for a texture created with unorderedAccess=true (see the size-based
			//! constructor) - a compute shader can write it via dispatchComputeShaderToTexture.
			bool hasUnorderedAccessView() const { return HasUAV; }
			D3D12_CPU_DESCRIPTOR_HANDLE getUnorderedAccessView() const { return UAVHandle; }
			//! UAV of one mip of a 3D compute texture; mip 0 / any other texture = the plain UAV.
			D3D12_CPU_DESCRIPTOR_HANDLE getUnorderedAccessView(u32 mipSlice) const
			{
				return (mipSlice < MipUAVHandles.size()) ? MipUAVHandles[mipSlice] : UAVHandle;
			}

			//! What getUnorderedAccessView() of that mip writes to.
			SSubresourceRange getUAVRange(u32 mipSlice) const
			{
				return SSubresourceRange(mipSlice < MipUAVHandles.size() ? mipSlice : 0, 1, 0, SSubresourceRange::Rest);
			}

			//! Sample count of the RTV resource (1 = no MSAA). Read by
			//! CD3D12Driver::setRenderTarget() to propagate SPSOKey::SampleCount and by
			//! checkRTTDepthBuffer() to match the depth buffer.
			UINT getSampleCount() const { return SampleCount; }

			//! A depth texture was cleared with these. What reads or moves its depth needs them on the command list.
			SSamplePositions& getSamplePositions() { return (Owner ? Owner : this)->SamplePositions; }

			virtual u32 getNumMultiSamples() const _IRR_OVERRIDE_ { return ReadSamples ? SampleCount : 0; }

			//! If SampleCount > 1, resolves Resource (multisampled, never directly
			//! sampleable by a PSMain that only reads Texture2D) into ResolvedResource
			//! (single-sample, carries the SRV returned by getShaderResourceView()) via
			//! ResolveSubresource. No-op if SampleCount == 1. Called by
			//! CD3D12Driver::allocateSRVTableSlot() before every shader read of this
			//! texture - there is no "content changed since last resolve" tracking, so a
			//! redundant resolve is correct but not optimal if the RTT is sampled multiple
			//! times without being redrawn in between.
			void resolveIfNeeded(ID3D12GraphicsCommandList* cmdList);

		private:
			//! ETT_2D_ARRAY/ETT_CUBE/ETT_CUBE_ARRAY all need an ArraySize-covering view, not a plain 2D one.
			static bool IsArrayLikeType(E_TEXTURE_TYPE type)
			{
				return type == ETT_2D_ARRAY || type == ETT_CUBE || type == ETT_CUBE_ARRAY;
			}
			bool createResource(bool asRenderTarget);
			//! Takes over a resource DDSTextureLoader12 built and uploaded, then creates its SRV.
			void adoptDDSResource(const SDDSTexture12Result& ddsResult, ECOLOR_FORMAT loaded);
			bool createShaderResourceView();
			//! Creates the UAV (same heap as SRV/CBV, see CD3D12Driver::getSRVHeap()) for a
			//! texture created with unorderedAccess=true. Only called from createResource().
			bool createUnorderedAccessView();
			//! Creates ResolvedResource (D3D12_HEAP_TYPE_DEFAULT, single-sample,
			//! D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) and its SRV (HasSRV/SRVHandle
			//! point at it, never at the MSAA resource itself). Only called when
			//! SampleCount > 1, from createResource().
			bool createResolveResource();
			void uploadInitialData(const void* data, u32 rowPitchBytes, bool expandR8G8B8ToRGBA8 = false,
				UINT subresourceIndex = 0);

			//! Uploads N images in a single beginUpload()/endUploadAndWait(), one per
			//! subresource (array slice/cube face) or Z-layer (3D volume). A single
			//! ALL_SUBRESOURCES barrier at the end rather than one per slice.
			void uploadArraySlices(const core::array<IImage*>& images, bool expandR8G8B8ToRGBA8);

			//! Number of mip levels for a full width x height chain (down to 1x1 at the
			//! top), same formula as D3D11CalcSubresource/implicit
			//! D3D11_RESOURCE_MISC_GENERATE_MIPS: floor(log2(max(width,height))) + 1.
			static UINT computeMipLevels(UINT width, UINT height);

			//! Fills MipLevelCount-1 mip levels of slices [firstSlice, firstSlice + sliceCount) via
			//! successive pixel-shader blits from the previous mip (see
			//! CD3D12Driver::createMipGenPipeline()/getOrCreateMipGenPSO()).
			//! No-op (with a warning) if MipLevelCount <= 1 or if the driver's dedicated
			//! pipeline could not be created. Precondition: mip 0 is already uploaded or drawn.
			void generateMips(UINT firstSlice, UINT sliceCount);

			CD3D12Driver* Driver;
			CD3D12Texture* Owner = nullptr;	//!< Of a view, grabbed; never a view itself.
			SSubresourceRange Part;	//!< What a view shows of it.
			void releaseDeviceObjects() _IRR_OVERRIDE_;
			CLiveDeviceObjects::CLink Link{ getLiveObjects(Driver), *this };
			ComPtr<ID3D12Resource> Resource;
			std::unique_ptr<STiledTextureRecord> Tiled;
			std::shared_ptr<SD3D12TransientBlock> Block;
			CSubresourceStates<D3D12_RESOURCE_STATES> States{ D3D12_RESOURCE_STATE_COMMON };
			//! The one subresource a flat index names, as lock() takes it.
			SSubresourceRange subresource(UINT index) const
			{
				return SSubresourceRange(index % MipLevelCount, 1, index / MipLevelCount, 1, 0, 1);
			}
			SD3D12SceneUse SceneUse;
			DXGI_FORMAT DxgiFormat = DXGI_FORMAT_UNKNOWN;
			//! 1 if no mipmaps, otherwise computeMipLevels(Size.Width, Size.Height).
			//! Determines desc.MipLevels at creation (createResource()) and the number of
			//! generateMips() iterations.
			UINT MipLevelCount = 1;

			//! 1 for ETT_2D. For ETT_2D_ARRAY/ETT_CUBE/ETT_CUBE_ARRAY, number of
			//! slices/faces (DepthOrArraySize of the resource). For ETT_3D (and
			//! ETT_3D_ARRAY, an alias of ETT_3D), depth of the volume - not a "real" array,
			//! same convention as CD3D11Texture.
			UINT NumberOfArraySlices = 1;

			bool HasSRV = false;
			D3D12_CPU_DESCRIPTOR_HANDLE SRVHandle = {};
			UINT SRVHeapIndex = 0;

			bool HasUAV = false;
			D3D12_CPU_DESCRIPTOR_HANDLE UAVHandle = {};
			UINT UAVHeapIndex = 0;
			std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> MipUAVHandles;
			std::vector<UINT> MipUAVHeapIndices;

			//! Over every slice of mip 0, the first entry of TargetViews.
			D3D12_CPU_DESCRIPTOR_HANDLE RTVHandle = {};

			//! See getTargetView(): RTVs, or DSVs of a depth texture.
			struct STargetView
			{
				u32 Mip, FirstSlice, SliceCount, ReadOnly;
				UINT HeapIndex;
				D3D12_CPU_DESCRIPTOR_HANDLE Handle;
			};
			std::vector<STargetView> TargetViews;
			std::mutex TargetViewMutex;

			//! Depth texture (see isDepthTexture()). Decided by FORMAT in createResource():
			//! TYPELESS + ALLOW_DEPTH_STENCIL resource, DSV + SRV, never an RTV.
			bool IsDepth = false;
			D3D12_CPU_DESCRIPTOR_HANDLE DSVHandle = {};

			//! See the MSAA strategy comment at the top of CD3D12Texture.cpp (explicit
			//! resolve, since PSMain cannot read Texture2DMS). 1 = no MSAA (Resource then
			//! carries the RTV and SRV directly). > 1: Resource carries only the RTV (no SRV
			//! on it, see createResource()); ResolvedResource (single-sample) carries the
			//! SRV and is filled by resolveIfNeeded().
			UINT SampleCount = 1;
			SSamplePositions SamplePositions;
			bool ReadSamples = false;	//!< See getNumMultiSamples(): the SRV is on Resource all the same.
			UINT SampleQuality = 0;
			ComPtr<ID3D12Resource> ResolvedResource;
			D3D12_RESOURCE_STATES ResolvedState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

			// Intermediate resource for lock()/unlock() - recreated on each lock, released
			// on unlock. See the READ_WRITE limitations note in the file header comment.
			ComPtr<ID3D12Resource> StagingResource;
			E_TEXTURE_LOCK_MODE LastLockMode = ETLM_READ_WRITE;
			void* MappedStagingData = nullptr;
			UINT StagingRowPitch = 0;
			//! What the last lock() took, for unlock().
			UINT LastLockSubresource = 0;
		};

	}
}

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
#endif
