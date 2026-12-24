#ifndef __C_DIRECTX11_TEXTURE_H_INCLUDED__
#define __C_DIRECTX11_TEXTURE_H_INCLUDED__

#include "IrrCompileConfig.h"

#ifdef _IRR_WINDOWS_

#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#include <irrArray.h>
#include "ITexture.h"
#include "IImage.h"
#include "CTiledResourceHelpers.h"
#include "CTextureRegionHelpers.h"
#include "CSharedTextureHelpers.h"
#include <memory>
#include <mutex>
#include <vector>
#include <d3d11_4.h>
#include <wrl/client.h>

namespace irr
{
	namespace video
	{
		class CD3D11Driver;
		struct STextureViewDesc;
		// forward declaration for RTT depth buffer handling

		class CD3D11Texture : public ITexture
		{
		public:

			//! constructor
			CD3D11Texture(IImage* image, CD3D11Driver* driver,
				u32 flags, const io::path& name, u32 arraySlices = 1, void* mipmapData = 0);

			//! rendertarget constructor
			CD3D11Texture(CD3D11Driver* driver, const core::dimension2d<u32>& size, const io::path& name,
				const ECOLOR_FORMAT format = ECF_UNKNOWN, u32 arraySlices = 1,
				u32 sampleCount = 1, u32 sampleQuality = 0, bool unorderedAccess = false,
				E_TEXTURE_TYPE type = ETT_2D, u32 mipLevels = 1, bool readSamples = false);
			//! compute-writable 3D texture constructor
			CD3D11Texture(CD3D11Driver* driver, const core::vector3d<u32>& size, const io::path& name,
				const ECOLOR_FORMAT format, u32 mipLevels);
			//! Array constructor
			CD3D11Texture(const core::array<ITexture*>* surfaces, CD3D11Driver* driver,
				u32 flags, const io::path& name, E_TEXTURE_TYPE Type, u32 arraySlices, void* mipmapData);
			//! Array constructor from raw .dds images, one per slice, each with its own mip chain
			CD3D11Texture(const core::array<IImage*>& images, CD3D11Driver* driver, const io::path& name);
			//! Tiled texture (D3D11_RESOURCE_MISC_TILED): address space only, its tiles mapped by
			//! CD3D11Driver::updateTileMappings(). mipLevels 0 = the full chain.
			CD3D11Texture(CD3D11Driver* driver, const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, u32 mipLevels, u32 arraySlices, bool renderTarget, STiledTextureTag);
			//! A view, see IVideoDriver::createTextureView(). `desc` went through checkTextureView().
			CD3D11Texture(CD3D11Texture* texture, const STextureViewDesc& desc);
			//! destructor
			virtual ~CD3D11Texture();

			//! The texture a view is of, otherwise this.
			const CD3D11Texture* getOwner() const { return Owner ? Owner : this; }

			//! lock function
			virtual void* lock(E_TEXTURE_LOCK_MODE mode = ETLM_READ_WRITE, u32 mipmapLevel = 0, u32 layer = 0,
				E_TEXTURE_LOCK_FLAGS lockFlags = ETLF_FLIP_Y_UP_RTT);

			//! unlock function
			virtual void unlock();

			//! Regenerates the mip map levels of the texture. Useful after locking and
			//! modifying the texture
			virtual void regenerateMipMapLevels(void* mipmapData = 0);

			//! Mips of slices [firstSlice, firstSlice + sliceCount) only; no-op without hardware mips.
			virtual void regenerateMipMapLevels(u32 firstSlice, u32 sliceCount);

			virtual u32 getNumberOfArraySlices() const;

			virtual u32 getNumMultiSamples() const _IRR_OVERRIDE_ { return ReadSamples ? SampleCount : 0; }

		public:
			//! return texture resource
			//! return texture resource
			inline ID3D11Resource* getTextureResource() const
			{
				return Texture;
			}

			//! A render target view, or a depth stencil view of a depth texture, over one mip and some slices
			//! (depth slices of a volume). Made on first use and kept; null, logged, when that fails.
			//! `readOnly` has the D3D11_DSV_FLAG bits of a depth texture.
			ID3D11View* getTargetView(u32 mip, u32 firstSlice, u32 sliceCount, u32 readOnly = 0);

			//! return shader resource view; a multisampled target is resolved on this context
			ID3D11ShaderResourceView* getShaderResourceView(ID3D11DeviceContext* context) const;

			//! return unordered access view (compute-writable textures only, see IsUnorderedAccess)
			ID3D11UnorderedAccessView* getUnorderedAccessView() const;

			//! UAV of one mip of a 3D compute texture (mip 0 = getUnorderedAccessView())
			ID3D11UnorderedAccessView* getUnorderedAccessView(u32 mipSlice) const;

			//! Shape and tile mappings of a tiled texture; null for every other one.
			STiledTextureRecord* getTiledRecord() const { return Tiled.get(); }

			//! The real sizes of the resource, for the region calls.
			STextureShape getShape() const;

		private:
			CD3D11Texture* Owner = 0;	//!< Of a view, grabbed; never a view itself.
			u32 FirstMip = 0;	//!< What a view starts with there.
			u32 FirstSlice = 0;
			std::unique_ptr<STiledTextureRecord> Tiled;
			core::array<ID3D11UnorderedAccessView*> MipUAViews;
			friend class CD3D11Driver;

			ID3D11Device* Device;
			ID3D11DeviceContext* Context;
			ID3D11Resource* Texture;
			//! See getTargetView().
			struct STargetView
			{
				u32 Mip, FirstSlice, SliceCount, ReadOnly;
				ID3D11View* View;
			};
			std::vector<STargetView> TargetViews;
			std::mutex TargetViewMutex;
			ID3D11ShaderResourceView* SRView;
			ID3D11UnorderedAccessView* UAView;
			ID3D11DepthStencilView* dsView;	//!< Over all of mip 0, one of TargetViews.
			D3D11_RESOURCE_DIMENSION TextureDimension;
			D3D11_MAP LastMapDirection;

			CD3D11Driver* Driver;
			u32 NumberOfMipLevels;
			u32 NumberOfArraySlices;
			u32 SampleCount;
			bool ReadSamples = false;	//!< See getNumMultiSamples().
			u32 SampleQuality;

			ID3D11Resource* TextureBuffer;		// staging texture used for lock/unlock
			u32 SubresourceLocked = 0;
			u32 LevelsLocked = 1;

			bool HardwareMipMaps;
			//! lock() wrote level 0 since the smaller levels were last built.
			bool LevelZeroWritten = false;

			//! CD3D11Driver::beginTextureReadback()
			struct SReadbackSlot
			{
				ID3D11Resource* Staging = 0;	//!< the size of the box, kept for the next one of that size
				u32 Width = 0, Height = 0, Depth = 0;
				STextureRegionLayout Layout;
				SRecordingToken Recording;		//!< null unless a deferred context recorded the copy
				bool Started = false;
			};
			SReadbackSlot Readbacks[4];

			//! CD3D11Driver::addSharedTexture()
			struct SSharedMemory
			{
				Microsoft::WRL::ComPtr<ID3D11Texture2D> Memory;
				Microsoft::WRL::ComPtr<ID3D11Fence> Fence;
				SSharedHandles Handles;
				u64 Last = 0;
			};
			std::unique_ptr<SSharedMemory> Shared;
			//! Builds the smaller levels of a texture GenerateMips() refuses, through a temporary one.
			void rebuildMipLevels();
			//! Pixels went to CreateTexture2D as initial data, so copyTexture() has nothing to do.
			bool UploadedAtCreation = false;

			//! Single-sample twin of a multisampled render target, resolved into by
			//! getShaderResourceView() so the target can be sampled; null for everything else.
			ID3D11Texture2D* ResolvedTexture = 0;
			ID3D11ShaderResourceView* ResolvedSRView = 0;
			DXGI_FORMAT ResolveFormat = DXGI_FORMAT_UNKNOWN;

			//! creates hardware render target; mipLevels != 1 (0 = full chain) asks for an autogen mip chain. A depth
			//! buffer or a volume takes one above 1, without autogen.
			void createRenderTarget(const ECOLOR_FORMAT format, u32 mipLevels = 1);

			//! creates the hardware texture
			bool createTexture(u32 flags, IImage* image);

			//! copies the image to the texture
			bool copyTexture(IImage* image);

			//! copies the texture to the texture layer
			bool copyTexture(ITexture* image, int layer);

			//! set Pitch based on the d3d format
			void setPitch(DXGI_FORMAT d3dformat);

			//! fills size, mips, slices, type and format from a Texture DDSTextureLoader created
			void adoptDDSTexture(ECOLOR_FORMAT loaded);

			//! create texture buffer needed for lock/unlock, without content
			bool createTextureBuffer();

			//! create views to bound texture to pipeline
			bool createViews();
		};
	}
}

#endif
#endif
#endif