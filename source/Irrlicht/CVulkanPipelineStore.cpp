// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanPipelineStore.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_
#include "os.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			//! To be raised whenever SVulkanPipelineKey, SVulkanPipelineVertexInput or createVulkanGraphicsPipeline()
			//! change meaning: a saved key would otherwise stand for another pipeline.
			const u32 PipelineFormat = 1;
		}

		void SVulkanPipelineVertexInput::write(CPipelineWriter& out) const
		{
			out.putAll(State.Bindings);
			out.putAll(State.Attributes);
			out.putAll(State.Divisors);
		}

		bool SVulkanPipelineVertexInput::read(CPipelineReader& in)
		{
			if (!in.takeAll(State.Bindings) || !in.takeAll(State.Attributes) || !in.takeAll(State.Divisors))
				return false;
			State.finalize();
			return true;
		}

		void CVulkanPipelineStore::init(SVulkanContext& context, const io::path& directory)
		{
			Context = &context;
			const VkPhysicalDeviceProperties& properties = context.DeviceProperties;
			// Another target environment gives other SPIR-V, and none of the pipelines saved would serve.
			std::vector<u8> data = open(directory, "vulkan", properties.vendorID, properties.deviceID,
				(PipelineFormat << 24) | (context.HlslTarget.Environment << 16) | (u32)sizeof(SVulkanPipelineKey));

			// An implementation ignores what another one wrote, or is supposed to.
			VkPipelineCacheHeaderVersionOne header = {};
			if (data.size() >= sizeof(header))
				memcpy(&header, data.data(), sizeof(header));
			if (header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE ||
				header.vendorID != properties.vendorID || header.deviceID != properties.deviceID ||
				memcmp(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE))
			{
				if (!data.empty())
					os::Printer::log("CVulkanPipelineStore: the saved pipelines are compiled again, they are those of another "
						"device or driver", ELL_INFORMATION);
				data.clear();
				forgetSaved();
			}
			HasNative = !data.empty();

			VkPipelineCacheCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
			info.initialDataSize = data.size();
			info.pInitialData = data.empty() ? nullptr : data.data();
			// Not fatal: pipelines are created without it as well.
			if (vulkanFailed("CVulkanPipelineStore: vkCreatePipelineCache",
				vk::CreatePipelineCache(context.Device, &info, nullptr, &context.PipelineCache)))
			{
				context.PipelineCache = VK_NULL_HANDLE;
				HasNative = false;
				forgetSaved();
			}
		}

		void CVulkanPipelineStore::shutdown()
		{
			close("CVulkanPipelineStore: pipelines");
			if (!Context)
				return;
			forEach([this](const SVulkanPipelineKey&, VkPipeline pipeline, bool&, bool)
			{
				vk::DestroyPipeline(Context->Device, pipeline, nullptr);
			});
			clear();
			if (Context->PipelineCache != VK_NULL_HANDLE)
				vk::DestroyPipelineCache(Context->Device, Context->PipelineCache, nullptr);
			Context->PipelineCache = VK_NULL_HANDLE;
			Context = nullptr;
		}

		//! Nothing can be taken out of a VkPipelineCache, so `expired` changes nothing.
		bool CVulkanPipelineStore::writeNative(CPipelineWriter& out, bool, bool)
		{
			if (Context->PipelineCache == VK_NULL_HANDLE)
				return true; // the recipes alone
			// Other threads may add pipelines between the two calls.
			VkResult result = VK_INCOMPLETE;
			for (u32 attempt = 0; attempt < 8 && result == VK_INCOMPLETE; ++attempt)
			{
				size_t size = 0;
				result = vk::GetPipelineCacheData(Context->Device, Context->PipelineCache, &size, nullptr);
				if (result != VK_SUCCESS)
					break;
				out.Content.resize(size);
				result = vk::GetPipelineCacheData(Context->Device, Context->PipelineCache, &size, out.Content.data());
				out.Content.resize(size);
			}
			return !vulkanFailed("CVulkanPipelineStore: vkGetPipelineCacheData", result);
		}

		void CVulkanPipelineStore::identify(VkShaderModule module, const void* code, size_t size)
		{
			const u64 content = hashPipelineBytes(code, size);
			std::lock_guard<std::mutex> lock(IdentityMutex);
			Modules[module] = content;
		}

		void CVulkanPipelineStore::identify(VkPipelineLayout layout, u64 content)
		{
			std::lock_guard<std::mutex> lock(IdentityMutex);
			Layouts[layout] = content;
		}

		void CVulkanPipelineStore::setShaders(SVulkanPipelineKey& key, const SVulkanPipelineShaders& shaders)
		{
			std::lock_guard<std::mutex> lock(IdentityMutex);
			const auto hash = [this](const SVulkanPipelineShaders::SStage& stage)
			{
				// A module may have several entry points.
				return stage.Module == VK_NULL_HANDLE ? 0 :
					(size_t)hashPipelineBytes(stage.EntryPoint.data(), stage.EntryPoint.size(), Modules[stage.Module]);
			};
			key.VSHash = hash(shaders.Vertex);
			key.PSHash = hash(shaders.Fragment);
			key.GSHash = hash(shaders.Geometry);
			key.HSHash = hash(shaders.TessControl);
			key.DSHash = hash(shaders.TessEval);
			key.PipelineLayoutHash = (size_t)Layouts[shaders.Layout];
		}

		CVulkanPipelineStore::Creator CVulkanPipelineStore::getCreator(const SVulkanPipelineShaders& shaders)
		{
			return [this, shaders](const SVulkanPipelineKey& key, const SVulkanPipelineVertexInput& input, SPipelineOrigin& origin)
			{
				SVulkanCreationFeedback feedback(*Context);
				const VkPipeline pipeline = createVulkanGraphicsPipeline(*Context, key, shaders, input.State.get(), feedback);
				origin.Loaded = origin.Saved && (feedback.isHit() || !feedback.isKnown());
				origin.Saved = pipeline != VK_NULL_HANDLE && Context->PipelineCache != VK_NULL_HANDLE;
				return pipeline;
			};
		}

		VkPipeline CVulkanPipelineStore::getGraphics(const SVulkanPipelineKey& key, const SVulkanPipelineShaders& shaders,
			const VkPipelineVertexInputStateCreateInfo& vertexInput)
		{
			SVulkanPipelineKey content = key;
			setShaders(content, shaders);
			SVulkanPipelineVertexInput input;
			input.State.assign(vertexInput);
			return obtain(content, input, getCreator(shaders));
		}

		void CVulkanPipelineStore::prepareGraphics(const SVulkanPipelineShaders& shaders)
		{
			if (!isSaving() || shaders.Vertex.Module == VK_NULL_HANDLE)
				return;
			SVulkanPipelineKey key;
			setShaders(key, shaders);
			prepare(key.getShadersHash(), getCreator(shaders));
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
