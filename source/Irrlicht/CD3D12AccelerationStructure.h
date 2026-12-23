// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_D3D12_ACCELERATION_STRUCTURE_H_INCLUDED__
#define __C_D3D12_ACCELERATION_STRUCTURE_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include "CAccelerationStructure.h"
#include "CD3D12Helpers.h"
#include <wrl/client.h>
#include <memory>
#include <mutex>

namespace irr
{
	namespace video
	{
		class CD3D12Driver;

		//! A buffer with a structure, or scratch memory for builds. Goes through retireResource() with the last reference.
		struct SD3D12RayMemory
		{
			//! Null (logged) on failure.
			static std::shared_ptr<SD3D12RayMemory> create(CD3D12Driver& driver, UINT64 size, bool scratch);
			~SD3D12RayMemory();

			//! What a buffer of `size` bytes takes: D3D12 gives each one whole pages.
			static UINT64 pages(UINT64 size)
			{
				const UINT64 page = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
				return (size + page - 1) / page * page;
			}

			CD3D12Driver* Driver = nullptr;
			Microsoft::WRL::ComPtr<ID3D12Resource> Resource;
			UINT64 Size = 0; //!< in whole pages
			D3D12_GPU_VIRTUAL_ADDRESS getAddress() const { return Resource->GetGPUVirtualAddress(); }
		};

		//! Where the GPU writes how small a mesh can be made.
		struct SD3D12RaySizes
		{
			enum { SlotCount = 1024 };
			Microsoft::WRL::ComPtr<ID3D12Resource> Written, Readback;
			const UINT64* Mapped = nullptr;
			std::mutex Mutex;
			std::vector<u32> Free;
		};

		class CD3D12AccelerationStructure : public CAccelerationStructure, private IDeviceObject
		{
		public:
			CD3D12AccelerationStructure(CD3D12Driver& driver, const core::array<SRayGeometry>* parts, u32 maxInstances);
			virtual ~CD3D12AccelerationStructure();

			virtual E_DRIVER_TYPE getDriverType() const override { return Owner ? EDT_DIRECT3D12 : EDT_NULL; }
			virtual u64 getMemorySize() const override;

			typedef std::shared_ptr<SD3D12RayMemory> Memory;

			//! Several contexts may build scenes with a mesh while the immediate driver compacts it.
			Memory getMemory() const;
			void setMemory(const Memory& memory);

			//! For a scene: the meshes it was built with last.
			void setMeshes(std::vector<Memory>& meshes);

			Memory Scratch;				//!< Not of a mesh that is never updated.
			s32 SizeSlot = -1;			//!< Of a mesh still to be compacted.
			UINT64 SizeFence = 0;		//!< The upload fence value when the size is there.

		private:
			virtual void releaseDeviceObjects() override;

			CD3D12Driver& Driver;
			mutable std::mutex Mutex;
			Memory Structure;
			std::vector<Memory> Meshes;
			CLiveDeviceObjects::CLink Link;
		};
	}
}

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
#endif
