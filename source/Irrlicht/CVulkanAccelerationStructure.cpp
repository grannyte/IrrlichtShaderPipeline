// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanAccelerationStructure.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanDriver.h"
#include "CVulkanHardwareBuffer.h"
#include "os.h"
#include <algorithm>

namespace irr
{
namespace video
{

namespace
{
	const VkDeviceSize InstanceAlignment = 16;

	VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment)
	{
		return (value + alignment - 1) / alignment * alignment;
	}

	VkDeviceAddress getAddress(VkDevice device, VkBuffer buffer)
	{
		VkBufferDeviceAddressInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
		info.buffer = buffer;
		return vk::GetBufferDeviceAddress(device, &info);
	}

	//! Between a build and all that wrote what it reads, uses the same memory or reads the result.
	void barrier(VkCommandBuffer cmd)
	{
		VkMemoryBarrier all = {};
		all.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		all.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
		all.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		vk::CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &all, 0, nullptr, 0, nullptr);
	}
}

//! The parameters of a build. Info points into the vectors.
struct SVulkanRayBuild
{
	std::vector<VkAccelerationStructureGeometryKHR> Geometry;
	std::vector<VkAccelerationStructureBuildRangeInfoKHR> Ranges;
	std::vector<u32> Counts;		//!< The sizes are asked for so many primitives of each geometry.
	std::vector<CVulkanHardwareBuffer*> Inputs;
	VkAccelerationStructureBuildGeometryInfoKHR Info = {};

	void begin(VkAccelerationStructureTypeKHR type, VkBuildAccelerationStructureFlagsKHR flags)
	{
		Info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
		Info.type = type;
		Info.flags = flags;
		Info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	}

	void add(const VkAccelerationStructureGeometryKHR& geometry, u32 primitives, u32 most)
	{
		Geometry.push_back(geometry);
		VkAccelerationStructureBuildRangeInfoKHR range = {};
		range.primitiveCount = primitives;
		Ranges.push_back(range);
		Counts.push_back(most);
		Info.geometryCount = (u32)Geometry.size();
		Info.pGeometries = Geometry.data();
	}

	VkAccelerationStructureBuildSizesInfoKHR getSizes(VkDevice device) const
	{
		VkAccelerationStructureBuildSizesInfoKHR sizes = {};
		sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
		vk::GetAccelerationStructureBuildSizesKHR(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &Info, Counts.data(), &sizes);
		return sizes;
	}
};

// ================================ SVulkanRayMemory ================================

std::shared_ptr<SVulkanRayMemory> SVulkanRayMemory::create(CVulkanDriver& driver, const SVulkanContext& context,
	VkDeviceSize size, VkAccelerationStructureTypeKHR type)
{
	const bool scratch = type == VK_ACCELERATION_STRUCTURE_TYPE_MAX_ENUM_KHR;
	const VkDeviceSize alignment = scratch ? context.RayScratchAlignment : 1;
	auto memory = std::make_shared<SVulkanRayMemory>();
	memory->Driver = &driver;
	// The buffer may start anywhere: room to move up to the alignment.
	memory->Size = size + alignment - 1;
	if (!createVulkanBuffer(context, memory->Size, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
		(scratch ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR),
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memory->Buffer, memory->Memory))
		return nullptr;
	if (scratch)
	{
		memory->Address = alignUp(getAddress(context.Device, memory->Buffer), alignment);
		return memory;
	}
	VkAccelerationStructureCreateInfoKHR info = {};
	info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
	info.buffer = memory->Buffer;
	info.size = size;
	info.type = type;
	if (vulkanFailed("CVulkanDriver: vkCreateAccelerationStructureKHR",
		vk::CreateAccelerationStructureKHR(context.Device, &info, nullptr, &memory->Structure)))
	{
		memory->Structure = VK_NULL_HANDLE;
		return nullptr;
	}
	VkAccelerationStructureDeviceAddressInfoKHR address = {};
	address.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
	address.accelerationStructure = memory->Structure;
	memory->Address = vk::GetAccelerationStructureDeviceAddressKHR(context.Device, &address);
	return memory;
}

SVulkanRayMemory::~SVulkanRayMemory()
{
	SVulkanRetired retired;
	retired.Structure = Structure;
	retired.Buffer = Buffer;
	retired.Memory = Memory;
	Driver->retire(retired);
}

std::shared_ptr<u32> SVulkanRaySizes::take(const std::shared_ptr<SVulkanRaySizes>& sizes)
{
	std::lock_guard<std::mutex> lock(sizes->Mutex);
	if (sizes->Free.empty())
		return nullptr;
	const u32 slot = sizes->Free.back();
	sizes->Free.pop_back();
	return std::shared_ptr<u32>(new u32(slot), [sizes](u32* taken) {
		std::lock_guard<std::mutex> lock(sizes->Mutex);
		sizes->Free.push_back(*taken);
		delete taken;
		});
}

// ================================ CVulkanAccelerationStructure ================================

CVulkanAccelerationStructure::CVulkanAccelerationStructure(CVulkanDriver& driver, const core::array<SRayGeometry>* parts, u32 maxInstances)
	: CAccelerationStructure(&driver, parts, maxInstances), Driver(driver), Link(driver.getLiveObjects(), *this)
{
}

CVulkanAccelerationStructure::~CVulkanAccelerationStructure()
{
	if (Link.leave())
		CVulkanAccelerationStructure::releaseDeviceObjects();
}

void CVulkanAccelerationStructure::releaseDeviceObjects()
{
	Owner = 0;
	if (SizeSlot)
	{
		// The GPU may still write the size.
		SVulkanRetired retired;
		retired.Held = SizeSlot;
		SizeSlot.reset();
		Driver.retire(retired);
	}
	Scratch.reset();
	std::lock_guard<std::mutex> lock(Mutex);
	Structure.reset();
	Meshes.clear();
}

u64 CVulkanAccelerationStructure::getMemorySize() const
{
	std::lock_guard<std::mutex> lock(Mutex);
	return (Structure ? Structure->Size : 0) + (Scratch ? Scratch->Size : 0);
}

CVulkanAccelerationStructure::Memory CVulkanAccelerationStructure::getMemory() const
{
	std::lock_guard<std::mutex> lock(Mutex);
	return Structure;
}

void CVulkanAccelerationStructure::setMemory(const Memory& memory)
{
	std::lock_guard<std::mutex> lock(Mutex);
	Structure = memory;
}

void CVulkanAccelerationStructure::setMeshes(std::vector<Memory>& meshes)
{
	std::lock_guard<std::mutex> lock(Mutex);
	Meshes.swap(meshes);
}

// ================================ CVulkanDriver ================================

bool CVulkanDriver::initRayQuery()
{
	VkQueryPoolCreateInfo info = {};
	info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
	info.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
	info.queryCount = SVulkanRaySizes::SlotCount;
	RaySizes = std::make_shared<SVulkanRaySizes>();
	if (vulkanFailed("CVulkanDriver: query pool for ray tracing", vk::CreateQueryPool(Context.Device, &info, nullptr, &RaySizes->Pool)))
		return false;
	for (u32 i = 0; i < SVulkanRaySizes::SlotCount; ++i)
		RaySizes->Free.push_back(i);
	// What a slot without a scene reads.
	EmptyRayScene = createRayScene(1);
	return EmptyRayScene != nullptr;
}

void CVulkanDriver::clearRayQuery()
{
	unbindRayScenes();
	if (EmptyRayScene)
		EmptyRayScene->drop();
	EmptyRayScene = nullptr;
	if (RaySizes)
		vk::DestroyQueryPool(Context.Device, RaySizes->Pool, nullptr);
	RaySizes.reset();
}

bool CVulkanDriver::describeRayMesh(const std::vector<SRayTriangles>& parts, bool allowUpdate, SVulkanRayBuild& build)
{
	build.begin(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
		(allowUpdate ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR : VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR));
	for (size_t i = 0; i < parts.size(); ++i)
	{
		const SRayTriangles& part = parts[i];
		CVulkanHardwareBuffer* const vertices = part.Positions ? updateComputeBuffer(part.Positions) : updateMeshBuffer(part.Vertices);
		CVulkanHardwareBuffer* const indices = part.Indices ? updateMeshBuffer(part.Indices) : nullptr;
		if (!vertices || (part.Indices && !indices))
			return false;

		VkAccelerationStructureGeometryKHR geometry = {};
		geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
		geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR; // unless the instance says otherwise
		VkAccelerationStructureGeometryTrianglesDataKHR& triangles = geometry.geometry.triangles;
		triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
		triangles.vertexFormat = part.Format == SRayTriangles::EF_HALF4 ? VK_FORMAT_R16G16B16A16_SFLOAT :
			part.Format == SRayTriangles::EF_SNORM4 ? VK_FORMAT_R16G16B16A16_SNORM : VK_FORMAT_R32G32B32_SFLOAT;
		triangles.vertexData.deviceAddress = getAddress(Context.Device, vertices->getBuffer()) + vertices->getOffset() + part.Offset;
		triangles.vertexStride = part.Stride;
		triangles.maxVertex = part.VertexCount - 1;
		triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
		build.Inputs.push_back(vertices);
		if (indices)
		{
			triangles.indexType = part.Index32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
			triangles.indexData.deviceAddress = getAddress(Context.Device, indices->getBuffer()) + indices->getOffset();
			build.Inputs.push_back(indices);
		}
		build.add(geometry, part.TriangleCount, part.TriangleCount);
	}
	return true;
}

bool CVulkanDriver::recordRayBuild(CVulkanAccelerationStructure& target, const SVulkanRayMemory& scratch, SVulkanRayBuild& build,
	bool refit, const SVulkanStaging* staging)
{
	const VkCommandBuffer cmd = beginOrdered();
	if (cmd == VK_NULL_HANDLE)
	{
		if (staging)
			retireBuffer(staging->Buffer, staging->Memory);
		return false;
	}
	for (size_t i = 0; i < build.Inputs.size(); ++i)
		noteUse(cmd, build.Inputs[i]->ComputeUse, false);
	noteUse(cmd, ResourceOwner->RayUse, true);

	const CVulkanAccelerationStructure::Memory memory = target.getMemory();
	build.Info.mode = refit ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	build.Info.srcAccelerationStructure = refit ? memory->Structure : VK_NULL_HANDLE;
	build.Info.dstAccelerationStructure = memory->Structure;
	build.Info.scratchData.deviceAddress = scratch.Address;
	const VkAccelerationStructureBuildRangeInfoKHR* const ranges = build.Ranges.data();
	barrier(cmd);
	vk::CmdBuildAccelerationStructuresKHR(cmd, 1, &build.Info, &ranges);
	barrier(cmd);
	SVulkanTicket ticket;
	if (target.SizeSlot)
	{
		vk::CmdResetQueryPool(cmd, ResourceOwner->RaySizes->Pool, *target.SizeSlot, 1);
		vk::CmdWriteAccelerationStructuresPropertiesKHR(cmd, 1, &memory->Structure,
			VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, ResourceOwner->RaySizes->Pool, *target.SizeSlot);
	}
	endOrdered(cmd, staging, &ticket);
	if (target.SizeSlot)
		target.SizeTicket = ticket;
	return true;
}

IAccelerationStructure* CVulkanDriver::createMeshAccelerationStructure(const core::array<SRayGeometry>& parts, bool allowUpdate)
{
	const c8* const call = "createMeshAccelerationStructure";
	std::vector<SRayTriangles> triangles;
	SVulkanRayBuild build;
	if (!hasRayQuery(call) || !resolveRayMesh(call, parts, triangles) || !describeRayMesh(triangles, allowUpdate, build))
		return 0;

	const VkAccelerationStructureBuildSizesInfoKHR sizes = build.getSizes(Context.Device);
	CVulkanAccelerationStructure* const mesh = new CVulkanAccelerationStructure(*this, allowUpdate ? &parts : 0, 0);
	mesh->setMemory(SVulkanRayMemory::create(*this, Context, sizes.accelerationStructureSize, build.Info.type));
	CVulkanAccelerationStructure::Memory scratch = SVulkanRayMemory::create(*this, Context,
		core::max_(sizes.buildScratchSize, sizes.updateScratchSize), VK_ACCELERATION_STRUCTURE_TYPE_MAX_ENUM_KHR);
	if (allowUpdate)
	{
		mesh->Scratch = scratch;
		mesh->noteBuilt(triangles, true);
	}
	else
		mesh->SizeSlot = SVulkanRaySizes::take(RaySizes);
	if (mesh->getMemory() && scratch && recordRayBuild(*mesh, *scratch, build, false, nullptr))
		return mesh;
	mesh->drop();
	return 0;
}

bool CVulkanDriver::updateAccelerationStructure(IAccelerationStructure* structure, bool rebuild)
{
	const c8* const call = "updateAccelerationStructure";
	CVulkanAccelerationStructure* const mesh = hasRayQuery(call) ?
		static_cast<CVulkanAccelerationStructure*>(ownRayStructure(call, structure, false)) : 0;
	std::vector<SRayTriangles> triangles;
	if (!mesh || !resolveRayUpdate(call, *mesh, rebuild, triangles))
		return false;
	if (ResourceOwner != this && !SceneOpen)
		return refuse(call, "no recording is open");
	followScene();
	SVulkanRayBuild build;
	if (!describeRayMesh(triangles, true, build) || !recordRayBuild(*mesh, *mesh->Scratch, build, !rebuild, nullptr))
		return false;
	mesh->noteBuilt(triangles, rebuild);
	return true;
}

CVulkanAccelerationStructure* CVulkanDriver::createRayScene(u32 maxInstances)
{
	SVulkanRayBuild build;
	describeRayScene(0, 0, maxInstances, build);
	const VkAccelerationStructureBuildSizesInfoKHR sizes = build.getSizes(Context.Device);
	CVulkanAccelerationStructure* const scene = new CVulkanAccelerationStructure(*this, 0, maxInstances);
	scene->setMemory(SVulkanRayMemory::create(*this, Context, sizes.accelerationStructureSize, build.Info.type));
	scene->Scratch = SVulkanRayMemory::create(*this, Context, sizes.buildScratchSize, VK_ACCELERATION_STRUCTURE_TYPE_MAX_ENUM_KHR);
	// Empty until the application fills it, so that whatever traces in it reads something valid.
	if (scene->getMemory() && scene->Scratch && fillRayScene(*scene, 0, 0))
		return scene;
	scene->drop();
	return 0;
}

IAccelerationStructure* CVulkanDriver::createSceneAccelerationStructure(u32 maxInstances)
{
	const c8* const call = "createSceneAccelerationStructure";
	if (!hasRayQuery(call) || !resolveRaySceneSize(call, maxInstances))
		return 0;
	return createRayScene(maxInstances);
}

void CVulkanDriver::describeRayScene(VkDeviceAddress instances, u32 count, u32 maxInstances, SVulkanRayBuild& build)
{
	build.begin(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);
	VkAccelerationStructureGeometryKHR geometry = {};
	geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
	geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	geometry.geometry.instances.data.deviceAddress = instances;
	build.add(geometry, count, maxInstances);
}

bool CVulkanDriver::fillRayScene(CVulkanAccelerationStructure& scene, const SRayInstance* instances, u32 count)
{
	static_assert(sizeof(SRayInstanceRecord) == sizeof(VkAccelerationStructureInstanceKHR), "the record is what Vulkan reads");
	SVulkanStaging staging;
	staging.Size = core::max_(count, 1u) * sizeof(SRayInstanceRecord) + InstanceAlignment - 1;
	if (!createVulkanBuffer(Context, staging.Size,
		VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging.Buffer, staging.Memory))
		return false;
	void* mapped = nullptr;
	if (vulkanFailed("CVulkanDriver: vkMapMemory (instances)", vk::MapMemory(Context.Device, staging.Memory, 0, VK_WHOLE_SIZE, 0, &mapped)))
	{
		retireBuffer(staging.Buffer, staging.Memory);
		return false;
	}
	const VkDeviceAddress start = getAddress(Context.Device, staging.Buffer), address = alignUp(start, InstanceAlignment);
	SRayInstanceRecord* const records = reinterpret_cast<SRayInstanceRecord*>(static_cast<u8*>(mapped) + (address - start));
	std::vector<CVulkanAccelerationStructure::Memory> meshes;
	for (u32 i = 0; i < count; ++i)
	{
		CVulkanAccelerationStructure* const mesh = static_cast<CVulkanAccelerationStructure*>(instances[i].Mesh);
		if (mesh)
			meshes.push_back(mesh->getMemory());
		SRayInstanceRecord record; // the mapped memory is slow to read
		record.set(instances[i], mesh ? meshes.back()->Address : 0);
		records[i] = record;
	}
	vk::UnmapMemory(Context.Device, staging.Memory);
	std::sort(meshes.begin(), meshes.end());
	meshes.erase(std::unique(meshes.begin(), meshes.end()), meshes.end());

	SVulkanRayBuild build;
	describeRayScene(address, count, scene.MaxInstances, build);
	if (!recordRayBuild(scene, *scene.Scratch, build, false, &staging))
		return false;
	if (ResourceOwner == this)
		scene.setMeshes(meshes);
	else
	{
		// The scene has these meshes from execute() on, and never if the recording is thrown away.
		scene.grab();
		RecordedRayScenes.push_back(std::make_pair(&scene, std::move(meshes)));
	}
	return true;
}

void CVulkanDriver::finishRecordedRayScenes(bool executed)
{
	for (size_t i = 0; i < RecordedRayScenes.size(); ++i)
	{
		if (executed)
			RecordedRayScenes[i].first->setMeshes(RecordedRayScenes[i].second);
		RecordedRayScenes[i].first->drop();
	}
	RecordedRayScenes.clear();
}

void CVulkanDriver::compactRayMesh(CVulkanAccelerationStructure& mesh)
{
	if (!mesh.SizeSlot || !isComplete(mesh.SizeTicket, false))
		return;
	u64 size = 0;
	const VkResult result = vk::GetQueryPoolResults(Context.Device, RaySizes->Pool, *mesh.SizeSlot, 1, sizeof(size), &size, sizeof(size), VK_QUERY_RESULT_64_BIT);
	mesh.SizeSlot.reset();
	const CVulkanAccelerationStructure::Memory from = mesh.getMemory();
	if (result != VK_SUCCESS || !size || size >= from->Size)
		return;
	const CVulkanAccelerationStructure::Memory to = SVulkanRayMemory::create(*this, Context, size, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR);
	const VkCommandBuffer cmd = to ? beginOrdered() : VK_NULL_HANDLE;
	if (cmd == VK_NULL_HANDLE)
		return;
	VkCopyAccelerationStructureInfoKHR copy = {};
	copy.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
	copy.src = from->Structure;
	copy.dst = to->Structure;
	copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
	vk::CmdCopyAccelerationStructureKHR(cmd, &copy);
	barrier(cmd);
	endOrdered(cmd);
	// Scenes hold on to the old one until they are built again.
	mesh.setMemory(to);
}

bool CVulkanDriver::buildSceneAccelerationStructure(IAccelerationStructure* structure, const SRayInstance* instances, u32 count)
{
	const c8* const call = "buildSceneAccelerationStructure";
	CVulkanAccelerationStructure* const scene = hasRayQuery(call) ?
		static_cast<CVulkanAccelerationStructure*>(ownRayStructure(call, structure, true)) : 0;
	if (!scene || !resolveRayInstances(call, *scene, instances, count))
		return false;
	if (ResourceOwner != this && !SceneOpen)
		return refuse(call, "no recording is open");
	followScene();
	if (ResourceOwner == this)
		for (u32 i = 0; i < count; ++i)
			if (instances[i].Mesh)
				compactRayMesh(*static_cast<CVulkanAccelerationStructure*>(instances[i].Mesh));
	return fillRayScene(*scene, instances, count);
}

void CVulkanDriver::getRayScenes(VkAccelerationStructureKHR* scenes) const
{
	for (u32 i = 0; i < EMCS_MAX_COMPUTE_SRV_SLOTS; ++i)
	{
		CVulkanAccelerationStructure* scene = static_cast<CVulkanAccelerationStructure*>(RayScenes[i]);
		if (!scene)
			scene = ResourceOwner->EmptyRayScene;
		scenes[i] = scene ? scene->getMemory()->Structure : VK_NULL_HANDLE;
	}
}

SVulkanComputeConstants CVulkanDriver::prepareComputeConstants(VkCommandBuffer commandBuffer, const CVulkanComputeMaterial& material)
{
	SVulkanComputeConstants constants;
	constants.Recorder = &ConstantRecorder;
	// As getComputeArena()
	if (onComputeQueue() && commandBuffer == OpenBatch.CommandBuffer)
	{
		constants.Queue = ECQ_COMPUTE;
		constants.Serial = ComputeSerial + 1;
	}
	else if (!canRecordIntoFrame() || commandBuffer != Frames[CurrentFrameIndex].CommandBuffer)
	{
		// The innermost upload, so the next one that is submitted.
		constants.Queue = ECQ_PENDING;
		constants.Serial = ResourceOwner->UploadSerial + 1;
	}
	if (material.ReadsAccelerationStructures)
	{
		noteUse(commandBuffer, ResourceOwner->RayUse, false);
		getRayScenes(constants.RayScenes);
	}
	return constants;
}

bool CVulkanDriver::createRayTables(CVulkanComputeMaterial& material)
{
	SVulkanRayPipeline& rays = *material.Rays;
	SRayTables tables(rays.Shaders);
	SVulkanStaging staging;
	void* mapped = nullptr;
	const VkDeviceSize bytes = tables.Data.size();
	// The buffer may start anywhere: room to move up to the alignment.
	if (!Compute->getRayTables(material, tables) || !createVulkanBuffer(Context, bytes + SRayTables::Alignment - 1,
		VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, rays.Table, rays.TableMemory) || !createVulkanStaging(Context, bytes, staging, mapped))
		return false;
	memcpy(mapped, tables.Data.data(), tables.Data.size());
	vk::UnmapMemory(Context.Device, staging.Memory);
	const VkDeviceAddress buffer = getAddress(Context.Device, rays.Table), start = alignUp(buffer, SRayTables::Alignment);
	const VkCommandBuffer cmd = beginUpload();
	if (cmd != VK_NULL_HANDLE)
	{
		const VkBufferCopy region = { 0, start - buffer, bytes };
		vk::CmdCopyBuffer(cmd, staging.Buffer, rays.Table, 1, &region);
		CVulkanCompute::bufferBarrier(cmd, rays.Table, 0, VK_WHOLE_SIZE, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR);
		endUploadAndWait(cmd);
	}
	retireBuffer(staging.Buffer, staging.Memory);
	rays.RayGeneration = { start, SRayTables::RecordSize, SRayTables::RecordSize };
	rays.Miss = { start + tables.MissStart, SRayTables::RecordSize, tables.MissSize };
	rays.HitGroups = { start + tables.HitGroupStart, SRayTables::RecordSize, tables.HitGroupSize };
	return cmd != VK_NULL_HANDLE;
}

} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
