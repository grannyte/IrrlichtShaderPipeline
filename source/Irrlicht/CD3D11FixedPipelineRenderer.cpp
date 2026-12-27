// Copyright (C) 2002-2009 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#define _IRR_DONT_DO_MEMORY_DEBUGGING_HERE

#include "CD3D11FixedPipelineRenderer.h"
#include "CFixedFunction.h"
#include "IVideoDriver.h"
#include "IMaterialRendererServices.h"
#include "os.h"

namespace irr
{
namespace video
{

CD3D11FixedPipelineRenderer::CD3D11FixedPipelineRenderer(ID3D11Device* device, IVideoDriver* driver, CD3D11CallBridge* bridgeCalls,
	IMaterialRenderer* baseRenderer)
	: CD3D11MaterialRenderer(device, driver, bridgeCalls, NULL, baseRenderer)
{
#ifdef _DEBUG
	setDebugName("CD3D11FixedPipelineRenderer");
#endif
	CallBack = this;

	if (IMaterialRenderer* solidRend = Driver->getMaterialRenderer(EMT_SOLID))
	{
		const CD3D11FixedPipelineRenderer* r = static_cast<CD3D11FixedPipelineRenderer*>(solidRend);

		for (u32 i = 0; i <= EVT_TANGENTS; ++i)
		{
			Variants[i] = r->Variants[i];
			if (Variants[i].Vertex)
				Variants[i].Vertex->AddRef();
			if (Variants[i].Pixel)
				Variants[i].Pixel->AddRef();
			if (Variants[i].Code)
				Variants[i].Code->AddRef();
		}
		return;
	}

	const bool sm5 = driver->queryFeature(EVDF_VERTEX_SHADER_5_0);
	const c8* const code = getFixedFunctionHLSL(false);
	static const c8* const entryPoints[EVT_TANGENTS + 1][2] =
		{ { "VSMain", "PSMain" }, { "VSMain2TCoords", "PSMain" }, { "VSMainTangents", "PSMainTangents" } };
	for (u32 i = 0; i <= EVT_TANGENTS; ++i)
	{
		if (!init(code, entryPoints[i][0], sm5 ? EVST_VS_5_0 : EVST_VS_4_1, code, entryPoints[i][1], sm5 ? EPST_PS_5_0 : EPST_PS_4_1))
			return;

		Variants[i].Vertex = shaders[EST_VERTEX_SHADER];
		Variants[i].Pixel = shaders[EST_PIXEL_SHADER];
		Variants[i].Code = buffer;
		Variants[i].Constants = Constants;
		shaders[EST_VERTEX_SHADER] = NULL;
		shaders[EST_PIXEL_SHADER] = NULL;
		buffer = NULL;
	}
}

CD3D11FixedPipelineRenderer::~CD3D11FixedPipelineRenderer()
{
	if(CallBack == this)
		CallBack = NULL;

	for (SVariant& variant : Variants)
	{
		if (variant.Vertex)
			variant.Vertex->Release();
		if (variant.Pixel)
			variant.Pixel->Release();
		if (variant.Code)
			variant.Code->Release();
	}
}

const CD3D11FixedPipelineRenderer::SVariant* CD3D11FixedPipelineRenderer::getVariant(IVertexDescriptor* vtxtype) const
{
	// Any layout with the attributes that the shader reads, whatever their types: as on D3D12 and Vulkan.
	if (!vtxtype->getAttributeBySemantic(EVAS_POSITION) || !vtxtype->getAttributeBySemantic(EVAS_NORMAL) ||
		!vtxtype->getAttributeBySemantic(EVAS_COLOR) || !vtxtype->getAttributeBySemantic(EVAS_TEXCOORD0))
		return NULL;
	if (IsMap)
		return vtxtype->getAttributeBySemantic(EVAS_TANGENT) && vtxtype->getAttributeBySemantic(EVAS_BINORMAL) ?
			&Variants[EVT_TANGENTS] : NULL;
	return &Variants[vtxtype->getID() == EVT_2TCOORDS ? EVT_2TCOORDS : EVT_STANDARD];
}

ID3D10Blob* CD3D11FixedPipelineRenderer::getSignature(IVertexDescriptor* vtxtype) const
{
	const SVariant* const variant = getVariant(vtxtype);
	return variant ? variant->Code : NULL;
}

bool CD3D11FixedPipelineRenderer::OnRender(IMaterialRendererServices* service, IVertexDescriptor* vtxtype)
{
	const SVariant* const variant = getVariant(vtxtype);
	if (!variant)
	{
		os::Printer::log(IsMap ? "Error: Normal and parallax maps need a vertex type with tangents" :
			"Error: vertextype is not supported by FixedPipelineRenderer", ELL_ERROR);
		return false;
	}

	SShader* stages[EST_COUNT] = {};
	stages[EST_VERTEX_SHADER] = variant->Vertex;
	stages[EST_PIXEL_SHADER] = variant->Pixel;
	return render(service, vtxtype, stages, variant->Constants);
}

void CD3D11FixedPipelineRenderer::OnSetConstants( IMaterialRendererServices* service, s32 userData )
{
	// Read state from the caller, not the immediate driver captured at construction -- a deferred
	// recording context carries its own transforms/fog/lights. See ID3D11MaterialRendererServices.
	CD3D11Driver* const driver = static_cast<CD3D11Driver*>(service->getVideoDriver());
	const SMaterial& drawn = static_cast<ID3D11MaterialRendererServices*>(service)->getDrawnMaterial();

	// The compiler leaves out what a stage does not read, and it then has no such buffer.
	auto set = [service](const c8* name, const auto& values)
	{
		for (E_SHADER_TYPE stage : { EST_VERTEX_SHADER, EST_PIXEL_SHADER })
		{
			const s32 id = service->getShaderConstantBufferID(name, stage);
			if (id >= 0)
				service->setShaderConstantBuffer(id, &values, sizeof(values), stage);
		}
	};

	SColor fogColor;
	E_FOG_TYPE fogType;
	f32 fogStart, fogEnd, fogDensity;
	bool pixelFog, rangeFog;
	driver->getFog(fogColor, fogType, fogStart, fogEnd, fogDensity, pixelFog, rangeFog);

	SFixedFunctionObject object;
	fillFixedFunction(object, driver->getTransform(ETS_WORLD), &drawn, rangeFog);
	set("PerObject", object);

	SFixedFunctionFrame frame;
	fillFixedFunction(frame, driver->getTransform(ETS_VIEW), driver->getTransform(ETS_PROJECTION));
	set("PerFrame", frame);

	core::plane3df planes[3];
	bool enabled[3];
	for (u32 i = 0; i < 3; ++i)
		driver->getClipPlane(i, planes[i], enabled[i]);
	SFixedFunctionClip clip;
	fillFixedFunction(clip, planes, enabled);
	set("ClipPlanesCB", clip);

	SFixedFunctionLighting lighting;
	fillFixedFunction(lighting, drawn, *driver, driver->getAmbientLight());
	set("LightingCB", lighting);

	SFixedFunctionPixel pixel;
	fillFixedFunction(pixel, drawn, fogColor, fogType, fogStart, fogEnd, fogDensity);
	set("FogCB", pixel);
}

void CD3D11FixedPipelineRenderer::OnSetMaterial( const SMaterial& material )
{
	if (CallBack&& CallBack != this)
		CallBack->OnSetMaterial(material);
}

}
}

#endif
