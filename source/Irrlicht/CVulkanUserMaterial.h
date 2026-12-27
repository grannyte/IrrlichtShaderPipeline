// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// A user shader material -- what addHighLevelShaderMaterial() and friends create, the counterpart of
// the user-shader half of CD3D12MaterialRenderer. The built-in E_MATERIAL_TYPEs stay in
// CVulkanMaterialRenderer: they need neither a compiler nor reflection.
//
// A material owns one VkShaderModule per stage, compiled from GLSL/HLSL/pre-compiled SPIR-V through
// CVulkanShaderCompiler, plus what a hand-written SPIR-V reflector found in each module: the uniform
// blocks (name, set, binding, size), the variables inside them, and the merged descriptor binding list a VkDescriptorSetLayout is built from. Only sets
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

			//! The reflected uniform blocks and what is in them; the space is the set and the register the
			//! binding. The values are in the material or the driver, see CShaderConstantRecorder.
			std::shared_ptr<SShaderConstantLayout> Constants = std::make_shared<SShaderConstantLayout>();

			//! Every descriptor the material declares, merged across stages -- feed it to
			//! getDescriptorSetLayoutBindings() to build one VkDescriptorSetLayout per used set.
			std::vector<SVulkanUserDescriptorBinding> DescriptorBindings;

			//! Bit s set means set s carries at least one binding. A pipeline layout has no holes, so
			//! the driver still plugs an empty layout into every unused set below the highest used one.
			u32 UsedSetMask = 0;

			//! Stages declaring a push constant block (0 = none) and the bytes the largest one spans.
			//! Constants has the blocks, in the space SShaderConstantBuffer::PUSH_CONSTANTS.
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

			virtual std::shared_ptr<const SShaderConstantLayout> getConstantLayout() const override { return Constants; }

			//! The uniform block there, 0 when there is none. Of several stages that have it, the longest
			//! one, which holds all of them; their values are the same.
			const SShaderConstantBuffer* findBlock(u32 set, u32 binding, u32 element) const;

		private:
			//! Walks a SPIR-V module and appends what it declares to the constants of the stage and
			//! to the shared binding list. False (logged) on a malformed module or a descriptor set
			//! outside the user range; unsupported declarations are warned about and skipped.
			//! `anyFormat`: see relaxTexelBufferFormats().
			bool reflectSpirv(const std::vector<u32>& spirv, E_VULKAN_USER_STAGE stage,
				VkShaderStageFlagBits stageBit, const c8* stageName, const std::set<u32>& anyFormat);

			//! Compiles one stage and turns the words into a module. False (logged) on either failure.
			bool compileStage(const SVulkanContext& context, E_GPU_SHADING_LANGUAGE lang,
				const SVulkanUserShaderStageSource& source, E_VULKAN_USER_STAGE stage);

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
