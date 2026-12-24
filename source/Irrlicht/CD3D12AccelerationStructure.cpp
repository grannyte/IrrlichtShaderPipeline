// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CD3D12AccelerationStructure.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include "CD3D12Driver.h"
#include "CD3D12HardwareBuffer.h"
#include "os.h"
#include <algorithm>

namespace irr
{
namespace video
{

namespace
{
	HRESULT createRayBuffer(ID3D12Device* device, D3D12_HEAP_TYPE heap, UINT64 bytes, D3D12_RESOURCE_STATES state,
		D3D12_RESOURCE_FLAGS flags, ComPtr<ID3D12Resource>& out)
	{
		D3D12_HEAP_PROPERTIES properties = {};
		properties.Type = heap;
		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = bytes;
		desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		desc.Flags = flags;
		return device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(out.ReleaseAndGetAddressOf()));
	}

	//! Between a build and what used the same memory before or reads the result.
	void barrier(ID3D12GraphicsCommandList* list)
	{
		const CD3DX12_RESOURCE_BARRIER all = CD3DX12_RESOURCE_BARRIER::UAV(nullptr);
		list->ResourceBarrier(1, &all);
	}
}

//! The parameters of a build. Inputs points into Geometry.
struct SD3D12RayBuild
{
	struct SSource
	{
		CD3D12HardwareBuffer* Vertices;
		CD3D12HardwareBuffer* Indices;
		u32 Offset;
		D3D12_RESOURCE_STATES States[2]; //!< before the build
	};
	std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> Geometry;
	std::vector<SSource> Sources;
	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS Inputs = {};

	D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO getSizes(ID3D12Device* device) const
	{
		D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = {};
		ComPtr<ID3D12Device5> device5;
		if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&device5))))
			device5->GetRaytracingAccelerationStructurePrebuildInfo(&Inputs, &sizes);
		return sizes;
	}

	//! Fills in the addresses on the list the build is recorded on: `recorder`'s, or null for the pending one.
	void bind(ID3D12GraphicsCommandList* list, const CD3D12Driver* recorder)
	{
		for (size_t i = 0; i < Sources.size(); ++i)
		{
			SSource& source = Sources[i];
			D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC& triangles = Geometry[i].Triangles;
			source.States[0] = source.Vertices->getCurrentState();
			triangles.VertexBuffer.StartAddress = source.Vertices->getBuildInput(list, recorder) + source.Offset;
			if (!source.Indices)
				continue;
			source.States[1] = source.Indices->getCurrentState();
			triangles.IndexBuffer = source.Indices->getBuildInput(list, recorder);
		}
	}

	//! A draw expects the buffers of a mesh as it left them. Backwards, for one that serves two parts.
	void unbind(ID3D12GraphicsCommandList* list)
	{
		for (size_t i = Sources.size(); i-- > 0;)
		{
			if (Sources[i].Indices)
				Sources[i].Indices->endBuildInput(list, Sources[i].States[1]);
			Sources[i].Vertices->endBuildInput(list, Sources[i].States[0]);
		}
	}
};

// ================================ SD3D12RayMemory ================================

std::shared_ptr<SD3D12RayMemory> SD3D12RayMemory::create(CD3D12Driver& driver, UINT64 size, bool scratch)
{
	auto memory = std::make_shared<SD3D12RayMemory>();
	memory->Driver = &driver;
	memory->Size = pages(size);
	const HRESULT hr = createRayBuffer(driver.getDevice(), D3D12_HEAP_TYPE_DEFAULT, size, scratch ? D3D12_RESOURCE_STATE_COMMON :
		D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, memory->Resource);
	if (SUCCEEDED(hr))
		return memory;
	logD3D12Failure("CD3D12Driver: buffer for an acceleration structure", hr, driver.getDevice());
	return nullptr;
}

SD3D12RayMemory::~SD3D12RayMemory()
{
	Driver->retireResource(std::move(Resource));
}

// ================================ CD3D12AccelerationStructure ================================

CD3D12AccelerationStructure::CD3D12AccelerationStructure(CD3D12Driver& driver, const core::array<SRayGeometry>* parts, u32 maxInstances)
	: CAccelerationStructure(&driver, parts, maxInstances), Driver(driver), Link(driver.getLiveObjects(), *this)
{
}

CD3D12AccelerationStructure::~CD3D12AccelerationStructure()
{
	if (Link.leave())
		CD3D12AccelerationStructure::releaseDeviceObjects();
}

void CD3D12AccelerationStructure::releaseDeviceObjects()
{
	Owner = 0;
	Driver.freeRaySize(SizeSlot);
	Scratch.reset();
	std::lock_guard<std::mutex> lock(Mutex);
	Structure.reset();
	Meshes.clear();
}

u64 CD3D12AccelerationStructure::getMemorySize() const
{
	std::lock_guard<std::mutex> lock(Mutex);
	return (Structure ? Structure->Size : 0) + (Scratch ? Scratch->Size : 0);
}

CD3D12AccelerationStructure::Memory CD3D12AccelerationStructure::getMemory() const
{
	std::lock_guard<std::mutex> lock(Mutex);
	return Structure;
}

void CD3D12AccelerationStructure::setMemory(const Memory& memory)
{
	std::lock_guard<std::mutex> lock(Mutex);
	Structure = memory;
}

void CD3D12AccelerationStructure::setMeshes(std::vector<Memory>& meshes)
{
	std::lock_guard<std::mutex> lock(Mutex);
	Meshes.swap(meshes);
}

// ================================ CD3D12HardwareBuffer ================================

D3D12_GPU_VIRTUAL_ADDRESS CD3D12HardwareBuffer::getBuildInput(ID3D12GraphicsCommandList* list, const CD3D12Driver* recorder)
{
	if (IsDefaultHeapPath)
	{
		transitionTo(list, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		return Resources[0]->GetGPUVirtualAddress();
	}
	// From the upload block: the default-heap copy, if there is one, is in the state for drawing.
	SVersion& current = Versions.back();
	if (recorder)
	{
		UINT64& stamp = current.Stamps[recorder->getRecorderSlot()];
		stamp = core::max_(stamp, recorder->getRecordingFenceValue());
	}
	else
		current.PendingCopy = Driver->pendingComputeFenceLocked();
	return findBlock(current.Block)->Resource->GetGPUVirtualAddress() + current.Begin;
}

void CD3D12HardwareBuffer::endBuildInput(ID3D12GraphicsCommandList* list, D3D12_RESOURCE_STATES before)
{
	if (IsDefaultHeapPath)
		transitionTo(list, before);
}

// ================================ CD3D12Driver ================================

s32 CD3D12Driver::takeRaySize()
{
	std::lock_guard<std::mutex> lock(RaySizes->Mutex);
	if (!RaySizes->Written)
	{
		const UINT64 bytes = SD3D12RaySizes::SlotCount * sizeof(UINT64);
		void* mapped = nullptr;
		HRESULT hr = createRayBuffer(Device.Get(), D3D12_HEAP_TYPE_READBACK, bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE, RaySizes->Readback);
		if (SUCCEEDED(hr))
			hr = RaySizes->Readback->Map(0, nullptr, &mapped);
		if (SUCCEEDED(hr))
			hr = createRayBuffer(Device.Get(), D3D12_HEAP_TYPE_DEFAULT, bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, RaySizes->Written);
		if (FAILED(hr))
		{
			logD3D12Failure("CD3D12Driver: buffer for the sizes of acceleration structures", hr, Device.Get());
			return -1;
		}
		RaySizes->Mapped = static_cast<const UINT64*>(mapped);
		for (u32 i = 0; i < SD3D12RaySizes::SlotCount; ++i)
			RaySizes->Free.push_back(i);
	}
	if (RaySizes->Free.empty())
		return -1;
	const u32 slot = RaySizes->Free.back();
	RaySizes->Free.pop_back();
	return (s32)slot;
}

void CD3D12Driver::freeRaySize(s32& slot)
{
	// Sizes are only written on the pending lists, in order: the next one in this slot comes after this one.
	if (slot >= 0)
	{
		std::lock_guard<std::mutex> lock(RaySizes->Mutex);
		RaySizes->Free.push_back((u32)slot);
	}
	slot = -1;
}

bool CD3D12Driver::describeRayMesh(const std::vector<SRayTriangles>& parts, bool allowUpdate, SD3D12RayBuild& build)
{
	for (size_t i = 0; i < parts.size(); ++i)
	{
		const SRayTriangles& part = parts[i];
		SD3D12RayBuild::SSource source = {};
		source.Vertices = part.Positions ? updateComputeBuffer(part.Positions) : updateMeshBuffer(part.Vertices);
		source.Indices = part.Indices ? updateMeshBuffer(part.Indices) : nullptr;
		source.Offset = part.Offset;
		if (!source.Vertices || (part.Indices && !source.Indices))
			return false;
		build.Sources.push_back(source);

		D3D12_RAYTRACING_GEOMETRY_DESC geometry = {};
		geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
		geometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE; // unless the instance says otherwise
		geometry.Triangles.VertexFormat = part.Format == SRayTriangles::EF_HALF4 ? DXGI_FORMAT_R16G16B16A16_FLOAT :
			part.Format == SRayTriangles::EF_SNORM4 ? DXGI_FORMAT_R16G16B16A16_SNORM : DXGI_FORMAT_R32G32B32_FLOAT;
		geometry.Triangles.VertexCount = part.VertexCount;
		geometry.Triangles.VertexBuffer.StrideInBytes = part.Stride;
		geometry.Triangles.IndexFormat = !part.Indices ? DXGI_FORMAT_UNKNOWN : part.Index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
		geometry.Triangles.IndexCount = part.Indices ? part.TriangleCount * 3 : 0;
		build.Geometry.push_back(geometry);
	}
	build.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
	build.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
		(allowUpdate ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION);
	build.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
	build.Inputs.NumDescs = (UINT)build.Geometry.size();
	build.Inputs.pGeometryDescs = build.Geometry.data();
	return true;
}

bool CD3D12Driver::recordRayBuild(ID3D12GraphicsCommandList* list, const CD3D12Driver* recorder, const CD3D12AccelerationStructure& target,
	const SD3D12RayMemory& scratch, SD3D12RayBuild& build, bool refit)
{
	ComPtr<ID3D12GraphicsCommandList4> list4;
	if (!list || FAILED(list->QueryInterface(IID_PPV_ARGS(&list4))))
		return false;
	const CD3D12AccelerationStructure::Memory memory = target.getMemory();
	build.bind(list, recorder);
	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc = {};
	desc.Inputs = build.Inputs;
	desc.DestAccelerationStructureData = memory->getAddress();
	desc.ScratchAccelerationStructureData = scratch.getAddress();
	if (refit)
	{
		desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
		desc.SourceAccelerationStructureData = desc.DestAccelerationStructureData;
	}
	D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC size = {};
	size.InfoType = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE;
	const UINT64 sizeOffset = target.SizeSlot >= 0 ? target.SizeSlot * sizeof(UINT64) : 0;
	if (target.SizeSlot >= 0)
		size.DestBuffer = RaySizes->Written->GetGPUVirtualAddress() + sizeOffset;
	barrier(list);
	list4->BuildRaytracingAccelerationStructure(&desc, target.SizeSlot >= 0 ? 1 : 0, target.SizeSlot >= 0 ? &size : nullptr);
	barrier(list);
	if (target.SizeSlot >= 0)
	{
		D3D12_RESOURCE_BARRIER transition = CD3DX12_RESOURCE_BARRIER::Transition(RaySizes->Written.Get(),
			D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
		list->ResourceBarrier(1, &transition);
		list->CopyBufferRegion(RaySizes->Readback.Get(), sizeOffset, RaySizes->Written.Get(), sizeOffset, sizeof(UINT64));
		std::swap(transition.Transition.StateBefore, transition.Transition.StateAfter);
		list->ResourceBarrier(1, &transition);
	}
	build.unbind(list);
	return true;
}

IAccelerationStructure* CD3D12Driver::createMeshAccelerationStructure(const core::array<SRayGeometry>& parts, bool allowUpdate)
{
	const c8* const call = "createMeshAccelerationStructure";
	std::vector<SRayTriangles> triangles;
	SD3D12RayBuild build;
	if (!hasRayQuery(call) || !resolveRayMesh(call, parts, triangles) || !describeRayMesh(triangles, allowUpdate, build))
		return 0;

	const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = build.getSizes(Device.Get());
	if (!sizes.ResultDataMaxSizeInBytes)
	{
		refuse(call, "the device can not build it");
		return 0;
	}
	CD3D12AccelerationStructure* const mesh = new CD3D12AccelerationStructure(*this, allowUpdate ? &parts : 0, 0);
	const CD3D12AccelerationStructure::Memory memory = SD3D12RayMemory::create(*this, sizes.ResultDataMaxSizeInBytes, false);
	const CD3D12AccelerationStructure::Memory scratch = SD3D12RayMemory::create(*this,
		core::max_(sizes.ScratchDataSizeInBytes, sizes.UpdateScratchDataSizeInBytes), true);
	mesh->setMemory(memory);
	if (allowUpdate)
	{
		mesh->Scratch = scratch;
		mesh->noteBuilt(triangles, true);
	}
	else
		mesh->SizeSlot = takeRaySize();

	// Ahead of the scene's list, so that a loader thread can do it. What the scene wrote goes first.
	for (size_t i = 0; i < build.Sources.size(); ++i)
	{
		build.Sources[i].Vertices->orderAfterScene(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		if (build.Sources[i].Indices)
			build.Sources[i].Indices->orderAfterScene(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	}
	bool built = false;
	if (memory && scratch)
	{
		PendingComputeScope scope(this);
		built = recordRayBuild(scope.commandList(), nullptr, *mesh, *scratch, build, false);
		if (built)
		{
			scope.keep(memory->Resource);
			scope.keep(scratch->Resource);
			mesh->SizeFence = pendingComputeFenceLocked();
		}
	}
	if (built)
		return mesh;
	mesh->drop();
	return 0;
}

bool CD3D12Driver::updateAccelerationStructure(IAccelerationStructure* structure, bool rebuild)
{
	const c8* const call = "updateAccelerationStructure";
	CD3D12AccelerationStructure* const mesh = hasRayQuery(call) ?
		static_cast<CD3D12AccelerationStructure*>(ownRayStructure(call, structure, false)) : 0;
	std::vector<SRayTriangles> triangles;
	if (!mesh || !resolveRayUpdate(call, *mesh, rebuild, triangles))
		return false;
	if (ResourceOwner != this && !SceneOpen)
		return refuse(call, "no recording is open");
	followScene();
	SD3D12RayBuild build;
	if (!describeRayMesh(triangles, true, build))
		return false;
	StateRecorder recorder(this);
	if (!recordRayBuild(recorder.commandList(), SceneOpen ? this : nullptr, *mesh, *mesh->Scratch, build, !rebuild))
		return false;
	ResourceOwner->noteUse(ResourceOwner->RayUse, recorder.commandList(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
	holdForRecording(mesh);
	mesh->noteBuilt(triangles, rebuild);
	return true;
}

IAccelerationStructure* CD3D12Driver::createSceneAccelerationStructure(u32 maxInstances)
{
	const c8* const call = "createSceneAccelerationStructure";
	if (!hasRayQuery(call) || !resolveRaySceneSize(call, maxInstances))
		return 0;
	SD3D12RayBuild build;
	describeRayScene(0, maxInstances, build);
	const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = build.getSizes(Device.Get());
	const CD3D12AccelerationStructure::Memory memory = SD3D12RayMemory::create(*this, sizes.ResultDataMaxSizeInBytes, false);
	const CD3D12AccelerationStructure::Memory scratch = SD3D12RayMemory::create(*this, sizes.ScratchDataSizeInBytes, true);
	if (!memory || !scratch)
		return 0;
	CD3D12AccelerationStructure* const scene = new CD3D12AccelerationStructure(*this, 0, maxInstances);
	scene->setMemory(memory);
	scene->Scratch = scratch;
	// Empty until the application fills it, so that whatever traces in it reads something valid.
	describeRayScene(0, 0, build);
	bool built = false;
	{
		PendingComputeScope scope(this);
		built = recordRayBuild(scope.commandList(), nullptr, *scene, *scratch, build, false);
		if (built)
		{
			scope.keep(memory->Resource);
			scope.keep(scratch->Resource);
		}
	}
	if (built)
		return scene;
	scene->drop();
	return 0;
}

void CD3D12Driver::describeRayScene(D3D12_GPU_VIRTUAL_ADDRESS instances, u32 count, SD3D12RayBuild& build)
{
	build.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
	build.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
	build.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
	build.Inputs.NumDescs = count;
	build.Inputs.InstanceDescs = instances;
}

void CD3D12Driver::compactRayMesh(CD3D12AccelerationStructure& mesh)
{
	if (mesh.SizeSlot < 0 || !reachUploadFence(mesh.SizeFence, false))
		return;
	const UINT64 size = RaySizes->Mapped[mesh.SizeSlot];
	freeRaySize(mesh.SizeSlot);
	const CD3D12AccelerationStructure::Memory from = mesh.getMemory();
	if (!size || SD3D12RayMemory::pages(size) >= from->Size)
		return;
	const CD3D12AccelerationStructure::Memory to = SD3D12RayMemory::create(*this, size, false);
	StateRecorder recorder(this);
	ComPtr<ID3D12GraphicsCommandList4> list;
	if (!to || !recorder.commandList() || FAILED(recorder.commandList()->QueryInterface(IID_PPV_ARGS(&list))))
		return;
	list->CopyRaytracingAccelerationStructure(to->getAddress(), from->getAddress(), D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
	barrier(list.Get());
	recorder.keep(from->Resource);
	recorder.keep(to->Resource);
	// Scenes hold on to the old one until they are built again.
	mesh.setMemory(to);
}

bool CD3D12Driver::buildSceneAccelerationStructure(IAccelerationStructure* structure, const SRayInstance* instances, u32 count)
{
	static_assert(sizeof(SRayInstanceRecord) == sizeof(D3D12_RAYTRACING_INSTANCE_DESC), "the record is what D3D12 reads");
	const c8* const call = "buildSceneAccelerationStructure";
	CD3D12AccelerationStructure* const scene = hasRayQuery(call) ?
		static_cast<CD3D12AccelerationStructure*>(ownRayStructure(call, structure, true)) : 0;
	if (!scene || !resolveRayInstances(call, *scene, instances, count))
		return false;
	if (ResourceOwner != this && !SceneOpen)
		return refuse(call, "no recording is open");
	followScene();
	if (ResourceOwner == this)
		for (u32 i = 0; i < count; ++i)
			if (instances[i].Mesh)
				compactRayMesh(*static_cast<CD3D12AccelerationStructure*>(instances[i].Mesh));

	StateRecorder recorder(this);
	ID3D12Resource* upload = nullptr;
	UINT64 offset = 0;
	u8* mapped = nullptr;
	if (!recorder.commandList() || (count && !recorder.allocateUpload(count * sizeof(SRayInstanceRecord), upload, offset, mapped)))
		return false;
	std::vector<CD3D12AccelerationStructure::Memory> meshes;
	for (u32 i = 0; i < count; ++i)
	{
		CD3D12AccelerationStructure* const mesh = static_cast<CD3D12AccelerationStructure*>(instances[i].Mesh);
		if (mesh)
			meshes.push_back(mesh->getMemory());
		SRayInstanceRecord record; // the mapped memory is slow to read
		record.set(instances[i], mesh ? meshes.back()->getAddress() : 0);
		reinterpret_cast<SRayInstanceRecord*>(mapped)[i] = record;
	}
	std::sort(meshes.begin(), meshes.end());
	meshes.erase(std::unique(meshes.begin(), meshes.end()), meshes.end());

	SD3D12RayBuild build;
	describeRayScene(count ? upload->GetGPUVirtualAddress() + offset : 0, count, build);
	if (!recordRayBuild(recorder.commandList(), SceneOpen ? this : nullptr, *scene, *scene->Scratch, build, false))
		return false;
	ResourceOwner->noteUse(ResourceOwner->RayUse, recorder.commandList(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, false);
	if (ResourceOwner == this)
		scene->setMeshes(meshes);
	else
	{
		// The scene has these meshes from execute() on, and never if the recording is thrown away.
		holdForRecording(scene);
		RecordedRayScenes.push_back(std::make_pair(scene, std::move(meshes)));
	}
	return true;
}

void CD3D12Driver::holdForRecording(CD3D12AccelerationStructure* structure)
{
	if (ResourceOwner == this || std::find(HeldForRecording.begin(), HeldForRecording.end(), structure) != HeldForRecording.end())
		return;
	structure->grab();
	HeldForRecording.push_back(structure);
}

void CD3D12Driver::finishRecordedRayScenes(bool executed)
{
	for (size_t i = 0; executed && i < RecordedRayScenes.size(); ++i)
		RecordedRayScenes[i].first->setMeshes(RecordedRayScenes[i].second);
	RecordedRayScenes.clear();
	for (size_t i = 0; i < HeldForRecording.size(); ++i)
		HeldForRecording[i]->drop();
	HeldForRecording.clear();
}

D3D12_GPU_VIRTUAL_ADDRESS CD3D12Driver::useRayScene(u32 slot, ID3D12GraphicsCommandList* list)
{
	CD3D12AccelerationStructure* const scene = static_cast<CD3D12AccelerationStructure*>(RayScenes[slot]);
	const CD3D12AccelerationStructure::Memory memory = scene ? scene->getMemory() : nullptr;
	if (!memory)
		return 0; // hits nothing
	ResourceOwner->noteUse(ResourceOwner->RayUse, list, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, false);
	holdForRecording(scene);
	return memory->getAddress();
}

bool CD3D12Driver::createRayPipeline(CD3D12MaterialRenderer& renderer)
{
	SD3D12RayPipeline& rays = *renderer.Rays;
	const SRayShaders& shaders = rays.Shaders;
	// Two sources may have functions of the same name, so each gets another one here.
	std::vector<std::wstring> functions, names, groupNames;
	for (size_t i = 0; i < shaders.Shaders.size(); ++i)
	{
		const core::stringc& function = shaders.Shaders[i].EntryPoint;
		functions.push_back(std::wstring(function.c_str(), function.c_str() + function.size()));
		names.push_back(L"Shader" + std::to_wstring(i));
	}
	for (size_t i = 0; i < shaders.HitGroups.size(); ++i)
		groupNames.push_back(L"HitGroup" + std::to_wstring(i));

	std::vector<std::vector<D3D12_EXPORT_DESC>> exports(rays.Libraries.size());
	for (size_t i = 0; i < shaders.Shaders.size(); ++i)
		exports[shaders.Shaders[i].Source].push_back({ names[i].c_str(), functions[i].c_str(), D3D12_EXPORT_FLAG_NONE });
	std::vector<D3D12_DXIL_LIBRARY_DESC> libraries;
	for (size_t i = 0; i < rays.Libraries.size(); ++i)
		libraries.push_back({ { rays.Libraries[i]->GetBufferPointer(), rays.Libraries[i]->GetBufferSize() },
			(UINT)exports[i].size(), exports[i].data() });
	const auto name = [&](s32 shader) { return shader < 0 ? nullptr : names[shader].c_str(); };
	std::vector<D3D12_HIT_GROUP_DESC> groups;
	for (size_t i = 0; i < shaders.HitGroups.size(); ++i)
		if (shaders.HitGroups[i].isUsed())
			groups.push_back({ groupNames[i].c_str(), D3D12_HIT_GROUP_TYPE_TRIANGLES,
				name(shaders.HitGroups[i].AnyHit), name(shaders.HitGroups[i].ClosestHit), nullptr });

	const D3D12_RAYTRACING_SHADER_CONFIG sizes = { shaders.MaxPayloadSize, 2 * sizeof(f32) }; // the barycentrics
	const D3D12_RAYTRACING_PIPELINE_CONFIG pipeline = { shaders.MaxRecursion };
	const D3D12_GLOBAL_ROOT_SIGNATURE signature = { (renderer.UsesBindless ? ComputeBindlessRootSignature : ComputeRootSignature).Get() };
	std::vector<D3D12_STATE_SUBOBJECT> parts;
	for (const D3D12_DXIL_LIBRARY_DESC& library : libraries)
		parts.push_back({ D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &library });
	for (const D3D12_HIT_GROUP_DESC& group : groups)
		parts.push_back({ D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &group });
	parts.push_back({ D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &sizes });
	parts.push_back({ D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &pipeline });
	parts.push_back({ D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &signature });
	const D3D12_STATE_OBJECT_DESC desc = { D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, (UINT)parts.size(), parts.data() };
	ComPtr<ID3D12Device5> device5;
	ComPtr<ID3D12StateObjectProperties> properties;
	HRESULT hr = Device->QueryInterface(IID_PPV_ARGS(&device5));
	if (SUCCEEDED(hr))
		hr = device5->CreateStateObject(&desc, IID_PPV_ARGS(&rays.Object));
	if (SUCCEEDED(hr))
		hr = rays.Object.As(&properties);
	if (FAILED(hr))
	{
		logD3D12Failure("CD3D12Driver: ray tracing pipeline", hr, Device.Get());
		return false;
	}

	static_assert(SRayTables::RecordSize == D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES &&
		SRayTables::RecordSize % D3D12_RAYTRACING_SHADER_RECORD_BYTE_ALIGNMENT == 0 &&
		SRayTables::Alignment == D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT, "the tables are laid out as D3D12 wants them");
	SRayTables tables(shaders);
	tables.set(0, properties->GetShaderIdentifier(name(shaders.RayGeneration)));
	for (size_t i = 0; i < shaders.Miss.size(); ++i)
		if (shaders.Miss[i] >= 0)
			tables.setMiss(i, properties->GetShaderIdentifier(name(shaders.Miss[i])));
	for (size_t i = 0; i < shaders.HitGroups.size(); ++i)
		if (shaders.HitGroups[i].isUsed())
			tables.setHitGroup(i, properties->GetShaderIdentifier(groupNames[i].c_str()));
	const UINT64 bytes = tables.Data.size();
	hr = createRayBuffer(Device.Get(), D3D12_HEAP_TYPE_DEFAULT, bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_NONE, rays.Table);
	if (SUCCEEDED(hr))
	{
		PendingComputeScope scope(this);
		ID3D12Resource* upload = nullptr;
		UINT64 offset = 0;
		u8* mapped = nullptr;
		if (scope.commandList() && allocatePendingUploadLocked(bytes, upload, offset, mapped))
		{
			memcpy(mapped, tables.Data.data(), tables.Data.size());
			scope.commandList()->CopyBufferRegion(rays.Table.Get(), 0, upload, offset, bytes);
			scope.keep(rays.Table);
		}
		else
			hr = E_FAIL;
	}
	if (FAILED(hr))
	{
		logD3D12Failure("CD3D12Driver: shader tables", hr, Device.Get());
		return false;
	}
	// Once the copy is done the buffer is in the common state for good, and any list of any queue may read it.
	flushPendingCompute(true);

	const D3D12_GPU_VIRTUAL_ADDRESS start = rays.Table->GetGPUVirtualAddress();
	rays.Dispatch.RayGenerationShaderRecord = { start, SRayTables::RecordSize };
	rays.Dispatch.MissShaderTable = { start + tables.MissStart, tables.MissSize, SRayTables::RecordSize };
	rays.Dispatch.HitGroupTable = { start + tables.HitGroupStart, tables.HitGroupSize, SRayTables::RecordSize };
	return true;
}

} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
