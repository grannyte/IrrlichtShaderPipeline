// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// A user shader material -- what addHighLevelShaderMaterial() and friends create, the counterpart of
// the user-shader half of CD3D12MaterialRenderer. The built-in E_MATERIAL_TYPEs stay in
// CVulkanMaterialRenderer: they need neither a compiler nor reflection.
//
// A material owns one VkShaderModule per stage, compiled from GLSL/HLSL/pre-compiled SPIR-V through
// CVulkanShaderCompiler, plus what a hand-written SPIR-V reflector found in each module: the uniform
// blocks (name, set, binding, size) with a CPU scratch mirror each, the variables inside them, and
// the merged descriptor binding list a VkDescriptorSetLayout is built from. Only sets
// 0..MaxUserDescriptorSets-1 are the user's; a shader reaching into DriverDescriptorSet is rejected.
//
// OnSetMaterial()/OnRender() keep their empty inherited body -- Vulkan wants all state up front at
// pipeline-creation time, so the driver reads the fields below directly. isTransparent() IS wired up:
// scene code sorts solid vs. transparent nodes on it.

#ifndef __C_VULKAN_USER_MATERIAL_H_INCLUDED__
#define __C_VULKAN_USER_MATERIAL_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include <vector>

#include "IVertexDescriptor.h" // IMaterialRenderer::OnRender() needs this, not included by IMaterialRenderer.h itself
#include "IMaterialRenderer.h"
#include "IShaderConstantSetCallBack.h"
#include "IGPUProgrammingServices.h" // E_GPU_SHADING_LANGUAGE
#include "EShaderTypes.h"
#include "irrString.h"
#include "CVulkanHelpers.h"
#include "CVulkanPipelineCache.h" // SVulkanPipelineKey::EBlendMode, MaxUserDescriptorSets
#include "CVulkanShaderCompiler.h"
#include "CVulkanVertexDescriptor.h"

namespace irr
{
	namespace video
	{
		//! The five programmable graphics stages a user material can carry, used as an index into the
		//! per-stage arrays below. Compute is not served here: it has no draw and its own driver path.
		enum E_VULKAN_USER_STAGE
		{
			EVUS_VERTEX = 0,
			EVUS_FRAGMENT,
			EVUS_GEOMETRY,
			EVUS_HULL,   //!< Tessellation control in Vulkan terms.
			EVUS_DOMAIN, //!< Tessellation evaluation.
			EVUS_COUNT
		};

		//! One stage handed to compileFromSource(). Source is HLSL/GLSL text or, for EGSL_PCMP, the
		//! SPIR-V words themselves -- which contain zero bytes, so SourceLength is mandatory there.
		struct SVulkanUserShaderStageSource
		{
			const c8* Source = nullptr;
			u32 SourceLength = 0;   //!< In BYTES; 0 means "null-terminated, measure it".
			const c8* EntryPoint = nullptr; //!< 0 or "" is read as "main", as the compiler does.
			const c8* FileName = nullptr; //!< File the source came from: diagnostics and relative includes.
		};

		//! A reflected member of a uniform block: the same Name -> {block, offset, size} table
		//! SD3D12UserShaderVariable holds on the D3D12 side.
		struct SVulkanUserShaderVariable
		{
			core::stringc Name;
			s32 Block = 0; //!< Index into the stage's block vector, not the SPIR-V binding.
			u32 Offset = 0;
			u32 Size = 0;
			//! Set only for a 4x4 or 4x3 float matrix decorated RowMajor in SPIR-V, which is what DXC emits
			//! for HLSL's default column_major (SPIR-V majorness mirrors HLSL's), so it wants exactly
			//! the transpose SD3D12UserShaderVariable::TransposeFloats applies. GLSL's default
			//! (ColMajor, or undecorated) does NOT: core::matrix4's 16 floats already land in a std140
			//! column-major mat4 as the intended transform, row-major-with-row-vectors and
			//! column-major-with-column-vectors sharing one memory layout, and transposing them would
			//! deform every piece of geometry the shader touches.
			u8 TransposeFloats = 0; // 16 for a float4x4, 12 for a float4x3
		};

		//! A reflected uniform block. Set/Binding place it in the descriptor set layout; its values
		//! are in the SVulkanUserConstants of whichever driver draws.
		struct SVulkanUserUniformBlock
		{
			core::stringc Name;
			u32 Set = 0;
			u32 Binding = 0;
			u32 Size = 0; //!< Bytes; the std140 size the reflector computed.
			//! Index in an array of blocks ("ConstantBuffer<T> lights[4]"): each element is a block of
			//! its own here, named "lights[i]". 0 for a plain block.
			u32 Element = 0;
		};

		//! The CPU mirror of a material's uniform blocks: the constant setters write into it and the
		//! driver uploads it once per draw. Each recording driver has its own, so that the immediate
		//! driver and a deferred context can draw with one material from two threads.
		struct SVulkanUserConstants
		{
			std::vector<std::vector<u8>> Blocks[EVUS_COUNT]; //!< Same indices as CVulkanUserMaterial::Blocks.
		};

		//! Set number of a push constant block: it lives in the pipeline layout, in no descriptor set.
		const u32 VulkanPushConstantSet = ~0u;

		//! One descriptor the shaders declare. Stages declaring the same (Set, Binding) share an entry
		//! and OR their stage bit into StageFlags, which is what a VkDescriptorSetLayoutBinding needs.
		struct SVulkanUserDescriptorBinding
		{
			u32 Set = 0;
			u32 Binding = 0;
			VkDescriptorType Type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			u32 Count = 1; //!< Array length of the declaration; 1 when it is not an array.
			//! For an image, what it is declared as; MAX_ENUM when any view will do.
			VkImageViewType ViewType = VK_IMAGE_VIEW_TYPE_MAX_ENUM;
			SVulkanSpirvImage::E_TEXEL_KIND TexelKind = SVulkanSpirvImage::ETK_FLOAT;
			VkFormat TexelFormat = VK_FORMAT_UNDEFINED; //!< For a texel buffer, as declared.
			bool AnyTexelFormat = false; //!< See relaxTexelBufferFormats().
			VkShaderStageFlags StageFlags = 0;
			core::stringc Name; //!< Diagnostic only: a binding number says nothing in a log.
			//! Set on the hidden counter of an append/consume buffer: the name of that buffer.
			core::stringc CounterOf;
		};

		class CVulkanUserMaterial : public IMaterialRenderer
		{
		public:
			//! Compiled modules, indexed by E_VULKAN_USER_STAGE. Owned: destroyed by the destructor.
			VkShaderModule Modules[EVUS_COUNT] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
				VK_NULL_HANDLE, VK_NULL_HANDLE };

			//! Reflection output, per stage. Read-only once the material is registered.
			std::vector<SVulkanUserUniformBlock> Blocks[EVUS_COUNT];
			std::vector<SVulkanUserShaderVariable> Variables[EVUS_COUNT];

			//! Every descriptor the material declares, merged across stages -- feed it to
			//! getDescriptorSetLayoutBindings() to build one VkDescriptorSetLayout per used set.
			std::vector<SVulkanUserDescriptorBinding> DescriptorBindings;

			//! Bit s set means set s carries at least one binding. A pipeline layout has no holes, so
			//! the driver still plugs an empty layout into every unused set below the highest used one.
			u32 UsedSetMask = 0;

			//! Stages declaring a push constant block (0 = none) and the bytes the largest one spans.
			//! The blocks sit in Blocks with VulkanPushConstantSet as their set number.
			VkShaderStageFlags PushConstantStages = 0;
			u32 PushConstantSize = 0;

			//! Whether a stage reads a storage buffer in the t# range, or declares anything in the
			//! u# range: only then does a draw have to look at the buffers bound to those slots.
			bool ReadsStorageBuffers = false;
			bool ReadsAccelerationStructures = false;
			bool UsesUnorderedAccess = false;
			//! A stage has SV_RenderTargetArrayIndex or gl_Layer, which a pass with a view mask rules out.
			bool NamesSlice = false;
			bool UsesBindless = false; //!< A stage reads the arrays of IrrBindless.hlsl.

			IShaderConstantSetCallBack* CallBack = nullptr; //!< grab()'d by the driver, drop()'d here.
			s32 UserData = 0;
			core::stringc Name; //!< Diagnostic: the material name, for log messages.

			//! Entry point actually baked into each module, "main" unless the caller asked otherwise;
			//! the pipeline needs the name back at VkPipelineShaderStageCreateInfo time.
			core::stringc EntryPoints[EVUS_COUNT];

			//! Blend state, copied at registration from the base material -- a user shader has none of
			//! its own, exactly as CD3D12MaterialRenderer inherits it from its BaseMaterialType.
			SVulkanPipelineKey::EBlendMode BlendMode = SVulkanPipelineKey::EBlendMode::None;
			VkBlendFactor CustomSrcColorFactor = VK_BLEND_FACTOR_ONE;
			VkBlendFactor CustomDstColorFactor = VK_BLEND_FACTOR_ZERO;
			VkBlendFactor CustomSrcAlphaFactor = VK_BLEND_FACTOR_ONE;
			VkBlendFactor CustomDstAlphaFactor = VK_BLEND_FACTOR_ZERO;
			VkBlendOp CustomBlendOp = VK_BLEND_OP_ADD;

			//! Base E_MATERIAL_TYPE the blend fields above were copied from. Also read so a shader
			//! based on EMT_ONETEXTURE_BLEND still decodes its per-instance factors.
			E_MATERIAL_TYPE BaseMaterialType = EMT_SOLID;

			//! The vertexTypeOut of addHighLevelShaderMaterial(): set before compileFromSource() by
			//! the driver when the device has transform feedback, it is patched into the geometry
			//! stage as its capture layout (see CVulkanSpirvXfb.h). grab()'d; dropped here.
			IVertexDescriptor* StreamOutputLayout = nullptr;
			//! True once the geometry stage carries transform feedback decorations: the material's
			//! draws capture into the bound stream-output buffer and rasterize nothing.
			bool StreamOutput = false;

			//! A material of addMeshShaderMaterial(), set before compileFromSource(): EVUS_VERTEX holds the
			//! mesh shader and EVUS_HULL the amplification shader, if any.
			bool Mesh = false;

			//! Where HLSL #includes are opened; set before compileFromSource(), 0 falls back to fopen().
			io::IFileSystem* FileSystem = nullptr;

			//! The vertex stage's inputs by D3D semantic, valid when SemanticVertexInputs is set: a
			//! DXC module numbers its inputs in declaration order, so attributes are matched by name.
			std::vector<SVulkanVertexSemanticInput> VertexInputs;
			bool SemanticVertexInputs = false;

			CVulkanUserMaterial() = default;
			virtual ~CVulkanUserMaterial();

			virtual bool isTransparent() const _IRR_OVERRIDE_
			{
				return BlendMode != SVulkanPipelineKey::EBlendMode::None;
			}

			//! Compiles and reflects the whole material. `stages` is an array of EVUS_COUNT entries;
			//! vertex and fragment are mandatory, geometry optional, hull/domain a pair. Returns false
			//! -- logged, compiler diagnostics included -- so the caller drops the object unregistered.
			bool compileFromSource(const SVulkanContext& context, E_GPU_SHADING_LANGUAGE lang,
				const SVulkanUserShaderStageSource* stages);

			VkShaderModule getModule(E_VULKAN_USER_STAGE stage) const
			{
				return ((u32)stage < (u32)EVUS_COUNT) ? Modules[stage] : VK_NULL_HANDLE;
			}

			//! Never 0: an empty stored name means the module was built with "main".
			const c8* getEntryPoint(E_VULKAN_USER_STAGE stage) const;

			//! Fills `outBindings` (cleared first) with the bindings of one set, ready for
			//! getOrCreateDescriptorSetLayout(). Empty is legitimate: that is an unused set's layout.
			void getDescriptorSetLayoutBindings(u32 set, std::vector<VkDescriptorSetLayoutBinding>& outBindings) const;

			//! The binding of that name in the shared list, 0 when no stage declares one.
			const SVulkanUserDescriptorBinding* findDescriptorBinding(const c8* name) const;

			//! The reflected blocks of one stage, so callers can walk all five in a loop. 0 on a bad
			//! stage, mirroring CD3D12MaterialRenderer::getStageBuffers().
			std::vector<SVulkanUserUniformBlock>* getStageBlocks(E_VULKAN_USER_STAGE stage);
			const std::vector<SVulkanUserUniformBlock>* getStageBlocks(E_VULKAN_USER_STAGE stage) const;

			//! E_SHADER_TYPE (the public shader-constant API) -> E_VULKAN_USER_STAGE. False for a type
			//! this material cannot carry, EST_COMPUTE_SHADER included. EST_STREAM_OUTPUT_SHADER is the
			//! geometry stage: the D3D11 driver compiles a stream-output geometry shader under that
			//! name, so constants set through it must land on the same stage.
			static bool stageFromShaderType(E_SHADER_TYPE type, E_VULKAN_USER_STAGE& outStage);

			//! Mirrors CD3D12MaterialRenderer::getConstantBufferID(): index into the stage's blocks,
			//! or -1 when the name is unknown.
			s32 getConstantBufferID(const c8* name, E_SHADER_TYPE stage) const;

			//! Every block of every stage, zeroed.
			void initConstants(SVulkanUserConstants& constants) const;

			//! Overwrites the whole block `id` of `stage`, truncated to its size -- the "raw struct"
			//! shortcut alongside writing variable by variable.
			bool setConstantBuffer(SVulkanUserConstants& constants, s32 id, const void* data, size_t dataSizeBytes,
				E_SHADER_TYPE stage) const;

			//! Index into the stage's variables, the id the driver's getVertexShaderConstantID() and
			//! its siblings hand back. -1 when unknown.
			s32 getVariableID(const c8* name, E_SHADER_TYPE stage) const;

			//! Writes `count` floats at the variable's reflected offset, transposing a 4x4 matrix when
			//! TransposeFloats says so, and truncating rather than overflowing a smaller variable.
			bool setVariable(SVulkanUserConstants& constants, s32 id, const f32* floats, int count, E_SHADER_TYPE stage) const;
			bool setVariable(SVulkanUserConstants& constants, s32 id, const s32* ints, int count, E_SHADER_TYPE stage) const;

			//! Width-agnostic sibling of the two above: the typed ones assume 4-byte elements, so a
			//! 64-bit type set through them would copy only half its bytes. Never transposes.
			bool setVariableRaw(SVulkanUserConstants& constants, s32 id, const void* data, u32 byteCount,
				E_SHADER_TYPE stage) const;

		private:
			//! Walks a SPIR-V module and appends what it declares to the stage's blocks/variables and
			//! to the shared binding list. False (logged) on a malformed module or a descriptor set
			//! outside the user range; unsupported declarations are warned about and skipped.
			//! `anyFormat`: see relaxTexelBufferFormats().
			bool reflectSpirv(const std::vector<u32>& spirv, E_VULKAN_USER_STAGE stage,
				VkShaderStageFlagBits stageBit, const c8* stageName, const std::set<u32>& anyFormat);

			//! Compiles one stage and turns the words into a module. False (logged) on either failure.
			bool compileStage(const SVulkanContext& context, E_GPU_SHADING_LANGUAGE lang,
				const SVulkanUserShaderStageSource& source, E_VULKAN_USER_STAGE stage);

			//! Copies a just-written range into every OTHER stage declaring the same (set, binding).
			//! One Vulkan descriptor is shared by all stages, unlike a D3D12 per-stage root table, so
			//! without this the two mirrors of a shared block would drift apart and one go stale.
			void mirrorBlockWrite(SVulkanUserConstants& constants, E_VULKAN_USER_STAGE stage, size_t blockIndex,
				u32 offset, const void* data, u32 byteCount) const;

			//! Adds a (set, binding) to DescriptorBindings, or ORs the stage bit into the existing
			//! entry. False (logged) when two stages declare one t# as different kinds of resource, a
			//! warning for any other pair of descriptor types.
			bool addDescriptorBinding(u32 set, u32 binding, VkDescriptorType type, u32 count,
				VkShaderStageFlags stageBit, const core::stringc& name, const SVulkanSpirvImage* image = nullptr,
				bool anyTexelFormat = false);
			//! CNullDriver::E_SHADER_RESOURCE_KIND of the registers t0.. in set 0.
			u8 ResourceKinds[MATERIAL_MAX_TEXTURES] = {};

			//! Captured by compileFromSource() so the destructor needs no context.
			VkDevice Device = VK_NULL_HANDLE;

			//! Decided once per material by compileFromSource(), read by compileStage().
			E_VULKAN_USER_STAGE LastPreRasterStage = EVUS_VERTEX;
			bool PreferFlowControl = false;
			bool IeeeStrict = false;
			bool HlslSource = false;
			//! The mesh shader, kept until the pixel shader is linked to it.
			std::vector<u32> MeshSpirv;
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
