// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h
// 
#ifndef __C_VIDEO_DIRECTX_11_H_INCLUDED__
#define __C_VIDEO_DIRECTX_11_H_INCLUDED__

#include "IrrCompileConfig.h"

#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#ifdef _IRR_WINDOWS_
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

#include "CNullDriver.h"
#include "CTextureRegionHelpers.h"
#include "CDXGIFrameLatency.h"
#include "SIrrCreationParameters.h"
#include "CDisplayHDRInfo.h"
#include "IMaterialRendererServices.h"
#include "ID3D11MaterialRendererServices.h"
#include "CD3D11CallBridge.h"
#include "IDeferredContext.h"
#include "CTiledResourceHelpers.h"
#include "CD3D11VertexDescriptor.h"

#include"CMeshBuffer.h"

#include <queue>
#include <deque>
#include <map>
#include <d3d11_3.h>	// ID3D11Device1..3 / ID3D11DeviceContext1..3: logic ops, tiled resources, conservative raster
#include <sal.h>
#include <dxgi1_6.h>
#include <unordered_map>
#include <array>
#include <memory>
#include <atomic>

namespace irr
{
	namespace video
	{
		inline void logFormatError(HRESULT hr, irr::core::stringc msg);

		class CD3D11VertexDeclaration;
		class CD3D11HardwareBuffer;


		template<typename T>
		class irrObjectHolder
		{
		public:
			irrObjectHolder<T>() : ref(nullptr)
			{}

			irrObjectHolder<T>(T* refcounted) : ref(refcounted)
			{
				if (ref)
					ref->grab();
			}
			irrObjectHolder<T>(const irrObjectHolder<T>& other) : ref(other.ref)
			{
				if (ref)
					ref->grab();
			}
			irrObjectHolder<T>(irrObjectHolder<T>&& other) : ref(other.ref)
			{
				if (ref)
					ref->grab();
			}
			irrObjectHolder<T>& operator=(const irrObjectHolder<T>& other)
			{
				if (ref && !other.ref)
					__debugbreak();
				if (ref)
				{
					ref->drop();
					ref = nullptr;
				}
				if (other.ref)
				{
					other.ref->grab();
					ref = other.ref;
				}
				return *this;
			}
			irrObjectHolder<T>& operator=(irrObjectHolder<T>&& other)
			{
				if (ref && !other.ref)
					__debugbreak();
				if (ref)
				{
					ref->drop();
					ref = nullptr;
				}
				if (other.ref)
				{
					other.ref->grab();
					ref = other.ref;
				}
				return *this;
			}
			bool operator>(const irrObjectHolder<T>& other)
			{
				return ref > other.ref;
			}
			bool operator<(const irrObjectHolder<T>& other)
			{
				return ref < other.ref;
			}
			bool operator==(const irrObjectHolder<T>& other)
			{
				return ref == other.ref;
			}

			template < typename U > // class T : public U
			bool operator==(const irrObjectHolder<U>& other)
			{
				return ref == other.ref;
			}
			template < typename U > // class T : public U
			bool operator==(const U& other)
			{
				return ref == other.ref;
			}
			operator T* ()
			{
				return ref;
			}
			template < typename U > // class T : public U
			operator irrObjectHolder<U>() const
			{
				return irrObjectHolder<U>((U*)ref);
			}

			~irrObjectHolder()
			{
				if (ref)
					ref->drop();
			}
			T* operator->()
			{
				return ref;
			}
			T* operator->() const
			{
				return ref;
			}
		protected:
			T* ref;

		};




		class CD3D11Driver : public CNullDriver, public ID3D11MaterialRendererServices, public IDeferredContext
		{

		public:
			friend class CD3D11DeferredContext;
			friend class CD3D11HardwareBuffer;
			friend class CD3D11Texture;

			//! constructor
			CD3D11Driver(const irr::SIrrlichtCreationParameters& params,
				io::IFileSystem* io, HWND window);

			//! destructor
			virtual ~CD3D11Driver();

			//! applications must call this method before performing any rendering. returns false if failed.
			virtual bool beginScene(bool backBuffer = true, bool zBuffer = true,
				SColor color = SColor(255, 0, 0, 0),
				const SExposedVideoData& videoData = SExposedVideoData(),
				core::rect<s32>* sourceRect = 0);

			//! applications must call this method after performing any rendering. returns false if failed.
			virtual bool endScene();

			//! queries the features of the driver, returns true if feature is available
			virtual bool queryFeature(E_VIDEO_DRIVER_FEATURE feature) const;

			//! sets transformation
			virtual void setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat);

			//! sets a material
			virtual void setMaterial(const SMaterial& material);

			virtual void drawMeshBuffer(const scene::IMeshBuffer* mb) _IRR_OVERRIDE_;


			//! Dispatch compute shader
			/** \param groupCount Number of groups to dispatch
			* \param Src Source buffer
			* \param Dst Destination buffer
			*/
			virtual void dispatchComputeShader(const core::vector3d<u32>& groupCount, scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst) override;

			//! Dispatch compute shader, writing into a UAV-bindable texture instead of a buffer
			virtual void dispatchComputeShaderToTexture(const core::vector3d<u32>& groupCount, scene::IComputeBuffer* Src, ITexture* Dst) override;

			//! Multi-slot compute binding - see IVideoDriver for the contract.
			virtual void bindComputeBuffer(u32 slot, scene::IComputeBuffer* buffer, E_HARDWARE_BUFFER_TYPE binding) override;

			virtual void bindComputeTexture(u32 slot, ITexture* texture, bool asUAV, u32 mipSlice = 0) override;

			virtual void dispatchComputeShaderBound(const core::vector3d<u32>& groupCount) override;

			virtual void unbindComputeResources() override;

			virtual void computeBarrier(scene::IComputeBuffer* buffer) override;

			virtual void computeBarrierAll() override;

			virtual void dispatchComputeShaderIndirect(scene::IComputeBuffer* argBuffer, u32 byteOffset) override;

			virtual void copyStructureCount(scene::IComputeBuffer* dst, u32 dstByteOffset, scene::IComputeBuffer* appendBuffer) override;

			virtual void resetStructureCount(scene::IComputeBuffer* appendBuffer, u32 value = 0) override;

			virtual bool beginComputeReadback(scene::IComputeBuffer* buffer, u32 slot) override;

			virtual bool tryReadComputeBuffer(scene::IComputeBuffer* buffer, u32 slot, void* dst, u32 bytes, bool wait) override;

			virtual bool drawMeshBufferRange(const scene::IMeshBuffer* mb, const SDrawRange& range) override;

			virtual bool drawMeshBufferIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw) override;

			virtual bool beginQueue(E_GPU_QUEUE) override { return openQueue(true); }
			virtual u64 endQueue() override { return openQueue(false) ? insertFence() : 0; }
			virtual u64 insertFence() override;
			virtual bool isTicketDone(u64 ticket) override { return reachTicket(ticket, false); }
			virtual bool waitForTicket(u64 ticket) override { return reachTicket(ticket, true); }

			virtual void drawMeshBufferInstancedIndirect(const scene::IMeshBuffer* mb,
				scene::IComputeBuffer* instanceBuffer, u32 instanceStride,
				scene::IComputeBuffer* argBuffer, u32 byteOffset) override;

			virtual void draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount, const void* indices,
				u32 primitiveCount, E_VERTEX_TYPE vType, scene::E_PRIMITIVE_TYPE pType, E_INDEX_TYPE iType) _IRR_OVERRIDE_;

			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IIndexBuffer* indexBuffer) _IRR_OVERRIDE_;

			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IVertexBuffer* vertexBuffer) _IRR_OVERRIDE_;

			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IComputeBuffer* computeBuffer) _IRR_OVERRIDE_;

			void removeAllHardwareBuffers();

			//! Create occlusion query.
	/** Use node for identification and mesh for occlusion test. */
			virtual void addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node,
				const scene::IMesh* mesh = 0);

			//! Remove occlusion query.
			virtual void removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node);

			//! Run occlusion query. Draws mesh stored in query.
			/** If the mesh shall not be rendered visible, use
			overrideMaterial to disable the color and depth buffer. */
			virtual void runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible = false);

			//! Update occlusion query. Retrieves results from GPU.
			/** If the query shall not block, set the flag to false.
			Update might not occur in this case, though */
			virtual void updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block = true);

			//! Return query result.
			/** Return value is the number of visible pixels/fragments.
			The value is a safe approximation, i.e. can be larger then the
			actual value of pixels. */
			virtual u32 getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const;

			//! Create a named GPU timer.
			virtual void addGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;

			//! Remove a GPU timer.
			virtual void removeGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;

			//! Remove all GPU timers.
			virtual void removeAllGpuTimers() _IRR_OVERRIDE_;

			//! Start timing name. D3D11_QUERY_TIMESTAMP End() at this call, no Begin().
			virtual void beginGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;

			//! Stop timing name.
			virtual void endGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;

			//! Update timer. Retrieves its result from the GPU.
			virtual void updateGpuTimer(const core::stringc& name, bool block = true) _IRR_OVERRIDE_;

			//! Update all GPU timers, retrieving results from GPU.
			virtual void updateAllGpuTimers(bool block = true) _IRR_OVERRIDE_;

			//! Return timer result, in milliseconds of GPU time.
			virtual f32 getGpuTimerResult(const core::stringc& name) const _IRR_OVERRIDE_;

			//! Open a capture-tool event group (ID3DUserDefinedAnnotation) on the immediate context.
			virtual void beginDebugEvent(const core::stringc& name) _IRR_OVERRIDE_;

			//! Close the innermost capture-tool event group.
			virtual void endDebugEvent() _IRR_OVERRIDE_;

			//! True while a capture tool reports itself through the annotation interface.
			virtual bool areDebugEventsActive() const _IRR_OVERRIDE_;

			//! sets a render target
			virtual bool setRenderTarget(video::ITexture* texture, bool clearBackBuffer,
				bool clearZBuffer, SColor color, video::ITexture* depthStencil) _IRR_OVERRIDE_;

			virtual bool setRenderTargetSlice(video::ITexture* texture, u32 arraySlice,
				bool clearTarget = true, SColor color = video::SColor(0, 0, 0, 0)) _IRR_OVERRIDE_;

			virtual bool setRenderPass(const SRenderPassDesc& desc) _IRR_OVERRIDE_;
			virtual ITexture* createTextureView(ITexture* texture, const STextureViewDesc& desc) _IRR_OVERRIDE_;

			//! Sets multiple render targets
			virtual bool setRenderTarget(const core::array<video::IRenderTarget>& targets,
				const core::array<bool>& clearBackBuffer, bool clearZBuffer, SColor color, video::ITexture* depthStencil) _IRR_OVERRIDE_;

			//! sets a viewport
			virtual void setViewPort(const core::rect<s32>& area);

			//! Up to 16 viewports (D3D11.x feature set); the shader picks one with SV_ViewportArrayIndex.
			virtual void setViewPorts(const core::array<core::rect<s32> >& areas) _IRR_OVERRIDE_;
			virtual bool setViewPortRanges(const core::array<SViewport>& viewports) _IRR_OVERRIDE_;
			virtual bool setScissorRects(const core::array<core::rect<s32> >& rects) _IRR_OVERRIDE_;
			virtual bool queryTextureFormat(ECOLOR_FORMAT format, u32 usage = EFU_SAMPLE) const _IRR_OVERRIDE_;

			//! GPU timers by id and per-frame pipeline statistics, in the ring of the named timers.
			virtual void beginTimer(u32 id) _IRR_OVERRIDE_;
			virtual void endTimer(u32 id) _IRR_OVERRIDE_;
			virtual bool getTimerResult(u32 id, u64& nanoseconds) const _IRR_OVERRIDE_;
			virtual bool getPipelineStatistics(SPipelineStatistics& out) const _IRR_OVERRIDE_;

			//! Predication on the occlusion predicate run beside the node's occlusion query.
			virtual void beginPredicatedDraws(std::shared_ptr<scene::ISceneNode> node) _IRR_OVERRIDE_;
			virtual void endPredicatedDraws() _IRR_OVERRIDE_;

			//! Pixel-stage UAVs (OMSetRenderTargetsAndUnorderedAccessViews).
			virtual bool bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer) _IRR_OVERRIDE_;
			virtual bool bindPixelShaderTexture(u32 slot, ITexture* texture) _IRR_OVERRIDE_;
			virtual void unbindPixelShaderResources() _IRR_OVERRIDE_;

			//! Tiled resources (D3D11.2): a tile pool buffer and D3D11_RESOURCE_MISC_TILED textures. The
			//! mappings go through the immediate context. updateTiles() refuses packed mips.
			virtual ITilePool* createTilePool(u32 tileCount) _IRR_OVERRIDE_;
			virtual ITexture* addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, u32 mipLevels = 0, u32 arraySlices = 1, bool isRenderTarget = false) _IRR_OVERRIDE_;
			virtual bool getTileShape(const ITexture* texture, STileShape& out) const _IRR_OVERRIDE_;
			virtual bool updateTileMappings(ITexture* texture, const STileRegion* regions, u32 regionCount,
				ITilePool* pool, const u32* poolTileIndices) _IRR_OVERRIDE_;
			virtual bool updateTiles(ITexture* texture, const STileRegion& region, const void* data) _IRR_OVERRIDE_;

			// Regions of textures
			virtual bool updateTextureRegion(ITexture* texture, const STextureRegion& region, const void* data,
				u32 rowPitch = 0, u32 slicePitch = 0) _IRR_OVERRIDE_;
			virtual bool copyTextureRegion(ITexture* dst, const STextureRegion& dstRegion,
				ITexture* src, const STextureRegion& srcRegion) _IRR_OVERRIDE_;
			virtual bool beginTextureReadback(ITexture* texture, const STextureRegion& region, u32 slot) _IRR_OVERRIDE_;
			virtual bool tryReadTexture(ITexture* texture, u32 slot, void* dst, u32 bytes, bool wait = false) _IRR_OVERRIDE_;

			//! gets the area of the current viewport
			virtual const core::rect<s32>& getViewPort() const;

			//! is vbo recommended on this mesh? for DirectX 11 ALWAYS YES!!!!!!!!!!!
			// DirectX 11 doesn't use methods like drawPrimitiveUp (DX9) or glVertex (OpenGL)
			virtual bool isHardwareBufferRecommend(const scene::IMeshBuffer* mb) { return true; }

			//! draws an 2d image, using a color (if color is other then Color(255,255,255,255)) and the alpha channel of the texture if wanted.
			virtual void draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255), bool useAlphaChannelOfTexture = false);

			//! Draws a part of the texture into the rectangle.
			virtual void draw2DImage(const video::ITexture* texture, const core::rect<s32>& destRect,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				const video::SColor* const colors = 0, bool useAlphaChannelOfTexture = false);

			//! Draws a set of 2d images, using a color and the alpha channel of the texture.
			virtual void draw2DImageBatch(const video::ITexture* texture,
				const core::array<core::position2d<s32> >& positions,
				const core::array<core::rect<s32> >& sourceRects,
				const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255),
				bool useAlphaChannelOfTexture = false);

			//!Draws an 2d rectangle with a gradient.
			virtual void draw2DRectangle(const core::rect<s32>& pos,
				SColor colorLeftUp, SColor colorRightUp, SColor colorLeftDown, SColor colorRightDown,
				const core::rect<s32>* clip);
			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
				irr::core::array < SColor>& colorLeftUp, irr::core::array < SColor>& colorRightUp,
				irr::core::array < SColor>& colorLeftDown, irr::core::array < SColor>& colorRightDown,
				const irr::core::array <core::rect<s32>>* clip = 0) _IRR_OVERRIDE_;
			//! Draws a 2d line.
			virtual void draw2DLine(const core::position2d<s32>& start,
				const core::position2d<s32>& end,
				SColor color = SColor(255, 255, 255, 255));

			//! Draws a pixel.
			virtual void drawPixel(u32 x, u32 y, const SColor& color);

			//! Draws a 3d line.
			virtual void draw3DLine(const core::vector3df& start,
				const core::vector3df& end, SColor color = SColor(255, 255, 255, 255));

			//! initialises the Direct3D API
			bool initDriver(HWND hwnd, bool pureSoftware);

			bool BuildDriverInternal(HRESULT& hr, const HWND& hwnd);

			//! \return Returns the name of the video driver. Example: In case of the DIRECT3D8
			//! driver, it would return "Direct3D8.1".
			virtual const wchar_t* getName() const;

			//! deletes all dynamic lights there are
			virtual void deleteAllDynamicLights();

			//! adds a dynamic light, returning an index to the light
			//! \param light: the light data to use to create the light
			//! \return An index to the light, or -1 if an error occurs
			virtual s32 addDynamicLight(const SLight& light);

			//! Turns a dynamic light on or off
			//! \param lightIndex: the index returned by addDynamicLight
			//! \param turnOn: true to turn the light on, false to turn it off
			virtual void turnLightOn(s32 lightIndex, bool turnOn);

			//! returns the maximal amount of dynamic lights the device can handle
			virtual u32 getMaximalDynamicLightAmount() const;

			//! Sets the dynamic ambient light color. The default color is
			//! (0,0,0,0) which means it is dark.
			//! \param color: New color of the ambient light.
			virtual void setAmbientLight(const SColorf& color);

			SColorf getAmbientLight() const;

			//! Draws a shadow volume into the stencil buffer.
			virtual void drawStencilShadowVolume(const core::array<core::vector3df>& triangles, bool zfail, u32 debugDataVisible);

			//! Fills the stencil shadow with color.
			virtual void drawStencilShadow(bool clearStencilBuffer = false,
				video::SColor leftUpEdge = video::SColor(0, 0, 0, 0),
				video::SColor rightUpEdge = video::SColor(0, 0, 0, 0),
				video::SColor leftDownEdge = video::SColor(0, 0, 0, 0),
				video::SColor rightDownEdge = video::SColor(0, 0, 0, 0));

			//! Returns the maximum amount of primitives (mostly vertices) which
			//! the device is able to render with one drawIndexedTriangleList
			//! call.
			virtual u32 getMaximalPrimitiveCount() const;

			//! Enables or disables a texture creation flag.
			virtual void setTextureCreationFlag(E_TEXTURE_CREATION_FLAG flag, bool enabled);

			//! Only used by the internal engine. Used to notify the driver that
			//! the window was resized.
			virtual void OnResize(const core::dimension2d<u32>& size);

			virtual bool setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE space) _IRR_OVERRIDE_;
			virtual E_SWAPCHAIN_COLOR_SPACE getSwapchainColorSpace() const _IRR_OVERRIDE_ { return SwapchainColorSpace; }
			virtual bool setVsync(bool enabled) _IRR_OVERRIDE_ { Params.Vsync = enabled; return true; }
			virtual bool getVsync() const _IRR_OVERRIDE_ { return Params.Vsync; }
			virtual bool setMaxFrameLatency(u32 frames) _IRR_OVERRIDE_;
			virtual void waitForNextFrame() _IRR_OVERRIDE_ { FrameLatency.wait(); }
			virtual bool setHDRMetadata(const SHDRMetadata& metadata) _IRR_OVERRIDE_;
			virtual bool getVideoMemoryInfo(SVideoMemoryInfo& out) const _IRR_OVERRIDE_;
			virtual ITexture* addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, SSharedTexture& out) _IRR_OVERRIDE_;
			virtual ITexture* openSharedTexture(const SSharedTexture& shared, const io::path& name) _IRR_OVERRIDE_;
			virtual u64 sendSharedTexture(ITexture* texture, u64 after = 0) _IRR_OVERRIDE_ { return copySharedTexture(texture, after, true); }
			virtual u64 receiveSharedTexture(ITexture* texture, u64 after) _IRR_OVERRIDE_ { return copySharedTexture(texture, after, false); }
			//! Between the texture and the memory other devices see; the ticket, 0 on failure.
			u64 copySharedTexture(ITexture* texture, u64 after, bool send);
			virtual bool getDisplayColorInfo(SDisplayColorInfo& out) const _IRR_OVERRIDE_;

			//! Can be called by an IMaterialRenderer to make its work easier.
			virtual void setBasicRenderStates(const SMaterial& material, const SMaterial& lastMaterial,
				bool resetAllRenderstates);

			//! Returns type of video driver
			virtual E_DRIVER_TYPE getDriverType() const;

			//! Returns the transformation set by setTransform
			virtual const core::matrix4& getTransform(E_TRANSFORMATION_STATE state) const;

			//! Get a vertex shader constant index.
			virtual s32 getVertexShaderConstantID(const c8* name) _IRR_OVERRIDE_;

			//! Get a pixel shader constant index.
			virtual s32 getPixelShaderConstantID(const c8* name) _IRR_OVERRIDE_;

			//! Get a geometry shader constant index.
			virtual s32 getGeometryShaderConstantID(const c8* name) _IRR_OVERRIDE_;

			//! Get a hull shader constant index.
			virtual s32 getHullShaderConstantID(const c8* name) _IRR_OVERRIDE_;

			//! Get a domain shader constant index.
			virtual s32 getDomainShaderConstantID(const c8* name) _IRR_OVERRIDE_;

			//! Get a compute shader constant index.
			virtual s32 getComputeShaderConstantID(const c8* name) _IRR_OVERRIDE_;

			//! Sets a vertex shader constant.
			virtual void setVertexShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;

			//! Sets a pixel shader constant.
			virtual void setPixelShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;

			//! Sets a geometry shader constant.
			virtual void setGeometryShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;

			//! Sets a hull shader constant.
			virtual void setHullShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;

			//! Sets a Domain shader constant.
			virtual void setDomainShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;

			//! Sets a constant for the vertex shader based on a name.
			virtual bool setVertexShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Sets a constant for the pixel shader based on a name.
			virtual bool setPixelShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Sets a constant for the geometry shader based on a name.
			virtual bool setGeometryShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setGeometryShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;

			//! Sets a constant for the hull shader based on a name.
			virtual bool setHullShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setHullShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;

			//! Sets a constant for the domain shader based on a name.
			virtual bool setDomainShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setDomainShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;

			//! Sets a constant for the compute shader based on a name.
			virtual bool setComputeShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setComputeShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;

			//! Wider scalar types, every stage. Shader model decides what is usable, not the API.
			virtual bool setVertexShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;


			//! Int interface for the above.
			virtual bool setVertexShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setPixelShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;

			//! Set hardware buffer for stream output stage
			virtual bool setStreamOutputBuffer(scene::IVertexBuffer* buffer) _IRR_OVERRIDE_;

			virtual bool setStreamOutputBuffers(const core::array<scene::IVertexBuffer*>& buffers) override;

			virtual bool getStreamOutputResult(SStreamOutputResult& out, u32 stream = 0, bool wait = false) override;

			//! Returns a pointer to the IVideoDriver interface. (Implementation for
			//! IMaterialRendererServices)
			virtual IVideoDriver* getVideoDriver();

			//! Creates a render target texture.
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format);

			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices,
				E_TEXTURE_TYPE type = ETT_2D) _IRR_OVERRIDE_;
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap = false) _IRR_OVERRIDE_;

			//! mipLevels != 1 (0 = full chain) gives a single-sample colour target an autogen mip chain where the format allows it.
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices,
				E_TEXTURE_TYPE type, u32 mipLevels) _IRR_OVERRIDE_;

			virtual ITexture* addUAVTexture3D(const core::vector3d<u32>& size,
				const io::path& name = "uav3d", const ECOLOR_FORMAT format = ECF_A8R8G8B8, u32 mipLevels = 1) override;

			//! Creates a texture a compute shader can write to via dispatchComputeShaderToTexture.
			virtual ITexture* addUAVTexture(const core::dimension2d<u32>& size,
				const io::path& name = "uav", const ECOLOR_FORMAT format = ECF_A32B32G32R32F) override;

			//! Copies a whole texture to another of identical size and format.
			virtual bool copyTexture(ITexture* dest, ITexture* source, u32 destSlice = 0) override;

			//! Clears the ZBuffer.
			virtual void clearZBuffer();

			//! Returns an image created from the last rendered frame.
			virtual IImage* createScreenShot(video::ECOLOR_FORMAT format = video::ECF_UNKNOWN, video::E_RENDER_TARGET target = video::ERT_FRAME_BUFFER);

			//! Set/unset a clipping plane.
			virtual bool setClipPlane(u32 index, const core::plane3df& plane, bool enable = false);

			//! Enable/disable a clipping plane.
			virtual void enableClipPlane(u32 index, bool enable);

			//! Used by CD3D11MaterialRenderer to get clip plane and status
			virtual void getClipPlane(u32 index, core::plane3df& plane, bool& enable);

			//! Returns the graphics card vendor name.
			virtual core::stringc getVendorInfo() { return VendorName; }

			//! Get the current color format of the color buffer
			/** \return Color format of the color buffer. */
			virtual ECOLOR_FORMAT getColorFormat() const;

			//! Get the current color format of the color buffer
			/** \return Color format of the color buffer as D3D color value. */
			DXGI_FORMAT getD3DColorFormat() const;

			//! Returns the maximum texture size supported.
			virtual core::dimension2du getMaxTextureSize() const;

			//! Get D3D color format from Irrlicht color format.
			DXGI_FORMAT getD3DFormatFromColorFormat(ECOLOR_FORMAT format) const;

			//! Get Irrlicht color format from D3D color format.
			ECOLOR_FORMAT getColorFormatFromD3DFormat(DXGI_FORMAT format) const;

			//! Get index format from type
			DXGI_FORMAT getIndexType(E_INDEX_TYPE iType) const;

			//! query support for color format
			bool querySupportForColorFormat(DXGI_FORMAT format, D3D11_FORMAT_SUPPORT support);

			//! return feature level
			//! this is needed for material renderers to select correct shader profiles
			D3D_FEATURE_LEVEL getFeatureLevel() { return FeatureLevel; }

			//! Get primitive topology
			D3D11_PRIMITIVE_TOPOLOGY getTopology(scene::E_PRIMITIVE_TYPE primType) const;

			//! Get number of bits per pixel
			u32 getBitsPerPixel(DXGI_FORMAT format) const;

			//! Get number of components
			u32 getNumberOfComponents(DXGI_FORMAT format) const;

			//! Get number of indices
			u32 getIndexCount(scene::E_PRIMITIVE_TYPE primType, u32 primitiveCount) const;

			u32 getIndexSize(video::E_INDEX_TYPE iType) const;

			//! Get depth function
			D3D11_COMPARISON_FUNC getDepthFunction(E_COMPARISON_FUNC func) const;

			//! get color write enable
			D3D11_COLOR_WRITE_ENABLE getColorWriteEnable(E_COLOR_PLANE plane) const;

			bool isHardware() const { return DriverType == D3D_DRIVER_TYPE_HARDWARE; }

			// Return references to state descriptions for material renderers
			SD3D11_BLEND_DESC& getBlendDesc() { return BlendDesc; }
			D3D11_RASTERIZER_DESC& getRasterizerDesc() { return RasterizerDesc; }
			D3D11_DEPTH_STENCIL_DESC& getDepthStencilDesc() { return DepthStencilDesc; }
			D3D11_SAMPLER_DESC* getSamplerDescs() { return SamplerDesc; }

			//! Check multisample quality levels
			virtual u32 queryMultisampleLevels(ECOLOR_FORMAT format, u32 numSamples) const;

		protected:

			// enumeration for rendering modes such as 2d and 3d for minizing the switching of renderStates.
			enum E_RENDER_MODE
			{
				ERM_NONE = 0,	// no render state has been set yet.
				ERM_2D,		// 2d drawing rendermode
				ERM_3D,			// 3d rendering mode
				ERM_COMPUTE // compute shader mode
			};
			E_RENDER_MODE CurrentRenderMode;

			SMaterial Material, LastMaterial;
			bool ResetRenderStates; // bool to make all renderstates be reseted if set.
			bool Transformation3DChanged;
			//! Target size the 2D projection was made for.
			core::dimension2d<u32> Projection2DSize;

			ITexture* CurrentTexture[MATERIAL_MAX_TEXTURES];
			ITexture* NullTexture;						// 1x1 texture replacement for NULL textures in materials
			core::matrix4 Matrices[ETS_COUNT];			// matrizes of the 3d mode we need to restore when we switch back from the 2d mode.

			// Direct3D 11 objects

			// Libraries (dxgi library is loaded automatically)
			HINSTANCE D3DLibrary;

			// DXGI objects
			DXGI_SWAP_CHAIN_DESC present;
			IDXGISwapChain* SwapChain;
			IDXGIAdapter* Adapter;
			IDXGIOutput* Output;
			IDXGIFactory6* DXGIFactory;
			CDXGIFrameLatency FrameLatency;
			//! Of the last setHDRMetadata(), for swapchains made after it.
			std::unique_ptr<SHDRMetadata> HDRMetadata;
			bool TearingSupported = false;
			//! The colour space obtained; the buffers use present.BufferDesc.Format.
			E_SWAPCHAIN_COLOR_SPACE SwapchainColorSpace = ESCS_SRGB_NONLINEAR;
			mutable CDisplayHDRInfo DisplayHDRInfo;
			//! Resizes the swapchain and updates SwapchainColorSpace, while no reference to a buffer is held.
			void resizeBackBuffers(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space);
			//! As `present` describes it.
			bool createSwapChain();
			//! Creates DefaultBackBuffer on the swapchain's buffer 0.
			bool createBackBufferView(D3D11_TEXTURE2D_DESC* outDesc = NULL);
			//! A texture of this driver, or null (logged).
			static CD3D11Texture* checkRegionTexture(ITexture* texture, const c8* caller);
			//! A texture of the size of `region`, without mip levels, to read back from or to copy through.
			//! Null on failure (logged).
			ID3D11Resource* createRegionTexture(const STextureShape& shape, const STextureRegion& region,
				bool staging);
			//! Set in a deferred context: whether what is being recorded has been executed.
			SRecordingToken Recording;
			//! beginScene()..endScene(); a resize or colour space change arriving inside waits for endScene().
			bool SceneOpen = false;
			bool ResizePending = false;
			core::dimension2d<u32> PendingResize;
			bool ColorSpacePending = false;
			s32 PendingFrameLatency = -1;
			//! A frame was presented since the buffers were last created or resized.
			bool HasPresentedFrame = false;
			E_SWAPCHAIN_COLOR_SPACE PendingColorSpace = ESCS_SRGB_NONLINEAR;

			// D3D 11 Device objects
			D3D_DRIVER_TYPE DriverType;
			D3D_FEATURE_LEVEL FeatureLevel;
			ID3D11Device* Device;
			ID3D11DeviceContext* Context;
			core::stringw Name;

			//! The 11.1+ interfaces of Device/Context, null on a runtime that lacks them (queried in
			//! BuildDriverInternal(), copied by the deferred context). Device1: logic ops. Device2 /
			//! Context2: tiled resources. Device3: conservative rasterization.
			ID3D11Device1* Device1 = NULL;
			ID3D11Device2* Device2 = NULL;
			ID3D11Device3* Device3 = NULL;
			ID3D11DeviceContext1* Context1 = NULL;
			ID3D11DeviceContext2* Context2 = NULL;
			//! CheckFeatureSupport() results, zero when the query is unavailable. What queryFeature()
			//! answers for the D3D11.x additions.
			D3D11_FEATURE_DATA_D3D11_OPTIONS FeatureOptions = {};
			D3D11_FEATURE_DATA_D3D11_OPTIONS1 FeatureOptions1 = {};
			D3D11_FEATURE_DATA_D3D11_OPTIONS2 FeatureOptions2 = {};
			D3D11_FEATURE_DATA_D3D11_OPTIONS3 FeatureOptions3 = {};
			//! One-time warnings for a material asking for what the device lacks.
			bool WarnedNoLogicOp = false;
			bool WarnedLogicOpFormat = false;
			bool WarnedNoConservativeRaster = false;
			bool WarnedNoMinMaxFilter = false;
			bool WarnedSrc1OnMrtSlot = false;
			//! D3D11_FORMAT_SUPPORT2_OUTPUT_MERGER_LOGIC_OP per format, asked once each: a logic op
			//! on a format without it is undefined, so setBasicRenderStates() drops it (warned once).
			std::map<DXGI_FORMAT, bool> LogicOpFormatSupport;
			bool formatSupportsLogicOp(DXGI_FORMAT format);
			//! The format of the render target view currently bound (the back buffer's when none).
			DXGI_FORMAT currentRenderTargetFormat() const;

			// Back and depth buffers
			ID3D11RenderTargetView* DefaultBackBuffer;
			//! SIrrlichtCreationParameters::AntiAlias: a flip-model swapchain has no multisampled buffers, so
			//! DefaultBackBuffer views this texture and endScene() resolves it into the swapchain. Null without.
			ID3D11Texture2D* MultisampledBackBuffer = NULL;
			UINT BackBufferSamples = 1;
			CD3D11Texture* DefaultDepthBuffer;
			ID3D11RenderTargetView* CurrentBackBuffer;
			ID3D11DepthStencilView* CurrentDepthView = 0;
			//! packColorMasks() of the bound targets.
			u32 PassColorMask = 0xffffffff;
			//! Sample count of a pass without a target, 0 for one sample or a pass with targets.
			UINT PassForcedSamples = 0;

			//! What bindPass() binds: every setRenderTarget() form and setRenderPass() fills one.
			struct SD3D11Attachment
			{
				ITexture* Texture = 0;	//!< 0 for the back buffer
				ID3D11View* View = 0;
				bool Clear = false;
				FLOAT ClearColor[4] = {};
				void clear(const SColorf& color)
				{
					Clear = true;
					ClearColor[0] = color.r;
					ClearColor[1] = color.g;
					ClearColor[2] = color.b;
					ClearColor[3] = color.a;
				}
			};
			struct SD3D11Pass
			{
				SD3D11Attachment Color[8];
				u32 ColorCount = 0;
				SD3D11Attachment Depth;		//!< No View: no depth buffer.
				UINT ClearDepth = 0;		//!< D3D11_CLEAR_* flags
				core::dimension2d<u32> Size;	//!< 0 for the back buffer
				u32 ColorMask = 0xffffffff;
				UINT ForcedSamples = 0;		//!< see PassForcedSamples
				bool ReadOnlyDepth = false;
				bool ReadOnlyStencil = false;
			};
			void bindPass(const SD3D11Pass& pass);
			//! False, logged, when the texture has no such view.
			static bool attachPart(SD3D11Attachment& attachment, ITexture* texture, u32 mip, u32 firstSlice, u32 sliceCount, u32 readOnly = 0);
			void attachDepth(SD3D11Pass& pass, ITexture* target, ITexture* depthStencil);
			virtual STextureInfo getTextureInfo(const ITexture* texture) const _IRR_OVERRIDE_;
			//! Before each draw: the depth, blend and rasterizer descriptions, with what the pass adds.
			//! False when the draw writes a depth or stencil that the pass has read only.
			bool bindRenderStates();

			//! Textures of the current render targets and depth buffer, grabbed.
			core::array<ITexture*> OutputTextures;
			//! To call after each OMSetRenderTargets(): makes the bridge bind these and the previous outputs
			//! again, and binds the pixel-stage UAVs that call dropped.
			void noteOutputTextures(const SD3D11Pass& pass);
			//! One bit per bound render target of an integer format.
			u32 IntegerOutputMask = 0;
			//! BlendDesc to the context, with blending off on those.
			void sendBlendState();

			// Buffers for dynamic data
			ID3D11Buffer* DynVertexBuffer;
			ID3D11Buffer* DynIndexBuffer;
			u32 DynVertexBufferSize;
			u32 DynIndexBufferSize;

			SD3D11_DEPTH_STENCIL_DESC DepthStencilDesc;

			SD3D11_BLEND_DESC BlendDesc;
			//! Slots 1..7 of the bound MRT set (IRenderTarget blend/mask), re-applied after every
			//! BlendDesc.reset() in setBasicRenderStates(); MrtBlendActive while such a set is bound.
			SD3D11_BLEND_DESC MrtBlendDesc;
			bool MrtBlendActive = false;

			SD3D11_SAMPLER_DESC SamplerDesc[MATERIAL_MAX_TEXTURES];

			SD3D11_RASTERIZER_DESC RasterizerDesc;

			//! The state behind the setViewPort() family. Takes the scissor away.
			void applyViewPorts(const SViewport* viewports, u32 count);
			//! BlendOperation with BlendFactor and the blending per target, over what the renderer of the material type has set.
			void applyBlendState(const SMaterial& material);
			static bool blendsWithSecondSource(const D3D11_RENDER_TARGET_BLEND_DESC& target);
			void warnSecondSource();
			//! Triangles with the current transformations; the current material is as before afterwards.
			void drawWithMaterial(const SMaterial& material, const core::array<S3DVertex>& vertices, const core::array<u32>& indices);

			core::dimension2d<u32> CurrentRendertargetSize;

			// Just one clip plane for now
			core::array<core::plane3df> ClipPlanes;
			bool ClipPlaneEnabled[3];

			//! The counts of one setStreamOutputBuffers(), a query for each stream.
			struct SStreamCapture
			{
				ID3D11Query* Queries[4] = {};
				void release()
				{
					for (ID3D11Query*& query : Queries)
					{
						if (query)
							query->Release();
						query = NULL;
					}
				}
			};
			std::deque<SStreamCapture> StreamCaptures; // the last one is open while CountingStreamOutput
			bool CountingStreamOutput = false;
			bool HasStreamCounts = false;
			SStreamOutputResult StreamCounts[4];

			//! Ends the last capture. A count of 0 leaves nothing bound.
			bool bindStreamOutput(scene::IVertexBuffer* const* buffers, u32 count);
			//! Takes the counts of the captures that the GPU is done with.
			void readStreamCaptures(bool wait);

			core::rect<s32>* SceneSourceRect;

			//! All the lights that have been requested; a hardware limited
			//! number of them will be used at once.
			struct RequestedLight
			{
				RequestedLight(SLight const& lightData)
					: LightData(lightData), HardwareLightIndex(-1), DesireToBeOn(true) {}

				SLight	LightData;
				s32	HardwareLightIndex; // GL_LIGHT0 - GL_LIGHT7
				bool	DesireToBeOn;
			};
			core::array<RequestedLight> RequestedLights;
			SColorf AmbientLight;
			u32 MaxActiveLights;

			std::vector<std::weak_ptr<CD3D11HardwareBuffer>> HardwareBuffer;

			core::stringc VendorName;
			u16 VendorID;

			CD3D11CallBridge* BridgeCalls;

			// --- Deferred context support (Option A: same instance, Context
			// and BridgeCalls temporarily swapped to a deferred D3D11
			// context; NOT thread-safe with concurrent immediate rendering
			// on the same instance -- see conversation notes). Non-null
			// members below mean "currently recording"; null means normal
			// immediate-mode driver.
			ID3D11DeviceContext* SavedImmediateContext;
			CD3D11CallBridge* SavedImmediateBridge;
			ID3D11Query* CompletionQuery;

			void createCompletionQuery();

			//! An event query per ticket the GPU has not been seen to reach yet, oldest first.
			std::deque<ID3D11Query*> TicketQueries;
			std::vector<ID3D11Query*> FreeTicketQueries;
			u64 LastTicket = 0;
			bool reachTicket(u64 ticket, bool wait);

			//! Per-timer, per-ring-slot D3D11 query pair. Stored via SGpuTimer::PID (one per name).
			struct SGpuTimerD3D11
			{
				//! Deep enough that a slot normally resolves before the ring reuses it under a
				//! real unthrottled render loop -- 4 dropped nearly every sample (measured).
				static const u32 RingSize = 8;
				struct Slot { ID3D11Query* Start = nullptr; ID3D11Query* End = nullptr; bool BeginIssued = false; bool EndIssued = false; };
				Slot Slots[RingSize];
				//! Ring slot with a begin() issued but not yet matched by end(), else -1.
				s32 OpenSlot = -1;
			};
			//! One D3D11_QUERY_TIMESTAMP_DISJOINT per in-flight frame, opened in beginScene(), closed in endScene().
			ID3D11Query* GpuDisjointQueries[SGpuTimerD3D11::RingSize];
			//! True from Begin() until its GetData() succeeds; guards against reusing a slot too soon.
			bool GpuTimerSlotInFlight[SGpuTimerD3D11::RingSize];
			//! Ring slot whose disjoint query is between Begin()/End(), else -1 -- pair-safety
			//! for a re-entered beginScene()/endScene() (double beginScene, or back-to-back).
			s32 GpuDisjointOpenSlot;
			u32 GpuTimerWriteSlot;
			bool GpuDisjointQueriesCreated;
			void ensureGpuDisjointQueries();
			void drainGpuTimerSlot(u32 slot, bool block);
			//! Drops slot's in-flight samples (disjoint + every timer's pair) instead of waiting on them.
			void invalidateGpuTimerSlot(u32 slot);

			//! The timers of beginTimer(id), stamped and read with the named ones.
			std::vector<SGpuTimerD3D11> IdTimers;
			u64 IdTimerResults[EMCS_MAX_TIMER_QUERIES] = {};
			bool IdTimerValid[EMCS_MAX_TIMER_QUERIES] = {};
			bool WarnedTimerReuse = false;
			//! Every timer of the ring: the named ones, then those of beginTimer(id).
			u32 getGpuTimerCount() const { return GpuTimers.size() + (u32)IdTimers.size(); }
			SGpuTimerD3D11* getGpuTimerData(u32 index);
			void storeGpuTimerResult(u32 index, f64 seconds);
			void stampGpuTimerStart(SGpuTimerD3D11& timer);
			void stampGpuTimerEnd(SGpuTimerD3D11& timer);
			static void releaseGpuTimerQueries(SGpuTimerD3D11& timer);

			//! Pipeline statistics of the frame in each ring slot; armed by the first getPipelineStatistics().
			ID3D11Query* StatsQueries[SGpuTimerD3D11::RingSize] = {};
			bool StatsInFlight[SGpuTimerD3D11::RingSize] = {};
			mutable bool StatsArmed = false;
			bool StatsOpen = false;
			bool StatsValid = false;
			SPipelineStatistics LastStats;
			void endStatistics();

			//! One D3D11_QUERY_OCCLUSION_PREDICATE per occlusion query, run around the same draw:
			//! SetPredication() does not take the counting query.
			std::unordered_map<scene::ISceneNode*, ID3D11Predicate*> Predicates;
			//! The predicate of the open beginPredicatedDraws(); set around each draw only, because
			//! D3D11 also skips the copies, clears and dispatches issued under a predicate.
			ID3D11Predicate* CurrentPredicate = nullptr;

			//! Immediate context's annotation interface, queried on the first beginScene().
			ID3DUserDefinedAnnotation* Annotation = nullptr;
			//! Sampled once per beginScene() from Annotation->GetStatus().
			bool DebugEventsActive = false;

		public:
			virtual IVideoDriver* createDeferredContext() override;
			virtual void executeDeferredContext(IDeferredContext* context) override;
			virtual IDeferredContext* getDeferredContextControl() override;

			// The immediate driver draws to the back buffer, so it has no own render target.
			virtual core::dimension2d<u32> getRecordingSize() const override { return core::dimension2d<u32>(0, 0); }
			virtual ITexture* getRenderTarget() const override { return nullptr; }

			// IDeferredContext
			virtual void execute(IVideoDriver* driver = nullptr) override;
			virtual void beginRecording() override;
			virtual size_t pendingCommandCount() const override { return 0; }
			virtual void waitForCompletion() override;

			// ID3D11MaterialRendererServices -- always returns THIS driver's
			// CURRENT BridgeCalls/Context (live lookup, not captured), so
			// material renderers resolve the right target on every call
			// regardless of whether this driver is currently recording
			// (Context/BridgeCalls swapped) or not.
			virtual CD3D11CallBridge* getBridgeCalls() override { return BridgeCalls; }
			virtual ID3D11DeviceContext* getContext() override { return Context; }
			//! Whether UpdateSubresource() adds the position of its box to the address of the data. The runtime does
			//! that in deferred contexts where the driver has no command lists of its own. The documentation says to
			//! take it off first.
			bool addsBoxToSource() const;
			virtual const SMaterial& getDrawnMaterial() const override { return Material; }

		protected:
			// Every draw-time material renderer lookup goes through this
			// instead of indexing MaterialRenderers[] directly. Default
			// behavior (this driver) is unchanged. A genuinely separate
			// deferred-context sibling (CD3D11DeferredContext) overrides
			// this to forward to the IMMEDIATE driver's own table instead
			// of maintaining its own -- avoiding both duplicate GPU shader
			// compilation and the refcounting/double-drop hazard of
			// copying MaterialRenderers between two owning instances.
			virtual IMaterialRenderer* getRendererFor(u32 materialType) { return MaterialRenderers[materialType].Renderer; }

			//! The context that last set a material on those shared renderers. Their callbacks remember
			//! what they were told, so another context tells them again even if its own material did not
			//! change.
			virtual std::atomic<const CD3D11Driver*>& materialOwner() { return MaterialOwner; }
			bool takeMaterialRenderers() { return materialOwner().exchange(this) != this; }
			std::atomic<const CD3D11Driver*> MaterialOwner{ nullptr };

		public:

		protected:

			core::array<CD3D11Texture*> DepthBuffers;

			u32 MaxTextureUnits;
			u32 MaxUserClipPlanes;
			f32 MaxLightDistance;
			s32 LastSetLight;

			ECOLOR_FORMAT ColorFormat;
			DXGI_FORMAT D3DColorFormat;
			DXGI_FORMAT DepthStencilFormat;		// Best format for depth stencil
			SIrrlichtCreationParameters Params;

			std::array <std::unordered_map<u32, std::queue< std::shared_ptr<CD3D11HardwareBuffer>>>, E_HARDWARE_BUFFER_TYPE::EHBT_COUNT> MeshBuffer2dQueues;

			std::shared_ptr<CD3D11HardwareBuffer> GetTempBuffer(E_HARDWARE_BUFFER_TYPE type, irr::u32 size, irr::u32 flags, irr::u32 Stride, const void* initialData);




			std::shared_ptr<CD3D11HardwareBuffer> CreateTempBuffer(E_HARDWARE_BUFFER_TYPE type, irr::u32 size, irr::u32 flags, irr::u32 Stride, const void* initialData);
			std::array <std::unordered_map<u32, std::queue< std::shared_ptr<CD3D11HardwareBuffer>>>, E_HARDWARE_BUFFER_TYPE::EHBT_COUNT> MeshBuffer2dBacks;

			void revertTempHWBuffers();


			bool AlphaToCoverageSupport;

			//! Adds a new material renderer to the VideoDriver, based on a high level shading
			//! language.
			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName, E_VERTEX_SHADER_TYPE vsCompileTarget,
				const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName, E_GEOMETRY_SHADER_TYPE gsCompileTarget,
				scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType, u32 verticesOut,
				IShaderConstantSetCallBack* callback,
				E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut, s32 userData, E_GPU_SHADING_LANGUAGE shadingLang) _IRR_OVERRIDE_;


			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName, E_VERTEX_SHADER_TYPE vsCompileTarget,
				const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName, E_GEOMETRY_SHADER_TYPE gsCompileTarget,
				const c8* hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
				const c8* domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
				scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType, u32 verticesOut,
				IShaderConstantSetCallBack* callback,
				E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut, s32 userData, E_GPU_SHADING_LANGUAGE shadingLang) _IRR_OVERRIDE_;



			virtual s32 addComputeShader(const c8* computeShaderProgram,
				const c8* computeShaderEntryPointName = "main",
				E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_5_0,
				IShaderConstantSetCallBack* callback = 0,
				s32 userData = 0) override;

			virtual s32 addShaderMaterial(const c8* vertexShaderProgram, const c8* pixelShaderProgram, IShaderConstantSetCallBack* callback, E_MATERIAL_TYPE baseMaterial, s32 userData) _IRR_OVERRIDE_;

			void createMaterialRenderers();

			//! The buffers of a mesh buffer, its input layout and the material. instances replaces the per-instance buffers.
			bool bindMeshBuffer(const scene::IMeshBuffer* mb, CD3D11HardwareBuffer* instances = NULL, u32 instanceStride = 0);
			void unbindVertexBuffers(u32 count);

			//! Depth, blend and rasterizer state and the topology, right before a draw. False when it cannot be drawn.
			bool bindDrawStates(scene::E_PRIMITIVE_TYPE pType);

			//! The arguments are checked already.
			bool drawIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw);

			void renderArray(u32 vertexCount, u32 indexCount, scene::E_PRIMITIVE_TYPE pType, u32 numInstances = 0, bool streamOutput = false);

			D3D11_TEXTURE_ADDRESS_MODE getTextureWrapMode(const u8 clamp);

			//! sets the needed renderstates
			bool setRenderStates3DMode(CD3D11VertexDescriptor* vType);

			bool setComputeState();

			//! Uploads/refreshes buffer's hardware buffer, then returns it. 0 on failure.
			CD3D11HardwareBuffer* prepareComputeBuffer(scene::IComputeBuffer* buffer);
			//! What a draw reads at t<slot> where its shader declares a buffer, null for zeros.
			ID3D11ShaderResourceView* getGraphicsBufferView(u32 slot, bool typed);
			friend class CD3D11CallBridge;

			// Multi-slot compute bindings, valid until unbindComputeResources().
			ID3D11ShaderResourceView* ComputeSRV[EMCS_MAX_COMPUTE_SRV_SLOTS] = {};
			u32 ComputeMultisampled = 0;	//!< One bit per slot whose texture has getNumMultiSamples().
			//! ComputeSRV to the context, for the shader that is set.
			void bindComputeInputs();
			ID3D11UnorderedAccessView* ComputeUAV[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
			scene::IComputeBuffer* ComputeUAVSource[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
			// -1 keeps an append buffer's current counter; resetStructureCount() overrides it,
			// since D3D11 only applies initial counts at CSSetUnorderedAccessViews time.
			u32 ComputeUAVInitialCounts[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
			u32 ComputeSRVCount = 0;
			u32 ComputeUAVCount = 0;
			u32 ComputeUAVBoundCount = 0;	//!< slots the last dispatch left filled on the context

			//! Pixel-stage UAVs, valid until unbindPixelShaderResources(). They share the slots of the
			//! render targets: a slot below the bound target count is refused.
			struct SPixelUAV
			{
				scene::IComputeBuffer* Buffer = nullptr;	//!< grabbed
				ITexture* Texture = nullptr;				//!< grabbed
				u32 InitialCount = (u32)-1;					//!< as ComputeUAVInitialCounts
			};
			static const u32 MaxPixelUAVSlots = 8;
			SPixelUAV PixelUAV[MaxPixelUAVSlots];
			u32 PixelUAVBoundStart = 0;	//!< the range the context holds
			u32 PixelUAVBoundCount = 0;
			u32 CurrentRenderTargetCount = 1;
			bool WarnedPixelUAVSlot = false;
			bool setPixelUAV(u32 slot, scene::IComputeBuffer* buffer, ITexture* texture, const c8* caller);
			void applyPixelShaderUAVs();
			//! A dispatch may have taken over a resource that is also bound to the pixel stage.
			void restorePixelShaderUAVs() { if (PixelUAVBoundCount) applyPixelShaderUAVs(); }

			//! The immediate context's ID3D11DeviceContext2 (a deferred one refuses tile mappings),
			//! AddRef'd; null without D3D11.2.
			ID3D11DeviceContext2* getTiledContext() const;
			//! The record of a tiled texture of this driver, or null (logged).
			STiledTextureRecord* getTiledRecord(const ITexture* texture, const c8* caller) const;
			bool queryTileShape(CD3D11Texture* texture) const;

			//! sets the needed renderstates
			void setRenderStates2DMode(bool alpha, bool texture, bool alphaChannel);

			bool setActiveTexture(u32 stage, video::ITexture* texture);

			//! returns a device dependent texture from a software surface (IImage)
			//! THIS METHOD HAS TO BE OVERRIDDEN BY DERIVED DRIVERS WITH OWN TEXTURES
			virtual video::ITexture* createDeviceDependentTexture(IImage* surface, const io::path& name, void* mipmapData = 0);

			//! returns a texture array from textures
			virtual video::ITexture* createDeviceDependentTexture(const core::array<ITexture*>& surfaces, const E_TEXTURE_TYPE Type, const io::path& name, void* mipmapData);

			//! returns a texture array from images; raw .dds slices go straight in, others through the base class
			virtual video::ITexture* createDeviceDependentTexture(const core::array<IImage*>& images, const E_TEXTURE_TYPE Type, const io::path& name);

			//! Check if a proper depth buffer for the RTT is available, otherwise create it.
			CD3D11Texture* checkDepthBuffer(ITexture* tex);

			// removes the depth struct from the DepthSurface array
			void removeDepthSurface(CD3D11Texture* depth);

			// creates a depth buffer view
			//! A pooled depth buffer for render target textures; `sampleCount` has to match the
			//! colour target it will be bound with.
			CD3D11Texture* createDepthStencilView(core::dimension2d<u32> size, ECOLOR_FORMAT depthformat,
				u32 sampleCount = 1, u32 sampleQuality = 0);

			void EvaluateBestDepthFormat()
			{
				// check stencil buffer format
				if (DepthStencilFormat == DXGI_FORMAT_UNKNOWN)
				{
					DepthStencilFormat = DXGI_FORMAT_R32G8X24_TYPELESS;
					UINT formatSupport = 0;
					if (Params.Stencilbuffer)
					{
						Device->CheckFormatSupport(DepthStencilFormat, &formatSupport);
						if ((formatSupport && D3D11_FORMAT_SUPPORT_DEPTH_STENCIL) == 0)
						{
							os::Printer::log("Device does not support  DXGI_FORMAT_R32G8X24_TYPELESS", ELL_WARNING);
							DepthStencilFormat = DXGI_FORMAT_R24G8_TYPELESS;
							Device->CheckFormatSupport(DepthStencilFormat, &formatSupport);
							if ((formatSupport && D3D11_FORMAT_SUPPORT_DEPTH_STENCIL) == 0)
							{
								os::Printer::log("Device does not support stencilbuffer, disabling stencil buffer DXGI_FORMAT_R24G8_TYPELESS.", ELL_WARNING);
								Params.Stencilbuffer = false;
							}
						}
						else
						{

							os::Printer::log("DepthStencilFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT", ELL_WARNING);
						}
					}

					if (!Params.Stencilbuffer)	// do not use else here to cope with flag change in previous block
					{
						DepthStencilFormat = DXGI_FORMAT_D32_FLOAT;
						Device->CheckFormatSupport(DepthStencilFormat, &formatSupport);
						if ((formatSupport & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL) == 0)
						{
							os::Printer::log("Device does not support required depth buffer DXGI_FORMAT_R32_TYPELESS.", ELL_WARNING);
							DepthStencilFormat = DXGI_FORMAT_D16_UNORM;
							Device->CheckFormatSupport(DepthStencilFormat, &formatSupport);
							if ((formatSupport && D3D11_FORMAT_SUPPORT_DEPTH_STENCIL) == 0)
							{
								os::Printer::log("Device does not support required depth buffer DXGI_FORMAT_R16_TYPELESS.", ELL_WARNING);
							}
						}
					}
				}
			}



			//! returns the current size of the screen or rendertarget
			virtual const core::dimension2d<u32>& getCurrentRenderTargetSize() const;

			//! reallocate dynamic buffers
			virtual bool reallocateDynamicBuffers(u32 vertexBufferSize, u32 indexBufferSize);

			//! upload dynamic vertex and index data to GPU
			virtual bool uploadVertexData(const void* vertices, u32 vertexCount,
				const void* indices, u32 indexCount,
				E_VERTEX_TYPE vType, E_INDEX_TYPE iType);

			//! Rebuilds the back buffers at ScreenSize, in the given colour space if possible.
			void reset(E_SWAPCHAIN_COLOR_SPACE space, bool newSwapChain = false);

			/** @brief Resizes the swap chain and its default targets to size.
			 *  @param size New client size. */
			void applyResize(const core::dimension2d<u32>& size);

			bool disableTextures(u32 fromStage = 0);

			virtual IVertexDescriptor* addVertexDescriptor(const core::stringc& pName);
		};
	}
}

#endif // _IRR_COMPILE_WITH_DIRECT3D_11_
#endif // __C_VIDEO_DIRECTX_11_H_INCLUDED__