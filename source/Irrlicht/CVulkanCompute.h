// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Vulkan compute, self-contained: the counterpart of the D3D12 driver's compute root signature, its
// compute PSO cache and its dispatchComputeShader()/dispatchComputeShaderToTexture() pair, plus the
// slot-based path CD3D11Driver::dispatchComputeShaderBound() offers. Two rules the driver must
// honour, both free on the D3D12 side and neither enforceable here:
//   1. A dispatch goes OUTSIDE a dynamic-rendering instance -- vkCmdDispatch is illegal between
//      vkCmdBeginRendering and vkCmdEndRendering. IVulkanUploadContext::beginOrdered() hands out a
//      command buffer in that state, in order with the draws of the open frame.
//   2. Vulkan orders nothing across a dispatch. D3D12 gets that from the resource state transitions
//      it already issues; here the driver records the barrier* helpers below itself, around every
//      dispatch. The image layout transitions a storage image or a sampled texture needs ARE issued
//      by the dispatch itself, which alone knows how each binding is used.
//
// BINDING CONVENTION. A compute shader's descriptors all live in set 0 and are found by reflection,
// so every material gets its own VkDescriptorSetLayout. The binding NUMBER is what ties a
// descriptor to an IVideoDriver slot, mirroring the D3D11 register files, and CVulkanShaderCompiler
// shifts DXC's HLSL registers accordingly (t# -> #, u# -> 16 + #, b# -> 32 + #, s# -> 48 + #):
//   binding  0..15 : SRV slot 0..15 -- read-only storage buffers and sampled textures
//   binding 16..31 : UAV slot 0..15 -- read/write storage buffers and storage images
//   binding 32..47 : uniform blocks (every block is uploaded from its CPU scratch, whatever the binding)
//   binding 48..63 : separate samplers; those of the material layers 0..15
// Arrays of resources take consecutive slots; a register space becomes the descriptor set and does
// not change the slot. Buffer<T>/RWBuffer<T> read the bound buffer through a view, in the format of
// IComputeBuffer::setElementFormat() or else the one they declare.
// The two-buffer dispatch()/dispatchToTexture() pair predates the slots and stays ORDINAL so GLSL
// written against "binding = 0 / 1 / 2" keeps working: the source buffer is the lowest-numbered
// storage buffer, the destination the next one (or the storage image), and the uniform block is
// whichever the shader declares.

#ifndef __C_VULKAN_COMPUTE_H_INCLUDED__
#define __C_VULKAN_COMPUTE_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include <unordered_map>

#include "IVertexDescriptor.h" // IMaterialRenderer::OnRender() needs it; IMaterialRenderer.h does not pull it in
#include "IMaterialRenderer.h"
#include "IShaderConstantSetCallBack.h"
#include "IGPUProgrammingServices.h" // E_GPU_SHADING_LANGUAGE
#include "EShaderTypes.h"
#include "irrString.h"
#include "vector3d.h"
#include "CVulkanHelpers.h"
#include "CSubresourceStates.h"
#include "CAccelerationStructure.h"

namespace irr
{
	namespace io
	{
		class IFileSystem;
	}

	namespace video
	{
		class CVulkanHardwareBuffer;
		class CVulkanTexture;

		//! The binding ranges of the convention above.
		static const u32 VulkanComputeSrvBindingBase = 0;
		static const u32 VulkanComputeUavBindingBase = 16;
		static const u32 VulkanComputeCbvBindingBase = 32;
		static const u32 VulkanComputeSamplerBindingBase = 48;
		//! One past the last binding number that stands for a slot. A shader may use higher ones, and
		//! any set: a register space does not change which slot a register names.
		static const u32 VulkanComputeMaxBindings = 64;
		//! Descriptor sets (register spaces) a compute shader may use, what every device guarantees.
		static const u32 VulkanComputeMaxSets = 4;

		//! Descriptor sets one pool of a CVulkanComputeArena holds.
		static const u32 VulkanComputeMaxDescriptorSets = 64;

		//! The descriptor sets and uniform ranges of the dispatches recorded into one command buffer.
		//! Grows on demand and is only rewound by reset(), once that command buffer has executed, so
		//! any number of dispatches can be in flight at once.
		class CVulkanComputeArena
		{
		public:
			explicit CVulkanComputeArena(const SVulkanContext& context) : Context(context) {}
			~CVulkanComputeArena();
			CVulkanComputeArena(const CVulkanComputeArena&) = delete;
			CVulkanComputeArena& operator=(const CVulkanComputeArena&) = delete;

			//! VK_NULL_HANDLE (logged) on failure.
			VkDescriptorSet allocateSet(VkDescriptorSetLayout layout);

			//! `size` bytes of mapped uniform memory in a single buffer, the start aligned for a
			//! uniform descriptor. Null (logged) on failure.
			u8* allocateUniform(VkDeviceSize size, VkBuffer& outBuffer, VkDeviceSize& outOffset);

			void reset();

		private:
			bool addPool();

			struct SChunk
			{
				VkBuffer Buffer = VK_NULL_HANDLE;
				VkDeviceMemory Memory = VK_NULL_HANDLE;
				u8* Mapped = nullptr;
				VkDeviceSize Capacity = 0;
			};

			const SVulkanContext& Context;
			std::vector<VkDescriptorPool> Pools;
			size_t CurrentPool = 0;
			std::vector<SChunk> Chunks;
			size_t CurrentChunk = 0;
			VkDeviceSize ChunkNext = 0;
		};

		//! A reflected block member: the Name -> {block, offset, size} table the setters look up in.
		struct SVulkanComputeVariable
		{
			core::stringc Name;
			s32 Block = 0; //!< Index into CVulkanComputeMaterial::Blocks, not the SPIR-V binding.
			u32 Offset = 0;
			u32 Size = 0;
			//! Only a 32-bit float 4x4 or 4x3 decorated RowMajor, what DXC emits for HLSL's default
			//! column_major and core::matrix4 wants transposed. A GLSL mat4 must NOT be.
			u8 TransposeFloats = 0; // 16 for a float4x4, 12 for a float4x3

			bool operator==(const SVulkanComputeVariable& other) const
			{
				return Name == other.Name && Block == other.Block && Offset == other.Offset && Size == other.Size &&
					TransposeFloats == other.TransposeFloats;
			}
		};

		//! A reflected uniform block; its values are in the SVulkanComputeConstants of the driver that
		//! dispatches.
		struct SVulkanComputeUniformBlock
		{
			core::stringc Name;
			u32 Set = 0;
			u32 Binding = 0;
			u32 Size = 0; //!< Bytes; the std140 size the reflector computed.
			//! Index in an array of blocks, each a block of its own here named "lights[i]".
			u32 Element = 0;
			bool PushConstant = false; //!< Travels in the command buffer, on no set or binding.
		};

		//! The CPU mirror of a kernel's uniform blocks, same indices as CVulkanComputeMaterial::Blocks.
		//! One per recording driver, as SVulkanUserConstants is for the graphics stages.
		struct SVulkanComputeConstants
		{
			std::vector<std::vector<u8>> Blocks;
			//! For a material with ReadsAccelerationStructures, by t# slot. All of them valid.
			VkAccelerationStructureKHR RayScenes[VulkanComputeUavBindingBase] = {};
		};

		//! One descriptor the shader declares, the unit the per-material layout is built from.
		struct SVulkanComputeBinding
		{
			u32 Set = 0;
			u32 Binding = 0;
			u32 Count = 1; //!< Array length; the elements take consecutive slots, as D3D registers do.
			VkDescriptorType Type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			//! For an image, what it is declared as; MAX_ENUM when any view will do.
			VkImageViewType ViewType = VK_IMAGE_VIEW_TYPE_MAX_ENUM;
			SVulkanSpirvImage::E_TEXEL_KIND TexelKind = SVulkanSpirvImage::ETK_FLOAT;
			VkFormat TexelFormat = VK_FORMAT_UNDEFINED; //!< For a texel buffer, as declared.
			bool AnyTexelFormat = false; //!< See relaxTexelBufferFormats().
			core::stringc Name; //!< Diagnostic only: a binding number says nothing in a log.
			//! Set on the hidden counter DXC emits for an HLSL Append/ConsumeStructuredBuffer (named
			//! "counter.var.<buffer>", one uint, its own binding number): the name of the buffer it
			//! counts for. The dispatch binds that buffer's counter (CVulkanHardwareBuffer::
			//! getCounterBuffer()) here, which is what makes copyStructureCount() work on Vulkan.
			core::stringc CounterOf;
		};

		//! A texture per kind of texel and of view, the latter by CVulkanTexture::getViewType(), for descriptors nothing
		//! suitable is bound to: zeros to sample, a texel to write into. The one of floats where the device has none
		//! of integers, null where it has no such view at all.
		struct SVulkanNullTextures
		{
			static const u32 Count = VulkanMultisampledView + 1;
			CVulkanTexture* Sampled[SVulkanSpirvImage::ETK_COUNT][Count] = {};
			CVulkanTexture* Storage[SVulkanSpirvImage::ETK_COUNT][Count] = {};

			CVulkanTexture* getSampled(VkImageViewType type, SVulkanSpirvImage::E_TEXEL_KIND kind) const
			{
				const u32 view = (u32)type < Count ? type : VK_IMAGE_VIEW_TYPE_2D;
				return Sampled[kind][view] ? Sampled[kind][view] : Sampled[SVulkanSpirvImage::ETK_FLOAT][view];
			}
			CVulkanTexture* getStorage(VkImageViewType type, SVulkanSpirvImage::E_TEXEL_KIND kind) const
			{
				const u32 view = (u32)type < Count ? type : VK_IMAGE_VIEW_TYPE_2D;
				return Storage[kind][view] ? Storage[kind][view] : Storage[SVulkanSpirvImage::ETK_FLOAT][view];
			}
		};

		//! What a dispatch binds, indexed by BINDING NUMBER (not by slot): the driver translates its
		//! SRV/UAV slots into this table with the bases above. What the shader declares and this table
		//! leaves empty reads as zeros and swallows writes -- the D3D11 semantics of an unbound slot,
		//! which callers rely on ("unbound reads 0").
		struct SVulkanComputeResources
		{
			struct SEntry
			{
				CVulkanHardwareBuffer* Buffer = nullptr;
				CVulkanTexture* Texture = nullptr;
				u32 Mip = 0; //!< the level a storage image binding writes
			};
			SEntry ByBinding[VulkanComputeMaxBindings];
			//! What s# uses, the sampler of the material's layer # as on D3D11. Null falls back to the
			//! one of the texture in slot t#.
			VkSampler Samplers[VulkanComputeUavBindingBase] = {};

			void setBuffer(u32 binding, CVulkanHardwareBuffer* buffer)
			{
				if (binding < VulkanComputeMaxBindings)
				{
					ByBinding[binding] = SEntry();
					ByBinding[binding].Buffer = buffer;
				}
			}

			void setTexture(u32 binding, CVulkanTexture* texture, u32 mip = 0)
			{
				if (binding < VulkanComputeMaxBindings)
				{
					ByBinding[binding] = SEntry();
					ByBinding[binding].Texture = texture;
					ByBinding[binding].Mip = mip;
				}
			}

			//! For one declaration whatever its number, which the ordinal dispatches go by.
			void setDeclared(const SVulkanComputeBinding* declaration, const SEntry& entry)
			{
				Declared.push_back(std::make_pair(declaration, entry));
			}

			//! What element `element` of `declaration` gets. An array does not run on from the t# range
			//! into the u# one.
			SEntry get(const SVulkanComputeBinding& declaration, u32 element) const
			{
				for (size_t i = 0; i < Declared.size(); ++i)
					if (Declared[i].first == &declaration)
						return element == 0 ? Declared[i].second : SEntry();
				const u32 rangeEnd = (declaration.Binding / VulkanComputeUavBindingBase + 1) * VulkanComputeUavBindingBase;
				const u32 binding = declaration.Binding + element;
				return (binding < rangeEnd && binding < VulkanComputeMaxBindings) ? ByBinding[binding] : SEntry();
			}

		private:
			std::vector<std::pair<const SVulkanComputeBinding*, SEntry> > Declared;
		};

		//! What dispatchRays() runs, see CVulkanComputeMaterial::compileRayTracing().
		struct SVulkanRayPipeline
		{
			SRayShaders Shaders;
			std::vector<VkShaderModule> Modules; //!< one for each source

			//! CVulkanDriver::createRayTables() makes these.
			VkBuffer Table = VK_NULL_HANDLE;
			VkDeviceMemory TableMemory = VK_NULL_HANDLE;
			VkStridedDeviceAddressRegionKHR RayGeneration = {}, Miss = {}, HitGroups = {};
		};

		//! A compute material: one VkShaderModule, its reflected uniform blocks and descriptor
		//! bindings, and the layout/pipeline built from them. An IMaterialRenderer so
		//! addMaterialRenderer() can hand back an E_MATERIAL_TYPE, the shape addComputeShader()
		//! has -- but it draws nothing, so the inherited hooks stay empty.
		class CVulkanComputeMaterial : public IMaterialRenderer
		{
		public:
			//! Owned: the driver must drop() its compute materials before the device goes.
			VkShaderModule Module = VK_NULL_HANDLE;
			//! Of a ray tracing material, which has no Module and is in all else like one with a compute shader.
			std::unique_ptr<SVulkanRayPipeline> Rays;
			VkPipelineStageFlags getPipelineStage() const
			{
				return Rays ? VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
			}
			VkPipelineBindPoint getBindPoint() const { return Rays ? VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR : VK_PIPELINE_BIND_POINT_COMPUTE; }
			VkShaderStageFlags getShaderStages() const
			{
				return Rays ? VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
					VK_SHADER_STAGE_ANY_HIT_BIT_KHR : VK_SHADER_STAGE_COMPUTE_BIT;
			}

			//! Every uniform block the shader declares, read-only once registered.
			std::vector<SVulkanComputeUniformBlock> Blocks;
			std::vector<SVulkanComputeVariable> Variables;
			//! Every descriptor, uniform blocks included, sorted by set and binding number.
			std::vector<SVulkanComputeBinding> Bindings;
			u32 SetCount = 0;         //!< One past the highest set declared.
			u32 PushConstantSize = 0; //!< Bytes, 0 without a push constant block.
			bool UsesSamplers = false; //!< Declares a sampler of its own or a combined one.
			bool UsesBindless = false; //!< Reads the arrays of IrrBindless.hlsl.
			bool ReadsAccelerationStructures = false;

			//! Built lazily by CVulkanCompute::ensurePipeline() from Bindings; owned here so they die
			//! with the module they were built for.
			VkDescriptorSetLayout SetLayouts[VulkanComputeMaxSets] = {};
			VkPipelineLayout PipelineLayout = VK_NULL_HANDLE;
			VkPipeline Pipeline = VK_NULL_HANDLE;
			bool CreatingPipeline = false; //!< on some thread, under CVulkanCompute::PipelineMutex

			IShaderConstantSetCallBack* CallBack = nullptr; //!< grab()'d by the driver, drop()'d here.
			s32 UserData = 0;
			core::stringc Name;       //!< Diagnostic only, for log messages.
			core::stringc EntryPoint; //!< Baked into the module; the pipeline needs it back.

			CVulkanComputeMaterial() = default;
			virtual ~CVulkanComputeMaterial();

			//! Compiles for EST_COMPUTE_SHADER and reflects. `sourceLength` is in BYTES, 0 meaning
			//! "measure it" -- except for EGSL_PCMP, whose words contain zero bytes. The last two
			//! arguments resolve `#include` (see CVulkanShaderCompiler::compileToSpirv()).
			bool compileFromSource(const SVulkanContext& context, E_GPU_SHADING_LANGUAGE lang,
				const c8* source, u32 sourceLength = 0, const c8* entryPoint = 0,
				io::IFileSystem* includeFileSystem = 0, const c8* includeDirectory = 0);

			//! The same for addRayTracingMaterial(), whose description is checked already.
			bool compileRayTracing(const SVulkanContext& context, const SRayTracingDesc& desc, io::IFileSystem* includeFileSystem);

			//! A bit for each slot t# with a scene.
			u32 getSceneSlots() const;

			bool isCompiled() const { return Module != VK_NULL_HANDLE || Rays; }
			VkShaderModule getModule() const { return Module; }

			const c8* getEntryPointName() const;

			//! The descriptor declared there, or 0.
			const SVulkanComputeBinding* findBinding(u32 set, u32 binding) const;

			//! The declared descriptor with this (source) name, or 0.
			const SVulkanComputeBinding* findBindingByName(const c8* name) const;

			//! Index into Blocks of the block behind one element of a uniform descriptor, or -1.
			s32 findBlock(const SVulkanComputeBinding& binding, u32 element) const;

			s32 getConstantBufferID(const c8* name) const; //!< Index into Blocks, or -1.

			void initConstants(SVulkanComputeConstants& constants) const; //!< Every block, zeroed.

			bool setConstantBuffer(SVulkanComputeConstants& constants, s32 id, const void* data,
				size_t dataSizeBytes) const;

			s32 getVariableID(const c8* name) const; //!< Index into Variables, or -1.

			//! Writes at the variable's offset, transposing when TransposeFloats says so, truncating
			//! rather than overflowing.
			bool setVariable(SVulkanComputeConstants& constants, s32 id, const f32* floats, int count) const;
			bool setVariable(SVulkanComputeConstants& constants, s32 id, const s32* ints, int count) const;

			//! Width-agnostic sibling of the above, which assume 4-byte elements. Never transposes.
			bool setVariableRaw(SVulkanComputeConstants& constants, s32 id, const void* data, u32 byteCount) const;

		private:
			//! Compiles, reflects and makes the module. Null (logged) on failure.
			VkShaderModule compileModule(const SVulkanContext& context, E_GPU_SHADING_LANGUAGE lang, const c8* source,
				u32 sourceLength, const c8* entryPoint, E_SHADER_TYPE stage, io::IFileSystem* includeFileSystem,
				const c8* includeDirectory, std::vector<u32>& spirv);

			//! Appends the module's descriptors, uniform blocks and members; false (logged) on a bad
			//! module, a set past VulkanComputeMaxSets, or two resources on one binding. What another module of
			//! the material has declared may be there again.
			//! `anyFormat`: see relaxTexelBufferFormats().
			bool reflectSpirv(const std::vector<u32>& spirv, const std::set<u32>& anyFormat);

			VkDevice Device = VK_NULL_HANDLE; //!< Captured so the destructor needs no context.
		};

		//! The compute half of the driver: the per-material layouts/pipelines, created on demand, and
		//! the recording of a dispatch. One per device, shared by the immediate driver and its deferred
		//! contexts: what a dispatch allocates comes from the arena of the command buffer it is recorded
		//! into, the constants from the driver recording it, and pipeline creation takes a lock.
		class CVulkanCompute
		{
		public:
			explicit CVulkanCompute(const SVulkanContext& context);

			~CVulkanCompute(); //!< Calls clear(); the device must already be idle.

			//! Builds the shared objects, once at start-up. False (logged) only stops the dispatches
			//! below, as a failed compute root signature does on D3D12.
			bool init();

			void clear(); //!< Destroys the shared objects. Idempotent.

			//! What a storage buffer descriptor nothing is bound to points at, for the graphics stages
			//! too: zeros in the t# range, a scratch in the u# one.
			VkBuffer getNullBuffer(bool unorderedAccess) const { return unorderedAccess ? NullWriteBuffer : NullReadBuffer; }

			//! The same for a texel buffer descriptor; null (logged) for a format the device cannot use.
			VkBufferView getNullTexelView(VkFormat format, bool unorderedAccess);
			//! And for an image. The driver's own, which outlives this object.
			void setNullTextures(const SVulkanNullTextures* textures) { NullTextures = textures; }

			//! The material's set layouts, pipeline layout and pipeline, created on the first ask
			//! (blocking). False (logged) when the device refuses one.
			/** \param background Not for a dispatch, for the statistics. */
			bool ensurePipeline(CVulkanComputeMaterial* material, bool background = false);
			//! The identifiers of a ray tracing material, whose pipeline is there.
			bool getRayTables(const CVulkanComputeMaterial& material, SRayTables& tables) const;

			//! Records one dispatch with every declared binding filled from `resources`: pipeline,
			//! descriptor set, the image layout transitions the bound textures need, then
			//! vkCmdDispatch, vkCmdTraceRaysKHR for a ray tracing material, or vkCmdDispatchIndirect when `indirectBuffer` is given, the group
			//! count being read from it at `indirectOffset`. `cmd` must be recording and NOT inside a
			//! rendering instance; the buffer barriers around it are the caller's. `bindless` are the two sets
			//! for a material that UsesBindless.
			bool dispatchBound(VkCommandBuffer cmd, CVulkanComputeArena& arena, CVulkanComputeMaterial* material,
				const SVulkanComputeConstants& constants,
				const SVulkanComputeResources& resources, const core::vector3d<u32>& groupCount,
				const VkDescriptorSet* bindless,
				VkBuffer indirectBuffer = VK_NULL_HANDLE, VkDeviceSize indirectOffset = 0);

			//! The two-buffer form, ordinal as the file header explains: `src` on the lowest storage
			//! buffer binding, `dst` on the next.
			bool dispatch(VkCommandBuffer cmd, CVulkanComputeArena& arena, CVulkanComputeMaterial* material,
				const SVulkanComputeConstants& constants,
				CVulkanHardwareBuffer* src, CVulkanHardwareBuffer* dst,
				const core::vector3d<u32>& groupCount, const VkDescriptorSet* bindless);

			//! Same with the output in a texture bound as a storage image, for a result sampled by
			//! later draws rather than read back. Leaves the image in VK_IMAGE_LAYOUT_GENERAL; the
			//! caller moves it back with barrierImageToShaderRead().
			bool dispatchToTexture(VkCommandBuffer cmd, CVulkanComputeArena& arena, CVulkanComputeMaterial* material,
				const SVulkanComputeConstants& constants,
				CVulkanHardwareBuffer* src, CVulkanTexture* dst,
				const core::vector3d<u32>& groupCount, const VkDescriptorSet* bindless);

			// --- Barriers, the driver's to call. They record into `cmd` and cannot fail. ---

			//! General form, for a caller with its own access/stage pair.
			static void bufferBarrier(VkCommandBuffer cmd, VkBuffer buffer,
				VkDeviceSize offset, VkDeviceSize size,
				VkAccessFlags srcAccess, VkAccessFlags dstAccess,
				VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage);

			//! Makes an upload or an earlier dispatch visible to the one about to be recorded.
			//! Either handle may be VK_NULL_HANDLE.
			//! `stage` here and below: CVulkanComputeMaterial::getPipelineStage() of what is dispatched.
			static void barrierBeforeDispatch(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst,
				VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

			//! SHADER_WRITE -> every later consumer: a dispatch or draw reading it, an indirect
			//! command reading it, and a read-back copy.
			static void barrierAfterDispatch(VkCommandBuffer cmd, VkBuffer dst,
				VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

			//! General image form, layout transition included, every mip and layer.
			static void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
				const SSubresourceRange& range, VkImageLayout oldLayout, VkImageLayout newLayout,
				VkAccessFlags srcAccess, VkAccessFlags dstAccess,
				VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage);

			//! Into VK_IMAGE_LAYOUT_GENERAL for storage-image writes, tracked layout updated. No-op
			//! when already there; public so a driver batching dispatches can hoist it.
			static void barrierImageToStorage(VkCommandBuffer cmd, CVulkanTexture* texture,
				const SSubresourceRange& range = SSubresourceRange(), VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

			//! The other half: back to SHADER_READ_ONLY_OPTIMAL, so the next draw can sample it.
			static void barrierImageToShaderRead(VkCommandBuffer cmd, CVulkanTexture* texture);

			bool isReady() const { return Ready; }

		private:
			//! Copies every block's scratch into one uniform buffer of `arena`, an aligned range per
			//! block, and fills `outOffsets` (Blocks order). False on an allocation failure only; a
			//! material without blocks succeeds with an empty table.
			bool uploadUniformBlocks(CVulkanComputeArena& arena, const CVulkanComputeMaterial* material,
				const SVulkanComputeConstants& constants,
				VkBuffer& outBuffer, std::vector<VkDeviceSize>& outOffsets);

			//! The lowest-numbered storage buffer bindings and the first storage image, for the
			//! ordinal dispatches.
			void findOrdinalBindings(const CVulkanComputeMaterial* material,
				const SVulkanComputeBinding*& outFirstBuffer, const SVulkanComputeBinding*& outSecondBuffer,
				const SVulkanComputeBinding*& outImage) const;

			//! Whether `texture` can back a descriptor of that declaration.
			static bool isUsable(const CVulkanTexture* texture, const SVulkanComputeBinding& binding);
			//! Once per device: a dispatch goes ahead as on D3D11, but nothing bound is usually a mistake.
			void warnUnbound(const SVulkanComputeBinding& binding, u32 element);
			std::atomic<bool> WarnedUnbound{ false };

			//! The two stand-ins for a declared-but-unbound storage buffer: a zero-filled one for the
			//! SRV range (reads give 0, as a null D3D11 SRV does) and a scratch one for the UAV range
			//! and for the counter of an unbound append buffer (writes land nowhere that matters).
			bool createNullBuffers();

			const SVulkanContext& Context;

			bool Ready = false;
			std::mutex PipelineMutex; //!< ensurePipeline(): several threads may want a new kernel at once.
			std::condition_variable PipelineCreated;

			static const VkDeviceSize NullBufferSize = 1024 * 1024;
			VkBuffer NullReadBuffer = VK_NULL_HANDLE;
			VkDeviceMemory NullReadMemory = VK_NULL_HANDLE;
			VkBuffer NullWriteBuffer = VK_NULL_HANDLE;
			VkDeviceMemory NullWriteMemory = VK_NULL_HANDLE;
			struct SNullTexelView
			{
				VkFormat Format;
				bool UnorderedAccess;
				VkBufferView View;
			};
			std::vector<SNullTexelView> NullTexelViews;
			std::mutex NullTexelViewMutex;
			const SVulkanNullTextures* NullTextures = nullptr;
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
