#include "CNullDriverCommon.h"
#include "CCommandBufferDriver.h"
#include "os.h"
#include <algorithm>
#include <mutex>
irr::video::IVideoDriver* irr::video::CNullDriverCommon::createDeferredContext()
{
	return new CCommandBufferDriver(this);
}

void irr::video::CNullDriverCommon::executeDeferredContext(IDeferredContext* context)
{
	if (context) context->execute(this);
}

namespace irr
{
namespace video
{

bool CNullDriverCommon::refuse(const c8* call, const c8* reason) const
{
	static std::mutex logging; // loader threads create things
	std::lock_guard<std::mutex> lock(logging);
	if (std::find(LoggedRefusals.begin(), LoggedRefusals.end(), reason) == LoggedRefusals.end())
	{
		LoggedRefusals.push_back(reason);
		os::Printer::log(call, reason, ELL_WARNING);
	}
	return false;
}

bool CNullDriverCommon::setSamplePositions(const core::vector2df* positions, u32 count)
{
	const c8* const call = "setSamplePositions";
	if (!count)
	{
		SamplePositions = SSamplePositions();
		return true;
	}
	if (!SamplePositionCounts)
		return refuse(call, "EVDF_SAMPLE_POSITIONS is absent");
	if (count < 2 || (count & (count - 1)) || !(SamplePositionCounts & count))
		return refuse(call, "the device has no such positions for this number of samples");
	SSamplePositions wanted;
	wanted.Count = count;
	for (u32 i = 0; i < count; ++i)
	{
		const s32 x = positions ? core::round32(positions[i].X * 16.f) : 8, y = positions ? core::round32(positions[i].Y * 16.f) : 8;
		if (x < -8 || x > 7 || y < -8 || y > 7)
			return refuse(call, "a position is missing or not within -0.5 to 0.4375");
		wanted.At[i][0] = (s8)x;
		wanted.At[i][1] = (s8)y;
	}
	SamplePositions = wanted;
	return true;
}

SSamplePositions CNullDriverCommon::pickSamplePositions(u32 samples, SSamplePositions* ofDepth, bool clearDepth) const
{
	const SSamplePositions picked = SamplePositions.Count == samples ? SamplePositions : SSamplePositions();
	if (ofDepth && clearDepth)
		*ofDepth = picked;
	if (!ofDepth || *ofDepth == picked)
		return picked;
	refuse("setSamplePositions", "a target keeps the positions of its depth buffer until that is cleared");
	return *ofDepth;
}

bool CNullDriverCommon::resolveDrawRange(const scene::IMeshBuffer* mb, SDrawRange& range)
{
	const c8* const call = "drawMeshBufferRange";
	if (!queryFeature(EVDF_DRAW_RANGE))
		return refuse(call, "EVDF_DRAW_RANGE is absent");
	if (!mb || !mb->getVertexDescriptor() || !mb->getVertexBufferCount())
		return refuse(call, "no vertices");

	u32 vertices = ~0u;
	u64 instances = ~0ull;
	for (u32 i = 0; i < mb->getVertexBufferCount(); ++i)
	{
		const scene::IVertexBuffer* const buffer = mb->getVertexBuffer(i);
		const u32 count = buffer ? buffer->getVertexCount() : 0;
		if (!count)
			return refuse(call, "a vertex buffer is empty");
		if (mb->getVertexDescriptor()->getInstanceDataStepRate(i) != EIDSR_PER_INSTANCE)
			vertices = core::min_(vertices, count);
		else if (range.FirstInstance >= count)
			return refuse(call, "FirstInstance is past the end of a per-instance buffer");
		else
			instances = core::min_(instances, u64(count - range.FirstInstance) * mb->getVertexDescriptor()->getInstancesPerRecord(i));
	}

	const bool indexed = isIndexed(mb);
	if (!indexed && range.BaseVertex)
		return refuse(call, "BaseVertex needs an index buffer");
	if (indexed && range.BaseVertex > 0 && (u32)range.BaseVertex >= vertices)
		return refuse(call, "BaseVertex is past the end of the vertices");
	const u32 elements = indexed ? mb->getIndexBuffer()->getIndexCount() : vertices;
	if (range.FirstElement >= elements || range.ElementCount > elements - range.FirstElement)
		return refuse(call, "the range is past the end of the indices or vertices");
	if (range.InstanceCount > instances)
		return refuse(call, "InstanceCount is past the end of a per-instance buffer");

	if (!range.ElementCount)
		range.ElementCount = elements - range.FirstElement;
	if (!range.InstanceCount)
		range.InstanceCount = instances == ~0ull ? 1 : (u32)core::min_(instances, u64(~0u));
	return true;
}

bool CNullDriverCommon::resolveIndirectDraw(const scene::IMeshBuffer* mb, SIndirectDraw& draw)
{
	const c8* const call = "drawMeshBufferIndirect";
	if (!queryFeature(EVDF_MULTI_DRAW_INDIRECT))
		return refuse(call, "EVDF_MULTI_DRAW_INDIRECT is absent");
	if (!mb || !mb->getVertexDescriptor())
		return refuse(call, "no mesh buffer or no vertex descriptor");
	if (!resolveIndirectArguments(call, (isIndexed(mb) ? 5 : 4) * sizeof(u32), draw))
		return false;
	if (draw.InstanceBuffer && (!draw.InstanceStride || !(draw.InstanceBuffer->getBufferFlags() & EHBF_VERTEX_ADDITIONAL_BIND)))
		return refuse(call, "the instance buffer needs EHBF_VERTEX_ADDITIONAL_BIND and a stride");
	for (u32 i = 0; draw.InstanceBuffer && i < mb->getVertexBufferCount(); ++i)
		if (mb->getVertexDescriptor()->getInstanceDataStepRate(i) == EIDSR_PER_INSTANCE && mb->getVertexDescriptor()->getVertexSize(i) != draw.InstanceStride)
			return refuse(call, "InstanceStride is not the size the vertex descriptor gives");
	return true;
}

bool CNullDriverCommon::resolveIndirectArguments(const c8* call, u32 size, SIndirectDraw& draw)
{
	if (draw.Count && !queryFeature(EVDF_INDIRECT_COUNT))
		return refuse(call, "a count buffer needs EVDF_INDIRECT_COUNT");
	if (!draw.Arguments || !draw.MaxDrawCount)
		return refuse(call, "no arguments or no draws");

	if (!draw.ArgumentStride)
		draw.ArgumentStride = size;
	if (draw.ArgumentStride < size || draw.ArgumentStride % 4 || draw.ArgumentOffset % 4 || draw.CountOffset % 4)
		return refuse(call, "a stride or an offset is too small or no multiple of 4");
	if (!(draw.Arguments->getBufferFlags() & EHBF_DRAW_INDIRECT_ARGS) ||
		(draw.Count && !(draw.Count->getBufferFlags() & EHBF_DRAW_INDIRECT_ARGS)))
		return refuse(call, "the argument and count buffers need EHBF_DRAW_INDIRECT_ARGS");
	const auto bytes = [](const scene::IComputeBuffer* buffer) { return u64(buffer->getStructureCount()) * buffer->getStructureStride(); };
	if (draw.ArgumentOffset + u64(draw.MaxDrawCount - 1) * draw.ArgumentStride + size > bytes(draw.Arguments) ||
		(draw.Count && u64(draw.CountOffset) + sizeof(u32) > bytes(draw.Count)))
		return refuse(call, "the arguments or the count are past the end of their buffer");
	return true;
}

bool CNullDriverCommon::hasMeshShader(const c8* call) const
{
	return queryFeature(EVDF_MESH_SHADER) || refuse(call, "EVDF_MESH_SHADER is absent");
}

bool CNullDriverCommon::isRightMaterial(bool meshMaterial, bool meshDraw) const
{
	if (meshMaterial == meshDraw)
		return true;
	return meshDraw ? refuse("dispatchMesh", "the material is not one of addMeshShaderMaterial()") :
		refuse("draw", "a material of addMeshShaderMaterial() needs dispatchMesh()");
}

bool CNullDriverCommon::resolveMeshDispatch(const core::vector3d<u32>& groupCount)
{
	const c8* const call = "dispatchMesh";
	if (!hasMeshShader(call))
		return false;
	// What D3D12 allows, and the least a Vulkan device may offer.
	const u32 side = 65535, all = 1u << 22;
	if (groupCount.X > side || groupCount.Y > side || groupCount.Z > side ||
		(groupCount.Z && u64(groupCount.X) * groupCount.Y > all / groupCount.Z))
		return refuse(call, "more than 65535 groups in one direction or 4194304 in all");
	return true;
}

bool CNullDriverCommon::resolveIndirectMeshDispatch(SIndirectDraw& draw)
{
	const c8* const call = "dispatchMeshIndirect";
	if (!hasMeshShader(call))
		return false;
	if (draw.InstanceBuffer)
		return refuse(call, "a mesh shader has no instance buffer");
	return resolveIndirectArguments(call, 3 * sizeof(u32), draw);
}

s32 CNullDriverCommon::addMeshShaderMaterial(const SMeshShaderDesc& desc)
{
	hasMeshShader("addMeshShaderMaterial");
	return -1;
}

bool CNullDriverCommon::dispatchMesh(const core::vector3d<u32>& groupCount)
{
	return hasMeshShader("dispatchMesh") && false;
}

bool CNullDriverCommon::dispatchMeshIndirect(const SIndirectDraw& draw)
{
	return hasMeshShader("dispatchMeshIndirect") && false;
}

bool CNullDriverCommon::resolveStreamOutput(const core::array<scene::IVertexBuffer*>& buffers)
{
	const c8* const call = "setStreamOutputBuffers";
	if (!queryFeature(EVDF_STREAM_OUTPUT_BUFFERS))
		return refuse(call, "EVDF_STREAM_OUTPUT_BUFFERS is absent");
	if (buffers.size() > 4)
		return refuse(call, "more than 4 buffers");
	for (u32 i = 0; i < buffers.size(); ++i)
	{
		if (!buffers[i] || buffers[i]->getBufferType() != scene::EBT_STREAM || !buffers[i]->getVertexCount())
			return refuse(call, "every buffer has to be an EBT_STREAM one with room for vertices");
		for (u32 j = 0; j < i; ++j)
			if (buffers[j] == buffers[i])
				return refuse(call, "the same buffer twice");
	}
	return true;
}

// Text and pointer in common, so that it is logged once.
static const c8* const NoFences = "it needs EVDF_FENCES, and the driver itself rather than a deferred context";

u64 CNullDriverCommon::insertFence()
{
	refuse("insertFence", NoFences);
	return 0;
}

bool CNullDriverCommon::isTicketDone(u64 ticket)
{
	return ticket == 0 || refuse("isTicketDone", NoFences);
}

bool CNullDriverCommon::waitForTicket(u64 ticket)
{
	return ticket == 0 || refuse("waitForTicket", NoFences);
}

bool CNullDriverCommon::beginQueue(E_GPU_QUEUE)
{
	return refuse("beginQueue", NoFences);
}

u64 CNullDriverCommon::endQueue()
{
	refuse("endQueue", NoFences);
	return 0;
}

u32 CNullDriverCommon::getBindlessIndex(ITexture*)
{
	refuse("getBindlessIndex", "it needs EVDF_BINDLESS");
	return ~0u;
}

u32 CNullDriverCommon::getBindlessIndex(scene::IComputeBuffer*)
{
	refuse("getBindlessIndex", "it needs EVDF_BINDLESS");
	return ~0u;
}

bool CNullDriverCommon::canBeBindless(const ITexture* texture) const
{
	if (!texture)
		return refuse("getBindlessIndex", "no texture");
	if (texture->getNumMultiSamples())
		return refuse("getBindlessIndex", "there is no array for textures whose samples are read one by one");
	if (texture->getTextureType() == ETT_CUBE_ARRAY)
		return refuse("getBindlessIndex", "there is no array for cube arrays");
	if (IImage::isIntegerFormat(texture->getColorFormat()))
		return refuse("getBindlessIndex", "there is no array for integer formats");
	return true;
}

bool CNullDriverCommon::openQueue(bool open)
{
	if (QueueOpen == open)
		return open ? refuse("beginQueue", "a queue is open already") : refuse("endQueue", "no queue is open");
	QueueOpen = open;
	return true;
}

} // end namespace video
} // end namespace irr

