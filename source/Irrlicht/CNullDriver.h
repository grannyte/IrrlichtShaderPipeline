// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_VIDEO_NULL_H_INCLUDED__
#define __C_VIDEO_NULL_H_INCLUDED__
#include <vector>
#include "IVideoDriver.h"
#include "IFileSystem.h"
#include "IImagePresenter.h"
#include "IGPUProgrammingServices.h"
#include "irrArray.h"
#include "irrString.h"
#include "irrMap.h"
#include "IAttributes.h"
#include "IMesh.h"
#include "IMeshBuffer.h"
#include "IMeshSceneNode.h"
#include "CVertexDescriptor.h"
#include "CFPSCounter.h"
#include "S3DVertex.h"
#include "SLight.h"
#include "SExposedVideoData.h"
#include "CNullDriverCommon.h"
#include "CCommandBufferDriver.h"
#include "CTransientTargetHelpers.h"
#include "CShaderCache.h"
#include <atomic>
#include <shared_mutex>
#include <concrt.h>

#ifdef _MSC_VER
#pragma warning( disable: 4996)
#endif

namespace irr
{
	namespace io
	{
		class IWriteFile;
		class IReadFile;
	} // end namespace io
	namespace video
	{
		class IImageLoader;
		class IImageWriter;

		//! A clear color for a render target of an integer format, see IVideoDriver::addRenderTargetTexture().
		template<class T> inline void getIntegerClearColor(ECOLOR_FORMAT format, SColor color, T (&out)[4])
		{
			const u32 highest = format == ECF_R8_SINT || format == ECF_R8G8_SINT || format == ECF_R8G8B8A8_SINT ? 127 : 255;
			out[0] = static_cast<T>(core::min_(color.getRed(), highest));
			out[1] = static_cast<T>(core::min_(color.getGreen(), highest));
			out[2] = static_cast<T>(core::min_(color.getBlue(), highest));
			out[3] = static_cast<T>(core::min_(color.getAlpha(), highest));
		}

		//! What a setRenderTarget() form clears `target` to, 0 for the back buffer. Numbers for an integer format.
		inline SColorf getTargetClearColor(const ITexture* target, SColor color, bool swapRedBlue)
		{
			if (target && IImage::isIntegerFormat(target->getColorFormat()))
			{
				f32 numbers[4];
				getIntegerClearColor(target->getColorFormat(), color, numbers);
				return SColorf(numbers[0], numbers[1], numbers[2], numbers[3]);
			}
			const SColorf result(color);
			return swapRedBlue ? SColorf(result.b, result.g, result.r, result.a) : result;
		}

		class CNullDriver : public CNullDriverCommon
		{
		public:

			//! constructor
			CNullDriver(io::IFileSystem* io, const core::dimension2d<u32>& screenSize);

			//! destructor
			virtual ~CNullDriver();

			virtual bool beginScene(bool backBuffer = true, bool zBuffer = true,
				SColor color = SColor(255, 0, 0, 0),
				const SExposedVideoData& videoData = SExposedVideoData(),
				core::rect<s32>* sourceRect = 0) _IRR_OVERRIDE_;

			virtual bool endScene() _IRR_OVERRIDE_;

			virtual bool createVertexDescriptors();

			//! Disable a feature of the driver.
			virtual void disableFeature(E_VIDEO_DRIVER_FEATURE feature, bool flag = true) _IRR_OVERRIDE_;

			//! queries the features of the driver, returns true if feature is available
			virtual bool queryFeature(E_VIDEO_DRIVER_FEATURE feature) const _IRR_OVERRIDE_;

			//! The slots are kept here; each driver reads them when it draws.
			virtual bool bindGraphicsBuffer(u32 slot, scene::IComputeBuffer* buffer) _IRR_OVERRIDE_;
			virtual void unbindGraphicsBuffers() _IRR_OVERRIDE_;

			//! Bytes of one element in an IComputeBuffer::setElementFormat() format, 0 when it can't be one.
			static u32 getElementFormatSize(ECOLOR_FORMAT format);

			//! What a shader declares at a t# register.
			enum E_SHADER_RESOURCE_KIND
			{
				ESRK_NONE = 0,
				ESRK_TEXTURE,
				ESRK_BUFFER,		//!< StructuredBuffer, ByteAddressBuffer
				ESRK_TYPED_BUFFER,
				ESRK_ACCELERATION_STRUCTURE
			};
			//! Merges what a stage declares at t<slot> into `kinds`, one entry per slot for all graphics stages.
			/** \return false, logged, when another stage declares something else there. */
			static bool mergeResourceKind(u8* kinds, u32 slot, E_SHADER_RESOURCE_KIND kind);

			//! For the drivers that compile HLSL, which open it at creation. A deferred context has no use for its own.
			CShaderCache ShaderCache;
			virtual SShaderCompileStatistics getShaderCompileStatistics() const _IRR_OVERRIDE_ { return ShaderCache.getStatistics(); }

			//! See IVideoDriver: the flag is stored here, the drivers read PerTargetBlend in their
			//! setRenderTarget(array).
			virtual void setPerTargetBlend(bool enable) _IRR_OVERRIDE_ { PerTargetBlend = enable; }
			virtual bool getPerTargetBlend() const _IRR_OVERRIDE_ { return PerTargetBlend; }

			//! Get attributes of the actual video driver
			virtual const io::IAttributes& getDriverAttributes() const _IRR_OVERRIDE_;

			//! sets transformation
			virtual void setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat) _IRR_OVERRIDE_;

			//! Retrieve the number of image loaders
			virtual u32 getImageLoaderCount() const _IRR_OVERRIDE_;

			//! Retrieve the given image loader
			virtual IImageLoader* getImageLoader(u32 n) _IRR_OVERRIDE_;

			//! Retrieve the number of image writers
			virtual u32 getImageWriterCount() const _IRR_OVERRIDE_;

			//! Retrieve the given image writer
			virtual IImageWriter* getImageWriter(u32 n) _IRR_OVERRIDE_;

			//! sets a material
			virtual void setMaterial(const SMaterial& material) _IRR_OVERRIDE_;

			//! loads a Texture
			virtual ITexture* getTexture(const io::path& filename) _IRR_OVERRIDE_;

			//! loads a Texture
			virtual ITexture* getTexture(io::IReadFile* file) _IRR_OVERRIDE_;

			//! Returns a texture by index
			virtual ITexture* getTextureByIndex(u32 index) _IRR_OVERRIDE_;

			//! loads a texture array
			virtual ITexture* getTexture(const core::array<io::path>& files, E_TEXTURE_TYPE Type);

			//! Returns amount of textures currently loaded
			virtual u32 getTextureCount() const _IRR_OVERRIDE_;

			//! Renames a texture
			virtual void renameTexture(ITexture* texture, const io::path& newName) _IRR_OVERRIDE_;

			//! creates a Texture
			virtual ITexture* addTexture(const core::dimension2d<u32>& size, const io::path& name, ECOLOR_FORMAT format = ECF_A8R8G8B8) _IRR_OVERRIDE_;

			//! sets a render target
			virtual bool setRenderTarget(video::ITexture* texture, bool clearBackBuffer,
				bool clearZBuffer, SColor color, video::ITexture* depthStencil) _IRR_OVERRIDE_;

			//! Sets multiple render targets
			virtual bool setRenderTarget(const core::array<video::IRenderTarget>& texture,
				const core::array<bool>& clearBackBuffer, bool clearZBuffer, SColor color, video::ITexture* depthStencil) _IRR_OVERRIDE_;

			//! set or reset special render targets
			virtual bool setRenderTarget(video::E_RENDER_TARGET target, bool clearTarget,
				bool clearZBuffer, SColor color) _IRR_OVERRIDE_;

			//! set or reset Stream output Buffer
			virtual bool setStreamOutputBuffer(scene::IVertexBuffer* buffer) _IRR_OVERRIDE_;


			//! sets a viewport
			virtual void setViewPort(const core::rect<s32>& area) _IRR_OVERRIDE_;

			//! gets the area of the current viewport
			virtual const core::rect<s32>& getViewPort() const _IRR_OVERRIDE_;

			//! draws a vertex primitive list in 2d
			virtual void draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount,
				const void* indexList, u32 primitiveCount,
				E_VERTEX_TYPE vType = EVT_STANDARD, scene::E_PRIMITIVE_TYPE pType = scene::EPT_TRIANGLES,
				E_INDEX_TYPE iType = EIT_16BIT) _IRR_OVERRIDE_;

			//! Draws a 3d line.
			virtual void draw3DLine(const core::vector3df& start,
				const core::vector3df& end, SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;

			//! Draws a 3d triangle.
			virtual void draw3DTriangle(const core::triangle3df& triangle,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;

			//! Draws a 3d axis aligned box.
			virtual void draw3DBox(const core::aabbox3d<f32>& box,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;

			//! draws an 2d image
			virtual void draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos) _IRR_OVERRIDE_;

			//! draws a set of 2d images, using a color and the alpha
			/** channel of the texture if desired. The images are drawn
			beginning at pos and concatenated in one line. All drawings
			are clipped against clipRect (if != 0).
			The subtextures are defined by the array of sourceRects
			and are chosen by the indices given.
			\param texture: Texture to be drawn.
			\param pos: Upper left 2d destination position where the image will be drawn.
			\param sourceRects: Source rectangles of the image.
			\param indices: List of indices which choose the actual rectangle used each time.
			\param kerningWidth: offset on position
			\param clipRect: Pointer to rectangle on the screen where the image is clipped to.
			This pointer can be 0. Then the image is not clipped.
			\param color: Color with which the image is colored.
			Note that the alpha component is used: If alpha is other than 255, the image will be transparent.
			\param useAlphaChannelOfTexture: If true, the alpha channel of the texture is
			used to draw the image. */
			virtual void draw2DImageBatch(const video::ITexture* texture,
				const core::position2d<s32>& pos,
				const core::array<core::rect<s32> >& sourceRects,
				const core::array<s32>& indices,
				s32 kerningWidth = 0,
				const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255),
				bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;

			//! Draws a set of 2d images, using a color and the alpha channel of the texture.
			/** All drawings are clipped against clipRect (if != 0).
			The subtextures are defined by the array of sourceRects and are
			positioned using the array of positions.
			\param texture Texture to be drawn.
			\param pos Array of upper left 2d destinations where the images
			will be drawn.
			\param sourceRects Source rectangles of the image.
			\param clipRect Pointer to rectangle on the screen where the
			images are clipped to.
			If this pointer is 0 then the image is not clipped.
			\param color Color with which the image is drawn.
			Note that the alpha component is used. If alpha is other than
			255, the image will be transparent.
			\param useAlphaChannelOfTexture: If true, the alpha channel of
			the texture is used to draw the image. */
			virtual void draw2DImageBatch(const video::ITexture* texture,
				const core::array<core::position2d<s32> >& positions,
				const core::array<core::rect<s32> >& sourceRects,
				const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255),
				bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;

			//! Draws a 2d image, using a color (if color is other then Color(255,255,255,255)) and the alpha channel of the texture if wanted.
			virtual void draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255), bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;

			//! Draws a part of the texture into the rectangle.
			virtual void draw2DImage(const video::ITexture* texture, const core::rect<s32>& destRect,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				const video::SColor* const colors = 0, bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;

			//! Draws a 2d rectangle
			virtual void draw2DRectangle(SColor color, const core::rect<s32>& pos, const core::rect<s32>* clip = 0) _IRR_OVERRIDE_;

			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
				const irr::core::array < SColor>& color,
				const irr::core::array <core::rect<s32>>* clip = 0)  _IRR_OVERRIDE_;

			//! Draws a 2d rectangle with a gradient.
			virtual void draw2DRectangle(const core::rect<s32>& pos,
				SColor colorLeftUp, SColor colorRightUp, SColor colorLeftDown, SColor colorRightDown,
				const core::rect<s32>* clip = 0) _IRR_OVERRIDE_;

			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
				irr::core::array < SColor>& colorLeftUp, irr::core::array < SColor>& colorRightUp,
				irr::core::array < SColor>& colorLeftDown, irr::core::array < SColor>& colorRightDown,
				const irr::core::array <core::rect<s32>>* clip = 0) _IRR_OVERRIDE_;

			//! Draws the outline of a 2d rectangle
			virtual void draw2DRectangleOutline(const core::recti& pos, SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;

			//! Draws a 2d line.
			virtual void draw2DLine(const core::position2d<s32>& start,
				const core::position2d<s32>& end,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;

			//! Draws a pixel
			virtual void drawPixel(u32 x, u32 y, const SColor& color) _IRR_OVERRIDE_;

			//! Draws a non filled concyclic reqular 2d polyon.
			virtual void draw2DPolygon(core::position2d<s32> center,
				f32 radius, video::SColor Color, s32 vertexCount) _IRR_OVERRIDE_;

			virtual void setFog(SColor color = SColor(0, 255, 255, 255),
				E_FOG_TYPE fogType = EFT_FOG_LINEAR,
				f32 start = 50.0f, f32 end = 100.0f, f32 density = 0.01f,
				bool pixelFog = false, bool rangeFog = false) _IRR_OVERRIDE_;

			virtual void getFog(SColor& color, E_FOG_TYPE& fogType,
				f32& start, f32& end, f32& density,
				bool& pixelFog, bool& rangeFog) _IRR_OVERRIDE_;

			//! get color format of the current color buffer
			virtual ECOLOR_FORMAT getColorFormat() const _IRR_OVERRIDE_;

			//! get screen size
			virtual const core::dimension2d<u32>& getScreenSize() const _IRR_OVERRIDE_;

			//! get render target size
			virtual const core::dimension2d<u32>& getCurrentRenderTargetSize() const _IRR_OVERRIDE_;

			// get current frames per second value
			virtual s32 getFPS() const _IRR_OVERRIDE_;

			//! returns amount of primitives (mostly triangles) were drawn in the last frame.
			//! very useful method for statistics.
			virtual u32 getPrimitiveCountDrawn(u32 param = 0) const _IRR_OVERRIDE_;

			//! deletes all dynamic lights there are
			virtual void deleteAllDynamicLights() _IRR_OVERRIDE_;

			//! adds a dynamic light, returning an index to the light
			//! \param light: the light data to use to create the light
			//! \return An index to the light, or -1 if an error occurs
			virtual s32 addDynamicLight(const SLight& light) _IRR_OVERRIDE_;

			//! Turns a dynamic light on or off
			//! \param lightIndex: the index returned by addDynamicLight
			//! \param turnOn: true to turn the light on, false to turn it off
			virtual void turnLightOn(s32 lightIndex, bool turnOn) _IRR_OVERRIDE_;

			//! returns the maximal amount of dynamic lights the device can handle
			virtual u32 getMaximalDynamicLightAmount() const _IRR_OVERRIDE_;

			//! \return Returns the name of the video driver. Example: In case of the DIRECT3D8
			//! driver, it would return "Direct3D8.1".
			virtual const wchar_t* getName() const _IRR_OVERRIDE_;

			//! Sets the dynamic ambient light color. The default color is
			//! (0,0,0,0) which means it is dark.
			//! \param color: New color of the ambient light.
			virtual void setAmbientLight(const SColorf& color) _IRR_OVERRIDE_;

			//! Adds an external image loader to the engine.
			virtual void addExternalImageLoader(IImageLoader* loader) _IRR_OVERRIDE_;

			//! Adds an external image writer to the engine.
			virtual void addExternalImageWriter(IImageWriter* writer) _IRR_OVERRIDE_;

			//! Draws a shadow volume into the stencil buffer. To draw a stencil shadow, do
			//! this: Frist, draw all geometry. Then use this method, to draw the shadow
			//! volume. Then, use IVideoDriver::drawStencilShadow() to visualize the shadow.
			virtual void drawStencilShadowVolume(const core::array<core::vector3df>& triangles,
				bool zfail = true, u32 debugDataVisible = 0) _IRR_OVERRIDE_;

			//! Fills the stencil shadow with color. After the shadow volume has been drawn
			//! into the stencil buffer using IVideoDriver::drawStencilShadowVolume(), use this
			//! to draw the color of the shadow.
			virtual void drawStencilShadow(bool clearStencilBuffer = false,
				video::SColor leftUpEdge = video::SColor(0, 0, 0, 0),
				video::SColor rightUpEdge = video::SColor(0, 0, 0, 0),
				video::SColor leftDownEdge = video::SColor(0, 0, 0, 0),
				video::SColor rightDownEdge = video::SColor(0, 0, 0, 0)) _IRR_OVERRIDE_;

			//! Returns current amount of dynamic lights set
			//! \return Current amount of dynamic lights set
			virtual u32 getDynamicLightCount() const _IRR_OVERRIDE_;

			//! Returns light data which was previously set with IVideDriver::addDynamicLight().
			//! \param idx: Zero based index of the light. Must be greater than 0 and smaller
			//! than IVideoDriver()::getDynamicLightCount.
			//! \return Light data.
			virtual const SLight& getDynamicLight(u32 idx) const _IRR_OVERRIDE_;

			//! Removes a texture from the texture cache and deletes it, freeing lot of
			//! memory.
			virtual void removeTexture(ITexture* texture) _IRR_OVERRIDE_;

			//! Removes all texture from the texture cache and deletes them, freeing lot of
			//! memory.
			virtual void removeAllTextures() _IRR_OVERRIDE_;

			//! Creates a render target texture.
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format = ECF_UNKNOWN) _IRR_OVERRIDE_;

			//! Creates an 1bit alpha channel of the texture based of an color key.
			virtual void makeColorKeyTexture(video::ITexture* texture, video::SColor color, bool zeroTexels) const _IRR_OVERRIDE_;

			//! Creates an 1bit alpha channel of the texture based of an color key position.
			virtual void makeColorKeyTexture(video::ITexture* texture, core::position2d<s32> colorKeyPixelPos,
				bool zeroTexels) const _IRR_OVERRIDE_;

			//! Creates a normal map from a height map texture.
			//! \param amplitude: Constant value by which the height information is multiplied.
			virtual void makeNormalMapTexture(video::ITexture* texture, f32 amplitude = 1.0f) const _IRR_OVERRIDE_;

			//! Returns the maximum amount of primitives (mostly vertices) which
			//! the device is able to render with one drawIndexedTriangleList
			//! call.
			virtual u32 getMaximalPrimitiveCount() const _IRR_OVERRIDE_;

			//! Enables or disables a texture creation flag.
			virtual void setTextureCreationFlag(E_TEXTURE_CREATION_FLAG flag, bool enabled) _IRR_OVERRIDE_;

			//! Returns if a texture creation flag is enabled or disabled.
			virtual bool getTextureCreationFlag(E_TEXTURE_CREATION_FLAG flag) const _IRR_OVERRIDE_;

			//! Limits the anisotropic filtering of every material layer.
			virtual void setAnisotropyLimit(u8 limit) _IRR_OVERRIDE_;
			virtual u8 getAnisotropyLimit() const _IRR_OVERRIDE_ { return AnisotropyLimit; }

			//! Creates a software image from a file.
			virtual IImage* createImageFromFile(const io::path& filename) _IRR_OVERRIDE_;

			//! Creates a software image from a file.
			virtual IImage* createImageFromFile(io::IReadFile* file) _IRR_OVERRIDE_;

			//! Creates a software image from a byte array.
			/** \param useForeignMemory: If true, the image will use the data pointer
			directly and own it from now on, which means it will also try to delete [] the
			data when the image will be destructed. If false, the memory will by copied. */
			virtual IImage* createImageFromData(ECOLOR_FORMAT format,
				const core::dimension2d<u32>& size, void* data,
				bool ownForeignMemory = true, bool deleteForeignMemory = true) _IRR_OVERRIDE_;

			//! Creates an empty software image.
			virtual IImage* createImage(ECOLOR_FORMAT format, const core::dimension2d<u32>& size) _IRR_OVERRIDE_;


			//! Creates a software image from another image.
			virtual IImage* createImage(ECOLOR_FORMAT format, IImage* imageToCopy) _IRR_OVERRIDE_;

			//! Creates a software image from part of another image.
			virtual IImage* createImage(IImage* imageToCopy,
				const core::position2d<s32>& pos,
				const core::dimension2d<u32>& size) _IRR_OVERRIDE_;

			//! Creates a software image from part of a texture.
			virtual IImage* createImage(ITexture* texture,
				const core::position2d<s32>& pos,
				const core::dimension2d<u32>& size) _IRR_OVERRIDE_;

			//! Draws a mesh buffer
			virtual void drawMeshBuffer(const scene::IMeshBuffer* mb) _IRR_OVERRIDE_;

			//! Draws a mesh buffer with multiple instances
			virtual void drawInstancedMeshBuffer(const scene::IMeshBuffer* mb) {};

			//! Dispatches a compute shader
			virtual void dispatchComputeShader(const core::vector3d<u32>& groupCount, scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst) override;

			//! Draws the normals of a mesh buffer
			virtual void drawMeshBufferNormals(const scene::IMeshBuffer* mb, f32 length = 10.f,
				SColor color = 0xffffffff) _IRR_OVERRIDE_;

			virtual IVertexDescriptor* addVertexDescriptor(const core::stringc& pName) _IRR_OVERRIDE_;

			virtual IVertexDescriptor* getVertexDescriptor(u32 id) const;

			virtual IVertexDescriptor* getVertexDescriptor(const core::stringc& pName) const;

			virtual u32 getVertexDescriptorCount() const;

			virtual std::shared_ptr<IHardwareBuffer> createHardwareBuffer(scene::IIndexBuffer* indexBuffer) _IRR_OVERRIDE_;

			virtual std::shared_ptr<IHardwareBuffer> createHardwareBuffer(scene::IVertexBuffer* vertexBuffer) _IRR_OVERRIDE_;

			virtual std::shared_ptr<IHardwareBuffer> createHardwareBuffer(scene::IComputeBuffer* computeBuffer) _IRR_OVERRIDE_;


			//! Draw hardware buffer with instancing (only some drivers can
			virtual bool isHardwareBufferRecommend(const scene::IMeshBuffer* mb);

			//! Create occlusion query.
			/** Use node for identification and mesh for occlusion test. */
			virtual void addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node,
				const scene::IMesh* mesh = 0) _IRR_OVERRIDE_;

			//! Remove occlusion query.
			virtual void removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node) _IRR_OVERRIDE_;

			//! Remove all occlusion queries.
			virtual void removeAllOcclusionQueries() _IRR_OVERRIDE_;

			//! Run occlusion query. Draws mesh stored in query.
			/** If the mesh shall not be rendered visible, use
			overrideMaterial to disable the color and depth buffer. */
			virtual void runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible = false) _IRR_OVERRIDE_;

			//! Run all occlusion queries. Draws all meshes stored in queries.
			/** If the meshes shall not be rendered visible, use
			overrideMaterial to disable the color and depth buffer. */
			virtual void runAllOcclusionQueries(bool visible = false) _IRR_OVERRIDE_;

			//! Update occlusion query. Retrieves results from GPU.
			/** If the query shall not block, set the flag to false.
			Update might not occur in this case, though */
			virtual void updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block = true) _IRR_OVERRIDE_;

			//! Update all occlusion queries. Retrieves results from GPU.
			/** If the query shall not block, set the flag to false.
			Update might not occur in this case, though */
			virtual void updateAllOcclusionQueries(bool block = true) _IRR_OVERRIDE_;

			//! Return query result.
			/** Return value is the number of visible pixels/fragments.
			The value is a safe approximation, i.e. can be larger than the
			actual value of pixels. */
			virtual u32 getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const _IRR_OVERRIDE_;

			//! Create a named GPU timer.
			virtual void addGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;

			//! Remove a GPU timer.
			virtual void removeGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;

			//! Remove all GPU timers.
			virtual void removeAllGpuTimers() _IRR_OVERRIDE_;

			//! Start timing name.
			virtual void beginGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;

			//! Stop timing name.
			virtual void endGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;

			//! Update timer, retrieving its result from the GPU.
			virtual void updateGpuTimer(const core::stringc& name, bool block = true) _IRR_OVERRIDE_;

			//! Update all GPU timers, retrieving results from GPU.
			virtual void updateAllGpuTimers(bool block = true) _IRR_OVERRIDE_;

			//! Return timer result, in milliseconds of GPU time.
			virtual f32 getGpuTimerResult(const core::stringc& name) const _IRR_OVERRIDE_;

			//! Only used by the engine internally.
			/** Used to notify the driver that the window was resized. */
			virtual void OnResize(const core::dimension2d<u32>& size) _IRR_OVERRIDE_;

			//! Adds a new material renderer to the video device.
			virtual s32 addMaterialRenderer(IMaterialRenderer* renderer,
				const char* name = 0) _IRR_OVERRIDE_;

			//! Ordinary targets, without EVDF_TRANSIENT_TARGETS.
			virtual bool addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
				STransientMemory* memory = 0) _IRR_OVERRIDE_;
			//! Only checks the call: such a target has its memory all the time.
			virtual bool startTransientTarget(ITexture* target) _IRR_OVERRIDE_;

			//! Returns driver and operating system specific data about the IVideoDriver.
			virtual const SExposedVideoData& getExposedVideoData() _IRR_OVERRIDE_;

			//! Returns type of video driver
			virtual E_DRIVER_TYPE getDriverType() const _IRR_OVERRIDE_;

			//! Returns the transformation set by setTransform
			virtual const core::matrix4& getTransform(E_TRANSFORMATION_STATE state) const _IRR_OVERRIDE_;

			//! Returns pointer to the IGPUProgrammingServices interface.
			virtual IGPUProgrammingServices* getGPUProgrammingServices() _IRR_OVERRIDE_;

			//! Adds a new material renderer to the VideoDriver, using pixel and/or
			//! vertex shaders to render geometry.
			virtual s32 addShaderMaterial(const c8* vertexShaderProgram = 0,
				const c8* pixelShaderProgram = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0) _IRR_OVERRIDE_;

			//! Like IGPUProgrammingServices::addShaderMaterial(), but tries to load the
			//! programs from files.
			virtual s32 addShaderMaterialFromFiles(io::IReadFile* vertexShaderProgram = 0,
				io::IReadFile* pixelShaderProgram = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0) _IRR_OVERRIDE_;

			//! Like IGPUProgrammingServices::addShaderMaterial(), but tries to load the
			//! programs from files.
			virtual s32 addShaderMaterialFromFiles(const io::path& vertexShaderProgramFileName,
				const io::path& pixelShaderProgramFileName,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0) _IRR_OVERRIDE_;

			//! Returns pointer to material renderer or null
			virtual IMaterialRenderer* getMaterialRenderer(u32 idx) _IRR_OVERRIDE_;

			//! Returns amount of currently available material renderers.
			virtual u32 getMaterialRendererCount() const _IRR_OVERRIDE_;

			//! Returns name of the material renderer
			virtual const char* getMaterialRendererName(u32 idx) const _IRR_OVERRIDE_;

			//! Adds a new material renderer to the VideoDriver, based on a high level shading
			//! language. Currently only HLSL in D3D9 is supported.
			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram,
				const c8* vertexShaderEntryPointName = 0,
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				const c8* pixelShaderProgram = 0,
				const c8* pixelShaderEntryPointName = 0,
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				const c8* geometryShaderProgram = 0,
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;

			//! Like IGPUProgrammingServices::addShaderMaterial() (look there for a detailed description),
			//! but tries to load the programs from files.
			virtual s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFile,
				const c8* vertexShaderEntryPointName = "main",
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				const io::path& pixelShaderProgramFile = "",
				const c8* pixelShaderEntryPointName = "main",
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				const io::path& geometryShaderProgramFileName = "",
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;

			//! Like IGPUProgrammingServices::addShaderMaterial() (look there for a detailed description),
			//! but tries to load the programs from files.
			virtual s32 addHighLevelShaderMaterialFromFiles(
				io::IReadFile* vertexShaderProgram,
				const c8* vertexShaderEntryPointName = "main",
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				io::IReadFile* pixelShaderProgram = 0,
				const c8* pixelShaderEntryPointName = "main",
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				io::IReadFile* geometryShaderProgram = 0,
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;



			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram,
				const c8* vertexShaderEntryPointName = 0,
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				const c8* pixelShaderProgram = 0,
				const c8* pixelShaderEntryPointName = 0,
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				const c8* geometryShaderProgram = 0,
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,

				const c8* hullShaderProgram = 0,
				const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,

				const c8* domainShaderProgram = 0,
				const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;

			//! Like IGPUProgrammingServices::addShaderMaterial() (look there for a detailed description),
			//! but tries to load the programs from files.
			virtual s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFile,
				const c8* vertexShaderEntryPointName = "main",
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				const io::path& pixelShaderProgramFile = "",
				const c8* pixelShaderEntryPointName = "main",
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				const io::path& geometryShaderProgramFileName = "",
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,

				const io::path& hullShaderProgram = "",
				const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,

				const io::path& domainShaderProgram = "",
				const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;

			//! Like IGPUProgrammingServices::addShaderMaterial() (look there for a detailed description),
			//! but tries to load the programs from files.
			virtual s32 addHighLevelShaderMaterialFromFiles(
				io::IReadFile* vertexShaderProgram,
				const c8* vertexShaderEntryPointName = "main",
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				io::IReadFile* pixelShaderProgram = 0,
				const c8* pixelShaderEntryPointName = "main",
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				io::IReadFile* geometryShaderProgram = 0,
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,

				io::IReadFile* hullShaderProgram = 0,
				const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,

				io::IReadFile* domainShaderProgram = 0,
				const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;


			virtual s32 addComputeShader(const c8* computeShaderProgram,
				const c8* computeShaderEntryPointName = "main",
				E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_5_0,
				IShaderConstantSetCallBack* callback = 0,
				s32 userData = 0);
			virtual s32 addComputeShaderFromFile(const io::path& computeShaderProgramFileName,
				const c8* computeShaderEntryPointName = "main",
				E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_5_0,
				IShaderConstantSetCallBack* callback = 0,
				s32 userData = 0);
			//! Returns a pointer to the mesh manipulator.
			virtual scene::IMeshManipulator* getMeshManipulator() _IRR_OVERRIDE_;

			//! Clears the ZBuffer.
			virtual void clearZBuffer() _IRR_OVERRIDE_;

			//! Returns an image created from the last rendered frame.
			virtual IImage* createScreenShot(video::ECOLOR_FORMAT format = video::ECF_UNKNOWN, video::E_RENDER_TARGET target = video::ERT_FRAME_BUFFER) _IRR_OVERRIDE_;

			//! Writes the provided image to disk file
			virtual bool writeImageToFile(IImage* image, const io::path& filename, u32 param = 0) _IRR_OVERRIDE_;

			//! Writes the provided image to a file.
			virtual bool writeImageToFile(IImage* image, io::IWriteFile* file, u32 param = 0) _IRR_OVERRIDE_;

			//! Sets the name of a material renderer.
			virtual void setMaterialRendererName(s32 idx, const char* name) _IRR_OVERRIDE_;

			//! Creates material attributes list from a material, usable for serialization and more.
			virtual io::IAttributes* createAttributesFromMaterial(const video::SMaterial& material,
				io::SAttributeReadWriteOptions* options = 0) _IRR_OVERRIDE_;

			//! Fills an SMaterial structure from attributes.
			virtual void fillMaterialStructureFromAttributes(video::SMaterial& outMaterial, io::IAttributes* attributes) _IRR_OVERRIDE_;

			//! looks if the image is already loaded
			virtual video::ITexture* findTexture(const io::path& filename) _IRR_OVERRIDE_;

			//! Set/unset a clipping plane.
			//! There are at least 6 clipping planes available for the user to set at will.
			//! \param index: The plane index. Must be between 0 and MaxUserClipPlanes.
			//! \param plane: The plane itself.
			//! \param enable: If true, enable the clipping plane else disable it.
			virtual bool setClipPlane(u32 index, const core::plane3df& plane, bool enable = false) _IRR_OVERRIDE_;

			//! Enable/disable a clipping plane.
			//! There are at least 6 clipping planes available for the user to set at will.
			//! \param index: The plane index. Must be between 0 and MaxUserClipPlanes.
			//! \param enable: If true, enable the clipping plane else disable it.
			virtual void enableClipPlane(u32 index, bool enable) _IRR_OVERRIDE_;

			//! Returns the graphics card vendor name.
			virtual core::stringc getVendorInfo() _IRR_OVERRIDE_ { return "Not available on this driver."; }

			//! Set the minimum number of vertices for which a hw buffer will be created
			/** \param count Number of vertices to set as minimum. */
			virtual void setMinHardwareBufferVertexCount(u32 count) _IRR_OVERRIDE_;

			//! Get the global Material, which might override local materials.
			/** Depending on the enable flags, values from this Material
			are used to override those of local materials of some
			meshbuffer being rendered. */
			virtual SOverrideMaterial& getOverrideMaterial() _IRR_OVERRIDE_;

			//! Get the 2d override material for altering its values
			virtual SMaterial& getMaterial2D() _IRR_OVERRIDE_;

			//! Enable the 2d override material
			virtual void enableMaterial2D(bool enable = true) _IRR_OVERRIDE_;

			//! Only used by the engine internally.
			virtual void setAllowZWriteOnTransparent(bool flag) _IRR_OVERRIDE_
			{
				AllowZWriteOnTransparent = flag;
			}

			//! Returns the maximum texture size supported.
			virtual core::dimension2du getMaxTextureSize() const _IRR_OVERRIDE_;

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
			virtual void convertColor(const void* sP, ECOLOR_FORMAT sF, s32 sN,
				void* dP, ECOLOR_FORMAT dF) const _IRR_OVERRIDE_;

			//! deprecated method
			virtual ITexture* createRenderTargetTexture(const core::dimension2d<u32>& size,
				const c8* name = 0);

			virtual bool checkDriverReset() _IRR_OVERRIDE_ { return false; }
		protected:

			//! The depth bias of a material as the APIs take it: they add it to the stored depth.
			/** Away from the viewer is towards a smaller depth when depth is reversed, as the engine's is, and
			towards a larger one otherwise. The depth test says which. */
			struct SPolygonOffset
			{
				f32 Bias = 0.f;
				f32 Slope = 0.f;
				f32 Clamp = 0.f;
			};
			static SPolygonOffset getPolygonOffset(const SMaterial& material)
			{
				const bool nearIsSmall = material.ZBuffer == ECFN_LESS || material.ZBuffer == ECFN_LESSEQUAL;
				const f32 away = nearIsSmall ? 1.f : -1.f;
				SPolygonOffset offset;
				if (material.PolygonOffsetDepthBias != 0.f || material.PolygonOffsetSlopeScale != 0.f)
				{
					offset.Bias = away * material.PolygonOffsetDepthBias;
					offset.Slope = away * material.PolygonOffsetSlopeScale;
				}
				else if (material.PolygonOffsetFactor)
				{
					offset.Slope = material.PolygonOffsetDirection == EPO_BACK ? away : -away;
					offset.Bias = offset.Slope * material.PolygonOffsetFactor;
				}
				else
					return offset;
				offset.Clamp = away * material.PolygonOffsetClamp;
				return offset;
			}

			//! Whether a draw with this material tests the depth bounds. Says so once when the driver cannot.
			bool usesDepthBounds(const SMaterial& material) const
			{
				return (material.DepthBoundsMin > 0.f || material.DepthBoundsMax < 1.f) &&
					(queryFeature(EVDF_DEPTH_BOUNDS) || refuse("SMaterial::DepthBoundsMin", "EVDF_DEPTH_BOUNDS is absent"));
			}

			//! The E_SHADING_RATE a draw with this material gets. Bit n of `allowed`: the device has rate n.
			u8 getShadingRate(const SMaterial& material, u32 allowed) const
			{
				if (material.ShadingRate == ESR_1X1 || material.ShadingRate > ESR_4X4 ||
					(!queryFeature(EVDF_VARIABLE_RATE_SHADING) && !refuse("SMaterial::ShadingRate", "EVDF_VARIABLE_RATE_SHADING is absent")))
					return ESR_1X1;
				const core::dimension2d<u32> wanted = getShadingRateSize(material.ShadingRate);
				u8 best = ESR_1X1;
				for (u8 rate = ESR_1X2; rate <= material.ShadingRate; ++rate)
				{
					const core::dimension2d<u32> size = getShadingRateSize(rate);
					if ((allowed & (1u << rate)) && size.Width <= wanted.Width && size.Height <= wanted.Height &&
						size.getArea() >= getShadingRateSize(best).getArea())
						best = rate;
				}
				return best;
			}
			static core::dimension2d<u32> getShadingRateSize(u8 rate)
			{
				static const u8 sizes[ESR_4X4 + 1][2] = { { 1, 1 }, { 1, 2 }, { 2, 1 }, { 2, 2 }, { 2, 4 }, { 4, 2 }, { 4, 4 } };
				return core::dimension2d<u32>(sizes[rate][0], sizes[rate][1]);
			}

			//! For getPrimitiveCountDrawn(), with the counts resolveDrawRange() filled in.
			void countPrimitives(const scene::IMeshBuffer* mb, const SDrawRange& range);

			//! What checkRenderPass() and checkTextureView() ask the driver about a texture.
			struct STextureInfo
			{
				bool IsTarget = false;	//!< a pass can draw to it
				u32 MipLevels = 0;	//!< 0: creating it failed
				bool IsTiled = false;
				u32 Slices = 1;		//!< of mip 0, for a volume
				u32 Samples = 1;
				//! The texture whose memory it is, and what the first mip and slice are there: a texture view shows a part.
				const ITexture* Owner = 0;
				u32 FirstMip = 0;
				u32 FirstSlice = 0;
			};
			virtual STextureInfo getTextureInfo(const ITexture* texture) const { return STextureInfo(); }

			//! Whether setRenderPass() can bind this, logged when not.
			/** Replaces a SliceCount of 0, and gives the size, samples and slices all targets share. */
			bool checkRenderPass(SRenderPassDesc& desc, core::dimension2d<u32>& size, u32& samples, u32& slices) const;

			//! Whether a draw or clear has to be left out: it writes what the pass has read only. Logged once.
			bool writesReadOnly(bool depth, bool stencil);
			//! SRenderPassDesc::ReadOnlyDepth and ReadOnlyStencil of the bound pass, set by the drivers that have them.
			bool ReadOnlyDepth;
			bool ReadOnlyStencil;
			bool WarnedReadOnlyDepth;

			//! SRenderPassDesc::ViewMask of the bound pass, set by the drivers with EVDF_MULTIVIEW.
			u32 ViewMask = 0;
			//! What the driver attributes say about such a pass. MaxViews is 0 without EVDF_MULTIVIEW.
			struct SViewSupport
			{
				u32 MaxViews = 0;
				bool Geometry = false;
				bool Tessellation = false;
			};
			SViewSupport ViewSupport;
			//! The driver attribute, 0 without EVDF_SHADING_RATE_IMAGE.
			u32 ShadingRateTileSize = 0;
			void setViewSupport(const SViewSupport& support);
			//! The slices a mask reaches to: its highest bit + 1.
			static u32 getViewCount(u32 viewMask);
			//! Whether the ViewMask rules out a draw with these shaders. Logged once.
			bool refusesViews(bool namesSlice, bool geometry, bool tessellation, bool streamOutput, bool mesh) const;

			//! Logs, once, that a shader reads zero from the texture `name`: only one of them is multisampled.
			void warnMultisampleMismatch(const io::path& name);
			bool WarnedMultisampleMismatch = false;

			//! Whether addRenderTargetTexture() can make a texture with samples, logged when not. `levels`: queryMultisampleLevels().
			bool checkMultisampleTexture(ECOLOR_FORMAT format, u32 levels, const io::path& name) const;

			//! An array has no samples: takes them away, logged.
			static void checkMultisampleArray(u32& sampleCount, u32 arraySlices, const io::path& name);

			//! Whether createTextureView() can make this, logged when not. Replaces what is left to the defaults.
			bool checkTextureView(const ITexture* texture, STextureViewDesc& desc) const;

			//! Whether addTransientTargets() was asked for something that exists, logged when not.
			/** Replaces the values that stand for a default. The formats are left to the driver. */
			bool checkTransientTargets(core::array<STransientTarget>& wanted) const;

			//! Logs, once, that the memory of `target` belongs to another one. `block` is 0 for an ordinary texture.
			void checkTransientUse(const STransientBlock* block, const ITexture* target) const;

			//! The SRenderPassTarget::ColorMask of up to 8 targets, 4 bits each: red 1, green 2, blue 4, alpha 8.
			/** Those bits mean the same in D3D11, D3D12 and Vulkan. */
			static u32 packColorMasks(const core::array<SRenderPassTarget>& targets)
			{
				u32 packed = 0xffffffff;
				for (u32 i = 0; i < 8 && !targets.empty(); ++i)
				{
					// Past the end the last one again: equal masks need no state per target.
					const u32 mask = targets[core::min_(i, targets.size() - 1)].ColorMask;
					const u32 bits = (mask & ECP_RED ? 1 : 0) | (mask & ECP_GREEN ? 2 : 0) | (mask & ECP_BLUE ? 4 : 0) | (mask & ECP_ALPHA ? 8 : 0);
					packed &= ~((~bits & 15u) << (4 * i));
				}
				return packed;
			}

			//! What SMaterial::TargetColorMask leaves of the packed masks of `count` bound targets.
			static u32 combineColorMasks(u32 packed, u32 targetColorMask, u32 count)
			{
				// E_COLOR_PLANE starts with alpha.
				packed &= ((targetColorMask >> 1) & 0x77777777) | ((targetColorMask & 0x11111111) << 3);
				const u32 bound = count < 8 ? (1u << (4 * count)) - 1 : 0xffffffff;
				return (packed & bound) | ((packed & 15) * 0x11111111u & ~bound);
			}

			//! Whether packed masks need no state per target.
			static bool sameColorMasks(u32 packed) { return packed == (packed & 15) * 0x11111111u; }

			//! The scissor of one viewport as IVideoDriver::setScissorRects() defines it, within `bounds`.
			static core::rect<s32> getScissor(const core::array<core::rect<s32> >& rects, u32 viewport,
				const core::rect<s32>& bounds)
			{
				if (rects.empty() || (rects.size() > 1 && viewport >= rects.size()))
					return bounds;
				core::rect<s32> scissor = rects[rects.size() == 1 ? 0 : viewport];
				scissor.clipAgainst(bounds);
				return scissor;
			}

			//! For a graphics slot whose buffer is no Buffer<T> where the shader wants one, or the reverse.
			void warnBufferKind(u32 slot);

			//! queryTextureFormat() for a function about to create a texture: false is logged.
			bool checkTextureFormat(ECOLOR_FORMAT format, u32 usage, const io::path& name) const;

			//! The same for a render target. Takes the samples and mips from an integer one: only averaging
			//! its texels could resolve or fill them.
			bool checkRenderTargetFormat(ECOLOR_FORMAT format, u32& sampleCount, u32& mipLevels, const io::path& name) const;

			//! deletes all textures
			void deleteAllTextures();

			//! opens the file and loads it into the surface
			video::ITexture* loadTextureFromFile(io::IReadFile* file, const io::path& hashName = "");

			//! adds a surface, not loaded or created by the Irrlicht Engine
			void addTexture(video::ITexture* surface);

			//! Creates a texture from a loaded IImage.
			virtual ITexture* addTexture(const io::path& name, IImage* image, void* mipmapData = 0) _IRR_OVERRIDE_;

			//! Creates an array, cube or volume texture from loaded IImages, one per slice.
			virtual ITexture* addTextureArray(const core::array<IImage*>& images, E_TEXTURE_TYPE type, const io::path& name) _IRR_OVERRIDE_;

			//! returns a device dependent texture array from images, one per slice
			//! Default: one texture per slice, then the texture array path. Drivers override it to skip the slices.
			virtual video::ITexture* createDeviceDependentTexture(const core::array<IImage*>& images, const E_TEXTURE_TYPE Type, const io::path& name);

			//! returns a device dependent texture from a software surface (IImage)
			//! THIS METHOD HAS TO BE OVERRIDDEN BY DERIVED DRIVERS WITH OWN TEXTURES
			virtual video::ITexture* createDeviceDependentTexture(IImage* surface, const io::path& name, void* mipmapData = 0);

			//! returns a device dependent texture from a texture array
			//! THIS METHOD HAS TO BE OVERRIDDEN BY DERIVED DRIVERS WITH OWN TEXTURES
			virtual video::ITexture* createDeviceDependentTexture(const core::array<ITexture*>& surfaces, const E_TEXTURE_TYPE Type, const io::path& name, void* mipmapData = 0);

			//! checks triangle count and print warning if wrong
			bool checkPrimitiveCount(u32 prmcnt) const;

			// adds a material renderer and drops it afterwards. To be used for internal creation
			s32 addAndDropMaterialRenderer(IMaterialRenderer* m);

			//! deletes all material renderers
			void deleteMaterialRenders();

			//! deletes all vertex descriptors
			void deleteVertexDescriptors();

			// prints renderer version
			void printVersion();

			//! normal map lookup 32 bit version
			inline f32 nml32(int x, int y, int pitch, int height, s32* p) const
			{
				if (x < 0) x = pitch - 1; if (x >= pitch) x = 0;
				if (y < 0) y = height - 1; if (y >= height) y = 0;
				return (f32)(((p[(y * pitch) + x]) >> 16) & 0xff);
			}

			//! normal map lookup 16 bit version
			inline f32 nml16(int x, int y, int pitch, int height, s16* p) const
			{
				if (x < 0) x = pitch - 1; if (x >= pitch) x = 0;
				if (y < 0) y = height - 1; if (y >= height) y = 0;

				return (f32)getAverage(p[(y * pitch) + x]);
			}


			struct SSurface
			{
				video::ITexture* Surface;

				bool operator < (const SSurface& other) const
				{
					return Surface->getName() < other.Surface->getName();
				}
			};

			struct SMaterialRenderer
			{
				core::stringc Name;
				IMaterialRenderer* Renderer;
			};

			struct SDummyTexture : public ITexture
			{
				SDummyTexture(const io::path& name) : ITexture(name) {};

				virtual void* lock(E_TEXTURE_LOCK_MODE mode = ETLM_READ_WRITE, u32 mipmapLevel = 0, u32 layer = 0,
					E_TEXTURE_LOCK_FLAGS lockFlags = ETLF_FLIP_Y_UP_RTT) _IRR_OVERRIDE_ { return 0; }
				virtual void unlock()_IRR_OVERRIDE_ {}
				virtual void regenerateMipMapLevels(void* mipmapData = 0) _IRR_OVERRIDE_ {}
			};
			// Cooperative on purpose: getTexture(files[],Type) loads slices via parallel_for from
			// callers that are themselves PPL tasks. A std::shared_mutex block is invisible to the
			// scheduler, so blocked workers starve it and no inner task ever runs; reader_writer_lock
			// lets it steal work instead.
			mutable concurrency::reader_writer_lock textureArrayLock;
			core::array<SSurface> Textures;

			struct SOccQuery
			{
				SOccQuery(std::shared_ptr<irr::scene::ISceneNode> node, const scene::IMesh* mesh = 0) : Node(node), Mesh(mesh), PID(0), Result(0xffffffff), Run(0xffffffff)
				{
					if (Mesh)
						Mesh->grab();
				}

				SOccQuery(const SOccQuery& other) : Node(other.Node), Mesh(other.Mesh), PID(other.PID), Result(other.Result), Run(other.Run)
				{
					if (Mesh)
						Mesh->grab();
				}

				~SOccQuery()
				{
					if (Mesh)
						Mesh->drop();
				}

				SOccQuery& operator=(const SOccQuery& other)
				{
					Node = other.Node;
					Mesh = other.Mesh;
					PID = other.PID;
					Result = other.Result;
					Run = other.Run;
					if (Mesh)
						Mesh->grab();
					return *this;
				}

				bool operator==(const SOccQuery& other) const
				{
					return other.Node == Node;
				}

				std::shared_ptr<irr::scene::ISceneNode> Node;
				const scene::IMesh* Mesh;
				union
				{
					void* PID;
					unsigned int UID;
				};
				u64 Result;
				u32 Run;
			};
			mutable std::shared_mutex shaderArrayLock;
			core::array<SOccQuery> OcclusionQueries;

			struct SGpuTimer
			{
				SGpuTimer(const core::stringc& name) : Name(name), PID(0), Result(0.f) {}
				core::stringc Name;
				void* PID; // driver-owned opaque GPU resource; unused in CNullDriver
				f32 Result;
				bool operator==(const SGpuTimer& other) const { return other.Name == Name; }
			};
			core::array<SGpuTimer> GpuTimers;

			core::array<video::IImageLoader*> SurfaceLoader;
			core::array<video::IImageWriter*> SurfaceWriter;
			core::array<SLight> Lights;
			std::vector<SMaterialRenderer> MaterialRenderers;

			io::IFileSystem* FileSystem;

			//! mesh manipulator
			scene::IMeshManipulator* MeshManipulator;

			core::dimension2d<u32> ScreenSize;
			core::matrix4 TransformationMatrix;

			CFPSCounter FPSCounter;

			u32 PrimitivesDrawn;
			u32 MinVertexCountForVBO;

			u32 TextureCreationFlags;

			SExposedVideoData ExposedData;

			io::IAttributes* DriverAttributes;

			bool AllowZWriteOnTransparent;

			irr::core::array<CVertexDescriptor*> VertexDescriptor;
			// Readers (buffer creation, deferred recording) run on PPL workers; adds are rare. Cooperative for the same reason as textureArrayLock.
			mutable concurrency::reader_writer_lock vertexDescriptorLock;

			bool FeatureEnabled[video::EVDF_COUNT];

			//! setPerTargetBlend(); off, so an MRT set blends like the material unless asked otherwise.
			bool PerTargetBlend = false;

			//! Atomic: deferred contexts read it while recording.
			std::atomic<u8> AnisotropyLimit{ 16 };

			//! bindGraphicsBuffer(), each with a reference. Bit s of the mask: slot s holds one.
			scene::IComputeBuffer* GraphicsBuffers[EMCS_MAX_COMPUTE_SRV_SLOTS] = {};
			u32 GraphicsBufferMask = 0;
			bool WarnedGraphicsBuffers = false;
			bool WarnedBufferKind = false;
		};

	} // end namespace video
} // end namespace irr


#endif
