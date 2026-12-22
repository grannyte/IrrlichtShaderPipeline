#ifndef __C_DIRECTX11_VERTEX_DESCRIPTOR_H_INCLUDED__
#define __C_DIRECTX11_VERTEX_DESCRIPTOR_H_INCLUDED__

#include "IrrCompileConfig.h"

#ifdef _IRR_WINDOWS_

#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#include "CVertexDescriptor.h"

#include <dxgiformat.h>
#include <wtypes.h>

struct ID3D11InputLayout;
struct ID3D11Device;
struct D3D11_INPUT_ELEMENT_DESC;
struct D3D11_SO_DECLARATION_ENTRY;

namespace irr
{
	namespace video
	{
		class CD3D11VertexDescriptor : public CVertexDescriptor
		{
		public:
			CD3D11VertexDescriptor(ID3D11Device* device, const core::stringc& name, u32 id, u32 layerCount);
			virtual ~CD3D11VertexDescriptor();

			virtual bool addAttribute(const core::stringc& name, u32 elementCount, E_VERTEX_ATTRIBUTE_SEMANTIC semantic, E_VERTEX_ATTRIBUTE_TYPE type, u32 bufferID);

			virtual bool removeAttribute(u32 id);

			virtual void removeAllAttribute();

			virtual void setInstanceDataStepRate(E_INSTANCE_DATA_STEP_RATE rate, u32 bufferID, u32 IRate) _IRR_OVERRIDE_;

			virtual void setOutputStream(u32 bufferID, u32 stream) _IRR_OVERRIDE_;

			//! Tells apart the input layouts made before and after a change of the step rates.
			size_t getStepRateHash() const { return StepRateHash; }

			virtual core::array<D3D11_INPUT_ELEMENT_DESC>& getInputLayoutDescription();
			virtual core::array<D3D11_SO_DECLARATION_ENTRY>& getOutputLayoutDescription();

			virtual	void clear();

			void rebuild();
			void rebuildOutput();

		protected:
			//! Parse semantic
			const c8* getSemanticName(E_VERTEX_ATTRIBUTE_SEMANTIC semantic) const;
			const c8* getSemanticNameOut(E_VERTEX_ATTRIBUTE_SEMANTIC semantic) const;

			DXGI_FORMAT getFormat(E_VERTEX_ATTRIBUTE_TYPE type, u32 count) const;

			ID3D11Device* Device;

			core::array<D3D11_INPUT_ELEMENT_DESC> InputLayoutDesc;

			core::array<D3D11_SO_DECLARATION_ENTRY> OutputLayoutDesc;

			u32 SemanticIndex[EVAS_COUNT];

			size_t StepRateHash = 0;
		};
	}
}
#endif
#endif
#endif