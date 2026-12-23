// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_VULKAN_ACCELERATION_STRUCTURE_H_INCLUDED__
#define __C_VULKAN_ACCELERATION_STRUCTURE_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CAccelerationStructure.h"
#include "CVulkanHelpers.h"
#include <memory>
#include <mutex>

namespace irr
{
	namespace video
	{
		class CVulkanDriver;

		//! A buffer the GPU knows by its address, with a structure in it or as scratch memory for builds.
		//! Goes through retire() with the last reference.
		struct SVulkanRayMemory
		{
			//! `type` VK_ACCELERATION_STRUCTURE_TYPE_MAX_ENUM_KHR for scratch memory. Null (logged) on failure.
			static std::shared_ptr<SVulkanRayMemory> create(CVulkanDriver& driver, const SVulkanContext& context,
				VkDeviceSize size, VkAccelerationStructureTypeKHR type);
			~SVulkanRayMemory();

			CVulkanDriver* Driver = nullptr;
			VkBuffer Buffer = VK_NULL_HANDLE;
			VkDeviceMemory Memory = VK_NULL_HANDLE;
			VkAccelerationStructureKHR Structure = VK_NULL_HANDLE;
			VkDeviceSize Size = 0;
			VkDeviceAddress Address = 0;	//!< Of the structure, or of the scratch memory as builds want it aligned.
		};

		//! The queries that tell how small a mesh can be made. Outlives the pool while a slot is held.
		struct SVulkanRaySizes
		{
			enum { SlotCount = 1024 };
			VkQueryPool Pool = VK_NULL_HANDLE;
			std::mutex Mutex;
			std::vector<u32> Free;

			//! Null when all are taken. Given back with the last reference.
			static std::shared_ptr<u32> take(const std::shared_ptr<SVulkanRaySizes>& sizes);
		};

		class CVulkanAccelerationStructure : public CAccelerationStructure, private IDeviceObject
		{
		public:
			CVulkanAccelerationStructure(CVulkanDriver& driver, const core::array<SRayGeometry>* parts, u32 maxInstances);
			virtual ~CVulkanAccelerationStructure();

			virtual E_DRIVER_TYPE getDriverType() const _IRR_OVERRIDE_ { return Owner ? EDT_VULKAN : EDT_NULL; }
			virtual u64 getMemorySize() const _IRR_OVERRIDE_;

			typedef std::shared_ptr<SVulkanRayMemory> Memory;

			//! Several contexts may build scenes with a mesh while the immediate driver compacts it.
			Memory getMemory() const;
			void setMemory(const Memory& memory);

			//! For a scene: the meshes it was built with last.
			void setMeshes(std::vector<Memory>& meshes);

			Memory Scratch;						//!< Not of a mesh that is never updated.
			std::shared_ptr<u32> SizeSlot;		//!< Of a mesh still to be compacted.
			SVulkanTicket SizeTicket;			//!< When the size is there.

		private:
			virtual void releaseDeviceObjects() _IRR_OVERRIDE_;

			CVulkanDriver& Driver;
			mutable std::mutex Mutex;
			Memory Structure;
			std::vector<Memory> Meshes;
			CLiveDeviceObjects::CLink Link;
		};
	}
}

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
