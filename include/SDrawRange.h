// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __S_DRAW_RANGE_H_INCLUDED__
#define __S_DRAW_RANGE_H_INCLUDED__

#include "irrTypes.h"

namespace irr
{
namespace scene
{
	class IComputeBuffer;
}
namespace video
{

//! The part of a mesh buffer that IVideoDriver::drawMeshBufferRange() draws.
/** SV_VertexID and SV_InstanceID leave the first values out on every driver: SV_VertexID is the index as the
index buffer has it, or counts from 0 without one, and SV_InstanceID counts from 0. GLSL's gl_VertexIndex and
gl_InstanceIndex include them. A shader that has to know which draw it belongs to reads a per-instance vertex
buffer with the records 0, 1, 2...: FirstInstance picks the record. */
struct SDrawRange
{
	//! Indices to draw, or vertices without an index buffer. 0: all from FirstElement on.
	u32 ElementCount = 0;

	//! In indices or vertices, not in bytes.
	u32 FirstElement = 0;

	//! Added to every index. Has to be 0 without an index buffer.
	s32 BaseVertex = 0;

	//! 0: what the per-instance buffers hold from FirstInstance on, 1 when there are none.
	u32 InstanceCount = 0;

	//! First record of the per-instance buffers.
	u32 FirstInstance = 0;
};

//! Draws whose arguments the GPU reads from a buffer, see IVideoDriver::drawMeshBufferIndirect().
struct SIndirectDraw
{
	//! Needs EHBF_DRAW_INDIRECT_ARGS.
	/** One record per draw. With an index buffer: index count, instance count, first index, base vertex (signed),
	first instance. Without: vertex count, instance count, first vertex, first instance. For
	IVideoDriver::dispatchMeshIndirect(): the group counts in x, y and z. All 32 bit. */
	scene::IComputeBuffer* Arguments = 0;

	//! In bytes, a multiple of 4.
	u32 ArgumentOffset = 0;

	//! Bytes from one record to the next, a multiple of 4. 0: tightly packed.
	u32 ArgumentStride = 0;

	//! The number of draws, or with Count its upper limit.
	u32 MaxDrawCount = 1;

	//! Holds the number of draws as a u32, needs EHBF_DRAW_INDIRECT_ARGS. 0: MaxDrawCount draws. EVDF_INDIRECT_COUNT.
	scene::IComputeBuffer* Count = 0;

	//! In bytes, a multiple of 4.
	u32 CountOffset = 0;

	//! Replaces the per-instance buffers of the mesh buffer, needs EHBF_VERTEX_ADDITIONAL_BIND. 0: they are used.
	/** Has to be 0 for dispatchMeshIndirect(). */
	scene::IComputeBuffer* InstanceBuffer = 0;

	//! Bytes per record of InstanceBuffer. Has to be the size the vertex descriptor gives.
	u32 InstanceStride = 0;
};

//! See IVideoDriver::getStreamOutputResult().
struct SStreamOutputResult
{
	u64 PrimitivesWritten = 0;

	//! What the shader has put out. More than PrimitivesWritten when a buffer was too small.
	u64 PrimitivesNeeded = 0;
};

} // end namespace video
} // end namespace irr

#endif
