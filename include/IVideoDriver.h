// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __IRR_I_VIDEO_DRIVER_H_INCLUDED__
#define __IRR_I_VIDEO_DRIVER_H_INCLUDED__

#include "rect.h"
#include "SColor.h"
#include "ITexture.h"
#include "irrArray.h"
#include "matrix4.h"
#include "plane3d.h"
#include "dimension2d.h"
#include "position2d.h"
#include "SMaterial.h"
#include "IMaterialRenderer.h"
#include "IMeshBuffer.h"
#include "triangle3d.h"
#include "EDriverTypes.h"
#include "EDriverFeatures.h"
#include "SExposedVideoData.h"
#include "SDisplayColorInfo.h"
#include "SIrrCreationParameters.h"

#include "IHardwareBuffer.h"
#include "IComputebuffer.h"
#include "ITilePool.h"
#include "IAccelerationStructure.h"
#include "SDrawRange.h"

namespace irr
{
	namespace io
	{
		class IAttributes;
		struct SAttributeReadWriteOptions;
		class IReadFile;
		class IWriteFile;
	} // end namespace io
	namespace scene
	{
		class IMeshBuffer;
		class IMesh;
		class IMeshManipulator;
		class ISceneNode;
	} // end namespace scene

	namespace video
	{
		class IVertexDescriptor;
		struct S3DVertex;
		struct S3DVertex2TCoords;
		struct S3DVertexTangents;
		struct SLight;
		class IImageLoader;
		class IImageWriter;
		class IMaterialRenderer;
		class IGPUProgrammingServices;

		//! See IVideoDriver::getShaderCompileStatistics(). Every entry point of a source counts for itself.
		struct SShaderCompileStatistics
		{
			u32 Compiled = 0;	//!< went through the compiler, whether it took them or not
			u32 Loaded = 0;		//!< read from SIrrlichtCreationParameters::PipelineCacheDirectory
			u32 Mismatched = 0;	//!< of those compiled, how many differ from what was saved (VerifyShaderCache)
		};

		//! See IVideoDriver::getPipelineCacheStatistics().
		struct SPipelineCacheStatistics
		{
			u32 Compiled = 0;
			u32 Loaded = 0;		//!< from SIrrlichtCreationParameters::PipelineCacheDirectory
			u32 Prepared = 0;	//!< of the two above, those created in the background
			u32 Pending = 0;	//!< jobs of the background threads: pipelines to come, or the file being written
		};

		//! enumeration for geometry transformation states
		enum E_TRANSFORMATION_STATE
		{
			//! View transformation
			ETS_VIEW = 0,
			//! World transformation
			ETS_WORLD,
			//! Projection transformation
			ETS_PROJECTION,
			//! Texture transformation
			ETS_TEXTURE_0,
			//! Texture transformation
			ETS_TEXTURE_1,
			//! Texture transformation
			ETS_TEXTURE_2,
			//! Texture transformation
			ETS_TEXTURE_3,
#if _IRR_MATERIAL_MAX_TEXTURES_>4
			//! Texture transformation
			ETS_TEXTURE_4,
#if _IRR_MATERIAL_MAX_TEXTURES_>5
			//! Texture transformation
			ETS_TEXTURE_5,
#if _IRR_MATERIAL_MAX_TEXTURES_>6
			//! Texture transformation
			ETS_TEXTURE_6,
#if _IRR_MATERIAL_MAX_TEXTURES_>7
			//! Texture transformation
			ETS_TEXTURE_7,
#if _IRR_MATERIAL_MAX_TEXTURES_>8
			//! Texture transformation
			ETS_TEXTURE_8,
#if _IRR_MATERIAL_MAX_TEXTURES_>9
			//! Texture transformation
			ETS_TEXTURE_9,
#if _IRR_MATERIAL_MAX_TEXTURES_>10
			//! Texture transformation
			ETS_TEXTURE_10,
#if _IRR_MATERIAL_MAX_TEXTURES_>11
			//! Texture transformation
			ETS_TEXTURE_11,
#if _IRR_MATERIAL_MAX_TEXTURES_>12
			//! Texture transformation
			ETS_TEXTURE_12,
#if _IRR_MATERIAL_MAX_TEXTURES_>13
			//! Texture transformation
			ETS_TEXTURE_13,
#if _IRR_MATERIAL_MAX_TEXTURES_>14
			//! Texture transformation
			ETS_TEXTURE_14,
#if _IRR_MATERIAL_MAX_TEXTURES_>15
			//! Texture transformation
			ETS_TEXTURE_15,
#if _IRR_MATERIAL_MAX_TEXTURES_>16
			//! Texture transformation
			ETS_TEXTURE_16,
#if _IRR_MATERIAL_MAX_TEXTURES_>17
			//! Texture transformation
			ETS_TEXTURE_17,
#if _IRR_MATERIAL_MAX_TEXTURES_>18
			//! Texture transformation
			ETS_TEXTURE_18,
#if _IRR_MATERIAL_MAX_TEXTURES_>19
			//! Texture transformation
			ETS_TEXTURE_19,
#if _IRR_MATERIAL_MAX_TEXTURES_>20
			//! Texture transformation
			ETS_TEXTURE_20,
#if _IRR_MATERIAL_MAX_TEXTURES_>21
			//! Texture transformation
			ETS_TEXTURE_21,
#if _IRR_MATERIAL_MAX_TEXTURES_>22
			//! Texture transformation
			ETS_TEXTURE_22,
#if _IRR_MATERIAL_MAX_TEXTURES_>23
			//! Texture transformation
			ETS_TEXTURE_23,
#if _IRR_MATERIAL_MAX_TEXTURES_>24
			//! Texture transformation
			ETS_TEXTURE_24,
#if _IRR_MATERIAL_MAX_TEXTURES_>25
			//! Texture transformation
			ETS_TEXTURE_25,
#if _IRR_MATERIAL_MAX_TEXTURES_>26
			//! Texture transformation
			ETS_TEXTURE_26,
#if _IRR_MATERIAL_MAX_TEXTURES_>27
			//! Texture transformation
			ETS_TEXTURE_27,
#if _IRR_MATERIAL_MAX_TEXTURES_>28
			//! Texture transformation
			ETS_TEXTURE_28,
#if _IRR_MATERIAL_MAX_TEXTURES_>29
			//! Texture transformation
			ETS_TEXTURE_29,
#if _IRR_MATERIAL_MAX_TEXTURES_>30
			//! Texture transformation
			ETS_TEXTURE_30,
#if _IRR_MATERIAL_MAX_TEXTURES_>31
			//! Texture transformation
			ETS_TEXTURE_31,


#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
#endif
			//! Not used
			ETS_COUNT
		};

		//! enumeration for signaling resources which were lost after the last render cycle
		/** These values can be signaled by the driver, telling the app that some resources
		were lost and need to be recreated. Irrlicht will sometimes recreate the actual objects,
		but the content needs to be recreated by the application. */
		enum E_LOST_RESOURCE
		{
			//! The whole device/driver is lost
			ELR_DEVICE = 1,
			//! All texture are lost, rare problem
			ELR_TEXTURES = 2,
			//! The Render Target Textures are lost, typical problem for D3D
			ELR_RTTS = 4,
			//! The HW buffers are lost, will be recreated automatically, but might require some more time this frame
			ELR_HW_BUFFERS = 8
		};

		//! Special render targets, which usually map to dedicated hardware
		/** These render targets (besides 0 and 1) need not be supported by gfx cards */
		enum E_RENDER_TARGET
		{
			//! Render target is the main color frame buffer
			ERT_FRAME_BUFFER = 0,
			//! Render target is a render texture
			ERT_RENDER_TEXTURE,
			//! Multi-Render target textures
			ERT_MULTI_RENDER_TEXTURES,
			//! Render target is the main color frame buffer
			ERT_STEREO_LEFT_BUFFER,
			//! Render target is the right color buffer (left is the main buffer)
			ERT_STEREO_RIGHT_BUFFER,
			//! Render to both stereo buffers at once
			ERT_STEREO_BOTH_BUFFERS,
			//! Auxiliary buffer 0
			ERT_AUX_BUFFER0,
			//! Auxiliary buffer 1
			ERT_AUX_BUFFER1,
			//! Auxiliary buffer 2
			ERT_AUX_BUFFER2,
			//! Auxiliary buffer 3
			ERT_AUX_BUFFER3,
			//! Auxiliary buffer 4
			ERT_AUX_BUFFER4
		};

		//! For IVideoDriver::beginQueue()
		enum E_GPU_QUEUE
		{
			//! Draws and everything else
			EGQ_GRAPHICS = 0,
			//! Compute work beside the graphics, with EVDF_ASYNC_COMPUTE
			EGQ_COMPUTE
		};

		//! Enum for the types of fog distributions to choose from
		enum E_FOG_TYPE
		{
			EFT_FOG_EXP = 0,
			EFT_FOG_LINEAR,
			EFT_FOG_EXP2
		};

		const c8* const FogTypeNames[] =
		{
			"FogExp",
			"FogLinear",
			"FogExp2",
			0
		};

		//! What a texture format can be used for, see IVideoDriver::queryTextureFormat().
		enum E_FORMAT_USAGE
		{
			//! A shader can read it. Integer formats with Load(), or as Texture2D<uint4> and Texture2D<int4>.
			EFU_SAMPLE = 1,
			//! A sampler can filter it. Never true for integer formats.
			EFU_FILTER = 2,
			//! addRenderTargetTexture() can create it, for depth formats as a depth buffer.
			EFU_RENDER_TARGET = 4,
			//! Materials can blend into such a render target. On others they draw as if they were opaque.
			EFU_BLEND = 8,
			//! addUAVTexture() can create it, for a shader to write to.
			/** The atomic functions, and reading it back as a RWTexture2D on every device, are for
			ECF_R32_UINT and ECF_R32_SINT. */
			EFU_UNORDERED_ACCESS = 16
		};

		struct SOverrideMaterial
		{
			//! The Material values
			SMaterial Material;
			//! Which values are taken for override
			/** OR'ed values from E_MATERIAL_FLAGS. */
			u32 EnableFlags;
			//! Set in which render passes the material override is active.
			/** OR'ed values from E_SCENE_NODE_RENDER_PASS. */
			u16 EnablePasses;
			//! Global enable flag, overwritten by the SceneManager in each pass
			/** The Scenemanager uses the EnablePass array and sets Enabled to
			true if the Override material is enabled in the current pass. */
			bool Enabled;

			//! Default constructor
			SOverrideMaterial() : EnableFlags(0), EnablePasses(0), Enabled(false) {}

			//! Apply the enabled overrides
			void apply(SMaterial& material)
			{
				if (Enabled)
				{
					for (u32 i = 0; i < 32; ++i)
					{
						const u32 num = (1 << i);
						if (EnableFlags & num)
						{
							switch (num)
							{
							case EMF_WIREFRAME: material.Wireframe = Material.Wireframe; break;
							case EMF_POINTCLOUD: material.PointCloud = Material.PointCloud; break;
							case EMF_GOURAUD_SHADING: material.GouraudShading = Material.GouraudShading; break;
							case EMF_LIGHTING: material.Lighting = Material.Lighting; break;
							case EMF_ZBUFFER: material.ZBuffer = Material.ZBuffer; break;
							case EMF_ZWRITE_ENABLE: material.ZWriteEnable = Material.ZWriteEnable; break;
							case EMF_BACK_FACE_CULLING: material.BackfaceCulling = Material.BackfaceCulling; break;
							case EMF_FRONT_FACE_CULLING: material.FrontfaceCulling = Material.FrontfaceCulling; break;
							case EMF_BILINEAR_FILTER: material.TextureLayer[0].BilinearFilter = Material.TextureLayer[0].BilinearFilter; break;
							case EMF_TRILINEAR_FILTER: material.TextureLayer[0].TrilinearFilter = Material.TextureLayer[0].TrilinearFilter; break;
							case EMF_ANISOTROPIC_FILTER: material.TextureLayer[0].AnisotropicFilter = Material.TextureLayer[0].AnisotropicFilter; break;
							case EMF_FOG_ENABLE: material.FogEnable = Material.FogEnable; break;
							case EMF_NORMALIZE_NORMALS: material.NormalizeNormals = Material.NormalizeNormals; break;
							case EMF_TEXTURE_WRAP:
								material.TextureLayer[0].TextureWrapU = Material.TextureLayer[0].TextureWrapU;
								material.TextureLayer[0].TextureWrapV = Material.TextureLayer[0].TextureWrapV;
								material.TextureLayer[0].TextureWrapW = Material.TextureLayer[0].TextureWrapW;
								break;
							case EMF_ANTI_ALIASING: material.AntiAliasing = Material.AntiAliasing; break;
							case EMF_COLOR_MASK:
								material.ColorMask = Material.ColorMask;
								material.TargetColorMask = Material.TargetColorMask; break;
							case EMF_COLOR_MATERIAL: material.ColorMaterial = Material.ColorMaterial; break;
							case EMF_USE_MIP_MAPS: material.UseMipMaps = Material.UseMipMaps; break;
							case EMF_BLEND_OPERATION:
								material.BlendOperation = Material.BlendOperation;
								material.TargetBlendOperation = Material.TargetBlendOperation; break;
							case EMF_BLEND_FACTOR:
								material.BlendFactor = Material.BlendFactor;
								for (u32 t = 0; t < MATERIAL_MAX_BLEND_TARGETS - 1; ++t)
									material.TargetBlendFactor[t] = Material.TargetBlendFactor[t];
								material.BlendConstant = Material.BlendConstant; break;
							case EMF_POLYGON_OFFSET:
								material.PolygonOffsetDirection = Material.PolygonOffsetDirection;
								material.PolygonOffsetFactor = Material.PolygonOffsetFactor;
								material.PolygonOffsetDepthBias = Material.PolygonOffsetDepthBias;
								material.PolygonOffsetSlopeScale = Material.PolygonOffsetSlopeScale;
								material.PolygonOffsetClamp = Material.PolygonOffsetClamp; break;
							case EMF_CONSERVATIVE_RASTER: material.ConservativeRaster = Material.ConservativeRaster; break;
							case EMF_STENCIL: material.Stencil = Material.Stencil; break;
							case EMF_DEPTH_CLAMP: material.DepthClamp = Material.DepthClamp; break;
							}
						}
					}
				}
			}

		};

		//! An entry of IVideoDriver::setRenderTarget(array)
		/** Its blending is the same for everything drawn into the targets, and is only used after
		IVideoDriver::setPerTargetBlend(). SMaterial::setTargetBlend() does it per material and wins over it. */
		struct IRenderTarget
		{
			IRenderTarget(ITexture* texture,
				E_COLOR_PLANE colorMask = ECP_ALL,
				E_BLEND_FACTOR blendFuncSrc = EBF_ONE,
				E_BLEND_FACTOR blendFuncDst = EBF_ONE_MINUS_SRC_ALPHA,
				E_BLEND_OPERATION blendOp = EBO_NONE) :
				RenderTexture(texture),
				TargetType(ERT_RENDER_TEXTURE), ColorMask(colorMask),
				BlendFuncSrc(blendFuncSrc), BlendFuncDst(blendFuncDst),
				BlendOp(blendOp) {}
			IRenderTarget(E_RENDER_TARGET target,
				E_COLOR_PLANE colorMask = ECP_ALL,
				E_BLEND_FACTOR blendFuncSrc = EBF_ONE,
				E_BLEND_FACTOR blendFuncDst = EBF_ONE_MINUS_SRC_ALPHA,
				E_BLEND_OPERATION blendOp = EBO_NONE) :
				RenderTexture(0),
				TargetType(target), ColorMask(colorMask),
				BlendFuncSrc(blendFuncSrc), BlendFuncDst(blendFuncDst),
				BlendOp(blendOp) {}
			bool operator!=(const IRenderTarget& other) const
			{
				return ((RenderTexture != other.RenderTexture) ||
					(TargetType != other.TargetType) ||
					(ColorMask != other.ColorMask) ||
					(BlendFuncSrc != other.BlendFuncSrc) ||
					(BlendFuncDst != other.BlendFuncDst) ||
					(BlendOp != other.BlendOp));
			}
			ITexture* RenderTexture;
			E_RENDER_TARGET TargetType : 8;
			E_COLOR_PLANE ColorMask : 8;
			// A bit more than the values need: these fields are signed with some compilers.
			E_BLEND_FACTOR BlendFuncSrc : 8;
			E_BLEND_FACTOR BlendFuncDst : 8;
			E_BLEND_OPERATION BlendOp : 8;
		};

		//! One texture of a render pass, see IVideoDriver::setRenderPass()
		struct SRenderPassTarget
		{
			ITexture* Texture = 0;

			//! The mip to draw to. All targets of a pass have the same size there.
			u32 MipLevel = 0;

			//! Slice of an array, face of a cube, depth slice of a volume
			u32 FirstSlice = 0;

			//! Slices bound at once: a geometry shader selects one with SV_RenderTargetArrayIndex, counted from FirstSlice.
			/** More than 1 needs EVDF_LAYERED_RENDERING, and all targets of the pass have as many. 0: all from FirstSlice. */
			u32 SliceCount = 1;

			//! Fill the bound part with ClearColor, otherwise it keeps what it has. Color targets only.
			bool Clear = false;

			//! What a pixel shader would write, so whole numbers for an integer format
			SColorf ClearColor;

			//! E_COLOR_PLANE bits that draws may write, on top of SMaterial::ColorMask
			u8 ColorMask = ECP_ALL;
		};

		//! The targets of a render pass, see IVideoDriver::setRenderPass()
		struct SRenderPassDesc
		{
			//! Up to 8, SV_Target0 first. Empty: depth only, or without DepthStencil no target at all.
			core::array<SRenderPassTarget> Color;

			//! A texture with a depth format, or none: then the pass has no depth buffer.
			SRenderPassTarget DepthStencil;

			//! Clear the depth to 0, which is far away, and the stencil to 0. Otherwise they keep what they have.
			bool ClearDepth = false;
			bool ClearStencil = false;

			//! Test against the depth only, which lets a material sample the same texture meanwhile. EVDF_READ_ONLY_DEPTH.
			/** A draw with a material that writes depth is left out, with one line in the log. */
			bool ReadOnlyDepth = false;

			//! The same for the stencil plane. Without ReadOnlyDepth the texture can not be sampled.
			bool ReadOnlyStencil = false;

			//! Bit n: every draw goes to slice n of all targets as well, counted from their FirstSlice. EVDF_MULTIVIEW.
			/** User shaders read n as SV_ViewID, in any stage, and pick a matrix with it. The other materials draw the same
			in every slice. Without a mask a draw goes to one slice, the first or the one of SV_RenderTargetArrayIndex.

			A pass with a mask clears and draws to the slices it names and to no other. The highest one has to be among
			the slices of the targets and below the driver attribute "MaxViews". These are left out, with one line in the
			log: draws whose shaders have SV_RenderTargetArrayIndex, dispatchMesh(), stream output, runOcclusionQuery(), and draws with a
			geometry or tessellation shader where "MultiviewGeometry" or "MultiviewTessellation" is 0. */
			u32 ViewMask = 0;

			//! A shading rate for each tile of the targets, null for none. EVDF_SHADING_RATE_IMAGE.
			/** Texel (x, y) holds the rate of "ShadingRateTileSize" x "ShadingRateTileSize" pixels (a driver attribute),
			from getShadingRateTexel(). A shader that fills it writes log2(width) * 4 + log2(height). Use only the rates of
			the attribute "ShadingRates". Between SMaterial::ShadingRate and the image, the larger width and the larger
			height count: a material with ESR_1X1 gets the rate of the image, an image of 1x1 leaves the material its own.
			2D draws and stencil shadows of the pass take the rate of the image too.

			A texture of addTexture() or addUAVTexture(), ECF_R8_UINT, with one mip and one slice and at least the size of
			the targets divided by the tile size, rounded up. All slices of the targets use the same one. Fill it before
			the pass, by a dispatch, lock() or updateTextureRegion(); the draws of the pass can not read or write it. */
			ITexture* ShadingRateImage = 0;

			//! Pixels and samples of a pass without any target, whose pixel shaders write to UAVs. Ignored otherwise.
			/** 1, 2, 4 or 8 samples. SV_Coverage tells which ones a pixel covers. */
			core::dimension2d<u32> Size;
			u32 SampleCount = 1;
		};

		//! The part of a texture that a view shows, see IVideoDriver::createTextureView()
		struct STextureViewDesc
		{
			//! What a shader declares for it.
			/** ETT_2D (one slice), ETT_2D_ARRAY, ETT_CUBE (6 slices) and ETT_CUBE_ARRAY (a multiple of 6), these two of a
			cube texture only. ETT_3D for a volume, which has no other views. */
			E_TEXTURE_TYPE Type = ETT_2D;

			//! ECF_UNKNOWN: that of the texture. Otherwise the same format with or without sRGB, as ECF_A8R8G8B8 and ECF_A8R8G8B8_SRGB.
			ECOLOR_FORMAT Format = ECF_UNKNOWN;

			u32 FirstMip = 0;
			u32 MipCount = 0;	//!< 0: all the rest

			//! Slices of an array, faces of a cube. All depth slices for a volume.
			u32 FirstSlice = 0;
			u32 SliceCount = 0;	//!< 0: one for ETT_2D, 6 for ETT_CUBE, otherwise all the rest
		};

		//! One of the render targets of IVideoDriver::addTransientTargets()
		struct STransientTarget
		{
			core::dimension2d<u32> Size;
			ECOLOR_FORMAT Format = ECF_A8R8G8B8;	//!< a color or depth format
			io::path Name;
			u32 SampleCount = 1;	//!< above 1 as with multiSamples of addRenderTargetTexture(): no mips and one slice
			u32 ArraySlices = 1;
			u32 MipLevels = 1;		//!< 0: the full chain
		};

		//! What the targets of one IVideoDriver::addTransientTargets() take, in bytes.
		struct STransientMemory
		{
			u64 Bytes = 0;			//!< of the memory they share, 0 when each has its own
			u64 SeparateBytes = 0;	//!< that they would take if each had its own
		};

		//! Forward declaration of the deferred context interface
		class IDeferredContext;

		//! Name of the built-in whole-frame GPU timer, always present once EVDF_GPU_TIMER is on.
		const c8* const GPU_TIMER_WHOLE_FRAME = "WholeFrame";

		//! Interface to driver which is able to perform 2d and 3d graphics functions.
		/** This interface is one of the most important interfaces of
		the Irrlicht Engine: All rendering and texture manipulation is done with
		this interface. You are able to use the Irrlicht Engine by only
		invoking methods of this interface if you like to, although the
		irr::scene::ISceneManager interface provides a lot of powerful classes
		and methods to make the programmer's life easier.
		*/
		class IVideoDriver : public virtual IReferenceCounted
		{
		public:
			// Returns non-null only if this driver instance IS a deferred recording
			// context. Ordinary drivers return nullptr -- default body means every
			// existing driver needs zero changes to pick this up.
			virtual IDeferredContext* getDeferredContextControl() { return nullptr; }

			// Creates a deferred context. Use the returned IVideoDriver* like a normal
			// driver to record commands, then pass it to executeDeferredContext() below.
			virtual IVideoDriver* createDeferredContext() = 0;

			// Consumes a deferred context's recorded commands, executing them against
			// THIS (real) driver. Mirrors ID3D11DeviceContext::ExecuteCommandList --
			// the immediate driver does the executing, not the recording itself.
			virtual void executeDeferredContext(IDeferredContext* context) = 0;


			//! Applications must call this method before performing any rendering.
			/** This method can clear the back- and the z-buffer.
			\param backBuffer Specifies if the back buffer should be
			cleared, which means that the screen is filled with the color
			specified. If this parameter is false, the back buffer will
			not be cleared and the color parameter is ignored.
			\param zBuffer Specifies if the depth buffer (z buffer) should
			be cleared. It is not nesesarry to do so if only 2d drawing is
			used.
			\param color The color used for back buffer clearing
			\param videoData Handle of another window, if you want the
			bitmap to be displayed on another window. If this is an empty
			element, everything will be displayed in the default window.
			Note: This feature is not fully implemented for all devices.
			\param sourceRect Pointer to a rectangle defining the source
			rectangle of the area to be presented. Set to null to present
			everything. Note: not implemented in all devices.

			Several threads may take turns in one scene, up to and including endScene(). The caller sees to it that
			they never call the driver at the same time. What each of them draws, clears, dispatches and copies out
			of a render target then runs in the order of the calls. Other threads may create textures and hardware
			buffers and fill the new ones meanwhile. On D3D12 and Vulkan a change to an existing resource only keeps
			its place behind earlier draws on the thread that last drew, set a target or dispatched, so a thread that
			takes over does one of these first.
			\return False if failed. */
			virtual bool beginScene(bool backBuffer = true, bool zBuffer = true,
				SColor color = SColor(255, 0, 0, 0),
				const SExposedVideoData& videoData = SExposedVideoData(),
				core::rect<s32>* sourceRect = 0) = 0;

			//! Presents the rendered image to the screen.
			/** Applications must call this method after performing any
			rendering.
			\return False if failed and true if succeeded. */
			virtual bool endScene() = 0;

			//! Queries the features of the driver.
			/** Returns true if a feature is available
			\param feature Feature to query.
			\return True if the feature is available, false if not. */
			virtual bool queryFeature(E_VIDEO_DRIVER_FEATURE feature) const = 0;

			//! Disable a feature of the driver.
			/** Can also be used to enable the features again. It is not
			possible to enable unsupported features this way, though.
			\param feature Feature to disable.
			\param flag When true the feature is disabled, otherwise it is enabled. */
			virtual void disableFeature(E_VIDEO_DRIVER_FEATURE feature, bool flag = true) = 0;

			//! Get attributes of the actual video driver
			/** The following names can be queried for the given types:
			MaxTextures (int) The maximum number of simultaneous textures supported by the driver. This can be less than the supported number of textures of the driver. Use _IRR_MATERIAL_MAX_TEXTURES_ to adapt the number.
			MaxSupportedTextures (int) The maximum number of simultaneous textures supported by the fixed function pipeline of the (hw) driver. The actual supported number of textures supported by the engine can be lower.
			MaxLights (int) Number of hardware lights supported in the fixed function pipieline of the driver, typically 6-8. Use light manager or deferred shading for more.
			MaxAnisotropy (int) Number of anisotropy levels supported for filtering. At least 1, max is typically at 16 or 32.
			MaxUserClipPlanes (int) Number of additional clip planes, which can be set by the user via dedicated driver methods.
			MaxAuxBuffers (int) Special render buffers, which are currently not really usable inside Irrlicht. Only supported by OpenGL
			MaxMultipleRenderTargets (int) Number of render targets which can be bound simultaneously. Rendering to MRTs is done via shaders.
			MaxIndices (int) Number of indices which can be used in one render call (i.e. one mesh buffer).
			MaxTextureSize (int) Dimension that a texture may have, both in width and height.
			MaxGeometryVerticesOut (int) Number of vertices the geometry shader can output in one pass. Only OpenGL so far.
			MaxTextureLODBias (float) Maximum value for LOD bias. Is usually at around 16, but can be lower on some systems.
			Version (int) Version of the driver. Should be Major*100+Minor
			ShaderLanguageVersion (int) Version of the high level shader language. Should be Major*100+Minor.
			AntiAlias (int) Number of Samples the driver uses for each pixel. 0 and 1 means anti aliasing is off, typical values are 2,4,8,16,32
			ShadingRates (int) Bit n is set when SMaterial::ShadingRate may be E_SHADING_RATE n. 0 or missing without EVDF_VARIABLE_RATE_SHADING.
			ShadingRateTileSize (int) Width and height in pixels of what one texel of SRenderPassDesc::ShadingRateImage covers. 0 or missing without EVDF_SHADING_RATE_IMAGE.
			MaxViews (int) SRenderPassDesc::ViewMask may have the bits below this one. 0 or missing without EVDF_MULTIVIEW.
			MultiviewGeometry (int) 1 if a geometry shader may draw into a pass with a ViewMask, 0 if not.
			MultiviewTessellation (int) The same for hull and domain shaders.
			MaxRayRecursion (int) Highest SRayTracingDesc::MaxRecursion. 0 or missing without EVDF_RAY_TRACING_PIPELINE.
			ShaderModel (int) Highest HLSL shader model user shaders are compiled for, 10*Major+Minor: 66 is 6.6. 60 and more goes with EVDF_SHADER_MODEL_6. Only Direct3D 11, Direct3D 12 and Vulkan.
			*/
			virtual const io::IAttributes& getDriverAttributes() const = 0;

			//! Check if the driver was recently reset.
			/** For d3d devices you will need to recreate the RTTs if the
			driver was reset. Should be queried right after beginScene().
			*/
			virtual bool checkDriverReset() = 0;

			//! Sets transformation matrices.
			/** \param state Transformation type to be set, e.g. view,
			world, or projection.
			\param mat Matrix describing the transformation. */
			virtual void setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat) = 0;

			//! Returns the transformation set by setTransform
			/** \param state Transformation type to query
			\return Matrix describing the transformation. */
			virtual const core::matrix4& getTransform(E_TRANSFORMATION_STATE state) const = 0;

			//! Retrieve the number of image loaders
			/** \return Number of image loaders */
			virtual u32 getImageLoaderCount() const = 0;

			//! Retrieve the given image loader
			/** \param n The index of the loader to retrieve. This parameter is an 0-based
			array index.
			\return A pointer to the specified loader, 0 if the index is incorrect. */
			virtual IImageLoader* getImageLoader(u32 n) = 0;

			//! Retrieve the number of image writers
			/** \return Number of image writers */
			virtual u32 getImageWriterCount() const = 0;

			//! Retrieve the given image writer
			/** \param n The index of the writer to retrieve. This parameter is an 0-based
			array index.
			\return A pointer to the specified writer, 0 if the index is incorrect. */
			virtual IImageWriter* getImageWriter(u32 n) = 0;

			//! Sets a material.
			/** All 3d drawing functions will draw geometry using this material thereafter.
			\param material: Material to be used from now on. */
			virtual void setMaterial(const SMaterial& material) = 0;

			//! Get access to a named texture.
			/** Loads the texture from disk if it is not
			already loaded and generates mipmap levels if desired.
			Texture loading can be influenced using the
			setTextureCreationFlag() method. The texture can be in several
			imageformats, such as BMP, JPG, TGA, PCX, PNG, and PSD.
			\param filename Filename of the texture to be loaded.
			\return Pointer to the texture, or 0 if the texture
			could not be loaded. This pointer should not be dropped. See
			IReferenceCounted::drop() for more information. */
			virtual ITexture* getTexture(const io::path& filename) = 0;

			//! Get access to a named texture.
			/** Loads the texture from disk if it is not
			already loaded and generates mipmap levels if desired.
			Texture loading can be influenced using the
			setTextureCreationFlag() method. The texture can be in several
			imageformats, such as BMP, JPG, TGA, PCX, PNG, and PSD.
			\param file Pointer to an already opened file.
			\return Pointer to the texture, or 0 if the texture
			could not be loaded. This pointer should not be dropped. See
			IReferenceCounted::drop() for more information. */
			virtual ITexture* getTexture(io::IReadFile* file) = 0;

			//! Returns a texture by index
			/** \param index: Index of the texture, must be smaller than
			getTextureCount() Please note that this index might change when
			adding or removing textures
			\return Pointer to the texture, or 0 if the texture was not
			set or index is out of bounds. This pointer should not be
			dropped. See IReferenceCounted::drop() for more information. */
			virtual ITexture* getTextureByIndex(u32 index) = 0;

			//! Load these files, in order, to a texture array
			virtual ITexture* getTexture(const core::array<io::path>& files, E_TEXTURE_TYPE Type) = 0;

			//! Returns amount of textures currently loaded
			/** \return Amount of textures currently loaded */
			virtual u32 getTextureCount() const = 0;

			//! Renames a texture
			/** \param texture Pointer to the texture to rename.
			\param newName New name for the texture. This should be a unique name. */
			virtual void renameTexture(ITexture* texture, const io::path& newName) = 0;

			//! Creates an empty texture of specified size.
			/** \param size: Size of the texture.
			\param name A name for the texture. Later calls to
			getTexture() with this name will return this texture
			\param format Desired color format of the texture. Please note
			that the driver may choose to create the texture in another
			color format. Formats that images cannot have work as well where
			queryTextureFormat() says so, depth formats excepted; fill the
			texture with ITexture::lock().
			\return Pointer to the newly created texture. This pointer
			should not be dropped. See IReferenceCounted::drop() for more
			information. */
			virtual ITexture* addTexture(const core::dimension2d<u32>& size,
				const io::path& name, ECOLOR_FORMAT format = ECF_A8R8G8B8) = 0;

			//! Creates a texture from an IImage.
			/** \param name A name for the texture. Later calls of
			getTexture() with this name will return this texture
			\param image Image the texture is created from.
			\param mipmapData Optional pointer to a set of images which
			build up the whole mipmap set. Must be images of the same color
			type as image. If this parameter is not given, the mipmaps are
			derived from image.
			\return Pointer to the newly created texture. This pointer
			should not be dropped. See IReferenceCounted::drop() for more
			information. */
			virtual ITexture* addTexture(const io::path& name, IImage* image, void* mipmapData = 0) = 0;

			//! Creates an array, cube or volume texture from images, one per slice, face or layer.
			/** All images must share size and format. Compressed (.dds) images keep their own mip
			chains and go straight into the array, with no per-slice texture.
			\param images The slices, in order. Not dropped; the caller may drop them afterwards.
			\param type ETT_2D_ARRAY, ETT_CUBE (6 images), ETT_CUBE_ARRAY (a multiple of 6) or ETT_3D.
			\param name A name for the texture.
			\return Pointer to the created texture or 0 on failure. This pointer
			should not be dropped. See IReferenceCounted::drop() for more
			information. */
			virtual ITexture* addTextureArray(const core::array<IImage*>& images, E_TEXTURE_TYPE type, const io::path& name) = 0;

			//! Adds a new render target texture to the texture cache.
			/** \param size Size of the texture, in pixels. Width and
			height should be a power of two (e.g. 64, 128, 256, 512, ...)
			and it should not be bigger than the backbuffer, because it
			shares the zbuffer with the screen buffer.
			\param name An optional name for the RTT.
			\param format The color format of the render target. Floating point formats are supported.
			An integer format has one sample and one mip level whatever is asked for, is never blended into,
			and is cleared to the values of the clear color itself: red 0 to 255 into the first channel, then
			green, blue and alpha, up to 127 where a channel is 8 bits with a sign.
			\return Pointer to the created texture or 0 if the texture
			could not be created. This pointer should not be dropped. See
			IReferenceCounted::drop() for more information. */
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name = "rt", const ECOLOR_FORMAT format = ECF_UNKNOWN) = 0;

			//! \param arraySlices Number of array slices; ETT_CUBE requires exactly 6. The depth for ETT_3D.
			//! \param type ETT_2D/ETT_2D_ARRAY/ETT_CUBE/ETT_CUBE_ARRAY/ETT_3D; selects how the RTT is viewed.
			//! \param sampleCount Samples per texel, averaged when a shader reads the texture. An array has one.
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices, E_TEXTURE_TYPE type = ETT_2D) {
				return nullptr;
			};

			//! \param mipLevels Mip chain length, 0 for the full chain; ignored where a driver cannot generate mips for the target.
			/** A depth format or ETT_3D gets a chain only when mipLevels is above 1, and no driver generates its
			mips: fill them with setRenderPass(). */
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices, E_TEXTURE_TYPE type, u32 mipLevels) {
				return addRenderTargetTexture(size, name, format, sampleCount, sampleQuality, arraySlices, type);
			};

			//! Copies a whole texture into another of identical size and format, optionally into one
			//! array slice of the destination.
			/** Works for depth textures, which cannot be copied by rendering.
			Neither texture may be bound to the pipeline during the call.
			\param destSlice destination array slice; 0 for an ordinary 2D texture.
			\return True on success, false if unsupported or the two do not match. */
			virtual bool copyTexture(ITexture* dest, ITexture* source, u32 destSlice = 0) {
				return false;
			};

			//! Creates an ETT_3D texture with mipLevels mips, writable per mip through bindComputeTexture(..., true, mip) and sampleable afterward; 0 if unsupported.
			virtual ITexture* addUAVTexture3D(const core::vector3d<u32>& size,
				const io::path& name = "uav3d", const ECOLOR_FORMAT format = ECF_A8R8G8B8, u32 mipLevels = 1) {
				return nullptr;
			};

			//! Creates a texture a compute shader can write to via dispatchComputeShaderToTexture,
			//! and that can also be sampled normally afterward (e.g. FFT-generated displacement/
			//! normal maps). \return Pointer to the created texture or 0 if it could not be
			//! created; not dropped by the caller (same ownership rule as addRenderTargetTexture).
			virtual ITexture* addUAVTexture(const core::dimension2d<u32>& size,
				const io::path& name = "uav", const ECOLOR_FORMAT format = ECF_A32B32G32R32F) {
				return nullptr;
			};


			//! Removes a texture from the texture cache and deletes it.
			/** This method can free a lot of memory!
			Please note that after calling this, the pointer to the
			ITexture may no longer be valid, if it was not grabbed before
			by other parts of the engine for storing it longer. So it is a
			good idea to set all materials which are using this texture to
			0 or another texture first.
			\param texture Texture to delete from the engine cache. */
			virtual void removeTexture(ITexture* texture) = 0;

			//! Removes all textures from the texture cache and deletes them.
			/** This method can free a lot of memory!
			Please note that after calling this, the pointer to the
			ITexture may no longer be valid, if it was not grabbed before
			by other parts of the engine for storing it longer. So it is a
			good idea to set all materials which are using this texture to
			0 or another texture first. */
			virtual void removeAllTextures() = 0;

			virtual std::shared_ptr<IHardwareBuffer> createHardwareBuffer(scene::IIndexBuffer* indexBuffer) = 0;

			virtual std::shared_ptr<IHardwareBuffer> createHardwareBuffer(scene::IVertexBuffer* vertexBuffer) = 0;

			virtual std::shared_ptr<IHardwareBuffer> createHardwareBuffer(scene::IComputeBuffer* computeBuffer) = 0;

			//! Create occlusion query.
			/** Use node for identification and mesh for occlusion test. */
			virtual void addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node,
				const scene::IMesh* mesh = 0) = 0;

			//! Remove occlusion query.
			virtual void removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node) = 0;

			//! Remove all occlusion queries.
			virtual void removeAllOcclusionQueries() = 0;

			//! Run occlusion query. Draws mesh stored in query.
			/** If the mesh shall not be rendered visible, use
			overrideMaterial to disable the color and depth buffer. */
			virtual void runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible = false) = 0;

			//! Run all occlusion queries. Draws all meshes stored in queries.
			/** If the meshes shall not be rendered visible, use
			overrideMaterial to disable the color and depth buffer. */
			virtual void runAllOcclusionQueries(bool visible = false) = 0;

			//! Update occlusion query. Retrieves results from GPU.
			/** If the query shall not block, set the flag to false.
			Update might not occur in this case, though */
			virtual void updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block = true) = 0;

			//! Update all occlusion queries. Retrieves results from GPU.
			/** If the query shall not block, set the flag to false.
			Update might not occur in this case, though */
			virtual void updateAllOcclusionQueries(bool block = true) = 0;

			//! Return query result.
			/** Return value is the number of visible pixels/fragments.
			The value is a safe approximation, i.e. can be larger than the
			actual value of pixels. */
			virtual u32 getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const = 0;

			//! Create a named GPU timer. EVDF_GPU_TIMER.
			virtual void addGpuTimer(const core::stringc& name) = 0;

			//! Remove a GPU timer.
			virtual void removeGpuTimer(const core::stringc& name) = 0;

			//! Remove all GPU timers.
			virtual void removeAllGpuTimers() = 0;

			//! Start timing name. Must be matched by endGpuTimer() the same frame.
			virtual void beginGpuTimer(const core::stringc& name) = 0;

			//! Stop timing name.
			virtual void endGpuTimer(const core::stringc& name) = 0;

			//! Update timer. Retrieves its result from the GPU.
			/** If the query shall not block, set the flag to false.
			Update might not occur in this case, though */
			virtual void updateGpuTimer(const core::stringc& name, bool block = true) = 0;

			//! Update all GPU timers. Retrieves results from GPU.
			/** If the query shall not block, set the flag to false.
			Update might not occur in this case, though */
			virtual void updateAllGpuTimers(bool block = true) = 0;

			//! Return query result, in milliseconds of GPU time.
			/** Value is for the most recently completed frame, lagging the way
			getOcclusionQueryResult() does. */
			virtual f32 getGpuTimerResult(const core::stringc& name) const = 0;

			//! Open a named event group shown by GPU capture tools. Must be matched by endDebugEvent().
			virtual void beginDebugEvent(const core::stringc& name) = 0;

			//! Close the innermost event group opened by beginDebugEvent().
			virtual void endDebugEvent() = 0;

			//! True while a capture tool is attached, so callers can skip building labels.
			virtual bool areDebugEventsActive() const = 0;

			//! Sets a boolean alpha channel on the texture based on a color key.
			/** This makes the texture fully transparent at the texels where
			this color key can be found when using for example draw2DImage
			with useAlphachannel==true.  The alpha of other texels is not modified.
			\param texture Texture whose alpha channel is modified.
			\param color Color key color. Every texel with this color will
			become fully transparent as described above. Please note that the
			colors of a texture may be converted when loading it, so the
			color values may not be exactly the same in the engine and for
			example in picture edit programs. To avoid this problem, you
			could use the makeColorKeyTexture method, which takes the
			position of a pixel instead a color value.
			\param zeroTexels \deprecated If set to true, then any texels that match
			the color key will have their color, as well as their alpha, set to zero
			(i.e. black). This behavior matches the legacy (buggy) behavior prior
			to release 1.5 and is provided for backwards compatibility only.
			This parameter may be removed by Irrlicht 1.9. */
			virtual void makeColorKeyTexture(video::ITexture* texture,
				video::SColor color,
				bool zeroTexels = false) const = 0;

			//! Sets a boolean alpha channel on the texture based on the color at a position.
			/** This makes the texture fully transparent at the texels where
			the color key can be found when using for example draw2DImage
			with useAlphachannel==true.  The alpha of other texels is not modified.
			\param texture Texture whose alpha channel is modified.
			\param colorKeyPixelPos Position of a pixel with the color key
			color. Every texel with this color will become fully transparent as
			described above.
			\param zeroTexels \deprecated If set to true, then any texels that match
			the color key will have their color, as well as their alpha, set to zero
			(i.e. black). This behavior matches the legacy (buggy) behavior prior
			to release 1.5 and is provided for backwards compatibility only.
			This parameter may be removed by Irrlicht 1.9. */
			virtual void makeColorKeyTexture(video::ITexture* texture,
				core::position2d<s32> colorKeyPixelPos,
				bool zeroTexels = false) const = 0;

			//! Creates a normal map from a height map texture.
			/** If the target texture has 32 bit, the height value is
			stored in the alpha component of the texture as addition. This
			value is used by the video::EMT_PARALLAX_MAP_SOLID material and
			similar materials.
			\param texture Texture whose alpha channel is modified.
			\param amplitude Constant value by which the height
			information is multiplied.*/
			virtual void makeNormalMapTexture(video::ITexture* texture, f32 amplitude = 1.0f) const = 0;

			//! Sets a new render target. (this prototype will be removed in future)
			/** This will only work if the driver supports the
			EVDF_RENDER_TO_TARGET feature, which can be queried with
			queryFeature(). Usually, rendering to textures is done in this
			way:
			\code
			// create render target
			ITexture* target = driver->addRenderTargetTexture(core::dimension2d<u32>(128,128), "rtt1");

			// ...

			driver->setRenderTarget(target); // set render target
			// .. draw stuff here
			driver->setRenderTarget(0); // set previous render target
			\endcode
			Please note that you cannot render 3D or 2D geometry with a
			render target as texture on it when you are rendering the scene
			into this render target at the same time. It is usually only
			possible to render into a texture between the
			IVideoDriver::beginScene() and endScene() method calls.
			\param texture New render target. Must be a texture created with
			IVideoDriver::addRenderTargetTexture(). If set to 0, it sets
			the previous render target which was set before the last
			setRenderTarget() call.
			\param clearBackBuffer Clears the backbuffer of the render
			target with the color parameter
			\param clearZBuffer Clears the zBuffer of the rendertarget.
			Note that because the frame buffer may share the zbuffer with
			the rendertarget, its zbuffer might be partially cleared too
			by this.
			\param color The background color for the render target.
			\return True if sucessful and false if not. */
			virtual bool setRenderTarget(video::ITexture* texture,
				bool clearBackBuffer = true, bool clearZBuffer = true,
				SColor color = video::SColor(0, 0, 0, 0),
				video::ITexture* depthStencil = 0) = 0;

			//! Sets a new render target.
			virtual bool setRenderTarget(video::ITexture* texture,
				video::ITexture* depthStencil,
				bool clearBackBuffer = true, bool clearZBuffer = true,
				SColor color = video::SColor(0, 0, 0, 0))
			{
				return setRenderTarget(texture, clearBackBuffer, clearZBuffer, color, depthStencil);
			}

			//! Sets new multiple render targets. (this prototype will be removed in future)
			virtual bool setRenderTarget(const core::array<video::IRenderTarget>& texture,
				const core::array<bool>& clearBackBuffer, bool clearZBuffer = true,
				SColor color = video::SColor(0, 0, 0, 0),
				video::ITexture* depthStencil = 0) = 0;

			//! Sets new multiple render targets.
			virtual bool setRenderTarget(const core::array<video::IRenderTarget>& texture,
				video::ITexture* depthStencil,
				core::array<bool>& clearBackBuffer, bool clearZBuffer = true,
				SColor color = video::SColor(0, 0, 0, 0))
			{
				return setRenderTarget(texture, clearBackBuffer, clearZBuffer, color, depthStencil);
			}

			//! set or reset special render targets
			/** This method enables access to special color buffers such as
			stereoscopic buffers or auxiliary buffers.
			\param target Enum value for the render target
			\param clearTarget Clears the target buffer with the color
			parameter
			\param clearZBuffer Clears the zBuffer of the rendertarget.
			Note that because the main frame buffer may share the zbuffer with
			the rendertarget, its zbuffer might be partially cleared too
			by this.
			\param color The background color for the render target.
			\return True if sucessful and false if not. */
			virtual bool setRenderTarget(E_RENDER_TARGET target, bool clearTarget = true,
				bool clearZBuffer = true,
				SColor color = video::SColor(0, 0, 0, 0)) = 0;

			//! set StreamOutput buffer 
			/** How many vertices drawMeshBuffer() takes from a captured buffer differs: what was captured on
			D3D11 (not points, nor indexed or instanced) and Vulkan, else IVertexBuffer::getVertexCount(). Where
			it matters, capture with setStreamOutputBuffers() and draw the count of getStreamOutputResult() with
			drawMeshBufferRange(). */
			virtual bool setStreamOutputBuffer(scene::IVertexBuffer* buffer) = 0;

			//! Sets a new viewport.
			/** Every rendering operation is done into this new area.
			\param area: Rectangle defining the new area of rendering
			operations. */
			virtual void setViewPort(const core::rect<s32>& area) = 0;

			//! Gets the area of the current viewport.
			/** \return Rectangle of the current viewport. */
			virtual const core::rect<s32>& getViewPort() const = 0;

			//! Draws a vertex primitive list in 2d
			/** Compared to the general (3d) version of this method, this
			one sets up a 2d render mode, and uses only x and y of vectors.
			Note that, depending on the index type, some vertices might be
			not accessible through the index list. The limit is at 65535
			vertices for 16bit indices. Please note that currently not all
			primitives are available for all drivers, and some might be
			emulated via triangle renders. This function is not available
			for the sw drivers.
			\param vertices Pointer to array of vertices.
			\param vertexCount Amount of vertices in the array.
			\param indexList Pointer to array of indices. These define the
			vertices used for each primitive. Depending on the type,
			indices are interpreted as single objects (for point like
			primitives), pairs (for lines), triplets (for triangles), or
			quads.
			\param primCount Amount of Primitives
			\param vType Vertex type, e.g. video::EVT_STANDARD for S3DVertex.
			\param type Primitive type, e.g. scene::EPT_TRIANGLE_FAN for a triangle fan.
			\param iType Index type, e.g. video::EIT_16BIT for 16bit indices. */
			virtual void draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount,
				const void* indexList, u32 primCount,
				E_VERTEX_TYPE vType = EVT_STANDARD,
				scene::E_PRIMITIVE_TYPE pType = scene::EPT_TRIANGLES,
				E_INDEX_TYPE iType = EIT_16BIT) = 0;

			//! Draws a 3d line.
			/** For some implementations, this method simply calls
			drawVertexPrimitiveList for some triangles.
			Note that the line is drawn using the current transformation
			matrix and material. So if you need to draw the 3D line
			independently of the current transformation, use
			\code
			driver->setMaterial(someMaterial);
			driver->setTransform(video::ETS_WORLD, core::IdentityMatrix);
			\endcode
			for some properly set up material before drawing the line.
			Some drivers support line thickness set in the material.
			\param start Start of the 3d line.
			\param end End of the 3d line.
			\param color Color of the line. */
			virtual void draw3DLine(const core::vector3df& start,
				const core::vector3df& end, SColor color = SColor(255, 255, 255, 255)) = 0;

			//! Draws a 3d triangle.
			/** This method calls drawVertexPrimitiveList for some triangles.
			This method works with all drivers because it simply calls
			drawVertexPrimitiveList, but it is hence not very fast.
			Note that the triangle is drawn using the current
			transformation matrix and material. So if you need to draw it
			independently of the current transformation, use
			\code
			driver->setMaterial(someMaterial);
			driver->setTransform(video::ETS_WORLD, core::IdentityMatrix);
			\endcode
			for some properly set up material before drawing the triangle.
			\param triangle The triangle to draw.
			\param color Color of the line. */
			virtual void draw3DTriangle(const core::triangle3df& triangle,
				SColor color = SColor(255, 255, 255, 255)) = 0;

			//! Draws a 3d axis aligned box.
			/** This method simply calls draw3DLine for the edges of the
			box. Note that the box is drawn using the current transformation
			matrix and material. So if you need to draw it independently of
			the current transformation, use
			\code
			driver->setMaterial(someMaterial);
			driver->setTransform(video::ETS_WORLD, core::IdentityMatrix);
			\endcode
			for some properly set up material before drawing the box.
			\param box The axis aligned box to draw
			\param color Color to use while drawing the box. */
			virtual void draw3DBox(const core::aabbox3d<f32>& box,
				SColor color = SColor(255, 255, 255, 255)) = 0;

			//! Draws a 2d image without any special effects
			/** \param texture Pointer to texture to use.
			\param destPos Upper left 2d destination position where the
			image will be drawn. */
			virtual void draw2DImage(const video::ITexture* texture,
				const core::position2d<s32>& destPos) = 0;

			//! Draws a 2d image using a color
			/** (if color is other than
			Color(255,255,255,255)) and the alpha channel of the texture.
			\param texture Texture to be drawn.
			\param destPos Upper left 2d destination position where the
			image will be drawn.
			\param sourceRect Source rectangle in the image.
			\param clipRect Pointer to rectangle on the screen where the
			image is clipped to.
			If this pointer is NULL the image is not clipped.
			\param color Color with which the image is drawn. If the color
			equals Color(255,255,255,255) it is ignored. Note that the
			alpha component is used: If alpha is other than 255, the image
			will be transparent.
			\param useAlphaChannelOfTexture: If true, the alpha channel of
			the texture is used to draw the image.*/
			virtual void draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255), bool useAlphaChannelOfTexture = false) = 0;

			//! Draws a set of 2d images, using a color and the alpha channel of the texture.
			/** The images are drawn beginning at pos and concatenated in
			one line. All drawings are clipped against clipRect (if != 0).
			The subtextures are defined by the array of sourceRects and are
			chosen by the indices given.
			\param texture Texture to be drawn.
			\param pos Upper left 2d destination position where the image
			will be drawn.
			\param sourceRects Source rectangles of the image.
			\param indices List of indices which choose the actual
			rectangle used each time.
			\param kerningWidth Offset to Position on X
			\param clipRect Pointer to rectangle on the screen where the
			image is clipped to.
			If this pointer is 0 then the image is not clipped.
			\param color Color with which the image is drawn.
			Note that the alpha component is used. If alpha is other than
			255, the image will be transparent.
			\param useAlphaChannelOfTexture: If true, the alpha channel of
			the texture is used to draw the image. */
			virtual void draw2DImageBatch(const video::ITexture* texture,
				const core::position2d<s32>& pos,
				const core::array<core::rect<s32> >& sourceRects,
				const core::array<s32>& indices,
				s32 kerningWidth = 0,
				const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255),
				bool useAlphaChannelOfTexture = false) = 0;

			//! Draws a set of 2d images, using a color and the alpha channel of the texture.
			/** All drawings are clipped against clipRect (if != 0).
			The subtextures are defined by the array of sourceRects and are
			positioned using the array of positions.
			\param texture Texture to be drawn.
			\param positions Array of upper left 2d destinations where the
			images will be drawn.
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
				bool useAlphaChannelOfTexture = false) = 0;

			//! Draws a part of the texture into the rectangle. Note that colors must be an array of 4 colors if used.
			/** Suggested and first implemented by zola.
			\param texture The texture to draw from
			\param destRect The rectangle to draw into
			\param sourceRect The rectangle denoting a part of the texture
			\param clipRect Clips the destination rectangle (may be 0)
			\param colors Array of 4 colors denoting the color values of
			the corners of the destRect
			\param useAlphaChannelOfTexture True if alpha channel will be
			blended. */
			virtual void draw2DImage(const video::ITexture* texture, const core::rect<s32>& destRect,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				const video::SColor* const colors = 0, bool useAlphaChannelOfTexture = false) = 0;

			//! Draws a 2d rectangle.
			/** \param color Color of the rectangle to draw. The alpha
			component will not be ignored and specifies how transparent the
			rectangle will be.
			\param pos Position of the rectangle.
			\param clip Pointer to rectangle against which the rectangle
			will be clipped. If the pointer is null, no clipping will be
			performed. */
			virtual void draw2DRectangle(SColor color, const core::rect<s32>& pos,
				const core::rect<s32>* clip = 0) = 0;

			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
								const irr::core::array < SColor>& color,
								const irr::core::array <core::rect<s32>>* clip = 0) = 0;

			//! Draws a 2d rectangle with a gradient.
			/** \param colorLeftUp Color of the upper left corner to draw.
			The alpha component will not be ignored and specifies how
			transparent the rectangle will be.
			\param colorRightUp Color of the upper right corner to draw.
			The alpha component will not be ignored and specifies how
			transparent the rectangle will be.
			\param colorLeftDown Color of the lower left corner to draw.
			The alpha component will not be ignored and specifies how
			transparent the rectangle will be.
			\param colorRightDown Color of the lower right corner to draw.
			The alpha component will not be ignored and specifies how
			transparent the rectangle will be.
			\param pos Position of the rectangle.
			\param clip Pointer to rectangle against which the rectangle
			will be clipped. If the pointer is null, no clipping will be
			performed. */
			virtual void draw2DRectangle(const core::rect<s32>& pos,
				SColor colorLeftUp, SColor colorRightUp,
				SColor colorLeftDown, SColor colorRightDown,
				const core::rect<s32>* clip = 0) = 0;


			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
				irr::core::array < SColor>& colorLeftUp, irr::core::array < SColor>& colorRightUp,
				irr::core::array < SColor>& colorLeftDown, irr::core::array < SColor>& colorRightDown,
				const irr::core::array <core::rect<s32>>* clip = 0) = 0;

			//! Draws the outline of a 2D rectangle.
			/** \param pos Position of the rectangle.
			\param color Color of the rectangle to draw. The alpha component
			specifies how transparent the rectangle outline will be. */
			virtual void draw2DRectangleOutline(const core::recti& pos,
				SColor color = SColor(255, 255, 255, 255)) = 0;

			//! Draws a 2d line. Both start and end will be included in coloring.
			/** \param start Screen coordinates of the start of the line
			in pixels.
			\param end Screen coordinates of the start of the line in
			pixels.
			\param color Color of the line to draw. */
			virtual void draw2DLine(const core::position2d<s32>& start,
				const core::position2d<s32>& end,
				SColor color = SColor(255, 255, 255, 255)) = 0;

			//! Draws a pixel.
			/** \param x The x-position of the pixel.
			\param y The y-position of the pixel.
			\param color Color of the pixel to draw. */
			virtual void drawPixel(u32 x, u32 y, const SColor& color) = 0;

			//! Draws a non filled concyclic regular 2d polyon.
			/** This method can be used to draw circles, but also
			triangles, tetragons, pentagons, hexagons, heptagons, octagons,
			enneagons, decagons, hendecagons, dodecagon, triskaidecagons,
			etc. I think you'll got it now. And all this by simply
			specifying the vertex count. Welcome to the wonders of
			geometry.
			\param center Position of center of circle (pixels).
			\param radius Radius of circle in pixels.
			\param color Color of the circle.
			\param vertexCount Amount of vertices of the polygon. Specify 2
			to draw a line, 3 to draw a triangle, 4 for tetragons and a lot
			(>10) for nearly a circle. */
			virtual void draw2DPolygon(core::position2d<s32> center,
				f32 radius,
				video::SColor color = SColor(100, 255, 255, 255),
				s32 vertexCount = 10) = 0;

			//! Draws a shadow volume into the stencil buffer.
			/** To draw a stencil shadow, do this: First, draw all geometry.
			Then use this method, to draw the shadow volume. Then, use
			IVideoDriver::drawStencilShadow() to visualize the shadow.
			Please note that the code for the opengl version of the method
			is based on free code sent in by Philipp Dortmann, lots of
			thanks go to him!
			\param triangles Array of 3d vectors, specifying the shadow
			volume.
			\param zfail If set to true, zfail method is used, otherwise
			zpass.
			\param debugDataVisible The debug data that is enabled for this
			shadow node
			*/
			virtual void drawStencilShadowVolume(const core::array<core::vector3df>& triangles, bool zfail = true, u32 debugDataVisible = 0) = 0;

			//! Fills the stencil shadow with color.
			/** After the shadow volume has been drawn into the stencil
			buffer using IVideoDriver::drawStencilShadowVolume(), use this
			to draw the color of the shadow.
			Please note that the code for the opengl version of the method
			is based on free code sent in by Philipp Dortmann, lots of
			thanks go to him!
			\param clearStencilBuffer Set this to false, if you want to
			draw every shadow with the same color, and only want to call
			drawStencilShadow() once after all shadow volumes have been
			drawn. Set this to true, if you want to paint every shadow with
			its own color.
			\param leftUpEdge Color of the shadow in the upper left corner
			of screen.
			\param rightUpEdge Color of the shadow in the upper right
			corner of screen.
			\param leftDownEdge Color of the shadow in the lower left
			corner of screen.
			\param rightDownEdge Color of the shadow in the lower right
			corner of screen. */
			virtual void drawStencilShadow(bool clearStencilBuffer = false,
				video::SColor leftUpEdge = video::SColor(255, 0, 0, 0),
				video::SColor rightUpEdge = video::SColor(255, 0, 0, 0),
				video::SColor leftDownEdge = video::SColor(255, 0, 0, 0),
				video::SColor rightDownEdge = video::SColor(255, 0, 0, 0)) = 0;

			//! Draws a mesh buffer
			/** \param mb Buffer to draw */
			virtual void drawMeshBuffer(const scene::IMeshBuffer* mb) = 0;

			//! Dispatch compute shader
			/** \param groupCount Number of groups to dispatch
			* \param Src Source buffer
			* \param Dst Destination buffer
			*/
			virtual void dispatchComputeShader(const core::vector3d<u32>& groupCount,scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst ) = 0;

			//! Dispatch compute shader, writing into a UAV-bindable texture (see addUAVTexture)
			//! instead of a structured buffer - for results (e.g. FFT displacement/normal maps)
			//! meant to be sampled afterward by ordinary Texture2D/Texture2DArray shader code.
			/** \param groupCount Number of groups to dispatch
			* \param Src Source buffer
			* \param Dst Destination texture, created via addUAVTexture
			*/
			virtual void dispatchComputeShaderToTexture(const core::vector3d<u32>& groupCount,
				scene::IComputeBuffer* Src, ITexture* Dst) {};

			//! Max slots the multi-bind compute path below accepts. Sized from the Bullet3 GPU
			//! pipeline's worst kernel (17 buffers: 12 read + 9 written).
			enum
			{
				EMCS_MAX_COMPUTE_SRV_SLOTS = 16,
				EMCS_MAX_COMPUTE_UAV_SLOTS = 16
			};

			//! Bind a compute buffer to a shader slot for the next dispatchComputeShaderBound().
			/** Bindings persist until unbindComputeResources(); a null buffer clears the slot.
			* \param slot Register index (t# for EHBT_SHADER_RESOURCE, u# for EHBT_COMPUTE)
			* \param buffer Buffer to bind, or 0 to clear the slot
			* \param binding EHBT_SHADER_RESOURCE for a read-only SRV, EHBT_COMPUTE for a UAV
			*
			* On Vulkan the read-only slots also serve the graphics stages where bindGraphicsBuffer() bound
			* nothing. Portable code calls that one for a draw.
			*/
			virtual void bindComputeBuffer(u32 slot, scene::IComputeBuffer* buffer,
				E_HARDWARE_BUFFER_TYPE binding) {};

			//! Bind a texture to a compute shader slot. asUAV requires an addUAVTexture()/addUAVTexture3D() texture; mipSlice picks the UAV mip of a 3D one.
			virtual void bindComputeTexture(u32 slot, ITexture* texture, bool asUAV, u32 mipSlice = 0) {};

			//! Dispatch using whatever bindComputeBuffer()/bindComputeTexture() last bound.
			virtual void dispatchComputeShaderBound(const core::vector3d<u32>& groupCount) {};

			//! Clear every compute binding. Must be called before the slots are reused for
			//! a different resource set, and before any draw call.
			virtual void unbindComputeResources() {};

			//! Make a dispatch's writes to buffer visible to the next dispatch that reads it.
			/** D3D11 issues a UAV barrier; D3D12 a resource-state transition - not the same
			* primitive, which is why chaining dispatches must go through this and not raw calls. */
			virtual void computeBarrier(scene::IComputeBuffer* buffer) {};

			//! computeBarrier() across every currently bound compute resource.
			virtual void computeBarrierAll() {};

			//! Dispatch with the group counts read from a buffer the GPU itself wrote.
			/** Avoids a readback stall when the work size is only known GPU-side (e.g. a
			* broadphase pair count). argBuffer needs EHBF_DRAW_INDIRECT_ARGS, and the 12 bytes at
			* byteOffset are three u32 group counts.
			*/
			virtual void dispatchComputeShaderIndirect(scene::IComputeBuffer* argBuffer, u32 byteOffset) {};

			//! Copy an append/consume buffer's hidden UAV counter into dst.
			/** This is the counter maintained by Append()/Consume(), NOT
			* IComputeBuffer::getStructureCount(), which is the CPU-side element count and knows
			* nothing about what the GPU appended. Feeds dispatchComputeShaderIndirect() without a
			* readback. appendBuffer must have been created with EHBF_COMPUTE_APPEND/CONSUME, and
			* dst must not be a structured buffer: D3D11 ignores the call then.
			*/
			virtual void copyStructureCount(scene::IComputeBuffer* dst, u32 dstByteOffset,
				scene::IComputeBuffer* appendBuffer) {};

			//! Reset an append/consume buffer's hidden counter. Applied on the next bind.
			virtual void resetStructureCount(scene::IComputeBuffer* appendBuffer, u32 value = 0) {};

			//! Draw a mesh buffer instanced, with the instance count read from a buffer the GPU wrote.
			/** The counterpart of dispatchComputeShaderIndirect() for drawing: nothing about the
			* instance set is known CPU-side, so no readback is needed. mb supplies the geometry and a
			* vertex descriptor whose last slot is EIDSR_PER_INSTANCE; instanceBuffer is bound into
			* that slot instead of mb's own, so compute output is drawn without a copy.
			* \param mb Geometry and vertex descriptor
			* \param instanceBuffer Per-instance stream, created with EHBF_VERTEX_ADDITIONAL_BIND
			* \param instanceStride Bytes per instance in that stream
			* \param argBuffer EHBF_DRAW_INDIRECT_ARGS buffer holding the 5 u32
			*        DrawIndexedInstancedIndirect arguments at byteOffset
			* \param byteOffset Offset of those arguments, must be a multiple of 4
			*/
			virtual void drawMeshBufferInstancedIndirect(const scene::IMeshBuffer* mb,
				scene::IComputeBuffer* instanceBuffer, u32 instanceStride,
				scene::IComputeBuffer* argBuffer, u32 byteOffset) {};


			//! Draws normals of a mesh buffer
			/** \param mb Buffer to draw the normals of
			\param length length scale factor of the normals
			\param color Color the normals are rendered with
			*/
			virtual void drawMeshBufferNormals(const scene::IMeshBuffer* mb, f32 length = 10.f, SColor color = 0xffffffff) = 0;

			//! Sets the fog mode.
			/** These are global values attached to each 3d object rendered,
			which has the fog flag enabled in its material.
			\param color Color of the fog
			\param fogType Type of fog used
			\param start Only used in linear fog mode (linearFog=true).
			Specifies where fog starts.
			\param end Only used in linear fog mode (linearFog=true).
			Specifies where fog ends.
			\param density Only used in exponential fog mode
			(linearFog=false). Must be a value between 0 and 1.
			\param pixelFog Set this to false for vertex fog, and true if
			you want per-pixel fog.
			\param rangeFog Set this to true to enable range-based vertex
			fog. The distance from the viewer is used to compute the fog,
			not the z-coordinate. This is better, but slower. This might not
			be available with all drivers and fog settings. */
			virtual void setFog(SColor color = SColor(0, 255, 255, 255),
				E_FOG_TYPE fogType = EFT_FOG_LINEAR,
				f32 start = 50.0f, f32 end = 100.0f, f32 density = 0.01f,
				bool pixelFog = false, bool rangeFog = false) = 0;

			//! Gets the fog mode.
			virtual void getFog(SColor& color, E_FOG_TYPE& fogType,
				f32& start, f32& end, f32& density,
				bool& pixelFog, bool& rangeFog) = 0;

			//! Get the current color format of the color buffer
			/** \return Color format of the color buffer. */
			virtual ECOLOR_FORMAT getColorFormat() const = 0;

			//! Get the size of the screen or render window.
			/** \return Size of screen or render window. */
			virtual const core::dimension2d<u32>& getScreenSize() const = 0;

			//! Get the size of the current render target
			/** This method will return the screen size if the driver
			doesn't support render to texture, or if the current render
			target is the screen.
			\return Size of render target or screen/window */
			virtual const core::dimension2d<u32>& getCurrentRenderTargetSize() const = 0;

			//! Returns current frames per second value.
			/** This value is updated approximately every 1.5 seconds and
			is only intended to provide a rough guide to the average frame
			rate. It is not suitable for use in performing timing
			calculations or framerate independent movement.
			\return Approximate amount of frames per second drawn. */
			virtual s32 getFPS() const = 0;

			//! Returns amount of primitives (mostly triangles) which were drawn in the last frame.
			/** Together with getFPS() very useful method for statistics.
			\param mode Defines if the primitives drawn are accumulated or
			counted per frame.
			\return Amount of primitives drawn in the last frame. */
			virtual u32 getPrimitiveCountDrawn(u32 mode = 0) const = 0;

			//! Deletes all dynamic lights which were previously added with addDynamicLight().
			virtual void deleteAllDynamicLights() = 0;

			//! adds a dynamic light, returning an index to the light
			//! \param light: the light data to use to create the light
			//! \return An index to the light, or -1 if an error occurs
			virtual s32 addDynamicLight(const SLight& light) = 0;

			//! Returns the maximal amount of dynamic lights the device can handle
			/** \return Maximal amount of dynamic lights. */
			virtual u32 getMaximalDynamicLightAmount() const = 0;

			//! Returns amount of dynamic lights currently set
			/** \return Amount of dynamic lights currently set */
			virtual u32 getDynamicLightCount() const = 0;

			//! Returns light data which was previously set by IVideoDriver::addDynamicLight().
			/** \param idx Zero based index of the light. Must be 0 or
			greater and smaller than IVideoDriver::getDynamicLightCount.
			\return Light data. */
			virtual const SLight& getDynamicLight(u32 idx) const = 0;

			//! Turns a dynamic light on or off
			//! \param lightIndex: the index returned by addDynamicLight
			//! \param turnOn: true to turn the light on, false to turn it off
			virtual void turnLightOn(s32 lightIndex, bool turnOn) = 0;

			//! Gets name of this video driver.
			/** \return Returns the name of the video driver, e.g. in case
			of the Direct3D8 driver, it would return "Direct3D 8.1". */
			virtual const wchar_t* getName() const = 0;

			//! Adds an external image loader to the engine.
			/** This is useful if the Irrlicht Engine should be able to load
			textures of currently unsupported file formats (e.g. gif). The
			IImageLoader only needs to be implemented for loading this file
			format. A pointer to the implementation can be passed to the
			engine using this method.
			\param loader Pointer to the external loader created. */
			virtual void addExternalImageLoader(IImageLoader* loader) = 0;

			//! Adds an external image writer to the engine.
			/** This is useful if the Irrlicht Engine should be able to
			write textures of currently unsupported file formats (e.g
			.gif). The IImageWriter only needs to be implemented for
			writing this file format. A pointer to the implementation can
			be passed to the engine using this method.
			\param writer: Pointer to the external writer created. */
			virtual void addExternalImageWriter(IImageWriter* writer) = 0;

			//! Returns the maximum amount of primitives
			/** (mostly vertices) which the device is able to render with
			one drawVertexPrimitiveList call.
			\return Maximum amount of primitives. */
			virtual u32 getMaximalPrimitiveCount() const = 0;

			//! Enables or disables a texture creation flag.
			/** These flags define how textures should be created. By
			changing this value, you can influence for example the speed of
			rendering a lot. But please note that the video drivers take
			this value only as recommendation. It could happen that you
			enable the ETCF_ALWAYS_16_BIT mode, but the driver still creates
			32 bit textures.
			\param flag Texture creation flag.
			\param enabled Specifies if the given flag should be enabled or
			disabled. */
			virtual void setTextureCreationFlag(E_TEXTURE_CREATION_FLAG flag, bool enabled = true) = 0;

			//! Returns if a texture creation flag is enabled or disabled.
			/** You can change this value using setTextureCreationFlag().
			\param flag Texture creation flag.
			\return The current texture creation flag enabled mode. */
			virtual bool getTextureCreationFlag(E_TEXTURE_CREATION_FLAG flag) const = 0;

			//! Creates a software image from a file.
			/** No hardware texture will be created for this image. This
			method is useful for example if you want to read a heightmap
			for a terrain renderer.
			\param filename Name of the file from which the image is
			created.
			\return The created image.
			If you no longer need the image, you should call IImage::drop().
			See IReferenceCounted::drop() for more information. */
			virtual IImage* createImageFromFile(const io::path& filename) = 0;

			//! Creates a software image from a file.
			/** No hardware texture will be created for this image. This
			method is useful for example if you want to read a heightmap
			for a terrain renderer.
			\param file File from which the image is created.
			\return The created image.
			If you no longer need the image, you should call IImage::drop().
			See IReferenceCounted::drop() for more information. */
			virtual IImage* createImageFromFile(io::IReadFile* file) = 0;

			//! Writes the provided image to a file.
			/** Requires that there is a suitable image writer registered
			for writing the image.
			\param image Image to write.
			\param filename Name of the file to write.
			\param param Control parameter for the backend (e.g. compression
			level).
			\return True on successful write. */
			virtual bool writeImageToFile(IImage* image, const io::path& filename, u32 param = 0) = 0;

			//! Writes the provided image to a file.
			/** Requires that there is a suitable image writer registered
			for writing the image.
			\param image Image to write.
			\param file  An already open io::IWriteFile object. The name
			will be used to determine the appropriate image writer to use.
			\param param Control parameter for the backend (e.g. compression
			level).
			\return True on successful write. */
			virtual bool writeImageToFile(IImage* image, io::IWriteFile* file, u32 param = 0) = 0;

			//! Creates a software image from a byte array.
			/** No hardware texture will be created for this image. This
			method is useful for example if you want to read a heightmap
			for a terrain renderer.
			\param format Desired color format of the texture
			\param size Desired size of the image
			\param data A byte array with pixel color information
			\param ownForeignMemory If true, the image will use the data
			pointer directly and own it afterwards. If false, the memory
			will by copied internally.
			\param deleteMemory Whether the memory is deallocated upon
			destruction.
			\return The created image.
			If you no longer need the image, you should call IImage::drop().
			See IReferenceCounted::drop() for more information. */
			virtual IImage* createImageFromData(ECOLOR_FORMAT format,
				const core::dimension2d<u32>& size, void* data,
				bool ownForeignMemory = false,
				bool deleteMemory = true) = 0;

			//! Creates an empty software image.
			/**
			\param format Desired color format of the image.
			\param size Size of the image to create.
			\return The created image.
			If you no longer need the image, you should call IImage::drop().
			See IReferenceCounted::drop() for more information. */
			virtual IImage* createImage(ECOLOR_FORMAT format, const core::dimension2d<u32>& size) = 0;

			//! Creates a software image by converting it to given format from another image.
			/** \deprecated Create an empty image and use copyTo(). This method may be removed by Irrlicht 1.9.
			\param format Desired color format of the image.
			\param imageToCopy Image to copy to the new image.
			\return The created image.
			If you no longer need the image, you should call IImage::drop().
			See IReferenceCounted::drop() for more information. */
			_IRR_DEPRECATED_ virtual IImage* createImage(ECOLOR_FORMAT format, IImage* imageToCopy) = 0;

			//! Creates a software image from a part of another image.
			/** \deprecated Create an empty image and use copyTo(). This method may be removed by Irrlicht 1.9.
			\param imageToCopy Image to copy to the new image in part.
			\param pos Position of rectangle to copy.
			\param size Extents of rectangle to copy.
			\return The created image.
			If you no longer need the image, you should call IImage::drop().
			See IReferenceCounted::drop() for more information. */
			_IRR_DEPRECATED_ virtual IImage* createImage(IImage* imageToCopy,
				const core::position2d<s32>& pos,
				const core::dimension2d<u32>& size) = 0;

			//! Creates a software image from a part of a texture.
			/** 0 for a block compressed texture: an image has no rows of blocks. ITexture::lock() reads those.
			\param texture Texture to copy to the new image in part.
			\param pos Position of rectangle to copy.
			\param size Extents of rectangle to copy.
			\return The created image.
			If you no longer need the image, you should call IImage::drop().
			See IReferenceCounted::drop() for more information. */
			virtual IImage* createImage(ITexture* texture,
				const core::position2d<s32>& pos,
				const core::dimension2d<u32>& size) = 0;

			//! Event handler for resize events. Only used by the engine internally.
			/** Used to notify the driver that the window was resized.
			Usually, there is no need to call this method. */
			virtual void OnResize(const core::dimension2d<u32>& size) = 0;

			//! Adds a new material renderer to the video device.
			/** Use this method to extend the VideoDriver with new material
			types. To extend the engine using this method do the following:
			Derive a class from IMaterialRenderer and override the methods
			you need. For setting the right renderstates, you can try to
			get a pointer to the real rendering device using
			IVideoDriver::getExposedVideoData(). Add your class with
			IVideoDriver::addMaterialRenderer(). To use an object being
			displayed with your new material, set the MaterialType member of
			the SMaterial struct to the value returned by this method.
			If you simply want to create a new material using vertex and/or
			pixel shaders it would be easier to use the
			video::IGPUProgrammingServices interface which you can get
			using the getGPUProgrammingServices() method.
			\param renderer A pointer to the new renderer.
			\param name Optional name for the material renderer entry.
			\return The number of the material type which can be set in
			SMaterial::MaterialType to use the renderer. -1 is returned if
			an error occured. For example if you tried to add an material
			renderer to the software renderer or the null device, which do
			not accept material renderers. */
			virtual s32 addMaterialRenderer(IMaterialRenderer* renderer, const c8* name = 0) = 0;

			//! Get access to a material renderer by index.
			/** \param idx Id of the material renderer. Can be a value of
			the E_MATERIAL_TYPE enum or a value which was returned by
			addMaterialRenderer().
			\return Pointer to material renderer or null if not existing. */
			virtual IMaterialRenderer* getMaterialRenderer(u32 idx) = 0;

			//! Gives a material shader constants of its own, all 0. See SMaterial::Constants.
			/** \param material Its MaterialType is that of a material with shaders.
			\return False if the type has no shaders of the application, or the driver no such constants. The material then
			has none. */
			bool createMaterialConstants(SMaterial& material)
			{
				IMaterialRenderer* const renderer = getMaterialRenderer((u32)material.MaterialType);
				material.Constants = SMaterialConstants(renderer ? renderer->getConstantLayout() : std::shared_ptr<const SShaderConstantLayout>());
				return !material.Constants.empty();
			}

			//! Get amount of currently available material renderers.
			/** \return Amount of currently available material renderers. */
			virtual u32 getMaterialRendererCount() const = 0;

			//! Get name of a material renderer
			/** This string can, e.g., be used to test if a specific
			renderer already has been registered/created, or use this
			string to store data about materials: This returned name will
			be also used when serializing materials.
			\param idx Id of the material renderer. Can be a value of the
			E_MATERIAL_TYPE enum or a value which was returned by
			addMaterialRenderer().
			\return String with the name of the renderer, or 0 if not
			exisiting */
			virtual const c8* getMaterialRendererName(u32 idx) const = 0;

			//! Sets the name of a material renderer.
			/** Will have no effect on built-in material renderers.
			\param idx: Id of the material renderer. Can be a value of the
			E_MATERIAL_TYPE enum or a value which was returned by
			addMaterialRenderer().
			\param name: New name of the material renderer. */
			virtual void setMaterialRendererName(s32 idx, const c8* name) = 0;

			//! Creates material attributes list from a material
			/** This method is useful for serialization and more.
			Please note that the video driver will use the material
			renderer names from getMaterialRendererName() to write out the
			material type name, so they should be set before.
			\param material The material to serialize.
			\param options Additional options which might influence the
			serialization.
			\return The io::IAttributes container holding the material
			properties. */
			virtual io::IAttributes* createAttributesFromMaterial(const video::SMaterial& material,
				io::SAttributeReadWriteOptions* options = 0) = 0;

			//! Fills an SMaterial structure from attributes.
			/** Please note that for setting material types of the
			material, the video driver will need to query the material
			renderers for their names, so all non built-in materials must
			have been created before calling this method.
			\param outMaterial The material to set the properties for.
			\param attributes The attributes to read from. */
			virtual void fillMaterialStructureFromAttributes(video::SMaterial& outMaterial, io::IAttributes* attributes) = 0;

			//! Returns driver and operating system specific data about the IVideoDriver.
			/** This method should only be used if the engine should be
			extended without having to modify the source of the engine.
			\return Collection of device dependent pointers. */
			virtual const SExposedVideoData& getExposedVideoData() = 0;

			//! Get type of video driver
			/** \return Type of driver. */
			virtual E_DRIVER_TYPE getDriverType() const = 0;

			//! Gets the IGPUProgrammingServices interface.
			/** \return Pointer to the IGPUProgrammingServices. Returns 0
			if the video driver does not support this. For example the
			Software driver and the Null driver will always return 0. */
			virtual IGPUProgrammingServices* getGPUProgrammingServices() = 0;

			//! Returns a pointer to the mesh manipulator.
			virtual scene::IMeshManipulator* getMeshManipulator() = 0;

			//! Clears the ZBuffer.
			/** Note that you usually need not to call this method, as it
			is automatically done in IVideoDriver::beginScene() or
			IVideoDriver::setRenderTarget() if you enable zBuffer. But if
			you have to render some special things, you can clear the
			zbuffer during the rendering process with this method any time.
			*/
			virtual void clearZBuffer() = 0;

			//! Make a screenshot of the last rendered frame.
			/** \return An image created from the last rendered frame. */
			virtual IImage* createScreenShot(video::ECOLOR_FORMAT format = video::ECF_UNKNOWN, video::E_RENDER_TARGET target = video::ERT_FRAME_BUFFER) = 0;

			//! Check if the image is already loaded.
			/** Works similar to getTexture(), but does not load the texture
			if it is not currently loaded.
			\param filename Name of the texture.
			\return Pointer to loaded texture, or 0 if not found. */
			virtual video::ITexture* findTexture(const io::path& filename) = 0;

			//! Set or unset a clipping plane.
			/** There are at least 6 clipping planes available for the user
			to set at will.
			\param index The plane index. Must be between 0 and
			MaxUserClipPlanes.
			\param plane The plane itself.
			\param enable If true, enable the clipping plane else disable
			it.
			\return True if the clipping plane is usable. */
			virtual bool setClipPlane(u32 index, const core::plane3df& plane, bool enable = false) = 0;

			//! Enable or disable a clipping plane.
			/** There are at least 6 clipping planes available for the user
			to set at will.
			\param index The plane index. Must be between 0 and
			MaxUserClipPlanes.
			\param enable If true, enable the clipping plane else disable
			it. */
			virtual void enableClipPlane(u32 index, bool enable) = 0;

			//! Set the minimum number of vertices for which a hw buffer will be created
			/** \param count Number of vertices to set as minimum. */
			virtual void setMinHardwareBufferVertexCount(u32 count) = 0;

			//! Get the global Material, which might override local materials.
			/** Depending on the enable flags, values from this Material
			are used to override those of local materials of some
			meshbuffer being rendered.
			\return Reference to the Override Material. */
			virtual SOverrideMaterial& getOverrideMaterial() = 0;

			//! Get the 2d override material for altering its values
			/** The 2d override materual allows to alter certain render
			states of the 2d methods. Not all members of SMaterial are
			honored, especially not MaterialType and Textures. Moreover,
			the zbuffer is always ignored, and lighting is always off. All
			other flags can be changed, though some might have to effect
			in most cases.
			Please note that you have to enable/disable this effect with
			enableInitMaterial2D(). This effect is costly, as it increases
			the number of state changes considerably. Always reset the
			values when done.
			\return Material reference which should be altered to reflect
			the new settings.
			*/
			virtual SMaterial& getMaterial2D() = 0;

			//! Enable the 2d override material
			/** \param enable Flag which tells whether the material shall be
			enabled or disabled. */
			virtual void enableMaterial2D(bool enable = true) = 0;

			//! Get the graphics card vendor name.
			virtual core::stringc getVendorInfo() = 0;

			//! Only used by the engine internally.
			/** The ambient color is set in the scene manager, see
			scene::ISceneManager::setAmbientLight().
			\param color New color of the ambient light. */
			virtual void setAmbientLight(const SColorf& color) = 0;

			//! Only used by the engine internally.
			/** Passes the global material flag AllowZWriteOnTransparent.
			Use the SceneManager attribute to set this value from your app.
			\param flag Default behavior is to disable ZWrite, i.e. false. */
			virtual void setAllowZWriteOnTransparent(bool flag) = 0;

			//! Get the maximum texture size supported.
			virtual core::dimension2du getMaxTextureSize() const = 0;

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
				void* dP, ECOLOR_FORMAT dF) const = 0;

			virtual IVertexDescriptor* addVertexDescriptor(const core::stringc& pName) = 0;

			virtual IVertexDescriptor* getVertexDescriptor(u32 id) const = 0;

			virtual IVertexDescriptor* getVertexDescriptor(const core::stringc& pName) const = 0;

			virtual u32 getVertexDescriptorCount() const = 0;

			//! Binds one array slice of a render-target array as the current render target.
			/** Rendering into a slice, rather than copying into it, makes the source texture's
			format irrelevant -- the blit converts. Restore with the usual setRenderTarget(0).
			Declared LAST on purpose: inserting a virtual mid-class shifts every slot after it, and
			anything linking Irrlicht without rebuilding then calls through the wrong ones.
			\param texture the render-target array
			\param arraySlice slice to draw into
			\return True if bound, false if unsupported or the slice does not exist. */
			virtual bool setRenderTargetSlice(video::ITexture* texture, u32 arraySlice,
				bool clearTarget = true, SColor color = video::SColor(0, 0, 0, 0)) {
				return false;
			};

			//! Staging copies a compute buffer can keep in flight for tryReadComputeBuffer().
			enum
			{
				EMCS_MAX_READBACK_SLOTS = 4
			};

			//! Queue a GPU->staging copy of buffer into readback slot; returns without waiting.
			/** Poll it with tryReadComputeBuffer(). Double-buffer by alternating slot per frame so
			the copy a frame old is read while this frame's is still in flight. Appended LAST on
			purpose, see setRenderTargetSlice.
			\return False if unsupported or the buffer has no device copy yet. */
			virtual bool beginComputeReadback(scene::IComputeBuffer* buffer, u32 slot) { return false; };

			//! Copy a queued readback into dst once the GPU is done with it.
			/** wait=false never stalls: it returns false while the copy is still in flight and dst
			is left untouched. wait=true blocks like lock(true) does.
			\return True if dst was filled. */
			virtual bool tryReadComputeBuffer(scene::IComputeBuffer* buffer, u32 slot, void* dst,
				u32 bytes, bool wait) { return false; };

			// ---------------------------------------------------------------------------------
			// The D3D11.x feature set of doc/d3d11-feature-api.md, appended in one block for the
			// vtable reason given at setRenderTargetSlice(). Every entry has a default body; a
			// driver that does not implement one reports the matching EVDF_* value absent, and a
			// call on such a driver logs once and does nothing.
			// ---------------------------------------------------------------------------------

			//! Honour the per-target blend and colour mask of IRenderTarget on setRenderTarget(array).
			/** Off by default: every bound target follows the material's blend state and colour
			mask, which is what the D3D11 driver has always done in practice (the per-target values
			were lost at the next material change). When on, slot 0 still follows the material and
			slots 1..7 use their IRenderTarget entry, on every driver that reports EVDF_MRT_BLEND /
			EVDF_MRT_COLOR_MASK. Takes effect at the next setRenderTarget(array).
			SMaterial::setTargetBlend() needs no call to this and wins over the blend of the entry, and
			SMaterial::setTargetColorMask() counts on top of its mask. */
			virtual void setPerTargetBlend(bool enable) {}
			virtual bool getPerTargetBlend() const { return false; }

			//! Bind a compute buffer as a UAV of the pixel stage (register u<slot>). EVDF_PIXEL_SHADER_UAV.
			/** buffer needs EHBF_COMPUTE_RAW/STRUCTURED/APPEND/CONSUME. 0 clears the slot. Bindings
			persist across draws until unbindPixelShaderResources(). A slot below the number of bound
			render targets is refused (logged) on every driver: D3D11 shares one slot space between
			render targets and pixel-stage UAVs, and the other drivers keep that rule for parity.
			resetStructureCount()/copyStructureCount()/computeBarrier() and the readback API apply to
			a buffer bound here exactly as to one bound to the compute stage. */
			virtual bool bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer) { return false; }

			//! Bind an addUAVTexture() texture as a UAV of the pixel stage (register u<slot>).
			virtual bool bindPixelShaderTexture(u32 slot, ITexture* texture) { return false; }

			//! Clear every pixel-stage UAV binding. Must precede any use of those resources as
			//! textures or copy sources: the driver transitions them back here.
			virtual void unbindPixelShaderResources() {}

			//! Skip, on the GPU, every draw until endPredicatedDraws() when node's last completed
			//! occlusion query saw nothing. EVDF_PREDICATION.
			/** A node without a completed query draws normally. Not nestable. The decision is
			taken from the most recent result the GPU has produced, so it lags the way
			getOcclusionQueryResult() does. */
			virtual void beginPredicatedDraws(std::shared_ptr<scene::ISceneNode> node) {}
			virtual void endPredicatedDraws() {}

			//! Timer query ids are application-chosen, below this.
			enum
			{
				EMCS_MAX_TIMER_QUERIES = 64
			};

			//! Record a GPU timestamp pair around the draws between the two calls. EVDF_TIMER_QUERY.
			/** Between beginScene() and endScene() only. Pairs may nest; one id used twice in a
			frame is refused (logged). */
			virtual void beginTimer(u32 id) {}
			virtual void endTimer(u32 id) {}

			//! Last completed result for id, in nanoseconds of GPU time.
			/** False while none has completed (the first frames after the first beginTimer()) or
			when the measurement was unreliable (D3D11 reports a disjoint interval). */
			virtual bool getTimerResult(u32 id, u64& nanoseconds) const { return false; }

			//! One frame's pipeline statistics, see getPipelineStatistics().
			struct SPipelineStatistics
			{
				u64 VerticesIn = 0;
				u64 PrimitivesIn = 0;
				u64 VertexShaderInvocations = 0;
				u64 GeometryShaderInvocations = 0;
				u64 GeometryShaderPrimitives = 0;
				u64 RasterizedPrimitives = 0;
				u64 PixelShaderInvocations = 0;
				u64 ComputeShaderInvocations = 0;
			};

			//! Statistics of the last completed frame. EVDF_TIMER_QUERY.
			/** The first call arms a per-frame statistics query (beginScene() to endScene());
			results follow one or two frames later, and the call returns false until then.
			Vulkan can't count what dispatchMesh() draws and leaves it out. */
			virtual bool getPipelineStatistics(SPipelineStatistics& out) const { return false; }

			//! Bind up to 16 viewports, each with a scissor equal to its rectangle. EVDF_MULTIPLE_VIEWPORTS.
			/** The shader selects one with SV_ViewportArrayIndex (gl_ViewportIndex); without that
			output everything goes to viewport 0. setViewPort(rect) is the one-element case and
			keeps working; a driver without the feature honours the first entry only. */
			virtual void setViewPorts(const core::array<core::rect<s32> >& areas)
			{
				if (areas.size())
					setViewPort(areas[0]);
			}

			//! Physical backing for tiled textures, see ITilePool.h. EVDF_TILED_RESOURCES.
			/** The tier is getDriverAttributes() "TiledResourcesTier": 2 and up guarantee that an
			unmapped tile reads zero and that CheckAccessFullyMapped() works in the shader; on tier
			1 such a read is undefined. */
			virtual ITilePool* createTilePool(u32 tileCount) { return 0; }

			//! A texture whose tiles are unmapped until updateTileMappings(); sampled like any other.
			/** mipLevels 0 = the full chain. isRenderTarget needs tier 2. Not dropped by the caller,
			as addRenderTargetTexture(). */
			virtual ITexture* addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, u32 mipLevels = 0, u32 arraySlices = 1, bool isRenderTarget = false)
			{
				return 0;
			}

			//! The tile layout of an addTiledTexture() texture.
			virtual bool getTileShape(const ITexture* texture, STileShape& out) const { return false; }

			//! Map regions[i] to the tiles of pool starting at poolTileIndices[i] (consecutive, one
			//! per tile of the region, row-major X then Y then Z), or unmap them when pool is 0.
			/** Ordered after the draws issued so far and before the ones that follow. */
			virtual bool updateTileMappings(ITexture* texture, const STileRegion* regions, u32 regionCount,
				ITilePool* pool, const u32* poolTileIndices)
			{
				return false;
			}

			//! Upload the texels of one mapped region: regionTileCount * tileSizeInBytes bytes,
			//! tile after tile in the region's row-major order, each tile tightly packed.
			virtual bool updateTiles(ITexture* texture, const STileRegion& region, const void* data) { return false; }

			//! Upper limit on SMaterialLayer::AnisotropicFilter for every draw; 1 = trilinear instead.
			/** Applies from the next draw, deferred contexts included. Never raises a layer's own level. */
			virtual void setAnisotropyLimit(u8 limit) {}
			virtual u8 getAnisotropyLimit() const { return 16; }

			//! Changes the colour space of the swapchain, at first SIrrlichtCreationParameters::ColorSpace.
			/** Rebuilds the back buffers like a resize does: at once between two scenes, in endScene()
			when a scene is open. When it is refused the previous colour space stays in use.
			\return false when refused. Inside a scene, true only means that the change is queued: ask
			getSwapchainColorSpace() after endScene(). */
			virtual bool setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE space) { return false; }

			//! The colour space in use now. A resize can also end in the default, when HDR gets refused.
			virtual E_SWAPCHAIN_COLOR_SPACE getSwapchainColorSpace() const { return ESCS_SRGB_NONLINEAR; }

			//! What the monitor showing the window can display.
			/** Cheap enough for every frame: the operating system is asked again only when the window is
			on another monitor or the display setup changed, HDR being switched included, and once a
			second for what it does not announce, such as the SDR white level.
			\return false when unknown, out is then left at its defaults. */
			virtual bool getDisplayColorInfo(SDisplayColorInfo& out) const { return false; }

			//! Changes SIrrlichtCreationParameters::Vsync, from the next presented frame on.
			/** \return false when the driver can not change it after creation. */
			virtual bool setVsync(bool enabled) { return false; }
			virtual bool getVsync() const { return false; }

			//! A viewport and the range its depth is mapped to.
			struct SViewport
			{
				core::rect<s32> Area;
				f32 MinDepth = 0.f;
				f32 MaxDepth = 1.f; //!< not below MinDepth
			};

			//! setViewPorts() with a depth range each. EVDF_SCISSOR, more than one also EVDF_MULTIPLE_VIEWPORTS.
			/** Inside a scene. Lasts until the next viewport or render target change, which go back to 0 to 1.
			\return false when nothing was changed. */
			virtual bool setViewPortRanges(const core::array<SViewport>& viewports) { return false; }

			//! Confine every draw to a rectangle in pixels of the render target. EVDF_SCISSOR.
			/** A single rectangle is for all viewports, otherwise the n-th is for the n-th viewport and the
			viewports without one are not confined. An empty array takes the scissor away. 2D draws are confined as
			well, on top of their clip rectangle; clearing is not. Inside a scene. Lasts until the next viewport or
			render target change.
			\return false when nothing was changed. */
			virtual bool setScissorRects(const core::array<core::rect<s32> >& rects) { return false; }

			//! Whether textures of a format can be created, and used in all the ways asked for.
			/** Direct3D 11, 12 and Vulkan; the other drivers answer false.
			\param usage Any E_FORMAT_USAGE values together. addTexture(size, name, format), addRenderTargetTexture()
			and addUAVTexture() return 0 for a format without the usage they need. */
			virtual bool queryTextureFormat(ECOLOR_FORMAT format, u32 usage = EFU_SAMPLE) const { return false; }

			//! Draw a part of a mesh buffer, so that several meshes can share one vertex and one index buffer. EVDF_DRAW_RANGE.
			/** Otherwise as drawMeshBuffer(). See SDrawRange for what SV_VertexID and SV_InstanceID are then.
			\return false when nothing was drawn. A range past the end of the index buffer, the vertices or the
			instances is refused; what the indices themselves point at is not checked. */
			virtual bool drawMeshBufferRange(const scene::IMeshBuffer* mb, const SDrawRange& range) { return false; }

			//! Draw with arguments the GPU reads from a buffer. EVDF_MULTI_DRAW_INDIRECT, with SIndirectDraw::Count also EVDF_INDIRECT_COUNT.
			/** Indexed when the mesh buffer has indices. Vertex buffers may be empty for a vertex shader that
			makes its vertices from SV_VertexID. Every draw uses the current material and transformations; a
			first instance other than 0 picks its record in the per-instance buffers, which is how a shader
			learns which draw it belongs to. D3D11 loops over the draws, and has no Count: unused draws need an
			instance count of 0 there.
			\return false when nothing was drawn. */
			virtual bool drawMeshBufferIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw) { return false; }

			//! setStreamOutputBuffer() with up to 4 buffers. EVDF_STREAM_OUTPUT_BUFFERS.
			/** The n-th takes what the material's output descriptor has for its buffer n, from the stream given
			by IVertexDescriptor::setOutputStream(). Each buffer once. An empty array ends the capture.
			\return false when a buffer was refused; none is bound then. */
			virtual bool setStreamOutputBuffers(const core::array<scene::IVertexBuffer*>& buffers) { return false; }

			//! Primitives counted between setStreamOutputBuffers() and the next call that ends or replaces the capture.
			/** Those of the last capture that has been counted: the GPU is some frames behind. EVDF_STREAM_OUTPUT_BUFFERS.
			\param stream 0 to 3
			\param wait Wait for the last capture that has ended. Not in a deferred context, which has no results.
			\return false while there is no result. */
			virtual bool getStreamOutputResult(SStreamOutputResult& out, u32 stream = 0, bool wait = false) { return false; }

			//! Buffer read by the vertex, hull, domain, geometry and pixel shader at t<slot>. EVDF_GRAPHICS_BUFFERS.
			/** For StructuredBuffer, ByteAddressBuffer and, with IComputeBuffer::setElementFormat(),
			Buffer<T>. Stays bound, for every material, until it is replaced or unbindGraphicsBuffers() is
			called; the driver holds a reference until then. It is brought up to date by each draw that reads
			it, so it may be written by a dispatch, changed or resized in between without binding it again.
			A deferred context has slots of its own.

			The slots t0 to t15 are shared with the textures of the material, and the shader decides which of
			the two a slot reads: a buffer type takes the bound buffer, a texture type the material layer. A
			slot without a buffer reads zero. It does so as well while the buffer is bound with
			bindPixelShaderBuffer(). A material is refused at creation when one stage declares a buffer
			and another a texture at the same t#, or one a Buffer<T> and another a StructuredBuffer.
			\param slot Register number, below EMCS_MAX_COMPUTE_SRV_SLOTS.
			\param buffer Buffer to bind, 0 to clear the slot.
			\return false when nothing was changed. */
			virtual bool bindGraphicsBuffer(u32 slot, scene::IComputeBuffer* buffer) { return false; }

			//! Clears every slot of bindGraphicsBuffer().
			virtual void unbindGraphicsBuffers() {}

			//! Uploads texels into a box of one mip level and slice. EVDF_TEXTURE_REGIONS.
			/** Takes its place among the draws around it and waits for nothing; `data` is copied before the call
			returns. Any texture and render target will do, except depth and multisampled ones. The other mip
			levels stay as they are, see ITexture::regenerateMipMapLevels(). In a deferred context the upload is
			recorded.
			\param data Texels as ITexture::lock() hands them out; rows of 4x4 blocks for a block-compressed format.
			\param rowPitch Bytes from one row to the next, 0 when nothing is between them.
			\param slicePitch Bytes from one depth slice of a volume to the next, 0 when nothing is between them.
			\return false (logged) when nothing was changed, as for a box outside the texture. */
			virtual bool updateTextureRegion(ITexture* texture, const STextureRegion& region, const void* data,
				u32 rowPitch = 0, u32 slicePitch = 0) { return false; }

			//! Copies a box of one texture into another, or to another place in the same one. EVDF_TEXTURE_REGIONS.
			/** On the GPU, in order with the draws around it. The size is that of `srcRegion`, the one in
			`dstRegion` is not used. Nothing is converted: both textures need the same format in memory, and
			ECF_A8R8G8B8 is another one in a render target or UAV texture than in a loaded texture. No depth or
			multisampled textures. The boxes may overlap in one texture.
			\return false (logged) when nothing was changed. */
			virtual bool copyTextureRegion(ITexture* dst, const STextureRegion& dstRegion,
				ITexture* src, const STextureRegion& srcRegion) { return false; }

			//! Queues a copy of a box into readback `slot` (below EMCS_MAX_READBACK_SLOTS) of the texture and
			//! returns without waiting. EVDF_TEXTURE_REGIONS.
			/** The texels are those after the draws issued so far. Fetch them with tryReadTexture(), usually a frame
			or two later. A slot holds one copy: starting another drops the previous one. In a deferred context the
			copy belongs to the recording and arrives once that has been executed.
			\return false (logged) when nothing was queued. */
			virtual bool beginTextureReadback(ITexture* texture, const STextureRegion& region, u32 slot) { return false; }

			//! Copies a finished readback into `dst`, not from a deferred context.
			/** The rows of the box follow each other without a gap, in the layout of updateTextureRegion().
			\param bytes Size of `dst`, at least that of the box.
			\param wait Wait for the GPU instead of returning false while the copy is in flight.
			\return True when `dst` was filled. Otherwise it is untouched. */
			virtual bool tryReadTexture(ITexture* texture, u32 slot, void* dst, u32 bytes, bool wait = false) { return false; }

			//! Limits the frames that wait for the GPU and the display while the next one is made. EVDF_FRAME_LATENCY.
			/** Fewer frames shorten the time from input to picture, more of them even out the frame rate. Vsync and
			tearing work as before. On Vulkan it counts the frames the GPU has not finished, not those that wait for
			the display, and there are never more than two.
			On D3D this makes a new swapchain, between two scenes or in endScene(): nobody else may hold a reference to
			the one of getExposedVideoData().
			\param frames 1 to 16, or 0 to leave it to the driver as in the beginning.
			\return false when refused. Inside a scene, true only means that the change is queued. */
			virtual bool setMaxFrameLatency(u32 frames) { return false; }

			//! Waits until the next frame may begin under the limit of setMaxFrameLatency().
			/** Call it before reading the input of the frame. beginScene() does it when it was not called; further
			calls for the same frame return at once, as they do without a limit. */
			virtual void waitForNextFrame() {}

			//! Tells the display how bright the content of a HDR swapchain gets. EVDF_HDR_METADATA.
			/** For ESCS_HDR10_ST2084 and ESCS_SCRGB_LINEAR, from the next presented frame on. Kept over a resize and
			set again when the swapchain returns to one of these colour spaces.
			\return false when nothing was changed: the swapchain is not a HDR one or SHDRMetadata::isValid() fails. */
			virtual bool setHDRMetadata(const SHDRMetadata& metadata) { return false; }

			//! Memory of the graphics card, in bytes.
			struct SVideoMemoryInfo
			{
				u64 Budget = 0;	//!< what the operating system lets this process use now; other programs change it
				u64 Usage = 0;	//!< what this process uses now
			};

			//! Asks the operating system for the video memory in use. EVDF_VIDEO_MEMORY_INFO.
			/** Above the budget textures get moved to system memory and rendering slows down. A texture counts until the
			GPU is done with it, a few frames after it was removed. Cheap enough for every frame.
			\return false when unknown, out is then left as it was. */
			virtual bool getVideoMemoryInfo(SVideoMemoryInfo& out) const { return false; }

			//! What another device needs to open a shared texture.
			struct SSharedTexture
			{
				//! NT handles of the memory and of the fence behind the tickets. They belong to the texture that
				//! made them and are closed with it. Another process needs its own, made by DuplicateHandle().
				void* Memory = 0;
				void* Fence = 0;
				E_DRIVER_TYPE Driver = EDT_NULL;	//!< of the device that made the texture
				core::dimension2d<u32> Size;
				ECOLOR_FORMAT Format = ECF_UNKNOWN;
			};

			//! Adds a render target whose content can be passed to another device or process. EVDF_SHARED_TEXTURES.
			/** Each device has a texture of its own to draw into and to sample as any other. sendSharedTexture() copies
			it to the memory they share and receiveSharedTexture() copies that memory to the texture. The devices have
			to be on the same graphics card. Direct3D 11 and 12 open each other's textures, Vulkan opens those of all
			three, but its own can only be opened by Vulkan. ECF_A8R8G8B8, ECF_A16B16G16R16F and ECF_R32F work between
			all of them; other formats may be refused by either side, depth, block-compressed and 16 bit ones always are.
			One mip level, one sample. Not on deferred contexts.
			\param out Filled on success. */
			virtual ITexture* addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, SSharedTexture& out) { return 0; }

			//! Adds a texture for the memory made by addSharedTexture() on another device. EVDF_SHARED_TEXTURES.
			/** The memory stays valid when the first device removes its texture. The new texture is black until the
			first receiveSharedTexture(). */
			virtual ITexture* openSharedTexture(const SSharedTexture& shared, const io::path& name) { return 0; }

			//! Copies a shared texture to the shared memory.
			/** Outside of beginScene() and endScene(). The CPU does not wait, the GPU does.
			\param after Ticket of the last send or receive on the other device: the copy waits until that one is
			done, so nothing is overwritten that is still being read. 0 when there was none. A number that is not
			such a ticket may stop the GPU for good.
			\return Ticket for the other device, 0 on failure. It counts for this texture only and has nothing to do
			with the tickets of insertFence() and endQueue(). To know when the copy is done, call insertFence()
			behind it. */
			virtual u64 sendSharedTexture(ITexture* texture, u64 after = 0) { return 0; }

			//! Copies the shared memory to a shared texture.
			/** As sendSharedTexture(), with the ticket returned by the send as `after`.
			\return Ticket for the next send of the other device, 0 on failure. */
			virtual u64 receiveSharedTexture(ITexture* texture, u64 after) { return 0; }

			//! Where the samples of a multisampled target lie within each pixel. EVDF_SAMPLE_POSITIONS.
			/** For targets with exactly `count` samples; the others keep the standard pattern. Takes effect with
			the next beginScene() or call that sets a render target, not on the one that is set, and lasts over
			the frames until the next call.

			A depth buffer is only valid with the positions it was cleared with. So a change needs a target that
			is set with clearZBuffer, or a render pass that clears depth and stencil. Without, the target goes on
			with the positions of its depth buffer, and the driver says so once. That includes the depth buffer
			which targets of one size share, and a depth texture; do not change the positions of one that a
			deferred context is using.

			A shader does not learn of the positions: GetSamplePosition() and EvaluateAttributeAtSample() are
			undefined with them, and what a shader reads from a multisampled depth texture may be the depth at the
			standard positions on Direct3D 12. A deferred context has positions of its own.
			\param positions Offset of each sample from the center of the pixel, in pixels: x to the right, y down,
			from -0.5 to 0.4375. Rounded to 1/16.
			\param count Number of positions: 2, 4, 8 or 16. 0 returns to the standard pattern.
			\return false when nothing was changed: a position out of range, or a sample count for which the device
			has only the standard pattern. */
			virtual bool setSamplePositions(const core::vector2df* positions, u32 count) { return false; }

			//! A ticket for the end of everything issued so far on the graphics queue: draws, dispatches, copies. EVDF_FENCES.
			/** Neither submits nor waits. Inside a scene the ticket may only be reached with the scene's end.
			It is a number, with nothing to release. The tickets of one queue are reached in the order they were
			given out, those of endQueue() in an order of their own.
			This and the calls below belong to the thread whose turn it is in the scene, see beginScene(), and to
			the driver itself: a deferred context refuses them, its commands count from executeDeferredContext() on.
			\return 0 when refused. */
			virtual u64 insertFence() { return 0; }

			//! Whether the GPU is past a ticket of insertFence() or endQueue(). Never waits.
			/** Submits what is still only recorded, so that polling comes to an end, inside a scene as well.
			\return true for the ticket 0 and after the loss of the device; false for a ticket this driver
			never gave out. */
			virtual bool isTicketDone(u64 ticket) { return ticket == 0; }

			//! Blocks until the GPU is past a ticket.
			/** \return false when that can not happen, see isTicketDone(). */
			virtual bool waitForTicket(u64 ticket) { return ticket == 0; }

			//! Compute work goes to this queue from here to endQueue(). EVDF_FENCES.
			/** That is dispatchComputeShaderBound() and its indirect form, copyStructureCount(),
			resetStructureCount(), beginComputeReadback() and the update of a changed compute buffer, on this
			thread. Everything else, draws included, stays on the graphics queue.

			With EVDF_ASYNC_COMPUTE the work of EGQ_COMPUTE starts behind the graphics work issued before it and
			runs beside what follows. The driver keeps the order where both use the same buffer or texture: the
			graphics queue waits for the job when it needs its results or changes what the job reads, and then
			all of it waits. So keep a result apart from the frames until isTicketDone() says yes, and read
			buffers back inside the queue. A dispatch that binds a multisampled texture or, on Vulkan, a
			render target runs on the graphics queue. GPU timers and statistics leave the queue's work out.

			On D3D11 tryReadComputeBuffer() may still say no for a moment after the ticket behind the readback is done.

			Without EVDF_ASYNC_COMPUTE the same calls work, on the graphics queue and in order.
			\return false when a queue is open already, or refused as in insertFence(). */
			virtual bool beginQueue(E_GPU_QUEUE queue) { return false; }

			//! Submits what was issued since beginQueue().
			/** \return a ticket for the end of it, 0 when no queue was open. */
			virtual u64 endQueue() { return 0; }

			//! Draw into the given mips and slices of textures from now on. EVDF_RENDER_PASS: D3D11, D3D12, Vulkan.
			/** The pass lasts until the next setRenderPass() or setRenderTarget(); setRenderTarget(0) goes back to the
			frame buffer. It starts with a viewport that covers the targets, without a scissor. Blending follows the
			material for every target. Inside a scene.

			A material may sample any mip and slice that is not drawn to. A texture that has some of those reads zero, all
			of it: to draw to one mip and read another, sample a view of the latter, see createTextureView().

			The textures come from addRenderTargetTexture(). A target whose samples are averaged (sampleCount above
			1) has one mip and one slice.
			\return false when the pass can not be bound, the reason is in the log. The targets are then the ones
			from before. */
			virtual bool setRenderPass(const SRenderPassDesc& desc) { return false; }

			//! Another ITexture on the memory of a texture, that shows some of its mips and slices or reads it as sRGB.
			/** For materials, bindComputeTexture() as input, setRenderPass() and lock(), where mips and slices count from
			those of the view. Its size is that of its first mip. EVDF_TEXTURE_VIEWS: D3D11, D3D12, Vulkan.

			The other calls want the texture itself: regenerateMipMapLevels(), copyTexture(), those for a STextureRegion,
			writing from a compute shader.
			\return The view, which keeps the texture alive. The caller drops it, it is in no list of the driver. 0 when
			it can not be made, the reason is in the log. */
			virtual ITexture* createTextureView(ITexture* texture, const STextureViewDesc& desc) { return 0; }

			//! Adds a render target whose samples a shader reads one by one, declared as Texture2DMS and read with Load().
			/** It is never averaged, which is what the overload with a sampleCount does. In a shader that declares another
			kind of texture it reads zero, and so does any other texture where the shader declares Texture2DMS; the first
			time is logged. lock() returns 0, and there are no views of it. EVDF_MULTISAMPLE_TEXTURES: D3D11, D3D12, Vulkan.
			\param format A color or depth format.
			\param multiSamples 2, 4, 8 and so on. Every device has 4 for the usual formats. 0 and 1 give an ordinary render target.
			\param mipmap Whether an ordinary render target gets mips. One with samples has none.
			\return Pointer to the texture, not to be dropped, or 0 when the device does not have this number of samples
			for the format. */
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap = false)
			{
				return multiSamples > 1 ? 0 : addRenderTargetTexture(size, name, format);
			}

			//! Adds render targets that share one piece of memory, as large as the largest of them. Only one is in use at a time.
			/** For the steps of a frame that need a target for a short while. Two targets that are in use at the same time,
			as one that is read and one that is drawn to, belong in two such sets. They are ordinary targets but for this:
			call startTransientTarget() each time before one is used.

			Any size and format goes with any other, color with depth too. removeTexture() removes one; the memory goes
			with the last of them, once the GPU is done with it.

			Without EVDF_TRANSIENT_TARGETS, as on D3D11 which has nothing for it, each gets memory of its own and
			everything else works the same. disableFeature() has the same effect: a picture that changes with it tells
			of a target used at the wrong time.
			\param targets Receives the textures in the order of `wanted`, not to be dropped.
			\param memory Receives what this saves, may be 0.
			\return false when one of them can not be made: then none is. The reason is in the log. */
			virtual bool addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
				STransientMemory* memory = 0) { return false; }

			//! The use of a target of addTransientTargets() starts here, and that of the one started before in its set ends.
			/** What the other had is lost and what this one has is undefined: clear it or draw all of it, each mip and slice
			that is used. Its use goes on over any number of passes and frames, until another of the set starts.

			Drawing with or to a target that did not start or has ended gives an undefined picture. The immediate driver
			logs that once for a material texture or a bound target, unless a deferred context starts targets of the set,
			whose order it does not know. Not inside beginQueue(). Does nothing for a target with memory of its own.
			\return false when refused, the reason is in the log. */
			virtual bool startTransientTarget(ITexture* target) { return false; }

			//! Draws with a material of IGPUProgrammingServices::addMeshShaderMaterial(). EVDF_MESH_SHADER.
			/** Transformations, material, textures, bindGraphicsBuffer() and the render target apply as for
			drawMeshBuffer(). There are no vertices and no indices: the shaders make them. Nothing is added to
			getPrimitiveCountDrawn(). While setStreamOutputBuffer() is on, and in a pass with a SRenderPassDesc::ViewMask,
			the call is refused.
			\param groupCount Groups of the amplification shader, or of the mesh shader without one. At most 65535
			in each direction and 4194304 in all.
			\return false when nothing was drawn. */
			virtual bool dispatchMesh(const core::vector3d<u32>& groupCount) { return false; }

			//! dispatchMesh() with group counts the GPU reads from a buffer. EVDF_MESH_SHADER, with SIndirectDraw::Count also EVDF_INDIRECT_COUNT.
			/** The limits of dispatchMesh() apply to every record, and are not checked.
			\return false when nothing was drawn. */
			virtual bool dispatchMeshIndirect(const SIndirectDraw& draw) { return false; }

			//! Number of a texture in the arrays that shaders index freely, beside the 16 slots of a material.
			/** EVDF_BINDLESS: D3D12, Vulkan. A shader names the arrays with #include "IrrBindless.hlsl", in the source
			itself and not only in a file it includes. That needs no file; it declares, for every stage:
			\code
			Texture2D       IrrTextures2D[];       // also depth textures and render targets
			Texture2DArray  IrrTextures2DArray[];
			TextureCube     IrrTexturesCube[];
			Texture3D       IrrTextures3D[];
			ByteAddressBuffer IrrBuffers[];
			\endcode
			How the shader learns the index is up to the application: a constant, a vertex attribute, a buffer.
			An index that can differ between the pixels, vertices or threads of one draw or dispatch has to be
			marked, IrrTextures2D[NonUniformResourceIndex(i)]; without, some GPUs read the wrong texture. An
			index is only good for the array of its kind of texture. Reading anything that has no index, ~0u
			included, is undefined. The sampler is one of the shader, s#, with the settings of that material layer.

			A thread that loads while others draw may ask for an index as well. It fills the texture or buffer first:
			from the call on, each draw that reads the arrays counts as one that uses it.

			The index stays the same, for further calls too, until the texture is destroyed. It is given to
			another one only when the GPU is done with it, on both queues. It holds no reference: do not
			read by index what was removed.

			What has an index is brought into a readable state by the driver before each draw and dispatch whose
			shader reads the arrays, whatever was done with it before: drawn to, written by a dispatch,
			copied to. A target whose samples are averaged is averaged then. The exception is what is bound for output:
			a draw must not read its render targets, stream output and pixel shader UAVs by index, nor its depth texture,
			for which a pass that has it read only takes a slot of the material; nor a dispatch its UAVs. The driver
			does not know which of the others a shader reads, so all of them count as read: on the compute queue
			such a dispatch orders itself with everything that has an index. On Vulkan it runs on the graphics
			queue instead while a render target or depth texture has an index.

			Materials whose shaders do not name the arrays cost what they did. Deferred contexts have the same
			indices, and what they record sees the resources as they are when it is executed.
			A view, see createTextureView(), has an index of its own, that shows what the view does. So a pass may draw to
			one mip while its shader reads another one through the index of a view.
			\return ~0u for a cube array, a texture whose samples are read one by one (getNumMultiSamples()), an
			integer format, a target of addTransientTargets() that shares its memory, a texture of another driver or
			when none is left (16384 textures, 16384 buffers), and on a driver without EVDF_BINDLESS. */
			virtual u32 getBindlessIndex(ITexture* texture) { return ~0u; }

			//! Number of a compute buffer in IrrBuffers[] of "IrrBindless.hlsl". EVDF_BINDLESS.
			/** As for a texture. Any compute buffer, whatever its flags, is read as a ByteAddressBuffer there.
			The call also brings the buffer on the GPU up to date, as binding it does. So call it again after
			setDirty() or a change of the size, outside of shader callbacks; the index stays the same.
			\return ~0u for an empty buffer as well. */
			virtual u32 getBindlessIndex(scene::IComputeBuffer* buffer) { return ~0u; }

			//! Makes the structure rays need to find the triangles of a mesh, and builds it. EVDF_RAY_QUERY: D3D12 and Vulkan.
			/** Shaders trace with RayQuery of shader model 6.5, or with TraceRay() in a material of
			IGPUProgrammingServices::addRayTracingMaterial(), against a scene made of such meshes, see
			buildSceneAccelerationStructure().

			The build is done at once, with what the buffers hold now, also on a deferred context. It may be called while a
			loader thread runs. Buffers that a shader writes have to be filled by work that was submitted, or recorded into
			the immediate driver's open scene, before.
			\param parts One or more parts, each with at least one triangle. The structure does not need the buffers of a
			mesh without allowUpdate any longer.
			\param allowUpdate For updateAccelerationStructure(): keeps the buffers and some memory for it. Without it the
			driver moves the structure to less memory once its size is known, when the immediate driver builds a scene with it.
			\return To be dropped, 0 when refused. The reason is in the log. */
			virtual IAccelerationStructure* createMeshAccelerationStructure(const core::array<SRayGeometry>& parts,
				bool allowUpdate = false) { return 0; }

			//! Makes a scene for up to maxInstances meshes. No ray hits anything until it is built. EVDF_RAY_QUERY.
			/** \return To be dropped, 0 when refused. The reason is in the log. */
			virtual IAccelerationStructure* createSceneAccelerationStructure(u32 maxInstances) { return 0; }

			//! Follows the vertices of a mesh made with allowUpdate. EVDF_RAY_QUERY.
			/** For new positions in the same buffers: dirty, filled by stream output or written by a shader. The number of
			vertices and triangles has to stay. A scene with the mesh has to be built again before the next trace.
			\param rebuild false refits the structure, which is fast, but rays get slower the further the triangles move
			from where they were at the last full build. true builds it anew, and the indices may be other ones. Only then
			may triangles come or go whose corners have NaN for X, which nothing hits. */
			virtual bool updateAccelerationStructure(IAccelerationStructure* mesh, bool rebuild = false) { return false; }

			//! Fills a scene with these meshes, instead of those it had. EVDF_RAY_QUERY.
			/** Ordered with draws and dispatches like the calls around it. To move, add or remove an instance build the scene
			again, each frame if need be. 0 instances make an empty one.
			\param count At most maxInstances of createSceneAccelerationStructure(). */
			virtual bool buildSceneAccelerationStructure(IAccelerationStructure* scene, const SRayInstance* instances,
				u32 count) { return false; }

			//! The scene shaders trace in, `RaytracingAccelerationStructure Scene : register(t5);` for slot 5. EVDF_RAY_QUERY.
			/** For every stage of the draws and the dispatches from here on, until something else is bound: textures and
			buffers in the same slot number stay bound, and what the shader declares at the register tells which it gets.
			Rays through a slot without a scene hit nothing.
			\param slot 0 to EMCS_MAX_COMPUTE_SRV_SLOTS - 1.
			\param scene 0 to unbind. */
			virtual bool bindAccelerationStructure(u32 slot, IAccelerationStructure* scene) { return false; }

			//! Runs a material of IGPUProgrammingServices::addRayTracingMaterial(). EVDF_RAY_TRACING_PIPELINE: D3D12 and Vulkan.
			/** Works like dispatchComputeShaderBound(), also inside beginQueue(): what bindComputeBuffer(),
			bindComputeTexture() and bindAccelerationStructure() bound, and the same order with draws and dispatches.

			Refused while a scene the shaders read has an instance whose SRayInstance::HitGroup is not one of the material:
			the GPU would run whatever is behind the last. A material without hit groups takes 0. What TraceRay() adds to it is not checked, nor its MissShaderIndex.
			\param size DispatchRaysDimensions(): the ray generation shader runs X * Y * Z times, at most 2^30.
			\return false when nothing was traced. */
			virtual bool dispatchRays(const core::vector3d<u32>& size) { return false; }

			//! What became of the HLSL sources given to the driver so far, those of its built-in materials included.
			/** All 0 on a driver other than D3D11, D3D12 and Vulkan. Counts without SIrrlichtCreationParameters::PipelineCacheDirectory as well. */
			virtual SShaderCompileStatistics getShaderCompileStatistics() const { return SShaderCompileStatistics(); }

			//! The pipelines created so far. All 0 on a driver other than D3D12 and Vulkan: the others have none.
			/** With SIrrlichtCreationParameters::PipelineCacheDirectory, registering a shader starts the creation of its
			pipelines in the background: those earlier runs drew with, and that of a compute shader. A draw that comes first
			waits for its own. Loading is over when Pending is 0 after the last shader was registered. */
			virtual SPipelineCacheStatistics getPipelineCacheStatistics() const { return SPipelineCacheStatistics(); }

			//! Writes the pipelines to SIrrlichtCreationParameters::PipelineCacheDirectory in the background, if there are new ones.
			/** The driver does so when it is destroyed. This is for a program that may not get that far. */
			virtual void savePipelineCache() {}
		};

	} // end namespace video
} // end namespace irr


#endif
