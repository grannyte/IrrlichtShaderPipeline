// Copyright (C) 2002-2009 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#include "CD3D11Driver.h"
#include "CDXGIFormats.h"
#include "CD3D11Texture.h"
#include "CD3D11CallBridge.h"
#include "os.h"

#include "CImage.h"
#include "CColorConverter.h"
#include "DDSTextureLoader.h"
#include "CD3DAllocTrace.h"
#include "CDriverProfile.h"
#include <iostream>

namespace irr
{
	namespace video
	{
		//! compute-writable 3D texture constructor
			CD3D11Texture::CD3D11Texture(CD3D11Driver* driver, const core::vector3d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format, u32 mipLevels)
				: ITexture(name), Texture(0), TextureBuffer(0),
				Device(0), Context(0), Driver(driver),
				SRView(0), UAView(0),
				TextureDimension(D3D11_RESOURCE_DIMENSION_TEXTURE3D),
				MipLevelLocked(0), NumberOfMipLevels(mipLevels ? mipLevels : 1), ArraySliceLocked(0), NumberOfArraySlices(1),
				SampleCount(1), SampleQuality(0),
				LastMapDirection((D3D11_MAP)0), dsView(0),
				HardwareMipMaps(false)
			{
				TextureType = ETT_3D;
				DriverType = EDT_DIRECT3D11;
				OriginalSize = Size = core::dimension2d<u32>(size.X, size.Y);
				ColorFormat = format;
				IsUnorderedAccess = true;
				MipMaps = NumberOfMipLevels > 1;

				Device = driver->getExposedVideoData().D3D11.D3DDev11;
				if (!Device)
					return;
				Device->AddRef();
				Device->GetImmediateContext(&Context);

				const DXGI_FORMAT d3dformat = driver->getD3DFormatFromColorFormat(format);
				D3D11_TEXTURE3D_DESC desc;
				ZeroMemory(&desc, sizeof(desc));
				desc.Width = size.X;
				desc.Height = size.Y;
				desc.Depth = size.Z;
				desc.MipLevels = NumberOfMipLevels;
				desc.Format = getCastableFormat(d3dformat);
				desc.Usage = D3D11_USAGE_DEFAULT;
				desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
				ID3D11Texture3D* tex3d = 0;
				if (FAILED(Device->CreateTexture3D(&desc, 0, &tex3d)))
				{
					os::Printer::log("CD3D11Texture: could not create 3D UAV texture", name, ELL_ERROR);
					return;
				}
				Texture = tex3d;

				D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
				ZeroMemory(&srvDesc, sizeof(srvDesc));
				srvDesc.Format = d3dformat;
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
				srvDesc.Texture3D.MipLevels = NumberOfMipLevels;
				srvDesc.Texture3D.MostDetailedMip = 0;
				if (FAILED(Device->CreateShaderResourceView(Texture, &srvDesc, &SRView)))
				{
					os::Printer::log("CD3D11Texture: could not create 3D SRV", name, ELL_ERROR);
					return;
				}

				for (u32 m = 0; m < NumberOfMipLevels; ++m)
				{
					D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc;
					ZeroMemory(&uavDesc, sizeof(uavDesc));
					uavDesc.Format = d3dformat;
					uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
					uavDesc.Texture3D.MipSlice = m;
					uavDesc.Texture3D.FirstWSlice = 0;
					uavDesc.Texture3D.WSize = core::max_(size.Z >> m, 1u);
					ID3D11UnorderedAccessView* view = 0;
					if (FAILED(Device->CreateUnorderedAccessView(Texture, &uavDesc, &view)))
						os::Printer::log("CD3D11Texture: could not create 3D UAV", name, ELL_ERROR);
					MipUAViews.push_back(view);
				}
			}

			ID3D11UnorderedAccessView* CD3D11Texture::getUnorderedAccessView(u32 mipSlice) const
			{
				if (!MipUAViews.empty())
					return mipSlice < MipUAViews.size() ? MipUAViews[mipSlice] : 0;
				return mipSlice == 0 ? UAView : 0;
			}

		CD3D11Texture::CD3D11Texture(CD3D11Texture* texture, const STextureViewDesc& desc)
			: ITexture(texture->getName().getPath()), Texture(texture->Texture), TextureBuffer(0),
			Device(texture->Device), Context(texture->Context), Driver(texture->Driver),
			Owner(const_cast<CD3D11Texture*>(texture->getOwner())),
			FirstMip(texture->FirstMip + desc.FirstMip), FirstSlice(texture->FirstSlice + desc.FirstSlice),
			SRView(0), UAView(0), TextureDimension(texture->TextureDimension),
			MipLevelLocked(0), NumberOfMipLevels(desc.MipCount), ArraySliceLocked(0), NumberOfArraySlices(desc.SliceCount),
			SampleCount(1), SampleQuality(0),
			LastMapDirection((D3D11_MAP)0), dsView(0),
			HardwareMipMaps(false)
		{
			Owner->grab();
			Texture->AddRef();
			Device->AddRef();
			Context->AddRef();

			DriverType = EDT_DIRECT3D11;
			TextureType = desc.Type;
			if (TextureType == ETT_3D)
				NumberOfArraySlices = core::max_(desc.SliceCount >> desc.FirstMip, 1u);
			OriginalSize = Size = core::dimension2d<u32>(core::max_(texture->Size.Width >> desc.FirstMip, 1u),
				core::max_(texture->Size.Height >> desc.FirstMip, 1u));
			MipMaps = NumberOfMipLevels > 1;
			ColorFormat = desc.Format;
			HasAlpha = texture->HasAlpha;
			IsRenderTarget = texture->IsRenderTarget;
			IsDepthStencil = texture->IsDepthStencil;
			Pitch = texture->Pitch >> desc.FirstMip;

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
			texture->SRView->GetDesc(&srvDesc);
			if (ColorFormat != texture->ColorFormat)
			{
				const bool sampledOnly = srvDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || srvDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
				srvDesc.Format = Driver->getD3DFormatFromColorFormat(ColorFormat);
				if (sampledOnly)
					srvDesc.Format = getSampledDXGIFormat(srvDesc.Format);
			}
			if (TextureType == ETT_3D)
			{
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
				srvDesc.Texture3D = { FirstMip, NumberOfMipLevels };
			}
			// A plain cube view starts at slice 0. Another cube takes the array kind, which a shader reads as TextureCube too.
			else if (TextureType == ETT_CUBE && !FirstSlice)
			{
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
				srvDesc.TextureCube = { FirstMip, NumberOfMipLevels };
			}
			else if (TextureType == ETT_CUBE || TextureType == ETT_CUBE_ARRAY)
			{
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
				srvDesc.TextureCubeArray = { FirstMip, NumberOfMipLevels, FirstSlice, NumberOfArraySlices / 6 };
			}
			// The same for one slice of an array and Texture2D.
			else if (TextureType == ETT_2D && Owner->NumberOfArraySlices == 1)
			{
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				srvDesc.Texture2D = { FirstMip, NumberOfMipLevels };
			}
			else
			{
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
				srvDesc.Texture2DArray = { FirstMip, NumberOfMipLevels, FirstSlice, NumberOfArraySlices };
			}
			const HRESULT hr = Device->CreateShaderResourceView(Texture, &srvDesc, &SRView);
			if (FAILED(hr))
				logFormatError(hr, "Could not create a texture view");
		}

			//! rendertarget constructor
		CD3D11Texture::CD3D11Texture(CD3D11Driver* driver, const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format, u32 arraySlices,
			u32 sampleCount, u32 sampleQuality, bool unorderedAccess, E_TEXTURE_TYPE type, u32 mipLevels)
			: ITexture(name), Texture(0), TextureBuffer(0),
			Device(0), Context(0), Driver(driver),
			SRView(0), UAView(0),
			TextureDimension(D3D11_RESOURCE_DIMENSION_TEXTURE2D),
			MipLevelLocked(0), NumberOfMipLevels(0), ArraySliceLocked(0), NumberOfArraySlices(arraySlices),
			SampleCount(sampleCount), SampleQuality(sampleQuality),
			LastMapDirection((D3D11_MAP)0), dsView(0),
			HardwareMipMaps(false)

		{
#ifdef _DEBUG
			setDebugName("CD3D11Texture");
#endif
			TextureType = arraySlices > 1 ? ETT_2D_ARRAY : ETT_2D;
			if (type == ETT_3D)
			{
				TextureType = ETT_3D;
				TextureDimension = D3D11_RESOURCE_DIMENSION_TEXTURE3D;
			}
			else if (type == ETT_CUBE && arraySlices == 6)
				TextureType = ETT_CUBE;
			else if (type == ETT_CUBE_ARRAY && arraySlices % 6 == 0 && arraySlices > 0)
				TextureType = ETT_CUBE_ARRAY;
			else if (type == ETT_CUBE || type == ETT_CUBE_ARRAY)
				os::Printer::log("ETT_CUBE(_ARRAY) needs arraySlices a multiple of 6, falling back to ETT_2D_ARRAY", ELL_WARNING);
			DriverType = EDT_DIRECT3D11;
			OriginalSize = size;
			Size = size;
			IsRenderTarget = true;
			IsUnorderedAccess = unorderedAccess;
			MipMaps = false;

			Device = driver->getExposedVideoData().D3D11.D3DDev11;
			if (Device)
			{
				Device->AddRef();
				// Stays the IMMEDIATE context: lock() maps a staging copy, which is only legal
				// there. The initial upload picks its own context -- see copyTexture().
				Device->GetImmediateContext(&Context);
			}

			createRenderTarget(format, mipLevels);
		}

		//! tiled constructor
		CD3D11Texture::CD3D11Texture(CD3D11Driver* driver, const core::dimension2d<u32>& size, const io::path& name,
			ECOLOR_FORMAT format, u32 mipLevels, u32 arraySlices, bool renderTarget, STiledTextureTag)
			: ITexture(name), Texture(0), TextureBuffer(0),
			Device(0), Context(0), Driver(driver),
			SRView(0), UAView(0),
			TextureDimension(D3D11_RESOURCE_DIMENSION_TEXTURE2D),
			MipLevelLocked(0), NumberOfMipLevels(mipLevels), ArraySliceLocked(0),
			NumberOfArraySlices(arraySlices ? arraySlices : 1),
			SampleCount(1), SampleQuality(0),
			LastMapDirection((D3D11_MAP)0), dsView(0),
			HardwareMipMaps(false)
		{
#ifdef _DEBUG
			setDebugName("CD3D11Texture");
#endif
			TextureType = NumberOfArraySlices > 1 ? ETT_2D_ARRAY : ETT_2D;
			DriverType = EDT_DIRECT3D11;
			OriginalSize = Size = size;
			IsRenderTarget = renderTarget;
			IsUnorderedAccess = false;
			ColorFormat = (format == ECF_UNKNOWN) ? ECF_A8R8G8B8 : format;

			Device = driver->getExposedVideoData().D3D11.D3DDev11;
			if (!Device)
				return;
			Device->AddRef();
			Device->GetImmediateContext(&Context);

			// The channel order createTexture() / createRenderTarget() would pick: a sampled-only
			// texture stores B8G8R8A8 (what ECF_A8R8G8B8 is in memory), a render target R8G8B8A8.
			DXGI_FORMAT d3dformat = Driver->getD3DFormatFromColorFormat(ColorFormat);
			if (!renderTarget)
				d3dformat = getSampledDXGIFormat(d3dformat);
			setPitch(d3dformat);

			D3D11_TEXTURE2D_DESC desc;
			ZeroMemory(&desc, sizeof(desc));
			desc.Width = size.Width;
			desc.Height = size.Height;
			desc.MipLevels = mipLevels; // 0: the full chain
			desc.ArraySize = NumberOfArraySlices;
			desc.Format = getCastableFormat(d3dformat);
			desc.SampleDesc.Count = 1;
			desc.Usage = D3D11_USAGE_DEFAULT;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | (renderTarget ? D3D11_BIND_RENDER_TARGET : 0);
			desc.MiscFlags = D3D11_RESOURCE_MISC_TILED;

			HRESULT hr = Device->CreateTexture2D(&desc, NULL, (ID3D11Texture2D**)&Texture);
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not create tiled texture");
				return;
			}
			((ID3D11Texture2D*)Texture)->GetDesc(&desc);
			NumberOfMipLevels = desc.MipLevels;
			MipMaps = NumberOfMipLevels > 1;
			if (!createViews())
			{
				// Without its views the texture is of no use: the driver looks at getTextureResource().
				Texture->Release();
				Texture = 0;
				return;
			}
			Tiled = std::make_unique<STiledTextureRecord>();
		}

		//! constructor
		CD3D11Texture::CD3D11Texture(IImage* image, CD3D11Driver* driver,
			u32 flags, const io::path& name, u32 arraySlices, void* mipmapData)
			: ITexture(name), Texture(0), TextureBuffer(0),
			Device(0), Context(0), Driver(driver),
			SRView(0), UAView(0),
			TextureDimension(D3D11_RESOURCE_DIMENSION_TEXTURE2D),
			LastMapDirection((D3D11_MAP)0), dsView(0), MipLevelLocked(0), NumberOfMipLevels(0),
			ArraySliceLocked(0), NumberOfArraySlices(arraySlices), SampleCount(1), SampleQuality(0),
			HardwareMipMaps(false)
		{
#ifdef _DEBUG
			setDebugName("CD3D11Texture");
#endif
			TextureType = ETT_2D;

			DriverType = EDT_DIRECT3D11;
			MipMaps = Driver->getTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS);
			OriginalSize = image->getDimension();
			IsRenderTarget = false;
			Device = driver->getExposedVideoData().D3D11.D3DDev11;
			if (Device)
			{
				Device->AddRef();
				// Stays the IMMEDIATE context: lock() maps a staging copy, which is only legal
				// there. The initial upload picks its own context -- see copyTexture().
				Device->GetImmediateContext(&Context);
			}

			// A raw .dds file: block-compressed, a wide uncompressed format, a cube map, an array or
			// a volume. The loader hands over the whole file (see CImageLoaderDDS) and
			// DDSTextureLoader parses it, creating the resource with every mip, face and slice, plus
			// its shader resource view. A plain 2D uncompressed .dds arrives as pixels like any other
			// image and takes the createTexture() path below.
			if (image && image->isCompressed())
			{
				CreateDDSTextureFromMemory(
					Device,
					(byte*)image->lock(),
					((CImage*)image)->CompressedSize,
					&Texture,
					&SRView,
					0
				);
				image->unlock();

				// CreateDDSTextureFromMemory leaves Texture untouched on failure.
				if (!Texture)
				{
					os::Printer::log("Could not load .dds texture", name, ELL_ERROR);
					return;
				}

				adoptDDSTexture(image->getColorFormat());
			}
			else if (image)
			{
				Size = image->getDimension();
				if (createTexture(flags, image))
				{
					if (!image->isCompressed() && copyTexture(image))
						regenerateMipMapLevels(mipmapData);
				}
				else
					os::Printer::log("Could not create Direct3D11 Texture.", ELL_WARNING);
			}
		}
		CD3D11Texture::CD3D11Texture(const core::array<ITexture*>* surfaces, CD3D11Driver* driver,
			u32 flags, const io::path& name, E_TEXTURE_TYPE Type, u32 arraySlices, void* mipmapData)
			: ITexture(name), Texture(0), TextureBuffer(0),
			Device(0), Context(0), Driver(driver),
			SRView(0), UAView(0),
			TextureDimension(D3D11_RESOURCE_DIMENSION_TEXTURE2D),
			LastMapDirection((D3D11_MAP)0), dsView(0), MipLevelLocked(0), NumberOfMipLevels(0),
			ArraySliceLocked(0), NumberOfArraySlices(arraySlices), SampleCount(1), SampleQuality(0), HardwareMipMaps(false)
		{
			DriverType = EDT_DIRECT3D11;
			OriginalSize = surfaces->operator[](0)->getOriginalSize();
			IsRenderTarget = false;
#ifdef _DEBUG
			setDebugName("CD3D11Texture");
#endif
			TextureType = Type;

			MipMaps = Driver->getTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS);

			Device = driver->getExposedVideoData().D3D11.D3DDev11;

			ColorFormat = (*surfaces)[0]->getColorFormat();
			if (!((CD3D11Texture*)(*surfaces)[0])->HardwareMipMaps)
				NumberOfMipLevels = ((CD3D11Texture*)(*surfaces)[0])->NumberOfMipLevels;

			if (Device)
			{
				Device->AddRef();
				// Stays the IMMEDIATE context: lock() maps a staging copy, which is only legal
				// there. The initial upload picks its own context -- see copyTexture().
				Device->GetImmediateContext(&Context);
			}

			// Load a dds file
			if (core::hasFileExtension(name, "dds"))
			{
			}

			if (surfaces)
			{
				Size = surfaces->operator[](0)->getSize();
				{
					core::stringc m = "CD3D11Texture[array]: begin ";
					m += core::stringc(Size.Width); m += "x"; m += core::stringc(Size.Height);
					m += " slices="; m += core::stringc((u32)surfaces->size());
					m += " mips="; m += core::stringc(NumberOfMipLevels);
					os::Printer::log(m.c_str(), ELL_DEBUG);
				}
				if (createTexture(flags, 0))
				{
					os::Printer::log("CD3D11Texture[array]: main texture created", ELL_DEBUG);

					// GPU to GPU per subresource, like D3D12; no staging copies.
					for (u32 i = 0; i < surfaces->size(); ++i)
					{
						CD3D11Texture* stex = (CD3D11Texture*)surfaces->operator[](i);
						if (!stex->Texture)
						{
							os::Printer::log("CD3D11Texture[array]: slice has no texture", core::stringc(i), ELL_WARNING);
							continue;
						}
						if (TextureType == ETT_3D || TextureType == ETT_3D_ARRAY)
						{
							// A volume has one subresource per level: the slices are depths of it.
							Context->CopySubresourceRegion(Texture, 0, 0, 0, i, stex->Texture, 0, NULL);
							continue;
						}
						const u32 mips = core::min_(NumberOfMipLevels, stex->NumberOfMipLevels);
						for (u32 k = 0; k < mips; ++k)
							Context->CopySubresourceRegion(Texture, D3D11CalcSubresource(k, i, NumberOfMipLevels), 0, 0, 0,
								stex->Texture, D3D11CalcSubresource(k, 0, stex->NumberOfMipLevels), NULL);
					}

					os::Printer::log("CD3D11Texture[array]: regenerating mipmaps", ELL_DEBUG);
					regenerateMipMapLevels(mipmapData);
					os::Printer::log("CD3D11Texture[array]: done", ELL_DEBUG);
				}
				else
					os::Printer::log("Could not create Direct3D11 Texture.", ELL_WARNING);
			}
		}

		CD3D11Texture::CD3D11Texture(const core::array<IImage*>& images, CD3D11Driver* driver, const io::path& name)
			: ITexture(name), Texture(0), TextureBuffer(0),
			Device(0), Context(0), Driver(driver),
			SRView(0), UAView(0),
			TextureDimension(D3D11_RESOURCE_DIMENSION_TEXTURE2D),
			LastMapDirection((D3D11_MAP)0), dsView(0), MipLevelLocked(0), NumberOfMipLevels(0),
			ArraySliceLocked(0), NumberOfArraySlices(images.size()), SampleCount(1), SampleQuality(0), HardwareMipMaps(false)
		{
#ifdef _DEBUG
			setDebugName("CD3D11Texture");
#endif
			DriverType = EDT_DIRECT3D11;
			TextureType = ETT_2D_ARRAY;
			IsRenderTarget = false;
			Device = driver->getExposedVideoData().D3D11.D3DDev11;
			if (!Device || images.size() == 0)
				return;
			Device->AddRef();
			Device->GetImmediateContext(&Context);

			core::array<const byte*> bytes;
			core::array<size_t> sizes;
			for (u32 i = 0; i < images.size(); ++i)
			{
				bytes.push_back((const byte*)images[i]->lock());
				sizes.push_back(((CImage*)images[i])->CompressedSize);
			}
			CreateDDSTextureArrayFromMemory(Device, images.size(), bytes.const_pointer(), sizes.const_pointer(), &Texture, &SRView);
			for (u32 i = 0; i < images.size(); ++i)
				images[i]->unlock();

			if (!Texture)
			{
				os::Printer::log("Could not create .dds texture array", name, ELL_ERROR);
				return;
			}
			adoptDDSTexture(images[0]->getColorFormat());
		}

		void CD3D11Texture::adoptDDSTexture(ECOLOR_FORMAT loaded)
		{
			Texture->GetType(&TextureDimension);
			DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
			if (TextureDimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D)
			{
				D3D11_TEXTURE3D_DESC desc;
				((ID3D11Texture3D*)Texture)->GetDesc(&desc);
				NumberOfMipLevels = desc.MipLevels;
				Size.Width = desc.Width;
				Size.Height = desc.Height;
				NumberOfArraySlices = 1;
				TextureType = ETT_3D;
				format = desc.Format;
			}
			else
			{
				D3D11_TEXTURE2D_DESC desc;
				((ID3D11Texture2D*)Texture)->GetDesc(&desc);
				NumberOfMipLevels = desc.MipLevels;
				Size.Width = desc.Width;
				Size.Height = desc.Height;
				NumberOfArraySlices = desc.ArraySize;
				const bool cube = (desc.MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) != 0;
				TextureType = cube ? ((desc.ArraySize > 6) ? ETT_CUBE_ARRAY : ETT_CUBE) :
					((desc.ArraySize > 1) ? ETT_2D_ARRAY : ETT_2D);
				format = desc.Format;
			}
			OriginalSize = Size;
			MipMaps = NumberOfMipLevels > 1;
			HardwareMipMaps = false;

			// The resource may be typeless, the view is not.
			if (SRView)
			{
				D3D11_SHADER_RESOURCE_VIEW_DESC desc;
				SRView->GetDesc(&desc);
				format = desc.Format;
			}

			// The loader's format wins where DXGI cannot tell: DXT2/DXT4 (premultiplied alpha)
			// share BC2/BC3 with DXT3/DXT5.
			ColorFormat = Driver->getColorFormatFromD3DFormat(format);
			if (loaded == ECF_DXT2 || loaded == ECF_DXT4)
				ColorFormat = loaded;
			HasAlpha = IImage::hasAlphaFormat(ColorFormat);

			// This path bypasses createTexture(), which is what normally sets Pitch.
			setPitch(format);
		}

		//! destructor
		CD3D11Texture::~CD3D11Texture()
		{
			// Bridges cache raw ITexture* per slot; a leftover entry is dereferenced on the next draw.
			CD3D11CallBridge::invalidateTextureBindingEverywhere(this);

			if (Tiled)
				Tiled->release();

			for (const STargetView& view : TargetViews)
				view.View->Release();

			if (SRView)
				SRView->Release();

			if (ResolvedSRView)
				ResolvedSRView->Release();

			if (ResolvedTexture)
				ResolvedTexture->Release();

			if (UAView)
				UAView->Release();

			for (u32 i = 0; i < MipUAViews.size(); ++i)
				if (MipUAViews[i])
					MipUAViews[i]->Release();
			MipUAViews.clear();

			if (Texture)
				Texture->Release();

			if (TextureBuffer)
				TextureBuffer->Release();

			if (Context)
				Context->Release();

			if (Device)
				Device->Release();

			if (Owner)
				Owner->drop();
		}

		ID3D11View* CD3D11Texture::getTargetView(u32 mip, u32 firstSlice, u32 sliceCount, u32 readOnly)
		{
			if (!Texture || !Device)
				return 0;
			std::lock_guard<std::mutex> lock(TargetViewMutex); // deferred contexts ask as well
			for (const STargetView& view : TargetViews)
				if (view.Mip == mip && view.FirstSlice == firstSlice && view.SliceCount == sliceCount && view.ReadOnly == readOnly)
					return view.View;

			const STargetView part = { mip, firstSlice, sliceCount, readOnly, 0 };
			mip += FirstMip;
			firstSlice += FirstSlice;
			// The array views keep an array dimension for a single slice too: the resource is an array.
			const bool array = getOwner()->TextureType != ETT_2D && TextureType != ETT_3D;
			ID3D11View* view = 0;
			HRESULT hr;
			if (IsDepthStencil)
			{
				D3D11_DEPTH_STENCIL_VIEW_DESC desc = {};
				desc.Flags = readOnly;
				desc.Format = ColorFormat == ECF_DF32S8 ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT : ColorFormat == ECF_D32 ? DXGI_FORMAT_D32_FLOAT :
					ColorFormat == ECF_D24S8 ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_D16_UNORM;
				if (array && SampleCount > 1)
				{
					desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY;
					desc.Texture2DMSArray = { firstSlice, sliceCount };
				}
				else if (array)
				{
					desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
					desc.Texture2DArray = { mip, firstSlice, sliceCount };
				}
				else if (SampleCount > 1)
					desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
				else
				{
					desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
					desc.Texture2D.MipSlice = mip;
				}
				ID3D11DepthStencilView* depth = 0;
				hr = Device->CreateDepthStencilView(Texture, &desc, &depth);
				view = depth;
			}
			else
			{
				D3D11_RENDER_TARGET_VIEW_DESC desc = {};
				desc.Format = Driver->getD3DFormatFromColorFormat(ColorFormat);
				if (TextureType == ETT_3D)
				{
					desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
					desc.Texture3D = { mip, firstSlice, sliceCount };
				}
				else if (array && SampleCount > 1)
				{
					desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
					desc.Texture2DMSArray = { firstSlice, sliceCount };
				}
				else if (array)
				{
					desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
					desc.Texture2DArray = { mip, firstSlice, sliceCount };
				}
				else if (SampleCount > 1)
					desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
				else
				{
					desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
					desc.Texture2D.MipSlice = mip;
				}
				ID3D11RenderTargetView* color = 0;
				hr = Device->CreateRenderTargetView(Texture, &desc, &color);
				view = color;
			}
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not create render target view");
				return 0;
			}
			TargetViews.push_back(part);
			TargetViews.back().View = view;
			return view;
		}

		//! return shader resource view
		ID3D11ShaderResourceView* CD3D11Texture::getShaderResourceView(ID3D11DeviceContext* context) const
		{
			// A multisampled target is read through its resolved twin, refreshed on every bind:
			// there is no "changed since the last resolve" tracking, as on the D3D12 side.
			if (ResolvedSRView && ResolvedTexture)
			{
				context->ResolveSubresource(ResolvedTexture, 0, Texture, 0, ResolveFormat);
				return ResolvedSRView;
			}

			// A mipped render target is regenerated by its owner (regenerateMipMapLevels), not on every bind.
			return SRView;
		}

		//! return unordered access view (compute-writable textures only, see IsUnorderedAccess)
		ID3D11UnorderedAccessView* CD3D11Texture::getUnorderedAccessView() const
		{
			return UAView;
		}

		//! lock function
		void* CD3D11Texture::lock(E_TEXTURE_LOCK_MODE mode, u32 mipmapLevel)
		{
			bool ronly;
			if (mode == ETLM_READ_ONLY)
				ronly = true;
			else
				ronly = false;
			return lock(ronly, mipmapLevel, 0);
		}

		void* CD3D11Texture::lock(bool readOnly, u32 mipmapLevel, u32 arraySlice)
		{
			if (Owner)
			{
				const u32 slice = arraySlice + mipmapLevel / NumberOfMipLevels;
				const u32 level = mipmapLevel % NumberOfMipLevels;
				if (slice >= NumberOfArraySlices)
					return 0;
				void* const data = Owner->lock(readOnly, FirstMip + level, FirstSlice + slice);
				Pitch = Owner->Pitch;
				return data;
			}
			if (!Texture || !createTextureBuffer())
				return 0;

			HRESULT hr = S_OK;

			// Record mip level locked to use in unlock
			MipLevelLocked = mipmapLevel;
			ArraySliceLocked = arraySlice;

			// set map direction
			if (readOnly)
				LastMapDirection = D3D11_MAP_READ;
			else
				LastMapDirection = (D3D11_MAP)(D3D11_MAP_READ | D3D11_MAP_WRITE);

			// if read, and this is a render target texture (i.ex.: GPU will write data to texture)
			// shall sync data from main texture to texture buffer
			if ((IsRenderTarget == true) && (LastMapDirection & D3D11_MAP_READ))
			{
				Context->CopyResource(TextureBuffer, Texture);
			}
			const u64 mapStart = profile::on() ? profile::nowNs() : 0;
			if (TextureType == ETT_3D)
			{
				D3D11_MAPPED_SUBRESOURCE mappedData;
				ZeroMemory(&mappedData, sizeof(D3D11_MAPPED_SUBRESOURCE));

				hr = Context->Map(TextureBuffer,
					D3D11CalcSubresource(0,		// mip level to lock
						0,		// array slice (only 1 slice for now)
						NumberOfMipLevels),
					LastMapDirection, 							// direction to map
					0,
					&mappedData);								// mapped result
				if (mapStart)
					profile::syncWait(EDSS_TEXTURE_READBACK, profile::nowNs() - mapStart);

				Pitch = mappedData.RowPitch;
				return ((char*)mappedData.pData) + mappedData.DepthPitch * arraySlice;
			}
			// Map texture buffer
			D3D11_MAPPED_SUBRESOURCE mappedData;
			MapArraySlice(hr, mipmapLevel, arraySlice, mappedData, LastMapDirection, TextureBuffer);							// mapped result
			if (mapStart)
				profile::syncWait(EDSS_TEXTURE_READBACK, profile::nowNs() - mapStart);

			if (FAILED(hr))
			{
				// print every single variable to find out what is wrong

				logFormatError(hr, "Could not map texture buffer");

				if (hr == DXGI_ERROR_DEVICE_REMOVED)
				{

					HRESULT hremove = S_OK;
					hremove = Device->GetDeviceRemovedReason();
					logFormatError(hremove, "Device removed reason");
				}
				return NULL;
			}

			Pitch = mappedData.RowPitch;
			DPitch = mappedData.DepthPitch;
			return mappedData.pData;
		}

		void CD3D11Texture::MapArraySlice(HRESULT& hr, const irr::u32& mipmapLevel, const irr::u32& arraySlice, D3D11_MAPPED_SUBRESOURCE& mappedData, D3D11_MAP MapDirection, ID3D11Resource* LocalTextureBuffer)
		{
				hr = Context->Map(LocalTextureBuffer,
				D3D11CalcSubresource(mipmapLevel,		// mip level to lock
					arraySlice,		// array slice (only 1 slice for now)
					NumberOfMipLevels), 	// number of mip levels
				MapDirection, 							// direction to map
				0,
				&mappedData);
		}

		//! unlock function
		void CD3D11Texture::unlock()
		{
			if (Owner)
				Owner->unlock();
			if (!Texture || Owner)
				return;

			// unlock texture buffer
			if (TextureType == ETT_3D)
			{
				Context->Unmap(TextureBuffer, 0);
			}
			else if (TextureBuffer != NULL)
			{
				Context->Unmap(TextureBuffer, D3D11CalcSubresource(MipLevelLocked, ArraySliceLocked, NumberOfMipLevels));
			}
			// copy texture buffer to main texture ONLY if buffer was write
			if (LastMapDirection & D3D11_MAP_WRITE)
			{
				Context->CopyResource(Texture, TextureBuffer);
				if (MipLevelLocked == 0)
					LevelZeroWritten = true;
			}
			TextureBuffer->Release();
			TextureBuffer = NULL;
		}

		u32 CD3D11Texture::getNumberOfArraySlices() const
		{
			return NumberOfArraySlices;
		}

		//! Regenerates the mip map levels of the texture. Useful after locking and
		//! modifying the texture
		void CD3D11Texture::regenerateMipMapLevels(void* mipmapData)
		{
			if (Owner)
			{
				os::Printer::log("CD3D11Texture::regenerateMipMapLevels: not for a view, only for the texture it shows", ELL_ERROR);
				return;
			}
			// Runs straight after the upload, so it follows the same rule: the creating driver's
			// context, not the immediate one. GenerateMips is legal on a deferred context, and
			// using the immediate one here would race it from the recording thread.
			ID3D11DeviceContext* mipContext = Driver ? Driver->getContext() : Context;
			if (SRView && HardwareMipMaps && mipContext)
				mipContext->GenerateMips(SRView);
			else if (LevelZeroWritten && NumberOfMipLevels > 1)
				rebuildMipLevels();
			LevelZeroWritten = false;
		}

		void CD3D11Texture::rebuildMipLevels()
		{
			if (!Texture || !Context || !Device || TextureType == ETT_3D || TextureType == ETT_3D_ARRAY)
				return;

			D3D11_TEXTURE2D_DESC desc;
			static_cast<ID3D11Texture2D*>(Texture)->GetDesc(&desc);
			if (desc.MiscFlags & D3D11_RESOURCE_MISC_TILED)
				return; // its mips are the caller's, any of their tiles may be unmapped
			if (SRView) // the resource may be typeless
			{
				D3D11_SHADER_RESOURCE_VIEW_DESC view;
				SRView->GetDesc(&view);
				desc.Format = view.Format;
			}
			if (!Driver->querySupportForColorFormat(desc.Format, D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
			{
				os::Printer::log("CD3D11Texture::regenerateMipMapLevels: not possible for this format, the smaller levels keep "
					"their content", getName().getPath(), ELL_WARNING);
				return;
			}

			desc.Usage = D3D11_USAGE_DEFAULT;
			desc.CPUAccessFlags = 0;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
			desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
			ID3D11Texture2D* chain = 0;
			ID3D11ShaderResourceView* chainView = 0;
			HRESULT hr = Device->CreateTexture2D(&desc, NULL, &chain);
			if (SUCCEEDED(hr))
				hr = Device->CreateShaderResourceView(chain, NULL, &chainView);
			if (SUCCEEDED(hr))
			{
				// The immediate context, as unlock(): the levels follow the texels it uploaded.
				for (u32 slice = 0; slice < desc.ArraySize; ++slice)
				{
					const UINT level0 = D3D11CalcSubresource(0, slice, desc.MipLevels);
					Context->CopySubresourceRegion(chain, level0, 0, 0, 0, Texture, level0, NULL);
				}
				Context->GenerateMips(chainView);
				for (u32 slice = 0; slice < desc.ArraySize; ++slice)
					for (u32 level = 1; level < desc.MipLevels; ++level)
					{
						const UINT subresource = D3D11CalcSubresource(level, slice, desc.MipLevels);
						Context->CopySubresourceRegion(Texture, subresource, 0, 0, 0, chain, subresource, NULL);
					}
			}
			else
				logFormatError(hr, "Could not create the temporary texture for mip generation");

			if (chainView)
				chainView->Release();
			if (chain)
				chain->Release();
		}

		void CD3D11Texture::regenerateMipMapLevels(u32 firstSlice, u32 sliceCount)
		{
			if (!HardwareMipMaps)
			{
				regenerateMipMapLevels();
				return;
			}

			// Same context as the whole-texture overload above.
			ID3D11DeviceContext* mipContext = Driver ? Driver->getContext() : Context;
			if (!SRView || !HardwareMipMaps || !mipContext || !Device || TextureType == ETT_3D || TextureType == ETT_3D_ARRAY)
				return;
			if (sliceCount == 0 || firstSlice >= NumberOfArraySlices || sliceCount > NumberOfArraySlices - firstSlice)
			{
				os::Printer::log("CD3D11Texture::regenerateMipMapLevels: slice range out of bounds", getName().getPath(), ELL_WARNING);
				return;
			}

			// GenerateMips covers the view's slices only, so a view over the range limits it to them.
			D3D11_SHADER_RESOURCE_VIEW_DESC mainDesc;
			SRView->GetDesc(&mainDesc);
			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
			ZeroMemory(&srvDesc, sizeof(srvDesc));
			srvDesc.Format = mainDesc.Format;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
			srvDesc.Texture2DArray.MostDetailedMip = 0;
			srvDesc.Texture2DArray.MipLevels = NumberOfMipLevels;
			srvDesc.Texture2DArray.FirstArraySlice = firstSlice;
			srvDesc.Texture2DArray.ArraySize = sliceCount;
			ID3D11ShaderResourceView* rangeView = 0;
			const HRESULT hr = Device->CreateShaderResourceView(Texture, &srvDesc, &rangeView);
			if (FAILED(hr) || !rangeView)
			{
				logFormatError(hr, "Could not create the slice-range view for mip generation");
				return;
			}
			mipContext->GenerateMips(rangeView);
			rangeView->Release();
		}

		void CD3D11Texture::createRenderTarget(const ECOLOR_FORMAT format, u32 mipLevels)
		{
			HRESULT hr = S_OK;

			// are texture size restrictions there ?
			if (!Driver->queryFeature(EVDF_TEXTURE_NPOT))
			{
				if (Size != OriginalSize)
					os::Printer::log("RenderTarget size has to be a power of two", ELL_INFORMATION);
			}

			Size = Size.getOptimalSize(!Driver->queryFeature(EVDF_TEXTURE_NPOT), !Driver->queryFeature(EVDF_TEXTURE_NSQUARE), true, Driver->getMaxTextureSize().Width);

			DXGI_FORMAT d3dformat = Driver->getD3DColorFormat();

			if (ColorFormat == ECF_UNKNOWN)
			{
				// get irrlicht format from backbuffer
				// (This will get overwritten by the custom format if it is provided, else kept.)
				ColorFormat = Driver->getColorFormat();
				setPitch(d3dformat);

				// Use color format if provided.
				if (format != ECF_UNKNOWN)
				{
					ColorFormat = format;
					d3dformat = Driver->getD3DFormatFromColorFormat(format);
					setPitch(d3dformat); // This will likely set pitch to 0 for now.
				}
			}
			else
			{
				d3dformat = Driver->getD3DFormatFromColorFormat(ColorFormat);
			}

			if (d3dformat == DXGI_FORMAT_UNKNOWN)
			{
				// get irrlicht format from backbuffer
				// (This will get overwritten by the custom format if it is provided, else kept.)
				ColorFormat = Driver->getColorFormat();
				setPitch(d3dformat);

				// Use color format if provided.
				if (ColorFormat != ECF_UNKNOWN)
				{
					d3dformat = Driver->getD3DFormatFromColorFormat(ColorFormat);
					setPitch(d3dformat); // This will likely set pitch to 0 for now.
				}
				else
				{
					d3dformat = DXGI_FORMAT_R8G8B8A8_UNORM;
				}
			}
			irr::u32 bindflags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
			if (IsUnorderedAccess)
				bindflags |= D3D11_BIND_UNORDERED_ACCESS;

			if (IImage::hasAlphaFormat(ColorFormat))
				HasAlpha = true;
			switch (ColorFormat)
			{
			case ECF_D16:
			case ECF_D32:
			case ECF_D24S8:
			case ECF_DF32S8:
				bindflags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL;
				break;
			default:
				break;
			}

			// creating texture
			D3D11_TEXTURE2D_DESC desc;
			ZeroMemory(&desc, sizeof(D3D11_TEXTURE2D_DESC));
			desc.ArraySize = NumberOfArraySlices;
			desc.CPUAccessFlags = 0;
			desc.Format = getCastableFormat(d3dformat);
			desc.Usage = D3D11_USAGE_DEFAULT;
			desc.SampleDesc.Count = SampleCount;
			desc.SampleDesc.Quality = SampleQuality;
			desc.BindFlags = bindflags;

			desc.MiscFlags = 0;
			desc.MipLevels = 1;
			MipMaps = false;

			u32 longest = core::max_(Size.Width, Size.Height, TextureType == ETT_3D ? NumberOfArraySlices : 1u);
			u32 fullChain = 1;
			for (; longest > 1; longest >>= 1)
				++fullChain;

			// The mips of a depth buffer or a volume are drawn by the caller, who asks for them by number. A colour
			// target has them where GenerateMips can fill them: with one sample and an autogen format.
			UINT formatSupport = 0;
			if (TextureType == ETT_3D || (bindflags & D3D11_BIND_DEPTH_STENCIL))
				desc.MipLevels = (mipLevels > 1 && SampleCount == 1) ? core::min_(mipLevels, fullChain) : 1;
			else if (mipLevels != 1 && SampleCount == 1 && (bindflags & D3D11_BIND_RENDER_TARGET)
				&& SUCCEEDED(Device->CheckFormatSupport(d3dformat, &formatSupport))
				&& (formatSupport & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
			{
				desc.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;
				desc.MipLevels = mipLevels < fullChain ? mipLevels : 0; // 0 = full chain
				HardwareMipMaps = true;
			}

			if (TextureType == ETT_CUBE || TextureType == ETT_CUBE_ARRAY)
			{
				desc.MiscFlags |= D3D11_RESOURCE_MISC_TEXTURECUBE;
			}

			// Texture size
			desc.Width = Size.Width;
			desc.Height = Size.Height;

			if (TextureType == ETT_3D)
			{
				D3D11_TEXTURE3D_DESC volume = { Size.Width, Size.Height, NumberOfArraySlices, desc.MipLevels,
					desc.Format, D3D11_USAGE_DEFAULT, bindflags, 0, 0 };
				hr = Device->CreateTexture3D(&volume, NULL, (ID3D11Texture3D**)&Texture);
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create render target volume");
					return;
				}
				NumberOfMipLevels = desc.MipLevels;
				MipMaps = NumberOfMipLevels > 1;
				createViews();
				return;
			}

			// create texture
			hr = Device->CreateTexture2D(&desc, NULL, (ID3D11Texture2D**)&Texture);
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not create render target texture");

				return;
			}

			// Get texture description to update some fields
			((ID3D11Texture2D*)Texture)->GetDesc(&desc);
			d3dAllocTrace("rtt", getName().getPath().c_str(), desc);
			NumberOfMipLevels = desc.MipLevels;
			MipMaps = NumberOfMipLevels > 1;
			Size.Width = desc.Width;
			Size.Height = desc.Height;

			// create views
			createViews();
		}

		//! Mip level size, floored at 1 like D3D.
		static inline u32 mipExtent(u32 base, u32 level)
		{
			const u32 v = base >> level;
			return v ? v : 1;
		}

		//! Full chain length for a level 0 size.
		static u32 fullMipCount(u32 width, u32 height)
		{
			u32 levels = 1;
			while (width > 1 || height > 1)
			{
				width = width > 1 ? width >> 1 : 1;
				height = height > 1 ? height >> 1 : 1;
				++levels;
			}
			return levels;
		}

		//! The sRGB curve, for the average of downsampleBox4().
		struct SRGBTables
		{
			f32 Linear[256]; // of a byte
			u8 Encoded[4097]; // of a linear value in steps of 1/4096

			SRGBTables()
			{
				for (u32 i = 0; i < 256; ++i)
				{
					const f32 v = i / 255.f;
					Linear[i] = v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
				}
				for (u32 i = 0; i <= 4096; ++i)
				{
					const f32 v = i / 4096.f;
					Encoded[i] = (u8)(255.f * (v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f) + 0.5f);
				}
			}
		};

		//! 2x2 box average of a 4 byte per pixel level, the filter GenerateMips applies: in linear for sRGB colors.
		static void downsampleBox4(const u8* src, u32 srcW, u32 srcH, u8* dst, u32 dstW, u32 dstH, bool srgb)
		{
			static const SRGBTables tables;
			for (u32 y = 0; y < dstH; ++y)
			{
				const u32 y0 = (2 * y < srcH) ? 2 * y : srcH - 1;
				const u32 y1 = (2 * y + 1 < srcH) ? 2 * y + 1 : y0;
				for (u32 x = 0; x < dstW; ++x)
				{
					const u32 x0 = (2 * x < srcW) ? 2 * x : srcW - 1;
					const u32 x1 = (2 * x + 1 < srcW) ? 2 * x + 1 : x0;
					const u8* a = src + (y0 * srcW + x0) * 4;
					const u8* b = src + (y0 * srcW + x1) * 4;
					const u8* c = src + (y1 * srcW + x0) * 4;
					const u8* d = src + (y1 * srcW + x1) * 4;
					u8* o = dst + (y * dstW + x) * 4;
					for (u32 k = 0; k < 4; ++k)
						o[k] = (srgb && k < 3) ?
							tables.Encoded[(u32)((tables.Linear[a[k]] + tables.Linear[b[k]] + tables.Linear[c[k]] + tables.Linear[d[k]]) * 1024.f + 0.5f)] :
							(u8)((a[k] + b[k] + c[k] + d[k] + 2) >> 2);
				}
			}
		}

		//! creates the hardware texture
		bool CD3D11Texture::createTexture(u32 flags, IImage* image)
		{
			HRESULT hr = S_OK;
			if (image)
				OriginalSize = image->getDimension();

			core::dimension2d<u32> optSize = OriginalSize.getOptimalSize(!Driver->queryFeature(EVDF_TEXTURE_NPOT),
				!Driver->queryFeature(EVDF_TEXTURE_NSQUARE),
				true,
				Driver->getMaxTextureSize().Width);

			DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;

			// Color format for DX 10 driver shall be different that for DX 9
			// - B5G5R5A1 family is deprecated in DXGI, and doesn't exists in DX 10
			// - Irrlicht color format follows DX 9 (alpha first), and DX 10 is alpha last
			if (image)
			{
				format = Driver->getD3DFormatFromColorFormat(image->getColorFormat());
			}
			else if (ColorFormat != ECF_UNKNOWN)
				format = Driver->getD3DFormatFromColorFormat(ColorFormat);
			else
			{
				switch (getTextureFormatFromFlags(flags))
				{
				case ETCF_ALWAYS_16_BIT:
				case ETCF_ALWAYS_32_BIT:
					format = DXGI_FORMAT_R8G8B8A8_UNORM; break;
					break;
				case ETCF_OPTIMIZED_FOR_SPEED:
					format = DXGI_FORMAT_R8G8B8A8_UNORM;
					break;
				default:
					break;
				}
			}

			format = getSampledDXGIFormat(format);
			if (IImage::isIntegerFormat(Driver->getColorFormatFromD3DFormat(format)))
				MipMaps = false; // integers can't be averaged
			// Check hardware support for automatic mipmap support
			if (MipMaps && Driver->queryFeature(EVDF_MIP_MAP_AUTO_UPDATE))
			{
				UINT support = 0;
				Device->CheckFormatSupport(format, &support);

				if (support & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)
					HardwareMipMaps = !IImage::isCompressedFormat(Driver->getColorFormatFromD3DFormat(format));
			}

			if (TextureType == ETT_2D || TextureType == ETT_2D_ARRAY || TextureType == ETT_CUBE || TextureType == ETT_CUBE_ARRAY)
			{
				D3D11_TEXTURE2D_DESC desc;
				ZeroMemory(&desc, sizeof(D3D11_TEXTURE2D_DESC));
				desc.ArraySize = NumberOfArraySlices;
				desc.CPUAccessFlags = 0;
				desc.Format = getCastableFormat(format);
				desc.Usage = D3D11_USAGE_DEFAULT;
				desc.SampleDesc.Count = SampleCount;
				desc.SampleDesc.Quality = SampleQuality;
				desc.Width = optSize.Width;
				desc.Height = optSize.Height;
				desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

				// test if Direct3D support automatic mip map generation
				// AND creation flag is true
				if (MipMaps && image && image->hasMipMaps())
				{
					desc.MipLevels = image->getMipMapsCount();
				}
				else if (NumberOfMipLevels != 0)
				{
					desc.MipLevels = NumberOfMipLevels;
				}
				// Honour the creation flag: without it this auto-mipped every texture, forcing
				// MipLevels 0, which forbids initial data and puts the upload back on a context.
				else if (MipMaps && Driver->querySupportForColorFormat(format, D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
				{
					desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
					desc.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;
					desc.MipLevels = 0;
				}
				else
				{
					desc.MipLevels = 1;		// Set only one mip level if do not support auto mip generation
				}

				// If array size == 6, force cube texture
				if (TextureType == ETT_CUBE)
				{
					desc.MiscFlags |= D3D11_RESOURCE_MISC_TEXTURECUBE;
				}

				// If multisampled, mip levels shall be 1
				if (desc.SampleDesc.Count > 1)
				{
					desc.MiscFlags &= ~D3D11_RESOURCE_MISC_GENERATE_MIPS;
					desc.MipLevels = 1;
				}

				// Hand the pixels to CreateTexture2D when we can: it is a DEVICE call, free-threaded
				// and context-free, so a texture created while recording never touches the immediate
				// context.
				const ECOLOR_FORMAT dstFormat = Driver->getColorFormatFromD3DFormat(format);

				// Building the chain on the CPU keeps that true for auto-mipped textures too: GenerateMips
				// needs MipLevels 0, which forbids initial data and puts every loader back on the context.
				bool buildMipChain = false;
				if (image && desc.MipLevels == 0 && desc.ArraySize == 1 && (dstFormat == ECF_A8R8G8B8 || dstFormat == ECF_A8R8G8B8_SRGB)
					&& !image->isCompressedFormat(image->getColorFormat()))
				{
					desc.MipLevels = fullMipCount(desc.Width, desc.Height);
					desc.BindFlags &= ~D3D11_BIND_RENDER_TARGET;
					desc.MiscFlags &= ~D3D11_RESOURCE_MISC_GENERATE_MIPS;
					HardwareMipMaps = false;
					buildMipChain = true;
				}

				core::array<u8> initialPixels;
				core::array<D3D11_SUBRESOURCE_DATA> initialData;
				D3D11_SUBRESOURCE_DATA* initialDataPtr = NULL;
				if (image && (desc.MipLevels == 1 || buildMipChain) && !image->isCompressedFormat(image->getColorFormat()))
				{
					const u32 bpp = IImage::getBitsPerPixelFromFormat(dstFormat) / 8;
					if (bpp)
					{
						core::array<u32> offsets;
						u32 total = 0;
						for (u32 m = 0; m < desc.MipLevels; ++m)
						{
							offsets.push_back(total);
							total += mipExtent(desc.Width, m) * mipExtent(desc.Height, m) * bpp;
						}
						initialPixels.reallocate(total);
						initialPixels.set_used(total);
						image->copyToScaling(initialPixels.pointer(), desc.Width, desc.Height, dstFormat, desc.Width * bpp);

						for (u32 m = 1; m < desc.MipLevels; ++m)
							downsampleBox4(initialPixels.pointer() + offsets[m - 1], mipExtent(desc.Width, m - 1), mipExtent(desc.Height, m - 1),
								initialPixels.pointer() + offsets[m], mipExtent(desc.Width, m), mipExtent(desc.Height, m), IImage::isSRGBFormat(dstFormat));

						initialData.reallocate(desc.MipLevels);
						initialData.set_used(desc.MipLevels);
						for (u32 m = 0; m < desc.MipLevels; ++m)
						{
							initialData[m].pSysMem = initialPixels.pointer() + offsets[m];
							initialData[m].SysMemPitch = mipExtent(desc.Width, m) * bpp;
							initialData[m].SysMemSlicePitch = 0;
						}
						initialDataPtr = initialData.pointer();
						UploadedAtCreation = true;
					}
				}

				// create texture
				hr = Device->CreateTexture2D(&desc, initialDataPtr, (ID3D11Texture2D**)&Texture);
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create texture");

					return false;
				}

				((ID3D11Texture2D*)Texture)->GetDesc(&desc);
				d3dAllocTrace("texture", getName().getPath().c_str(), desc);
				NumberOfMipLevels = desc.MipLevels;
				Size.Width = desc.Width;
				Size.Height = desc.Height;
			}
			else if (TextureType == ETT_3D || TextureType == ETT_3D_ARRAY)
			{
				D3D11_TEXTURE3D_DESC desc;
				ZeroMemory(&desc, sizeof(D3D11_TEXTURE3D_DESC));
				desc.Depth = NumberOfArraySlices;
				desc.CPUAccessFlags = 0;
				desc.Format = getCastableFormat(format);
				desc.Usage = D3D11_USAGE_DEFAULT;
				desc.Width = optSize.Width;
				desc.Height = optSize.Height;
				desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

				// test if Direct3D support automatic mip map generation
				// AND creation flag is true
				if (MipMaps && Driver->querySupportForColorFormat(format, D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
				{
					desc.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;
					desc.MipLevels = 0;
				}
				else
				{
					desc.MipLevels = 1;		// Set only one mip level if do not support auto mip generation
				}

				// create texture
				hr = Device->CreateTexture3D(&desc, NULL, (ID3D11Texture3D**)&Texture);
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create texture");

					return false;
				}

				((ID3D11Texture3D*)Texture)->GetDesc(&desc);
				d3dAllocTrace("texture3d", getName().getPath().c_str(), desc);
				NumberOfMipLevels = desc.MipLevels;
				Size.Width = desc.Width;
				Size.Height = desc.Height;
			}

			// get color format
			ColorFormat = Driver->getColorFormatFromD3DFormat(format);
			HasAlpha = IImage::hasAlphaFormat(ColorFormat);

			setPitch(format);

			// create views to bound texture to pipeline
			return createViews();
		}

		//! copies the image to the texture
		bool CD3D11Texture::copyTexture(IImage* image)
		{
			// Uncompressed uploads go through UpdateSubresource instead of the staging round-trip
			// below. lock() maps a STAGING copy, which a deferred context is not allowed to do (it
			// may only Map DYNAMIC resources), so the old path could never be recorded into a
			// command list. This texture is USAGE_DEFAULT, which UpdateSubresource accepts on the
			// immediate and deferred context alike -- letting a texture be uploaded while recording.
			// Already uploaded by CreateTexture2D, which needs no context at all.
			if (UploadedAtCreation)
				return true;

			// An UpdateSubresource path on the creating driver's context was tried here and
			// REVERTED: it recorded the upload into the command list, so pixels a caller wrote
			// straight afterwards via lock() were overwritten when the list replayed.
			void* ptr = lock();
			if (ptr && !image->isCompressedFormat(image->getColorFormat()))
				image->copyToScaling(ptr, Size.Width, Size.Height, ColorFormat, Pitch);
			else if (ptr && image->isCompressedFormat(image->getColorFormat()))
			{
				void* imgptr = image->lock();

				u32 lwidth = image->getDimension().Width;

				u32 lpitch = lwidth * lwidth;

				if (image->hasMipMaps())
				{
					for (int k = 0; k < image->getMipMapsCount(); ++k)
					{
						unlock();
						ptr = lock(ETLM_READ_WRITE, k);
						for (int j = 0; j < (DPitch / lpitch); ++j)
						{
							memcpy(ptr, imgptr, lpitch);
							ptr = &(((c8*)ptr)[lpitch]);
						}

						//imgptr = &((c8*)imgptr)[lpitch];

						irr::core::stringc sizewarning = "Current DPitch : ";
						sizewarning += DPitch;
						sizewarning += " Current pitch : ";
						sizewarning += Pitch;
						sizewarning += " Current Mip : ";
						sizewarning += k;
						sizewarning += " Calculated dpitch: ";
						sizewarning += lpitch;
						sizewarning += " Calculated pitch: ";
						sizewarning += lwidth;
						os::Printer::log(sizewarning.c_str());

						if (lwidth > 1)
							lwidth >>= 1;
						if ((lwidth * lwidth) < 16)
						{
							lpitch = 16;
							os::Printer::log(" this mip is probably broken");
						}
						else
							lpitch = lwidth * lwidth;

						imgptr = ((CImage*)image)->Mips[lwidth];
					}
				}

				image->unlock();
			}
			unlock();

			return true;
		}

		//! copies the texture to the texture layer
		bool CD3D11Texture::copyTexture(ITexture* image, int layer)
		{
			void* ptr = lock(0, 0, layer);
			const u32 bpp = irr::video::IImage::getBitsPerPixelFromFormat(ColorFormat) / 8;
			if (ptr)
			{
				memcpy(ptr, image->lock(), Size.Width * Size.Height * bpp);// image->copyToScaling(ptr, Size.Width, Size.Height, ColorFormat, Pitch);
				image->unlock();
			}

			unlock();

			return true;
		}

		//! Bytes per 4x4 block, or 0 if the format is not block compressed.
		static u32 getBlockBytes(DXGI_FORMAT format)
		{
			switch (format)
			{
			case DXGI_FORMAT_BC1_TYPELESS:
			case DXGI_FORMAT_BC1_UNORM:
			case DXGI_FORMAT_BC1_UNORM_SRGB:
			case DXGI_FORMAT_BC4_TYPELESS:
			case DXGI_FORMAT_BC4_UNORM:
			case DXGI_FORMAT_BC4_SNORM:
				return 8;

			case DXGI_FORMAT_BC2_TYPELESS:
			case DXGI_FORMAT_BC2_UNORM:
			case DXGI_FORMAT_BC2_UNORM_SRGB:
			case DXGI_FORMAT_BC3_TYPELESS:
			case DXGI_FORMAT_BC3_UNORM:
			case DXGI_FORMAT_BC3_UNORM_SRGB:
			case DXGI_FORMAT_BC5_TYPELESS:
			case DXGI_FORMAT_BC5_UNORM:
			case DXGI_FORMAT_BC5_SNORM:
			case DXGI_FORMAT_BC6H_TYPELESS:
			case DXGI_FORMAT_BC6H_UF16:
			case DXGI_FORMAT_BC6H_SF16:
			case DXGI_FORMAT_BC7_TYPELESS:
			case DXGI_FORMAT_BC7_UNORM:
			case DXGI_FORMAT_BC7_UNORM_SRGB:
				return 16;

			default:
				return 0;
			}
		}

		void CD3D11Texture::setPitch(DXGI_FORMAT d3dformat)
		{
			// getBitsPerPixel returns BITS; a pitch is bytes per row. Block-compressed
			// formats are one pitch per 4-row block, not per pixel row.
			const u32 blockBytes = getBlockBytes(d3dformat);
			if (blockBytes)
				Pitch = ((Size.Width + 3) / 4) * blockBytes;
			else
				Pitch = (Driver->getBitsPerPixel(d3dformat) * Size.Width) / 8;
		}

		bool CD3D11Texture::createTextureBuffer()
		{
			if (!Texture)
			{
				os::Printer::log("Error creating texture buffer: main texture is null", ELL_ERROR);
				return false;
			}

			if (TextureBuffer == NULL && (TextureType == ETT_2D || TextureType == ETT_2D_ARRAY || TextureType == ETT_CUBE || TextureType == ETT_CUBE_ARRAY))
			{
				D3D11_TEXTURE2D_DESC desc;
				((ID3D11Texture2D*)Texture)->GetDesc(&desc);

				desc.BindFlags = 0;
				desc.Usage = D3D11_USAGE_STAGING;
				desc.MiscFlags = 0;
				desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;

				HRESULT hr = Device->CreateTexture2D(&desc, NULL, (ID3D11Texture2D**)&TextureBuffer);
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create texture buffer");

					return false;
				}
				d3dAllocTrace("staging", getName().getPath().c_str(), desc);

				// sync main texture contents with texture buffer
				Context->CopyResource(TextureBuffer, Texture);
			}
			else if (TextureBuffer == NULL && (TextureType == ETT_3D || TextureType == ETT_3D_ARRAY))
			{
				D3D11_TEXTURE3D_DESC desc;
				((ID3D11Texture3D*)Texture)->GetDesc(&desc);

				desc.BindFlags = 0;
				desc.Usage = D3D11_USAGE_STAGING;
				desc.MiscFlags = 0;
				desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;

				HRESULT hr = Device->CreateTexture3D(&desc, NULL, (ID3D11Texture3D**)&TextureBuffer);
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create texture buffer");

					return false;
				}
				d3dAllocTrace("staging3d", getName().getPath().c_str(), desc);

				// sync main texture contents with texture buffer
				Context->CopyResource(TextureBuffer, Texture);
			}

			return true;
		}

		bool CD3D11Texture::createViews()
		{
			if (!Texture)
				return false;

			HRESULT hr = S_OK;
			DXGI_FORMAT format = Driver->getD3DFormatFromColorFormat(ColorFormat);

			if (ColorFormat == ECF_DF32S8 || ColorFormat == ECF_D16 || ColorFormat == ECF_D32 || ColorFormat == ECF_D24S8)
			{
				IsDepthStencil = true;
				dsView = static_cast<ID3D11DepthStencilView*>(getTargetView(0, 0, NumberOfArraySlices));
				if (!dsView)
					return false;
				format = getDepthViewDXGIFormat(ColorFormat);
				IsRenderTarget = false;
			}
			else if (IsRenderTarget)
			{
				if (!getTargetView(0, 0, NumberOfArraySlices))
					return false;
			}
			else
				format = getSampledDXGIFormat(format);

			// A multisampled colour target cannot be sampled as a Texture2D: it gets a single-sample
			// twin that getShaderResourceView() resolves into on every shader bind, the explicit
			// resolve CD3D12Texture::resolveIfNeeded() and the Vulkan resolve attachment perform.
			if (ResolvedSRView)
			{
				ResolvedSRView->Release();
				ResolvedSRView = 0;
			}
			if (ResolvedTexture)
			{
				ResolvedTexture->Release();
				ResolvedTexture = 0;
			}
			if (IsRenderTarget && SampleCount > 1 && NumberOfArraySlices == 1 && TextureType == ETT_2D)
			{
				D3D11_TEXTURE2D_DESC msDesc;
				((ID3D11Texture2D*)Texture)->GetDesc(&msDesc);
				D3D11_TEXTURE2D_DESC resolvedDesc = msDesc;
				resolvedDesc.SampleDesc.Count = 1;
				resolvedDesc.SampleDesc.Quality = 0;
				resolvedDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
				resolvedDesc.MiscFlags = 0;
				resolvedDesc.MipLevels = 1;
				ResolveFormat = format;

				hr = Device->CreateTexture2D(&resolvedDesc, NULL, &ResolvedTexture);
				if (SUCCEEDED(hr))
				{
					d3dAllocTrace("resolve", getName().getPath().c_str(), resolvedDesc);
					D3D11_SHADER_RESOURCE_VIEW_DESC resolvedSrv;
					::ZeroMemory(&resolvedSrv, sizeof(resolvedSrv));
					resolvedSrv.Format = format;
					resolvedSrv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
					resolvedSrv.Texture2D.MipLevels = 1;
					hr = Device->CreateShaderResourceView(ResolvedTexture, &resolvedSrv, &ResolvedSRView);
				}
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create the resolve texture of a multisampled render target");
					if (ResolvedSRView)
						ResolvedSRView->Release();
					if (ResolvedTexture)
						ResolvedTexture->Release();
					ResolvedSRView = 0;
					ResolvedTexture = 0;
				}
			}

			// create shader resource view
			if (SRView)
				SRView->Release();

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
			::ZeroMemory(&srvDesc, sizeof(srvDesc));
			srvDesc.Format = format;
			if (TextureType == ETT_2D || TextureType == ETT_2D_ARRAY || TextureType == ETT_CUBE || TextureType == ETT_CUBE_ARRAY)
			{
				// check if texture is array and/or multisampled
				if (SampleCount > 1 && NumberOfArraySlices > 1)		// multisampled array
				{
					srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;
					srvDesc.Texture2DMSArray.ArraySize = NumberOfArraySlices;
				}
				else if (SampleCount > 1)	// only multisampled
				{
					srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
				}
				else if (TextureType == ETT_CUBE)
				{
					srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
					srvDesc.TextureCube.MipLevels = NumberOfMipLevels;
					srvDesc.TextureCube.MostDetailedMip = 0;
				}
				else if (TextureType == ETT_CUBE_ARRAY)
				{
					srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
					srvDesc.TextureCubeArray.NumCubes = NumberOfArraySlices / 6;
					srvDesc.TextureCubeArray.First2DArrayFace = 0;
					srvDesc.TextureCubeArray.MipLevels = NumberOfMipLevels;
					srvDesc.TextureCubeArray.MostDetailedMip = 0;
				}
				else if (NumberOfArraySlices > 1)	// only array
				{
					srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
					srvDesc.Texture2DArray.ArraySize = NumberOfArraySlices;
					srvDesc.Texture2DArray.FirstArraySlice = 0;
					srvDesc.Texture2DArray.MipLevels = NumberOfMipLevels;
					srvDesc.Texture2DArray.MostDetailedMip = 0;
				}
				else	// simple texture
				{
					srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
					srvDesc.Texture2D.MipLevels = NumberOfMipLevels;
					srvDesc.Texture2D.MostDetailedMip = 0;
				}
			}
			else if (TextureType == ETT_3D || TextureType == ETT_3D_ARRAY)
			{
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
				srvDesc.Texture3D.MipLevels = NumberOfMipLevels;
				srvDesc.Texture3D.MostDetailedMip = 0;
			}
			hr = Device->CreateShaderResourceView(Texture, &srvDesc, &SRView);
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not create shader resource view : " + NumberOfMipLevels);

				return false;
			}

			// create unordered access view (compute-writable textures only, e.g. FFT displacement)
			if (IsUnorderedAccess)
			{
				if (UAView)
					UAView->Release();

				D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc;
				::ZeroMemory(&uavDesc, sizeof(uavDesc));
				uavDesc.Format = format;
				if (NumberOfArraySlices > 1)
				{
					uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
					uavDesc.Texture2DArray.ArraySize = NumberOfArraySlices;
					uavDesc.Texture2DArray.FirstArraySlice = 0;
					uavDesc.Texture2DArray.MipSlice = 0;
				}
				else
				{
					uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
					uavDesc.Texture2D.MipSlice = 0;
				}

				hr = Device->CreateUnorderedAccessView(Texture, &uavDesc, &UAView);
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create unordered access view");

					return false;
				}
			}

			return true;
		}
	}
}

#endif;