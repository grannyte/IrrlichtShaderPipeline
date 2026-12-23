// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __E_DRIVER_FEATURES_H_INCLUDED__
#define __E_DRIVER_FEATURES_H_INCLUDED__

namespace irr
{
namespace video
{

	//! enumeration for querying features of the video driver.
	enum E_VIDEO_DRIVER_FEATURE
	{
		//! Is driver able to render to a surface?
		EVDF_RENDER_TO_TARGET = 0,

		//! Is hardeware transform and lighting supported?
		EVDF_HARDWARE_TL,

		//! Are multiple textures per material possible?
		EVDF_MULTITEXTURE,

		//! Is driver able to render with a bilinear filter applied?
		EVDF_BILINEAR_FILTER,

		//! Can the driver handle mip maps?
		EVDF_MIP_MAP,

		//! Can the driver update mip maps automatically?
		EVDF_MIP_MAP_AUTO_UPDATE,

		//! Are stencilbuffers switched on and does the device support stencil buffers?
		EVDF_STENCIL_BUFFER,

		//! Is Vertex Shader 1.1 supported?
		EVDF_VERTEX_SHADER_1_1,

		//! Is Vertex Shader 2.0 supported?
		EVDF_VERTEX_SHADER_2_0,

		//! Is Vertex Shader 3.0 supported?
		EVDF_VERTEX_SHADER_3_0,

		//! Is Pixel Shader 1.1 supported?
		EVDF_PIXEL_SHADER_1_1,

		//! Is Pixel Shader 1.2 supported?
		EVDF_PIXEL_SHADER_1_2,

		//! Is Pixel Shader 1.3 supported?
		EVDF_PIXEL_SHADER_1_3,

		//! Is Pixel Shader 1.4 supported?
		EVDF_PIXEL_SHADER_1_4,

		//! Is Pixel Shader 2.0 supported?
		EVDF_PIXEL_SHADER_2_0,

		//! Is Pixel Shader 3.0 supported?
		EVDF_PIXEL_SHADER_3_0,

		//! Are ARB vertex programs v1.0 supported?
		EVDF_ARB_VERTEX_PROGRAM_1,

		//! Are ARB fragment programs v1.0 supported?
		EVDF_ARB_FRAGMENT_PROGRAM_1,

		//! Is GLSL supported?
		EVDF_ARB_GLSL,

		//! Is HLSL supported?
		EVDF_HLSL,

		//! Are non-square textures supported?
		EVDF_TEXTURE_NSQUARE,

		//! Are non-power-of-two textures supported?
		EVDF_TEXTURE_NPOT,

		//! Are array textures supported?
		EVDF_TEXTURE_ARRAY,

		//! Are framebuffer objects supported?
		EVDF_FRAMEBUFFER_OBJECT,

		//! Are vertex buffer objects supported?
		EVDF_VERTEX_BUFFER_OBJECT,

		//! Supports Alpha To Coverage
		EVDF_ALPHA_TO_COVERAGE,

		//! Supports Color masks (disabling color planes in output)
		EVDF_COLOR_MASK,

		//! Supports multiple render targets at once
		EVDF_MULTIPLE_RENDER_TARGETS,

		//! Supports separate blend settings for multiple render targets: SMaterial::setTargetBlend()
		//! on D3D11, D3D12 and Vulkan, IRenderTarget
		EVDF_MRT_BLEND,

		//! Supports separate color masks for multiple render targets: SMaterial::setTargetColorMask()
		//! on D3D11, D3D12 and Vulkan, IRenderTarget
		EVDF_MRT_COLOR_MASK,

		//! Supports separate blend functions for multiple render targets
		EVDF_MRT_BLEND_FUNC,

		//! Supports geometry shaders
		EVDF_GEOMETRY_SHADER,

		//! Supports occlusion queries
		EVDF_OCCLUSION_QUERY,

		//! Supports polygon offset/depth bias for avoiding z-fighting
		EVDF_POLYGON_OFFSET,

		//! Support for different blend functions. Without, only ADD is available
		EVDF_BLEND_OPERATIONS,

		//! Support for separate blending for RGB and Alpha.
		EVDF_BLEND_SEPARATE,

		//! Support for texture coord transformation via texture matrix
		EVDF_TEXTURE_MATRIX,

		//! Support for DXTn compressed textures.
		EVDF_TEXTURE_COMPRESSED_DXT,

		//! Is Vertex Shader 4.0 supported?
		EVDF_VERTEX_SHADER_4_0,

		//! Is Pixel Shader 4.0 supported?
		EVDF_PIXEL_SHADER_4_0,

		//! Is Geometry Shader 4.0 supported?
		EVDF_GEOMETRY_SHADER_4_0,

		//! Is Compute Shader 4.0 supported?
		EVDF_COMPUTING_SHADER_4_0,
		
		//! Is Vertex Shader 4.1 supported?
		EVDF_VERTEX_SHADER_4_1,

		//! Is Pixel Shader 4.1 supported?
		EVDF_PIXEL_SHADER_4_1,

		//! Is Geometry Shader 4.1 supported?
		EVDF_GEOMETRY_SHADER_4_1,
		
		//! Is Computing Shader 4.1 supported?
		EVDF_COMPUTING_SHADER_4_1,
		
		//! Is Vertex Shader 5.0 supported?
		EVDF_VERTEX_SHADER_5_0,

		//! Is Pixel Shader 5.0 supported?
		EVDF_PIXEL_SHADER_5_0,

		//! Is Geometry Shader 5.0 supported?
		EVDF_GEOMETRY_SHADER_5_0,

		//! Is Computing Shader 5.0 supported?
		EVDF_COMPUTING_SHADER_5_0,
		
		//! Supports texture multisampling
		EVDF_TEXTURE_MULTISAMPLING,

		//! Are bindComputeBuffer()/dispatchComputeShaderBound()/unbindComputeResources() implemented?
		//! Separate from EVDF_COMPUTING_SHADER_5_0: a driver can compile compute and still only offer
		//! the legacy one-in/one-out dispatchComputeShader().
		EVDF_BOUND_COMPUTE_PIPELINE,

		// --- The D3D11.x feature set of doc/d3d11-feature-api.md ---

		//! bindPixelShaderBuffer()/bindPixelShaderTexture(): UAVs bound to the pixel stage.
		EVDF_PIXEL_SHADER_UAV,

		//! RasterizerOrderedBuffer/RasterizerOrderedTexture2D in the pixel shader (fragment
		//! shader interlock on Vulkan). Capability only, the shader declares the type.
		EVDF_RASTERIZER_ORDERED_VIEWS,

		//! EBF_SRC1_* blend factors, render target 0 only.
		EVDF_DUAL_SOURCE_BLEND,

		//! SMaterial::LogicOp on integer/UNORM targets.
		EVDF_LOGIC_OP,

		//! SMaterial::ConservativeRaster.
		EVDF_CONSERVATIVE_RASTERIZATION,

		//! The pixel shader may write SV_StencilRef. Capability only.
		EVDF_PIXEL_SHADER_STENCIL_REF,

		//! beginPredicatedDraws()/endPredicatedDraws().
		EVDF_PREDICATION,

		//! beginTimer()/endTimer()/getTimerResult() and getPipelineStatistics().
		EVDF_TIMER_QUERY,

		//! Shader model 6 (wave intrinsics, 16-bit types) for user shaders.
		EVDF_SHADER_MODEL_6,

		//! setViewPorts() with more than one entry, selected by SV_ViewportArrayIndex.
		EVDF_MULTIPLE_VIEWPORTS,

		//! SMaterialLayer::MinMaxFilter (minimum/maximum reduction) and SMaterialLayer::MinLod.
		EVDF_MINMAX_FILTER,

		//! createTilePool()/addTiledTexture()/updateTileMappings()/updateTiles(). The tier is
		//! getDriverAttributes() "TiledResourcesTier".
		EVDF_TILED_RESOURCES,

		//! createDeferredContext() returns a native recording (a real command list/buffer),
		//! not the software recorder.
		EVDF_NATIVE_DEFERRED_CONTEXT,

		//! addGpuTimer()/beginGpuTimer()/endGpuTimer()/getGpuTimerResult() on IVideoDriver.
		EVDF_GPU_TIMER,

		//! SMaterial::Stencil. Whether the frame buffer has a stencil plane is EVDF_STENCIL_BUFFER.
		EVDF_STENCIL_STATE,

		//! SMaterial::DepthClamp.
		EVDF_DEPTH_CLAMP,

		//! setScissorRects() and setViewPortRanges().
		EVDF_SCISSOR,

		//! IVideoDriver::drawMeshBufferRange().
		EVDF_DRAW_RANGE,

		//! More than one instance per record of a per-instance buffer, see IVertexDescriptor::setInstanceDataStepRate().
		EVDF_INSTANCE_STEP_RATE,

		//! Hull and domain shaders, with patches of 1 to 32 control points (EPT_PATCHES_1 and on).
		EVDF_TESSELLATION,

		//! Up to 4 buffers and 4 streams with setStreamOutputBuffers(), and getStreamOutputResult().
		EVDF_STREAM_OUTPUT_BUFFERS,

		//! drawMeshBufferIndirect() with any number of draws.
		EVDF_MULTI_DRAW_INDIRECT,

		//! SIndirectDraw::Count, a number of draws the GPU wrote.
		EVDF_INDIRECT_COUNT,

		//! bindGraphicsBuffer(): vertex, hull, domain, geometry and pixel shaders read buffers at t#.
		EVDF_GRAPHICS_BUFFERS,

		//! IComputeBuffer::setElementFormat(), for Buffer<T> and RWBuffer<T>.
		EVDF_TYPED_BUFFERS,

		//! updateTextureRegion(), copyTextureRegion(), beginTextureReadback() and tryReadTexture().
		EVDF_TEXTURE_REGIONS,

		//! setMaxFrameLatency() and waitForNextFrame().
		EVDF_FRAME_LATENCY,

		//! setHDRMetadata(), on a HDR swapchain.
		EVDF_HDR_METADATA,

		//! getVideoMemoryInfo().
		EVDF_VIDEO_MEMORY_INFO,

		//! addSharedTexture(), openSharedTexture(), sendSharedTexture() and receiveSharedTexture().
		EVDF_SHARED_TEXTURES,

		//! SMaterial::DepthBoundsMin and DepthBoundsMax.
		EVDF_DEPTH_BOUNDS,

		//! SMaterial::ShadingRate. The allowed rates are getDriverAttributes() "ShadingRates".
		EVDF_VARIABLE_RATE_SHADING,

		//! IVideoDriver::setSamplePositions(), for at least one sample count.
		EVDF_SAMPLE_POSITIONS,

		//! float16_t, int16_t and uint16_t in user shaders, in buffers and constants as well. Needs
		//! EVDF_SHADER_MODEL_6.
		EVDF_SHADER_16BIT_TYPES,

		//! insertFence(), isTicketDone() and waitForTicket().
		EVDF_FENCES,

		//! What beginQueue(EGQ_COMPUTE) encloses runs beside the graphics work, on a queue of its own.
		EVDF_ASYNC_COMPUTE,

		//! setRenderPass().
		EVDF_RENDER_PASS,

		//! SRenderPassTarget::SliceCount: a geometry shader writes SV_RenderTargetArrayIndex.
		EVDF_LAYERED_RENDERING,

		//! A vertex or domain shader may write SV_RenderTargetArrayIndex as well.
		EVDF_LAYER_FROM_VERTEX_SHADER,

		//! SRenderPassDesc::ReadOnlyDepth.
		EVDF_READ_ONLY_DEPTH,

		//! createTextureView().
		EVDF_TEXTURE_VIEWS,

		//! Render targets whose samples a shader reads one by one, IVideoDriver::addRenderTargetTexture() with multiSamples.
		/** EVDF_TEXTURE_MULTISAMPLING is about targets that are averaged when a shader reads them. */
		EVDF_MULTISAMPLE_TEXTURES,

		//! The targets of one IVideoDriver::addTransientTargets() share their memory.
		EVDF_TRANSIENT_TARGETS,

		//! IGPUProgrammingServices::addMeshShaderMaterial(), dispatchMesh() and dispatchMeshIndirect().
		/** With an amplification shader as well. Needs EVDF_SHADER_MODEL_6. */
		EVDF_MESH_SHADER,

		//! SRenderPassDesc::ViewMask, with SV_ViewID in user shaders. Needs EVDF_SHADER_MODEL_6.
		EVDF_MULTIVIEW,

		//! SRenderPassDesc::ShadingRateImage. The size of a tile is getDriverAttributes() "ShadingRateTileSize".
		/** EVDF_VARIABLE_RATE_SHADING is about SMaterial::ShadingRate, which more devices have. */
		EVDF_SHADING_RATE_IMAGE,

		//! IVideoDriver::getBindlessIndex() and the shader include "IrrBindless.hlsl".
		EVDF_BINDLESS,

		//! RayQuery in shaders and the acceleration structures for it, IVideoDriver::createMeshAccelerationStructure().
		/** Needs EVDF_SHADER_MODEL_6. */
		EVDF_RAY_QUERY,

		//! IGPUProgrammingServices::addRayTracingMaterial() and IVideoDriver::dispatchRays().
		/** Only with EVDF_RAY_QUERY, whose acceleration structures it traces in. How deep shaders may trace is
		getDriverAttributes() "MaxRayRecursion". */
		EVDF_RAY_TRACING_PIPELINE,

		//! Only used for counting the elements of this enum
		EVDF_COUNT
	};

} // end namespace video
} // end namespace irr


#endif

