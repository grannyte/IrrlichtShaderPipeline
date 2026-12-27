#pragma once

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
#include "SSamplePositions.h"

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
		class CAccelerationStructure;
		struct SRayTriangles;

		//! What a slot of a shader holds: a buffer, a texture or nothing. Keeps a reference.
		struct SResourceSlot
		{
			scene::IComputeBuffer* Buffer = 0;
			ITexture* Texture = 0;
			u32 Mip = 0; //!< the level of Texture a UAV slot writes

			SResourceSlot() {}
			SResourceSlot(const SResourceSlot& other) { *this = other; }
			~SResourceSlot() { set(0, 0); }
			SResourceSlot& operator=(const SResourceSlot& other)
			{
				set(other.Buffer, other.Texture, other.Mip);
				return *this;
			}
			void set(scene::IComputeBuffer* buffer, ITexture* texture, u32 mip = 0)
			{
				if (buffer)
					buffer->grab();
				if (texture)
					texture->grab();
				if (Buffer)
					Buffer->drop();
				if (Texture)
					Texture->drop();
				Buffer = buffer;
				Texture = texture;
				Mip = mip;
			}
			bool empty() const { return !Buffer && !Texture; }
		};

		//! The blending a material asks for on one render target
		struct SMaterialBlend
		{
			E_BLEND_FACTOR SrcColor, DstColor, SrcAlpha, DstAlpha;
			E_BLEND_OPERATION ColorOp, AlphaOp;
			//! EBF_SRC1_* on another target than the first, replaced by EBF_ONE
			bool BadSource;

			//! \return False if the material leaves this target to the material type or to target 0.
			bool read(const SMaterial& material, u32 target)
			{
				if (!material.hasTargetBlend(target))
					return false;
				const f32 packed = material.getTargetBlendFactor(target);
				E_MODULATE_FUNC modulate;
				u32 alphaSource;
				unpack_textureBlendFuncSeparate(SrcColor, DstColor, SrcAlpha, DstAlpha, modulate, alphaSource, packed);
				ColorOp = material.getTargetBlendOperation(target);
				AlphaOp = unpack_textureBlendAlphaOperation(packed);
				if (AlphaOp == EBO_NONE)
					AlphaOp = ColorOp;
				BadSource = false;
				if (target)
					for (E_BLEND_FACTOR* factor : { &SrcColor, &DstColor, &SrcAlpha, &DstAlpha })
						if (isSecondSource(*factor))
						{
							*factor = EBF_ONE;
							BadSource = true;
						}
				return true;
			}

			bool usesSecondSource() const
			{
				return isSecondSource(SrcColor) || isSecondSource(DstColor) || isSecondSource(SrcAlpha) || isSecondSource(DstAlpha);
			}

			//! Whether a factor takes SMaterial::BlendConstant
			bool usesConstant() const
			{
				return isConstant(SrcColor) || isConstant(DstColor) || isConstant(SrcAlpha) || isConstant(DstAlpha);
			}

			static bool isConstant(E_BLEND_FACTOR factor)
			{
				return factor == EBF_CONSTANT || factor == EBF_ONE_MINUS_CONSTANT;
			}

			//! The second output of the pixel shader, which the APIs allow on a single target only
			static bool isSecondSource(E_BLEND_FACTOR factor)
			{
				return factor >= EBF_SRC1_COLOR && factor <= EBF_ONE_MINUS_SRC1_ALPHA;
			}
		};

		class CNullDriverCommon : public IVideoDriver, public IGPUProgrammingServices
		{
		public:
			CNullDriverCommon(): ViewPort(0, 0, 0, 0),
				OverrideMaterial2DEnabled(false) {}


			//! sets a viewport
			void setViewPort(const core::rect<s32>& area)
			{
								ViewPort = area;
			}

			//! Whether setViewPortRanges() can take these: at least one, and depth ranges the APIs accept.
			static bool areViewPortRangesValid(const core::array<SViewport>& viewports)
			{
				for (u32 i = 0; i < viewports.size(); ++i)
					if (!(viewports[i].MinDepth >= 0.f && viewports[i].MinDepth <= viewports[i].MaxDepth && viewports[i].MaxDepth <= 1.f))
						return false;
				return viewports.size() > 0;
			}

			//! gets the area of the current viewport
			const core::rect<s32>& getViewPort() const
			{
				return ViewPort;
			}

			IVideoDriver* CNullDriverCommon::createDeferredContext();

			void CNullDriverCommon::executeDeferredContext(IDeferredContext* context);

			//! Refused with one log line: software drivers and deferred contexts.
			virtual u64 insertFence() override;
			virtual bool isTicketDone(u64 ticket) override;
			virtual bool waitForTicket(u64 ticket) override;
			virtual bool beginQueue(E_GPU_QUEUE queue) override;
			virtual u64 endQueue() override;
			virtual u32 getBindlessIndex(ITexture* texture) override;
			virtual u32 getBindlessIndex(scene::IComputeBuffer* buffer) override;

				//! Create a named GPU timer. No-op here; EVDF_GPU_TIMER is off unless overridden.
				virtual void addGpuTimer(const core::stringc& name) override
				{
					if (GpuTimers.linear_search(name) == -1)
						GpuTimers.push_back(name);
				}

				//! Remove a GPU timer.
				virtual void removeGpuTimer(const core::stringc& name) override
				{
					const s32 index = GpuTimers.linear_search(name);
					if (index != -1)
						GpuTimers.erase(index);
				}

				//! Remove all GPU timers.
				virtual void removeAllGpuTimers() override { GpuTimers.clear(); }

				//! Start timing name. No-op here.
				virtual void beginGpuTimer(const core::stringc& name) override {}

				//! Stop timing name. No-op here.
				virtual void endGpuTimer(const core::stringc& name) override {}

				//! Update timer. No-op here.
				virtual void updateGpuTimer(const core::stringc& name, bool block = true) override {}

				//! Update all GPU timers. No-op here.
				virtual void updateAllGpuTimers(bool block = true) override {}

				//! Return timer result, in milliseconds of GPU time. Always 0 here.
				virtual f32 getGpuTimerResult(const core::stringc& name) const override { return 0.f; }

				//! Open a capture-tool event group. No-op here.
				virtual void beginDebugEvent(const core::stringc& name) override {}

				//! Close a capture-tool event group. No-op here.
				virtual void endDebugEvent() override {}

				virtual bool setSamplePositions(const core::vector2df* positions, u32 count) override;

				//! Refused with one log line, for the drivers without EVDF_MESH_SHADER.
				virtual s32 addMeshShaderMaterial(const SMeshShaderDesc& desc) override;
				virtual bool dispatchMesh(const core::vector3d<u32>& groupCount) override;
				virtual bool dispatchMeshIndirect(const SIndirectDraw& draw) override;

				//! Refused with one log line, for the drivers without EVDF_RAY_QUERY.
				virtual IAccelerationStructure* createMeshAccelerationStructure(const core::array<SRayGeometry>& parts, bool allowUpdate = false) override;
				virtual IAccelerationStructure* createSceneAccelerationStructure(u32 maxInstances) override;
				virtual bool updateAccelerationStructure(IAccelerationStructure* mesh, bool rebuild = false) override;
				virtual bool buildSceneAccelerationStructure(IAccelerationStructure* scene, const SRayInstance* instances, u32 count) override;
				//! The slots are kept here; each driver reads them when it draws or dispatches.
				virtual bool bindAccelerationStructure(u32 slot, IAccelerationStructure* scene) override;

				//! Refused with one log line, for the drivers without EVDF_RAY_TRACING_PIPELINE.
				virtual s32 addRayTracingMaterial(const SRayTracingDesc& desc) override;
				virtual bool dispatchRays(const core::vector3d<u32>& size) override;

				//! No capture tool can attach to this driver.
				virtual bool areDebugEventsActive() const override { return false; }
		protected:
			//! Checks a range against the mesh buffer and fills in the counts left at 0.
			bool resolveDrawRange(const scene::IMeshBuffer* mb, SDrawRange& range);

			//! Checks what every driver asks of an indirect draw and fills in the stride.
			bool resolveIndirectDraw(const scene::IMeshBuffer* mb, SIndirectDraw& draw);
			//! The part about the argument and count buffers, for records of `size` bytes.
			bool resolveIndirectArguments(const c8* call, u32 size, SIndirectDraw& draw);

			//! The same for dispatchMesh() and dispatchMeshIndirect().
			bool resolveMeshDispatch(const core::vector3d<u32>& groupCount);
			bool resolveIndirectMeshDispatch(SIndirectDraw& draw);
			//! Refuses, with one line for all the calls about mesh shaders.
			bool hasMeshShader(const c8* call) const;
			//! Refuses a material of addMeshShaderMaterial() in another draw, and any other in dispatchMesh().
			bool isRightMaterial(bool meshMaterial, bool meshDraw) const;

			//! Checks for the calls about acceleration structures, in CAccelerationStructure.cpp. All log why not.
			bool hasRayQuery(const c8* call) const;
			//! 0 for one of another driver or of the other kind.
			CAccelerationStructure* ownRayStructure(const c8* call, IAccelerationStructure* structure, bool scene) const;
			//! The driver the structures belong to: a deferred context says its immediate driver.
			virtual const CNullDriverCommon* getRayOwner() const { return this; }
			bool resolveRayMesh(const c8* call, const core::array<SRayGeometry>& parts, std::vector<SRayTriangles>& out) const;
			//! `rebuild` turns true when a refit is not enough.
			bool resolveRayUpdate(const c8* call, const CAccelerationStructure& mesh, bool& rebuild, std::vector<SRayTriangles>& out) const;
			bool resolveRaySceneSize(const c8* call, u32 maxInstances) const;
			//! Notes the hit groups in the scene as well, so nothing may refuse the build after it.
			bool resolveRayInstances(const c8* call, CAccelerationStructure& scene, const SRayInstance* instances, u32 count) const;
			bool hasRayTracingPipeline(const c8* call) const;
			bool resolveRayTracing(const SRayTracingDesc& desc) const;
			bool resolveRayDispatch(const core::vector3d<u32>& size) const;
			//! Whether the instances of the scenes in these slots, one bit each, all have a hit group of the material.
			bool areHitGroupsInside(u32 slots, u32 hitGroups) const;
			//! bindAccelerationStructure(), each with a reference.
			CAccelerationStructure* RayScenes[EMCS_MAX_COMPUTE_SRV_SLOTS] = {};
			void unbindRayScenes();

			//! Checks the buffers of setStreamOutputBuffers(). An empty array is right.
			bool resolveStreamOutput(const core::array<scene::IVertexBuffer*>& buffers);

			static bool isIndexed(const scene::IMeshBuffer* mb)
			{
				return mb->getIndexBuffer() && mb->getIndexBuffer()->getIndexCount() > 0;
			}

			//! Logs why a call does nothing, each reason once. Always false.
			bool refuse(const c8* call, const c8* reason) const;
			//! What of `texture` no driver gives an index, logged. Its driver is not checked.
			bool canBeBindless(const ITexture* texture) const;

			//! Bit values as the counts themselves: 4 for 4 samples. 0 without EVDF_SAMPLE_POSITIONS.
			u32 SamplePositionCounts = 0;
			//! As set by the application.
			SSamplePositions SamplePositions;
			//! The positions of a target with `samples` samples that is being set. `ofDepth` are those its depth
			//! buffer was cleared with, 0 without one.
			SSamplePositions pickSamplePositions(u32 samples, SSamplePositions* ofDepth, bool clearDepth) const;

			mutable std::vector<const c8*> LoggedRefusals;

			//! For the drivers with EVDF_FENCES: false, logged, when beginQueue() and endQueue() do not alternate.
			bool openQueue(bool open);
			bool QueueOpen = false;

			core::rect<s32> ViewPort;
			core::matrix4 TransformationMatrix;

				//! Names only: no real GPU resource is ever attached at this level.
				core::array<core::stringc> GpuTimers;

			SOverrideMaterial OverrideMaterial;
			SMaterial OverrideMaterial2D;
			SMaterial InitMaterial2D;
			bool OverrideMaterial2DEnabled;



			f32 FogStart;
			f32 FogEnd;
			f32 FogDensity;
			SColor FogColor;
			E_FOG_TYPE FogType;
			bool PixelFog;
			bool RangeFog;
			SColorf AmbientLight = SColorf(0, 0, 0, 0);
		};
	}
}