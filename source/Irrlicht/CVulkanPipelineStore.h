// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// The graphics pipelines of a Vulkan device, see CPipelineStore. The native part of the file is the
// data of the VkPipelineCache, which the compute and ray tracing pipelines go through as well.

#ifndef __C_VULKAN_PIPELINE_STORE_H_INCLUDED__
#define __C_VULKAN_PIPELINE_STORE_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanPipelineCache.h"
#include "CVulkanVertexDescriptor.h"
#include "CPipelineStore.h"

namespace irr
{
	namespace video
	{
		//! What SVulkanPipelineKey::VertexLayoutHash is the hash of.
		struct SVulkanPipelineVertexInput
		{
			SVulkanVertexInputState State;

			void write(CPipelineWriter& out) const;
			bool read(CPipelineReader& in);
		};

		class CVulkanPipelineStore : public CPipelineStore<SVulkanPipelineKey, SVulkanPipelineVertexInput, VkPipeline>
		{
		public:
			~CVulkanPipelineStore() { shutdown(); }

			//! Reads the file of the previous run, if any.
			/** \param context Has to outlive this. Its PipelineCache is set. */
			void init(SVulkanContext& context, const io::path& directory);

			//! Stops the background threads, writes the file and destroys every pipeline. The device must be idle.
			void shutdown();

			//! What a handle stands for, by content. For all that is passed to the functions below.
			void identify(VkShaderModule module, const void* code, size_t size);
			void identify(VkPipelineLayout layout, u64 content);

			//! Shared, loaded or compiled. VK_NULL_HANDLE on failure, already logged.
			VkPipeline getGraphics(const SVulkanPipelineKey& key, const SVulkanPipelineShaders& shaders,
				const VkPipelineVertexInputStateCreateInfo& vertexInput);

			//! Creates in the background what earlier runs used these shaders for. They must live until stopJobs().
			void prepareGraphics(const SVulkanPipelineShaders& shaders);

			//! For a compute or ray tracing pipeline, which its material keeps.
			void countOther(const SVulkanCreationFeedback& feedback, bool prepared)
			{
				count(HasNative && feedback.isHit(), prepared);
			}

		private:
			void setShaders(SVulkanPipelineKey& key, const SVulkanPipelineShaders& shaders);
			Creator getCreator(const SVulkanPipelineShaders& shaders);
			virtual bool writeNative(CPipelineWriter& out, bool last, bool expired) _IRR_OVERRIDE_;

			SVulkanContext* Context = nullptr;
			bool HasNative = false; //!< an earlier run left something in Context->PipelineCache

			std::mutex IdentityMutex;
			std::unordered_map<VkShaderModule, u64> Modules;
			std::unordered_map<VkPipelineLayout, u64> Layouts;
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
