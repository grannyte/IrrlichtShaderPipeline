#pragma once


#include "IReferenceCounted.h"
#include "irrArray.h"
#include "IBuffer.h"
#include "IHardwareBuffer.h"
#include "SColor.h"

namespace irr
{
	namespace scene
	{

		class IComputeBuffer : public IBuffer
		{
		public: 
			IComputeBuffer() : IBuffer(E_BUFFER_TYPE::EBT_COMPUTE)
			{

			}

			virtual ~IComputeBuffer() override {
			
			}

			virtual void* getBufferPointer() const = 0;

			virtual u32 getStructureCount() const = 0;

			virtual u32 getStructureStride() const = 0;

			virtual u32 getBufferSize() const = 0;

			//! E_HARDWARE_BUFFER_FLAGS the hardware buffer is created with. Must be set before
			//! the first bind/dispatch - the views are built once, on creation.
			virtual u32 getBufferFlags() const
			{
				return BufferFlags;
			}

			virtual void setBufferFlags(u32 flags)
			{
				BufferFlags = flags;
			}

			//! What one element of a Buffer<T> or RWBuffer<T> looks like in memory. EVDF_TYPED_BUFFERS.
			/** The hardware converts to and from T, so that a Buffer<float4> reads ECF_A8R8G8B8 data as four
			values from 0 to 1. The size of T of this buffer does not matter, only its bytes do.
			To be set before the first use, like the flags. The buffer is then no StructuredBuffer any more
			and has no append counter.

			Usable are the uncompressed color formats without sRGB encoding, except ECF_A1R5G5B5,
			ECF_R5G6B5, ECF_R8G8B8, ECF_B32G32R32F and ECF_R9G9B9E5. The integer ones are for Buffer<uint4>,
			Buffer<int4> and the like. All are stored from the lowest bit up in the order red, green, blue,
			alpha. That includes ECF_A8R8G8B8, as in a render target and unlike an SColor. Which formats a
			shader can write, or read back through an RWBuffer<T>, depends on the device.
			ECF_UNKNOWN, the default, makes no typed buffer. Vulkan can still use it as one, in the format
			that the shader declares; Direct3D can not. */
			void setElementFormat(video::ECOLOR_FORMAT format)
			{
				ElementFormat = format;
			}

			video::ECOLOR_FORMAT getElementFormat() const
			{
				return ElementFormat;
			}

			//! Mark elements [first, first + count) changed; the next bind uploads only them.
			void setDirtyRange(u32 first, u32 count)
			{
				if (HardwareBuffer)
					HardwareBuffer->requestUpdateRange(first * getStructureStride(), count * getStructureStride());
				++ChangedID;
			}

		protected:
			u32 BufferFlags = 0;
			video::ECOLOR_FORMAT ElementFormat = video::ECF_UNKNOWN;
		};
	}
}
