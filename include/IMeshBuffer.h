// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __I_MESH_BUFFER_H_INCLUDED__
#define __I_MESH_BUFFER_H_INCLUDED__

#include "IReferenceCounted.h"
#include "SMaterial.h"
#include "aabbox3d.h"
#include "S3DVertex.h"
#include "IVertexDescriptor.h"
#include "CVertexBuffer.h"
#include "CIndexBuffer.h"
#include "EHardwareBufferFlags.h"
#include "EPrimitiveTypes.h"

namespace irr
{
	namespace scene
	{
		//! Struct for holding a mesh with a single material.
		/** A part of an IMesh which has the same material on each face of that
		group. Logical groups of an IMesh need not be put into separate mesh
		buffers, but can be. Separately animated parts of the mesh must be put
		into separate mesh buffers.
		Some mesh buffer implementations have limitations on the number of
		vertices the buffer can hold. In that case, logical grouping can help.
		Moreover, the number of vertices should be optimized for the GPU upload,
		which often depends on the type of gfx card. Typial figures are
		1000-10000 vertices per buffer.
		SMeshBuffer is a simple implementation of a MeshBuffer, which supports
		up to 65535 vertices.

		Since meshbuffers are used for drawing, and hence will be exposed
		to the driver, chances are high that they are grab()'ed from somewhere.
		It's therefore required to dynamically allocate meshbuffers which are
		passed to a video driver and only drop the buffer once it's not used in
		the current code block anymore.
		*/
		class IMeshBuffer : public virtual IReferenceCounted
		{
		public:
			IMeshBuffer(video::IVertexDescriptor* vertexDescriptor) : VertexDescriptor(vertexDescriptor), VertexBufferCompatible(true),
				IndexBuffer(0), PrimitiveType(EPT_TRIANGLES), BoundingBoxNeedsRecalculated(true)
			{
			}

			virtual ~IMeshBuffer() {}

			virtual video::IVertexDescriptor* getVertexDescriptor() const = 0;

			virtual bool setVertexDescriptor(video::IVertexDescriptor* vertexDescriptor) = 0;

			virtual bool addVertexBuffer(IVertexBuffer* vertexBuffer) = 0;

			virtual IVertexBuffer* getVertexBuffer(u32 id = 0) const = 0;

			virtual u32 getVertexBufferCount() const = 0;

			virtual void removeVertexBuffer(u32 id) = 0;

			virtual bool setVertexBuffer(IVertexBuffer* vertexBuffer, u32 id = 0) = 0;

			//! Inform if stored vertex buffers have the same vertex descriptors.
			bool isVertexBufferCompatible() const
			{
				return VertexBufferCompatible;
			}

			virtual IIndexBuffer* getIndexBuffer() const = 0;

			virtual bool setIndexBuffer(IIndexBuffer* indexBuffer) = 0;

			//! Get primitive count.
			u32 getPrimitiveCount() const
			{
				return getPrimitiveCount(PrimitiveType, IndexBuffer ? IndexBuffer->getIndexCount() : 0);
			}

			//! Number of primitives `count` indices (or vertices, without an index buffer) describe.
			static u32 getPrimitiveCount(E_PRIMITIVE_TYPE type, u32 count)
			{
				switch (type)
				{
				case EPT_POINTS:
				case EPT_POINT_SPRITES:
				case EPT_LINE_LOOP:
					return count;
				case EPT_LINE_STRIP:
					return count > 1 ? count - 1 : 0;
				case EPT_LINES:
					return count / 2;
				case EPT_TRIANGLE_STRIP:
				case EPT_TRIANGLE_FAN:
					return count > 2 ? count - 2 : 0;
				case EPT_TRIANGLES:
					return count / 3;
				case EPT_LINES_ADJACENCY:
					return count / 4;
				case EPT_LINE_STRIP_ADJACENCY:
					return count > 3 ? count - 3 : 0;
				case EPT_TRIANGLES_ADJACENCY:
					return count / 6;
				case EPT_TRIANGLE_STRIP_ADJACENCY:
					return count > 5 ? (count - 4) / 2 : 0;
				default:
					return getPatchControlPoints(type) ? count / getPatchControlPoints(type) : 0;
				}
			}

			//! Get primitive type.
			E_PRIMITIVE_TYPE getPrimitiveType() const
			{
				return PrimitiveType;
			}

			//! Set primitive type.
			void setPrimitiveType(E_PRIMITIVE_TYPE primitiveType)
			{
				PrimitiveType = primitiveType;
			}

			//! Get the material of this meshbuffer
			/** \return Material of this buffer. */
			virtual video::SMaterial& getMaterial() = 0;

			//! Get the material of this meshbuffer
			/** \return Material of this buffer. */
			virtual const video::SMaterial& getMaterial() const = 0;

			//! Get the axis aligned bounding box of this meshbuffer.
			/** \return Axis aligned bounding box of this buffer. */
			virtual const core::aabbox3df& getBoundingBox() const = 0;

			//! Get the axis aligned bounding box of this meshbuffer.
			/** \return Axis aligned bounding box of this buffer. */
			virtual core::aabbox3df& getBoundingBox() = 0;

			//! Call this after changing the positions of any vertex.
			virtual void boundingBoxNeedsRecalculated() = 0;

			//! Recalculates the bounding box. Should be called if the mesh changed.
			virtual void recalculateBoundingBox() = 0;

			virtual void append(IVertexBuffer* vertexBuffer, u32 vertexBufferID, IIndexBuffer* indexBuffer) = 0;

			//! Append the meshbuffer to the current buffer
			/** Only works for compatible vertex types
			\param meshBuffer Buffer to append to this one. */
			virtual void append(IMeshBuffer* meshBuffer) = 0;

			//! get the current hardware mapping hint
			virtual E_HARDWARE_MAPPING getHardwareMappingHint_Vertex(u32 id = 0) const = 0;

			//! get the current hardware mapping hint
			virtual E_HARDWARE_MAPPING getHardwareMappingHint_Index() const = 0;

			//! set the hardware mapping hint, for driver
			virtual void setHardwareMappingHint(E_HARDWARE_MAPPING pMappingHint, E_BUFFER_TYPE type = EBT_VERTEX_AND_INDEX, u32 id = 0) = 0;

			//! flags the meshbuffer as changed, reloads hardware buffers
			virtual void setDirty(E_BUFFER_TYPE type = EBT_VERTEX_AND_INDEX, u32 id = 0) = 0;

			//! Get the currently used ID for identification of changes.
			/** This shouldn't be used for anything outside the VideoDriver. */
			virtual u32 getChangedID_Vertex(u32 id = 0) const = 0;

			//! Get the currently used ID for identification of changes.
			/** This shouldn't be used for anything outside the VideoDriver. */
			virtual u32 getChangedID_Index() const = 0;

			virtual core::matrix4& getTransformation() = 0;

		protected:
			//! Vertex descriptor.
			video::IVertexDescriptor* VertexDescriptor;

			// Inform if mesh buffers store compatible vertex buffers and vertex descriptor.
			bool VertexBufferCompatible;

			//! Vertex buffer array.
			core::array<scene::IVertexBuffer*> VertexBuffer;

			//! Index buffer.
			scene::IIndexBuffer* IndexBuffer;

			// Primitive type.
			E_PRIMITIVE_TYPE PrimitiveType;

			//! Material.
			video::SMaterial Material;

			// Inform if bounding box need recalculation.
			bool BoundingBoxNeedsRecalculated;

			//! Bounding box.
			core::aabbox3d<f32> BoundingBox;

			// Transformation.
			core::matrix4 Transformation;
		};
	} // end namespace scene
} // end namespace irr

#endif
