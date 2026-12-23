// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_ACCELERATION_STRUCTURE_H_INCLUDED__
#define __C_ACCELERATION_STRUCTURE_H_INCLUDED__

#include "IAccelerationStructure.h"
#include "IVertexBuffer.h"
#include "IIndexBuffer.h"
#include "IComputeBuffer.h"
#include "irrArray.h"
#include <vector>

namespace irr
{
	namespace video
	{
		class CNullDriverCommon;

		//! The triangles of one SRayGeometry, checked.
		struct SRayTriangles
		{
			enum E_FORMAT { EF_FLOAT3, EF_HALF4, EF_SNORM4 };

			scene::IVertexBuffer* Vertices;		//!< 0 with Positions
			scene::IComputeBuffer* Positions;
			scene::IIndexBuffer* Indices;		//!< 0 without
			u32 Stream;							//!< of Vertices in the mesh buffer
			E_FORMAT Format;
			u32 Offset, Stride;					//!< of a position in its buffer
			u32 VertexCount;					//!< a multiple of 3 without indices
			u32 TriangleCount;
			bool Index32;
		};

		//! D3D12_RAYTRACING_INSTANCE_DESC and VkAccelerationStructureInstanceKHR, which are the same.
		struct SRayInstanceRecord
		{
			f32 Transform[3][4];
			u32 IdAndMask;
			u32 OffsetAndFlags;
			u64 Address;

			//! `address` 0 makes an instance that nothing hits.
			void set(const SRayInstance& instance, u64 address);
		};

		//! What the structures of D3D12 and Vulkan have in common.
		class CAccelerationStructure : public IAccelerationStructure
		{
		public:
			//! \param parts Kept for a mesh that can be updated, otherwise 0.
			CAccelerationStructure(const CNullDriverCommon* owner, const core::array<SRayGeometry>* parts, u32 maxInstances);
			virtual ~CAccelerationStructure();

			virtual bool isScene() const _IRR_OVERRIDE_ { return MaxInstances != 0; }

			//! Remembers what a mesh that can be updated was built from.
			void noteBuilt(const std::vector<SRayTriangles>& triangles, bool fullBuild);

			const CNullDriverCommon* Owner;		//!< 0 once the driver is gone
			const u32 MaxInstances;				//!< 0 for a mesh
			core::array<SRayGeometry> Parts;	//!< with a reference to each buffer, empty for one that can't be updated
			std::vector<SRayTriangles> Triangles;	//!< as last built
			std::vector<u32> IndexStates;		//!< the ChangedID of the indices at the last full build
		};
	}
}

#endif
