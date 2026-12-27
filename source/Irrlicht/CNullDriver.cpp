// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CNullDriver.h"
#include "CAccelerationStructure.h"
#include "os.h"
#include "CImage.h"
#include "CAttributes.h"
#include "IReadFile.h"
#include "IWriteFile.h"
#include "IImageLoader.h"
#include "IImageWriter.h"
#include "IMaterialRenderer.h"
#include "IAnimatedMeshSceneNode.h"
#include "CMeshManipulator.h"
#include "CColorConverter.h"
#include "IAttributeExchangingObject.h"
#include "CVertexDescriptor.h"
#include <iostream>
#include <shared_mutex>
#include <atomic>

namespace irr
{
	namespace video
	{
		//! creates a loader which is able to load windows bitmaps
		IImageLoader* createImageLoaderBMP();

		//! creates a loader which is able to load jpeg images
		IImageLoader* createImageLoaderJPG();

		//! creates a loader which is able to load targa images
		IImageLoader* createImageLoaderTGA();

		//! creates a loader which is able to load psd images
		IImageLoader* createImageLoaderPSD();

		//! creates a loader which is able to load dds images
		IImageLoader* createImageLoaderDDS();

		//! creates a loader which is able to load pcx images
		IImageLoader* createImageLoaderPCX();

		//! creates a loader which is able to load png images
		IImageLoader* createImageLoaderPNG();

		//! creates a loader which is able to load WAL images
		IImageLoader* createImageLoaderWAL();

		//! creates a loader which is able to load halflife images
		IImageLoader* createImageLoaderHalfLife();

		//! creates a loader which is able to load lmp images
		IImageLoader* createImageLoaderLMP();

		//! creates a loader which is able to load ppm/pgm/pbm images
		IImageLoader* createImageLoaderPPM();

		//! creates a loader which is able to load rgb images
		IImageLoader* createImageLoaderRGB();

		//! creates a writer which is able to save bmp images
		IImageWriter* createImageWriterBMP();

		//! creates a writer which is able to save jpg images
		IImageWriter* createImageWriterJPG();

		//! creates a writer which is able to save tga images
		IImageWriter* createImageWriterTGA();

		//! creates a writer which is able to save psd images
		IImageWriter* createImageWriterPSD();

		//! creates a writer which is able to save pcx images
		IImageWriter* createImageWriterPCX();

		//! creates a writer which is able to save png images
		IImageWriter* createImageWriterPNG();

		//! creates a writer which is able to save ppm images
		IImageWriter* createImageWriterPPM();

		//! constructor
		CNullDriver::CNullDriver(io::IFileSystem* io, const core::dimension2d<u32>& screenSize)
			: FileSystem(io), MeshManipulator(0), ScreenSize(screenSize),
			PrimitivesDrawn(0), MinVertexCountForVBO(500), TextureCreationFlags(0), AllowZWriteOnTransparent(false),
			ReadOnlyDepth(false), ReadOnlyStencil(false), WarnedReadOnlyDepth(false)
		{
#ifdef _DEBUG
			setDebugName("CNullDriver");
#endif

			DriverAttributes = new io::CAttributes();
			DriverAttributes->addInt("MaxTextures", _IRR_MATERIAL_MAX_TEXTURES_);
			DriverAttributes->addInt("MaxSupportedTextures", _IRR_MATERIAL_MAX_TEXTURES_);
			DriverAttributes->addInt("MaxLights", getMaximalDynamicLightAmount());
			DriverAttributes->addInt("MaxAnisotropy", 1);
			//	DriverAttributes->addInt("MaxUserClipPlanes", 0);
			//	DriverAttributes->addInt("MaxAuxBuffers", 0);
			DriverAttributes->addInt("MaxMultipleRenderTargets", 1);
			DriverAttributes->addInt("MaxIndices", -1);
			DriverAttributes->addInt("MaxTextureSize", -1);
			//	DriverAttributes->addInt("MaxGeometryVerticesOut", 0);
			//	DriverAttributes->addFloat("MaxTextureLODBias", 0.f);
			DriverAttributes->addInt("Version", 1);
			//	DriverAttributes->addInt("ShaderLanguageVersion", 0);
			//	DriverAttributes->addInt("AntiAlias", 0);

			setFog();

			setTextureCreationFlag(ETCF_OPTIMIZED_FOR_QUALITY, true);
			setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, true);

			ViewPort = core::rect<s32>(core::position2d<s32>(0, 0), core::dimension2di(screenSize));

			// builtin vertex descriptors

			// create manipulator
			MeshManipulator = new scene::CMeshManipulator();

			if (FileSystem)
				FileSystem->grab();

			// create surface loader

#ifdef _IRR_COMPILE_WITH_WAL_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderHalfLife());
			SurfaceLoader.push_back(video::createImageLoaderWAL());
#endif
#ifdef _IRR_COMPILE_WITH_LMP_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderLMP());
#endif
#ifdef _IRR_COMPILE_WITH_PPM_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderPPM());
#endif
#ifdef _IRR_COMPILE_WITH_RGB_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderRGB());
#endif
#ifdef _IRR_COMPILE_WITH_PSD_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderPSD());
#endif
#if defined(_IRR_COMPILE_WITH_DDS_LOADER_) || defined(_IRR_COMPILE_WITH_DDS_DECODER_LOADER_)
			SurfaceLoader.push_back(video::createImageLoaderDDS());
#endif
#ifdef _IRR_COMPILE_WITH_PCX_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderPCX());
#endif
#ifdef _IRR_COMPILE_WITH_TGA_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderTGA());
#endif
#ifdef _IRR_COMPILE_WITH_PNG_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderPNG());
#endif
#ifdef _IRR_COMPILE_WITH_JPG_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderJPG());
#endif
#ifdef _IRR_COMPILE_WITH_BMP_LOADER_
			SurfaceLoader.push_back(video::createImageLoaderBMP());
#endif

#ifdef _IRR_COMPILE_WITH_PPM_WRITER_
			SurfaceWriter.push_back(video::createImageWriterPPM());
#endif
#ifdef _IRR_COMPILE_WITH_PCX_WRITER_
			SurfaceWriter.push_back(video::createImageWriterPCX());
#endif
#ifdef _IRR_COMPILE_WITH_PSD_WRITER_
			SurfaceWriter.push_back(video::createImageWriterPSD());
#endif
#ifdef _IRR_COMPILE_WITH_TGA_WRITER_
			SurfaceWriter.push_back(video::createImageWriterTGA());
#endif
#ifdef _IRR_COMPILE_WITH_JPG_WRITER_
			SurfaceWriter.push_back(video::createImageWriterJPG());
#endif
#ifdef _IRR_COMPILE_WITH_PNG_WRITER_
			SurfaceWriter.push_back(video::createImageWriterPNG());
#endif
#ifdef _IRR_COMPILE_WITH_BMP_WRITER_
			SurfaceWriter.push_back(video::createImageWriterBMP());
#endif

			// set ExposedData to 0
			memset(&ExposedData, 0, sizeof(ExposedData));
			for (u32 i = 0; i < video::EVDF_COUNT; ++i)
				FeatureEnabled[i] = true;

			InitMaterial2D.AntiAliasing = video::EAAM_OFF;
			InitMaterial2D.Lighting = false;
			InitMaterial2D.ZWriteEnable = false;
			InitMaterial2D.ZBuffer = video::ECFN_DISABLED;
			InitMaterial2D.UseMipMaps = false;
			for (u32 i = 0; i < video::MATERIAL_MAX_TEXTURES; ++i)
			{
				InitMaterial2D.TextureLayer[i].BilinearFilter = false;
				InitMaterial2D.TextureLayer[i].TextureWrapU = video::ETC_REPEAT;
				InitMaterial2D.TextureLayer[i].TextureWrapV = video::ETC_REPEAT;
			}
			OverrideMaterial2D = InitMaterial2D;
		}

		//! destructor
		CNullDriver::~CNullDriver()
		{
			CNullDriver::unbindGraphicsBuffers();
			unbindRayScenes();

			if (DriverAttributes)
				DriverAttributes->drop();

			if (FileSystem)
				FileSystem->drop();

			if (MeshManipulator)
				MeshManipulator->drop();
			deleteAllTextures();

			u32 i;
			for (i = 0; i < SurfaceLoader.size(); ++i)
				SurfaceLoader[i]->drop();

			for (i = 0; i < SurfaceWriter.size(); ++i)
				SurfaceWriter[i]->drop();

			// delete material renderers
			deleteMaterialRenders();

			deleteVertexDescriptors();
		}

		bool CNullDriver::bindGraphicsBuffer(u32 slot, scene::IComputeBuffer* buffer)
		{
			if (!queryFeature(EVDF_GRAPHICS_BUFFERS))
			{
				if (!WarnedGraphicsBuffers)
					os::Printer::log("bindGraphicsBuffer: this driver has no buffers for graphics shaders", ELL_ERROR);
				WarnedGraphicsBuffers = true;
				return false;
			}
			if (slot >= EMCS_MAX_COMPUTE_SRV_SLOTS)
			{
				os::Printer::log("bindGraphicsBuffer: slot out of range", ELL_ERROR);
				return false;
			}

			if (buffer)
				buffer->grab();
			if (GraphicsBuffers[slot])
				GraphicsBuffers[slot]->drop();
			GraphicsBuffers[slot] = buffer;
			GraphicsBufferMask = (GraphicsBufferMask & ~(1u << slot)) | (buffer ? 1u << slot : 0);
			return true;
		}

		void CNullDriver::unbindGraphicsBuffers()
		{
			for (u32 slot = 0; GraphicsBufferMask >> slot; ++slot)
			{
				if (GraphicsBuffers[slot])
					GraphicsBuffers[slot]->drop();
				GraphicsBuffers[slot] = 0;
			}
			GraphicsBufferMask = 0;
		}

		u32 CNullDriver::getElementFormatSize(ECOLOR_FORMAT format)
		{
			switch (format)
			{
			case ECF_A1R5G5B5:
			case ECF_R5G6B5:
			case ECF_R8G8B8:
			case ECF_B32G32R32F:
			case ECF_R9G9B9E5:
			case ECF_UNKNOWN:
				return 0;
			default:
				return IImage::isSRGBFormat(format) || IImage::isCompressedFormat(format) || IImage::isDepthFormat(format) ? 0 :
					IImage::getBitsPerPixelFromFormat(format) / 8;
			}
		}

		bool CNullDriver::mergeResourceKind(u8* kinds, u32 slot, E_SHADER_RESOURCE_KIND kind)
		{
			if (kinds[slot] == ESRK_NONE)
				kinds[slot] = (u8)kind;
			if (kinds[slot] == kind)
				return true;

			static const c8* const names[] = { "", "a texture", "a structured or raw buffer", "a Buffer<T>",
				"an acceleration structure" };
			core::stringc message = "The material is refused: its shader stages declare t";
			message += slot;
			message += " as ";
			message += names[kinds[slot]];
			message += " and as ";
			message += names[kind];
			os::Printer::log(message.c_str(), ELL_ERROR);
			return false;
		}

		void CNullDriver::warnBufferKind(u32 slot)
		{
			if (WarnedBufferKind)
				return;
			WarnedBufferKind = true;
			core::stringc message = "A shader reads zero at t";
			message += slot;
			message += ": Buffer<T> needs a buffer with a usable setElementFormat(), the other kinds one without";
			os::Printer::log(message.c_str(), ELL_WARNING);
		}

		void CNullDriver::deleteVertexDescriptors()
		{
			concurrency::reader_writer_lock::scoped_lock guard(vertexDescriptorLock);
			const u32 size = VertexDescriptor.size();

			for (u32 i = 0; i < size; ++i)
				VertexDescriptor[i]->drop();

			VertexDescriptor.clear();
		}

		bool CNullDriver::createVertexDescriptors()
		{
			deleteVertexDescriptors();

			addVertexDescriptor("standard");
			VertexDescriptor[0]->addAttribute("inPosition", 3, EVAS_POSITION, EVAT_FLOAT, 0);
			VertexDescriptor[0]->addAttribute("inNormal", 3, EVAS_NORMAL, EVAT_FLOAT, 0);
			VertexDescriptor[0]->addAttribute("inColor", 4, EVAS_COLOR, EVAT_UBYTE, 0);
			VertexDescriptor[0]->addAttribute("inTexCoord0", 2, EVAS_TEXCOORD0, EVAT_FLOAT, 0);

			addVertexDescriptor("2tcoords");
			VertexDescriptor[1]->addAttribute("inPosition", 3, EVAS_POSITION, EVAT_FLOAT, 0);
			VertexDescriptor[1]->addAttribute("inNormal", 3, EVAS_NORMAL, EVAT_FLOAT, 0);
			VertexDescriptor[1]->addAttribute("inColor", 4, EVAS_COLOR, EVAT_UBYTE, 0);
			VertexDescriptor[1]->addAttribute("inTexCoord0", 2, EVAS_TEXCOORD0, EVAT_FLOAT, 0);
			VertexDescriptor[1]->addAttribute("inTexCoord1", 2, EVAS_TEXCOORD1, EVAT_FLOAT, 0);

			addVertexDescriptor("tangents");
			VertexDescriptor[2]->addAttribute("inPosition", 3, EVAS_POSITION, EVAT_FLOAT, 0);
			VertexDescriptor[2]->addAttribute("inNormal", 3, EVAS_NORMAL, EVAT_FLOAT, 0);
			VertexDescriptor[2]->addAttribute("inColor", 4, EVAS_COLOR, EVAT_UBYTE, 0);
			VertexDescriptor[2]->addAttribute("inTexCoord0", 2, EVAS_TEXCOORD0, EVAT_FLOAT, 0);
			VertexDescriptor[2]->addAttribute("inTangent", 3, EVAS_TANGENT, EVAT_FLOAT, 0);
			VertexDescriptor[2]->addAttribute("inBinormal", 3, EVAS_BINORMAL, EVAT_FLOAT, 0);


			addVertexDescriptor("standardcolorf");
			VertexDescriptor[3]->addAttribute("inPosition", 3, EVAS_POSITION, EVAT_FLOAT, 0);
			VertexDescriptor[3]->addAttribute("inNormal", 3, EVAS_NORMAL, EVAT_FLOAT, 0);
			VertexDescriptor[3]->addAttribute("inColor", 4, EVAS_COLOR, EVAT_FLOAT, 0);
			VertexDescriptor[3]->addAttribute("inTexCoord0", 2, EVAS_TEXCOORD0, EVAT_FLOAT, 0);

			return true;
		}

		//! Adds an external surface loader to the engine.
		void CNullDriver::addExternalImageLoader(IImageLoader* loader)
		{
			if (!loader)
				return;

			loader->grab();
			SurfaceLoader.push_back(loader);
		}

		//! Adds an external surface writer to the engine.
		void CNullDriver::addExternalImageWriter(IImageWriter* writer)
		{
			if (!writer)
				return;

			writer->grab();
			SurfaceWriter.push_back(writer);
		}

		//! Retrieve the number of image loaders
		u32 CNullDriver::getImageLoaderCount() const
		{
			return SurfaceLoader.size();
		}

		//! Retrieve the given image loader
		IImageLoader* CNullDriver::getImageLoader(u32 n)
		{
			if (n < SurfaceLoader.size())
				return SurfaceLoader[n];
			return 0;
		}

		//! Retrieve the number of image writers
		u32 CNullDriver::getImageWriterCount() const
		{
			return SurfaceWriter.size();
		}

		//! Retrieve the given image writer
		IImageWriter* CNullDriver::getImageWriter(u32 n)
		{
			if (n < SurfaceWriter.size())
				return SurfaceWriter[n];
			return 0;
		}

		//! deletes all textures
		void CNullDriver::deleteAllTextures()
		{
			// we need to remove previously set textures which might otherwise be kept in the
			// last set material member. Could be optimized to reduce state changes.
			setMaterial(SMaterial());

			concurrency::reader_writer_lock::scoped_lock texturelock(textureArrayLock);
			for (u32 i = 0; i < Textures.size(); ++i)
				Textures[i].Surface->drop();

			Textures.clear();
		}

		//! applications must call this method before performing any rendering. returns false if failed.
		bool CNullDriver::beginScene(bool backBuffer, bool zBuffer, SColor color,
			const SExposedVideoData& videoData, core::rect<s32>* sourceRect)
		{
			core::clearFPUException();
			PrimitivesDrawn = 0;
			return true;
		}

		//! applications must call this method after performing any rendering. returns false if failed.
		bool CNullDriver::endScene()
		{
			FPSCounter.registerFrame(os::Timer::getRealTime(), PrimitivesDrawn);
			// non-blocking: a frame-old occlusion result is acceptable, and blocking here
			// stalls the CPU on the GPU finishing every query issued last frame.
			updateAllOcclusionQueries(false);
			updateAllGpuTimers(false);
			return true;
		}

		//! Disable a feature of the driver.
		void CNullDriver::disableFeature(E_VIDEO_DRIVER_FEATURE feature, bool flag)
		{
			FeatureEnabled[feature] = !flag;
		}

		//! queries the features of the driver, returns true if feature is available
		bool CNullDriver::queryFeature(E_VIDEO_DRIVER_FEATURE feature) const
		{
			return false;
		}

		//! Get attributes of the actual video driver
		const io::IAttributes& CNullDriver::getDriverAttributes() const
		{
			return *DriverAttributes;
		}

		//! sets transformation
		void CNullDriver::setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat)
		{
		}

		//! Returns the transformation set by setTransform
		const core::matrix4& CNullDriver::getTransform(E_TRANSFORMATION_STATE state) const
		{
			return TransformationMatrix;
		}

		//! sets a material
		void CNullDriver::setMaterial(const SMaterial& material)
		{
		}

		//! Removes a texture from the texture cache and deletes it, freeing lot of
		//! memory.
		void CNullDriver::removeTexture(ITexture* texture)
		{
			if (!texture)
				return;

			concurrency::reader_writer_lock::scoped_lock texturelock(textureArrayLock);
			for (u32 i = 0; i < Textures.size(); ++i)
			{
				if (Textures[i].Surface == texture)
				{
					texture->drop();
					Textures.erase(i);
				}
			}
		}

		//! Removes all texture from the texture cache and deletes them, freeing lot of
		//! memory.
		void CNullDriver::removeAllTextures()
		{
			setMaterial(SMaterial());
			deleteAllTextures();
		}

		//! Returns a texture by index
		ITexture* CNullDriver::getTextureByIndex(u32 i)
		{
			concurrency::reader_writer_lock::scoped_lock_read textLock(textureArrayLock);
			if (i < Textures.size())
				return Textures[i].Surface;

			return 0;
		}

		//! Returns amount of textures currently loaded
		u32 CNullDriver::getTextureCount() const
		{
			concurrency::reader_writer_lock::scoped_lock_read textLock(textureArrayLock);
			return Textures.size();
		}

		//! Renames a texture
		void CNullDriver::renameTexture(ITexture* texture, const io::path& newName)
		{
			// we can do a const_cast here safely, the name of the ITexture interface
			// is just readonly to prevent the user changing the texture name without invoking
			// this method, because the textures will need resorting afterwards

			io::SNamedPath& name = const_cast<io::SNamedPath&>(texture->getName());
			name.setPath(newName);

			concurrency::reader_writer_lock::scoped_lock texturelock(textureArrayLock);
			Textures.sort();
		}

		//! loads a Texture
		ITexture* CNullDriver::getTexture(const io::path& filename)
		{
			// Identify textures by their absolute filenames if possible.
			const io::path absolutePath = FileSystem->getAbsolutePath(filename);

			ITexture* texture = findTexture(absolutePath);
			if (texture)
			{
				texture->updateSource(ETS_FROM_CACHE);
				return texture;
			}

			// Then try the raw filename, which might be in an Archive
			texture = findTexture(filename);
			if (texture)
			{
				texture->updateSource(ETS_FROM_CACHE);
				return texture;
			}

			// Now try to open the file using the complete path.
			io::IReadFile* file = FileSystem->createAndOpenFile(absolutePath);

			if (!file)
			{
				// Try to open it using the raw filename.
				file = FileSystem->createAndOpenFile(filename);
			}

			if (file)
			{
				// Re-check name for actual archive names
				texture = findTexture(file->getFileName());
				if (texture)
				{
					texture->updateSource(ETS_FROM_CACHE);
					file->drop();
					return texture;
				}

				texture = loadTextureFromFile(file);
				file->drop();

				if (texture)
				{
					texture->updateSource(ETS_FROM_FILE);
					addTexture(texture);
					texture->drop(); // drop it because we created it, one grab too much
				}
				else
					os::Printer::log("Could not load texture", filename, ELL_ERROR);
				return texture;
			}
			else
			{
				os::Printer::log("Could not open file of texture", filename, ELL_WARNING);
				return 0;
			}
		}

		//! loads a Texture
		ITexture* CNullDriver::getTexture(io::IReadFile* file)
		{
			ITexture* texture = 0;

			if (file)
			{
				texture = findTexture(file->getFileName());

				if (texture)
				{
					texture->updateSource(ETS_FROM_CACHE);
					return texture;
				}

				texture = loadTextureFromFile(file);

				if (texture)
				{
					texture->updateSource(ETS_FROM_FILE);
					addTexture(texture);
					texture->drop(); // drop it because we created it, one grab too much
				}

				if (!texture)
					os::Printer::log("Could not load texture", file->getFileName(), ELL_WARNING);
			}

			return texture;
		}

		//! loads a texture array
		ITexture* CNullDriver::getTexture(const core::array<io::path>& files, E_TEXTURE_TYPE Type)
		{
			const u32 nfiles = files.size();

			if (nfiles < 2)
				return 0;

			core::array<ITexture*> slices;
			slices.set_used(nfiles);

			core::stringc name = "array_";
			bool failed = false;

			os::Printer::log("getTexture[array]: begin, slices", core::stringc(nfiles), ELL_DEBUG);

			// Load the individual slices
			//for (int i = 0; i < nfiles; i++)
			concurrency::parallel_for(0u, nfiles, [&](u32 i)
			{
				try
				{
					slices[i] = getTexture(files[i]);
				}
				catch (const std::exception& e)
				{
					core::stringc m = "slice threw ["; m += typeid(e).name(); m += "] ";
					m += e.what(); m += " on "; m += files[i];
					os::Printer::log(m.c_str(), ELL_ERROR);
					throw;
				}

				if (!slices[i])
					failed = true;

			}
			);
			u32 i;

			os::Printer::log("getTexture[array]: all slices loaded", ELL_DEBUG);

			if (failed)
			{
				os::Printer::log("Failed to load texture array", ELL_ERROR);
				return 0;
			}
			int sum = 0;
			for(i = 0; i < nfiles; i++)
			{
				sum += files[i].size();
			}	
			name.reserve(name.size() + sum);
			for (i = 0; i < nfiles; i++)
			{
				name.append(files[i]);
			}
			// Check that they match
			const core::dimension2du base = slices[0]->getSize();
			for (i = 1; i < nfiles; i++)
			{
				if (slices[i]->getSize() != base)
				{
					// Name the offending slice: this returns 0 and the caller usually stores
					// that null without checking, so the failure otherwise surfaces much later.
					core::stringc msg = "Array textures must be the same size. Slice ";
					msg += core::stringc(i);
					msg += " (";
					msg += files[i];
					msg += ") is ";
					msg += core::stringc(slices[i]->getSize().Width);
					msg += "x";
					msg += core::stringc(slices[i]->getSize().Height);
					msg += " but slice 0 (";
					msg += files[0];
					msg += ") is ";
					msg += core::stringc(base.Width);
					msg += "x";
					msg += core::stringc(base.Height);
					os::Printer::log(msg.c_str(), ELL_ERROR);
					return 0;
				}
			}

			os::Printer::log("getTexture[array]: creating device texture", ELL_DEBUG);
			ITexture* tex = createDeviceDependentTexture(slices, Type, name);
			os::Printer::log("getTexture[array]: device texture created", ELL_DEBUG);
			if (tex)
			{
				addTexture(tex);
				tex->drop();
				os::Printer::log("Loaded texture array, levels", core::stringc(nfiles));
			}

			return tex;
		}

		//! opens the file and loads it into the surface
		video::ITexture* CNullDriver::loadTextureFromFile(io::IReadFile* file, const io::path& hashName)
		{
			ITexture* texture = 0;
			IImage* image = createImageFromFile(file);

			if (image)
			{
				// create texture from surface
				texture = createDeviceDependentTexture(image, hashName.size() ? hashName : file->getFileName());
				os::Printer::log("Loaded texture", file->getFileName());
				image->drop();
			}

			return texture;
		}

		//! adds a surface, not loaded or created by the Irrlicht Engine
		void CNullDriver::addTexture(video::ITexture* texture)
		{
			if (texture)
			{
				SSurface s;
				s.Surface = texture;
				texture->grab();

				concurrency::reader_writer_lock::scoped_lock texturelock(textureArrayLock);
				Textures.push_back(s);

				// the new texture is now at the end of the texture list. when searching for
				// the next new texture, the texture array will be sorted and the index of this texture
				// will be changed. to let the order be more consistent to the user, sort
				// the textures now already although this isn't necessary:

				Textures.sort();
			}
		}

		//! looks if the image is already loaded
		video::ITexture* CNullDriver::findTexture(const io::path& filename)
		{
			SSurface s;
			SDummyTexture dummy(filename);
			s.Surface = &dummy;

			concurrency::reader_writer_lock::scoped_lock_read texturelock(textureArrayLock);
			s32 index = Textures.binary_search(s);
			if (index != -1)
				return Textures[index].Surface;

			return 0;
		}

		//! Creates a texture from a loaded IImage.
		ITexture* CNullDriver::addTexture(const io::path& name, IImage* image, void* mipmapData)
		{
			if (0 == name.size() || !image)
				return 0;

			ITexture* t = createDeviceDependentTexture(image, name, mipmapData);
			if (t)
			{
				addTexture(t);
				t->drop();
			}
			return t;
		}

		//! Creates an array, cube or volume texture from loaded IImages.
		ITexture* CNullDriver::addTextureArray(const core::array<IImage*>& images, E_TEXTURE_TYPE type, const io::path& name)
		{
			if (0 == name.size() || images.size() == 0)
				return 0;
			if ((type == ETT_CUBE && images.size() != 6) || (type == ETT_CUBE_ARRAY && images.size() % 6 != 0))
			{
				os::Printer::log("Cube textures need 6 images per cube", name, ELL_ERROR);
				return 0;
			}

			for (u32 i = 0; i < images.size(); ++i)
			{
				if (!images[i])
				{
					os::Printer::log("Texture array slice has no image", core::stringc(i), ELL_ERROR);
					return 0;
				}
				if (images[i]->getDimension() != images[0]->getDimension() ||
					images[i]->getColorFormat() != images[0]->getColorFormat() ||
					images[i]->isCompressed() != images[0]->isCompressed())
				{
					os::Printer::log("Array textures must share size and format, slice", core::stringc(i), ELL_ERROR);
					return 0;
				}
			}

			ITexture* t = createDeviceDependentTexture(images, type, name);
			if (t)
			{
				addTexture(t);
				t->drop();
				os::Printer::log("Loaded texture array from images, levels", core::stringc(images.size()));
			}
			return t;
		}

		//! creates a Texture
		ITexture* CNullDriver::addTexture(const core::dimension2d<u32>& size,
			const io::path& name, ECOLOR_FORMAT format)
		{
			if (IImage::isRenderTargetOnlyFormat(format) && (IImage::isDepthFormat(format) || !queryTextureFormat(format)))
			{
				os::Printer::log("Could not create ITexture, format only supported for render target textures.", ELL_WARNING);
				return 0;
			}

			if (0 == name.size())
				return 0;

			IImage* image = new CImage(format, size);
			ITexture* t = createDeviceDependentTexture(image, name);
			image->drop();
			addTexture(t);

			if (t)
				t->drop();

			return t;
		}

		bool CNullDriver::checkTextureFormat(ECOLOR_FORMAT format, u32 usage, const io::path& name) const
		{
			// Unknown is the driver's own choice.
			if (format == ECF_UNKNOWN || queryTextureFormat(format, usage))
				return true;
			os::Printer::log("The device cannot create such a texture of this format",
				(core::stringc(name) + ", format " + core::stringc((s32)format)).c_str(), ELL_ERROR);
			return false;
		}

		bool CNullDriver::checkRenderTargetFormat(ECOLOR_FORMAT format, u32& sampleCount, u32& mipLevels, const io::path& name) const
		{
			if (!checkTextureFormat(format, EFU_RENDER_TARGET, name))
				return false;
			if (IImage::isIntegerFormat(format) && (sampleCount > 1 || mipLevels != 1))
			{
				os::Printer::log("An integer render target has one sample and one mip level", name, ELL_WARNING);
				sampleCount = 1;
				mipLevels = 1;
			}
			return true;
		}

		void CNullDriver::warnMultisampleMismatch(const io::path& name)
		{
			if (!WarnedMultisampleMismatch)
				os::Printer::log("A shader declares Texture2DMS for a texture without samples, or another kind for one that has them. "
					"It reads zero", name, ELL_WARNING);
			WarnedMultisampleMismatch = true;
		}

		bool CNullDriver::checkMultisampleTexture(ECOLOR_FORMAT format, u32 levels, const io::path& name) const
		{
			if (!checkTextureFormat(format, EFU_RENDER_TARGET, name))
				return false;
			if (levels && queryFeature(EVDF_MULTISAMPLE_TEXTURES))
				return true;
			os::Printer::log("addRenderTargetTexture: the device does not have this number of samples for the format", name, ELL_ERROR);
			return false;
		}

		void CNullDriver::checkMultisampleArray(u32& sampleCount, u32 arraySlices, const io::path& name)
		{
			if (sampleCount <= 1 || arraySlices <= 1)
				return;
			os::Printer::log("addRenderTargetTexture: an array has no samples, it is created with one", name, ELL_WARNING);
			sampleCount = 1;
		}

		//! returns a device dependent texture from a software surface (IImage)
		//! THIS METHOD HAS TO BE OVERRIDDEN BY DERIVED DRIVERS WITH OWN TEXTURES
		ITexture* CNullDriver::createDeviceDependentTexture(IImage* surface, const io::path& name, void* mipmapData)
		{
			return new SDummyTexture(name);
		}

		//! returns a device dependent texture from a texture array
		//! THIS METHOD HAS TO BE OVERRIDDEN BY DERIVED DRIVERS WITH OWN TEXTURES
		ITexture* CNullDriver::createDeviceDependentTexture(const core::array<ITexture*>& surfaces, const E_TEXTURE_TYPE Type, const io::path& name, void* mipmapData)
		{
			return new SDummyTexture(name);
		}

		//! returns a device dependent texture array from images, through one texture per slice
		ITexture* CNullDriver::createDeviceDependentTexture(const core::array<IImage*>& images, const E_TEXTURE_TYPE Type, const io::path& name)
		{
			core::array<ITexture*> slices;
			slices.reallocate(images.size());
			ITexture* tex = 0;
			bool failed = false;
			for (u32 i = 0; i < images.size() && !failed; ++i)
			{
				io::path sliceName = name;
				sliceName += "#";
				sliceName += core::stringc(i);
				ITexture* slice = createDeviceDependentTexture(images[i], sliceName);
				failed = !slice;
				if (slice)
					slices.push_back(slice);
			}
			if (!failed)
				tex = createDeviceDependentTexture(slices, Type, name);
			for (u32 i = 0; i < slices.size(); ++i)
				slices[i]->drop();
			return tex;
		}

		//! sets a render target
		bool CNullDriver::setRenderTarget(video::ITexture* texture, bool clearBackBuffer,
			bool clearZBuffer, SColor color, video::ITexture* depthStencil)
		{
			return false;
		}

		//! Sets multiple render targets
		bool CNullDriver::setRenderTarget(const core::array<video::IRenderTarget>& texture,
			const core::array<bool>& clearBackBuffer, bool clearZBuffer, SColor color, video::ITexture* depthStencil)
		{
			return false;
		}

		//! set or reset special render targets
		bool CNullDriver::setRenderTarget(video::E_RENDER_TARGET target, bool clearTarget,
			bool clearZBuffer, SColor color)
		{
			if (ERT_FRAME_BUFFER == target)
				return setRenderTarget(0, clearTarget, clearZBuffer, color, 0);
			else
				return false;
		}

		bool CNullDriver::setStreamOutputBuffer(scene::IVertexBuffer* buffer)
		{
			os::Printer::log("Stream Output buffer not support in this driver.", ELL_WARNING);
			return false;
		}

		//! sets a viewport
		void CNullDriver::setViewPort(const core::rect<s32>& area)
		{
		}

		//! gets the area of the current viewport
		const core::rect<s32>& CNullDriver::getViewPort() const
		{
			return ViewPort;
		}

		//! draws a vertex primitive list in 2d
		void CNullDriver::draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount, const void* indexList, u32 primitiveCount, E_VERTEX_TYPE vType, scene::E_PRIMITIVE_TYPE pType, E_INDEX_TYPE iType)
		{
			if ((iType == EIT_16BIT) && (vertexCount > 65536))
				os::Printer::log("Too many vertices for 16bit index type, render artifacts may occur.");
			PrimitivesDrawn += primitiveCount;
		}

		//! Draws a 3d line.
		void CNullDriver::draw3DLine(const core::vector3df& start,
			const core::vector3df& end, SColor color)
		{
			scene::IMeshBuffer* meshBuffer = new scene::CMeshBuffer<S3DVertex>(VertexDescriptor[0], EIT_16BIT);
			meshBuffer->setPrimitiveType(scene::EPT_LINES);

			scene::IVertexBuffer* vertices = meshBuffer->getVertexBuffer(0);
			scene::IIndexBuffer* indices = meshBuffer->getIndexBuffer();

			indices->reallocate(2);
			vertices->reallocate(2);

			indices->addIndex(0);
			indices->addIndex(1);

			video::S3DVertex vert;
			vert.Color = color;

			vert.Pos = start;
			vertices->addVertex(&vert);

			vert.Pos = end;
			vertices->addVertex(&vert);

			drawMeshBuffer(meshBuffer);

			meshBuffer->drop();
		}

		//! Draws a 3d triangle.
		void CNullDriver::draw3DTriangle(const core::triangle3df& triangle, SColor color)
		{
			scene::IMeshBuffer* meshBuffer = new scene::CMeshBuffer<S3DVertex>(VertexDescriptor[0], EIT_16BIT);
			meshBuffer->setPrimitiveType(scene::EPT_LINES);

			scene::IVertexBuffer* vertices = meshBuffer->getVertexBuffer(0);
			scene::IIndexBuffer* indices = meshBuffer->getIndexBuffer();

			indices->reallocate(3);
			vertices->reallocate(3);

			indices->addIndex(0);
			indices->addIndex(1);
			indices->addIndex(2);

			video::S3DVertex vert;
			vert.Color = color;
			vert.Normal = triangle.getNormal().normalize();

			vert.Pos = triangle.pointA;
			vert.TCoords.set(0.f, 0.f);
			vertices->addVertex(&vert);

			vert.Pos = triangle.pointB;
			vert.TCoords.set(0.5f, 1.f);
			vertices->addVertex(&vert);

			vert.Pos = triangle.pointC;
			vert.TCoords.set(1.f, 0.f);
			vertices->addVertex(&vert);

			drawMeshBuffer(meshBuffer);

			meshBuffer->drop();
		}

		//! Draws a 3d axis aligned box.
		void CNullDriver::draw3DBox(const core::aabbox3d<f32>& box, SColor color)
		{
			core::vector3df edges[8];
			box.getEdges(edges);

			scene::IMeshBuffer* meshBuffer = new scene::CMeshBuffer<S3DVertex>(VertexDescriptor[0], EIT_16BIT);
			meshBuffer->setPrimitiveType(scene::EPT_LINES);

			scene::IVertexBuffer* vertices = meshBuffer->getVertexBuffer(0);
			scene::IIndexBuffer* indices = meshBuffer->getIndexBuffer();

			indices->reallocate(24);
			vertices->reallocate(24);

			for (u32 i = 0; i < 24; i++)
				indices->addIndex(i);

			video::S3DVertex vert;
			vert.Color = color;

			u32 edgeIndex[] = { 5, 1, 1, 3, 3, 7, 7, 5, 0, 2, 2, 6, 6, 4, 4, 0, 1, 0, 3, 2, 7, 6, 5, 4 };

			for (u32 i = 0; i < 24; ++i)
			{
				vert.Pos = edges[edgeIndex[i]];
				vertices->addVertex(&vert);
			}

			drawMeshBuffer(meshBuffer);

			meshBuffer->drop();
		}

		//! draws an 2d image
		void CNullDriver::draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos)
		{
			if (!texture)
				return;

			draw2DImage(texture, destPos, core::rect<s32>(core::position2d<s32>(0, 0),
				core::dimension2di(texture->getOriginalSize())));
		}

		//! draws a set of 2d images, using a color and the alpha channel of the
		//! texture if desired. The images are drawn beginning at pos and concatenated
		//! in one line. All drawings are clipped against clipRect (if != 0).
		//! The subtextures are defined by the array of sourceRects and are chosen
		//! by the indices given.
		void CNullDriver::draw2DImageBatch(const video::ITexture* texture,
			const core::position2d<s32>& pos,
			const core::array<core::rect<s32> >& sourceRects,
			const core::array<s32>& indices,
			s32 kerningWidth,
			const core::rect<s32>* clipRect, SColor color,
			bool useAlphaChannelOfTexture)
		{
			core::position2d<s32> target(pos);

			for (u32 i = 0; i < indices.size(); ++i)
			{
				if (indices[i] < 0 || static_cast<u32>(indices[i]) >= sourceRects.size())
					continue;
				draw2DImage(texture, target, sourceRects[indices[i]],
					clipRect, color, useAlphaChannelOfTexture);
				target.X += sourceRects[indices[i]].getWidth();
				target.X += kerningWidth;
			}
		}

		//! draws a set of 2d images, using a color and the alpha channel of the
		//! texture if desired.
		void CNullDriver::draw2DImageBatch(const video::ITexture* texture,
			const core::array<core::position2d<s32> >& positions,
			const core::array<core::rect<s32> >& sourceRects,
			const core::rect<s32>* clipRect,
			SColor color,
			bool useAlphaChannelOfTexture)
		{
			const irr::u32 drawCount = core::min_<u32>(positions.size(), sourceRects.size());

			for (u32 i = 0; i < drawCount; ++i)
			{
				draw2DImage(texture, positions[i], sourceRects[i],
					clipRect, color, useAlphaChannelOfTexture);
			}
		}

		//! Draws a part of the texture into the rectangle.
		void CNullDriver::draw2DImage(const video::ITexture* texture, const core::rect<s32>& destRect,
			const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect,
			const video::SColor* const colors, bool useAlphaChannelOfTexture)
		{
			if (destRect.isValid())
				draw2DImage(texture, core::position2d<s32>(destRect.UpperLeftCorner),
					sourceRect, clipRect, colors ? colors[0] : video::SColor(0xffffffff),
					useAlphaChannelOfTexture);
		}

		//! Draws a 2d image, using a color (if color is other then Color(255,255,255,255)) and the alpha channel of the texture if wanted.
		void CNullDriver::draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos,
			const core::rect<s32>& sourceRect,
			const core::rect<s32>* clipRect, SColor color,
			bool useAlphaChannelOfTexture)
		{
		}

		//! Draws the outline of a 2d rectangle
		void CNullDriver::draw2DRectangleOutline(const core::recti& pos, SColor color)
		{
			video::S3DVertex v[8];

			for (u32 i = 0; i < 8; i++)
				v[i].Color = color;

			v[0].Pos = core::vector3df((f32)pos.UpperLeftCorner.X, (f32)pos.UpperLeftCorner.Y, 0.f);
			v[1].Pos = core::vector3df((f32)pos.LowerRightCorner.X, (f32)pos.UpperLeftCorner.Y, 0.f);

			v[2].Pos = core::vector3df((f32)pos.LowerRightCorner.X, (f32)pos.UpperLeftCorner.Y, 0.f);
			v[3].Pos = core::vector3df((f32)pos.LowerRightCorner.X, (f32)pos.LowerRightCorner.Y, 0.f);

			v[4].Pos = core::vector3df((f32)pos.LowerRightCorner.X, (f32)pos.LowerRightCorner.Y, 0.f);
			v[5].Pos = core::vector3df((f32)pos.UpperLeftCorner.X, (f32)pos.LowerRightCorner.Y, 0.f);

			v[6].Pos = core::vector3df((f32)pos.UpperLeftCorner.X, (f32)pos.LowerRightCorner.Y, 0.f);
			v[7].Pos = core::vector3df((f32)pos.UpperLeftCorner.X, (f32)pos.UpperLeftCorner.Y, 0.f);

			const u16 indexList[] = { 0,1,2,3,4,5,6,7 };

			draw2DVertexPrimitiveList(v, 8, indexList, 4, EVT_STANDARD, scene::EPT_LINES, EIT_16BIT);
		}

		//! Draw a 2d rectangle
		void CNullDriver::draw2DRectangle(SColor color, const core::rect<s32>& pos, const core::rect<s32>* clip)
		{
			draw2DRectangle(pos, color, color, color, color, clip);
		}

		void CNullDriver::batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
			const irr::core::array < SColor>& color,
			const irr::core::array <core::rect<s32>>* clip)
		{
			irr::core::array < SColor> colorLeftUp(color);
			irr::core::array < SColor> colorRightUp(color);
			irr::core::array < SColor> colorLeftDown(color);
			irr::core::array < SColor> colorRightDown(color);
			
			batchDraw2DRectangles(pos, colorLeftUp, colorRightUp, colorLeftDown, colorRightDown, clip);
		}

		//! Draws a 2d rectangle with a gradient.
		void CNullDriver::draw2DRectangle(const core::rect<s32>& pos,
			SColor colorLeftUp, SColor colorRightUp, SColor colorLeftDown, SColor colorRightDown,
			const core::rect<s32>* clip)
		{
		}
		void CNullDriver::batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
			irr::core::array < SColor>& colorLeftUp, irr::core::array < SColor>& colorRightUp,
			irr::core::array < SColor>& colorLeftDown, irr::core::array < SColor>& colorRightDown,
			const irr::core::array <core::rect<s32>>* clip)
		{

			for(u32 i = 0; i < pos.size(); i++)
			{
				draw2DRectangle(pos[i], colorLeftUp[i], colorRightUp[i], colorLeftDown[i], colorRightDown[i], clip ? &(*clip)[i] : 0);
			}
		}

		//! Draws a 2d line.
		void CNullDriver::draw2DLine(const core::position2d<s32>& start,
			const core::position2d<s32>& end, SColor color)
		{

		}

		//! Draws a pixel
		void CNullDriver::drawPixel(u32 x, u32 y, const SColor& color)
		{
		}

		//! Draws a non filled concyclic regular 2d polyon.
		void CNullDriver::draw2DPolygon(core::position2d<s32> center,
			f32 radius, video::SColor color, s32 count)
		{
			if (count < 2)
				return;

			core::array<video::S3DVertex> vertices;
			core::array<u16> indices;

			vertices.reallocate(count * 2 + 2);
			indices.reallocate(count * 2 + 2);

			video::S3DVertex v;
			v.Color = color;

			core::position2d<s32> first;
			core::position2d<s32> a, b;

			for (s32 j = 0; j < count; ++j)
			{
				b = a;

				f32 p = j / (f32)count * (core::PI * 2);
				a = center + core::position2d<s32>((s32)(sin(p) * radius), (s32)(cos(p) * radius));

				if (j == 0)
					first = a;
				else
				{
					v.Pos = core::vector3df((f32)a.X, (f32)a.Y, 0.f);
					vertices.push_back(v);
					v.Pos = core::vector3df((f32)b.X, (f32)b.Y, 0.f);
					vertices.push_back(v);

					indices.push_back(indices.size());
					indices.push_back(indices.size());
				}
			}
			v.Pos = core::vector3df((f32)a.X, (f32)a.Y, 0.f);
			vertices.push_back(v);
			v.Pos = core::vector3df((f32)first.X, (f32)first.Y, 0.f);
			vertices.push_back(v);

			indices.push_back(indices.size());
			indices.push_back(indices.size());

			draw2DVertexPrimitiveList(vertices.const_pointer(), vertices.size(), indices.const_pointer(), indices.size() / 2, EVT_STANDARD, scene::EPT_LINES, EIT_16BIT);

			vertices.clear();
			indices.clear();
		}

		//! returns color format
		ECOLOR_FORMAT CNullDriver::getColorFormat() const
		{
			return ECF_R5G6B5;
		}

		//! returns screen size
		const core::dimension2d<u32>& CNullDriver::getScreenSize() const
		{
			return ScreenSize;
		}

		//! returns the current render target size,
		//! or the screen size if render targets are not implemented
		const core::dimension2d<u32>& CNullDriver::getCurrentRenderTargetSize() const
		{
			return ScreenSize;
		}

		// returns current frames per second value
		s32 CNullDriver::getFPS() const
		{
			return FPSCounter.getFPS();
		}

		//! returns amount of primitives (mostly triangles) were drawn in the last frame.
		//! very useful method for statistics.
		u32 CNullDriver::getPrimitiveCountDrawn(u32 param) const
		{
			return (0 == param) ? FPSCounter.getPrimitive() : (1 == param) ? FPSCounter.getPrimitiveAverage() : FPSCounter.getPrimitiveTotal();
		}

		//! Sets the dynamic ambient light color. The default color is
		//! (0,0,0,0) which means it is dark.
		//! \param color: New color of the ambient light.
		void CNullDriver::setAmbientLight(const SColorf& color)
		{
			AmbientLight = color;
		}

		//! \return Returns the name of the video driver. Example: In case of the DIRECT3D8
		//! driver, it would return "Direct3D8".

		const wchar_t* CNullDriver::getName() const
		{
			return L"Irrlicht NullDevice";
		}

		//! Draws a shadow volume into the stencil buffer. To draw a stencil shadow, do
		//! this: Frist, draw all geometry. Then use this method, to draw the shadow
		//! volume. Then, use IVideoDriver::drawStencilShadow() to visualize the shadow.
		void CNullDriver::drawStencilShadowVolume(const core::array<core::vector3df>& triangles, bool zfail, u32 debugDataVisible)
		{
		}

		//! Fills the stencil shadow with color. After the shadow volume has been drawn
		//! into the stencil buffer using IVideoDriver::drawStencilShadowVolume(), use this
		//! to draw the color of the shadow.
		void CNullDriver::drawStencilShadow(bool clearStencilBuffer,
			video::SColor leftUpEdge, video::SColor rightUpEdge,
			video::SColor leftDownEdge, video::SColor rightDownEdge)
		{
		}

		//! deletes all dynamic lights there are
		void CNullDriver::deleteAllDynamicLights()
		{
			Lights.set_used(0);
		}

		//! adds a dynamic light
		s32 CNullDriver::addDynamicLight(const SLight& light)
		{
			Lights.push_back(light);
			return Lights.size() - 1;
		}

		//! Turns a dynamic light on or off
		//! \param lightIndex: the index returned by addDynamicLight
		//! \param turnOn: true to turn the light on, false to turn it off
		void CNullDriver::turnLightOn(s32 lightIndex, bool turnOn)
		{
			// Do nothing
		}

		//! returns the maximal amount of dynamic lights the device can handle
		u32 CNullDriver::getMaximalDynamicLightAmount() const
		{
			return 0;
		}

		//! Returns current amount of dynamic lights set
		//! \return Current amount of dynamic lights set
		u32 CNullDriver::getDynamicLightCount() const
		{
			return Lights.size();
		}

		//! Returns light data which was previously set by IVideoDriver::addDynamicLight().
		//! \param idx: Zero based index of the light. Must be greater than 0 and smaller
		//! than IVideoDriver()::getDynamicLightCount.
		//! \return Light data.
		const SLight& CNullDriver::getDynamicLight(u32 idx) const
		{
			if (idx < Lights.size())
				return Lights[idx];
			else
				return *((SLight*)0);
		}

		//! Creates a boolean alpha channel of the texture based of an color key.
		void CNullDriver::makeColorKeyTexture(video::ITexture* texture,
			video::SColor color,
			bool zeroTexels) const
		{
			if (!texture)
				return;

			if (texture->getColorFormat() != ECF_A1R5G5B5 &&
				texture->getColorFormat() != ECF_A8R8G8B8)
			{
				os::Printer::log("Error: Unsupported texture color format for making color key channel.", ELL_ERROR);
				return;
			}

			if (texture->getColorFormat() == ECF_A1R5G5B5)
			{
				u16* p = (u16*)texture->lock();

				if (!p)
				{
					os::Printer::log("Could not lock texture for making color key channel.", ELL_ERROR);
					return;
				}

				const core::dimension2d<u32> dim = texture->getSize();
				const u32 pitch = texture->getPitch() / 2;

				// color with alpha disabled (i.e. fully transparent)
				const u16 refZeroAlpha = (0x7fff & color.toA1R5G5B5());

				const u32 pixels = pitch * dim.Height;

				for (u32 pixel = 0; pixel < pixels; ++pixel)
				{
					// If the color matches the reference color, ignoring alphas,
					// set the alpha to zero.
					if (((*p) & 0x7fff) == refZeroAlpha)
					{
						if (zeroTexels)
							(*p) = 0;
						else
							(*p) = refZeroAlpha;
					}

					++p;
				}

				texture->unlock();
			}
			else
			{
				u32* p = (u32*)texture->lock();

				if (!p)
				{
					os::Printer::log("Could not lock texture for making color key channel.", ELL_ERROR);
					return;
				}

				core::dimension2d<u32> dim = texture->getSize();
				u32 pitch = texture->getPitch() / 4;

				// color with alpha disabled (fully transparent)
				const u32 refZeroAlpha = 0x00ffffff & color.color;

				const u32 pixels = pitch * dim.Height;
				for (u32 pixel = 0; pixel < pixels; ++pixel)
				{
					// If the color matches the reference color, ignoring alphas,
					// set the alpha to zero.
					if (((*p) & 0x00ffffff) == refZeroAlpha)
					{
						if (zeroTexels)
							(*p) = 0;
						else
							(*p) = refZeroAlpha;
					}

					++p;
				}

				texture->unlock();
			}
			texture->regenerateMipMapLevels();
		}

		//! Creates an boolean alpha channel of the texture based of an color key position.
		void CNullDriver::makeColorKeyTexture(video::ITexture* texture,
			core::position2d<s32> colorKeyPixelPos,
			bool zeroTexels) const
		{
			if (!texture)
				return;

			if (texture->getColorFormat() != ECF_A1R5G5B5 &&
				texture->getColorFormat() != ECF_A8R8G8B8)
			{
				os::Printer::log("Error: Unsupported texture color format for making color key channel.", ELL_ERROR);
				return;
			}

			SColor colorKey;

			if (texture->getColorFormat() == ECF_A1R5G5B5)
			{
				u16* p = (u16*)texture->lock(ETLM_READ_ONLY);

				if (!p)
				{
					os::Printer::log("Could not lock texture for making color key channel.", ELL_ERROR);
					return;
				}

				u32 pitch = texture->getPitch() / 2;

				const u16 key16Bit = 0x7fff & p[colorKeyPixelPos.Y * pitch + colorKeyPixelPos.X];

				colorKey = video::A1R5G5B5toA8R8G8B8(key16Bit);
			}
			else
			{
				u32* p = (u32*)texture->lock(ETLM_READ_ONLY);

				if (!p)
				{
					os::Printer::log("Could not lock texture for making color key channel.", ELL_ERROR);
					return;
				}

				u32 pitch = texture->getPitch() / 4;
				colorKey = 0x00ffffff & p[colorKeyPixelPos.Y * pitch + colorKeyPixelPos.X];
			}

			texture->unlock();
			makeColorKeyTexture(texture, colorKey, zeroTexels);
		}

		//! Creates a normal map from a height map texture.
		//! \param amplitude: Constant value by which the height information is multiplied.
		void CNullDriver::makeNormalMapTexture(video::ITexture* texture, f32 amplitude) const
		{
			if (!texture)
				return;

			if (texture->getColorFormat() != ECF_A1R5G5B5 &&
				texture->getColorFormat() != ECF_A8R8G8B8)
			{
				os::Printer::log("Error: Unsupported texture color format for making normal map.", ELL_ERROR);
				return;
			}

			core::dimension2d<u32> dim = texture->getSize();
			amplitude = amplitude / 255.0f;
			f32 vh = dim.Height / (f32)dim.Width;
			f32 hh = dim.Width / (f32)dim.Height;

			if (texture->getColorFormat() == ECF_A8R8G8B8)
			{
				// ECF_A8R8G8B8 version

				s32* p = (s32*)texture->lock();

				if (!p)
				{
					os::Printer::log("Could not lock texture for making normal map.", ELL_ERROR);
					return;
				}

				// copy texture

				u32 pitch = texture->getPitch() / 4;

				s32* in = new s32[dim.Height * pitch];
				memcpy(in, p, dim.Height * pitch * 4);

				for (s32 x = 0; x < s32(pitch); ++x)
					for (s32 y = 0; y < s32(dim.Height); ++y)
					{
						// TODO: this could be optimized really a lot

						core::vector3df h1((x - 1) * hh, nml32(x - 1, y, pitch, dim.Height, in) * amplitude, y * vh);
						core::vector3df h2((x + 1) * hh, nml32(x + 1, y, pitch, dim.Height, in) * amplitude, y * vh);
						//core::vector3df v1(x*hh, nml32(x, y-1, pitch, dim.Height, in)*amplitude, (y-1)*vh);
						//core::vector3df v2(x*hh, nml32(x, y+1, pitch, dim.Height, in)*amplitude, (y+1)*vh);
						core::vector3df v1(x * hh, nml32(x, y + 1, pitch, dim.Height, in) * amplitude, (y - 1) * vh);
						core::vector3df v2(x * hh, nml32(x, y - 1, pitch, dim.Height, in) * amplitude, (y + 1) * vh);

						core::vector3df v = v1 - v2;
						core::vector3df h = h1 - h2;

						core::vector3df n = v.crossProduct(h);
						n.normalize();
						n *= 0.5f;
						n += core::vector3df(0.5f, 0.5f, 0.5f); // now between 0 and 1
						n *= 255.0f;

						s32 height = (s32)nml32(x, y, pitch, dim.Height, in);
						p[y * pitch + x] = video::SColor(
							height, // store height in alpha
							(s32)n.X, (s32)n.Z, (s32)n.Y).color;
					}

				delete[] in;
				texture->unlock();
			}
			else
			{
				// ECF_A1R5G5B5 version

				s16* p = (s16*)texture->lock();

				if (!p)
				{
					os::Printer::log("Could not lock texture for making normal map.", ELL_ERROR);
					return;
				}

				u32 pitch = texture->getPitch() / 2;

				// copy texture

				s16* in = new s16[dim.Height * pitch];
				memcpy(in, p, dim.Height * pitch * 2);

				for (s32 x = 0; x < s32(pitch); ++x)
					for (s32 y = 0; y < s32(dim.Height); ++y)
					{
						// TODO: this could be optimized really a lot

						core::vector3df h1((x - 1) * hh, nml16(x - 1, y, pitch, dim.Height, in) * amplitude, y * vh);
						core::vector3df h2((x + 1) * hh, nml16(x + 1, y, pitch, dim.Height, in) * amplitude, y * vh);
						core::vector3df v1(x * hh, nml16(x, y - 1, pitch, dim.Height, in) * amplitude, (y - 1) * vh);
						core::vector3df v2(x * hh, nml16(x, y + 1, pitch, dim.Height, in) * amplitude, (y + 1) * vh);

						core::vector3df v = v1 - v2;
						core::vector3df h = h1 - h2;

						core::vector3df n = v.crossProduct(h);
						n.normalize();
						n *= 0.5f;
						n += core::vector3df(0.5f, 0.5f, 0.5f); // now between 0 and 1
						n *= 255.0f;

						p[y * pitch + x] = video::RGBA16((u32)n.X, (u32)n.Z, (u32)n.Y);
					}

				delete[] in;
				texture->unlock();
			}

			texture->regenerateMipMapLevels();
		}

		//! Returns the maximum amount of primitives (mostly vertices) which
		//! the device is able to render with one drawIndexedTriangleList
		//! call.
		u32 CNullDriver::getMaximalPrimitiveCount() const
		{
			return 0xFFFFFFFF;
		}

		//! checks triangle count and print warning if wrong
		bool CNullDriver::checkPrimitiveCount(u32 prmCount) const
		{
			const u32 m = getMaximalPrimitiveCount();

			if (prmCount > m)
			{
				char tmp[1024];
				sprintf(tmp, "Could not draw triangles, too many primitives(%u), maxium is %u.", prmCount, m);
				os::Printer::log(tmp, ELL_ERROR);
				return false;
			}

			return true;
		}

		//! Enables or disables a texture creation flag.
		void CNullDriver::setTextureCreationFlag(E_TEXTURE_CREATION_FLAG flag, bool enabled)
		{
			if (enabled && ((flag == ETCF_ALWAYS_16_BIT) || (flag == ETCF_ALWAYS_32_BIT)
				|| (flag == ETCF_OPTIMIZED_FOR_QUALITY) || (flag == ETCF_OPTIMIZED_FOR_SPEED)))
			{
				// disable other formats
				setTextureCreationFlag(ETCF_ALWAYS_16_BIT, false);
				setTextureCreationFlag(ETCF_ALWAYS_32_BIT, false);
				setTextureCreationFlag(ETCF_OPTIMIZED_FOR_QUALITY, false);
				setTextureCreationFlag(ETCF_OPTIMIZED_FOR_SPEED, false);
			}

			// set flag
			TextureCreationFlags = (TextureCreationFlags & (~flag)) |
				((((u32)!enabled) - 1) & flag);
		}

		//! Returns if a texture creation flag is enabled or disabled.
		bool CNullDriver::getTextureCreationFlag(E_TEXTURE_CREATION_FLAG flag) const
		{
			return (TextureCreationFlags & flag) != 0;
		}

		//! Limits the anisotropic filtering of every material layer.
		void CNullDriver::setAnisotropyLimit(u8 limit)
		{
			AnisotropyLimit = core::clamp<u8>(limit, 1, 16);
		}

		//! Creates a software image from a file.
		IImage* CNullDriver::createImageFromFile(const io::path& filename)
		{
			if (!filename.size())
				return 0;

			IImage* image = 0;
			io::IReadFile* file = FileSystem->createAndOpenFile(filename);

			if (file)
			{
				image = createImageFromFile(file);
				file->drop();
			}
			else
				os::Printer::log("Could not open file of image", filename, ELL_WARNING);

			return image;
		}

		//! Creates a software image from a file.
		IImage* CNullDriver::createImageFromFile(io::IReadFile* file)
		{
			if (!file)
				return 0;

			IImage* image = 0;

			s32 i;

			// try to load file based on file extension
			for (i = SurfaceLoader.size() - 1; i >= 0; --i)
			{
				if (SurfaceLoader[i]->isALoadableFileExtension(file->getFileName()))
				{
					// reset file position which might have changed due to previous loadImage calls
					file->seek(0);
					image = SurfaceLoader[i]->loadImage(file);
					if (image)
						return image;
				}
			}

			// try to load file based on what is in it
			for (i = SurfaceLoader.size() - 1; i >= 0; --i)
			{
				// dito
				file->seek(0);
				if (SurfaceLoader[i]->isALoadableFileFormat(file))
				{
					file->seek(0);
					image = SurfaceLoader[i]->loadImage(file);
					if (image)
						return image;
				}
			}

			return 0; // failed to load
		}

		//! Writes the provided image to disk file
		bool CNullDriver::writeImageToFile(IImage* image, const io::path& filename, u32 param)
		{
			io::IWriteFile* file = FileSystem->createAndWriteFile(filename);
			if (!file)
				return false;

			bool result = writeImageToFile(image, file, param);
			file->drop();

			return result;
		}

		//! Writes the provided image to a file.
		bool CNullDriver::writeImageToFile(IImage* image, io::IWriteFile* file, u32 param)
		{
			if (!file)
				return false;

			for (s32 i = SurfaceWriter.size() - 1; i >= 0; --i)
			{
				if (SurfaceWriter[i]->isAWriteableFileExtension(file->getFileName()))
				{
					std::cout << "Suitable extention found " << std::endl;
					bool written = SurfaceWriter[i]->writeImage(file, image, param);
					if (written)
						return true;
				}
			}
			return false; // failed to write
		}

		//! Creates a software image from a byte array.
		IImage* CNullDriver::createImageFromData(ECOLOR_FORMAT format,
			const core::dimension2d<u32>& size,
			void* data, bool ownForeignMemory,
			bool deleteMemory)
		{
			if (IImage::isRenderTargetOnlyFormat(format))
			{
				os::Printer::log("Could not create IImage, format only supported for render target textures.", ELL_WARNING);
				return 0;
			}

			return new CImage(format, size, data, ownForeignMemory, deleteMemory);
		}

		//! Creates an empty software image.
		IImage* CNullDriver::createImage(ECOLOR_FORMAT format, const core::dimension2d<u32>& size)
		{
			if (IImage::isRenderTargetOnlyFormat(format))
			{
				os::Printer::log("Could not create IImage, format only supported for render target textures.", ELL_WARNING);
				return 0;
			}

			return new CImage(format, size);
		}

		//! Creates a software image from another image.
		IImage* CNullDriver::createImage(ECOLOR_FORMAT format, IImage* imageToCopy)
		{
			os::Printer::log("Deprecated method, please create an empty image instead and use copyTo().", ELL_WARNING);
			if (IImage::isRenderTargetOnlyFormat(format))
			{
				os::Printer::log("Could not create IImage, format only supported for render target textures.", ELL_WARNING);
				return 0;
			}

			CImage* tmp = new CImage(format, imageToCopy->getDimension());
			imageToCopy->copyTo(tmp);
			return tmp;
		}

		//! Creates a software image from part of another image.
		IImage* CNullDriver::createImage(IImage* imageToCopy, const core::position2d<s32>& pos, const core::dimension2d<u32>& size)
		{
			os::Printer::log("Deprecated method, please create an empty image instead and use copyTo().", ELL_WARNING);
			CImage* tmp = new CImage(imageToCopy->getColorFormat(), imageToCopy->getDimension());
			imageToCopy->copyTo(tmp, core::position2di(0, 0), core::recti(pos, size));
			return tmp;
		}

		//! Creates a software image from part of a texture.
		IImage* CNullDriver::createImage(ITexture* texture, const core::position2d<s32>& pos, const core::dimension2d<u32>& size)
		{
			if (IImage::isCompressedFormat(texture->getColorFormat()))
			{
				os::Printer::log("createImage: not from a block compressed texture", texture->getName().getPath(), ELL_ERROR);
				return 0;
			}
			// make sure to avoid buffer overruns
			// make the vector a separate variable for g++ 3.x
			const core::dimension2d<u32>& whole = texture->getSize();
			const core::vector2d<u32> leftUpper(core::min_(static_cast<u32>(pos.X), whole.Width),
				core::min_(static_cast<u32>(pos.Y), whole.Height));
			const core::rect<u32> clamped(leftUpper,
				core::dimension2du(core::min_(size.Width, whole.Width - leftUpper.X), core::min_(size.Height, whole.Height - leftUpper.Y)));
			if (!clamped.getArea())
				return 0;
			u8* src = static_cast<u8*>(texture->lock(ETLM_READ_ONLY));
			if (!src)
				return 0;
			IImage* image = new CImage(texture->getColorFormat(), clamped.getSize());
			u8* dst = static_cast<u8*>(image->lock());
			src += clamped.UpperLeftCorner.Y * texture->getPitch() + image->getBytesPerPixel() * clamped.UpperLeftCorner.X;
			for (u32 i = 0; i < clamped.getHeight(); ++i)
			{
				memcpy(dst, src, clamped.getWidth() * image->getBytesPerPixel());
				src += texture->getPitch();
				dst += image->getPitch();
			}
			image->unlock();
			texture->unlock();
			return image;
		}

		//! Sets the fog mode.
		void CNullDriver::setFog(SColor color, E_FOG_TYPE fogType, f32 start, f32 end,
			f32 density, bool pixelFog, bool rangeFog)
		{
			FogColor = color;
			FogType = fogType;
			FogStart = start;
			FogEnd = end;
			FogDensity = density;
			PixelFog = pixelFog;
			RangeFog = rangeFog;
		}

		//! Gets the fog mode.
		void CNullDriver::getFog(SColor& color, E_FOG_TYPE& fogType, f32& start, f32& end,
			f32& density, bool& pixelFog, bool& rangeFog)
		{
			color = FogColor;
			fogType = FogType;
			start = FogStart;
			end = FogEnd;
			density = FogDensity;
			pixelFog = PixelFog;
			rangeFog = RangeFog;
		}


		void CNullDriver::dispatchComputeShader(const core::vector3d<u32>& groupCount, scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst)
		{
		}

		//! Draws a mesh buffer
		void CNullDriver::drawMeshBuffer(const scene::IMeshBuffer* mb)
		{
			if (!mb || !mb->isVertexBufferCompatible())
				return;

			const scene::IIndexBuffer* const indices = mb->getIndexBuffer();
			const bool indexed = indices && indices->getIndexCount();
			u32 instanceCount = 1;
			u32 vertexCount = 0;
			for (u32 i = 0; i < mb->getVertexBufferCount(); ++i)
			{
				const scene::IVertexBuffer* const vertices = mb->getVertexBuffer(i);
				if (!vertices)
					continue;
				if (mb->getVertexDescriptor() && mb->getVertexDescriptor()->getInstanceDataStepRate(i) == EIDSR_PER_INSTANCE)
					instanceCount = vertices->getVertexCount() * mb->getVertexDescriptor()->getInstancesPerRecord(i);
				else
					vertexCount = vertices->getVertexCount();
			}
			if (indexed && indices->getType() == EIT_16BIT && vertexCount > 65536)
				os::Printer::log("Too many vertices for 16bit index type, render artifacts may occur.");

			PrimitivesDrawn += instanceCount * scene::IMeshBuffer::getPrimitiveCount(mb->getPrimitiveType(),
				indexed ? indices->getIndexCount() : vertexCount);

			/*
			SHWBufferLink *HWBuffer=getBufferLink(mb);

			if (HWBuffer)
				drawHardwareBuffer(HWBuffer);
			else
				drawVertexPrimitiveList(mb->getVertexBuffer(), mb->getIndexBuffer(), mb->getVertexDescriptor(), mb->getIndexBuffer()->getIndexCount() / 3, scene::EPT_TRIANGLES);*/
		}

		void CNullDriver::countPrimitives(const scene::IMeshBuffer* mb, const SDrawRange& range)
		{
			PrimitivesDrawn += range.InstanceCount * scene::IMeshBuffer::getPrimitiveCount(mb->getPrimitiveType(), range.ElementCount);
		}

		//! Draws the normals of a mesh buffer
		void CNullDriver::drawMeshBufferNormals(const scene::IMeshBuffer* mb, f32 length, SColor color)
		{
			if (!mb || !mb->isVertexBufferCompatible())
				return;

			const bool normalize = mb->getMaterial().NormalizeNormals;

			int Found = 0;

			video::IVertexDescriptor* vd = mb->getVertexDescriptor();

			u32 positionBufferID = 0;
			u32 positionOffset = 0;

			u32 normalBufferID = 0;
			u32 normalOffset = 0;

			const u32 attributeCount = vd->getAttributeCount();

			for (u32 i = 0; i < attributeCount; ++i)
			{
				video::IVertexAttribute* attribute = vd->getAttribute(i);

				switch (attribute->getSemantic())
				{
				case video::EVAS_POSITION:
					positionBufferID = attribute->getBufferID();
					positionOffset = attribute->getOffset();
					++Found;
					break;
				case video::EVAS_NORMAL:
					normalBufferID = attribute->getBufferID();
					normalOffset = attribute->getOffset();
					++Found;
					break;
				default:
					break;
				}
			}

			if (Found != 2)
				return;

			core::vector3df* position = 0;
			core::vector3df* normal = 0;

			scene::IIndexBuffer* ib = mb->getIndexBuffer();
			scene::IVertexBuffer* vbP = mb->getVertexBuffer(positionBufferID);
			scene::IVertexBuffer* vbN = mb->getVertexBuffer(normalBufferID);

			const u32 vertexSizeP = vbP->getVertexSize();
			const u32 vertexCountP = vbP->getVertexCount();
			const u32 vertexSizeN = vbN->getVertexSize();
			const u32 vertexCountN = vbN->getVertexCount();

			u8* positionData = static_cast<u8*>(vbP->getVertices());
			positionData += positionOffset;

			u8* normalData = static_cast<u8*>(vbN->getVertices());
			normalData += normalOffset;

			scene::IMeshBuffer* meshBuffer = new scene::CMeshBuffer<S3DVertex>(VertexDescriptor[0], ib->getType());
			meshBuffer->setPrimitiveType(scene::EPT_LINES);

			scene::IVertexBuffer* vertexBuffer = meshBuffer->getVertexBuffer(0);
			scene::IIndexBuffer* indexBuffer = meshBuffer->getIndexBuffer();

			vertexBuffer->reallocate(vertexCountP * 2);
			indexBuffer->reallocate(vertexCountP * 2);

			for (u32 i = 0; i < vertexCountP; ++i)
			{
				indexBuffer->addIndex(i * 2);
				indexBuffer->addIndex(i * 2 + 1);

				position = (core::vector3df*)(positionData + vertexSizeP * i);
				normal = (core::vector3df*)(normalData + vertexSizeN * i);

				core::vector3df normalizedNormal = *normal;

				if (normalize)
					normalizedNormal.normalize();

				S3DVertex vert;
				vert.Color = color;
				vert.Pos = *position;
				vertexBuffer->addVertex(&vert);
				vert.Pos = *position + (normalizedNormal * length);
				vertexBuffer->addVertex(&vert);
			}

			drawMeshBuffer(meshBuffer);

			meshBuffer->drop();
		}

		IVertexDescriptor* CNullDriver::addVertexDescriptor(const core::stringc& pName)
		{
			concurrency::reader_writer_lock::scoped_lock guard(vertexDescriptorLock);
			for (u32 i = 0; i < VertexDescriptor.size(); ++i)
				if (pName == VertexDescriptor[i]->getName())
					return VertexDescriptor[i];

			CVertexDescriptor* vertexDescriptor = new CVertexDescriptor(pName, VertexDescriptor.size());
			VertexDescriptor.push_back(vertexDescriptor);

			return vertexDescriptor;
		}

		IVertexDescriptor* CNullDriver::getVertexDescriptor(u32 id) const
		{
			concurrency::reader_writer_lock::scoped_lock_read guard(vertexDescriptorLock);
			if (id < VertexDescriptor.size())
				return VertexDescriptor[id];

			return 0;
		}

		IVertexDescriptor* CNullDriver::getVertexDescriptor(const core::stringc& pName) const
		{
			concurrency::reader_writer_lock::scoped_lock_read guard(vertexDescriptorLock);
			for (u32 i = 0; i < VertexDescriptor.size(); ++i)
				if (pName == VertexDescriptor[i]->getName())
					return VertexDescriptor[i];

			return 0;
		}

		u32 CNullDriver::getVertexDescriptorCount() const
		{
			concurrency::reader_writer_lock::scoped_lock_read guard(vertexDescriptorLock);
			return VertexDescriptor.size();
		}

		std::shared_ptr<IHardwareBuffer> CNullDriver::createHardwareBuffer(scene::IIndexBuffer* indexBuffer)
		{
			return 0;
		}

		std::shared_ptr<IHardwareBuffer> CNullDriver::createHardwareBuffer(scene::IVertexBuffer* vertexBuffer)
		{
			return 0;
		}

		std::shared_ptr<IHardwareBuffer> CNullDriver::createHardwareBuffer(scene::IComputeBuffer* computeBuffer)
		{
			return 0;
		}



		bool CNullDriver::isHardwareBufferRecommend(const scene::IMeshBuffer* mb)
		{
			if (!mb || (mb->getHardwareMappingHint_Index() == scene::EHM_NEVER && mb->getHardwareMappingHint_Vertex() == scene::EHM_NEVER))
			{
#ifdef debug
				if (mb->getHardwareMappingHint_Index() == scene::EHM_NEVER)
					os::Printer::log("index flagged never");
				if (mb->getHardwareMappingHint_Vertex() == scene::EHM_NEVER)
					os::Printer::log("vertex flagged never");
#endif
				return false;
			}

			if (mb->getVertexBuffer()->getVertexCount() < MinVertexCountForVBO)
			{
#ifdef debug
				os::Printer::log("Buffer to small");
#endif
				return false;
			}

			return true;
		}

		//! Create occlusion query.
		/** Use node for identification and mesh for occlusion test. */
		void CNullDriver::addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, const scene::IMesh* mesh)
		{
			if (!node)
				return;
			if (!mesh)
			{
				if ((node->getType() != scene::ESNT_MESH) && (node->getType() != scene::ESNT_ANIMATED_MESH))
					return;
				else if (node->getType() == scene::ESNT_MESH)
					mesh = std::static_pointer_cast<scene::IMeshSceneNode>(node)->getMesh();
				else
					mesh = std::static_pointer_cast<scene::IAnimatedMeshSceneNode>(node)->getMesh()->getMesh(0);
				if (!mesh)
					return;
			}

			//search for query
			s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			if (index != -1)
			{
				if (OcclusionQueries[index].Mesh != mesh)
				{
					OcclusionQueries[index].Mesh->drop();
					OcclusionQueries[index].Mesh = mesh;
					mesh->grab();
				}
			}
			else
			{
				OcclusionQueries.push_back(SOccQuery(node, mesh));
				node->setAutomaticCulling(node->getAutomaticCulling() | scene::EAC_OCC_QUERY);
			}
		}

		//! Remove occlusion query.
		void CNullDriver::removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node)
		{
			//search for query
			s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			if (index != -1)
			{
				node->setAutomaticCulling(node->getAutomaticCulling() & ~scene::EAC_OCC_QUERY);
				OcclusionQueries.erase(index);
			}
		}

		//! Remove all occlusion queries.
		void CNullDriver::removeAllOcclusionQueries()
		{
			for (s32 i = OcclusionQueries.size() - 1; i >= 0; --i)
			{
				removeOcclusionQuery(OcclusionQueries[i].Node);
			}
		}

		//! Run occlusion query. Draws mesh stored in query.
		/** If the mesh shall be rendered visible, use
		flag to enable the proper material setting. */
		void CNullDriver::runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible)
		{
			if (!node)
				return;
			s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			if (index == -1)
				return;
			OcclusionQueries[index].Run = 0;
			if (!visible)
			{
				SMaterial mat;
				mat.Lighting = false;
				mat.AntiAliasing = 0;
				mat.ColorMask = ECP_NONE;
				mat.GouraudShading = false;
				// Une requete d'occlusion demande "quelle part de CET objet est visible ?", et
				// l'objet a en general DEJA ete dessine dans la passe de scene : il a donc ecrit sa
				// propre profondeur, et ses fragments retombent ici EXACTEMENT sur la valeur
				// stockee. Le ECFN_GREATER par defaut de SMaterial (Z inverse) est une comparaison
				// STRICTE : elle rejette cette egalite, et le compte s'effondre a quelques pixels de
				// bruit de z-fighting au lieu de la surface reelle. Il faut donc accepter l'egalite.
				mat.ZBuffer = ECFN_GREATEREQUAL;
				mat.ZWriteEnable = false;
				setMaterial(mat);
			}
			setTransform(video::ETS_WORLD, node->getAbsoluteTransformation());
			const scene::IMesh* mesh = OcclusionQueries[index].Mesh;
			for (u32 i = 0; i < mesh->getMeshBufferCount(); ++i)
			{
				if (visible)
					setMaterial(mesh->getMeshBuffer(i)->getMaterial());
				drawMeshBuffer(mesh->getMeshBuffer(i));
			}
		}

		//! Run all occlusion queries. Draws all meshes stored in queries.
		/** If the meshes shall not be rendered visible, use
		overrideMaterial to disable the color and depth buffer. */
		void CNullDriver::runAllOcclusionQueries(bool visible)
		{
			for (u32 i = 0; i < OcclusionQueries.size(); ++i)
				runOcclusionQuery(OcclusionQueries[i].Node, visible);
		}

		//! Update occlusion query. Retrieves results from GPU.
		/** If the query shall not block, set the flag to false.
		Update might not occur in this case, though */
		void CNullDriver::updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block)
		{
		}

		//! Update all occlusion queries. Retrieves results from GPU.
		/** If the query shall not block, set the flag to false.
		Update might not occur in this case, though */
		void CNullDriver::updateAllOcclusionQueries(bool block)
		{
			for (u32 i = 0; i < OcclusionQueries.size(); ++i)
			{
				if (OcclusionQueries[i].Run == u32(~0))
					continue;
				updateOcclusionQuery(OcclusionQueries[i].Node, block);
				++OcclusionQueries[i].Run;
				if (OcclusionQueries[i].Run > 1000)
					removeOcclusionQuery(OcclusionQueries[i].Node);
			}
		}

		//! Return query result.
		/** Return value is the number of visible pixels/fragments.
		The value is a safe approximation, i.e. can be larger then the
		actual value of pixels. */
		u32 CNullDriver::getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const
		{
			return ~0;
		}

		//! Create a named GPU timer.
		void CNullDriver::addGpuTimer(const core::stringc& name)
		{
			if (GpuTimers.linear_search(SGpuTimer(name)) == -1)
				GpuTimers.push_back(SGpuTimer(name));
		}

		//! Remove a GPU timer.
		void CNullDriver::removeGpuTimer(const core::stringc& name)
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index != -1)
				GpuTimers.erase(index);
		}

		//! Remove all GPU timers.
		void CNullDriver::removeAllGpuTimers()
		{
			for (s32 i = GpuTimers.size() - 1; i >= 0; --i)
				removeGpuTimer(GpuTimers[i].Name);
		}

		//! Start timing name. No-op here; real drivers issue the GPU query.
		void CNullDriver::beginGpuTimer(const core::stringc& name)
		{
		}

		//! Stop timing name. No-op here; real drivers issue the GPU query.
		void CNullDriver::endGpuTimer(const core::stringc& name)
		{
		}

		//! Update timer. No-op here; real drivers poll the GPU query.
		void CNullDriver::updateGpuTimer(const core::stringc& name, bool block)
		{
		}

		//! Update all GPU timers. No-op here; real drivers poll the GPU queries.
		void CNullDriver::updateAllGpuTimers(bool block)
		{
			for (u32 i = 0; i < GpuTimers.size(); ++i)
				updateGpuTimer(GpuTimers[i].Name, block);
		}

		//! Return timer result, in milliseconds of GPU time. Always 0 here.
		f32 CNullDriver::getGpuTimerResult(const core::stringc& name) const
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			return index != -1 ? GpuTimers[index].Result : 0.f;
		}

		//! Only used by the internal engine. Used to notify the driver that
		//! the window was resized.
		void CNullDriver::OnResize(const core::dimension2d<u32>& size)
		{
			if (ViewPort.getWidth() == (s32)ScreenSize.Width &&
				ViewPort.getHeight() == (s32)ScreenSize.Height)
				ViewPort = core::rect<s32>(core::position2d<s32>(0, 0),
					core::dimension2di(size));

			ScreenSize = size;
		}

		// adds a material renderer and drops it afterwards. To be used for internal creation
		s32 CNullDriver::addAndDropMaterialRenderer(IMaterialRenderer* m)
		{
			s32 i = addMaterialRenderer(m);

			if (m)
				m->drop();

			return i;
		}

		//! Adds a new material renderer to the video device.
		s32 CNullDriver::addMaterialRenderer(IMaterialRenderer* renderer, const char* name)
		{
			if (!renderer)
				return -1;

			SMaterialRenderer r;
			r.Renderer = renderer;
			r.Name = name;

			std::lock_guard<std::shared_mutex> lck(shaderArrayLock);
			if (name == 0 && (MaterialRenderers.size() < (sizeof(sBuiltInMaterialTypeNames) / sizeof(char*)) - 1))
			{
				// set name of built in renderer so that we don't have to implement name
				// setting in all available renderers.
				r.Name = sBuiltInMaterialTypeNames[MaterialRenderers.size()];
			}
			MaterialRenderers.push_back(r);
			renderer->grab();

			return MaterialRenderers.size() - 1;
		}

		//! Sets the name of a material renderer.
		void CNullDriver::setMaterialRendererName(s32 idx, const char* name)
		{
			std::lock_guard<std::shared_mutex> lck(shaderArrayLock);
			if (idx < s32(sizeof(sBuiltInMaterialTypeNames) / sizeof(char*)) - 1 ||
				idx >= (s32)MaterialRenderers.size())
				return;

			MaterialRenderers[idx].Name = name;
		}

		namespace
		{
			s32 packStencilFace(const SStencilFace& face)
			{
				return face.Func | face.FailOp << 8 | face.DepthFailOp << 16 | face.PassOp << 24;
			}

			SStencilFace unpackStencilFace(s32 packed)
			{
				SStencilFace face;
				face.Func = packed & 0xff;
				face.FailOp = (packed >> 8) & 0xff;
				face.DepthFailOp = (packed >> 16) & 0xff;
				face.PassOp = (packed >> 24) & 0xff;
				return face;
			}
		}

		//! Creates material attributes list from a material, usable for serialization and more.
		io::IAttributes* CNullDriver::createAttributesFromMaterial(const video::SMaterial& material,
			io::SAttributeReadWriteOptions* options)
		{
			io::CAttributes* attr = new io::CAttributes(this);

			attr->addEnum("Type", material.MaterialType, sBuiltInMaterialTypeNames);

			attr->addColor("Ambient", material.AmbientColor);
			attr->addColor("Diffuse", material.DiffuseColor);
			attr->addColor("Emissive", material.EmissiveColor);
			attr->addColor("Specular", material.SpecularColor);

			attr->addFloat("Shininess", material.Shininess);
			attr->addFloat("Param1", material.MaterialTypeParam);
			attr->addFloat("Param2", material.MaterialTypeParam2);

			core::stringc prefix = "Texture";
			u32 i;
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				if (options && (options->Flags & io::EARWF_USE_RELATIVE_PATHS) && options->Filename && material.getTexture(i))
				{
					io::path path = FileSystem->getRelativeFilename(
						FileSystem->getAbsolutePath(material.getTexture(i)->getName()), options->Filename);
					attr->addTexture((prefix + core::stringc(i + 1)).c_str(), material.getTexture(i), path);
				}
				else
					attr->addTexture((prefix + core::stringc(i + 1)).c_str(), material.getTexture(i));
			}

			attr->addBool("Wireframe", material.Wireframe);
			attr->addBool("GouraudShading", material.GouraudShading);
			attr->addBool("Lighting", material.Lighting);
			attr->addBool("ZWriteEnable", material.ZWriteEnable);
			attr->addInt("ZBuffer", material.ZBuffer);
			attr->addBool("BackfaceCulling", material.BackfaceCulling);
			attr->addBool("FrontfaceCulling", material.FrontfaceCulling);
			attr->addBool("FogEnable", material.FogEnable);
			attr->addBool("NormalizeNormals", material.NormalizeNormals);
			attr->addBool("UseMipMaps", material.UseMipMaps);
			attr->addInt("AntiAliasing", material.AntiAliasing);
			attr->addInt("ColorMask", material.ColorMask);
			attr->addInt("TargetColorMask", (s32)material.TargetColorMask);
			attr->addInt("ColorMaterial", material.ColorMaterial);
			attr->addInt("PolygonOffsetFactor", material.PolygonOffsetFactor);
			attr->addEnum("PolygonOffsetDirection", material.PolygonOffsetDirection, video::PolygonOffsetDirectionNames);
			attr->addInt("LogicOp", material.LogicOp);
			attr->addBool("ConservativeRaster", material.ConservativeRaster);
			attr->addInt("SampleMask", (s32)material.SampleMask);
			attr->addFloat("PolygonOffsetDepthBias", material.PolygonOffsetDepthBias);
			attr->addFloat("PolygonOffsetSlopeScale", material.PolygonOffsetSlopeScale);
			attr->addFloat("PolygonOffsetClamp", material.PolygonOffsetClamp);
			attr->addFloat("DepthBoundsMin", material.DepthBoundsMin);
			attr->addFloat("DepthBoundsMax", material.DepthBoundsMax);
			attr->addBool("DepthClamp", material.DepthClamp);
			attr->addInt("ShadingRate", material.ShadingRate);
			attr->addBool("Stencil", material.Stencil.Enable);
			attr->addInt("StencilRef", material.Stencil.Ref);
			attr->addInt("StencilReadMask", material.Stencil.ReadMask);
			attr->addInt("StencilWriteMask", material.Stencil.WriteMask);
			attr->addInt("StencilFront", packStencilFace(material.Stencil.Front));
			attr->addInt("StencilBack", packStencilFace(material.Stencil.Back));
			// The factors as bits: they are packed, and written as a number they would be lost.
			attr->addInt("BlendOperation", material.BlendOperation & 0xf);
			attr->addInt("BlendFactor", (s32)IR(material.BlendFactor));
			attr->addInt("TargetBlendOperation", (s32)material.TargetBlendOperation);
			if (material.TargetBlendOperation)
			{
				prefix = "TargetBlendFactor";
				for (i = 0; i < MATERIAL_MAX_BLEND_TARGETS - 1; ++i)
					attr->addInt((prefix + core::stringc(i + 1)).c_str(), (s32)material.TargetBlendFactor[i]);
			}
			attr->addColorf("BlendConstant", material.BlendConstant);

			prefix = "BilinearFilter";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addBool((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].BilinearFilter);
			prefix = "TrilinearFilter";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addBool((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].TrilinearFilter);
			prefix = "AnisotropicFilter";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addInt((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].AnisotropicFilter);
			prefix = "TextureWrapU";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addEnum((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].TextureWrapU, aTextureClampNames);
			prefix = "TextureWrapV";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addEnum((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].TextureWrapV, aTextureClampNames);
			prefix = "TextureWrapW";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addEnum((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].TextureWrapW, aTextureClampNames);
			prefix = "LODBias";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addInt((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].LODBias);
			prefix = "MinMaxFilter";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addInt((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].MinMaxFilter);
			prefix = "MinLod";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addFloat((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].MinLod);
			prefix = "MaxLod";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addFloat((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].MaxLod);
			prefix = "CompareFunc";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addInt((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].CompareFunc);
			prefix = "BorderColor";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				attr->addColor((prefix + core::stringc(i + 1)).c_str(), material.TextureLayer[i].BorderColor);

			return attr;
		}

		//! Fills an SMaterial structure from attributes.
		void CNullDriver::fillMaterialStructureFromAttributes(video::SMaterial& outMaterial, io::IAttributes* attr)
		{
			outMaterial.MaterialType = video::EMT_SOLID;

			core::stringc name = attr->getAttributeAsString("Type");

			u32 i;
			{
				std::shared_lock<std::shared_mutex> lck(shaderArrayLock);
				for (i = 0; i < MaterialRenderers.size(); ++i)
					if (name == MaterialRenderers[i].Name)
					{
						outMaterial.MaterialType = (video::E_MATERIAL_TYPE)i;
						break;
					}
			}

			outMaterial.AmbientColor = attr->getAttributeAsColor("Ambient");
			outMaterial.DiffuseColor = attr->getAttributeAsColor("Diffuse");
			outMaterial.EmissiveColor = attr->getAttributeAsColor("Emissive");
			outMaterial.SpecularColor = attr->getAttributeAsColor("Specular");

			outMaterial.Shininess = attr->getAttributeAsFloat("Shininess");
			outMaterial.MaterialTypeParam = attr->getAttributeAsFloat("Param1");
			outMaterial.MaterialTypeParam2 = attr->getAttributeAsFloat("Param2");

			core::stringc prefix = "Texture";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				outMaterial.setTexture(i, attr->getAttributeAsTexture((prefix + core::stringc(i + 1)).c_str()));

			outMaterial.Wireframe = attr->getAttributeAsBool("Wireframe");
			outMaterial.GouraudShading = attr->getAttributeAsBool("GouraudShading");
			outMaterial.Lighting = attr->getAttributeAsBool("Lighting");
			outMaterial.ZWriteEnable = attr->getAttributeAsBool("ZWriteEnable");
			outMaterial.ZBuffer = (u8)attr->getAttributeAsInt("ZBuffer");
			outMaterial.BackfaceCulling = attr->getAttributeAsBool("BackfaceCulling");
			outMaterial.FrontfaceCulling = attr->getAttributeAsBool("FrontfaceCulling");
			outMaterial.FogEnable = attr->getAttributeAsBool("FogEnable");
			outMaterial.NormalizeNormals = attr->getAttributeAsBool("NormalizeNormals");
			if (attr->existsAttribute("UseMipMaps")) // legacy
				outMaterial.UseMipMaps = attr->getAttributeAsBool("UseMipMaps");
			else
				outMaterial.UseMipMaps = true;

			// default 0 is ok
			outMaterial.AntiAliasing = attr->getAttributeAsInt("AntiAliasing");
			if (attr->existsAttribute("ColorMask"))
				outMaterial.ColorMask = attr->getAttributeAsInt("ColorMask");
			if (attr->existsAttribute("TargetColorMask"))
				outMaterial.TargetColorMask = (u32)attr->getAttributeAsInt("TargetColorMask");
			if (attr->existsAttribute("ColorMaterial"))
				outMaterial.ColorMaterial = attr->getAttributeAsInt("ColorMaterial");
			if (attr->existsAttribute("PolygonOffsetFactor"))
				outMaterial.PolygonOffsetFactor = attr->getAttributeAsInt("PolygonOffsetFactor");
			if (attr->existsAttribute("PolygonOffsetDirection"))
				outMaterial.PolygonOffsetDirection = (video::E_POLYGON_OFFSET)attr->getAttributeAsEnumeration("PolygonOffsetDirection", video::PolygonOffsetDirectionNames);
			// Absent in files written before these existed: the defaults stand.
			if (attr->existsAttribute("LogicOp"))
				outMaterial.LogicOp = attr->getAttributeAsInt("LogicOp");
			if (attr->existsAttribute("ConservativeRaster"))
				outMaterial.ConservativeRaster = attr->getAttributeAsBool("ConservativeRaster");
			if (attr->existsAttribute("SampleMask"))
				outMaterial.SampleMask = (u32)attr->getAttributeAsInt("SampleMask");
			if (attr->existsAttribute("PolygonOffsetDepthBias"))
				outMaterial.PolygonOffsetDepthBias = attr->getAttributeAsFloat("PolygonOffsetDepthBias");
			if (attr->existsAttribute("PolygonOffsetSlopeScale"))
				outMaterial.PolygonOffsetSlopeScale = attr->getAttributeAsFloat("PolygonOffsetSlopeScale");
			if (attr->existsAttribute("PolygonOffsetClamp"))
				outMaterial.PolygonOffsetClamp = attr->getAttributeAsFloat("PolygonOffsetClamp");
			if (attr->existsAttribute("DepthBoundsMin"))
				outMaterial.DepthBoundsMin = attr->getAttributeAsFloat("DepthBoundsMin");
			if (attr->existsAttribute("DepthBoundsMax"))
				outMaterial.DepthBoundsMax = attr->getAttributeAsFloat("DepthBoundsMax");
			if (attr->existsAttribute("DepthClamp"))
				outMaterial.DepthClamp = attr->getAttributeAsBool("DepthClamp");
			if (attr->existsAttribute("ShadingRate"))
				outMaterial.ShadingRate = (u8)attr->getAttributeAsInt("ShadingRate");
			if (attr->existsAttribute("Stencil"))
			{
				outMaterial.Stencil.Enable = attr->getAttributeAsBool("Stencil");
				outMaterial.Stencil.Ref = (u8)attr->getAttributeAsInt("StencilRef");
				outMaterial.Stencil.ReadMask = (u8)attr->getAttributeAsInt("StencilReadMask");
				outMaterial.Stencil.WriteMask = (u8)attr->getAttributeAsInt("StencilWriteMask");
				outMaterial.Stencil.Front = unpackStencilFace(attr->getAttributeAsInt("StencilFront"));
				outMaterial.Stencil.Back = unpackStencilFace(attr->getAttributeAsInt("StencilBack"));
			}
			if (attr->existsAttribute("BlendOperation"))
			{
				outMaterial.BlendOperation = (E_BLEND_OPERATION)(attr->getAttributeAsInt("BlendOperation") & 0xf);
				outMaterial.BlendFactor = FR((u32)attr->getAttributeAsInt("BlendFactor"));
				outMaterial.BlendConstant = attr->getAttributeAsColorf("BlendConstant");
				outMaterial.TargetBlendOperation = (u32)attr->getAttributeAsInt("TargetBlendOperation");
				prefix = "TargetBlendFactor";
				for (i = 0; i < MATERIAL_MAX_BLEND_TARGETS - 1; ++i)
					outMaterial.TargetBlendFactor[i] = outMaterial.TargetBlendOperation ?
						(u32)attr->getAttributeAsInt((prefix + core::stringc(i + 1)).c_str()) : 0;
			}
			prefix = "BilinearFilter";
			if (attr->existsAttribute(prefix.c_str())) // legacy
				outMaterial.setFlag(EMF_BILINEAR_FILTER, attr->getAttributeAsBool(prefix.c_str()));
			else
				for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
					outMaterial.TextureLayer[i].BilinearFilter = attr->getAttributeAsBool((prefix + core::stringc(i + 1)).c_str());

			prefix = "TrilinearFilter";
			if (attr->existsAttribute(prefix.c_str())) // legacy
				outMaterial.setFlag(EMF_TRILINEAR_FILTER, attr->getAttributeAsBool(prefix.c_str()));
			else
				for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
					outMaterial.TextureLayer[i].TrilinearFilter = attr->getAttributeAsBool((prefix + core::stringc(i + 1)).c_str());

			prefix = "AnisotropicFilter";
			if (attr->existsAttribute(prefix.c_str())) // legacy
				outMaterial.setFlag(EMF_ANISOTROPIC_FILTER, attr->getAttributeAsBool(prefix.c_str()));
			else
				for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
					outMaterial.TextureLayer[i].AnisotropicFilter = attr->getAttributeAsInt((prefix + core::stringc(i + 1)).c_str());

			prefix = "TextureWrap";
			if (attr->existsAttribute(prefix.c_str())) // legacy
			{
				for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				{
					outMaterial.TextureLayer[i].TextureWrapU = (E_TEXTURE_CLAMP)attr->getAttributeAsEnumeration((prefix + core::stringc(i + 1)).c_str(), aTextureClampNames);
					outMaterial.TextureLayer[i].TextureWrapV = outMaterial.TextureLayer[i].TextureWrapU;
				}
			}
			else
			{
				for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				{
					outMaterial.TextureLayer[i].TextureWrapU = (E_TEXTURE_CLAMP)attr->getAttributeAsEnumeration((prefix + "U" + core::stringc(i + 1)).c_str(), aTextureClampNames);
					outMaterial.TextureLayer[i].TextureWrapV = (E_TEXTURE_CLAMP)attr->getAttributeAsEnumeration((prefix + "V" + core::stringc(i + 1)).c_str(), aTextureClampNames);
				}
			}

			prefix = "TextureWrapW";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				if (attr->existsAttribute((prefix + core::stringc(i + 1)).c_str()))
					outMaterial.TextureLayer[i].TextureWrapW = (E_TEXTURE_CLAMP)attr->getAttributeAsEnumeration((prefix + core::stringc(i + 1)).c_str(), aTextureClampNames);

			// default 0 is ok
			prefix = "LODBias";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				outMaterial.TextureLayer[i].LODBias = attr->getAttributeAsInt((prefix + core::stringc(i + 1)).c_str());
			prefix = "MinMaxFilter";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				if (attr->existsAttribute((prefix + core::stringc(i + 1)).c_str()))
					outMaterial.TextureLayer[i].MinMaxFilter = attr->getAttributeAsInt((prefix + core::stringc(i + 1)).c_str());
			prefix = "MinLod";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				if (attr->existsAttribute((prefix + core::stringc(i + 1)).c_str()))
					outMaterial.TextureLayer[i].MinLod = attr->getAttributeAsFloat((prefix + core::stringc(i + 1)).c_str());
			prefix = "MaxLod";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				if (attr->existsAttribute((prefix + core::stringc(i + 1)).c_str()))
					outMaterial.TextureLayer[i].MaxLod = attr->getAttributeAsFloat((prefix + core::stringc(i + 1)).c_str());
			prefix = "CompareFunc";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				if (attr->existsAttribute((prefix + core::stringc(i + 1)).c_str()))
					outMaterial.TextureLayer[i].CompareFunc = attr->getAttributeAsInt((prefix + core::stringc(i + 1)).c_str());
			prefix = "BorderColor";
			for (i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				if (attr->existsAttribute((prefix + core::stringc(i + 1)).c_str()))
					outMaterial.TextureLayer[i].BorderColor = attr->getAttributeAsColor((prefix + core::stringc(i + 1)).c_str());
		}

		//! Returns driver and operating system specific data about the IVideoDriver.
		const SExposedVideoData& CNullDriver::getExposedVideoData()
		{
			return ExposedData;
		}

		//! Returns type of video driver
		E_DRIVER_TYPE CNullDriver::getDriverType() const
		{
			return EDT_NULL;
		}

		//! deletes all material renderers
		void CNullDriver::deleteMaterialRenders()
		{
			std::lock_guard<std::shared_mutex> lck(shaderArrayLock);
			// delete material renderers
			for (u32 i = 0; i < MaterialRenderers.size(); ++i)
				if (MaterialRenderers[i].Renderer)
					MaterialRenderers[i].Renderer->drop();

			MaterialRenderers.clear();
		}

		//! Returns pointer to material renderer or null
		IMaterialRenderer* CNullDriver::getMaterialRenderer(u32 idx)
		{
			std::shared_lock<std::shared_mutex> lck(shaderArrayLock);
			if (idx < MaterialRenderers.size())
				return MaterialRenderers[idx].Renderer;
			else
				return 0;
		}

		//! Returns amount of currently available material renderers.
		u32 CNullDriver::getMaterialRendererCount() const
		{
			std::shared_lock<std::shared_mutex> lck(shaderArrayLock);
			return MaterialRenderers.size();
		}

		//! Returns name of the material renderer
		const char* CNullDriver::getMaterialRendererName(u32 idx) const
		{
			std::shared_lock<std::shared_mutex> lck(shaderArrayLock);
			if (idx < MaterialRenderers.size())
				return MaterialRenderers[idx].Name.c_str();

			return 0;
		}

		//! Returns pointer to the IGPUProgrammingServices interface.
		IGPUProgrammingServices* CNullDriver::getGPUProgrammingServices()
		{
			return this;
		}

		//! Adds a new material renderer to the VideoDriver, based on a high level shading language.
		s32 CNullDriver::addHighLevelShaderMaterial(
			const c8* vertexShaderProgram,

			const c8* vertexShaderEntryPointName,

			E_VERTEX_SHADER_TYPE vsCompileTarget,

			const c8* pixelShaderProgram,

			const c8* pixelShaderEntryPointName,

			E_PIXEL_SHADER_TYPE psCompileTarget,

			const c8* geometryShaderProgram,

			const c8* geometryShaderEntryPointName,

			E_GEOMETRY_SHADER_TYPE gsCompileTarget,

			scene::E_PRIMITIVE_TYPE inType,

			scene::E_PRIMITIVE_TYPE outType,

			u32 verticesOut,

			IShaderConstantSetCallBack* callback,

			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut, s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			os::Printer::log("High level shader materials not available (yet) in this driver, sorry");
			return -1;
		}

		s32 CNullDriver::addHighLevelShaderMaterial(
			const c8* vertexShaderProgram,

			const c8* vertexShaderEntryPointName,

			E_VERTEX_SHADER_TYPE vsCompileTarget,

			const c8* pixelShaderProgram,

			const c8* pixelShaderEntryPointName,

			E_PIXEL_SHADER_TYPE psCompileTarget,

			const c8* geometryShaderProgram,

			const c8* geometryShaderEntryPointName,

			E_GEOMETRY_SHADER_TYPE gsCompileTarget,

			const c8* hullShaderProgram,

			const c8* hullShaderEntryPointName,

			E_HULL_SHADER_TYPE hsCompileTarget,

			const c8* domainShaderProgram,

			const c8* domainShaderEntryPointName,
			E_DOMAIN_SHADER_TYPE dsCompileTarget,

			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut,
			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			os::Printer::log("Hull And domain Shader not yet availible sorry");
			return -1;
		}

		//! Like IGPUProgrammingServices::addShaderMaterial() (look there for a detailed description),
		//! but tries to load the programs from files.
		s32 CNullDriver::addHighLevelShaderMaterialFromFiles(
			const io::path& vertexShaderProgramFileName,

			const c8* vertexShaderEntryPointName,

			E_VERTEX_SHADER_TYPE vsCompileTarget,

			const io::path& pixelShaderProgramFileName,

			const c8* pixelShaderEntryPointName,

			E_PIXEL_SHADER_TYPE psCompileTarget,

			const io::path& geometryShaderProgramFileName,

			const c8* geometryShaderEntryPointName,

			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType,
			scene::E_PRIMITIVE_TYPE outType,

			u32 verticesOut,

			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			io::IReadFile* vsfile = 0;
			io::IReadFile* psfile = 0;
			io::IReadFile* gsfile = 0;

			if (vertexShaderProgramFileName.size())
			{
				vsfile = FileSystem->createAndOpenFile(vertexShaderProgramFileName);
				if (!vsfile)
				{
					os::Printer::log("Could not open vertex shader program file",
						vertexShaderProgramFileName, ELL_WARNING);
				}
			}

			if (pixelShaderProgramFileName.size())
			{
				psfile = FileSystem->createAndOpenFile(pixelShaderProgramFileName);
				if (!psfile)
				{
					os::Printer::log("Could not open pixel shader program file",
						pixelShaderProgramFileName, ELL_WARNING);
				}
			}

			if (geometryShaderProgramFileName.size())
			{
				gsfile = FileSystem->createAndOpenFile(geometryShaderProgramFileName);
				if (!gsfile)
				{
					os::Printer::log("Could not open geometry shader program file",
						geometryShaderProgramFileName, ELL_WARNING);
				}
			}

			s32 result = addHighLevelShaderMaterialFromFiles(
				vsfile, vertexShaderEntryPointName, vsCompileTarget,
				psfile, pixelShaderEntryPointName, psCompileTarget,
				gsfile, geometryShaderEntryPointName, gsCompileTarget,
				inType, outType, verticesOut,
				callback, baseMaterial, vertexTypeOut, userData, shadingLang);

			if (psfile)
				psfile->drop();

			if (vsfile)
				vsfile->drop();

			if (gsfile)
				gsfile->drop();

			return result;
		}

		//! Like IGPUProgrammingServices::addShaderMaterial() (look there for a detailed description),
		//! but tries to load the programs from files.
		s32 CNullDriver::addHighLevelShaderMaterialFromFiles(
			const io::path& vertexShaderProgramFileName,

			const c8* vertexShaderEntryPointName,

			E_VERTEX_SHADER_TYPE vsCompileTarget,

			const io::path& pixelShaderProgramFileName,

			const c8* pixelShaderEntryPointName,

			E_PIXEL_SHADER_TYPE psCompileTarget,

			const io::path& geometryShaderProgramFileName,

			const c8* geometryShaderEntryPointName,

			E_GEOMETRY_SHADER_TYPE gsCompileTarget,

			const io::path& hullShaderProgramFileName,

			const c8* hullShaderEntryPointName,

			E_HULL_SHADER_TYPE hsCompileTarget,

			const io::path& domainShaderProgramFileName,

			const c8* domainShaderEntryPointName,
			E_DOMAIN_SHADER_TYPE dsCompileTarget,

			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut,
			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			io::IReadFile* vsfile = 0;
			io::IReadFile* psfile = 0;
			io::IReadFile* gsfile = 0;
			io::IReadFile* hsfile = 0;
			io::IReadFile* dsfile = 0;

			if (vertexShaderProgramFileName.size())
			{
				vsfile = FileSystem->createAndOpenFile(vertexShaderProgramFileName);
				if (!vsfile)
				{
					os::Printer::log("Could not open vertex shader program file",
						vertexShaderProgramFileName, ELL_WARNING);
				}
			}

			if (pixelShaderProgramFileName.size())
			{
				psfile = FileSystem->createAndOpenFile(pixelShaderProgramFileName);
				if (!psfile)
				{
					os::Printer::log("Could not open pixel shader program file",
						pixelShaderProgramFileName, ELL_WARNING);
				}
			}

			if (geometryShaderProgramFileName.size())
			{
				gsfile = FileSystem->createAndOpenFile(geometryShaderProgramFileName);
				if (!gsfile)
				{
					os::Printer::log("Could not open geometry shader program file",
						geometryShaderProgramFileName, ELL_WARNING);
				}
			}

			if (hullShaderProgramFileName.size())
			{
				hsfile = FileSystem->createAndOpenFile(hullShaderProgramFileName);
				if (!hsfile)
				{
					os::Printer::log("Could not open geometry shader program file",
						hullShaderProgramFileName, ELL_WARNING);
				}
			}
			if (domainShaderProgramFileName.size())
			{
				dsfile = FileSystem->createAndOpenFile(domainShaderProgramFileName);
				if (!dsfile)
				{
					os::Printer::log("Could not open geometry shader program file",
						domainShaderProgramFileName, ELL_WARNING);
				}
			}

			s32 result = addHighLevelShaderMaterialFromFiles(
				vsfile, vertexShaderEntryPointName, vsCompileTarget,
				psfile, pixelShaderEntryPointName, psCompileTarget,
				gsfile, geometryShaderEntryPointName, gsCompileTarget,
				hsfile, hullShaderEntryPointName, hsCompileTarget,
				dsfile, domainShaderEntryPointName, dsCompileTarget,
				inType, outType, verticesOut,
				callback, baseMaterial, vertexTypeOut, userData, shadingLang);

			if (psfile)
				psfile->drop();

			if (vsfile)
				vsfile->drop();

			if (gsfile)
				gsfile->drop();

			if (hsfile)
				hsfile->drop();

			if (dsfile)
				dsfile->drop();

			return result;
		}

			s32 CNullDriver::addComputeShader(const c8* computeShaderProgram,
				const c8* computeShaderEntryPointName,
				E_COMPUTE_SHADER_TYPE csCompileTarget,
				IShaderConstantSetCallBack* callback,
				s32 userData) {
				return -1;
			};
			s32 CNullDriver::addComputeShaderFromFile(const io::path& computeShaderProgramFileName,
				const c8* computeShaderEntryPointName,
				E_COMPUTE_SHADER_TYPE csCompileTarget,
				IShaderConstantSetCallBack* callback ,
				s32 userData)
			{
				c8* cs = 0;

				if (computeShaderProgramFileName.size())
				{
					io::IReadFile* csfile = FileSystem->createAndOpenFile(computeShaderProgramFileName);
					if (!csfile)
					{
						os::Printer::log("Could not open compute shader program file",
														computeShaderProgramFileName, ELL_WARNING);
					}
					else
					{
						const long size = csfile->getSize();
						if (size)
						{
							cs = new c8[size + 2];
							csfile->read(cs, size);
							cs[size] = 0;
							cs[size + 1] = EOF;
						}
						csfile->drop();
					}
				}

				s32 result = addComputeShader(
					cs, computeShaderEntryPointName, csCompileTarget,
					callback, userData);

				return result;
			}

		//! Like IGPUProgrammingServices::addShaderMaterial() (look there for a detailed description),
		//! but tries to load the programs from files.
		s32 CNullDriver::addHighLevelShaderMaterialFromFiles(
			io::IReadFile* vertexShaderProgram,

			const c8* vertexShaderEntryPointName,

			E_VERTEX_SHADER_TYPE vsCompileTarget,

			io::IReadFile* pixelShaderProgram,

			const c8* pixelShaderEntryPointName,

			E_PIXEL_SHADER_TYPE psCompileTarget,

			io::IReadFile* geometryShaderProgram,

			const c8* geometryShaderEntryPointName,

			E_GEOMETRY_SHADER_TYPE gsCompileTarget,

			io::IReadFile* hullShaderProgram,

			const c8* hullShaderEntryPointName,

			E_HULL_SHADER_TYPE hsCompileTarget,

			io::IReadFile* domainShaderProgram,

			const c8* domainShaderEntryPointName,
			E_DOMAIN_SHADER_TYPE dsCompileTarget,

			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut,
			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			c8* vs = 0;
			c8* ps = 0;
			c8* gs = 0;
			c8* hs = 0;
			c8* ds = 0;

			if (vertexShaderProgram)
			{
				const long size = vertexShaderProgram->getSize();
				if (size)
				{
					vs = new c8[size + 2];
					vertexShaderProgram->read(vs, size);
					vs[size] = 0;
					vs[size + 1] = EOF;
				}
			}

			if (pixelShaderProgram)
			{
				const long size = pixelShaderProgram->getSize();
				if (size)
				{
					// if both handles are the same we must reset the file
					if (pixelShaderProgram == vertexShaderProgram)
						pixelShaderProgram->seek(0);
					ps = new c8[size + 2];
					pixelShaderProgram->read(ps, size);
					ps[size] = 0;
					ps[size + 1] = EOF;
				}
			}

			if (geometryShaderProgram)
			{
				const long size = geometryShaderProgram->getSize();
				if (size)
				{
					// if both handles are the same we must reset the file
					if ((geometryShaderProgram == vertexShaderProgram) ||
						(geometryShaderProgram == pixelShaderProgram))
						geometryShaderProgram->seek(0);
					gs = new c8[size + 2];
					geometryShaderProgram->read(gs, size);
					gs[size] = 0;
					gs[size + 1] = EOF;
				}
			}

			if (hullShaderProgram)
			{
				const long size = hullShaderProgram->getSize();
				if (size)
				{
					// if both handles are the same we must reset the file
					if ((hullShaderProgram == vertexShaderProgram) ||
						(hullShaderProgram == pixelShaderProgram) ||
						(hullShaderProgram == geometryShaderProgram))
						hullShaderProgram->seek(0);
					hs = new c8[size + 2];
					hullShaderProgram->read(hs, size);
					hs[size] = 0;
					hs[size + 1] = EOF;
				}
			}

			if (domainShaderProgram)
			{
				const long size = domainShaderProgram->getSize();
				if (size)
				{
					// if both handles are the same we must reset the file
					if ((domainShaderProgram == vertexShaderProgram) ||
						(domainShaderProgram == pixelShaderProgram) ||
						(domainShaderProgram == geometryShaderProgram) ||
						(domainShaderProgram == hullShaderProgram))
						domainShaderProgram->seek(0);
					ds = new c8[size + 2];
					domainShaderProgram->read(ds, size);
					ds[size] = 0;
					ds[size + 1] = EOF;
				}
			}

			s32 result = this->addHighLevelShaderMaterial(
				vs, vertexShaderEntryPointName, vsCompileTarget,
				ps, pixelShaderEntryPointName, psCompileTarget,
				gs, geometryShaderEntryPointName, gsCompileTarget,
				hs, hullShaderEntryPointName, hsCompileTarget,
				ds, domainShaderEntryPointName, dsCompileTarget,
				inType, outType, verticesOut,
				callback, baseMaterial, vertexTypeOut, userData, shadingLang);

			delete[] vs;
			delete[] ps;
			delete[] gs;
			delete[] hs;
			delete[] ds;

			return result;
		}

		s32 CNullDriver::addHighLevelShaderMaterialFromFiles(
			io::IReadFile* vertexShaderProgram,

			const c8* vertexShaderEntryPointName,

			E_VERTEX_SHADER_TYPE vsCompileTarget,

			io::IReadFile* pixelShaderProgram,

			const c8* pixelShaderEntryPointName,

			E_PIXEL_SHADER_TYPE psCompileTarget,

			io::IReadFile* geometryShaderProgram,

			const c8* geometryShaderEntryPointName,

			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType,
			scene::E_PRIMITIVE_TYPE outType,

			u32 verticesOut,

			IShaderConstantSetCallBack* callback,

			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut, s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			c8* vs = 0;
			c8* ps = 0;
			c8* gs = 0;

			if (vertexShaderProgram)
			{
				const long size = vertexShaderProgram->getSize();
				if (size)
				{
					vs = new c8[size + 2];
					vertexShaderProgram->read(vs, size);
					vs[size] = 0;
					vs[size + 1] = EOF;
					if (shadingLang == EGSL_PCMP)
					{
						//this is legit abuse of this parameter
						vertexShaderEntryPointName = (c8*)size;
					}
				}
			}

			if (pixelShaderProgram)
			{
				const long size = pixelShaderProgram->getSize();
				if (size)
				{
					// if both handles are the same we must reset the file
					if (pixelShaderProgram == vertexShaderProgram)
						pixelShaderProgram->seek(0);
					ps = new c8[size + 2];
					pixelShaderProgram->read(ps, size);
					ps[size] = 0;
					ps[size + 1] = EOF;
					if (shadingLang == EGSL_PCMP)
					{
						//this is legit abuse of this parameter
						pixelShaderEntryPointName = (c8*)size;
					}
				}
			}

			if (geometryShaderProgram)
			{
				const long size = geometryShaderProgram->getSize();
				if (size)
				{
					// if both handles are the same we must reset the file
					if ((geometryShaderProgram == vertexShaderProgram) ||
						(geometryShaderProgram == pixelShaderProgram))
						geometryShaderProgram->seek(0);
					gs = new c8[size + 2];
					geometryShaderProgram->read(gs, size);
					gs[size] = 0;
					gs[size + 1] = EOF;
					if (shadingLang == EGSL_PCMP)
					{
						//this is legit abuse of this parameter
						geometryShaderEntryPointName = (c8*)size;
					}
				}
			}

			s32 result = this->addHighLevelShaderMaterial(
				vs, vertexShaderEntryPointName, vsCompileTarget,
				ps, pixelShaderEntryPointName, psCompileTarget,
				gs, geometryShaderEntryPointName, gsCompileTarget,
				inType, outType, verticesOut,
				callback, baseMaterial, vertexTypeOut, userData, shadingLang);

			delete[] vs;
			delete[] ps;
			delete[] gs;

			return result;
		}

		//! Adds a new material renderer to the VideoDriver, using pixel and/or
		//! vertex shaders to render geometry.
		s32 CNullDriver::addShaderMaterial(const c8* vertexShaderProgram,
			const c8* pixelShaderProgram,
			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial,
			s32 userData)
		{
			os::Printer::log("Shader materials not implemented yet in this driver, sorry.");
			return -1;
		}

		//! Like IGPUProgrammingServices::addShaderMaterial(), but tries to load the
		//! programs from files.
		s32 CNullDriver::addShaderMaterialFromFiles(io::IReadFile* vertexShaderProgram,
			io::IReadFile* pixelShaderProgram,
			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial,
			s32 userData)
		{
			c8* vs = 0;
			c8* ps = 0;

			if (vertexShaderProgram)
			{
				const long size = vertexShaderProgram->getSize();
				if (size)
				{
					vs = new c8[size + 1];
					vertexShaderProgram->read(vs, size);
					vs[size] = 0;
				}
			}

			if (pixelShaderProgram)
			{
				const long size = pixelShaderProgram->getSize();
				if (size)
				{
					ps = new c8[size + 1];
					pixelShaderProgram->read(ps, size);
					ps[size] = 0;
				}
			}

			s32 result = addShaderMaterial(vs, ps, callback, baseMaterial, userData);

			delete[] vs;
			delete[] ps;

			return result;
		}

		//! Like IGPUProgrammingServices::addShaderMaterial(), but tries to load the
		//! programs from files.
		s32 CNullDriver::addShaderMaterialFromFiles(const io::path& vertexShaderProgramFileName,
			const io::path& pixelShaderProgramFileName,
			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial,
			s32 userData)
		{
			io::IReadFile* vsfile = 0;
			io::IReadFile* psfile = 0;

			if (vertexShaderProgramFileName.size())
			{
				vsfile = FileSystem->createAndOpenFile(vertexShaderProgramFileName);
				if (!vsfile)
				{
					os::Printer::log("Could not open vertex shader program file",
						vertexShaderProgramFileName, ELL_WARNING);
					return -1;
				}
			}

			if (pixelShaderProgramFileName.size())
			{
				psfile = FileSystem->createAndOpenFile(pixelShaderProgramFileName);
				if (!psfile)
				{
					os::Printer::log("Could not open pixel shader program file",
						pixelShaderProgramFileName, ELL_WARNING);
					if (vsfile)
						vsfile->drop();
					return -1;
				}
			}

			s32 result = addShaderMaterialFromFiles(vsfile, psfile, callback,
				baseMaterial, userData);

			if (psfile)
				psfile->drop();

			if (vsfile)
				vsfile->drop();

			return result;
		}

		//! Creates a render target texture.
		ITexture* CNullDriver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format)
		{
			return 0;
		}

		//! Clears the ZBuffer.
		void CNullDriver::clearZBuffer()
		{
		}

		//! Returns a pointer to the mesh manipulator.
		scene::IMeshManipulator* CNullDriver::getMeshManipulator()
		{
			return MeshManipulator;
		}

		//! Returns an image created from the last rendered frame.
		IImage* CNullDriver::createScreenShot(video::ECOLOR_FORMAT format, video::E_RENDER_TARGET target)
		{
			return 0;
		}

		// prints renderer version
		void CNullDriver::printVersion()
		{
			core::stringw namePrint = L"Using renderer: ";
			namePrint += getName();
			os::Printer::log(namePrint.c_str(), ELL_INFORMATION);
		}

		//! creates a video driver
		IVideoDriver* createNullDriver(io::IFileSystem* io, const core::dimension2d<u32>& screenSize)
		{
			CNullDriver* nullDriver = new CNullDriver(io, screenSize);
			nullDriver->createVertexDescriptors();

			// create empty material renderers
			for (u32 i = 0; sBuiltInMaterialTypeNames[i]; ++i)
			{
				IMaterialRenderer* imr = new IMaterialRenderer();
				nullDriver->addMaterialRenderer(imr);
				imr->drop();
			}

			return nullDriver;
		}

		//! Set/unset a clipping plane.
		//! There are at least 6 clipping planes available for the user to set at will.
		//! \param index: The plane index. Must be between 0 and MaxUserClipPlanes.
		//! \param plane: The plane itself.
		//! \param enable: If true, enable the clipping plane else disable it.
		bool CNullDriver::setClipPlane(u32 index, const core::plane3df& plane, bool enable)
		{
			return false;
		}

		//! Enable/disable a clipping plane.
		void CNullDriver::enableClipPlane(u32 index, bool enable)
		{
			// not necessary
		}

		ITexture* CNullDriver::createRenderTargetTexture(const core::dimension2d<u32>& size,
			const c8* name)
		{
			os::Printer::log("createRenderTargetTexture is deprecated, use addRenderTargetTexture instead");
			ITexture* tex = addRenderTargetTexture(size, name);
			tex->grab();
			return tex;
		}

		void CNullDriver::setMinHardwareBufferVertexCount(u32 count)
		{
			MinVertexCountForVBO = count;
		}

		SOverrideMaterial& CNullDriver::getOverrideMaterial()
		{
			return OverrideMaterial;
		}

		//! Get the 2d override material for altering its values
		SMaterial& CNullDriver::getMaterial2D()
		{
			return OverrideMaterial2D;
		}

		//! Enable the 2d override material
		void CNullDriver::enableMaterial2D(bool enable)
		{
			OverrideMaterial2DEnabled = enable;
		}

		bool CNullDriver::checkRenderPass(SRenderPassDesc& desc, core::dimension2d<u32>& size, u32& samples, u32& slices) const
		{
			const u32 count = desc.Color.size();
			const bool hasDepth = desc.DepthStencil.Texture != 0;
			size = desc.Size;
			samples = desc.SampleCount;
			slices = 1;

			const c8* problem = 0;
			if (count > 8)
				problem = "more than 8 color targets";
			else if (!count && !hasDepth && (!size.Width || !size.Height || size.Width > getMaxTextureSize().Width ||
				size.Height > getMaxTextureSize().Height || !samples || samples > 8 || (samples & (samples - 1))))
				problem = "without a target it takes a Size and 1, 2, 4 or 8 samples";

			for (u32 i = 0; !problem && i < count + (hasDepth ? 1 : 0); ++i)
			{
				const bool depth = i == count;
				SRenderPassTarget& target = depth ? desc.DepthStencil : desc.Color[i];
				if (!target.Texture || target.Texture->getDriverType() != getDriverType())
				{
					problem = "a target without a texture of this driver";
					break;
				}
				const STextureInfo shape = getTextureInfo(target.Texture);
				const u32 all = target.Texture->getTextureType() == ETT_3D ?
					core::max_(shape.Slices >> core::min_(target.MipLevel, 31u), 1u) : shape.Slices;
				if (!shape.IsTarget || target.Texture->isDeptStencil() != depth)
				{
					problem = depth ? "DepthStencil has no depth format" : "a color target is not a render target texture";
					break;
				}
				if (target.MipLevel >= shape.MipLevels || target.FirstSlice >= all || target.SliceCount > all - target.FirstSlice)
				{
					problem = "a mip or slice the texture does not have";
					break;
				}
				if (!target.SliceCount)
					target.SliceCount = all - target.FirstSlice;
				for (u32 j = 0; j < i && !depth; ++j)
				{
					const SRenderPassTarget& other = desc.Color[j];
					const STextureInfo otherShape = getTextureInfo(other.Texture);
					const u32 first = shape.FirstSlice + target.FirstSlice, otherFirst = otherShape.FirstSlice + other.FirstSlice;
					if (shape.Owner == otherShape.Owner && shape.FirstMip + target.MipLevel == otherShape.FirstMip + other.MipLevel &&
						first < otherFirst + other.SliceCount && otherFirst < first + target.SliceCount)
						problem = "two targets share a mip and slice";
				}

				const core::dimension2d<u32> part(core::max_(target.Texture->getSize().Width >> target.MipLevel, 1u),
					core::max_(target.Texture->getSize().Height >> target.MipLevel, 1u));
				if (!i)
				{
					size = part;
					samples = shape.Samples;
					slices = target.SliceCount;
				}
				else if (!problem && (size != part || samples != shape.Samples || slices != target.SliceCount))
					problem = "the targets differ in size, samples or slice count";
			}
			if (!problem && desc.ViewMask)
			{
				if (!queryFeature(EVDF_MULTIVIEW))
					problem = "ViewMask needs EVDF_MULTIVIEW";
				else if (!count && !hasDepth)
					problem = "ViewMask needs a target";
				else if (getViewCount(desc.ViewMask) > core::min_(slices, ViewSupport.MaxViews))
					problem = "ViewMask names a slice the targets do not have, or one past \"MaxViews\"";
			}
			else if (!problem && slices > 1 && !queryFeature(EVDF_LAYERED_RENDERING))
				problem = "SliceCount above 1 needs EVDF_LAYERED_RENDERING";
			if (!problem && desc.ShadingRateImage)
			{
				const ITexture* const image = desc.ShadingRateImage;
				if (!ShadingRateTileSize)
					problem = "ShadingRateImage needs EVDF_SHADING_RATE_IMAGE";
				else if (image->getDriverType() != getDriverType())
					problem = "ShadingRateImage is not a texture of this driver";
				else
				{
					const STextureInfo shape = getTextureInfo(image);
					if (image->getColorFormat() != ECF_R8_UINT || image->getTextureType() != ETT_2D || shape.MipLevels != 1 || shape.Slices != 1 ||
						shape.Samples != 1 || shape.IsTarget || shape.IsTiled || shape.Owner != image)
						problem = "ShadingRateImage is an ECF_R8_UINT texture with one mip and slice, not a render target, view or tiled texture";
					else if (image->getSize().Width * ShadingRateTileSize < size.Width || image->getSize().Height * ShadingRateTileSize < size.Height)
						problem = "ShadingRateImage has fewer texels than the targets have tiles";
				}
			}
			if (!problem && (desc.ReadOnlyDepth || desc.ReadOnlyStencil))
			{
				if (!queryFeature(EVDF_READ_ONLY_DEPTH))
					problem = "ReadOnlyDepth and ReadOnlyStencil need EVDF_READ_ONLY_DEPTH";
				else if ((desc.ReadOnlyDepth && desc.ClearDepth) || (desc.ReadOnlyStencil && desc.ClearStencil))
					problem = "can not clear what is read only";
			}

			if (problem)
				os::Printer::log("setRenderPass", problem, ELL_ERROR);
			return !problem;
		}

		void CNullDriver::setViewSupport(const SViewSupport& support)
		{
			ViewSupport = support;
			DriverAttributes->setAttribute("MaxViews", (s32)support.MaxViews);
			DriverAttributes->setAttribute("MultiviewGeometry", (s32)support.Geometry);
			DriverAttributes->setAttribute("MultiviewTessellation", (s32)support.Tessellation);
		}

		u32 CNullDriver::getViewCount(u32 viewMask)
		{
			u32 count = 0;
			for (; viewMask; viewMask >>= 1)
				++count;
			return count;
		}

		bool CNullDriver::refusesViews(bool namesSlice, bool geometry, bool tessellation, bool streamOutput, bool mesh) const
		{
			const c8* problem = 0;
			if (!ViewMask)
				return false;
			if (streamOutput)
				problem = "a pass with a ViewMask has no stream output";
			else if (mesh)
				problem = "a pass with a ViewMask takes no mesh shaders";
			else if (namesSlice)
				problem = "in a pass with a ViewMask the slice comes from the mask, not from SV_RenderTargetArrayIndex";
			else if (geometry && !ViewSupport.Geometry)
				problem = "the device has no geometry shaders in a pass with a ViewMask";
			else if (tessellation && !ViewSupport.Tessellation)
				problem = "the device has no tessellation in a pass with a ViewMask";
			return problem && !refuse("draw", problem);
		}

		bool CNullDriver::writesReadOnly(bool depth, bool stencil)
		{
			if (!(depth && ReadOnlyDepth) && !(stencil && ReadOnlyStencil))
				return false;
			if (!WarnedReadOnlyDepth)
				os::Printer::log("a draw or clear that writes the depth or stencil which the render pass has read only is left out", ELL_WARNING);
			WarnedReadOnlyDepth = true;
			return true;
		}

		bool CNullDriver::checkTransientTargets(core::array<STransientTarget>& wanted) const
		{
			const c8* const call = "addTransientTargets";
			if (wanted.empty())
				return refuse(call, "no targets");
			for (u32 i = 0; i < wanted.size(); ++i)
			{
				STransientTarget& target = wanted[i];
				target.SampleCount = core::max_(target.SampleCount, 1u);
				target.ArraySlices = core::max_(target.ArraySlices, 1u);
				if (target.Format == ECF_UNKNOWN)
					target.Format = ECF_A8R8G8B8;
				if (!target.Size.Width || !target.Size.Height)
					return refuse(call, "a target without a size");
				if (target.SampleCount > 1 && (target.ArraySlices > 1 || target.MipLevels != 1))
					return refuse(call, "a target with samples has one mip and one slice");
			}
			return true;
		}

		bool CNullDriver::addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
			STransientMemory* memory)
		{
			targets.clear();
			if (memory)
				*memory = STransientMemory();
			core::array<STransientTarget> checked = wanted;
			if (!checkTransientTargets(checked))
				return false;
			IVideoDriver* const driver = this; // which has the overloads
			for (u32 i = 0; i < checked.size(); ++i)
			{
				const STransientTarget& w = checked[i];
				ITexture* const target = w.SampleCount > 1 ? driver->addRenderTargetTexture(w.Size, w.Name, w.Format, w.SampleCount, false) :
					w.ArraySlices > 1 || w.MipLevels != 1 ? driver->addRenderTargetTexture(w.Size, w.Name, w.Format, 1, 0, w.ArraySlices, ETT_2D, w.MipLevels) :
					driver->addRenderTargetTexture(w.Size, w.Name, w.Format);
				if (!target)
				{
					for (u32 j = 0; j < targets.size(); ++j)
						removeTexture(targets[j]);
					targets.clear();
					return false;
				}
				targets.push_back(target);
			}
			return true;
		}

		bool CNullDriver::startTransientTarget(ITexture* target)
		{
			const c8* const call = "startTransientTarget";
			if (!target || target->getDriverType() != getDriverType() || (!target->isRenderTarget() && !target->isDeptStencil()))
				return refuse(call, "no render target of this driver");
			return !QueueOpen || refuse(call, "not inside beginQueue()");
		}

		void CNullDriver::checkTransientUse(const STransientBlock* block, const ITexture* target) const
		{
			if (block && block->Started != target && !block->StartedDeferred)
				refuse(core::stringc(target->getName()).c_str(), "this transient target is used but did not start, or another one "
					"of its set started since: the picture is undefined");
		}

		bool CNullDriver::checkTextureView(const ITexture* texture, STextureViewDesc& desc) const
		{
			const c8* problem = 0;
			if (!texture || texture->getDriverType() != getDriverType())
				problem = "no texture of this driver";
			else
			{
				const E_TEXTURE_TYPE type = texture->getTextureType();
				const STextureInfo shape = getTextureInfo(texture);
				const bool volume = type == ETT_3D || type == ETT_3D_ARRAY;
				const bool cube = desc.Type == ETT_CUBE || desc.Type == ETT_CUBE_ARRAY;

				if (!desc.MipCount && desc.FirstMip < shape.MipLevels)
					desc.MipCount = shape.MipLevels - desc.FirstMip;
				if (!desc.SliceCount && desc.FirstSlice < shape.Slices)
					desc.SliceCount = desc.Type == ETT_2D ? 1 : desc.Type == ETT_CUBE ? 6 : shape.Slices - desc.FirstSlice;
				if (desc.Format == ECF_UNKNOWN)
					desc.Format = texture->getColorFormat();

				if (shape.Samples > 1)
					problem = "not of a multisampled texture";
				else if (!desc.MipCount || desc.FirstMip >= shape.MipLevels || desc.MipCount > shape.MipLevels - desc.FirstMip ||
					!desc.SliceCount || desc.FirstSlice >= shape.Slices || desc.SliceCount > shape.Slices - desc.FirstSlice)
					problem = "a mip or slice the texture does not have";
				else if (volume != (desc.Type == ETT_3D) || (volume && desc.SliceCount != shape.Slices))
					problem = "a volume has views of the type ETT_3D only, of all its slices";
				else if (cube && type != ETT_CUBE && type != ETT_CUBE_ARRAY)
					problem = "only a cube texture has cube views";
				else if (desc.Type == ETT_2D ? desc.SliceCount != 1 : desc.Type == ETT_CUBE ? desc.SliceCount != 6 :
					desc.Type == ETT_CUBE_ARRAY ? desc.SliceCount % 6 != 0 : desc.Type != ETT_2D_ARRAY && !volume)
					problem = "the slice count does not go with the type";
				else if (desc.Format != texture->getColorFormat() && desc.Format != IImage::getOtherEncoding(texture->getColorFormat()))
					problem = "the format is neither that of the texture nor the same with or without sRGB";
			}
			if (problem)
				os::Printer::log("createTextureView", problem, ELL_ERROR);
			return !problem;
		}

		core::dimension2du CNullDriver::getMaxTextureSize() const
		{
			return core::dimension2du(0x10000, 0x10000); // maybe large enough
		}

		//! Color conversion convenience function
		/** Convert an image (as array of pixels) from source to destination
		array, thereby converting the color format. The pixel size is
		determined by the color formats.
		\param sP Pointer to source
		\param sF Color format of source
		\param sN Number of pixels to convert, both array must be large enough
		\param dP Pointer to destination
		\param dF Color format of destination
		*/
		void CNullDriver::convertColor(const void* sP, ECOLOR_FORMAT sF, s32 sN,
			void* dP, ECOLOR_FORMAT dF) const
		{
			video::CColorConverter::convert_viaFormat(sP, sF, sN, dP, dF);
		}
	} // end namespace
} // end namespace