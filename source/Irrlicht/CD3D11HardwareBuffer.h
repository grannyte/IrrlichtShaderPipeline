
#ifndef __C_DIRECTX11_HARDWARE_BUFFER_H_INCLUDED__
#define __C_DIRECTX11_HARDWARE_BUFFER_H_INCLUDED__

#include "IrrCompileConfig.h"

#ifdef _IRR_WINDOWS_

#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_
#include "IIndexBuffer.h"
#include "IVertexBuffer.h"
#include "IHardwareBuffer.h"

#include "CD3D11CallBridge.h"

namespace irr
{
namespace video
{

class CD3D11Driver;

class CD3D11HardwareBuffer : public IHardwareBuffer
{
	// Implementation of public methods
public:
	CD3D11HardwareBuffer(CD3D11Driver* driver, E_HARDWARE_BUFFER_TYPE type, scene::E_HARDWARE_MAPPING mapping,
		u32 size, u32 flags, u32 stride, const void* initialData = 0);
	CD3D11HardwareBuffer(irr::scene::IIndexBuffer* indexBuffer, CD3D11Driver* driver);
	CD3D11HardwareBuffer(scene::IVertexBuffer* vertexBuffer, CD3D11Driver* driver);
	CD3D11HardwareBuffer(scene::IComputeBuffer* computeBuffer, CD3D11Driver* driver);


	~CD3D11HardwareBuffer();

	bool update(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data) _IRR_OVERRIDE_;

	//! Partial UpdateSubresource on a DEFAULT-usage buffer; any other shape re-uploads whole.
	bool updateRange(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data) _IRR_OVERRIDE_;

	//! Lock function.
	void* lock(bool readOnly = false) override;

	//! Unlock function. Must be called after a lock() to the buffer.
	void unlock();

	//! Copy data from system memory
	void copyFromMemory(const void* sysData, u32 offset, u32 length);

	//! Context copyFromMemory uploads on: the driver about to draw, not the one that created the buffer.
	void setUploadDriver(CD3D11Driver* driver) { UploadDriver = driver; }

	//! Copy data from another buffer
	void copyFromBuffer(const std::shared_ptr<IHardwareBuffer>& buffer, u32 srcOffset, u32 descOffset, u32 length);

	//! return unordered access view
	ID3D11UnorderedAccessView* getUnorderedAccessView() const;

	//! return shader resource view
	ID3D11ShaderResourceView* getShaderResourceView() const;

	//! Whether the views are those of a Buffer<T>/RWBuffer<T>, see IComputeBuffer::setElementFormat().
	bool isTyped() const { return ElementSize != 0; }

	//! return DX 11 buffer
	ID3D11Buffer* getBuffer() const;

	//! Queue a copy into the staging buffer of slot; no wait. See IVideoDriver::beginComputeReadback.
	bool beginAsyncReadback(u32 slot);

	//! Map slot's staging copy; wait=false returns false while the GPU still owns it.
	bool tryAsyncReadback(u32 slot, void* dst, u32 bytes, bool wait);

	enum { ASYNC_READBACK_SLOTS = 4 };

private:
	bool createInternalBuffer(const void* initialData);

	//! A compute buffer is writable by the GPU, which D3D11 has for default usage only.
	scene::E_HARDWARE_MAPPING usableMapping(scene::E_HARDWARE_MAPPING mapping) const;

	//! Stride a staging copy of this buffer must be created with; 0 unless the source is structured.
	u32 stagingStride() const;

	ID3D11Device* Device;
	ID3D11DeviceContext* Context;
	ID3D11Buffer* Buffer;
	ID3D11UnorderedAccessView* UAView;
	ID3D11ShaderResourceView* SRView;

	CD3D11Driver* Driver;
	CD3D11Driver* UploadDriver = nullptr;
	std::shared_ptr<CD3D11HardwareBuffer> TempStagingBuffer;   // kept across locks; freed on resize
	std::shared_ptr<CD3D11HardwareBuffer> AsyncStaging[ASYNC_READBACK_SLOTS];   // recreated when Size changes
	bool StagingLocked = false;
	D3D11_MAP LastMapDirection;
	irr::scene::IBuffer* LinkedBuffer;
	DXGI_FORMAT ElementFormat = DXGI_FORMAT_UNKNOWN;
	u32 ElementSize = 0;
};

}
}

#endif
#endif
#endif