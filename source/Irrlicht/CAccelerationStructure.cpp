// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CAccelerationStructure.h"
#include "CNullDriverCommon.h"
#include <math.h>

namespace irr
{
namespace video
{

namespace
{
	//! What both APIs allow at most.
	const u32 MaxRayInstances = 0xffffff, MaxRayTriangles = 0x1fffffff;
	//! What an index in a hit group table can reach, and a bound that keeps the size of the stack sane.
	const u32 MaxRayHitGroups = 0xffffff, MaxRayPayloadSize = 4096;

	template <class T> bool isInRange(const void* indices, u32 count, u32 vertexCount)
	{
		const T* const index = static_cast<const T*>(indices);
		for (u32 i = 0; i < count; ++i)
			if (index[i] >= vertexCount)
				return false;
		return true;
	}

	//! 0 when all is well, else why not.
	const c8* findTriangles(const SRayGeometry& part, SRayTriangles& out)
	{
		const scene::IMeshBuffer* const mb = part.MeshBuffer;
		if (!mb || !mb->getVertexDescriptor())
			return "no mesh buffer or no vertex descriptor";
		if (mb->getPrimitiveType() != scene::EPT_TRIANGLES)
			return "only EPT_TRIANGLES can be traced";
		out = SRayTriangles();
		if (part.Positions)
		{
			out.Positions = part.Positions;
			out.Format = SRayTriangles::EF_FLOAT3;
			out.Stride = part.Positions->getStructureStride();
			out.VertexCount = part.Positions->getStructureCount();
			if (out.Stride < 3 * sizeof(f32) || out.Stride % sizeof(f32))
				return "the stride of the positions has to be a multiple of 4 and at least 12";
		}
		else
		{
			const IVertexDescriptor* const layout = mb->getVertexDescriptor();
			const IVertexAttribute* const position = layout->getAttributeBySemantic(EVAS_POSITION);
			if (!position)
				return "the vertex descriptor has no EVAS_POSITION";
			const u32 elements = position->getElementCount();
			u32 component = sizeof(u16);
			if (position->getType() == EVAT_FLOAT && (elements == 3 || elements == 4))
			{
				out.Format = SRayTriangles::EF_FLOAT3;
				component = sizeof(f32);
			}
			else if (position->getType() == EVAT_HALF && elements == 4)
				out.Format = SRayTriangles::EF_HALF4;
			else if (position->getType() == EVAT_SHORT_NORM && elements == 4)
				out.Format = SRayTriangles::EF_SNORM4;
			else
				return "positions have to be 3 or 4 EVAT_FLOAT, 4 EVAT_HALF or 4 EVAT_SHORT_NORM";
			out.Stream = position->getBufferID();
			out.Offset = position->getOffset();
			out.Stride = layout->getVertexSize(out.Stream);
			if (layout->getInstanceDataStepRate(out.Stream) == EIDSR_PER_INSTANCE)
				return "the positions are one per instance";
			out.Vertices = out.Stream < mb->getVertexBufferCount() ? mb->getVertexBuffer(out.Stream) : 0;
			if (!out.Vertices || out.Vertices->getVertexSize() != out.Stride)
				return "no vertex buffer with the positions, or its vertices are not those of the descriptor";
			if (out.Offset % component || out.Stride % component)
				return "the positions are not at a multiple of the size of their elements";
			out.VertexCount = out.Vertices->getVertexCount();
		}

		scene::IIndexBuffer* const indices = mb->getIndexBuffer();
		if (indices && indices->getIndexCount())
		{
			out.Indices = indices;
			out.Index32 = indices->getType() == EIT_32BIT;
			out.TriangleCount = indices->getIndexCount() / 3;
			const u32 count = out.TriangleCount * 3;
			// The GPU does not check them, and may hang on what it finds past the end.
			if (!indices->getIndices() || !(out.Index32 ? isInRange<u32>(indices->getIndices(), count, out.VertexCount) :
				isInRange<u16>(indices->getIndices(), count, out.VertexCount)))
				return "an index is past the last vertex";
		}
		else
		{
			out.TriangleCount = out.VertexCount / 3;
			out.VertexCount = out.TriangleCount * 3;
		}
		return out.TriangleCount ? 0 : "a part has no triangle";
	}
}

CAccelerationStructure::CAccelerationStructure(const CNullDriverCommon* owner, const core::array<SRayGeometry>* parts, u32 maxInstances)
	: Owner(owner), MaxInstances(maxInstances)
{
#ifdef _DEBUG
	setDebugName("CAccelerationStructure");
#endif
	if (parts)
		Parts = *parts;
	for (u32 i = 0; i < Parts.size(); ++i)
	{
		Parts[i].MeshBuffer->grab();
		if (Parts[i].Positions)
			Parts[i].Positions->grab();
	}
}

CAccelerationStructure::~CAccelerationStructure()
{
	for (u32 i = 0; i < Parts.size(); ++i)
	{
		Parts[i].MeshBuffer->drop();
		if (Parts[i].Positions)
			Parts[i].Positions->drop();
	}
}

void CAccelerationStructure::noteBuilt(const std::vector<SRayTriangles>& triangles, bool fullBuild)
{
	Triangles = triangles;
	IndexStates.resize(triangles.size());
	for (size_t i = 0; fullBuild && i < triangles.size(); ++i)
		IndexStates[i] = triangles[i].Indices ? triangles[i].Indices->getChangedID() : 0;
}

void SRayInstanceRecord::set(const SRayInstance& instance, u64 address)
{
	// A matrix4 is meant for row vectors, these for column vectors.
	const f32* const m = instance.Transform.pointer();
	for (u32 row = 0; row < 3; ++row)
		for (u32 column = 0; column < 4; ++column)
			Transform[row][column] = m[column * 4 + row];
	const f32 determinant = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);

	const u32 cullDisable = 1, frontCounterClockwise = 2, forceOpaque = 4, forceNonOpaque = 8;
	u32 flags = instance.Opaque ? forceOpaque : forceNonOpaque;
	if (!instance.BackfaceCulling)
		flags |= cullDisable;
	// The APIs tell the front in the space of the mesh, the rasterizer after the transformation.
	if (determinant < 0.f)
		flags |= frontCounterClockwise;
	IdAndMask = instance.Id | u32(instance.Mask) << 24;
	OffsetAndFlags = instance.HitGroup | flags << 24;

	// Neither API takes a matrix without an inverse, and nothing is left of the mesh then.
	bool usable = address && determinant != 0.f && isfinite(determinant);
	for (u32 column = 0; column < 3; ++column)
		usable = usable && isfinite(m[12 + column]);
	Address = usable ? address : 0;
	if (!usable)
		for (u32 row = 0; row < 3; ++row)
			for (u32 column = 0; column < 4; ++column)
				Transform[row][column] = row == column ? 1.f : 0.f;
}

const c8* SRayShaders::getStageName(E_STAGE stage)
{
	static const c8* const names[] = { "raygeneration", "miss", "closesthit", "anyhit" };
	return names[stage];
}

s32 SRayShaders::add(const SShaderStage& stage, E_STAGE kind)
{
	if (!stage.isUsed())
		return -1;
	SShader shader = { 0, kind, stage.EntryPoint && stage.EntryPoint[0] ? stage.EntryPoint : "main" };
	while (shader.Source < Sources.size() && strcmp(Sources[shader.Source], stage.Source))
		++shader.Source;
	if (shader.Source == Sources.size())
		Sources.push_back(stage.Source);
	for (size_t i = 0; i < Shaders.size(); ++i)
		if (Shaders[i].Source == shader.Source && Shaders[i].Stage == kind && Shaders[i].EntryPoint == shader.EntryPoint)
			return (s32)i;
	Shaders.push_back(shader);
	return (s32)Shaders.size() - 1;
}

void SRayShaders::set(const SRayTracingDesc& desc)
{
	*this = SRayShaders();
	RayGeneration = add(desc.RayGeneration, ES_RAY_GENERATION);
	for (u32 i = 0; i < desc.Miss.size(); ++i)
		Miss.push_back(add(desc.Miss[i], ES_MISS));
	for (u32 i = 0; i < desc.HitGroups.size(); ++i)
	{
		const s32 closestHit = add(desc.HitGroups[i].ClosestHit, ES_CLOSEST_HIT);
		HitGroups.push_back({ closestHit, add(desc.HitGroups[i].AnyHit, ES_ANY_HIT) });
	}
	MaxPayloadSize = (desc.MaxPayloadSize + 3) & ~3u;
	MaxRecursion = desc.MaxRecursion;
}

SRayTables::SRayTables(const SRayShaders& shaders)
{
	const auto align = [](u32 size) { return (size + Alignment - 1) / Alignment * Alignment; };
	MissStart = align(RecordSize);
	MissSize = core::max_((u32)shaders.Miss.size(), 1u) * RecordSize;
	HitGroupStart = MissStart + align(MissSize);
	HitGroupSize = core::max_((u32)shaders.HitGroups.size(), 1u) * RecordSize;
	Data.resize(HitGroupStart + HitGroupSize);
}

bool CNullDriverCommon::hasRayQuery(const c8* call) const
{
	return queryFeature(EVDF_RAY_QUERY) || refuse(call, "EVDF_RAY_QUERY is absent");
}

CAccelerationStructure* CNullDriverCommon::ownRayStructure(const c8* call, IAccelerationStructure* structure, bool scene) const
{
	CAccelerationStructure* const own = static_cast<CAccelerationStructure*>(structure);
	if (own && own->Owner == getRayOwner() && own->isScene() == scene)
		return own;
	refuse(call, scene ? "not a scene of this driver" : "not a mesh of this driver");
	return 0;
}

bool CNullDriverCommon::resolveRayMesh(const c8* call, const core::array<SRayGeometry>& parts, std::vector<SRayTriangles>& out) const
{
	if (!parts.size())
		return refuse(call, "no part");
	out.resize(parts.size());
	u64 triangles = 0;
	for (u32 i = 0; i < parts.size(); ++i)
	{
		if (const c8* const reason = findTriangles(parts[i], out[i]))
			return refuse(call, reason);
		triangles += out[i].TriangleCount;
	}
	return (parts.size() <= MaxRayInstances && triangles <= MaxRayTriangles) || refuse(call, "too many parts or triangles");
}

bool CNullDriverCommon::resolveRayUpdate(const c8* call, const CAccelerationStructure& mesh, bool& rebuild, std::vector<SRayTriangles>& out) const
{
	if (!mesh.Parts.size())
		return refuse(call, "the mesh was made without allowUpdate");
	if (!resolveRayMesh(call, mesh.Parts, out))
		return false;
	for (u32 i = 0; i < out.size(); ++i)
	{
		const SRayTriangles& now = out[i];
		const SRayTriangles& then = mesh.Triangles[i];
		if (now.TriangleCount != then.TriangleCount || now.VertexCount != then.VertexCount || now.Format != then.Format ||
			!now.Indices != !then.Indices || now.Index32 != then.Index32)
			return refuse(call, "the mesh has other counts or formats than when it was made");
		// A refit with other indices is an error in both APIs.
		if (now.Indices != then.Indices || (now.Indices && now.Indices->getChangedID() != mesh.IndexStates[i]))
			rebuild = true;
	}
	return true;
}

bool CNullDriverCommon::resolveRaySceneSize(const c8* call, u32 maxInstances) const
{
	return (maxInstances && maxInstances <= MaxRayInstances) || refuse(call, "maxInstances is 0 or too large");
}

bool CNullDriverCommon::resolveRayInstances(const c8* call, CAccelerationStructure& scene, const SRayInstance* instances, u32 count) const
{
	if (count > scene.MaxInstances || (count && !instances))
		return refuse(call, "more instances than the scene was made for, or no array");
	u32 hitGroups = 0;
	for (u32 i = 0; i < count; ++i)
	{
		if (instances[i].Mesh && !ownRayStructure(call, instances[i].Mesh, false))
			return false;
		if (instances[i].Id > 0xffffff || instances[i].HitGroup > 0xffffff)
			return refuse(call, "an id or a hit group has more than 24 bits");
		if (instances[i].Mesh)
			hitGroups = core::max_(hitGroups, instances[i].HitGroup + 1);
	}
	scene.HitGroups = hitGroups;
	return true;
}

bool CNullDriverCommon::hasRayTracingPipeline(const c8* call) const
{
	return queryFeature(EVDF_RAY_TRACING_PIPELINE) || refuse(call, "EVDF_RAY_TRACING_PIPELINE is absent");
}

bool CNullDriverCommon::resolveRayTracing(const SRayTracingDesc& desc) const
{
	const c8* const call = "addRayTracingMaterial";
	if (!hasRayTracingPipeline(call))
		return false;
	if (!desc.RayGeneration.isUsed())
		return refuse(call, "the ray generation shader has to be there");
	const s32 most = getDriverAttributes().getAttributeAsInt("MaxRayRecursion");
	if (!desc.MaxRecursion || desc.MaxRecursion > (u32)most)
		return refuse(call, "MaxRecursion is 0 or above MaxRayRecursion");
	if (!desc.MaxPayloadSize || desc.MaxPayloadSize > MaxRayPayloadSize)
		return refuse(call, "MaxPayloadSize is 0 or too large");
	return desc.HitGroups.size() <= MaxRayHitGroups || refuse(call, "too many hit groups");
}

bool CNullDriverCommon::resolveRayDispatch(const core::vector3d<u32>& size) const
{
	const c8* const call = "dispatchRays";
	if (!hasRayTracingPipeline(call))
		return false;
	if (!size.X || !size.Y || !size.Z)
		return refuse(call, "the size is 0");
	const u32 most = 1u << 30;
	return (size.X <= most && size.Y <= most / size.X && size.Z <= most / size.X / size.Y) || refuse(call, "more than 2^30 rays");
}

bool CNullDriverCommon::areHitGroupsInside(u32 slots, u32 hitGroups) const
{
	for (u32 slot = 0; slot < EMCS_MAX_COMPUTE_SRV_SLOTS; ++slot)
		if ((slots & 1u << slot) && RayScenes[slot] && RayScenes[slot]->HitGroups > core::max_(hitGroups, 1u))
			return refuse("dispatchRays", "an instance has a HitGroup the material does not have");
	return true;
}

s32 CNullDriverCommon::addRayTracingMaterial(const SRayTracingDesc& desc)
{
	hasRayTracingPipeline("addRayTracingMaterial");
	return -1;
}

bool CNullDriverCommon::dispatchRays(const core::vector3d<u32>& size)
{
	return hasRayTracingPipeline("dispatchRays") && false;
}

IAccelerationStructure* CNullDriverCommon::createMeshAccelerationStructure(const core::array<SRayGeometry>& parts, bool allowUpdate)
{
	hasRayQuery("createMeshAccelerationStructure");
	return 0;
}

IAccelerationStructure* CNullDriverCommon::createSceneAccelerationStructure(u32 maxInstances)
{
	hasRayQuery("createSceneAccelerationStructure");
	return 0;
}

bool CNullDriverCommon::updateAccelerationStructure(IAccelerationStructure* mesh, bool rebuild)
{
	return hasRayQuery("updateAccelerationStructure") && false;
}

bool CNullDriverCommon::buildSceneAccelerationStructure(IAccelerationStructure* scene, const SRayInstance* instances, u32 count)
{
	return hasRayQuery("buildSceneAccelerationStructure") && false;
}

bool CNullDriverCommon::bindAccelerationStructure(u32 slot, IAccelerationStructure* scene)
{
	const c8* const call = "bindAccelerationStructure";
	if (!hasRayQuery(call))
		return false;
	if (slot >= EMCS_MAX_COMPUTE_SRV_SLOTS)
		return refuse(call, "slot out of range");
	if (scene && !ownRayStructure(call, scene, true))
		return false;
	if (scene)
		scene->grab();
	if (RayScenes[slot])
		RayScenes[slot]->drop();
	RayScenes[slot] = static_cast<CAccelerationStructure*>(scene);
	return true;
}

void CNullDriverCommon::unbindRayScenes()
{
	for (u32 slot = 0; slot < EMCS_MAX_COMPUTE_SRV_SLOTS; ++slot)
	{
		if (RayScenes[slot])
			RayScenes[slot]->drop();
		RayScenes[slot] = 0;
	}
}

} // end namespace video
} // end namespace irr
