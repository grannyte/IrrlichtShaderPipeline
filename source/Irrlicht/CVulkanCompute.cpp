// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanCompute.h"
#include "CVulkanPipelineStore.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_
#include "CVulkanShaderCompiler.h"
#include "CVulkanHardwareBuffer.h"
#include "CVulkanTexture.h"
#include "CVulkanPipelineCache.h" // vulkanHandleHash()
#include "BindlessShaderInclude.h"
#include "matrix4.h"
#include "os.h"
#include <string.h>
#include <algorithm>

namespace irr
{
	namespace video
	{
		namespace
		{
			// --- The slice of the SPIR-V binary format this reflector needs ---
			// Same hand-written approach, and the same symbol-table-indexed-by-id walk, as the
			// reflector CVulkanUserMaterial.cpp carries for the graphics stages. That one lives in an
			// anonymous namespace (internal linkage, nothing declared in a header), so it cannot be
			// called from here; the parsing helpers are duplicated instead, trimmed to what a compute
			// shader declares. No external reflection library.
			enum
			{
				SpvOpName = 5, SpvOpMemberName = 6, SpvOpEntryPoint = 15,
				SpvOpTypeBool = 20, SpvOpTypeInt = 21, SpvOpTypeFloat = 22, SpvOpTypeVector = 23,
				SpvOpTypeMatrix = 24, SpvOpTypeImage = 25, SpvOpTypeSampler = 26,
				SpvOpTypeSampledImage = 27, SpvOpTypeArray = 28, SpvOpTypeRuntimeArray = 29,
				SpvOpTypeStruct = 30, SpvOpTypePointer = 32, SpvOpConstant = 43, SpvOpVariable = 59,
				SpvOpDecorate = 71, SpvOpMemberDecorate = 72, SpvOpTypeAccelerationStructureKHR = 5341
			};

			enum
			{
				SpvDecorationBlock = 2, SpvDecorationBufferBlock = 3, SpvDecorationRowMajor = 4,
				SpvDecorationColMajor = 5, SpvDecorationArrayStride = 6, SpvDecorationMatrixStride = 7,
				SpvDecorationBinding = 33, SpvDecorationDescriptorSet = 34, SpvDecorationOffset = 35
			};

			enum
			{
				SpvStorageClassUniformConstant = 0, SpvStorageClassUniform = 2,
				SpvStorageClassPushConstant = 9, SpvStorageClassStorageBuffer = 12
			};

			//! SPIR-V majorness is the mirror of the source language's: a SPIR-V matrix is a list of
			//! columns, an HLSL one a list of rows.
			enum { SpirvMajorUndecorated = 0, SpirvMajorCol = 1, SpirvMajorRow = 2 };

			const u32 SpirvNoValue = 0xFFFFFFFFu;
			const u32 SpirvMaxIdBound = 4u * 1024u * 1024u;

			struct SSpirvId
			{
				u16 Op = 0;
				u32 Word0 = 0;
				u32 Word1 = 0;
				u32 Value = 0;
				u32 Set = SpirvNoValue;
				u32 Binding = SpirvNoValue;
				u32 ArrayStride = 0;
				bool IsBlock = false;
				bool IsBufferBlock = false;
				SVulkanSpirvImage Image; //!< of an OpTypeImage
				core::stringc Name;
				std::vector<u32> MemberTypes;
				std::vector<core::stringc> MemberNames;
				std::vector<u32> MemberOffsets;
				std::vector<u32> MemberMatrixStrides;
				std::vector<u8> MemberMajor;
			};

			struct SSpirvVariable
			{
				u32 TypeId = 0;
				u32 ResultId = 0;
				u32 StorageClass = 0;
			};

			void ensureMemberSlot(SSpirvId& id, u32 member)
			{
				if (id.MemberNames.size() <= member)
				{
					id.MemberNames.resize(member + 1);
					id.MemberOffsets.resize(member + 1, SpirvNoValue);
					id.MemberMatrixStrides.resize(member + 1, 0);
					id.MemberMajor.resize(member + 1, (u8)SpirvMajorUndecorated);
				}
			}

			//! Packed four bytes per word, low byte first, NUL-terminated, word padded.
			core::stringc decodeSpirvString(const u32* words, u32 maxWords)
			{
				core::stringc text;

				for (u32 i = 0; i < maxWords; ++i)
				{
					const u32 word = words[i];

					for (u32 b = 0; b < 4; ++b)
					{
						const c8 character = (c8)((word >> (b * 8)) & 0xFF);
						if (!character)
							return text;
						text += character;
					}
				}

				return text;
			}

			//! Size in bytes inside a block. `matrixStride` and `major` are the
			//! decorations of the MEMBER being measured, which is where SPIR-V puts them.
			u32 spirvTypeSize(const std::vector<SSpirvId>& ids, u32 typeId, u32 matrixStride, u8 major, u32 depth)
			{
				if (typeId >= ids.size() || depth > 16)
					return 0;

				const SSpirvId& type = ids[typeId];

				switch (type.Op)
				{
				case SpvOpTypeBool:
					return 4;
				case SpvOpTypeInt:
				case SpvOpTypeFloat:
					return type.Word0 / 8; // Word0 is the width in bits
				case SpvOpTypeVector:
					return type.Word1 * spirvTypeSize(ids, type.Word0, 0, (u8)SpirvMajorUndecorated, depth + 1);
				case SpvOpTypeMatrix:
				{
					const u32 columns = type.Word1;
					u32 rows = 0;
					if (type.Word0 < ids.size() && ids[type.Word0].Op == SpvOpTypeVector)
						rows = ids[type.Word0].Word1;
					const u32 stride = matrixStride ? matrixStride : 16;
					const u32 vectors = (major == SpirvMajorRow) ? rows : columns, components = (major == SpirvMajorRow) ? columns : rows;
					const u32 component = type.Word0 < ids.size() ?
						spirvTypeSize(ids, ids[type.Word0].Word0, 0, (u8)SpirvMajorUndecorated, depth + 1) : 4;
					return vectors ? stride * (vectors - 1) + components * component : 0;
				}
				case SpvOpTypeArray:
				{
					u32 length = 0;
					if (type.Word1 < ids.size() && ids[type.Word1].Op == SpvOpConstant)
						length = ids[type.Word1].Value;
					// D3D packing lets the next member start right behind the last element.
					const u32 element = spirvTypeSize(ids, type.Word0, matrixStride, major, depth + 1);
					const u32 stride = type.ArrayStride ? type.ArrayStride : element;
					return length ? stride * (length - 1) + element : 0;
				}
				case SpvOpTypeStruct:
				{
					// SPIR-V records no cumulative size: it is the highest member end.
					u32 size = 0;

					for (size_t m = 0; m < type.MemberTypes.size(); ++m)
					{
						const u32 offset = (m < type.MemberOffsets.size()) ? type.MemberOffsets[m] : SpirvNoValue;
						if (offset == SpirvNoValue)
							continue;
						const u32 memberStride = (m < type.MemberMatrixStrides.size()) ? type.MemberMatrixStrides[m] : 0;
						const u8 memberMajor = (m < type.MemberMajor.size()) ? type.MemberMajor[m] : (u8)SpirvMajorUndecorated;
						const u32 end = offset + spirvTypeSize(ids, type.MemberTypes[m], memberStride, memberMajor, depth + 1);
						if (end > size)
							size = end;
					}

					return depth ? size : (size + 15u) & ~15u; // a block is whole registers
				}
				default:
					return 0;
				}
			}

			//! The floats of a matrix a core::matrix4 fills transposed (float4x4, float4x3), or 0.
			//! See SVulkanComputeVariable.
			u8 spirvTransposeFloats(const std::vector<SSpirvId>& ids, u32 typeId, u8 major)
			{
				if (major != SpirvMajorRow || typeId >= ids.size())
					return 0;

				const SSpirvId& matrix = ids[typeId];
				if (matrix.Op != SpvOpTypeMatrix || matrix.Word1 != 4 || matrix.Word0 >= ids.size())
					return 0;

				const SSpirvId& column = ids[matrix.Word0];
				if (column.Op != SpvOpTypeVector || (column.Word1 != 4 && column.Word1 != 3) || column.Word0 >= ids.size())
					return 0;

				const SSpirvId& component = ids[column.Word0];
				return (component.Op == SpvOpTypeFloat && component.Word0 == 32) ? (u8)(4 * column.Word1) : 0;
			}

			void logCompute(const c8* what, const c8* detail, ELOG_LEVEL level)
			{
				core::stringc message = "CVulkanCompute: ";
				message += what;
				if (detail)
					message += detail;
				os::Printer::log(message.c_str(), level);
			}

			//! Whether a library has this shader, with a line in the log when not.
			bool hasRayShader(const std::vector<u32>& spirv, const SRayShaders::SShader& shader)
			{
				static const u32 models[] = { 5313, 5317, 5316, 5315 }; // RayGenerationKHR, MissKHR, ClosestHitKHR, AnyHitKHR
				for (size_t i = SpirvHeaderSize / sizeof(u32); i < spirv.size() && spirv[i] >> 16; i += spirv[i] >> 16)
				{
					const u32 words = spirv[i] >> 16;
					if ((spirv[i] & 0xffff) == SpvOpEntryPoint && words >= 4 && i + words <= spirv.size() && spirv[i + 1] == models[shader.Stage] &&
						decodeSpirvString(&spirv[i + 3], words - 3) == shader.EntryPoint)
						return true;
				}
				core::stringc message = "the source has no function with [shader(\"";
				message += SRayShaders::getStageName(shader.Stage);
				message += "\")] and this name: ";
				logCompute(message.c_str(), shader.EntryPoint.c_str(), ELL_ERROR);
				return false;
			}

			bool bindingLess(const SVulkanComputeBinding& a, const SVulkanComputeBinding& b)
			{
				return a.Set != b.Set ? a.Set < b.Set : a.Binding < b.Binding;
			}
		}

		// ============================== CVulkanComputeMaterial ==============================

		//! The module and the objects built on it are this object's own, so they die with it -- the
		//! driver must drop() its compute materials before the device goes.
		CVulkanComputeMaterial::~CVulkanComputeMaterial()
		{
			if (Device)
			{
				if (Pipeline != VK_NULL_HANDLE && vk::DestroyPipeline)
					vk::DestroyPipeline(Device, Pipeline, nullptr);
				if (PipelineLayout != VK_NULL_HANDLE && vk::DestroyPipelineLayout)
					vk::DestroyPipelineLayout(Device, PipelineLayout, nullptr);
				for (u32 set = 0; set < VulkanComputeMaxSets; ++set)
					if (SetLayouts[set] != VK_NULL_HANDLE && vk::DestroyDescriptorSetLayout)
						vk::DestroyDescriptorSetLayout(Device, SetLayouts[set], nullptr);
				if (Module != VK_NULL_HANDLE && vk::DestroyShaderModule)
					vk::DestroyShaderModule(Device, Module, nullptr);
				if (Rays)
				{
					for (const VkShaderModule module : Rays->Modules)
						vk::DestroyShaderModule(Device, module, nullptr);
					vk::DestroyBuffer(Device, Rays->Table, nullptr);
					vk::FreeMemory(Device, Rays->TableMemory, nullptr);
				}
			}
			Pipeline = VK_NULL_HANDLE;
			PipelineLayout = VK_NULL_HANDLE;
			for (u32 set = 0; set < VulkanComputeMaxSets; ++set)
				SetLayouts[set] = VK_NULL_HANDLE;
			Module = VK_NULL_HANDLE;

			if (CallBack)
			{
				CallBack->drop();
				CallBack = nullptr;
			}
		}

		const c8* CVulkanComputeMaterial::getEntryPointName() const
		{
			return EntryPoint.size() ? EntryPoint.c_str() : "main";
		}

		const SVulkanComputeBinding* CVulkanComputeMaterial::findBinding(u32 set, u32 binding) const
		{
			for (size_t i = 0; i < Bindings.size(); ++i)
				if (Bindings[i].Set == set && Bindings[i].Binding == binding)
					return &Bindings[i];
			return nullptr;
		}

		const SVulkanComputeBinding* CVulkanComputeMaterial::findBindingByName(const c8* name) const
		{
			if (!name)
				return nullptr;
			for (size_t i = 0; i < Bindings.size(); ++i)
				if (Bindings[i].CounterOf.size() == 0 && Bindings[i].Name == name)
					return &Bindings[i];
			return nullptr;
		}

		s32 CVulkanComputeMaterial::findBlock(const SVulkanComputeBinding& binding, u32 element) const
		{
			for (size_t i = 0; i < Blocks.size(); ++i)
				if (!Blocks[i].PushConstant && Blocks[i].Set == binding.Set &&
					Blocks[i].Binding == binding.Binding && Blocks[i].Element == element)
					return (s32)i;
			return -1;
		}

		bool CVulkanComputeMaterial::compileFromSource(const SVulkanContext& context,
			E_GPU_SHADING_LANGUAGE lang, const c8* source, u32 sourceLength, const c8* entryPoint,
			io::IFileSystem* includeFileSystem, const c8* includeDirectory)
		{
			std::vector<u32> spirv;
			const c8* const name = (entryPoint && entryPoint[0]) ? entryPoint : "main";
			Module = compileModule(context, lang, source, sourceLength, name, EST_COMPUTE_SHADER, includeFileSystem, includeDirectory, spirv);
			EntryPoint = name;
			return Module != VK_NULL_HANDLE;
		}

		bool CVulkanComputeMaterial::compileRayTracing(const SVulkanContext& context, const SRayTracingDesc& desc,
			io::IFileSystem* includeFileSystem)
		{
			Rays.reset(new SVulkanRayPipeline());
			Rays->Shaders.set(desc);
			for (u32 i = 0; i < Rays->Shaders.Sources.size(); ++i)
			{
				std::vector<u32> spirv;
				const VkShaderModule module = compileModule(context, EGSL_DEFAULT, Rays->Shaders.Sources[i], 0, "",
					EST_RAY_TRACING_SHADER, includeFileSystem, nullptr, spirv);
				if (module == VK_NULL_HANDLE)
					return false;
				Rays->Modules.push_back(module);
				for (const SRayShaders::SShader& shader : Rays->Shaders.Shaders)
					if (shader.Source == i && !hasRayShader(spirv, shader))
						return false;
			}
			return true;
		}

		u32 CVulkanComputeMaterial::getSceneSlots() const
		{
			u32 slots = 0;
			for (const SVulkanComputeBinding& binding : Bindings)
				for (u32 slot = binding.Binding; binding.Type == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR &&
					slot < binding.Binding + binding.Count && slot < VulkanComputeUavBindingBase; ++slot)
					slots |= 1u << slot;
			return slots;
		}

		VkShaderModule CVulkanComputeMaterial::compileModule(const SVulkanContext& context,
			E_GPU_SHADING_LANGUAGE lang, const c8* source, u32 sourceLength, const c8* name, E_SHADER_TYPE stage,
			io::IFileSystem* includeFileSystem, const c8* includeDirectory, std::vector<u32>& spirv)
		{
			if (!source || (sourceLength == 0 && source[0] == 0))
			{
				logCompute("compileFromSource: a compute shader source is required", nullptr, ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			if (!context.Device || !vk::CreateShaderModule)
			{
				logCompute("compileFromSource: no device, or vkCreateShaderModule was never resolved",
					nullptr, ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			if (!CVulkanShaderCompiler::isLanguageSupported(lang))
			{
				logCompute("this build cannot compile shaders written in ",
					CVulkanShaderCompiler::getLanguageName(lang), ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			// Captured up front so the destructor can release the module even if a later step fails.
			Device = context.Device;
			core::stringc compileError;
			SVulkanHlslStageOptions options;
			options.FormatlessStorage = context.HasFormatlessStorage;
			options.DirectXLayout = context.HasScalarBlockLayout;
			options.Bindless = context.HasBindless;
			options.Target = context.HlslTarget;

			if (!CVulkanShaderCompiler::compileToSpirv(source, sourceLength, name,
				stage, lang, spirv, compileError, includeFileSystem, includeDirectory, false, &options, context.ShaderCache))
			{
				core::stringc message = stage == EST_RAY_TRACING_SHADER ? "ray tracing shader compilation failed (" :
					"compute shader compilation failed (";
				message += CVulkanShaderCompiler::getLanguageName(lang);
				message += "): ";
				message += compileError;
				logCompute(message.c_str(), nullptr, ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			// Reflect first: a module whose declarations no layout can express is worth rejecting
			// before it costs a VkShaderModule.
			std::set<u32> anyFormat;
			const std::vector<u32> relaxed = relaxTexelBufferFormats(spirv, context.HasFormatlessStorage, anyFormat);
			if (!reflectSpirv(spirv, anyFormat))
				return VK_NULL_HANDLE;

			VkShaderModuleCreateInfo createInfo = {};
			createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
			createInfo.codeSize = relaxed.size() * sizeof(u32); // bytes, not words
			createInfo.pCode = relaxed.data();

			VkShaderModule module = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanCompute: vkCreateShaderModule",
				vk::CreateShaderModule(context.Device, &createInfo, nullptr, &module)))
				return VK_NULL_HANDLE;
			return module;
		}

		bool CVulkanComputeMaterial::reflectSpirv(const std::vector<u32>& spirv, const std::set<u32>& anyFormat)
		{
			if (spirv.size() < SpirvHeaderSize / sizeof(u32) || spirv[0] != SpirvMagicWord)
			{
				logCompute("not a host-order SPIR-V module, cannot be reflected", nullptr, ELL_ERROR);
				return false;
			}

			const u32 bound = spirv[3]; // word 3 of the header, the exclusive upper bound of every id
			if (bound == 0 || bound > SpirvMaxIdBound)
			{
				logCompute("implausible SPIR-V id bound, module rejected", nullptr, ELL_ERROR);
				return false;
			}

			// Result ids are dense and below the bound, so a flat array indexed by id is the symbol
			// table; anything not recognised below is stepped over by its own word count.
			std::vector<SSpirvId> ids((size_t)bound);
			std::vector<SSpirvVariable> variables;
			// Pass one fills the symbol table; nothing is interpreted yet, so the order the module
			// lists names, decorations and types in does not matter.
			size_t offset = SpirvHeaderSize / sizeof(u32);

			while (offset < spirv.size())
			{
				const u32* words = &spirv[offset];
				const u32 wordCount = words[0] >> 16;
				const u16 opcode = (u16)(words[0] & 0xFFFFu);

				if (wordCount == 0 || offset + wordCount > spirv.size())
				{
					logCompute("truncated SPIR-V instruction stream", nullptr, ELL_ERROR);
					return false;
				}

				switch (opcode)
				{
				case SpvOpName:
					if (wordCount >= 3 && words[1] < bound)
						ids[words[1]].Name = decodeSpirvString(words + 2, wordCount - 2);
					break;
				case SpvOpMemberName:
					if (wordCount >= 4 && words[1] < bound)
					{
						SSpirvId& id = ids[words[1]];
						ensureMemberSlot(id, words[2]);
						id.MemberNames[words[2]] = decodeSpirvString(words + 3, wordCount - 3);
					}
					break;
				case SpvOpDecorate:
					if (wordCount >= 3 && words[1] < bound)
					{
						SSpirvId& id = ids[words[1]];
						switch (words[2])
						{
						case SpvDecorationBlock: id.IsBlock = true; break;
						case SpvDecorationBufferBlock: id.IsBufferBlock = true; break;
						case SpvDecorationArrayStride: if (wordCount >= 4) id.ArrayStride = words[3]; break;
						case SpvDecorationBinding: if (wordCount >= 4) id.Binding = words[3]; break;
						case SpvDecorationDescriptorSet: if (wordCount >= 4) id.Set = words[3]; break;
						default: break;
						}
					}
					break;
				case SpvOpMemberDecorate:
					if (wordCount >= 4 && words[1] < bound)
					{
						SSpirvId& id = ids[words[1]];
						ensureMemberSlot(id, words[2]);
						switch (words[3])
						{
						case SpvDecorationOffset: if (wordCount >= 5) id.MemberOffsets[words[2]] = words[4]; break;
						case SpvDecorationMatrixStride: if (wordCount >= 5) id.MemberMatrixStrides[words[2]] = words[4]; break;
						case SpvDecorationRowMajor: id.MemberMajor[words[2]] = (u8)SpirvMajorRow; break;
						case SpvDecorationColMajor: id.MemberMajor[words[2]] = (u8)SpirvMajorCol; break;
						default: break;
						}
					}
					break;
				case SpvOpTypeBool:
				case SpvOpTypeSampler:
				case SpvOpTypeAccelerationStructureKHR:
					if (wordCount >= 2 && words[1] < bound)
						ids[words[1]].Op = opcode;
					break;
				case SpvOpTypeImage:
					if (wordCount >= 9 && words[1] < bound)
					{
						ids[words[1]].Op = opcode;
						ids[words[1]].Image.read(words);
						if (words[2] < bound && ids[words[2]].Op == SpvOpTypeInt)
							ids[words[1]].Image.Kind = ids[words[2]].Word1 ? SVulkanSpirvImage::ETK_SINT : SVulkanSpirvImage::ETK_UINT;
					}
					break;
				case SpvOpTypeInt: // width, signedness
					if (wordCount >= 4 && words[1] < bound)
					{
						ids[words[1]].Op = opcode;
						ids[words[1]].Word0 = words[2];
						ids[words[1]].Word1 = words[3];
					}
					break;
				case SpvOpTypeFloat:
				case SpvOpTypeRuntimeArray:
				case SpvOpTypeSampledImage:
					if (wordCount >= 3 && words[1] < bound)
					{
						ids[words[1]].Op = opcode;
						ids[words[1]].Word0 = words[2];
					}
					break;
				case SpvOpTypeVector:
				case SpvOpTypeMatrix:
				case SpvOpTypeArray:
					if (wordCount >= 4 && words[1] < bound)
					{
						ids[words[1]].Op = opcode;
						ids[words[1]].Word0 = words[2];
						ids[words[1]].Word1 = words[3];
					}
					break;
				case SpvOpTypePointer:
					if (wordCount >= 4 && words[1] < bound)
					{
						ids[words[1]].Op = opcode;
						ids[words[1]].Word0 = words[3]; // pointee type
						ids[words[1]].Word1 = words[2]; // storage class
					}
					break;
				case SpvOpTypeStruct:
					if (wordCount >= 2 && words[1] < bound)
					{
						SSpirvId& id = ids[words[1]];
						id.Op = opcode;
						id.MemberTypes.assign(words + 2, words + wordCount);
					}
					break;
				case SpvOpConstant:
					// Only the low word is kept: array lengths are the sole use. The result id sits
					// in words[2] here, after the result TYPE, as in OpVariable below.
					if (wordCount >= 4 && words[2] < bound)
					{
						ids[words[2]].Op = opcode;
						ids[words[2]].Value = words[3];
					}
					break;
				case SpvOpVariable:
					if (wordCount >= 4 && words[2] < bound)
					{
						SSpirvVariable variable;
						variable.TypeId = words[1];
						variable.ResultId = words[2];
						variable.StorageClass = words[3];
						variables.push_back(variable);
					}
					break;
				default:
					break;
				}

				offset += wordCount;
			}

			// What other modules of the material have declared.
			const size_t otherBindings = Bindings.size(), otherBlocks = Blocks.size();
			const auto differs = [](const core::stringc& name)
			{
				logCompute("the shaders of the material declare different things at one register, or one with another type: ",
					name.c_str(), ELL_ERROR);
				return false;
			};

			// Pass two: every variable is complete now, whatever order its parts appeared in. Each
			// descriptor becomes one SVulkanComputeBinding; a uniform block additionally gets its
			// scratch mirror and member table.
			for (size_t v = 0; v < variables.size(); ++v)
			{
				const SSpirvVariable& variable = variables[v];
				if (variable.TypeId >= ids.size() || ids[variable.TypeId].Op != SpvOpTypePointer)
					continue;

				u32 typeId = ids[variable.TypeId].Word0;

				// An array of descriptors is declared as an array of the resource type; peel it off,
				// keeping its length as the descriptor count.
				u32 descriptorCount = 1;
				while (typeId < ids.size() && ids[typeId].Op == SpvOpTypeArray)
				{
					const u32 lengthId = ids[typeId].Word1;
					const u32 length = (lengthId < ids.size() && ids[lengthId].Op == SpvOpConstant) ?
						ids[lengthId].Value : 1;
					descriptorCount *= length ? length : 1;
					typeId = ids[typeId].Word0;
				}

				if (typeId >= ids.size())
					continue;

				const SSpirvId& type = ids[typeId];
				const SSpirvId& self = ids[variable.ResultId];
				// GLSL without an explicit "set = N" emits no DescriptorSet decoration and means 0.
				const u32 set = (self.Set == SpirvNoValue) ? 0 : self.Set;
				const u32 binding = self.Binding;
				if (type.Op == SpvOpTypeRuntimeArray && (set == BindlessTextureSet || set == BindlessBufferSet))
				{
					UsesBindless = true;
					continue;
				}
				// Written by the same setters as any other block, it only travels differently.
				const bool pushConstant = variable.StorageClass == SpvStorageClassPushConstant;

				VkDescriptorType descriptorType = VK_DESCRIPTOR_TYPE_MAX_ENUM;
				const SVulkanSpirvImage* image = nullptr;
				bool isUniformBlock = false;

				if (variable.StorageClass == SpvStorageClassUniformConstant)
				{
					if (type.Op == SpvOpTypeImage)
					{
						image = &type.Image;
						descriptorType = image->getDescriptorType();
					}
					else if (type.Op == SpvOpTypeSampledImage)
					{
						if (type.Word0 < ids.size() && ids[type.Word0].Op == SpvOpTypeImage)
							image = &ids[type.Word0].Image;
						// A texel buffer here is GLSL's samplerBuffer.
						descriptorType = (image && image->isTexelBuffer()) ?
							VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					}
					else if (type.Op == SpvOpTypeSampler)
						descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
					else if (type.Op == SpvOpTypeAccelerationStructureKHR)
					{
						descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
						ReadsAccelerationStructures = true;
					}
					else if (type.Op == SpvOpTypeRuntimeArray)
					{
						logCompute("an array of resources needs a length: ", self.Name.c_str(), ELL_ERROR);
						return false;
					}
					else
						continue; // an opaque type this reflector does not know; nothing to bind
				}
				else if (variable.StorageClass == SpvStorageClassStorageBuffer ||
					(variable.StorageClass == SpvStorageClassUniform && type.IsBufferBlock))
				{
					descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				}
				else if ((variable.StorageClass == SpvStorageClassUniform || pushConstant) &&
					type.Op == SpvOpTypeStruct && type.IsBlock)
				{
					descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
					isUniformBlock = true;
				}
				else
				{
					continue; // inputs, outputs, workgroup memory, private variables
				}

				if (!pushConstant && binding == SpirvNoValue)
				{
					logCompute("a resource has no binding decoration and cannot be laid out: ",
						(self.Name.size() ? self.Name : type.Name).c_str(), ELL_ERROR);
					return false;
				}

				if (!pushConstant && set >= VulkanComputeMaxSets)
				{
					logCompute("compute resources must live in descriptor sets (register spaces) 0 to 3: ",
						(self.Name.size() ? self.Name : type.Name).c_str(), ELL_ERROR);
					return false;
				}

				const SVulkanComputeBinding* const existing = pushConstant ? nullptr : findBinding(set, binding);
				SVulkanComputeBinding* const shared = existing && size_t(existing - Bindings.data()) < otherBindings ?
					&Bindings[existing - Bindings.data()] : nullptr;
				if (existing && !shared)
				{
					core::stringc message = "two resources share binding ";
					message += core::stringc(binding);
					message += " (";
					message += existing->Name;
					message += " and ";
					message += self.Name.size() ? self.Name : type.Name;
					message += "); give them distinct [[vk::binding]]/layout(binding) numbers";
					logCompute(message.c_str(), nullptr, ELL_ERROR);
					return false;
				}

				SVulkanComputeBinding entry;
				entry.Set = set;
				entry.Binding = binding;
				entry.Count = descriptorCount;
				entry.Type = descriptorType;
				if (image && image->isTexelBuffer())
				{
					entry.TexelFormat = image->getFormat(VK_FORMAT_R32_SFLOAT);
					entry.AnyTexelFormat = anyFormat.count(type.Op == SpvOpTypeSampledImage ? type.Word0 : typeId) != 0;
				}
				else if (image)
				{
					entry.ViewType = image->getViewType();
					entry.TexelKind = image->Kind;
				}
				entry.Name = self.Name.size() ? self.Name : type.Name;
				if (descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER || descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
					UsesSamplers = true;
				// DXC's hidden append/consume counter: "counter.var.<buffer>", a one-uint storage
				// buffer on a binding of its own. Remembered by the buffer it belongs to, so the
				// dispatch can bind that buffer's counter rather than treating it as a slot.
				static const c8* const counterPrefix = "counter.var.";
				static const u32 counterPrefixLength = 12;
				if (descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER &&
					entry.Name.size() > counterPrefixLength &&
					entry.Name.subString(0, counterPrefixLength) == counterPrefix)
				{
					entry.CounterOf = entry.Name.subString(counterPrefixLength,
						(s32)entry.Name.size() - counterPrefixLength);
				}
				if (shared && (shared->Type != entry.Type || shared->Count != entry.Count || shared->ViewType != entry.ViewType ||
					shared->TexelKind != entry.TexelKind || shared->TexelFormat != entry.TexelFormat || shared->CounterOf != entry.CounterOf))
					return differs(entry.Name);
				if (shared && !isUniformBlock)
				{
					shared->AnyTexelFormat = shared->AnyTexelFormat && entry.AnyTexelFormat;
					continue;
				}
				if (!isUniformBlock)
				{
					Bindings.push_back(entry);
					SetCount = core::max_(SetCount, set + 1);
					continue;
				}

				// The block name is the struct's: the cbuffer name on the HLSL side (DXC prefixes it
				// with "type.") and the block name on the GLSL one.
				core::stringc blockName = type.Name;
				if (blockName.size() > 5 && blockName.subString(0, 5) == "type.")
					blockName = blockName.subString(5, (s32)blockName.size() - 5);
				// "ConstantBuffer<T> x" and a push constant are known by their variable, as D3D reflects
				// them: the struct behind them is only a type and may serve several.
				if (blockName.size() == 0 || ((descriptorCount != 1 || pushConstant ||
					(blockName.size() > 15 && blockName.subString(0, 15) == "ConstantBuffer.")) && self.Name.size()))
					blockName = self.Name;

				SVulkanComputeUniformBlock block;
				block.Name = blockName;
				block.Set = set;
				block.Binding = binding;
				block.PushConstant = pushConstant;
				block.Size = spirvTypeSize(ids, typeId, 0, (u8)SpirvMajorUndecorated, 0);

				if (block.Size == 0)
				{
					logCompute("uniform block with no laid-out member, skipped: ",
						blockName.c_str(), ELL_WARNING);
					continue;
				}

				// When another module has it already, the members have to be the same.
				s32 known = shared ? findBlock(*shared, 0) : -1;
				for (size_t b = 0; pushConstant && b < otherBlocks; ++b)
					if (Blocks[b].PushConstant)
						known = (s32)b;
				if (known >= 0 ? Blocks[known].Size != block.Size || (Blocks[known].Name != blockName && Blocks[known].Name != blockName + "[0]") :
					shared != nullptr)
					return differs(blockName);

				if (known >= 0)
					;
				else if (pushConstant)
					PushConstantSize = block.Size;
				else
				{
					Bindings.push_back(entry);
					SetCount = core::max_(SetCount, set + 1);
				}

				const s32 blockIndex = known >= 0 ? known : (s32)Blocks.size();
				const auto inBlock = [&](const SVulkanComputeVariable& v) { return v.Block == blockIndex && v.Name.findFirst('.') < 0; };
				size_t others = known >= 0 ? std::count_if(Variables.begin(), Variables.end(), inBlock) : 0;
				for (u32 element = 0; known < 0 && element < descriptorCount; ++element)
				{
					block.Element = element;
					if (descriptorCount != 1)
					{
						block.Name = blockName;
						block.Name += "[";
						block.Name += core::stringc(element);
						block.Name += "]";
					}
					Blocks.push_back(block);
				}

				for (size_t m = 0; m < type.MemberTypes.size(); ++m)
				{
					const u32 memberOffset = (m < type.MemberOffsets.size()) ? type.MemberOffsets[m] : SpirvNoValue;
					if (memberOffset == SpirvNoValue)
						continue;

					SVulkanComputeVariable member;
					member.Name = (m < type.MemberNames.size()) ? type.MemberNames[m] : core::stringc();
					if (member.Name.size() == 0)
						continue; // a module stripped of its debug names has nothing to look up

					const u32 memberStride = (m < type.MemberMatrixStrides.size()) ? type.MemberMatrixStrides[m] : 0;
					const u8 memberMajor = (m < type.MemberMajor.size()) ? type.MemberMajor[m] : (u8)SpirvMajorUndecorated;
					member.Block = blockIndex;
					member.Offset = memberOffset;
					member.Size = spirvTypeSize(ids, type.MemberTypes[m], memberStride, memberMajor, 1);
					member.TransposeFloats = spirvTransposeFloats(ids, type.MemberTypes[m], memberMajor);
					if (known >= 0)
					{
						if (std::find(Variables.begin(), Variables.end(), member) == Variables.end())
							return differs(blockName);
						--others;
						continue;
					}
					Variables.push_back(member);

					// In an array of blocks the plain name is element 0's; every element has
					// "block[i].member".
					const core::stringc memberName = member.Name;
					for (u32 element = 0; descriptorCount != 1 && element < descriptorCount; ++element)
					{
						member.Block = blockIndex + (s32)element;
						member.Name = Blocks[member.Block].Name;
						member.Name += ".";
						member.Name += memberName;
						Variables.push_back(member);
					}
				}
				if (others)
					return differs(blockName);
			}

			std::sort(Bindings.begin(), Bindings.end(), bindingLess);
			return true;
		}

		s32 CVulkanComputeMaterial::getConstantBufferID(const c8* name) const
		{
			if (!name)
				return -1;

			for (size_t i = 0; i < Blocks.size(); ++i)
				if (Blocks[i].Name == name)
					return (s32)i;

			return -1;
		}

		void CVulkanComputeMaterial::initConstants(SVulkanComputeConstants& constants) const
		{
			constants.Blocks.resize(Blocks.size());
			for (size_t b = 0; b < Blocks.size(); ++b)
				constants.Blocks[b].assign(Blocks[b].Size, 0);
		}

		bool CVulkanComputeMaterial::setConstantBuffer(SVulkanComputeConstants& constants, s32 id,
			const void* data, size_t dataSizeBytes) const
		{
			if (id < 0 || (size_t)id >= constants.Blocks.size() || !data)
				return false;

			// Truncating rather than refusing keeps a caller passing an oversized struct working, the
			// same tolerance the D3D12 constant setters have.
			std::vector<u8>& scratch = constants.Blocks[id];
			memcpy(scratch.data(), data, dataSizeBytes < scratch.size() ? dataSizeBytes : scratch.size());
			return true;
		}

		s32 CVulkanComputeMaterial::getVariableID(const c8* name) const
		{
			if (!name)
				return -1;

			for (size_t i = 0; i < Variables.size(); ++i)
				if (Variables[i].Name == name)
					return (s32)i;

			return -1;
		}

		bool CVulkanComputeMaterial::setVariableRaw(SVulkanComputeConstants& constants, s32 id,
			const void* data, u32 byteCount) const
		{
			if (id < 0 || (size_t)id >= Variables.size() || !data || byteCount == 0)
				return false;

			const SVulkanComputeVariable& variable = Variables[id];
			if (variable.Block < 0 || (size_t)variable.Block >= constants.Blocks.size())
				return false;

			std::vector<u8>& scratch = constants.Blocks[variable.Block];
			if (variable.Offset >= scratch.size())
				return false;

			// Up to the end of the block, not of the variable: a struct may be written over a whole
			// cbuffer through its first member, as on D3D.
			const u32 bytes = core::min_(byteCount, (u32)scratch.size() - variable.Offset);

			memcpy(scratch.data() + variable.Offset, data, bytes);
			return true;
		}

		bool CVulkanComputeMaterial::setVariable(SVulkanComputeConstants& constants, s32 id,
			const f32* floats, int count) const
		{
			if (id < 0 || (size_t)id >= Variables.size() || !floats || count <= 0)
				return false;

			// core::matrix4 is the only shape worth transposing, and only when the reflector saw the
			// RowMajor decoration DXC emits -- see SVulkanComputeVariable.
			if (Variables[id].TransposeFloats && count >= Variables[id].TransposeFloats)
			{
				core::matrix4 transposed;
				memcpy(transposed.pointer(), floats, 16 * sizeof(f32));
				transposed = transposed.getTransposed();
				return setVariableRaw(constants, id, transposed.pointer(), Variables[id].TransposeFloats * sizeof(f32));
			}

			return setVariableRaw(constants, id, floats, (u32)count * sizeof(f32));
		}

		bool CVulkanComputeMaterial::setVariable(SVulkanComputeConstants& constants, s32 id,
			const s32* ints, int count) const
		{
			if (!ints || count <= 0)
				return false;
			return setVariableRaw(constants, id, ints, (u32)count * sizeof(s32));
		}

		// ================================ CVulkanComputeArena ================================

		CVulkanComputeArena::~CVulkanComputeArena()
		{
			if (!Context.Device)
				return;
			for (size_t i = 0; i < Pools.size(); ++i)
				vk::DestroyDescriptorPool(Context.Device, Pools[i], nullptr);
			for (size_t i = 0; i < Chunks.size(); ++i)
			{
				vk::DestroyBuffer(Context.Device, Chunks[i].Buffer, nullptr);
				vk::FreeMemory(Context.Device, Chunks[i].Memory, nullptr); // unmaps it as well
			}
		}

		void CVulkanComputeArena::reset()
		{
			for (size_t i = 0; i < Pools.size() && i <= CurrentPool; ++i)
				vk::ResetDescriptorPool(Context.Device, Pools[i], 0);
			CurrentPool = 0;
			CurrentChunk = 0;
			ChunkNext = 0;
		}

		bool CVulkanComputeArena::addPool()
		{
			// Each set with as many descriptors of a kind as the slot convention allows.
			VkDescriptorPoolSize poolSizes[9] = {};
			poolSizes[0].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			poolSizes[0].descriptorCount = 32 * VulkanComputeMaxDescriptorSets;
			poolSizes[1].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			poolSizes[1].descriptorCount = 16 * VulkanComputeMaxDescriptorSets;
			poolSizes[2].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			poolSizes[2].descriptorCount = 16 * VulkanComputeMaxDescriptorSets;
			poolSizes[3].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			poolSizes[3].descriptorCount = 16 * VulkanComputeMaxDescriptorSets;
			poolSizes[4].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			poolSizes[4].descriptorCount = 16 * VulkanComputeMaxDescriptorSets;
			poolSizes[5].type = VK_DESCRIPTOR_TYPE_SAMPLER;
			poolSizes[5].descriptorCount = 16 * VulkanComputeMaxDescriptorSets;
			poolSizes[6].type = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
			poolSizes[6].descriptorCount = 16 * VulkanComputeMaxDescriptorSets;
			poolSizes[7].type = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
			poolSizes[7].descriptorCount = 16 * VulkanComputeMaxDescriptorSets;
			poolSizes[8].type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
			poolSizes[8].descriptorCount = 16 * VulkanComputeMaxDescriptorSets;

			VkDescriptorPoolCreateInfo poolInfo = {};
			poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			poolInfo.maxSets = VulkanComputeMaxDescriptorSets;
			poolInfo.poolSizeCount = Context.HasRayQuery ? 9 : 8;
			poolInfo.pPoolSizes = poolSizes;

			VkDescriptorPool pool = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanComputeArena: vkCreateDescriptorPool",
				vk::CreateDescriptorPool(Context.Device, &poolInfo, nullptr, &pool)))
				return false;
			Pools.push_back(pool);
			return true;
		}

		VkDescriptorSet CVulkanComputeArena::allocateSet(VkDescriptorSetLayout layout)
		{
			if (layout == VK_NULL_HANDLE)
				return VK_NULL_HANDLE;

			VkDescriptorSetAllocateInfo allocInfo = {};
			allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocInfo.descriptorSetCount = 1;
			allocInfo.pSetLayouts = &layout;

			for (;;)
			{
				bool freshPool = false;
				if (CurrentPool >= Pools.size())
				{
					if (!addPool())
						return VK_NULL_HANDLE;
					freshPool = true;
				}

				allocInfo.descriptorPool = Pools[CurrentPool];
				VkDescriptorSet set = VK_NULL_HANDLE;
				const VkResult result = vk::AllocateDescriptorSets(Context.Device, &allocInfo, &set);
				if (result == VK_SUCCESS)
					return set;
				// An empty pool that cannot hold the set never will.
				if ((result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL) || freshPool)
				{
					vulkanFailed("CVulkanComputeArena: vkAllocateDescriptorSets", result);
					return VK_NULL_HANDLE;
				}
				++CurrentPool;
			}
		}

		u8* CVulkanComputeArena::allocateUniform(VkDeviceSize size, VkBuffer& outBuffer, VkDeviceSize& outOffset)
		{
			const VkDeviceSize alignment = Context.DeviceProperties.limits.minUniformBufferOffsetAlignment
				? Context.DeviceProperties.limits.minUniformBufferOffsetAlignment : 16;

			for (; CurrentChunk < Chunks.size(); ++CurrentChunk, ChunkNext = 0)
			{
				const VkDeviceSize offset = (ChunkNext + alignment - 1) & ~(alignment - 1);
				if (offset + size > Chunks[CurrentChunk].Capacity)
					continue;
				outBuffer = Chunks[CurrentChunk].Buffer;
				outOffset = offset;
				ChunkNext = offset + size;
				return Chunks[CurrentChunk].Mapped + offset;
			}

			// 64 KB holds a few hundred ordinary dispatches; each further chunk doubles.
			SChunk chunk;
			chunk.Capacity = Chunks.empty() ? 64 * 1024 : Chunks.back().Capacity * 2;
			while (chunk.Capacity < size)
				chunk.Capacity *= 2;
			if (!createVulkanBuffer(Context, chunk.Capacity, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				chunk.Buffer, chunk.Memory))
				return nullptr;
			void* mapped = nullptr;
			if (vulkanFailed("CVulkanComputeArena: vkMapMemory",
				vk::MapMemory(Context.Device, chunk.Memory, 0, VK_WHOLE_SIZE, 0, &mapped)))
			{
				vk::DestroyBuffer(Context.Device, chunk.Buffer, nullptr);
				vk::FreeMemory(Context.Device, chunk.Memory, nullptr);
				return nullptr;
			}
			chunk.Mapped = static_cast<u8*>(mapped);
			Chunks.push_back(chunk);
			CurrentChunk = Chunks.size() - 1;
			ChunkNext = size;
			outBuffer = chunk.Buffer;
			outOffset = 0;
			return chunk.Mapped;
		}

		// ================================== CVulkanCompute ==================================

		// The context is held by reference, not copied: the driver owns it and outlives this object.
		CVulkanCompute::CVulkanCompute(const SVulkanContext& context)
			: Context(context)
		{
		}

		CVulkanCompute::~CVulkanCompute()
		{
			clear();
		}

		bool CVulkanCompute::init()
		{
			if (!Context.Device || !vk::CreateDescriptorSetLayout || !vk::CreatePipelineLayout ||
				!vk::CreateDescriptorPool || !vk::CreateComputePipelines || !vk::CmdDispatch)
			{
				logCompute("init: no device, or the compute entry points were never resolved",
					nullptr, ELL_ERROR);
				return false;
			}

			if (!createNullBuffers())
			{
				clear();
				return false;
			}

			Ready = true;
			return true;
		}

		bool CVulkanCompute::createNullBuffers()
		{
			// Host-visible so they can be zeroed by a memset, and big enough that a kernel indexing
			// an unbound buffer by thread id stays inside them (past the end robustBufferAccess
			// returns zeros anyway, which is the same answer).
			const VkMemoryPropertyFlags hostFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
				VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
			const VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
				VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT |
				VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

			VkBuffer* buffers[2] = { &NullReadBuffer, &NullWriteBuffer };
			VkDeviceMemory* memories[2] = { &NullReadMemory, &NullWriteMemory };
			for (u32 i = 0; i < 2; ++i)
			{
				if (!createVulkanBuffer(Context, NullBufferSize, usage, hostFlags, *buffers[i], *memories[i]))
					return false;
				void* mapped = nullptr;
				if (vulkanFailed("CVulkanCompute: vkMapMemory (null buffer)",
					vk::MapMemory(Context.Device, *memories[i], 0, VK_WHOLE_SIZE, 0, &mapped)))
					return false;
				memset(mapped, 0, (size_t)NullBufferSize);
				vk::UnmapMemory(Context.Device, *memories[i]);
			}
			return true;
		}

		VkBufferView CVulkanCompute::getNullTexelView(VkFormat format, bool unorderedAccess)
		{
			std::lock_guard<std::mutex> lock(NullTexelViewMutex);
			for (size_t i = 0; i < NullTexelViews.size(); ++i)
				if (NullTexelViews[i].Format == format && NullTexelViews[i].UnorderedAccess == unorderedAccess)
					return NullTexelViews[i].View;
			// A null one is remembered as well: the format will not become usable later.
			const SNullTexelView entry = { format, unorderedAccess, createVulkanTexelView(Context,
				getNullBuffer(unorderedAccess), NullBufferSize, format, unorderedAccess) };
			NullTexelViews.push_back(entry);
			return entry.View;
		}

		// The per-material pipelines and layouts belong to the materials (see the destructor of
		// CVulkanComputeMaterial); only the shared objects are released here.
		void CVulkanCompute::clear()
		{
			if (!Context.Device)
				return;

			Ready = false;

			for (size_t i = 0; i < NullTexelViews.size(); ++i)
				if (NullTexelViews[i].View != VK_NULL_HANDLE)
					vk::DestroyBufferView(Context.Device, NullTexelViews[i].View, nullptr);
			NullTexelViews.clear();

			VkBuffer* buffers[2] = { &NullReadBuffer, &NullWriteBuffer };
			VkDeviceMemory* memories[2] = { &NullReadMemory, &NullWriteMemory };
			for (u32 i = 0; i < 2; ++i)
			{
				if (*buffers[i] != VK_NULL_HANDLE && vk::DestroyBuffer)
					vk::DestroyBuffer(Context.Device, *buffers[i], nullptr);
				if (*memories[i] != VK_NULL_HANDLE && vk::FreeMemory)
					vk::FreeMemory(Context.Device, *memories[i], nullptr);
				*buffers[i] = VK_NULL_HANDLE;
				*memories[i] = VK_NULL_HANDLE;
			}
		}

		bool CVulkanCompute::ensurePipeline(CVulkanComputeMaterial* material, bool background)
		{
			if (!material || !material->isCompiled())
				return false;
			std::unique_lock<std::mutex> lock(PipelineMutex);
			while (material->CreatingPipeline)
				PipelineCreated.wait(lock);
			if (material->Pipeline != VK_NULL_HANDLE)
				return true;
			if (!Context.Device)
				return false;

			for (u32 set = 0; set < material->SetCount; ++set)
			{
				if (material->SetLayouts[set] != VK_NULL_HANDLE)
					continue;

				// Visible to compute, or to ray tracing, only: there is no other stage in this layout. A set nothing is
				// declared in still needs one, a pipeline layout has no holes.
				std::vector<VkDescriptorSetLayoutBinding> bindings;
				for (size_t i = 0; i < material->Bindings.size(); ++i)
				{
					if (material->Bindings[i].Set != set)
						continue;
					VkDescriptorSetLayoutBinding binding = {};
					binding.binding = material->Bindings[i].Binding;
					binding.descriptorType = material->Bindings[i].Type;
					binding.descriptorCount = material->Bindings[i].Count;
					binding.stageFlags = material->getShaderStages();
					bindings.push_back(binding);
				}

				VkDescriptorSetLayoutCreateInfo layoutInfo = {};
				layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
				layoutInfo.bindingCount = (u32)bindings.size();
				layoutInfo.pBindings = bindings.empty() ? nullptr : bindings.data();

				if (vulkanFailed("CVulkanCompute: vkCreateDescriptorSetLayout",
					vk::CreateDescriptorSetLayout(Context.Device, &layoutInfo, nullptr, &material->SetLayouts[set])))
				{
					material->SetLayouts[set] = VK_NULL_HANDLE;
					return false;
				}
			}

			if (material->PipelineLayout == VK_NULL_HANDLE)
			{
				VkPushConstantRange pushConstants = {};
				pushConstants.stageFlags = material->getShaderStages();
				pushConstants.size = material->PushConstantSize;
				if (pushConstants.size > Context.DeviceProperties.limits.maxPushConstantsSize)
				{
					logCompute("the push constant block is larger than this device allows, bytes: ",
						core::stringc(Context.DeviceProperties.limits.maxPushConstantsSize).c_str(), ELL_ERROR);
					return false;
				}

				VkPipelineLayoutCreateInfo pipelineLayoutInfo = {};
				pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
				pipelineLayoutInfo.setLayoutCount = material->SetCount;
				pipelineLayoutInfo.pSetLayouts = material->SetLayouts;
				VkDescriptorSetLayout bindlessLayouts[BindlessBufferSet + 1];
				if (material->UsesBindless)
				{
					for (u32 set = 0; set < BindlessTextureSet; ++set)
						bindlessLayouts[set] = set < material->SetCount ? material->SetLayouts[set] : Context.BindlessLayouts[0];
					bindlessLayouts[BindlessTextureSet] = Context.BindlessLayouts[1];
					bindlessLayouts[BindlessBufferSet] = Context.BindlessLayouts[2];
					pipelineLayoutInfo.setLayoutCount = BindlessBufferSet + 1;
					pipelineLayoutInfo.pSetLayouts = bindlessLayouts;
				}
				pipelineLayoutInfo.pushConstantRangeCount = pushConstants.size ? 1 : 0;
				pipelineLayoutInfo.pPushConstantRanges = &pushConstants;

				if (vulkanFailed("CVulkanCompute: vkCreatePipelineLayout",
					vk::CreatePipelineLayout(Context.Device, &pipelineLayoutInfo, nullptr, &material->PipelineLayout)))
				{
					material->PipelineLayout = VK_NULL_HANDLE;
					return false;
				}
			}

			VkPipeline pipeline = VK_NULL_HANDLE;
			if (material->Rays)
			{
				const SRayShaders& shaders = material->Rays->Shaders;
				static const VkShaderStageFlagBits stages[] = { VK_SHADER_STAGE_RAYGEN_BIT_KHR, VK_SHADER_STAGE_MISS_BIT_KHR,
					VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, VK_SHADER_STAGE_ANY_HIT_BIT_KHR };
				std::vector<VkPipelineShaderStageCreateInfo> parts;
				for (const SRayShaders::SShader& shader : shaders.Shaders)
				{
					VkPipelineShaderStageCreateInfo part = {};
					part.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
					part.stage = stages[shader.Stage];
					part.module = material->Rays->Modules[shader.Source];
					part.pName = shader.EntryPoint.c_str();
					parts.push_back(part);
				}
				// In the order getRayTables() counts them, without those that have no shader.
				std::vector<VkRayTracingShaderGroupCreateInfoKHR> groups;
				const auto add = [&](VkRayTracingShaderGroupTypeKHR type, s32 general, s32 closestHit, s32 anyHit)
				{
					VkRayTracingShaderGroupCreateInfoKHR group = {};
					group.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
					group.type = type;
					group.generalShader = (u32)general; // -1 is VK_SHADER_UNUSED_KHR
					group.closestHitShader = (u32)closestHit;
					group.anyHitShader = (u32)anyHit;
					group.intersectionShader = VK_SHADER_UNUSED_KHR;
					groups.push_back(group);
				};
				add(VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR, shaders.RayGeneration, -1, -1);
				for (const s32 miss : shaders.Miss)
					if (miss >= 0)
						add(VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR, miss, -1, -1);
				for (const SRayShaders::SHitGroup& group : shaders.HitGroups)
					if (group.isUsed())
						add(VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR, -1, group.ClosestHit, group.AnyHit);

				VkRayTracingPipelineCreateInfoKHR info = {};
				info.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
				info.stageCount = (u32)parts.size();
				info.pStages = parts.data();
				info.groupCount = (u32)groups.size();
				info.pGroups = groups.data();
				info.maxPipelineRayRecursionDepth = shaders.MaxRecursion;
				info.layout = material->PipelineLayout;
				info.basePipelineIndex = -1;
				SVulkanCreationFeedback feedback(Context);
				info.pNext = feedback.chain(nullptr, 0); // AMD's driver crashes on those of the stages
				if (vulkanFailed("CVulkanCompute: vkCreateRayTracingPipelinesKHR",
					vk::CreateRayTracingPipelinesKHR(Context.Device, VK_NULL_HANDLE, Context.PipelineCache, 1, &info, nullptr, &pipeline)))
					return false;
				Context.PipelineStore->countOther(feedback, background);
				material->Pipeline = pipeline;
				return true;
			}

			VkComputePipelineCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
			info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
			info.stage.module = material->getModule();
			info.stage.pName = material->getEntryPointName();
			info.layout = material->PipelineLayout;
			info.basePipelineIndex = -1;

			SVulkanCreationFeedback feedback(Context);
			info.pNext = feedback.chain(nullptr, 1);

			// Not under the lock: other kernels need not wait for this one.
			material->CreatingPipeline = true;
			lock.unlock();
			const bool failed = vulkanFailed("CVulkanCompute: vkCreateComputePipelines",
				vk::CreateComputePipelines(Context.Device, Context.PipelineCache, 1, &info, nullptr, &pipeline));
			lock.lock();
			material->CreatingPipeline = false;
			material->Pipeline = failed ? VK_NULL_HANDLE : pipeline;
			PipelineCreated.notify_all();
			if (!failed)
				Context.PipelineStore->countOther(feedback, background);
			return !failed;
		}

		bool CVulkanCompute::getRayTables(const CVulkanComputeMaterial& material, SRayTables& tables) const
		{
			const SRayShaders& shaders = material.Rays->Shaders;
			u32 count = 1;
			for (const s32 miss : shaders.Miss)
				count += miss >= 0;
			for (const SRayShaders::SHitGroup& group : shaders.HitGroups)
				count += group.isUsed();
			std::vector<u8> identifiers(count * SRayTables::RecordSize);
			if (vulkanFailed("CVulkanCompute: vkGetRayTracingShaderGroupHandlesKHR", vk::GetRayTracingShaderGroupHandlesKHR(
				Context.Device, material.Pipeline, 0, count, identifiers.size(), identifiers.data())))
				return false;
			const u8* next = identifiers.data();
			const auto take = [&] { const u8* const it = next; next += SRayTables::RecordSize; return it; };
			tables.set(0, take());
			for (size_t i = 0; i < shaders.Miss.size(); ++i)
				if (shaders.Miss[i] >= 0)
					tables.setMiss(i, take());
			for (size_t i = 0; i < shaders.HitGroups.size(); ++i)
				if (shaders.HitGroups[i].isUsed())
					tables.setHitGroup(i, take());
			return true;
		}

		bool CVulkanCompute::uploadUniformBlocks(CVulkanComputeArena& arena, const CVulkanComputeMaterial* material,
			const SVulkanComputeConstants& constants,
			VkBuffer& outBuffer, std::vector<VkDeviceSize>& outOffsets)
		{
			outBuffer = VK_NULL_HANDLE;
			outOffsets.clear();
			if (material->Blocks.empty())
				return true;

			// Every block at an offset the device accepts for a uniform descriptor.
			const VkDeviceSize alignment = Context.DeviceProperties.limits.minUniformBufferOffsetAlignment
				? Context.DeviceProperties.limits.minUniformBufferOffsetAlignment : 16;
			VkDeviceSize total = 0;
			for (size_t b = 0; b < material->Blocks.size(); ++b)
			{
				outOffsets.push_back(total);
				if (!material->Blocks[b].PushConstant)
					total += (material->Blocks[b].Size + alignment - 1) & ~(alignment - 1);
			}

			if (total == 0)
				return true;

			VkDeviceSize base = 0;
			u8* mapped = arena.allocateUniform(total, outBuffer, base);
			if (!mapped)
			{
				outOffsets.clear();
				return false;
			}

			// HOST_COHERENT memory, so no explicit flush is needed before the queue reads it.
			for (size_t b = 0; b < material->Blocks.size(); ++b)
			{
				if (material->Blocks[b].PushConstant)
					continue;
				memcpy(mapped + outOffsets[b], constants.Blocks[b].data(), material->Blocks[b].Size);
				outOffsets[b] += base;
			}
			return true;
		}

		void CVulkanCompute::findOrdinalBindings(const CVulkanComputeMaterial* material,
			const SVulkanComputeBinding*& outFirstBuffer, const SVulkanComputeBinding*& outSecondBuffer,
			const SVulkanComputeBinding*& outImage) const
		{
			outFirstBuffer = outSecondBuffer = outImage = nullptr;
			// Bindings are sorted by number, so the first two buffers met are the lowest.
			for (size_t i = 0; i < material->Bindings.size(); ++i)
			{
				const SVulkanComputeBinding& binding = material->Bindings[i];
				if (binding.Type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
					binding.Type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER ||
					binding.Type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER)
				{
					if (!outFirstBuffer)
						outFirstBuffer = &binding;
					else if (!outSecondBuffer)
						outSecondBuffer = &binding;
				}
				else if (binding.Type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE && !outImage)
					outImage = &binding;
			}
		}

		bool CVulkanCompute::isUsable(const CVulkanTexture* texture, const SVulkanComputeBinding& binding)
		{
			return texture && texture->hasDeviceResource() && texture->getImageView() != VK_NULL_HANDLE &&
				(binding.ViewType == VK_IMAGE_VIEW_TYPE_MAX_ENUM || texture->getViewType() == binding.ViewType);
		}

		void CVulkanCompute::warnUnbound(const SVulkanComputeBinding& binding, u32 element)
		{
			if (WarnedUnbound.exchange(true))
				return;
			core::stringc message = "dispatch: no texture of the declared kind (2D, array, cube, volume; UAVs need "
				"addUAVTexture()) is bound for '";
			message += binding.Name;
			message += "' at binding ";
			message += core::stringc(binding.Binding + element);
			message += ", it reads zero and its writes are lost";
			logCompute(message.c_str(), nullptr, ELL_WARNING);
		}

		bool CVulkanCompute::dispatchBound(VkCommandBuffer cmd, CVulkanComputeArena& arena,
			CVulkanComputeMaterial* material, const SVulkanComputeConstants& constants,
			const SVulkanComputeResources& resources, const core::vector3d<u32>& groupCount,
			const VkDescriptorSet* bindless, VkBuffer indirectBuffer, VkDeviceSize indirectOffset)
		{
			if (!Ready)
			{
				logCompute("dispatch: compute was never initialised", nullptr, ELL_ERROR);
				return false;
			}
			if (!cmd || !material || !material->isCompiled())
			{
				logCompute("dispatch: no command buffer or no compute material", nullptr, ELL_ERROR);
				return false;
			}
			if (material->UsesBindless && !bindless)
				return false; // logged where they failed to be made

			if (indirectBuffer == VK_NULL_HANDLE)
			{
				if (groupCount.X == 0 || groupCount.Y == 0 || groupCount.Z == 0)
					return false;

				// Over the limit the dispatch is a validation error and the device may be lost, so
				// it is worth one check here rather than a driver crash later.
				const u32* limit = Context.DeviceProperties.limits.maxComputeWorkGroupCount;
				const u32* const size = Context.DeviceProperties.limits.maxComputeWorkGroupSize;
				if (material->Rays)
				{
					if (groupCount.X > (u64)limit[0] * size[0] || groupCount.Y > (u64)limit[1] * size[1] || groupCount.Z > (u64)limit[2] * size[2])
					{
						logCompute("dispatchRays: more rays in one direction than this device allows", nullptr, ELL_ERROR);
						return false;
					}
				}
				else if (groupCount.X > limit[0] || groupCount.Y > limit[1] || groupCount.Z > limit[2])
				{
					logCompute("dispatch: group count exceeds maxComputeWorkGroupCount", nullptr, ELL_ERROR);
					return false;
				}
			}
			else if (!vk::CmdDispatchIndirect)
			{
				logCompute("dispatch: vkCmdDispatchIndirect was never resolved", nullptr, ELL_ERROR);
				return false;
			}

			if (!ensurePipeline(material))
				return false;
			const VkPipelineStageFlags stage = material->getPipelineStage();
			const VkPipelineBindPoint bindPoint = material->getBindPoint();

			VkBuffer uniformBuffer = VK_NULL_HANDLE;
			std::vector<VkDeviceSize> uniformOffsets;
			if (!uploadUniformBlocks(arena, material, constants, uniformBuffer, uniformOffsets))
				return false;

			// Reserved up front: the write structs point into these.
			const size_t bindingCount = material->Bindings.size();
			size_t elementCount = 0;
			for (size_t i = 0; i < bindingCount; ++i)
				elementCount += material->Bindings[i].Count;
			std::vector<VkDescriptorBufferInfo> buffers;
			std::vector<VkDescriptorImageInfo> images;
			std::vector<VkBufferView> texelViews;
			std::vector<VkWriteDescriptorSet> writes;
			std::vector<VkAccelerationStructureKHR> scenes;
			std::vector<VkWriteDescriptorSetAccelerationStructureKHR> sceneWrites;
			std::vector<VkBuffer> counters; //!< append counters this dispatch touches, for the barriers
			buffers.reserve(elementCount);
			images.reserve(elementCount);
			texelViews.reserve(elementCount);
			writes.reserve(bindingCount);
			scenes.reserve(elementCount);
			sceneWrites.reserve(bindingCount);

			VkDescriptorSet sets[VulkanComputeMaxSets] = {};
			for (size_t i = 0; i < bindingCount; ++i)
			{
				const SVulkanComputeBinding& binding = material->Bindings[i];
				if (sets[binding.Set] == VK_NULL_HANDLE)
					sets[binding.Set] = arena.allocateSet(material->SetLayouts[binding.Set]);
				if (sets[binding.Set] == VK_NULL_HANDLE)
					return false;

				VkWriteDescriptorSet write = {};
				write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				write.dstSet = sets[binding.Set];
				write.dstBinding = binding.Binding;
				write.descriptorCount = binding.Count;
				write.descriptorType = binding.Type;
				write.pBufferInfo = buffers.data() + buffers.size();
				write.pImageInfo = images.data() + images.size();
				write.pTexelBufferView = texelViews.data() + texelViews.size();
				if (binding.Type == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
				{
					VkWriteDescriptorSetAccelerationStructureKHR sceneWrite = {};
					sceneWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
					sceneWrite.accelerationStructureCount = binding.Count;
					sceneWrite.pAccelerationStructures = scenes.data() + scenes.size();
					sceneWrites.push_back(sceneWrite);
					write.pNext = &sceneWrites.back();
				}
				writes.push_back(write);

				for (u32 element = 0; element < binding.Count; ++element)
				{
					const SVulkanComputeResources::SEntry entry = resources.get(binding, element);
					switch (binding.Type)
					{
					case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
					{
						// Uniform blocks come from the recording driver's constants, never from the slots.
						const s32 block = material->findBlock(binding, element);
						if (block < 0)
							return false;
						VkDescriptorBufferInfo info = {};
						info.buffer = uniformBuffer;
						info.offset = uniformOffsets[block];
						info.range = material->Blocks[block].Size;
						buffers.push_back(info);
						break;
					}
					case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
					{
						VkBuffer target = VK_NULL_HANDLE;
						if (binding.CounterOf.size())
						{
							// The hidden counter of an append/consume buffer: the counter of whatever is
							// bound where that buffer is declared. Unbound, it counts into the scratch.
							const SVulkanComputeBinding* owner = material->findBindingByName(binding.CounterOf.c_str());
							CVulkanHardwareBuffer* ownerBuffer = owner ? resources.get(*owner, element).Buffer : nullptr;
							target = ownerBuffer ? ownerBuffer->getCounterBuffer(true) : VK_NULL_HANDLE;
							if (target != VK_NULL_HANDLE)
								counters.push_back(target);
							else
								target = NullWriteBuffer;
						}
						else if (entry.Buffer)
							target = entry.Buffer->getBuffer();
						// Declared but not bound: the D3D11 null-view semantics, zeros on read and
						// discarded writes, through the two stand-in buffers.
						if (target == VK_NULL_HANDLE)
							target = getNullBuffer(binding.Binding >= VulkanComputeUavBindingBase &&
								binding.Binding < VulkanComputeCbvBindingBase);

						// VK_WHOLE_SIZE rather than the tracked size: a storage buffer's length is
						// whatever the shader's runtime array finds, and the buffer may have been grown
						// by an update().
						VkDescriptorBufferInfo info = {};
						info.buffer = target;
						info.range = VK_WHOLE_SIZE;
						buffers.push_back(info);
						break;
					}
					case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
						if (binding.Binding + element >= VulkanComputeUavBindingBase)
							return false;
						scenes.push_back(constants.RayScenes[binding.Binding + element]);
						break;
					case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
					case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
					{
						const bool unorderedAccess = binding.Type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
						VkBufferView view = entry.Buffer ?
							entry.Buffer->getTexelView(binding.TexelFormat, binding.AnyTexelFormat, unorderedAccess) : VK_NULL_HANDLE;
						if (view == VK_NULL_HANDLE)
							view = getNullTexelView(binding.TexelFormat, unorderedAccess);
						if (view == VK_NULL_HANDLE)
							return false;
						texelViews.push_back(view);
						break;
					}
					case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
					{
						CVulkanTexture* texture = isUsable(entry.Texture, binding) && entry.Texture->isUnorderedAccess() &&
							entry.Texture->getStorageView(entry.Mip) != VK_NULL_HANDLE ? entry.Texture : nullptr;
						u32 mip = entry.Mip;
						if (!texture)
						{
							warnUnbound(binding, element);
							texture = NullTextures ? NullTextures->getStorage(binding.ViewType, binding.TexelKind) : nullptr;
							mip = 0;
						}
						if (!texture)
							return false;

						// A storage image descriptor is only valid in GENERAL.
						barrierImageToStorage(cmd, texture, texture->getStorageRange(mip), stage);
						VkDescriptorImageInfo info = {};
						info.imageView = texture->getStorageView(mip);
						info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
						images.push_back(info);
						break;
					}
					case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
					case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
					{
						CVulkanTexture* texture = isUsable(entry.Texture, binding) ? entry.Texture : nullptr;
						// As D3D11, which clears the view of a resource that is also bound for writing.
						for (size_t other = 0; texture && other < bindingCount; ++other)
							for (u32 e = 0; material->Bindings[other].Type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE &&
								e < material->Bindings[other].Count; ++e)
							{
								const SVulkanComputeResources::SEntry& written = resources.get(material->Bindings[other], e);
								if (written.Texture && texture->overlaps(written.Texture, written.Texture->getStorageRange(written.Mip)))
								{
									texture = nullptr;
									break;
								}
							}
						if (!texture)
						{
							warnUnbound(binding, element);
							texture = NullTextures ? NullTextures->getSampled(binding.ViewType, binding.TexelKind) : nullptr;
						}
						if (!texture)
							return false;

						// A texture a previous dispatch wrote is still in GENERAL; sampling wants the
						// read-only layout.
						barrierImageToShaderRead(cmd, texture);
						VkDescriptorImageInfo info = {};
						info.imageView = texture->getImageView();
						info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
						const u32 slot = binding.Binding + element;
						if (slot < VulkanComputeUavBindingBase)
							info.sampler = resources.Samplers[slot];
						if (info.sampler == VK_NULL_HANDLE)
							info.sampler = texture->getSampler();
						images.push_back(info);
						break;
					}
					case VK_DESCRIPTOR_TYPE_SAMPLER:
					{
						const u32 slot = binding.Binding - VulkanComputeSamplerBindingBase + element;
						VkDescriptorImageInfo info = {};
						if (binding.Binding >= VulkanComputeSamplerBindingBase && slot < VulkanComputeUavBindingBase)
						{
							info.sampler = resources.Samplers[slot];
							if (info.sampler == VK_NULL_HANDLE && resources.ByBinding[slot].Texture)
								info.sampler = resources.ByBinding[slot].Texture->getSampler();
						}
						const CVulkanTexture* fallback = NullTextures ?
							NullTextures->getSampled(VK_IMAGE_VIEW_TYPE_2D, SVulkanSpirvImage::ETK_FLOAT) : nullptr;
						if (info.sampler == VK_NULL_HANDLE && fallback)
							info.sampler = fallback->getSampler();
						if (info.sampler == VK_NULL_HANDLE)
							return false;
						images.push_back(info);
						break;
					}
					default:
						return false;
					}
				}
			}

			if (!writes.empty())
				vk::UpdateDescriptorSets(Context.Device, (u32)writes.size(), writes.data(), 0, nullptr);

			// The counters start out zeroed by the host, are filled by resetStructureCount(), read by
			// copyStructureCount() and bumped by every dispatch: the barriers around them
			// are this function's, the caller only knows about the buffers it bound.
			for (size_t i = 0; i < counters.size(); ++i)
				bufferBarrier(cmd, counters[i], 0, VK_WHOLE_SIZE,
					VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
					VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, stage);

			// COMPUTE bind point, so none of this disturbs the graphics state the driver has bound --
			// but the command buffer must still be outside a rendering instance, see the header.
			vk::CmdBindPipeline(cmd, bindPoint, material->Pipeline);
			for (u32 set = 0; set < material->SetCount; ++set)
				if (sets[set] != VK_NULL_HANDLE)
					vk::CmdBindDescriptorSets(cmd, bindPoint, material->PipelineLayout,
						set, 1, &sets[set], 0, nullptr);
			if (material->UsesBindless)
			{
				// As barrierBeforeDispatch(), for all the buffers it may read.
				VkMemoryBarrier barrier = {};
				barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
				barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				vk::CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, stage, 0,
					1, &barrier, 0, nullptr, 0, nullptr);
				vk::CmdBindDescriptorSets(cmd, bindPoint, material->PipelineLayout,
					BindlessTextureSet, 2, bindless, 0, nullptr);
			}
			for (size_t b = 0; b < material->Blocks.size(); ++b)
				if (material->Blocks[b].PushConstant)
					vk::CmdPushConstants(cmd, material->PipelineLayout, material->getShaderStages(), 0,
						material->Blocks[b].Size, constants.Blocks[b].data());
			if (indirectBuffer != VK_NULL_HANDLE)
				vk::CmdDispatchIndirect(cmd, indirectBuffer, indirectOffset);
			else if (material->Rays)
			{
				const VkStridedDeviceAddressRegionKHR none = {};
				vk::CmdTraceRaysKHR(cmd, &material->Rays->RayGeneration, &material->Rays->Miss, &material->Rays->HitGroups, &none,
					groupCount.X, groupCount.Y, groupCount.Z);
			}
			else
				vk::CmdDispatch(cmd, groupCount.X, groupCount.Y, groupCount.Z);

			for (size_t i = 0; i < counters.size(); ++i)
				bufferBarrier(cmd, counters[i], 0, VK_WHOLE_SIZE,
					VK_ACCESS_SHADER_WRITE_BIT,
					VK_ACCESS_HOST_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
					stage, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
			return true;
		}

		bool CVulkanCompute::dispatch(VkCommandBuffer cmd, CVulkanComputeArena& arena,
			CVulkanComputeMaterial* material, const SVulkanComputeConstants& constants,
			CVulkanHardwareBuffer* src, CVulkanHardwareBuffer* dst,
			const core::vector3d<u32>& groupCount, const VkDescriptorSet* bindless)
		{
			if (!material || !src || !dst)
			{
				logCompute("dispatch: no compute material, or no source/destination buffer", nullptr, ELL_ERROR);
				return false;
			}

			const SVulkanComputeBinding *srcBinding, *dstBinding, *imageBinding;
			findOrdinalBindings(material, srcBinding, dstBinding, imageBinding);
			if (!srcBinding || !dstBinding)
			{
				logCompute("dispatch: the shader must declare two storage buffers (source, destination): ",
					material->Name.c_str(), ELL_ERROR);
				return false;
			}

			SVulkanComputeResources resources;
			SVulkanComputeResources::SEntry entry;
			entry.Buffer = src;
			resources.setDeclared(srcBinding, entry);
			entry.Buffer = dst;
			resources.setDeclared(dstBinding, entry);
			return dispatchBound(cmd, arena, material, constants, resources, groupCount, bindless);
		}

		bool CVulkanCompute::dispatchToTexture(VkCommandBuffer cmd, CVulkanComputeArena& arena,
			CVulkanComputeMaterial* material, const SVulkanComputeConstants& constants,
			CVulkanHardwareBuffer* src, CVulkanTexture* dst,
			const core::vector3d<u32>& groupCount, const VkDescriptorSet* bindless)
		{
			if (!material || !src || !dst)
			{
				logCompute("dispatchToTexture: no compute material, source buffer or destination texture",
					nullptr, ELL_ERROR);
				return false;
			}

			const SVulkanComputeBinding *srcBinding, *secondBinding, *imageBinding;
			findOrdinalBindings(material, srcBinding, secondBinding, imageBinding);
			if (!srcBinding || !imageBinding)
			{
				logCompute("dispatchToTexture: the shader must declare a storage buffer (source) and a "
					"storage image (destination): ", material->Name.c_str(), ELL_ERROR);
				return false;
			}

			SVulkanComputeResources resources;
			SVulkanComputeResources::SEntry source, target;
			source.Buffer = src;
			target.Texture = dst;
			resources.setDeclared(srcBinding, source);
			resources.setDeclared(imageBinding, target);
			return dispatchBound(cmd, arena, material, constants, resources, groupCount, bindless);
		}

		// ==================================== Barriers ====================================

		void CVulkanCompute::bufferBarrier(VkCommandBuffer cmd, VkBuffer buffer,
			VkDeviceSize offset, VkDeviceSize size,
			VkAccessFlags srcAccess, VkAccessFlags dstAccess,
			VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage)
		{
			if (!cmd || buffer == VK_NULL_HANDLE || !vk::CmdPipelineBarrier)
				return;

			VkBufferMemoryBarrier barrier = {};
			barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
			barrier.srcAccessMask = srcAccess;
			barrier.dstAccessMask = dstAccess;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.buffer = buffer;
			barrier.offset = offset;
			barrier.size = size;

			vk::CmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 1, &barrier, 0, nullptr);
		}

		// The D3D12 side gets this ordering from transitionTo(NON_PIXEL_SHADER_RESOURCE) and
		// transitionTo(UNORDERED_ACCESS); Vulkan has to be told.
		void CVulkanCompute::barrierBeforeDispatch(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, VkPipelineStageFlags stage)
		{
			// ALL_COMMANDS: whatever produced the input (a copy, a dispatch, a pixel shader, transform
			// feedback), and for the output also every earlier draw still reading the old content.
			const VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;

			bufferBarrier(cmd, src, 0, VK_WHOLE_SIZE, VK_ACCESS_MEMORY_WRITE_BIT,
				VK_ACCESS_SHADER_READ_BIT, srcStage, stage);

			bufferBarrier(cmd, dst, 0, VK_WHOLE_SIZE, VK_ACCESS_MEMORY_WRITE_BIT,
				VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
				srcStage, stage);
		}

		void CVulkanCompute::barrierAfterDispatch(VkCommandBuffer cmd, VkBuffer dst, VkPipelineStageFlags stage)
		{
			// Every consumer at once: another dispatch or a draw reading (or, as a pixel-stage UAV,
			// writing) the result, an indirect draw/dispatch reading its arguments from it, a vertex
			// fetch, and the read-back copy the download path records. None by name, for a compute queue
			// does not know them all.
			bufferBarrier(cmd, dst, 0, VK_WHOLE_SIZE,
				VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
				stage, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT);
		}

		void CVulkanCompute::imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
			const SSubresourceRange& range, VkImageLayout oldLayout, VkImageLayout newLayout,
			VkAccessFlags srcAccess, VkAccessFlags dstAccess,
			VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage)
		{
			if (!cmd || image == VK_NULL_HANDLE || !vk::CmdPipelineBarrier)
				return;

			VkImageMemoryBarrier barrier = {};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			barrier.oldLayout = oldLayout;
			barrier.newLayout = newLayout;
			barrier.srcAccessMask = srcAccess;
			barrier.dstAccessMask = dstAccess;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image;
			barrier.subresourceRange.aspectMask = aspect;
			barrier.subresourceRange.baseMipLevel = range.FirstMip;
			barrier.subresourceRange.levelCount = range.MipCount;
			barrier.subresourceRange.baseArrayLayer = range.FirstSlice;
			barrier.subresourceRange.layerCount = range.SliceCount;

			vk::CmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		}

		// The source side is deliberately broad: the texture may have been sampled by a draw, written
		// by a previous dispatch, filled by a copy, or never touched (UNDEFINED).
		void CVulkanCompute::barrierImageToStorage(VkCommandBuffer cmd, CVulkanTexture* texture, const SSubresourceRange& range,
			VkPipelineStageFlags stage)
		{
			if (!texture || !texture->hasDeviceResource())
				return;

			texture->changeLayout(cmd, VK_IMAGE_LAYOUT_GENERAL, range, [&](VkImageLayout current, const SSubresourceRange& part)
			{
				imageBarrier(cmd, texture->getImage(), texture->getAspectMask(), part, current, VK_IMAGE_LAYOUT_GENERAL,
					VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
					VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, stage);
			});
		}

		// The counterpart of the transitionTo(PIXEL_SHADER_RESOURCE) the D3D12 dispatch-to-texture
		// path ends on, so the next draw can sample what was just written.
		void CVulkanCompute::barrierImageToShaderRead(VkCommandBuffer cmd, CVulkanTexture* texture)
		{
			if (!texture || !texture->hasDeviceResource())
				return;

			texture->changeLayout(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, SSubresourceRange(), [&](VkImageLayout current, const SSubresourceRange& part)
			{
				imageBarrier(cmd, texture->getImage(), texture->getAspectMask(), part, current,
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
					VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
			});
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
