// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanVertexDescriptor.h"

#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanPipelineCache.h"
#include "os.h"

#include <algorithm>

namespace irr
{
	namespace video
	{
		namespace
		{
			// sizeof(S3DVertex): Pos 12b + Normal 12b + Color 4b + TCoords 8b. Spelled out rather
			// than taken from the header, whose S3DVertexScolorf does not compile on its own.
			const u32 kS3DVertexStride = 36;

			VkVertexInputAttributeDescription makeAttribute(u32 location, u32 binding, VkFormat format, u32 offset)
			{
				VkVertexInputAttributeDescription desc = {};
				desc.location = location;
				desc.binding = binding;
				desc.format = format;
				desc.offset = offset;
				return desc;
			}

			// Adds the binding for `bufferID` unless it is already there. Two attributes of the same
			// buffer always agree on stride and input rate, both being read off the descriptor.
			void addBinding(std::vector<VkVertexInputBindingDescription>& bindings, u32 bufferID,
				u32 stride, VkVertexInputRate inputRate)
			{
				for (size_t i = 0; i < bindings.size(); ++i)
				{
					if (bindings[i].binding == bufferID)
						return;
				}

				VkVertexInputBindingDescription binding = {};
				binding.binding = bufferID;
				binding.stride = stride;
				binding.inputRate = inputRate;
				bindings.push_back(binding);
			}

			void setDivisors(SVulkanVertexInputState& state, const IVertexDescriptor* descriptor)
			{
				state.Divisors.clear();
				for (const VkVertexInputBindingDescription& binding : state.Bindings)
				{
					const VkVertexInputBindingDivisorDescriptionEXT divisor = { binding.binding,
						descriptor ? descriptor->getInstancesPerRecord(binding.binding) : 1 };
					if (binding.inputRate == VK_VERTEX_INPUT_RATE_INSTANCE && divisor.divisor > 1)
						state.Divisors.push_back(divisor);
				}
			}
		}

		u32 getVulkanAttributeLocation(E_VERTEX_ATTRIBUTE_SEMANTIC semantic)
		{
			switch (semantic)
			{
			case EVAS_POSITION:
				return EVVL_POSITION;
			case EVAS_NORMAL:
				return EVVL_NORMAL;
			case EVAS_COLOR:
				return EVVL_COLOR;
			case EVAS_TEXCOORD0:
				return EVVL_TEXCOORD0;
			case EVAS_TEXCOORD1:
				return EVVL_TEXCOORD1;
			case EVAS_TANGENT:
				return EVVL_TANGENT;
			case EVAS_BINORMAL:
				return EVVL_BINORMAL;
			// Beyond the shipped shaders' inputs. Laid out in enum order from EVVL_FIRST_EXTRA so a
			// given semantic always lands on the same location; EVAS_TEXCOORD1 is skipped because it
			// already owns location 4 above.
			case EVAS_TEXCOORD2:
			case EVAS_TEXCOORD3:
			case EVAS_TEXCOORD4:
			case EVAS_TEXCOORD5:
			case EVAS_TEXCOORD6:
			case EVAS_TEXCOORD7:
			case EVAS_TEXCOORD8:
			case EVAS_TEXCOORD9:
			case EVAS_TEXCOORD10:
			case EVAS_TEXCOORD11:
			case EVAS_TEXCOORD12:
			case EVAS_TEXCOORD13:
			case EVAS_TEXCOORD14:
			case EVAS_TEXCOORD15:
				return EVVL_FIRST_EXTRA + (static_cast<u32>(semantic) - static_cast<u32>(EVAS_TEXCOORD2));
			case EVAS_BLEND_WEIGHTS:
				return EVVL_FIRST_EXTRA + 14;
			case EVAS_BLEND_INDICES:
				return EVVL_FIRST_EXTRA + 15;
			case EVAS_CUSTOM:
				return EVVL_FIRST_EXTRA + 16;
			default:
				return EVVL_INVALID;
			}
		}

		VkFormat getVulkanVertexAttributeFormat(E_VERTEX_ATTRIBUTE_TYPE type, u32 elementCount,
			E_VERTEX_ATTRIBUTE_SEMANTIC semantic, bool d3dColorOrder)
		{
			switch (type)
			{
			case EVAT_BYTE:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R8_SNORM;
				case 2: return VK_FORMAT_R8G8_SNORM;
				case 4: return VK_FORMAT_R8G8B8A8_SNORM;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_UBYTE:
				// SColor packs 0xAARRGGBB, so the bytes read B,G,R,A. D3D11 declares them R8G8B8A8_UNORM
				// and its built-in shaders read them as-is (red/blue swapped on screen), HLSL content undoes
				// that with ".bgra"; d3dColorOrder follows D3D11, false gives the true colour in B8G8R8A8.
				if (semantic == EVAS_COLOR && elementCount == 4)
					return d3dColorOrder ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R8_UNORM;
				case 2: return VK_FORMAT_R8G8_UNORM;
				case 4: return VK_FORMAT_R8G8B8A8_UNORM;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_SHORT:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R16_SINT;
				case 2: return VK_FORMAT_R16G16_SINT;
				case 4: return VK_FORMAT_R16G16B16A16_SINT;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_USHORT:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R16_UINT;
				case 2: return VK_FORMAT_R16G16_UINT;
				case 4: return VK_FORMAT_R16G16B16A16_UINT;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_INT:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R32_SINT;
				case 2: return VK_FORMAT_R32G32_SINT;
				case 3: return VK_FORMAT_R32G32B32_SINT;
				case 4: return VK_FORMAT_R32G32B32A32_SINT;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_UINT:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R32_UINT;
				case 2: return VK_FORMAT_R32G32_UINT;
				case 3: return VK_FORMAT_R32G32B32_UINT;
				case 4: return VK_FORMAT_R32G32B32A32_UINT;
				default: return VK_FORMAT_UNDEFINED;
				}
			// EVAT_DOUBLE folded into the 32-bit float formats as the D3D11 and D3D12 mappings do:
			// no engine vertex format declares one, and 64-bit vertex formats need an unrequested feature.
			case EVAT_DOUBLE:
			case EVAT_FLOAT:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R32_SFLOAT;
				case 2: return VK_FORMAT_R32G32_SFLOAT;
				case 3: return VK_FORMAT_R32G32B32_SFLOAT;
				case 4: return VK_FORMAT_R32G32B32A32_SFLOAT;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_HALF:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R16_SFLOAT;
				case 2: return VK_FORMAT_R16G16_SFLOAT;
				case 4: return VK_FORMAT_R16G16B16A16_SFLOAT;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_UINT_10_10_10_2:
				return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
			case EVAT_SHORT_NORM:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R16_SNORM;
				case 2: return VK_FORMAT_R16G16_SNORM;
				case 4: return VK_FORMAT_R16G16B16A16_SNORM;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_USHORT_NORM:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R16_UNORM;
				case 2: return VK_FORMAT_R16G16_UNORM;
				case 4: return VK_FORMAT_R16G16B16A16_UNORM;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_BYTE_INT:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R8_SINT;
				case 2: return VK_FORMAT_R8G8_SINT;
				case 4: return VK_FORMAT_R8G8B8A8_SINT;
				default: return VK_FORMAT_UNDEFINED;
				}
			case EVAT_UBYTE_INT:
				switch (elementCount)
				{
				case 1: return VK_FORMAT_R8_UINT;
				case 2: return VK_FORMAT_R8G8_UINT;
				case 4: return VK_FORMAT_R8G8B8A8_UINT;
				default: return VK_FORMAT_UNDEFINED;
				}
			default:
				return VK_FORMAT_UNDEFINED;
			}
		}

		void SVulkanVertexInputState::finalize()
		{
			CreateInfo = {};
			CreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
			CreateInfo.vertexBindingDescriptionCount = static_cast<u32>(Bindings.size());
			CreateInfo.pVertexBindingDescriptions = Bindings.empty() ? nullptr : Bindings.data();
			CreateInfo.vertexAttributeDescriptionCount = static_cast<u32>(Attributes.size());
			CreateInfo.pVertexAttributeDescriptions = Attributes.empty() ? nullptr : Attributes.data();

			DivisorInfo = {};
			DivisorInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT;
			DivisorInfo.vertexBindingDivisorCount = static_cast<u32>(Divisors.size());
			DivisorInfo.pVertexBindingDivisors = Divisors.data();
			if (!Divisors.empty())
				CreateInfo.pNext = &DivisorInfo;
		}

		void SVulkanVertexInputState::assign(const VkPipelineVertexInputStateCreateInfo& info)
		{
			Bindings.assign(info.pVertexBindingDescriptions, info.pVertexBindingDescriptions + info.vertexBindingDescriptionCount);
			Attributes.assign(info.pVertexAttributeDescriptions, info.pVertexAttributeDescriptions + info.vertexAttributeDescriptionCount);
			Divisors.clear();
			// The only structure finalize() chains.
			if (const auto* divisors = static_cast<const VkPipelineVertexInputDivisorStateCreateInfoEXT*>(info.pNext))
				Divisors.assign(divisors->pVertexBindingDivisors, divisors->pVertexBindingDivisors + divisors->vertexBindingDivisorCount);
			finalize();
		}

		size_t SVulkanVertexInputState::hash() const
		{
			return hashVertexInputState(CreateInfo);
		}

		bool buildVulkanVertexInputState(IVertexDescriptor* descriptor, SVulkanVertexInputState& out,
			bool d3dColorOrder)
		{
			out.Bindings.clear();
			out.Attributes.clear();

			if (!descriptor)
			{
				out.finalize();
				return false;
			}

			const u32 count = descriptor->getAttributeCount();
			for (u32 i = 0; i < count; ++i)
			{
				IVertexAttribute* attr = descriptor->getAttribute(i);
				if (!attr)
					continue;

				const u32 location = getVulkanAttributeLocation(attr->getSemantic());
				const VkFormat format = getVulkanVertexAttributeFormat(attr->getType(),
					attr->getElementCount(), attr->getSemantic(), d3dColorOrder);

				if (location == EVVL_INVALID || format == VK_FORMAT_UNDEFINED)
				{
					os::Printer::log("CVulkanVertexDescriptor: unsupported vertex attribute skipped",
						attr->getName().c_str(), ELL_WARNING);
					continue;
				}

				const u32 bufferID = attr->getBufferID();
				// No D3D12_APPEND_ALIGNED_ELEMENT here: the offset CVertexDescriptor already
				// accumulated per buffer is written out verbatim.
				out.Attributes.push_back(makeAttribute(location, bufferID, format, attr->getOffset()));

				const VkVertexInputRate inputRate =
					(descriptor->getInstanceDataStepRate(bufferID) == EIDSR_PER_VERTEX) ?
					VK_VERTEX_INPUT_RATE_VERTEX : VK_VERTEX_INPUT_RATE_INSTANCE;
				addBinding(out.Bindings, bufferID, descriptor->getVertexSize(bufferID), inputRate);
			}

			// Sorted so the hash depends on the layout, not on registration order (Vulkan takes either).
			std::sort(out.Bindings.begin(), out.Bindings.end(),
				[](const VkVertexInputBindingDescription& a, const VkVertexInputBindingDescription& b)
				{ return a.binding < b.binding; });
			std::sort(out.Attributes.begin(), out.Attributes.end(),
				[](const VkVertexInputAttributeDescription& a, const VkVertexInputAttributeDescription& b)
				{ return (a.binding != b.binding) ? (a.binding < b.binding) : (a.location < b.location); });

			setDivisors(out, descriptor);
			out.finalize();
			return !out.Attributes.empty();
		}

		void getS3DVertexInputState(SVulkanVertexInputState& out)
		{
			out.Bindings.clear();
			out.Attributes.clear();

			out.Divisors.clear();

			// Stride and offsets match kS3DVertexInputLayout; locations, standard.vert's inputs.
			VkVertexInputBindingDescription binding = {};
			binding.binding = 0;
			binding.stride = kS3DVertexStride;
			binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			out.Bindings.push_back(binding);

			out.Attributes.push_back(makeAttribute(EVVL_POSITION, 0, VK_FORMAT_R32G32B32_SFLOAT, 0));
			out.Attributes.push_back(makeAttribute(EVVL_NORMAL, 0, VK_FORMAT_R32G32B32_SFLOAT, 12));
			// The D3D11 colour order, see getVulkanVertexAttributeFormat().
			out.Attributes.push_back(makeAttribute(EVVL_COLOR, 0, VK_FORMAT_R8G8B8A8_UNORM, 24));
			out.Attributes.push_back(makeAttribute(EVVL_TEXCOORD0, 0, VK_FORMAT_R32G32_SFLOAT, 28));

			out.finalize();
		}

		void resolveVulkanVertexInputState(IVertexDescriptor* descriptor, SVulkanVertexInputState& out,
			bool d3dColorOrder)
		{
			if (buildVulkanVertexInputState(descriptor, out, d3dColorOrder))
				return;
			getS3DVertexInputState(out);
			if (!d3dColorOrder)
			{
				for (size_t i = 0; i < out.Attributes.size(); ++i)
					if (out.Attributes[i].location == EVVL_COLOR)
						out.Attributes[i].format = VK_FORMAT_B8G8R8A8_UNORM;
				out.finalize();
			}
		}

		namespace
		{
			struct SSemanticSource
			{
				E_VERTEX_ATTRIBUTE_SEMANTIC Semantic;
				VkFormat Format;
				u32 Buffer;
				u32 Offset;
				u32 Stride;
				VkVertexInputRate Rate;
			};

			//! CD3D11VertexDescriptor::getSemanticName(), the names a D3D11 input layout matches on.
			const c8* d3dSemanticName(E_VERTEX_ATTRIBUTE_SEMANTIC semantic)
			{
				switch (semantic)
				{
				case EVAS_POSITION: return "POSITION";
				case EVAS_NORMAL: return "NORMAL";
				case EVAS_COLOR: return "COLOR";
				case EVAS_TANGENT: return "TANGENT";
				case EVAS_BINORMAL: return "BINORMAL";
				case EVAS_BLEND_WEIGHTS: return "BLENDWEIGHT";
				case EVAS_BLEND_INDICES: return "BLENDINDICES";
				case EVAS_CUSTOM: return "CUSTOM";
				default:
					return (semantic >= EVAS_TEXCOORD0 && semantic <= EVAS_TEXCOORD15) ? "TEXCOORD" : "POSITION";
				}
			}

			void collectSemanticSources(IVertexDescriptor* descriptor, std::vector<SSemanticSource>& out)
			{
				out.clear();
				if (!descriptor)
				{
					const SSemanticSource standard[4] =
					{
						{ EVAS_POSITION, VK_FORMAT_R32G32B32_SFLOAT, 0, 0, kS3DVertexStride, VK_VERTEX_INPUT_RATE_VERTEX },
						{ EVAS_NORMAL, VK_FORMAT_R32G32B32_SFLOAT, 0, 12, kS3DVertexStride, VK_VERTEX_INPUT_RATE_VERTEX },
						{ EVAS_COLOR, VK_FORMAT_R8G8B8A8_UNORM, 0, 24, kS3DVertexStride, VK_VERTEX_INPUT_RATE_VERTEX },
						{ EVAS_TEXCOORD0, VK_FORMAT_R32G32_SFLOAT, 0, 28, kS3DVertexStride, VK_VERTEX_INPUT_RATE_VERTEX },
					};
					out.assign(standard, standard + 4);
					return;
				}

				for (u32 i = 0; i < descriptor->getAttributeCount(); ++i)
				{
					IVertexAttribute* attr = descriptor->getAttribute(i);
					if (!attr)
						continue;
					SSemanticSource source;
					source.Semantic = attr->getSemantic();
					source.Format = getVulkanVertexAttributeFormat(attr->getType(), attr->getElementCount(),
						attr->getSemantic(), true);
					source.Buffer = attr->getBufferID();
					source.Offset = attr->getOffset();
					source.Stride = descriptor->getVertexSize(source.Buffer);
					source.Rate = (descriptor->getInstanceDataStepRate(source.Buffer) == EIDSR_PER_VERTEX) ?
						VK_VERTEX_INPUT_RATE_VERTEX : VK_VERTEX_INPUT_RATE_INSTANCE;
					// Kept even when untranslatable: it still takes its semantic index, as on D3D11.
					out.push_back(source);
				}
			}
		}

		bool buildVulkanVertexInputStateBySemantic(IVertexDescriptor* descriptor,
			const std::vector<SVulkanVertexSemanticInput>& inputs, SVulkanVertexInputState& out, u32* outUnfed)
		{
			out.Bindings.clear();
			out.Attributes.clear();
			if (outUnfed)
				*outUnfed = 0;

			std::vector<SSemanticSource> sources;
			collectSemanticSources(descriptor, sources);

			std::vector<bool> fed(inputs.size(), false);
			u32 counters[EVAS_COUNT] = {};
			const SSemanticSource* firstUsable = nullptr;
			for (size_t a = 0; a < sources.size(); ++a)
			{
				const SSemanticSource& source = sources[a];
				const bool texcoord = source.Semantic >= EVAS_TEXCOORD0 && source.Semantic <= EVAS_TEXCOORD15;
				const u32 family = texcoord ? (u32)EVAS_TEXCOORD0 : (u32)source.Semantic;
				const u32 index = (family < (u32)EVAS_COUNT) ? counters[family]++ : 0;
				if (source.Format == VK_FORMAT_UNDEFINED)
					continue;
				if (!firstUsable)
					firstUsable = &source;

				const c8* name = d3dSemanticName(source.Semantic);
				for (size_t i = 0; i < inputs.size(); ++i)
				{
					if (fed[i] || inputs[i].Index != index || inputs[i].Name != name)
						continue;
					out.Attributes.push_back(makeAttribute(inputs[i].Location, source.Buffer, source.Format, source.Offset));
					addBinding(out.Bindings, source.Buffer, source.Stride, source.Rate);
					fed[i] = true;
					break;
				}
			}

			if (!firstUsable)
			{
				out.finalize();
				return false;
			}

			for (size_t i = 0; i < inputs.size(); ++i)
			{
				if (fed[i])
					continue;
				const VkFormat alias = inputs[i].NumericClass == 1 ? VK_FORMAT_R32_SINT :
					(inputs[i].NumericClass == 2 ? VK_FORMAT_R32_UINT : VK_FORMAT_R32_SFLOAT);
				out.Attributes.push_back(makeAttribute(inputs[i].Location, firstUsable->Buffer, alias, 0));
				addBinding(out.Bindings, firstUsable->Buffer, firstUsable->Stride, firstUsable->Rate);
				if (outUnfed)
					++*outUnfed;
			}

			std::sort(out.Bindings.begin(), out.Bindings.end(),
				[](const VkVertexInputBindingDescription& a, const VkVertexInputBindingDescription& b)
				{ return a.binding < b.binding; });
			std::sort(out.Attributes.begin(), out.Attributes.end(),
				[](const VkVertexInputAttributeDescription& a, const VkVertexInputAttributeDescription& b)
				{ return (a.binding != b.binding) ? (a.binding < b.binding) : (a.location < b.location); });
			setDivisors(out, descriptor);
			out.finalize();
			return true;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
