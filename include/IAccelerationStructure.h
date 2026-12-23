// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __I_ACCELERATION_STRUCTURE_H_INCLUDED__
#define __I_ACCELERATION_STRUCTURE_H_INCLUDED__

#include "IReferenceCounted.h"
#include "EDriverTypes.h"
#include "matrix4.h"

namespace irr
{
	namespace scene
	{
		class IMeshBuffer;
		class IComputeBuffer;
	}

	namespace video
	{
		//! What rays are traced against: the triangles of a mesh, or a scene of such meshes. EVDF_RAY_QUERY.
		/** Made by IVideoDriver::createMeshAccelerationStructure() and createSceneAccelerationStructure(), dropped by
		the caller. The GPU may still use one that is dropped, the driver sees to that. A scene keeps the meshes it was
		built with, a deferred context and a slot of bindAccelerationStructure() what they use. */
		class IAccelerationStructure : public virtual IReferenceCounted
		{
		public:
			//! The driver that made it, EDT_NULL once that driver is gone.
			virtual E_DRIVER_TYPE getDriverType() const = 0;

			//! Whether it is a scene, else it is a mesh.
			virtual bool isScene() const = 0;

			//! Bytes of video memory it takes now, with what the driver keeps to build it again.
			/** Goes down when the driver compacts a mesh, see IVideoDriver::createMeshAccelerationStructure(). */
			virtual u64 getMemorySize() const = 0;
		};

		//! A part of a mesh for rays: CommittedGeometryIndex(), CandidateGeometryIndex() or GeometryIndex() in the shader.
		struct SRayGeometry
		{
			//! EPT_TRIANGLES, with an index buffer or without.
			/** The attribute with EVAS_POSITION is read from the vertices: three or four EVAT_FLOAT, or four EVAT_HALF or
			EVAT_SHORT_NORM. A fourth element is ignored. The transformation of the mesh buffer is not applied. A vertex
			buffer of type scene::EBT_STREAM, filled by stream output, will do too. */
			const scene::IMeshBuffer* MeshBuffer = 0;

			//! Optional: read the positions from here, as a compute shader wrote them, and not from the vertices.
			/** Three f32 at the start of each element, whose stride is a multiple of 4. Element i is that of vertex i. */
			scene::IComputeBuffer* Positions = 0;

			SRayGeometry() {}
			SRayGeometry(const scene::IMeshBuffer* meshBuffer, scene::IComputeBuffer* positions = 0)
				: MeshBuffer(meshBuffer), Positions(positions) {}
		};

		//! A mesh placed in a scene, InstanceIndex() is its place in the array.
		struct SRayInstance
		{
			//! Of createMeshAccelerationStructure(). 0 leaves the place empty.
			IAccelerationStructure* Mesh = 0;

			//! From the mesh to the world, like ETS_WORLD. Any affine transformation, mirrored too.
			/** One without an inverse, like a scale of 0, leaves the place empty. */
			core::matrix4 Transform;

			//! InstanceID() in the shader, 24 bits.
			u32 Id = 0;

			//! A ray only sees it when this and the InstanceInclusionMask of the ray have a bit in common.
			u8 Mask = 0xff;

			//! Hits count without asking the shader.
			/** false: each triangle hit comes back from RayQuery::Proceed() as a CANDIDATE_NON_OPAQUE_TRIANGLE for the
			shader to commit, for an alpha test. In a ray tracing material it runs SRayHitGroup::AnyHit. */
			bool Opaque = true;

			//! Rays with RAY_FLAG_CULL_BACK_FACING_TRIANGLES or RAY_FLAG_CULL_FRONT_FACING_TRIANGLES cull triangles of it.
			/** What is front is the same as for SMaterial::BackfaceCulling, whatever the transformation does. */
			bool BackfaceCulling = true;

			//! Where the hit groups of this instance start in SRayTracingDesc::HitGroups, 24 bits. Ray queries ignore it.
			/** TraceRay() runs the group HitGroup + RayContributionToHitGroupIndex +
			MultiplierForGeometryContributionToHitGroupIndex * GeometryIndex(). */
			u32 HitGroup = 0;
		};

	} // end namespace video
} // end namespace irr

#endif
