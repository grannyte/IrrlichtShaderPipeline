// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_ACCELERATION_STRUCTURE_H_INCLUDED__
#define __C_ACCELERATION_STRUCTURE_H_INCLUDED__

#include "IAccelerationStructure.h"
#include "IGPUProgrammingServices.h"
#include "IVertexBuffer.h"
#include "IIndexBuffer.h"
#include "IComputeBuffer.h"
#include "irrArray.h"
#include <atomic>
#include <string.h>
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

		//! The shaders of a ray tracing material, with every source and every function there once.
		struct SRayShaders
		{
			enum E_STAGE { ES_RAY_GENERATION, ES_MISS, ES_CLOSEST_HIT, ES_ANY_HIT };
			struct SShader
			{
				u32 Source;
				E_STAGE Stage;
				core::stringc EntryPoint;
			};
			//! Places in Shaders, -1 for none.
			struct SHitGroup
			{
				s32 ClosestHit, AnyHit;
				bool isUsed() const { return ClosestHit >= 0 || AnyHit >= 0; }
			};

			void set(const SRayTracingDesc& desc);
			//! How the stage is called in [shader("")].
			static const c8* getStageName(E_STAGE stage);

			std::vector<const c8*> Sources; //!< of the description, good for as long as that
			std::vector<SShader> Shaders;
			s32 RayGeneration = -1;
			std::vector<s32> Miss;
			std::vector<SHitGroup> HitGroups;
			u32 MaxPayloadSize = 0, MaxRecursion = 0;

		private:
			s32 add(const SShaderStage& stage, E_STAGE kind);
		};

		//! The shader tables of a material, one after the other: both APIs take records of 32 bytes and tables at 64.
		/** A record of zeros runs nothing. The tables for misses and hits have one even when the material has no such shader. */
		struct SRayTables
		{
			enum { RecordSize = 32, Alignment = 64 };
			explicit SRayTables(const SRayShaders& shaders);
			void setMiss(size_t index, const void* identifier) { set(MissStart + index * RecordSize, identifier); }
			void setHitGroup(size_t index, const void* identifier) { set(HitGroupStart + index * RecordSize, identifier); }
			void set(size_t offset, const void* identifier) { memcpy(&Data[offset], identifier, RecordSize); }

			u32 MissStart, MissSize, HitGroupStart, HitGroupSize; //!< that for the ray generation shader starts at 0
			std::vector<u8> Data;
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
			std::atomic<u32> HitGroups{ 0 };	//!< of a scene: the instances of its last build start in so many
		};
	}
}

#endif
