// Vulkan driver parity check: exercises the IVideoDriver entry points the Vulkan backend shares
// with the D3D11/D3D12 drivers and prints one PASS/FAIL line per check. See README.md.
//
//   vulkanParity.exe [mediaDir] [shaderDir] [vulkan|d3d11|d3d12]
//
// The third argument runs the same checks on another driver, minus the compute section (its
// shaders are pre-compiled SPIR-V), so the texture/.dds behaviour can be compared across the three.
#include <irrlicht.h>
#include <ComputeBuffer.h>
#include <CMeshBuffer.h>
#include <IDeferredContext.h> // source/Irrlicht, see the README's compile line
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <thread>

using namespace irr;

static int failures = 0;
static void check(bool ok, const char* what)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok)
		++failures;
}

static bool near(u32 value, u32 low, u32 high) { return value >= low && value <= high; }

//! PARITY_SKIP=name1,name2 in the environment disables a feature check by name, to bisect a
//! driver crash the debug layers turn into a process exit.
static bool skipped(const char* name)
{
	const char* list = getenv("PARITY_SKIP");
	return list && strstr(list, name) != 0;
}

// ---- HLSL for the render-state checks. Plain clip-space pass-through, no matrices, so the same
// source serves D3D11 (FXC), D3D12 (FXC) and Vulkan (DXC). Colours are grey where a vertex colour
// is involved: the drivers disagree on the byte order of S3DVertex::Color and grey sidesteps it.

// Writes the vertex colour to two targets at once, for the per-target MRT blend check.
static const char* kMrtHlsl =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
	"struct PSOut { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
	"PSOut psMain(VSOut i) { PSOut o; o.a = i.col; o.b = i.col; return o; }\n";

// Stream output: the geometry stage shifts every vertex right by 0.5 and recolours it; nothing is
// rasterized, the primitives land in the bound stream-output buffer (POSITION float3, COLOR float4).
static const char* kStreamOutHlsl =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct GSIn { float3 pos : POSITION; float4 col : COLOR0; };\n"
	"GSIn vsMain(VSIn i) { GSIn o; o.pos = i.pos; o.col = i.col; return o; }\n"
	"struct SOVert { float3 pos : POSITION; float4 col : COLOR0; };\n"
	"[maxvertexcount(3)]\n"
	"void gsMain(triangle GSIn input[3], inout TriangleStream<SOVert> stream)\n"
	"{\n"
	"  for (int k = 0; k < 3; ++k) { SOVert v; v.pos = input[k].pos + float3(0.5, 0.0, 0.0);\n"
	"    v.col = float4(0.2, 0.9, 0.3, 1.0); stream.Append(v); }\n"
	"}\n"
	"float4 psMain(SOVert i) : SV_Target { return i.col; }\n";

// Draws what stream output captured: the same POSITION/COLOR layout back in as a vertex stream.
static const char* kStreamDrawHlsl =
	"struct VSIn { float3 pos : POSITION; float4 col : COLOR0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";

// Dual-source blending: the pixel shader's second output is the blend factor. On Vulkan the
// second output has to be declared as index 1 of location 0; FXC never sees the attribute.
static const char* kDualSourceHlsl =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); return o; }\n"
	"struct PSOut {\n"
	"#ifdef IRR_VULKAN\n"
	"  [[vk::location(0), vk::index(0)]] float4 c0 : SV_Target0;\n"
	"  [[vk::location(0), vk::index(1)]] float4 c1 : SV_Target1;\n"
	"#else\n"
	"  float4 c0 : SV_Target0; float4 c1 : SV_Target1;\n"
	"#endif\n"
	"};\n"
	"PSOut psMain(VSOut i) { PSOut o; o.c0 = float4(0.8, 0.8, 0.8, 1.0); o.c1 = float4(0.25, 0.5, 1.0, 1.0); return o; }\n";

// Multiple viewports: a pass-through geometry stage sends every triangle to viewport 1.
static const char* kViewportHlsl =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct GSIn { float4 pos : SV_Position; };\n"
	"GSIn vsMain(VSIn i) { GSIn o; o.pos = float4(i.pos, 1.0); return o; }\n"
	"struct GSOut { float4 pos : SV_Position; uint vp : SV_ViewportArrayIndex; };\n"
	"[maxvertexcount(3)]\n"
	"void gsMain(triangle GSIn input[3], inout TriangleStream<GSOut> stream)\n"
	"{\n"
	"  for (int k = 0; k < 3; ++k) { GSOut o; o.pos = input[k].pos; o.vp = 1; stream.Append(o); }\n"
	"}\n"
	"float4 psMain(GSOut i) : SV_Target { return float4(0.6, 0.6, 0.6, 1.0); }\n";

// Pixel-stage UAVs: the pixel shader writes a colour into a UAV texture at u1 and counts its
// invocations in a structured buffer at u2 (u0 is the render target's slot on D3D11). On Vulkan
// the storage image needs its format declared; FXC never sees the attribute.
static const char* kPixelUavHlsl =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); return o; }\n"
	"#ifdef IRR_VULKAN\n"
	"[[vk::image_format(\"rgba32f\")]]\n"
	"#endif\n"
	"RWTexture2D<float4> uavTex : register(u1);\n"
	"RWStructuredBuffer<uint> counter : register(u2);\n"
	"float4 psMain(VSOut i) : SV_Target\n"
	"{\n"
	"  uavTex[uint2(i.pos.xy)] = float4(0.4, 0.6, 0.8, 1.0);\n"
	"  InterlockedAdd(counter[0], 1u);\n"
	"  return float4(0.5, 0.5, 0.5, 1.0);\n"
	"}\n";

// HDR output: the left half shows the sRGB colour (200, 100, 50) at paper white, the right half a
// highlight four times brighter than paper white, encoded for the swapchain that was obtained.
// Compiled after a "#define OUTPUT_SPACE <E_SWAPCHAIN_COLOR_SPACE>" and "#define PAPER_WHITE <nits>".
static const char* kHdrOutputHlsl =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.uv = i.uv; return o; }\n"
	"float3 linearToSRGB(float3 c)\n"
	"{ c = saturate(c); return lerp(c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055, step(0.0031308, c)); }\n"
	"float3 nitsToPQ(float3 nits)\n"
	"{ float3 y = pow(saturate(nits / 10000.0), 0.1593017578125);\n"
	"  return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375); }\n"
	"static const float3x3 Rec709ToRec2020 = { 0.627404, 0.329283, 0.043313,\n"
	"  0.069097, 0.919540, 0.011362, 0.016391, 0.088013, 0.895595 };\n"
	"float4 psMain(VSOut i) : SV_Target\n"
	"{\n"
	"  float3 c = i.uv.x < 0.5 ? float3(0.577580, 0.127438, 0.031896) : float3(4.0, 4.0, 4.0);\n"
	"#if OUTPUT_SPACE == 2\n"
	"  return float4(c * PAPER_WHITE / 80.0, 1.0);\n"
	"#elif OUTPUT_SPACE == 3\n"
	"  return float4(nitsToPQ(mul(Rec709ToRec2020, c) * PAPER_WHITE), 1.0);\n"
	"#elif OUTPUT_SPACE == 1\n"
	"  return float4(c, 1.0);\n"
	"#else\n"
	"  return float4(linearToSRGB(c), 1.0);\n"
	"#endif\n"
	"}\n";

//! A 64x64 render target drawn 1:1 into the frame at a 32x32 tile of the state grid, and the
//! texel of it the tile's centre shows. Tiles are 32 px, ten per row, three rows from (300,150).
struct STile
{
	video::ITexture* Rt;
	core::rect<s32> Src;
};
static core::position2d<s32> tileOrigin(u32 index)
{
	return core::position2d<s32>(300 + (s32)(index % 10) * 32, 150 + (s32)(index / 10) * 32);
}

//! Sorted channels, so a check can ignore a driver's red/blue swap on clears and vertex colours.
static void sortedRGB(const video::SColor& c, u32 out[3])
{
	out[0] = c.getRed(); out[1] = c.getGreen(); out[2] = c.getBlue();
	for (u32 i = 0; i < 2; ++i)
		for (u32 j = 0; j < 2 - i; ++j)
			if (out[j] > out[j + 1]) { const u32 t = out[j]; out[j] = out[j + 1]; out[j + 1] = t; }
}

//! The vertex layout stream output writes and the draw-back material reads.
struct SStreamVertex
{
	f32 Pos[3];
	f32 Color[4];
	// core::array<T> instantiates a search that compares elements.
	bool operator==(const SStreamVertex& o) const { return memcmp(this, &o, sizeof(*this)) == 0; }
	bool operator!=(const SStreamVertex& o) const { return !(*this == o); }
};

//! A clip-space rectangle as an indexed S3DVertex mesh (indices so no driver mistakes it for a
//! DrawAuto source), covering x0..x1 by y0..y1 at z = 0.5. UVs span 0..1, or hold one constant
//! (u, v) when constUV is set, so a whole quad samples one spot of a texture.
static scene::CMeshBuffer<video::S3DVertex>* makeRect(video::IVertexDescriptor* standard,
	f32 x0, f32 y0, f32 x1, f32 y1, video::SColor color, bool constUV = false, f32 cu = 0.f, f32 cv = 0.f)
{
	scene::CMeshBuffer<video::S3DVertex>* mb = new scene::CMeshBuffer<video::S3DVertex>(standard);
	scene::IVertexBuffer* vb = mb->getVertexBuffer(0);
	const video::S3DVertex v[4] =
	{
		video::S3DVertex(x0, y0, 0.5f, 0, 0, 1, color, constUV ? cu : 0, constUV ? cv : 1),
		video::S3DVertex(x0, y1, 0.5f, 0, 0, 1, color, constUV ? cu : 0, constUV ? cv : 0),
		video::S3DVertex(x1, y1, 0.5f, 0, 0, 1, color, constUV ? cu : 1, constUV ? cv : 0),
		video::S3DVertex(x1, y0, 0.5f, 0, 0, 1, color, constUV ? cu : 1, constUV ? cv : 1),
	};
	for (u32 i = 0; i < 4; ++i)
		vb->addVertex(&v[i]);
	const u16 indices[6] = { 0, 1, 2, 0, 2, 3 };
	for (u32 i = 0; i < 6; ++i)
		mb->getIndexBuffer()->addIndex(indices[i]);
	mb->setDirty();
	return mb;
}

//! Unlit, no depth, no culling: the state every one of these checks wants.
static video::SMaterial flatMaterial(video::E_MATERIAL_TYPE type)
{
	video::SMaterial m;
	m.MaterialType = type;
	m.Lighting = false;
	m.ZBuffer = video::ECFN_DISABLED;
	m.ZWriteEnable = false;
	m.BackfaceCulling = false;
	m.FrontfaceCulling = false;
	return m;
}

//! Three frames of kHdrOutputHlsl, encoded for the swapchain's colour space: the SDR screenshot has
//! to show the same colours whatever that space is.
static void checkEncodedFrames(IrrlichtDevice* device, s32 space, const char* label)
{
	video::IVideoDriver* driver = device->getVideoDriver();
	video::SDisplayColorInfo display;
	driver->getDisplayColorInfo(display);
	char defines[128];
	snprintf(defines, sizeof(defines), "#define OUTPUT_SPACE %d\n#define PAPER_WHITE %.3f\n", (int)space, display.SdrWhiteLuminance);
	const core::stringc shader = core::stringc(defines) + kHdrOutputHlsl;
	const s32 material = driver->getGPUProgrammingServices()->addHighLevelShaderMaterial(shader.c_str(), "vsMain", video::EVST_VS_4_0,
		shader.c_str(), "psMain", video::EPST_PS_4_0, 0, "main", video::EGST_GS_4_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	check(material >= 0, "addHighLevelShaderMaterial(output encoding)");

	scene::CMeshBuffer<video::S3DVertex>* quad = makeRect(driver->getVertexDescriptor(0), -1, -1, 1, 1, video::SColor(255, 255, 255, 255));
	bool framesOk = true;
	for (u32 i = 0; i < 3 && device->run(); ++i)
	{
		framesOk = driver->beginScene(true, true, video::SColor(255, 0, 0, 0)) && framesOk;
		driver->setMaterial(flatMaterial((video::E_MATERIAL_TYPE)material));
		driver->drawMeshBuffer(quad);
		framesOk = driver->endScene() && framesOk;
	}
	quad->drop();
	check(framesOk, "three frames in the swapchain's colour space");

	video::IImage* shot = driver->createScreenShot();
	check(shot != 0, "createScreenShot in the swapchain's colour space");
	if (!shot)
		return;
	const core::dimension2d<u32> size = shot->getDimension();
	const video::SColor paper = shot->getPixel(size.Width / 4, size.Height / 2);
	const video::SColor bright = shot->getPixel(size.Width * 3 / 4, size.Height / 2);
	printf("%s, space %d, %ux%u: (200 100 50) reads back (%u %u %u), highlight (%u %u %u)\n", label, (int)space, size.Width, size.Height,
		paper.getRed(), paper.getGreen(), paper.getBlue(), bright.getRed(), bright.getGreen(), bright.getBlue());
	check(near(paper.getRed(), 198, 202) && near(paper.getGreen(), 98, 102) && near(paper.getBlue(), 47, 53),
		"a paper white colour survives the output encoding");
	check(bright.getRed() == 255 && bright.getGreen() == 255 && bright.getBlue() == 255, "a highlight clips to white in the SDR screenshot");
	shot->drop();
}

//! What createScreenShot(), setVsync() and SIrrlichtCreationParameters::AntiAlias promise about the
//! default target, on a device of its own.
static void checkDefaultTarget(const SIrrlichtCreationParameters& base)
{
	printf("---- default target ----\n");
	SIrrlichtCreationParameters params = base;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.AntiAlias = 4;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "createDeviceEx with AntiAlias = 4");
	if (!device)
		return;
	video::IVideoDriver* driver = device->getVideoDriver();

	// One colour per frame: a screenshot is the last finished frame, however many came before it.
	const video::SColor colors[6] = { video::SColor(255, 250, 10, 10), video::SColor(255, 10, 250, 10), video::SColor(255, 10, 10, 250),
		video::SColor(255, 250, 250, 10), video::SColor(255, 10, 250, 250), video::SColor(255, 250, 10, 250) };
	auto shows = [&](const video::SColor& want, video::ECOLOR_FORMAT format)
	{
		video::IImage* shot = driver->createScreenShot(format);
		if (!shot)
			return false;
		const video::SColor c = shot->getPixel(40, 40);
		const bool ok = shot->getColorFormat() == format && abs((s32)c.getRed() - (s32)want.getRed()) < 10 &&
			abs((s32)c.getGreen() - (s32)want.getGreen()) < 10 && abs((s32)c.getBlue() - (s32)want.getBlue()) < 10;
		if (!ok)
			printf("INFO: wanted (%u %u %u), got (%u %u %u)\n", want.getRed(), want.getGreen(), want.getBlue(), c.getRed(), c.getGreen(), c.getBlue());
		shot->drop();
		return ok;
	};
	auto frame = [&](const video::SColor& color)
	{
		device->run();
		const bool begun = driver->beginScene(true, true, color);
		return driver->endScene() && begun;
	};
	bool lastFrame = true;
	for (u32 i = 0; i < 6; ++i)
		lastFrame = frame(colors[i]) && shows(colors[i], video::ECF_A8R8G8B8) && lastFrame;
	check(lastFrame, "a screenshot after each of six frames shows that frame");
	frame(colors[0]); frame(colors[1]); frame(colors[2]);
	check(shows(colors[2], video::ECF_A8R8G8B8), "a screenshot after three more frames shows the last");
	driver->beginScene(true, true, colors[3]);
	check(shows(colors[2], video::ECF_A8R8G8B8), "a screenshot inside a scene shows the frame before it");
	driver->endScene();
	check(shows(colors[3], video::ECF_R5G6B5), "createScreenShot(ECF_R5G6B5)");

	// Back and forth, between two scenes and inside one.
	bool vsyncOk = true;
	for (u32 i = 0; i < 4; ++i)
	{
		const bool wanted = i % 2 == 0;
		if (i >= 2)
			driver->beginScene(true, true, colors[i]);
		vsyncOk = driver->setVsync(wanted) && driver->getVsync() == wanted && vsyncOk;
		if (i >= 2)
			vsyncOk = driver->endScene() && vsyncOk;
		vsyncOk = frame(colors[i]) && frame(colors[i + 1]) && shows(colors[i + 1], video::ECF_A8R8G8B8) && vsyncOk;
	}
	check(vsyncOk, "setVsync() between scenes and inside one");

	// A slanted edge, black on white: only a multisampled target has greys along it. The pass is
	// interrupted by a render target, so the samples have to survive that.
	io::IAttributes& attributes = const_cast<io::IAttributes&>(driver->getDriverAttributes());
	const s32 samples = attributes.getAttributeAsInt("AntiAlias");
	scene::CMeshBuffer<video::S3DVertex>* slanted = new scene::CMeshBuffer<video::S3DVertex>(driver->getVertexDescriptor(0));
	const video::S3DVertex v[3] = { video::S3DVertex(-1.f, -1.f, 0.5f, 0, 0, 1, video::SColor(255, 255, 255, 255), 0, 0),
		video::S3DVertex(-1.f, 1.f, 0.5f, 0, 0, 1, video::SColor(255, 255, 255, 255), 0, 0),
		video::S3DVertex(1.f, 0.83f, 0.5f, 0, 0, 1, video::SColor(255, 255, 255, 255), 0, 0) };
	for (u16 i = 0; i < 3; ++i)
	{
		slanted->getVertexBuffer(0)->addVertex(&v[i]);
		slanted->getIndexBuffer()->addIndex(i);
	}
	slanted->setDirty();
	video::ITexture* other = driver->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "default_target_other", video::ECF_A8R8G8B8);
	driver->setTransform(video::ETS_WORLD, core::IdentityMatrix);
	driver->setTransform(video::ETS_VIEW, core::IdentityMatrix);
	driver->setTransform(video::ETS_PROJECTION, core::IdentityMatrix);
	video::SMaterial material = flatMaterial(video::EMT_SOLID);
	for (u32 i = 0; i < 2; ++i)
	{
		driver->beginScene(true, true, video::SColor(255, 0, 0, 0));
		driver->setMaterial(material);
		driver->drawMeshBuffer(slanted);
		driver->setRenderTarget(other, true, true, video::SColor(255, 90, 90, 90));
		driver->setRenderTarget((video::ITexture*)0, false, false);
		driver->endScene();
	}
	slanted->drop();
	u32 greys = 0, white = 0;
	if (video::IImage* shot = driver->createScreenShot())
	{
		for (u32 y = 0; y < shot->getDimension().Height; ++y)
			for (u32 x = 0; x < shot->getDimension().Width; ++x)
			{
				const u32 g = shot->getPixel(x, y).getGreen();
				greys += g > 10 && g < 245;
				white += g >= 245;
			}
		shot->drop();
	}
	printf("INFO: AntiAlias attribute %d, %u grey edge pixels, %u white ones\n", samples, greys, white);
	check(white > 1000, "the slanted triangle reaches the default target");
	check(samples == 4 && greys > 40, "AntiAlias = 4 smooths the edges of the default target");

	// Combined depth and stencil through lock(): the depth in the low 24 bits, the stencil above.
	video::ITexture* color = driver->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "depth_lock_color", video::ECF_A8R8G8B8);
	video::ITexture* depth = driver->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "depth_lock_depth", video::ECF_D24S8);
	if (color && depth)
	{
		scene::CMeshBuffer<video::S3DVertex>* half = makeRect(driver->getVertexDescriptor(0), -1, -1, 0, 1, video::SColor(255, 255, 255, 255));
		material.ZBuffer = video::ECFN_ALWAYS;
		material.ZWriteEnable = true;
		driver->beginScene(true, true, video::SColor(255, 0, 0, 0));
		driver->setRenderTarget(color, true, true, video::SColor(255, 0, 0, 0), depth);
		driver->setMaterial(material);
		driver->drawMeshBuffer(half);
		driver->setRenderTarget((video::ITexture*)0, false, false);
		driver->endScene();
		half->drop();
		const u32* texels = static_cast<const u32*>(depth->lock(video::ETLM_READ_ONLY));
		if (texels)
		{
			const u32* row = texels + 16 * depth->getPitch() / 4;
			printf("INFO: D24S8 texels %08x (drawn at 0.5) %08x (cleared)\n", row[4], row[28]);
			check(row[4] >> 24 == 0 && abs((s32)(row[4] & 0xffffff) - 0x800000) < 4 && row[28] == 0, "lock() of a D24S8 texture reads depth and stencil");
			depth->unlock();
		}
		else
			check(driver->getDriverType() != video::EDT_VULKAN, "lock() of a D24S8 texture");
		if (driver->getDriverType() == video::EDT_VULKAN)
		{
			const u32 written[4] = { 0x00000000, 0xff000001, 0x5a800000, 0x01ffffff };
			if (u32* target = static_cast<u32*>(depth->lock(video::ETLM_WRITE_ONLY)))
			{
				for (u32 i = 0; i < depth->getPitch() / 4 * 32; ++i)
					target[i] = written[i % 4];
				depth->unlock();
			}
			const u32* back = static_cast<const u32*>(depth->lock(video::ETLM_READ_ONLY));
			check(back && !memcmp(back + 16 * depth->getPitch() / 4, written, sizeof(written)),
				"a D24S8 texture reads back what lock() wrote");
			if (back)
				depth->unlock();
		}
	}

	// The same texture rewritten many times inside one scene: each draw sees its own version.
	video::ITexture* rewritten = driver->addTexture(core::dimension2d<u32>(16, 16), "rewritten", video::ECF_A8R8G8B8);
	for (u32 pass = 0; pass < 3 && rewritten; ++pass)
	{
		driver->beginScene(true, true, video::SColor(255, 0, 0, 0));
		for (u32 i = 0; i < 6; ++i)
		{
			if (u32* texels = static_cast<u32*>(rewritten->lock(video::ETLM_WRITE_ONLY)))
			{
				for (u32 t = 0; t < rewritten->getPitch() / 4 * 16; ++t)
					texels[t] = 0xff000000u | ((40 * i + pass) << 16) | (40 * i + pass);
				rewritten->unlock();
			}
			driver->draw2DImage(rewritten, core::position2d<s32>(i * 16, 0), core::rect<s32>(0, 0, 16, 16));
		}
		driver->endScene();
	}
	if (video::IImage* shot = driver->createScreenShot())
	{
		bool versions = true;
		for (u32 i = 0; i < 6; ++i)
		{
			const video::SColor c = shot->getPixel(i * 16 + 8, 8);
			versions = abs((s32)c.getRed() - (s32)(40 * i + 2)) < 3 && c.getGreen() < 3 && versions;
		}
		check(versions, "a texture rewritten between draws shows a version per draw");
		shot->drop();
	}
	device->drop();
}

int main(int argc, char** argv)
{
	// Unbuffered, so the log survives a crash when stdout is redirected to a file.
	setvbuf(stdout, NULL, _IONBF, 0);

	const char* mediaDir = (argc > 1) ? argv[1] : "../../media/";
	const char* shaderDir = (argc > 2) ? argv[2] : "./"; // also where the .dds test files sit
	const char* driverName = (argc > 3) ? argv[3] : "vulkan";

	SIrrlichtCreationParameters params;
	params.DriverType = video::EDT_VULKAN;
	if (!strcmp(driverName, "d3d11"))
		params.DriverType = video::EDT_DIRECT3D11;
	else if (!strcmp(driverName, "d3d12"))
		params.DriverType = video::EDT_DIRECT3D12;
	const bool vulkan = (params.DriverType == video::EDT_VULKAN);
	params.WindowSize = core::dimension2d<u32>(640, 480);
	params.Bits = 32;
	params.Stencilbuffer = true;
	params.Vsync = false;
	params.LoggingLevel = ELL_INFORMATION;
	// The D3D11 deferred context needs a device created without D3D11_CREATE_DEVICE_SINGLETHREADED.
	params.DriverMultithreaded = true;
	// PARITY_SM6=1: ask D3D12 and Vulkan to compile the user shaders as Shader Model 6 through DXC
	// (dxcompiler.dll + dxil.dll beside the exe), so the whole material matrix runs through DXIL.
	const bool wantSm6 = getenv("PARITY_SM6") != 0;
	params.PreferShaderModel6 = wantSm6;

	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "createDeviceEx(EDT_VULKAN)");
	if (!device)
		return 1;

	video::IVideoDriver* driver = device->getVideoDriver();
	std::shared_ptr<scene::ISceneManager> smgr = device->getSceneManager();
	io::IFileSystem* fs = device->getFileSystem();

	printf("driver: %ls\n", driver->getName());
	printf("vendor: %s\n", driver->getVendorInfo().c_str());
	printf("INFO: features shaderModel6=%d (requested %d)\n", (int)driver->queryFeature(video::EVDF_SHADER_MODEL_6), (int)wantSm6);
	if (wantSm6 && params.DriverType == video::EDT_DIRECT3D12)
		check(driver->queryFeature(video::EVDF_SHADER_MODEL_6), "PreferShaderModel6 took on D3D12 (DXC beside the exe)");

	check(driver->queryFeature(video::EVDF_RENDER_TO_TARGET), "queryFeature(EVDF_RENDER_TO_TARGET)");
	check(driver->queryFeature(video::EVDF_STENCIL_BUFFER), "queryFeature(EVDF_STENCIL_BUFFER)");
	check(driver->queryFeature(video::EVDF_OCCLUSION_QUERY), "queryFeature(EVDF_OCCLUSION_QUERY)");
	check(driver->queryFeature(video::EVDF_MIP_MAP), "queryFeature(EVDF_MIP_MAP)");
	check(driver->queryFeature(video::EVDF_COMPUTING_SHADER_5_0), "queryFeature(EVDF_COMPUTING_SHADER_5_0)");
	driver->disableFeature(video::EVDF_MIP_MAP, true);
	check(!driver->queryFeature(video::EVDF_MIP_MAP), "disableFeature(EVDF_MIP_MAP) honoured");
	driver->disableFeature(video::EVDF_MIP_MAP, false);

	// A texture from disk, for the cube map and the materials.
	io::path texturePath;
	const char* candidates[] = { "wall.bmp", "wall.jpg", "irrlichtlogo2.png", "stones.jpg", "earth.jpg", "detailmap3.jpg" };
	for (u32 i = 0; i < sizeof(candidates) / sizeof(candidates[0]) && texturePath.size() == 0; ++i)
	{
		io::path p = mediaDir;
		p += candidates[i];
		if (fs->existFile(p))
			texturePath = p;
	}
	video::ITexture* wall = texturePath.size() ? driver->getTexture(texturePath) : 0;
	check(wall != 0, "getTexture(media)");

	// Cube map built from six slices (the same file six times is enough to exercise the path).
	video::ITexture* cube = 0;
	if (wall)
	{
		core::array<io::path> faces;
		for (u32 i = 0; i < 6; ++i)
			faces.push_back(texturePath);
		cube = driver->getTexture(faces, video::ETT_CUBE);
		check(cube != 0 && cube->getTextureType() == video::ETT_CUBE, "getTexture(6 files, ETT_CUBE)");
	}

	// Block-compressed .dds files: the loader hands the raw file to the driver, which has to read
	// the mip chain and the cube faces out of it. Three tiny generated files sit next to the test.
	io::path ddsDir = (argc > 2) ? argv[2] : "./";
	video::ITexture* ddsMips = driver->getTexture(ddsDir + "dxt1_mips.dds");
	check(ddsMips != 0 && ddsMips->getColorFormat() == video::ECF_DXT1, "getTexture(dxt1_mips.dds) is DXT1");
	check(ddsMips != 0 && ddsMips->hasMipMaps(), "dxt1_mips.dds keeps its mip chain");
	video::ITexture* ddsFlat = driver->getTexture(ddsDir + "dxt5_flat.dds");
	check(ddsFlat != 0 && ddsFlat->getColorFormat() == video::ECF_DXT5 && !ddsFlat->hasMipMaps(), "getTexture(dxt5_flat.dds) is DXT5 without mips");
	video::ITexture* ddsCube = driver->getTexture(ddsDir + "cube_dxt1.dds");
	check(ddsCube != 0 && ddsCube->getTextureType() == video::ETT_CUBE && ddsCube->hasMipMaps(), "getTexture(cube_dxt1.dds) is a cube map with mips");

	// The formats the loader rewrite added (files generated by makeDds.cpp): BC4/BC5 through the
	// legacy FourCC and a DX10 header, sRGB BC1, DXT2 kept apart from DXT3, the legacy uncompressed
	// layouts (native, swizzled, luminance), an uncompressed cube map, a DXT1 volume, and a FourCC
	// nobody supports, which has to be refused rather than crash.
	video::ITexture* bc4 = driver->getTexture(ddsDir + "bc4_ati1.dds");
	check(bc4 != 0 && bc4->getColorFormat() == video::ECF_BC4_U, "getTexture(bc4_ati1.dds) is BC4 (ATI1 FourCC)");
	video::ITexture* bc5 = driver->getTexture(ddsDir + "bc5_dx10.dds");
	check(bc5 != 0 && bc5->getColorFormat() == video::ECF_BC5_U && bc5->hasMipMaps(), "getTexture(bc5_dx10.dds) is BC5 with mips (DX10 header)");
	video::ITexture* bc1Srgb = driver->getTexture(ddsDir + "bc1_srgb_dx10.dds");
	check(bc1Srgb != 0 && bc1Srgb->getColorFormat() == video::ECF_DXT1_SRGB, "getTexture(bc1_srgb_dx10.dds) is DXT1 sRGB");
	video::ITexture* dxt2 = driver->getTexture(ddsDir + "dxt2_premul.dds");
	check(dxt2 != 0 && dxt2->getColorFormat() == video::ECF_DXT2, "getTexture(dxt2_premul.dds) keeps ECF_DXT2");
	video::ITexture* argb = driver->getTexture(ddsDir + "argb_legacy.dds");
	check(argb != 0 && argb->getColorFormat() == video::ECF_A8R8G8B8, "getTexture(argb_legacy.dds) is A8R8G8B8 pixels");
	if (argb)
	{
		const u32* texels = static_cast<const u32*>(argb->lock(video::ETLM_READ_ONLY));
		check(texels != 0 && (texels[0] & 0x00ffffff) == 0x0000ff00, "argb_legacy.dds is lockable and green");
		if (texels)
			argb->unlock();
	}
	video::ITexture* abgr = driver->getTexture(ddsDir + "abgr_legacy.dds");
	check(abgr != 0 && abgr->getColorFormat() == video::ECF_A8R8G8B8, "getTexture(abgr_legacy.dds) decoded to A8R8G8B8");
	video::ITexture* l8 = driver->getTexture(ddsDir + "l8_legacy.dds");
	check(l8 != 0 && l8->getColorFormat() == video::ECF_A8R8G8B8, "getTexture(l8_legacy.dds) luminance expanded to A8R8G8B8");
	video::ITexture* cubeLegacy = driver->getTexture(ddsDir + "cube_abgr_legacy.dds");
	check(cubeLegacy != 0 && cubeLegacy->getTextureType() == video::ETT_CUBE && cubeLegacy->getColorFormat() == video::ECF_A8R8G8B8,
		"getTexture(cube_abgr_legacy.dds) is an A8R8G8B8 cube map (repacked)");
	video::ITexture* volume = driver->getTexture(ddsDir + "volume_dxt1.dds");
	check(volume != 0 && volume->getTextureType() == video::ETT_3D && volume->getColorFormat() == video::ECF_DXT1, "getTexture(volume_dxt1.dds) is a DXT1 volume");
	check(driver->getTexture(ddsDir + "bad_fourcc.dds") == 0, "getTexture(bad_fourcc.dds) refused without crashing");

	// Render targets: plain, array (for setRenderTargetSlice) and a copy destination.
	video::ITexture* rt = driver->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "rt", video::ECF_A8R8G8B8);
	check(rt != 0, "addRenderTargetTexture");
	video::ITexture* rtArray = driver->addRenderTargetTexture(core::dimension2d<u32>(128, 128), "rtArray",
		video::ECF_A8R8G8B8, 1, 0, 4);
	check(rtArray != 0 && rtArray->getTextureType() == video::ETT_2D_ARRAY, "addRenderTargetTexture(arraySlices=4)");
	video::ITexture* rtCopy = driver->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "rtCopy", video::ECF_A8R8G8B8);
	check(rtCopy != 0, "addRenderTargetTexture (copy destination)");
	video::ITexture* uav = driver->addUAVTexture(core::dimension2d<u32>(64, 64), "uav", video::ECF_A32B32G32R32F);
	check(uav != 0 && uav->isUnorderedAccess(), "addUAVTexture");

	// ---------------- render states the three drivers have to agree on ----------------
	// Multisampled targets, alpha to coverage, per-target MRT blend/mask and stream output, each
	// rendered once into its own 64x64 target in a frame of its own, then blitted 1:1 to the back
	// buffer of the main loop and read back through the screenshot.
	video::IGPUProgrammingServices* gpu = driver->getGPUProgrammingServices();
	video::IVertexDescriptor* standard = driver->getVertexDescriptor(0);
	check(gpu != 0 && standard != 0, "getGPUProgrammingServices / standard vertex descriptor");

	check(driver->queryFeature(video::EVDF_TEXTURE_MULTISAMPLING), "queryFeature(EVDF_TEXTURE_MULTISAMPLING)");
	check(driver->queryFeature(video::EVDF_ALPHA_TO_COVERAGE), "queryFeature(EVDF_ALPHA_TO_COVERAGE)");
	check(driver->queryFeature(video::EVDF_MRT_BLEND) && driver->queryFeature(video::EVDF_MRT_COLOR_MASK),
		"queryFeature(EVDF_MRT_BLEND / EVDF_MRT_COLOR_MASK)");

	video::ITexture* msaaRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "msaa4", video::ECF_A8R8G8B8, 4, 0, 1);
	check(msaaRt != 0, "addRenderTargetTexture(sampleCount = 4)");
	video::ITexture* a2cRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "a2c", video::ECF_A8R8G8B8, 4, 0, 1);
	video::ITexture* mrtA = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "mrtA", video::ECF_A8R8G8B8);
	video::ITexture* mrtB = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "mrtB", video::ECF_A8R8G8B8);
	// Same pair drawn with the per-target blend left at its default (off): B has to follow the material.
	video::ITexture* mrtC = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "mrtC", video::ECF_A8R8G8B8);
	video::ITexture* mrtD = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "mrtD", video::ECF_A8R8G8B8);
	check(!driver->getPerTargetBlend(), "getPerTargetBlend() defaults to off");
	video::ITexture* soRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "so", video::ECF_A8R8G8B8);
	video::ITexture* colorRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "vertexColor", video::ECF_A8R8G8B8);

	// ---------------- the D3D11.x feature set (doc/d3d11-feature-api.md) ----------------
	// Every check below runs only where queryFeature() says the feature exists; the tile grid
	// (see STile) shows each result 1:1 for the pixel checks.
	core::array<STile> tiles;
	const bool hasDualSource = driver->queryFeature(video::EVDF_DUAL_SOURCE_BLEND) && !skipped("dual");
	// The logic-op check renders to a UNORM target, which D3D12 only allows where the format reports
	// support (see "LogicOpOnUnorm"); elsewhere the feature stays testable on integer targets only.
	// IAttributes' getters are not const, hence the cast on the const reference the driver hands out.
	io::IAttributes& attrs = const_cast<io::IAttributes&>(driver->getDriverAttributes());
	const bool logicOpOnUnorm = attrs.getAttributeAsBool("LogicOpOnUnorm");
	if (driver->queryFeature(video::EVDF_LOGIC_OP) && !logicOpOnUnorm)
		printf("INFO: logic ops exist on this driver but not on UNORM targets, the XOR check is skipped\n");
	const bool hasLogicOp = driver->queryFeature(video::EVDF_LOGIC_OP) && logicOpOnUnorm && !skipped("logic");
	const bool hasConservative = driver->queryFeature(video::EVDF_CONSERVATIVE_RASTERIZATION) && !skipped("cons");
	printf("INFO: features dualSource=%d logicOp=%d conservativeRaster=%d rov=%d psStencilRef=%d nativeDeferred=%d\n",
		(int)hasDualSource, (int)hasLogicOp, (int)hasConservative,
		(int)driver->queryFeature(video::EVDF_RASTERIZER_ORDERED_VIEWS),
		(int)driver->queryFeature(video::EVDF_PIXEL_SHADER_STENCIL_REF),
		(int)driver->queryFeature(video::EVDF_NATIVE_DEFERRED_CONTEXT));
	video::ITexture* dualRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "dualSource", video::ECF_A8R8G8B8);
	video::ITexture* logicRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "logicOp", video::ECF_A8R8G8B8);
	video::ITexture* consOnRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "conservativeOn", video::ECF_A8R8G8B8);
	video::ITexture* consOffRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "conservativeOff", video::ECF_A8R8G8B8);
	video::ITexture* maskRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "sampleMask", video::ECF_A8R8G8B8);
	// Base material EMT_ONETEXTURE_BLEND carries the factors: source * SRC1 colour, destination * 0.
	const s32 dualMat = hasDualSource ? gpu->addHighLevelShaderMaterial(kDualSourceHlsl, "vsMain", video::EVST_VS_4_0,
		kDualSourceHlsl, "psMain", video::EPST_PS_4_0, 0, "main", video::EGST_GS_4_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_ONETEXTURE_BLEND, 0, 0, video::EGSL_DEFAULT) : -1;
	check(!hasDualSource || dualMat >= 0, "addHighLevelShaderMaterial(dual-source pixel shader)");
	s32 dualTile = -1, logicTile = -1, consOnTile = -1, consOffTile = -1, maskTile = -1;

	// Samplers: min/max reduction and the min-LOD clamp, both sampled from a 2x2 checkerboard (mip 1
	// is its 1x1 average, grey ~127). Viewports: two halves of a target, the second selected by a
	// geometry stage.
	const bool hasMinMax = driver->queryFeature(video::EVDF_MINMAX_FILTER) && !skipped("minmax");
	const bool hasViewports = driver->queryFeature(video::EVDF_MULTIPLE_VIEWPORTS) && !skipped("viewports");
	printf("INFO: features minMaxFilter=%d multipleViewports=%d\n", (int)hasMinMax, (int)hasViewports);
	video::ITexture* checker = 0;
	if (video::IImage* img = driver->createImage(video::ECF_A8R8G8B8, core::dimension2d<u32>(2, 2)))
	{
		img->setPixel(0, 0, video::SColor(255, 0, 0, 0));
		img->setPixel(1, 0, video::SColor(255, 255, 255, 255));
		img->setPixel(0, 1, video::SColor(255, 255, 255, 255));
		img->setPixel(1, 1, video::SColor(255, 0, 0, 0));
		checker = driver->addTexture("checker2x2", img);
		img->drop();
	}
	check(checker != 0, "addTexture(2x2 checkerboard image)");
	// The same in one channel, the only formats that every device with a min/max filter has it for.
	const u8 blackWhite[4] = { 0, 255, 255, 0 };
	video::ITexture* checkerRed = driver->addTexture(core::dimension2d<u32>(2, 2), "checker2x2Red", video::ECF_R8);
	check(checkerRed != 0 && driver->updateTextureRegion(checkerRed, video::STextureRegion(0, 0, 2, 2), blackWhite),
		"addTexture(2x2 checkerboard of one channel)");
	video::ITexture* minRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "minFilter", video::ECF_A8R8G8B8);
	video::ITexture* maxRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "maxFilter", video::ECF_A8R8G8B8);
	video::ITexture* lod0Rt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "minLod0", video::ECF_A8R8G8B8);
	video::ITexture* lod1Rt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "minLod1", video::ECF_A8R8G8B8);
	video::ITexture* vp0Rt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "viewport0", video::ECF_A8R8G8B8);
	video::ITexture* vp1Rt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "viewport1", video::ECF_A8R8G8B8);
	const s32 vpMat = hasViewports ? gpu->addHighLevelShaderMaterial(kViewportHlsl, "vsMain", video::EVST_VS_4_0,
		kViewportHlsl, "psMain", video::EPST_PS_4_0, kViewportHlsl, "gsMain", video::EGST_GS_4_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 3, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT) : -1;
	check(!hasViewports || vpMat >= 0, "addHighLevelShaderMaterial(geometry shader writing SV_ViewportArrayIndex)");
	s32 minTile = -1, maxTile = -1, lod0Tile = -1, lod1Tile = -1, vp0Tile = -1, vp1Tile = -1;

	// Pixel-stage UAVs: a UAV texture and a counter buffer written by the pixel shader.
	const bool hasPixelUav = driver->queryFeature(video::EVDF_PIXEL_SHADER_UAV) && !skipped("psuav");
	printf("INFO: features pixelShaderUav=%d\n", (int)hasPixelUav);
	video::ITexture* psUavTex = hasPixelUav ? driver->addUAVTexture(core::dimension2d<u32>(64, 64), "psUav") : 0;
	video::ITexture* psUavRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "psUavTarget", video::ECF_A8R8G8B8);
	scene::ComputeBuffer<u32>* psCounter = new scene::ComputeBuffer<u32>();
	psCounter->set_used(4);
	for (u32 i = 0; i < 4; ++i)
		psCounter->SetElement(i, 0);
	psCounter->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	// EHM_DYNAMIC is the default-heap/GPU-writable hint on D3D11 (EHM_NEVER creates a DYNAMIC
	// buffer, which cannot carry a UAV); the other drivers accept either.
	psCounter->setHardwareMappingHint(scene::EHM_DYNAMIC);
	const s32 psUavMat = hasPixelUav ? gpu->addHighLevelShaderMaterial(kPixelUavHlsl, "vsMain", video::EVST_VS_4_0,
		kPixelUavHlsl, "psMain", video::EPST_PS_5_0, 0, "main", video::EGST_GS_4_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT) : -1;
	check(!hasPixelUav || psUavMat >= 0, "addHighLevelShaderMaterial(pixel shader writing a UAV texture and buffer)");
	s32 psUavTile = -1;
	bool psUavDrawn = false;

	// Tiled resources: a 256x256 texture of 2x2 128x128 tiles over a 4-tile pool. Tile (0,0) is
	// mapped and filled with (200, 100, 50), tile (1,1) stays unmapped (reads zero on tier 2). After
	// the first frame, tile (1,1) is mapped onto pool tile 1 and filled with (60, 180, 120) and
	// (0,0) unmapped; the first loop frame samples both again.
	const bool hasTiled = driver->queryFeature(video::EVDF_TILED_RESOURCES) && !skipped("tiled");
	const s32 tiledTier = hasTiled ? attrs.getAttributeAsInt("TiledResourcesTier") : 0;
	printf("INFO: features tiledResources=%d tier=%d\n", (int)hasTiled, tiledTier);
	video::ITilePool* tilePool = hasTiled ? driver->createTilePool(4) : 0;
	video::ITexture* tiledTex = hasTiled ? driver->addTiledTexture(core::dimension2d<u32>(256, 256), "tiled", video::ECF_A8R8G8B8, 1) : 0;
	bool tiledReady = false;
	if (hasTiled)
	{
		check(tilePool != 0 && tilePool->getTileCount() == 4, "createTilePool(4): 4 tiles");
		check(tiledTex != 0, "addTiledTexture(256x256 A8R8G8B8, 1 mip)");
		video::STileShape shape = {};
		const bool shaped = tiledTex && driver->getTileShape(tiledTex, shape);
		if (shaped)
			printf("tiled: %ux%ux%u texel tiles\n", shape.TexelsWide, shape.TexelsHigh, shape.TexelsDeep);
		check(shaped && shape.TexelsWide == 128 && shape.TexelsHigh == 128, "getTileShape: 128x128 texel tiles");
		if (shaped && tilePool)
		{
			const video::STileRegion region = { 0, 0, 0, 0, 0, 1, 1, 1 }; // tile (0,0) of mip 0
			const u32 poolTile = 0;
			const bool mapped = driver->updateTileMappings(tiledTex, &region, 1, tilePool, &poolTile);
			check(mapped, "updateTileMappings: tile (0,0) -> pool tile 0");
			std::vector<u32> texels(128 * 128, video::SColor(255, 200, 100, 50).color);
			const bool uploaded = mapped && driver->updateTiles(tiledTex, region, texels.data());
			check(uploaded, "updateTiles: 64 KB into the mapped tile");
			tiledReady = uploaded;
		}
	}
	video::ITexture* tiledMappedRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "tiledMapped", video::ECF_A8R8G8B8);
	video::ITexture* tiledUnmappedRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "tiledUnmapped", video::ECF_A8R8G8B8);
	video::ITexture* tiledRemapRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "tiledRemapped", video::ECF_A8R8G8B8);
	video::ITexture* tiledUnmapRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "tiledUnmappedAgain", video::ECF_A8R8G8B8);
	s32 tiledMappedTile = -1, tiledUnmappedTile = -1, tiledRemapTile = -1, tiledUnmapTile = -1;
	bool tiledRemapped = false;

	// The MRT material, and the two stream-output ones with their vertex layout.
	const s32 mrtMat = gpu->addHighLevelShaderMaterial(kMrtHlsl, "vsMain", video::EVST_VS_4_0,
		kMrtHlsl, "psMain", video::EPST_PS_4_0, 0, "main", video::EGST_GS_4_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	check(mrtMat >= 0, "addHighLevelShaderMaterial(MRT pixel shader)");

	video::IVertexDescriptor* soLayout = driver->addVertexDescriptor("streamVertex");
	if (soLayout)
	{
		soLayout->addAttribute("inPos", 3, video::EVAS_POSITION, video::EVAT_FLOAT, 0);
		soLayout->addAttribute("inColor", 4, video::EVAS_COLOR, video::EVAT_FLOAT, 0);
	}
	check(soLayout != 0 && soLayout->getVertexSize(0) == sizeof(SStreamVertex), "addVertexDescriptor(POSITION float3, COLOR float4)");
	const s32 soMat = gpu->addHighLevelShaderMaterial(kStreamOutHlsl, "vsMain", video::EVST_VS_4_0,
		kStreamOutHlsl, "psMain", video::EPST_PS_4_0, kStreamOutHlsl, "gsMain", video::EGST_GS_4_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 3, 0, video::EMT_SOLID, soLayout, 0, video::EGSL_DEFAULT);
	check(soMat >= 0, "addHighLevelShaderMaterial(geometry shader with stream output layout)");
	const s32 soDrawMat = gpu->addHighLevelShaderMaterial(kStreamDrawHlsl, "vsMain", video::EVST_VS_4_0,
		kStreamDrawHlsl, "psMain", video::EPST_PS_4_0, 0, "main", video::EGST_GS_4_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	check(soDrawMat >= 0, "addHighLevelShaderMaterial(stream vertex draw)");

	// Geometry: full-screen quad, the left-of-edge quad for the MSAA check, the source quad the
	// geometry stage shifts, and the stream-output mesh (no indices: an index-less buffer is what
	// the D3D11 driver draws with DrawAuto, the count coming from the capture).
	scene::CMeshBuffer<video::S3DVertex>* fullQuadGrey = makeRect(standard, -1, -1, 1, 1, video::SColor(255, 50, 50, 50));
	scene::CMeshBuffer<video::S3DVertex>* fullQuadHalfAlpha = makeRect(standard, -1, -1, 1, 1, video::SColor(128, 255, 255, 255));
	// Right edge at 32.25 pixels of 64: the pixel column 32 is a quarter covered, so a 4x target
	// resolves it to roughly 25% white where a single-sample one leaves it black. White over
	// black on purpose: the check must not depend on any driver's channel order.
	scene::CMeshBuffer<video::S3DVertex>* leftQuadWhite = makeRect(standard, -1, -1, -1.f + 2.f * (32.25f / 64.f), 1, video::SColor(255, 255, 255, 255));
	scene::CMeshBuffer<video::S3DVertex>* fullQuadRed = makeRect(standard, -1, -1, 1, 1, video::SColor(255, 255, 0, 0));
	scene::CMeshBuffer<video::S3DVertex>* sourceQuad = makeRect(standard, -0.9f, -0.3f, -0.5f, 0.3f, video::SColor(255, 255, 255, 255));
	// A sliver 0.2 pixel wide between the centres of columns 32 and 33 of a 64-wide target: it covers
	// no pixel centre, so only conservative rasterization shades anything (columns 32 and 33).
	scene::CMeshBuffer<video::S3DVertex>* sliverQuad = makeRect(standard, -1.f + 2.f * (32.9f / 64.f), -1,
		-1.f + 2.f * (33.1f / 64.f), 1, video::SColor(255, 200, 200, 200));
	// White, so a sampled texture comes through unmodulated; the second samples one texel centre.
	scene::CMeshBuffer<video::S3DVertex>* fullQuadWhite = makeRect(standard, -1, -1, 1, 1, video::SColor(255, 255, 255, 255));
	scene::CMeshBuffer<video::S3DVertex>* texel00Quad = makeRect(standard, -1, -1, 1, 1, video::SColor(255, 255, 255, 255), true, 0.25f, 0.25f);
	// Samples (0.75, 0.75): tile (1,1) of the 2x2-tile tiled texture (texel00Quad hits tile (0,0)).
	scene::CMeshBuffer<video::S3DVertex>* tile11Quad = makeRect(standard, -1, -1, 1, 1, video::SColor(255, 255, 255, 255), true, 0.75f, 0.75f);
	scene::CMeshBuffer<SStreamVertex>* streamMesh = soLayout ? new scene::CMeshBuffer<SStreamVertex>(soLayout) : 0;
	if (streamMesh)
	{
		scene::IVertexBuffer* vb = streamMesh->getVertexBuffer(0);
		vb->setBufferType(scene::EBT_STREAM);
		vb->setHardwareMappingHint(scene::EHM_DYNAMIC);
		const SStreamVertex zero = {};
		for (u32 i = 0; i < 6; ++i) // two triangles' worth of capacity, what the shifted quad needs
			vb->addVertex(&zero);
		streamMesh->setDirty();
	}

	bool soBound = false;
	if (driver->beginScene(true, true, video::SColor(255, 0, 0, 0)))
	{
		driver->setTransform(video::ETS_WORLD, core::IdentityMatrix);
		driver->setTransform(video::ETS_VIEW, core::IdentityMatrix);
		driver->setTransform(video::ETS_PROJECTION, core::IdentityMatrix);

		// 4x MSAA: white quad up to a quarter of pixel column 32, over black.
		if (msaaRt)
		{
			driver->setRenderTarget(msaaRt, true, true, video::SColor(255, 0, 0, 0));
			driver->setMaterial(flatMaterial(video::EMT_SOLID));
			driver->drawMeshBuffer(leftQuadWhite);
		}

		// The channel order of S3DVertex::Color through the built-in EMT_SOLID: a red quad has to
		// come out red on every driver (documents a swap if one has it).
		if (colorRt)
		{
			driver->setRenderTarget(colorRt, true, true, video::SColor(255, 0, 0, 0));
			driver->setMaterial(flatMaterial(video::EMT_SOLID));
			driver->drawMeshBuffer(fullQuadRed);
		}

		// Alpha to coverage: a white quad at alpha 128 with EMT_SOLID (no blending) over black.
		if (a2cRt)
		{
			driver->setRenderTarget(a2cRt, true, true, video::SColor(255, 0, 0, 0));
			video::SMaterial m = flatMaterial(video::EMT_SOLID);
			m.AntiAliasing = video::EAAM_ALPHA_TO_COVERAGE;
			driver->setMaterial(m);
			driver->drawMeshBuffer(fullQuadHalfAlpha);
		}

		// Two targets cleared to grey 100: the first overwrites (grey 50), the second adds with a
		// red-only mask (150, 100, 100).
		// Drawn twice: with setPerTargetBlend(true) into A/B, then with the default (off) into C/D,
		// where the second target has to ignore its IRenderTarget entry and follow the material.
		if (mrtA && mrtB && mrtC && mrtD && mrtMat >= 0)
		{
			for (u32 pass = 0; pass < 2; ++pass)
			{
				driver->setPerTargetBlend(pass == 0);
				core::array<video::IRenderTarget> targets;
				targets.push_back(video::IRenderTarget(pass == 0 ? mrtA : mrtC, video::ECP_ALL, video::EBF_ONE, video::EBF_ZERO, video::EBO_NONE));
				targets.push_back(video::IRenderTarget(pass == 0 ? mrtB : mrtD, video::ECP_RED, video::EBF_ONE, video::EBF_ONE, video::EBO_ADD));
				core::array<bool> clears;
				clears.push_back(true);
				clears.push_back(true);
				driver->setRenderTarget(targets, clears, true, video::SColor(255, 100, 100, 100));
				driver->setMaterial(flatMaterial((video::E_MATERIAL_TYPE)mrtMat));
				driver->drawMeshBuffer(fullQuadGrey);
			}
			driver->setPerTargetBlend(false);
		}

		// Stream output: capture the shifted quad, unbind, draw the capture.
		if (soRt && streamMesh && soMat >= 0 && soDrawMat >= 0)
		{
			driver->setRenderTarget(soRt, true, true, video::SColor(255, 0, 0, 0));
			soBound = driver->setStreamOutputBuffer(streamMesh->getVertexBuffer(0));
			check(soBound, "setStreamOutputBuffer");
			driver->setMaterial(flatMaterial((video::E_MATERIAL_TYPE)soMat));
			driver->drawMeshBuffer(sourceQuad);
			driver->setStreamOutputBuffer(0);
			driver->setMaterial(flatMaterial((video::E_MATERIAL_TYPE)soDrawMat));
			driver->drawMeshBuffer(streamMesh);
		}

		// --- The D3D11.x pipeline-state features ---
		// Dual source: c0 (0.8) * c1 (0.25, 0.5, 1.0) = (51, 102, 204).
		if (hasDualSource && dualRt && dualMat >= 0)
		{
			driver->setRenderTarget(dualRt, true, true, video::SColor(255, 0, 0, 0));
			video::SMaterial m = flatMaterial((video::E_MATERIAL_TYPE)dualMat);
			m.MaterialTypeParam = video::pack_textureBlendFunc(video::EBF_SRC1_COLOR, video::EBF_ZERO,
				video::EMFN_MODULATE_1X, video::EAS_TEXTURE | video::EAS_VERTEX_COLOR);
			driver->setMaterial(m);
			driver->drawMeshBuffer(fullQuadGrey);
			dualTile = (s32)tiles.size();
			tiles.push_back(STile{ dualRt, core::rect<s32>(16, 16, 48, 48) });
		}
		// Logic op: clear (0xF0, 0x0F, 0xFF) XOR grey 0x32 = (0xC2, 0x3D, 0xCD) in some channel order.
		if (hasLogicOp && logicRt)
		{
			driver->setRenderTarget(logicRt, true, true, video::SColor(255, 0xF0, 0x0F, 0xFF));
			video::SMaterial m = flatMaterial(video::EMT_SOLID);
			m.LogicOp = video::ELO_XOR;
			driver->setMaterial(m);
			driver->drawMeshBuffer(fullQuadGrey);
			logicTile = (s32)tiles.size();
			tiles.push_back(STile{ logicRt, core::rect<s32>(16, 16, 48, 48) });
		}
		// Conservative rasterization: the sliver shades column 32 with it, nothing without it.
		if (hasConservative && consOnRt && consOffRt)
		{
			driver->setRenderTarget(consOnRt, true, true, video::SColor(255, 0, 0, 0));
			video::SMaterial m = flatMaterial(video::EMT_SOLID);
			m.ConservativeRaster = true;
			driver->setMaterial(m);
			driver->drawMeshBuffer(sliverQuad);
			consOnTile = (s32)tiles.size();
			tiles.push_back(STile{ consOnRt, core::rect<s32>(16, 16, 48, 48) });

			driver->setRenderTarget(consOffRt, true, true, video::SColor(255, 0, 0, 0));
			driver->setMaterial(flatMaterial(video::EMT_SOLID));
			driver->drawMeshBuffer(sliverQuad);
			consOffTile = (s32)tiles.size();
			tiles.push_back(STile{ consOffRt, core::rect<s32>(16, 16, 48, 48) });
		}
		// Sample mask 0: every sample discarded, the target stays black.
		if (maskRt && !skipped("mask"))
		{
			driver->setRenderTarget(maskRt, true, true, video::SColor(255, 0, 0, 0));
			video::SMaterial m = flatMaterial(video::EMT_SOLID);
			m.SampleMask = 0;
			driver->setMaterial(m);
			driver->drawMeshBuffer(fullQuadGrey);
			maskTile = (s32)tiles.size();
			tiles.push_back(STile{ maskRt, core::rect<s32>(16, 16, 48, 48) });
		}
		// Min/max reduction: the checkerboard magnified over the quad, bilinear; the centre texel of
		// the target sits between the four texels, so the average is ~127, the minimum 0, the maximum 255.
		if (hasMinMax && checkerRed && minRt && maxRt)
		{
			for (u32 pass = 0; pass < 2; ++pass)
			{
				driver->setRenderTarget(pass == 0 ? minRt : maxRt, true, true, video::SColor(255, 40, 40, 40));
				video::SMaterial m = flatMaterial(video::EMT_SOLID);
				m.setTexture(0, checkerRed);
				m.TextureLayer[0].BilinearFilter = true;
				m.TextureLayer[0].TextureWrapU = video::ETC_CLAMP_TO_EDGE;
				m.TextureLayer[0].TextureWrapV = video::ETC_CLAMP_TO_EDGE;
				m.TextureLayer[0].MinMaxFilter = pass == 0 ? video::ETMINF_MINIMUM : video::ETMINF_MAXIMUM;
				driver->setMaterial(m);
				driver->drawMeshBuffer(fullQuadWhite);
				(pass == 0 ? minTile : maxTile) = (s32)tiles.size();
				tiles.push_back(STile{ pass == 0 ? minRt : maxRt, core::rect<s32>(16, 16, 48, 48) });
			}
		}
		// Min LOD: the quad samples texel (0,0) of the checkerboard (black) at mip 0; a MinLod of 1
		// forces mip 1, the 1x1 average (~127).
		if (hasMinMax && checker && lod0Rt && lod1Rt)
		{
			for (u32 pass = 0; pass < 2; ++pass)
			{
				driver->setRenderTarget(pass == 0 ? lod0Rt : lod1Rt, true, true, video::SColor(255, 40, 40, 40));
				video::SMaterial m = flatMaterial(video::EMT_SOLID);
				m.setTexture(0, checker);
				m.TextureLayer[0].BilinearFilter = true;
				m.TextureLayer[0].MinLod = pass == 0 ? 0.f : 1.f;
				driver->setMaterial(m);
				driver->drawMeshBuffer(texel00Quad);
				(pass == 0 ? lod0Tile : lod1Tile) = (s32)tiles.size();
				tiles.push_back(STile{ pass == 0 ? lod0Rt : lod1Rt, core::rect<s32>(16, 16, 48, 48) });
			}
		}
		// Multiple viewports: left and right halves. A plain draw lands in viewport 0 (left), the
		// geometry stage's SV_ViewportArrayIndex = 1 sends the same quad to the right half.
		if (hasViewports && vp0Rt && vp1Rt && vpMat >= 0)
		{
			core::array<core::rect<s32> > halves;
			halves.push_back(core::rect<s32>(0, 0, 32, 64));
			halves.push_back(core::rect<s32>(32, 0, 64, 64));
			driver->setRenderTarget(vp0Rt, true, true, video::SColor(255, 0, 0, 0));
			driver->setViewPorts(halves);
			driver->setMaterial(flatMaterial(video::EMT_SOLID));
			driver->drawMeshBuffer(fullQuadGrey);
			vp0Tile = (s32)tiles.size();
			tiles.push_back(STile{ vp0Rt, core::rect<s32>(16, 16, 48, 48) });

			driver->setRenderTarget(vp1Rt, true, true, video::SColor(255, 0, 0, 0));
			driver->setViewPorts(halves);
			driver->setMaterial(flatMaterial((video::E_MATERIAL_TYPE)vpMat));
			driver->drawMeshBuffer(fullQuadGrey);
			vp1Tile = (s32)tiles.size();
			tiles.push_back(STile{ vp1Rt, core::rect<s32>(16, 16, 48, 48) });
		}

		// Pixel-stage UAVs: the full quad writes (102, 153, 204) into the UAV texture and adds one per
		// pixel to the counter; the render target itself gets grey 128.
		if (hasPixelUav && psUavTex && psUavRt && psUavMat >= 0)
		{
			driver->setRenderTarget(psUavRt, true, true, video::SColor(255, 0, 0, 0));
			const bool boundTex = driver->bindPixelShaderTexture(1, psUavTex);
			const bool boundBuf = driver->bindPixelShaderBuffer(2, psCounter);
			check(boundTex && boundBuf, "bindPixelShaderTexture / bindPixelShaderBuffer");
			driver->setMaterial(flatMaterial((video::E_MATERIAL_TYPE)psUavMat));
			driver->drawMeshBuffer(fullQuadGrey);
			driver->unbindPixelShaderResources();
			psUavDrawn = boundTex && boundBuf;
			psUavTile = (s32)tiles.size();
			tiles.push_back(STile{ psUavTex, core::rect<s32>(16, 16, 48, 48) });
		}

		// Tiled texture, point sampled over a grey clear: tile (0,0) mapped and filled, (1,1) unmapped.
		if (tiledReady && tiledMappedRt && tiledUnmappedRt)
		{
			for (u32 pass = 0; pass < 2; ++pass)
			{
				driver->setRenderTarget(pass == 0 ? tiledMappedRt : tiledUnmappedRt, true, true, video::SColor(255, 30, 30, 30));
				video::SMaterial m = flatMaterial(video::EMT_SOLID);
				m.setTexture(0, tiledTex);
				m.TextureLayer[0].BilinearFilter = false;
				m.TextureLayer[0].TrilinearFilter = false;
				driver->setMaterial(m);
				driver->drawMeshBuffer(pass == 0 ? texel00Quad : tile11Quad);
				(pass == 0 ? tiledMappedTile : tiledUnmappedTile) = (s32)tiles.size();
				tiles.push_back(STile{ pass == 0 ? tiledMappedRt : tiledUnmappedRt, core::rect<s32>(16, 16, 48, 48) });
			}
		}

		driver->setRenderTarget(video::ERT_FRAME_BUFFER, false, false, video::SColor(255, 0, 0, 0));
		check(driver->endScene(), "endScene (render state frame)");

		// The counter is read after the frame was submitted: on D3D12 and Vulkan the draws only run
		// at endScene(), and the readback copy is queued behind them.
		if (psUavDrawn)
		{
			u32 counts[4] = { 0, 0, 0, 0 };
			const bool queued = driver->beginComputeReadback(psCounter, 3);
			const bool read = queued && driver->tryReadComputeBuffer(psCounter, 3, counts, sizeof(counts), true);
			printf("pixel uav: counter %u (readback %s)\n", counts[0], read ? "ok" : "failed");
			check(read && counts[0] == 64 * 64, "pixel-stage UAV buffer: one atomic add per pixel of the 64x64 quad");
		}
	}
	else
		check(false, "beginScene (render state frame)");

	// Tiled: between frames (see IVideoDriver::updateTileMappings on Vulkan), tile (1,1) is mapped
	// onto pool tile 1 and filled with a second colour, and (0,0) is unmapped. (Mapping two tiles
	// of one texture onto the same pool tile and reading one through the other is undefined
	// without an aliasing barrier on D3D11/D3D12, so that is deliberately not what is checked.)
	if (tiledReady)
	{
		const video::STileRegion tile11 = { 0, 0, 1, 1, 0, 1, 1, 1 };
		const video::STileRegion tile00 = { 0, 0, 0, 0, 0, 1, 1, 1 };
		const u32 poolTile = 1;
		std::vector<u32> texels(128 * 128, video::SColor(255, 60, 180, 120).color);
		tiledRemapped = driver->updateTileMappings(tiledTex, &tile11, 1, tilePool, &poolTile) &&
			driver->updateTiles(tiledTex, tile11, texels.data()) &&
			driver->updateTileMappings(tiledTex, &tile00, 1, 0, 0);
		check(tiledRemapped, "updateTileMappings: tile (1,1) onto pool tile 1 and filled, tile (0,0) unmapped");
	}

	// Scene: a lit cube casting a stencil shadow onto a floor, two cubes under occlusion queries
	// (one hidden behind the caster), a camera.
	smgr->addLightSceneNode(0, core::vector3df(30, 60, -40), video::SColorf(1, 1, 1), 200.f);
	smgr->setAmbientLight(video::SColorf(0.2f, 0.2f, 0.2f));

	std::shared_ptr<scene::IMeshSceneNode> floor = smgr->addCubeSceneNode(60.f);
	if (floor)
	{
		floor->setScale(core::vector3df(3.f, 0.05f, 3.f));
		floor->setPosition(core::vector3df(0, -15, 0));
		if (wall)
			floor->setMaterialTexture(0, wall);
	}

	std::shared_ptr<scene::IMeshSceneNode> caster = smgr->addCubeSceneNode(10.f);
	check(caster != 0, "addCubeSceneNode");
	if (caster)
	{
		if (wall)
			caster->setMaterialTexture(0, wall);
		caster->addShadowVolumeSceneNode();
	}
	smgr->setShadowColor(video::SColor(150, 0, 0, 0));

	std::shared_ptr<scene::IMeshSceneNode> occluded = smgr->addCubeSceneNode(6.f);
	if (occluded)
	{
		occluded->setPosition(core::vector3df(0, 0, 25));
		driver->addOcclusionQuery(occluded, occluded->getMesh());
	}
	std::shared_ptr<scene::IMeshSceneNode> visibleNode = smgr->addCubeSceneNode(6.f);
	if (visibleNode)
	{
		visibleNode->setPosition(core::vector3df(20, 10, 0));
		driver->addOcclusionQuery(visibleNode, visibleNode->getMesh());
	}
	// A small cube entirely behind and below the caster from the camera's point of view: the
	// predication check needs a query that comes back at zero.
	std::shared_ptr<scene::IMeshSceneNode> hiddenNode = smgr->addCubeSceneNode(2.f);
	if (hiddenNode)
	{
		hiddenNode->setPosition(core::vector3df(0, -3, 15));
		driver->addOcclusionQuery(hiddenNode, hiddenNode->getMesh());
	}

	std::shared_ptr<scene::ICameraSceneNode> camera = smgr->addCameraSceneNode(0, core::vector3df(0, 20, -40), core::vector3df(0, 0, 0));
	check(camera != 0, "addCameraSceneNode");

	// ---------------- timers, statistics, predication ----------------
	const bool hasTimers = driver->queryFeature(video::EVDF_TIMER_QUERY) && !skipped("timers");
	const bool hasPredication = driver->queryFeature(video::EVDF_PREDICATION) && !skipped("predication");
	printf("INFO: features timerQuery=%d predication=%d\n", (int)hasTimers, (int)hasPredication);
	video::ITexture* predHiddenRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "predicatedHidden", video::ECF_A8R8G8B8);
	video::ITexture* predVisibleRt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "predicatedVisible", video::ECF_A8R8G8B8);
	s32 predHiddenTile = -1, predVisibleTile = -1;
	if (hasPredication && predHiddenRt && predVisibleRt)
	{
		predHiddenTile = (s32)tiles.size();
		tiles.push_back(STile{ predHiddenRt, core::rect<s32>(16, 16, 48, 48) });
		predVisibleTile = (s32)tiles.size();
		tiles.push_back(STile{ predVisibleRt, core::rect<s32>(16, 16, 48, 48) });
	}
	video::IVideoDriver::SPipelineStatistics stats;
	bool statsValid = false;

	// ---------------- deferred context ----------------
	// Recorded on a worker thread, executed on this one. The production pattern on every driver:
	// the recording binds the caller's own render target texture (a deferred D3D11 context starts
	// with nothing bound), draws into it, and the immediate driver draws that texture afterwards.
	// D3D11 executes inside the frame (the command list is spliced into the immediate context);
	// D3D12 and Vulkan submit their own command list, so they execute before the loop. A grey (90)
	// rectangle drawn at (0,0)-(40,40) of the 64x64 RTT has to reach (600,80)-(640,120) of the
	// final frame. D3D12 and Vulkan additionally have a built-in default target for a recording
	// that binds nothing; that path draws the same rectangle at (600,20)-(640,60).
	video::IVideoDriver* deferred = driver->createDeferredContext();
	check(deferred != 0, "createDeferredContext");
	video::IDeferredContext* deferredControl = deferred ? deferred->getDeferredContextControl() : 0;
	check(!deferred || deferredControl != 0, "getDeferredContextControl on the deferred context");
	check(driver->getDeferredContextControl() == 0, "getDeferredContextControl on the immediate driver is null");
	const bool deferredSplices = (params.DriverType == video::EDT_DIRECT3D11);
	const core::rect<s32> deferredRect(600, 20, 640, 60);
	const core::rect<s32> deferredRttRect(0, 0, 40, 40);
	const core::position2d<s32> deferredRttSpot(600, 80);
	video::ITexture* deferredTarget = 0;
	video::ITexture* deferredRtt = driver->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "deferredUserRtt", video::ECF_A8R8G8B8);
	check(deferredRtt != 0, "addRenderTargetTexture (deferred context user target)");
	auto recordIntoDefaultTarget = [&]()
	{
		deferred->draw2DRectangle(video::SColor(255, 90, 90, 90), deferredRect);
	};
	auto recordIntoRtt = [&]()
	{
		deferred->setRenderTarget(deferredRtt, true, true, video::SColor(255, 0, 0, 0));
		deferred->draw2DRectangle(video::SColor(255, 90, 90, 90), deferredRttRect);
	};
	if (deferred && deferredControl && !deferredSplices)
	{
		// One round into the user's RTT, then two into the default target (the second exercises
		// beginRecording() after an execute()). The RTT round goes first: every recording starts by
		// clearing the default target, so only the last recording's content survives there.
		for (u32 round = 0; round < 3; ++round)
		{
			if (round)
				deferredControl->beginRecording();
			std::thread worker([&]() { if (round == 0) recordIntoRtt(); else recordIntoDefaultTarget(); });
			worker.join();
			driver->executeDeferredContext(deferredControl);
			deferredControl->waitForCompletion();
		}
		deferredTarget = driver->findTexture(vulkan ? "CVulkanDeferredContext_Target" : "CD3D12DeferredContext_Target");
		check(deferredTarget != 0, "deferred context render target lives in the immediate driver's texture cache");
		check(deferred->createDeferredContext() == 0, "nested createDeferredContext refused");
	}

	bool copied = false;
	bool sliceBound = false;
	u32 frames = 0;
	while (device->run() && frames < 40)
	{
		if (!driver->beginScene(true, true, video::SColor(255, 40, 40, 80)))
		{
			check(false, "beginScene");
			break;
		}

		// Off-screen pass into the plain target.
		if (rt)
		{
			driver->setRenderTarget(rt, true, true, video::SColor(255, 120, 0, 0));
			smgr->drawAll();
		}

		// One slice of the array target, coloured by slice index.
		if (rtArray)
		{
			const u32 slice = frames % 4;
			sliceBound = driver->setRenderTargetSlice(rtArray, slice, true, video::SColor(255, 0, 60 * slice, 0)) || sliceBound;
			driver->draw2DRectangle(video::SColor(255, 255, 255, 0), core::rect<s32>(10, 10, 60, 60));
		}

		// Tiled texture after the remap: (1,1) now shows the uploaded colour, (0,0) is unmapped.
		if (frames == 0 && tiledRemapped && tiledRemapRt && tiledUnmapRt)
		{
			// Clip-space quads: the camera's matrices from drawAll() above must not apply.
			driver->setTransform(video::ETS_WORLD, core::IdentityMatrix);
			driver->setTransform(video::ETS_VIEW, core::IdentityMatrix);
			driver->setTransform(video::ETS_PROJECTION, core::IdentityMatrix);
			for (u32 pass = 0; pass < 2; ++pass)
			{
				driver->setRenderTarget(pass == 0 ? tiledRemapRt : tiledUnmapRt, true, true, video::SColor(255, 30, 30, 30));
				video::SMaterial m = flatMaterial(video::EMT_SOLID);
				m.setTexture(0, tiledTex);
				m.TextureLayer[0].BilinearFilter = false;
				m.TextureLayer[0].TrilinearFilter = false;
				driver->setMaterial(m);
				driver->drawMeshBuffer(pass == 0 ? tile11Quad : texel00Quad);
				(pass == 0 ? tiledRemapTile : tiledUnmapTile) = (s32)tiles.size();
				tiles.push_back(STile{ pass == 0 ? tiledRemapRt : tiledUnmapRt, core::rect<s32>(16, 16, 48, 48) });
			}
		}

		// D3D11: the deferred recording (worker thread) binds the user RTT and draws into it; the
		// command list is spliced here, before the frame buffer is rebound below.
		if (deferred && deferredControl && deferredSplices && deferredRtt)
		{
			std::thread worker(recordIntoRtt);
			worker.join();
			driver->executeDeferredContext(deferredControl);
		}

		driver->setRenderTarget(video::ERT_FRAME_BUFFER, true, true, video::SColor(255, 40, 40, 80));
		if (hasTimers)
			driver->beginTimer(0);
		smgr->drawAll();
		if (hasTimers)
		{
			driver->endTimer(0);
			// Polled every frame: the first call arms the per-frame query, results follow later.
			statsValid = driver->getPipelineStatistics(stats) || statsValid;
		}

		driver->runAllOcclusionQueries(false);
		driver->updateAllOcclusionQueries(false);

		// Predication: the same grey quad into two targets, predicated on the hidden node (nothing
		// may be drawn) and on the visible one (drawn). Decided by the GPU from the queries above.
		if (predHiddenTile >= 0)
		{
			for (u32 pass = 0; pass < 2; ++pass)
			{
				driver->setRenderTarget(pass == 0 ? predHiddenRt : predVisibleRt, true, true, video::SColor(255, 0, 0, 0));
				driver->beginPredicatedDraws(pass == 0 ? hiddenNode : visibleNode);
				driver->draw2DRectangle(video::SColor(255, 90, 90, 90), core::rect<s32>(0, 0, 64, 64));
				driver->endPredicatedDraws();
			}
			driver->setRenderTarget(video::ERT_FRAME_BUFFER, false, false, video::SColor(255, 0, 0, 0));
		}

		if (rt && rtCopy)
		{
			copied = driver->copyTexture(rtCopy, rt) || copied;
			driver->draw2DImage(rt, core::position2d<s32>(10, 10), core::rect<s32>(0, 0, 128, 128));
			driver->draw2DImage(rtCopy, core::position2d<s32>(150, 10), core::rect<s32>(0, 0, 128, 128));
		}

		// The 2D .dds textures, stretched to 32x32 along the bottom: red DXT1, blue DXT5, then the
		// new formats 50 px apart: BC4, BC5, sRGB BC1, DXT2, swizzled ABGR, luminance.
		if (ddsMips)
			driver->draw2DImage(ddsMips, core::rect<s32>(10, 420, 42, 452), core::rect<s32>(0, 0, 8, 8));
		if (ddsFlat)
			driver->draw2DImage(ddsFlat, core::rect<s32>(60, 420, 92, 452), core::rect<s32>(0, 0, 8, 8));
		video::ITexture* row[] = { bc4, bc5, bc1Srgb, dxt2, abgr, l8 };
		for (u32 i = 0; i < 6; ++i)
			if (row[i])
				driver->draw2DImage(row[i], core::rect<s32>(110 + 50 * i, 420, 142 + 50 * i, 452), core::rect<s32>(0, 0, 8, 8));

		// The render-state targets, 1:1 (no filtering between texels): MSAA, alpha to coverage,
		// MRT target A on one row; MRT target B and the stream-output capture on the next.
		video::ITexture* states[] = { msaaRt, a2cRt, mrtA, mrtB, soRt, colorRt, mrtD };
		const core::position2d<s32> spots[] = { core::position2d<s32>(380, 290), core::position2d<s32>(448, 290),
			core::position2d<s32>(516, 290), core::position2d<s32>(380, 360), core::position2d<s32>(448, 360),
			core::position2d<s32>(516, 360), core::position2d<s32>(312, 360) };
		for (u32 i = 0; i < 7; ++i)
			if (states[i])
				driver->draw2DImage(states[i], spots[i], core::rect<s32>(0, 0, 64, 64));
		// The feature tiles, 32x32 each, 1:1.
		for (u32 i = 0; i < tiles.size(); ++i)
			if (tiles[i].Rt)
				driver->draw2DImage(tiles[i].Rt, tileOrigin(i), tiles[i].Src);

		// The deferred context's results, drawn 1:1: the user RTT on every driver, the built-in
		// default target where there is one.
		if (deferred && deferredRtt)
			driver->draw2DImage(deferredRtt, deferredRttSpot, deferredRttRect);
		if (deferredTarget)
			driver->draw2DImage(deferredTarget, deferredRect.UpperLeftCorner, deferredRect);

		if (!driver->endScene())
		{
			check(false, "endScene");
			break;
		}
		++frames;
	}
	check(frames >= 40, "rendered 40 frames");

	if (hasTimers)
	{
		u64 ns = 0;
		const bool got = driver->getTimerResult(0, ns);
		printf("timer: drawAll %llu ns, statistics %s (vertices %llu, primitives %llu, ps invocations %llu)\n",
			(unsigned long long)ns, statsValid ? "ok" : "none", (unsigned long long)stats.VerticesIn,
			(unsigned long long)stats.PrimitivesIn, (unsigned long long)stats.PixelShaderInvocations);
		check(got && ns > 0 && ns < 5000000000ull, "GPU timer around drawAll() returns a plausible duration");
		check(statsValid && stats.VerticesIn > 0 && stats.PixelShaderInvocations > 0, "pipeline statistics count the frame's vertices and pixel shader invocations");
	}
	if (hiddenNode)
	{
		driver->updateAllOcclusionQueries(true);
		const u32 hiddenPixels = driver->getOcclusionQueryResult(hiddenNode);
		printf("occlusion: hidden node %u\n", hiddenPixels);
		check(hiddenPixels == 0, "occlusion query sees the fully hidden node as invisible");
	}
	check(copied, "copyTexture");
	check(sliceBound, "setRenderTargetSlice");

	driver->updateAllOcclusionQueries(true);
	if (occluded && visibleNode)
	{
		const u32 hidden = driver->getOcclusionQueryResult(occluded);
		const u32 shown = driver->getOcclusionQueryResult(visibleNode);
		printf("occlusion: occluded=%u visible=%u\n", hidden, shown);
		check(shown != ~0u && shown > 0, "occlusion query counts a visible node");
		check(hidden != ~0u && hidden < shown, "occlusion query sees the hidden node as more occluded");
	}

	video::IImage* shot = driver->createScreenShot();
	check(shot != 0, "createScreenShot");
	if (shot)
	{
		// The .dds quads drawn above: DXT1 red (ETC_REPEAT, opaque) and DXT5 blue at alpha 128
		// over the (40,40,80) clear colour, so about half blue.
		const video::SColor red = shot->getPixel(26, 436);
		const video::SColor blue = shot->getPixel(76, 436);
		printf("dds pixels: dxt1 (%u %u %u) dxt5 (%u %u %u)\n", red.getRed(), red.getGreen(), red.getBlue(),
			blue.getRed(), blue.getGreen(), blue.getBlue());
		check(red.getRed() > 200 && red.getGreen() < 40 && red.getBlue() < 40, "DXT1 texel sampled red");
		check(blue.getBlue() > 120 && blue.getRed() < 60 && blue.getGreen() < 60, "DXT5 texel sampled blue with alpha");

		const video::SColor pBc4 = shot->getPixel(126, 436);
		const video::SColor pBc5 = shot->getPixel(176, 436);
		const video::SColor pSrgb = shot->getPixel(226, 436);
		const video::SColor pDxt2 = shot->getPixel(276, 436);
		const video::SColor pAbgr = shot->getPixel(326, 436);
		const video::SColor pL8 = shot->getPixel(376, 436);
		printf("dds pixels: bc4 (%u %u %u) bc5 (%u %u %u) bc1srgb (%u %u %u) dxt2 (%u %u %u) abgr (%u %u %u) l8 (%u %u %u)\n",
			pBc4.getRed(), pBc4.getGreen(), pBc4.getBlue(), pBc5.getRed(), pBc5.getGreen(), pBc5.getBlue(),
			pSrgb.getRed(), pSrgb.getGreen(), pSrgb.getBlue(), pDxt2.getRed(), pDxt2.getGreen(), pDxt2.getBlue(),
			pAbgr.getRed(), pAbgr.getGreen(), pAbgr.getBlue(), pL8.getRed(), pL8.getGreen(), pL8.getBlue());
		check(near(pBc4.getRed(), 170, 215) && pBc4.getGreen() < 40 && pBc4.getBlue() < 40, "BC4 texel sampled (192, 0, 0)");
		check(near(pBc5.getRed(), 40, 90) && near(pBc5.getGreen(), 170, 215) && pBc5.getBlue() < 40, "BC5 texel sampled (64, 192, 0)");
		// Grey 128 stored as sRGB decodes to linear 0.216, i.e. about 55 on the UNORM back buffer;
		// a driver that ignored the sRGB tag would give 128.
		check(near(pSrgb.getRed(), 35, 80) && near(pSrgb.getGreen(), 35, 80) && near(pSrgb.getBlue(), 35, 80), "sRGB BC1 texel decoded to linear (~55)");
		check(pDxt2.getBlue() > 200 && pDxt2.getRed() < 40 && pDxt2.getGreen() < 40, "DXT2 texel sampled blue");
		check(pAbgr.getRed() > 200 && near(pAbgr.getGreen(), 100, 160) && pAbgr.getBlue() < 40, "A8B8G8R8 texel swizzled to (255, 128, 0)");
		check(near(pL8.getRed(), 170, 230) && near(pL8.getGreen(), 170, 230) && near(pL8.getBlue(), 170, 230), "L8 texel expanded to grey 200");

		// Render-state targets, at the 1:1 spots drawn above.
		const video::SColor msaaLeft = shot->getPixel(380 + 16, 290 + 32);
		const video::SColor msaaRight = shot->getPixel(380 + 48, 290 + 32);
		const video::SColor msaaEdge = shot->getPixel(380 + 32, 290 + 32);
		const video::SColor a2c = shot->getPixel(448 + 32, 290 + 32);
		const video::SColor mrtAPixel = shot->getPixel(516 + 32, 290 + 32);
		const video::SColor mrtBPixel = shot->getPixel(380 + 32, 360 + 32);
		const video::SColor soShifted = shot->getPixel(448 + 25, 360 + 32);
		const video::SColor soOriginal = shot->getPixel(448 + 9, 360 + 32);
		const video::SColor vertexRed = shot->getPixel(516 + 32, 360 + 32);
		printf("state pixels: msaa left (%u %u %u) right (%u %u %u) edge (%u %u %u) a2c (%u %u %u) mrtA (%u %u %u) mrtB (%u %u %u) so shifted (%u %u %u) original (%u %u %u) vertex red (%u %u %u)\n",
			msaaLeft.getRed(), msaaLeft.getGreen(), msaaLeft.getBlue(), msaaRight.getRed(), msaaRight.getGreen(), msaaRight.getBlue(),
			msaaEdge.getRed(), msaaEdge.getGreen(), msaaEdge.getBlue(), a2c.getRed(), a2c.getGreen(), a2c.getBlue(),
			mrtAPixel.getRed(), mrtAPixel.getGreen(), mrtAPixel.getBlue(), mrtBPixel.getRed(), mrtBPixel.getGreen(), mrtBPixel.getBlue(),
			soShifted.getRed(), soShifted.getGreen(), soShifted.getBlue(), soOriginal.getRed(), soOriginal.getGreen(), soOriginal.getBlue(),
			vertexRed.getRed(), vertexRed.getGreen(), vertexRed.getBlue());
		check(msaaLeft.getRed() > 200 && msaaLeft.getGreen() > 200 && msaaRight.getRed() < 40 && msaaRight.getGreen() < 40,
			"4x MSAA target: white left, black right, resolved and sampleable");
		check(near(msaaEdge.getRed(), 20, 140) && near(msaaEdge.getGreen(), 20, 140),
			"4x MSAA target: quarter-covered edge pixel is grey (single-sample would be black)");
		// Informational, not a check: the D3D11 and D3D12 built-in solid material draw a red
		// S3DVertex blue (R8G8B8A8 input layout over 0xAARRGGBB memory, no swizzle in the shader),
		// Vulkan's draws it red. Which of the two the content expects is a project decision, see
		// doc/d3d11-feature-plan.md.
		printf("INFO: S3DVertex red through EMT_SOLID renders as (%u %u %u) on this driver%s\n",
			vertexRed.getRed(), vertexRed.getGreen(), vertexRed.getBlue(),
			(vertexRed.getBlue() > 200 && vertexRed.getRed() < 40) ? " (red/blue swapped)" : "");
		check(near(a2c.getRed(), 40, 215) && a2c.getRed() == a2c.getGreen() && a2c.getGreen() == a2c.getBlue(),
			"alpha to coverage: alpha 128 quad resolves to partial white (opaque would be 255)");
		check(near(mrtAPixel.getRed(), 40, 60) && near(mrtAPixel.getGreen(), 40, 60), "MRT target 0 overwritten with grey 50");
		check(near(mrtBPixel.getRed(), 140, 160) && near(mrtBPixel.getGreen(), 90, 110) && near(mrtBPixel.getBlue(), 90, 110),
			"MRT target 1 additive on red only: (150, 100, 100)");
		const video::SColor mrtDPixel = shot->getPixel(312 + 32, 360 + 32);
		printf("state pixels: mrtD default (%u %u %u)\n", mrtDPixel.getRed(), mrtDPixel.getGreen(), mrtDPixel.getBlue());
		check(near(mrtDPixel.getRed(), 40, 60) && near(mrtDPixel.getGreen(), 40, 60) && near(mrtDPixel.getBlue(), 40, 60),
			"MRT target 1 with setPerTargetBlend() off follows the material: grey 50 like target 0");
		check(soBound && near(soShifted.getRed(), 30, 75) && near(soShifted.getGreen(), 205, 250) && near(soShifted.getBlue(), 55, 100),
			"stream output: captured quad drawn back shifted right (GS colour)");
		check(soOriginal.getRed() < 30 && soOriginal.getGreen() < 30, "stream output: nothing rasterized at the source quad");

		// The feature tiles: the centre texel of each (texel (32,32) of the target with the usual
		// (16,16)-(48,48) source rectangle).
		auto tilePixel = [&](s32 tile, s32 dx = 16, s32 dy = 16) -> video::SColor
		{
			const core::position2d<s32> o = tileOrigin((u32)tile);
			return shot->getPixel(o.X + dx, o.Y + dy);
		};
		if (dualTile >= 0)
		{
			u32 c[3]; sortedRGB(tilePixel(dualTile), c);
			printf("feature pixels: dual source sorted (%u %u %u)\n", c[0], c[1], c[2]);
			check(near(c[0], 44, 58) && near(c[1], 95, 109) && near(c[2], 197, 211),
				"dual-source blend: colour * SV_Target1 = (51, 102, 204)");
		}
		if (logicTile >= 0)
		{
			u32 c[3]; sortedRGB(tilePixel(logicTile), c);
			printf("feature pixels: logic op sorted (%u %u %u)\n", c[0], c[1], c[2]);
			check(c[0] == 0x3D && c[1] == 0xC2 && c[2] == 0xCD, "logic op XOR: clear ^ grey 0x32");
		}
		if (consOnTile >= 0)
		{
			const video::SColor on = tilePixel(consOnTile);
			const video::SColor off = tilePixel(consOffTile);
			printf("feature pixels: conservative on (%u %u %u) off (%u %u %u)\n", on.getRed(), on.getGreen(), on.getBlue(),
				off.getRed(), off.getGreen(), off.getBlue());
			check(near(on.getRed(), 190, 210) && near(on.getGreen(), 190, 210), "conservative rasterization: a sub-pixel sliver shades the pixel");
			check(off.getRed() < 20 && off.getGreen() < 20, "conservative rasterization off: the sliver covers no pixel centre");
		}
		if (maskTile >= 0)
		{
			const video::SColor c = tilePixel(maskTile);
			printf("feature pixels: sample mask 0 (%u %u %u)\n", c.getRed(), c.getGreen(), c.getBlue());
			check(c.getRed() < 10 && c.getGreen() < 10 && c.getBlue() < 10, "sample mask 0 discards every sample");
		}
		if (minTile >= 0)
		{
			const video::SColor mn = tilePixel(minTile);
			const video::SColor mx = tilePixel(maxTile);
			printf("feature pixels: min filter (%u %u %u) max filter (%u %u %u)\n", mn.getRed(), mn.getGreen(), mn.getBlue(),
				mx.getRed(), mx.getGreen(), mx.getBlue());
			check(mn.getRed() < 10, "minimum reduction filter samples the darkest texel of the footprint");
			check(mx.getRed() > 245, "maximum reduction filter samples the brightest texel of the footprint");
		}
		if (lod0Tile >= 0)
		{
			const video::SColor l0 = tilePixel(lod0Tile);
			const video::SColor l1 = tilePixel(lod1Tile);
			printf("feature pixels: min lod 0 (%u %u %u) min lod 1 (%u %u %u)\n", l0.getRed(), l0.getGreen(), l0.getBlue(),
				l1.getRed(), l1.getGreen(), l1.getBlue());
			check(l0.getRed() < 10 && l0.getGreen() < 10, "MinLod 0 samples the black texel of mip 0");
			check(near(l1.getRed(), 100, 155) && near(l1.getGreen(), 100, 155), "MinLod 1 clamps to mip 1, the checkerboard's grey average");
		}
		if (psUavTile >= 0)
		{
			const video::SColor c = tilePixel(psUavTile);
			printf("feature pixels: pixel uav texture (%u %u %u)\n", c.getRed(), c.getGreen(), c.getBlue());
			check(near(c.getRed(), 95, 109) && near(c.getGreen(), 146, 160) && near(c.getBlue(), 197, 211),
				"pixel-stage UAV texture: the pixel shader's store reaches the texture (102, 153, 204)");
		}
		if (predHiddenTile >= 0)
		{
			const video::SColor hiddenPx = tilePixel(predHiddenTile);
			const video::SColor visiblePx = tilePixel(predVisibleTile);
			printf("feature pixels: predicated on hidden (%u %u %u) on visible (%u %u %u)\n", hiddenPx.getRed(), hiddenPx.getGreen(),
				hiddenPx.getBlue(), visiblePx.getRed(), visiblePx.getGreen(), visiblePx.getBlue());
			check(hiddenPx.getRed() < 10 && hiddenPx.getGreen() < 10, "predication: draws predicated on an invisible node are skipped");
			check(near(visiblePx.getRed(), 80, 100) && near(visiblePx.getGreen(), 80, 100), "predication: draws predicated on a visible node go through");
		}
		if (tiledMappedTile >= 0)
		{
			u32 m[3]; sortedRGB(tilePixel(tiledMappedTile), m);
			const video::SColor u = tilePixel(tiledUnmappedTile);
			printf("feature pixels: tiled mapped sorted (%u %u %u) unmapped (%u %u %u)\n", m[0], m[1], m[2],
				u.getRed(), u.getGreen(), u.getBlue());
			check(near(m[0], 43, 57) && near(m[1], 93, 107) && near(m[2], 193, 207),
				"tiled texture: the mapped, uploaded tile samples (200, 100, 50)");
			if (tiledTier >= 2)
				check(u.getRed() < 10 && u.getGreen() < 10 && u.getBlue() < 10, "tiled texture: an unmapped tile reads zero (tier 2)");
			else
				printf("INFO: tiled resources tier %d: what an unmapped tile reads is undefined, not checked\n", tiledTier);
		}
		if (tiledRemapTile >= 0)
		{
			u32 m[3]; sortedRGB(tilePixel(tiledRemapTile), m);
			const video::SColor u = tilePixel(tiledUnmapTile);
			printf("feature pixels: tiled remapped sorted (%u %u %u) unmapped again (%u %u %u)\n", m[0], m[1], m[2],
				u.getRed(), u.getGreen(), u.getBlue());
			check(near(m[0], 53, 67) && near(m[1], 113, 127) && near(m[2], 173, 187),
				"tiled texture: tile (1,1), unmapped in the first frame, shows its upload once mapped (60, 180, 120)");
			if (tiledTier >= 2)
				check(u.getRed() < 10 && u.getGreen() < 10 && u.getBlue() < 10, "tiled texture: tile (0,0) unmapped again reads zero (tier 2)");
		}
		if (vp0Tile >= 0)
		{
			const video::SColor left0 = tilePixel(vp0Tile, 8, 16);
			const video::SColor right0 = tilePixel(vp0Tile, 24, 16);
			const video::SColor left1 = tilePixel(vp1Tile, 8, 16);
			const video::SColor right1 = tilePixel(vp1Tile, 24, 16);
			printf("feature pixels: viewport0 left (%u) right (%u) viewport1 left (%u) right (%u)\n",
				left0.getRed(), right0.getRed(), left1.getRed(), right1.getRed());
			check(near(left0.getRed(), 40, 60) && right0.getRed() < 10, "setViewPorts: a plain draw fills viewport 0 (left half) only");
			check(left1.getRed() < 10 && near(right1.getRed(), 143, 163), "setViewPorts: SV_ViewportArrayIndex = 1 fills the right half only");
		}

		const video::SColor deferredRttPixel = shot->getPixel(620, 100);
		const video::SColor deferredRttClear = shot->getPixel(620, 80 + 44); // just below the 40x40 blit
		const video::SColor deferredPixel = shot->getPixel(620, 40);
		const video::SColor deferredOutside = shot->getPixel(620, 70);
		printf("deferred pixels: user rtt (%u %u %u) rtt clear (%u %u %u) default target (%u %u %u) outside (%u %u %u)\n",
			deferredRttPixel.getRed(), deferredRttPixel.getGreen(), deferredRttPixel.getBlue(),
			deferredRttClear.getRed(), deferredRttClear.getGreen(), deferredRttClear.getBlue(),
			deferredPixel.getRed(), deferredPixel.getGreen(), deferredPixel.getBlue(),
			deferredOutside.getRed(), deferredOutside.getGreen(), deferredOutside.getBlue());
		check(deferred && near(deferredRttPixel.getRed(), 80, 100) && near(deferredRttPixel.getGreen(), 80, 100) && near(deferredRttPixel.getBlue(), 80, 100),
			"deferred context: rectangle recorded on a worker thread into the user's RTT reaches the frame (grey 90)");
		// (620, 124) is below the 40x40 blit, so it shows the frame clear (40,40,80), not the RTT's.
		check(deferredRttClear.getRed() != 90 || deferredRttClear.getGreen() != 90, "deferred context: nothing drawn outside the RTT rectangle");
		if (!deferredSplices)
		{
			check(deferred && near(deferredPixel.getRed(), 80, 100) && near(deferredPixel.getGreen(), 80, 100) && near(deferredPixel.getBlue(), 80, 100),
				"deferred context: rectangle recorded into the built-in default target reaches the frame (grey 90)");
			check(deferredOutside.getRed() != 90 || deferredOutside.getGreen() != 90, "deferred context: nothing drawn outside the default-target rectangle");
		}

		io::path shotName = driverName;
		shotName += "Parity.png";
		driver->writeImageToFile(shot, shotName);
		shot->drop();
	}

	if (deferred)
	{
		deferredControl->waitForCompletion();
		deferred->drop();
	}

	if (fullQuadGrey) fullQuadGrey->drop();
	if (fullQuadHalfAlpha) fullQuadHalfAlpha->drop();
	if (leftQuadWhite) leftQuadWhite->drop();
	if (fullQuadRed) fullQuadRed->drop();
	if (sourceQuad) sourceQuad->drop();
	if (sliverQuad) sliverQuad->drop();
	if (fullQuadWhite) fullQuadWhite->drop();
	if (texel00Quad) texel00Quad->drop();
	if (tile11Quad) tile11Quad->drop();
	// The driver keeps its own reference while the tiled texture maps into the pool.
	if (tilePool) tilePool->drop();
	if (psCounter) psCounter->drop();
	if (streamMesh) streamMesh->drop();

	// ---------------- compute (Vulkan only: the shaders are pre-compiled SPIR-V) ----------------
	if (vulkan)
	{
		const u32 N = 256;
		video::IGPUProgrammingServices* gpu = driver->getGPUProgrammingServices();
		check(gpu != 0, "getGPUProgrammingServices");

		io::path addPath = shaderDir; addPath += "compute_add.spv";
		io::path boundPath = shaderDir; boundPath += "compute_bound.spv";
		io::path texPath = shaderDir; texPath += "compute_tex.spv";

		// Two-buffer dispatch: dst[i] = src[i] * scale + offset, the constants set by callback.
		struct SAddCallback : public video::IShaderConstantSetCallBack
		{
			virtual void OnSetConstants(video::IMaterialRendererServices* services, s32 userData)
			{
				const f32 scale = 2.0f;
				const f32 offset = 1.0f;
				const s32 scaleId = services->getComputeShaderConstantID("scale");
				const s32 offsetId = services->getComputeShaderConstantID("offset");
				check(scaleId >= 0 && offsetId >= 0, "getComputeShaderConstantID(scale/offset)");
				services->setComputeShaderConstant(scaleId, &scale, 1);
				services->setComputeShaderConstant(offsetId, &offset, 1);
			}
		};
		SAddCallback* addCallback = new SAddCallback();
		const s32 csAdd = gpu->addComputeShaderFromFile(addPath, "main", video::ECST_CS_5_0, addCallback);
		addCallback->drop();
		check(csAdd >= 0, "addComputeShaderFromFile(compute_add.spv)");

		scene::ComputeBuffer<f32>* src = new scene::ComputeBuffer<f32>();
		scene::ComputeBuffer<f32>* dst = new scene::ComputeBuffer<f32>();
		src->set_used(N);
		dst->set_used(N);
		for (u32 i = 0; i < N; ++i)
		{
			src->SetElement(i, (f32)i);
			dst->SetElement(i, 0.f);
		}

		if (csAdd >= 0)
		{
			video::SMaterial m;
			m.MaterialType = (video::E_MATERIAL_TYPE)csAdd;
			driver->setMaterial(m);
			driver->dispatchComputeShader(core::vector3d<u32>(N / 64, 1, 1), src, dst);
			dst->downloadFromGPU();
			bool ok = dst->getStructureCount() == N;
			for (u32 i = 0; ok && i < N; ++i)
				ok = (dst->getElement(i) == (f32)i * 2.0f + 1.0f);
			check(ok, "dispatchComputeShader result (src*2+1)");
		}

		// Slot-based dispatch: o[i] = (a[i] + b[i]) * k with k from the callback.
		struct SBoundCallback : public video::IShaderConstantSetCallBack
		{
			virtual void OnSetConstants(video::IMaterialRendererServices* services, s32 userData)
			{
				const f32 k = 0.5f;
				services->setComputeShaderConstant(services->getComputeShaderConstantID("k"), &k, 1);
			}
		};
		SBoundCallback* boundCallback = new SBoundCallback();
		const s32 csBound = gpu->addComputeShaderFromFile(boundPath, "main", video::ECST_CS_5_0, boundCallback);
		boundCallback->drop();
		check(csBound >= 0, "addComputeShaderFromFile(compute_bound.spv)");

		scene::ComputeBuffer<f32>* a = new scene::ComputeBuffer<f32>();
		scene::ComputeBuffer<f32>* b = new scene::ComputeBuffer<f32>();
		scene::ComputeBuffer<f32>* out = new scene::ComputeBuffer<f32>();
		a->set_used(N);
		b->set_used(N);
		out->set_used(N);
		for (u32 i = 0; i < N; ++i)
		{
			a->SetElement(i, (f32)i);
			b->SetElement(i, (f32)(3 * i));
			out->SetElement(i, -1.f);
		}

		if (csBound >= 0)
		{
			video::SMaterial m;
			m.MaterialType = (video::E_MATERIAL_TYPE)csBound;
			driver->setMaterial(m);
			driver->bindComputeBuffer(0, a, video::EHBT_SHADER_RESOURCE);
			driver->bindComputeBuffer(1, b, video::EHBT_SHADER_RESOURCE);
			driver->bindComputeBuffer(0, out, video::EHBT_COMPUTE);
			driver->dispatchComputeShaderBound(core::vector3d<u32>(N / 64, 1, 1));
			out->downloadFromGPU();
			bool ok = true;
			for (u32 i = 0; ok && i < N; ++i)
				ok = (out->getElement(i) == ((f32)i + (f32)(3 * i)) * 0.5f);
			check(ok, "dispatchComputeShaderBound result ((a+b)*k)");

			// Readback slots of the same result.
			std::vector<f32> readback(N, 0.f);
			check(driver->beginComputeReadback(out, 1), "beginComputeReadback");
			check(driver->tryReadComputeBuffer(out, 1, readback.data(), N * sizeof(f32), true), "tryReadComputeBuffer");
			check(readback[10] == (10.f + 30.f) * 0.5f, "readback content");

			// Indirect dispatch with the group count read from a GPU buffer.
			scene::ComputeBuffer<u32>* args = new scene::ComputeBuffer<u32>();
			args->set_used(3);
			args->SetElement(0, N / 64);
			args->SetElement(1, 1);
			args->SetElement(2, 1);
			args->setBufferFlags(video::EHBF_DRAW_INDIRECT_ARGS);
			for (u32 i = 0; i < N; ++i)
				out->SetElement(i, -1.f);
			out->setDirty();
			driver->dispatchComputeShaderIndirect(args, 0);
			out->downloadFromGPU();
			ok = true;
			for (u32 i = 0; ok && i < N; ++i)
				ok = (out->getElement(i) == ((f32)i + (f32)(3 * i)) * 0.5f);
			check(ok, "dispatchComputeShaderIndirect result");
			driver->unbindComputeResources();
			args->drop();
		}

		// Dispatch into the UAV texture, then read a texel back through lock().
		const s32 csTex = gpu->addComputeShaderFromFile(texPath, "main", video::ECST_CS_5_0, 0);
		check(csTex >= 0, "addComputeShaderFromFile(compute_tex.spv)");
		if (csTex >= 0 && uav)
		{
			video::SMaterial m;
			m.MaterialType = (video::E_MATERIAL_TYPE)csTex;
			driver->setMaterial(m);
			driver->dispatchComputeShaderToTexture(core::vector3d<u32>(8, 8, 1), src, uav);

			const f32* texels = static_cast<const f32*>(uav->lock(video::ETLM_READ_ONLY));
			check(texels != 0, "lock(UAV texture)");
			if (texels)
			{
				const u32 pitchFloats = uav->getPitch() / sizeof(f32);
				const f32* p = texels + 16 * pitchFloats + 32 * 4; // x = 32, y = 16
				check(p[0] == 0.5f && p[1] == 0.25f && p[2] == 1.0f && p[3] == 1.0f, "dispatchComputeShaderToTexture texel");
				uav->unlock();
			}
		}

		src->drop();
		dst->drop();
		a->drop();
		b->drop();
		out->drop();
	}

	device->drop();

	// ---------------- swapchain colour space ----------------
	// A second, small device with an sRGB-encoding back buffer: a clear to linear 128 (0.502) has to
	// come back encoded (~188) through the screenshot, which copies the raw bytes. Then a scRGB and
	// an HDR10 request, which either take or fall back to the default with a warning; both are valid,
	// the attribute says which. Colours encoded for the space obtained have to come back as the same
	// SDR screenshot in every case, before and after a resize.
	if (!skipped("colorspace"))
	{
		SIrrlichtCreationParameters srgbParams = params;
		srgbParams.WindowSize = core::dimension2d<u32>(320, 240);
		srgbParams.ColorSpace = ESCS_SRGB_LINEAR;
		IrrlichtDevice* srgbDevice = createDeviceEx(srgbParams);
		check(srgbDevice != 0, "createDeviceEx with ColorSpace = ESCS_SRGB_LINEAR");
		if (srgbDevice)
		{
			video::IVideoDriver* srgbDriver = srgbDevice->getVideoDriver();
			io::IAttributes& srgbAttrs = const_cast<io::IAttributes&>(srgbDriver->getDriverAttributes());
			check(srgbAttrs.getAttributeAsInt("SwapchainColorSpace") == (s32)ESCS_SRGB_LINEAR,
				"SwapchainColorSpace attribute reports ESCS_SRGB_LINEAR");
			bool framesOk = true;
			for (u32 i = 0; i < 3 && srgbDevice->run(); ++i)
			{
				framesOk = srgbDriver->beginScene(true, true, video::SColor(255, 128, 128, 128)) && framesOk;
				framesOk = srgbDriver->endScene() && framesOk;
			}
			check(framesOk, "sRGB swapchain: three frames rendered");
			video::IImage* srgbShot = srgbDriver->createScreenShot();
			check(srgbShot != 0, "createScreenShot on the sRGB swapchain");
			if (srgbShot)
			{
				const video::SColor c = srgbShot->getPixel(100, 100);
				printf("srgb swapchain: clear 128 reads back (%u %u %u)\n", c.getRed(), c.getGreen(), c.getBlue());
				check(near(c.getRed(), 182, 194) && near(c.getGreen(), 182, 194) && near(c.getBlue(), 182, 194),
					"sRGB swapchain: a linear clear of 128 is stored encoded (~188)");
				srgbShot->drop();
			}
			srgbDevice->drop();
		}

		const E_SWAPCHAIN_COLOR_SPACE hdrSpaces[2] = { ESCS_SCRGB_LINEAR, ESCS_HDR10_ST2084 };
		for (u32 s = 0; s < 2; ++s)
		{
			const char* spaceName = s ? "HDR10" : "scRGB";
			printf("---- %s swapchain ----\n", spaceName);
			SIrrlichtCreationParameters hdrParams = params;
			hdrParams.WindowSize = core::dimension2d<u32>(320, 240);
			hdrParams.ColorSpace = hdrSpaces[s];
			IrrlichtDevice* hdrDevice = createDeviceEx(hdrParams);
			check(hdrDevice != 0, "createDeviceEx with an HDR ColorSpace (obtained or fallen back)");
			if (!hdrDevice)
				continue;

			video::IVideoDriver* hdrDriver = hdrDevice->getVideoDriver();
			video::SDisplayColorInfo display;
			const bool displayKnown = hdrDriver->getDisplayColorInfo(display);
			printf("INFO: display known=%d supported=%d active=%d luminance min=%.4f max=%.1f full=%.1f sdrWhite=%.1f\n",
				(int)displayKnown, (int)display.HdrSupported, (int)display.HdrActive, display.MinLuminance,
				display.MaxLuminance, display.MaxFullFrameLuminance, display.SdrWhiteLuminance);
			check(display.SdrWhiteLuminance >= 80.f && (display.HdrSupported || !display.HdrActive), "getDisplayColorInfo is consistent");
			// Asking the system every time would take several seconds.
			const u32 queryStart = hdrDevice->getTimer()->getRealTime();
			bool sameAnswer = true;
			for (u32 i = 0; i < 10000; ++i)
			{
				video::SDisplayColorInfo again;
				sameAnswer = hdrDriver->getDisplayColorInfo(again) == displayKnown && again.HdrActive == display.HdrActive &&
					again.MaxLuminance == display.MaxLuminance && sameAnswer;
			}
			const u32 queryTime = hdrDevice->getTimer()->getRealTime() - queryStart;
			printf("INFO: 10000 getDisplayColorInfo calls in %u ms\n", queryTime);
			check(sameAnswer && queryTime < 1000, "getDisplayColorInfo can be called every frame");

			io::IAttributes& hdrAttrs = const_cast<io::IAttributes&>(hdrDriver->getDriverAttributes());
			const s32 obtained = hdrAttrs.getAttributeAsInt("SwapchainColorSpace");
			printf("INFO: %s swapchain requested, SwapchainColorSpace = %d (%s)\n", spaceName, obtained,
				obtained == (s32)hdrSpaces[s] ? "obtained" : "fell back to the default");
			check(obtained == (s32)hdrSpaces[s] || obtained == (s32)ESCS_SRGB_NONLINEAR,
				"the request ends in the HDR space or in the documented sRGB fallback");

			for (u32 pass = 0; pass < 2; ++pass)
			{
				if (pass)
					hdrDriver->OnResize(core::dimension2d<u32>(400, 300));
				checkEncodedFrames(hdrDevice, obtained, spaceName);
				check(hdrAttrs.getAttributeAsInt("SwapchainColorSpace") == obtained, "SwapchainColorSpace unchanged");

				if (obtained == (s32)ESCS_SCRGB_LINEAR)
				{
					video::IImage* raw = hdrDriver->createScreenShot(video::ECF_A16B16G16R16F);
					check(raw != 0 && raw->getColorFormat() == video::ECF_A16B16G16R16F, "createScreenShot(ECF_A16B16G16R16F) on scRGB");
					if (raw)
					{
						const core::dimension2d<u32> size = raw->getDimension();
						const u16* row = reinterpret_cast<const u16*>(static_cast<const u8*>(raw->lock()) + size.Height / 2 * raw->getPitch());
						// 0x4400 is 4.0 as a half: the highlight keeps its value above 1.
						check(row[size.Width * 3 / 4 * 4] >= 0x4400, "the float screenshot keeps the highlight above 1.0");
						raw->unlock();
						raw->drop();
					}
				}
			}
			hdrDevice->drop();
		}

		// The same changes on a running device: between two scenes, where the result is known at once,
		// and inside one, where endScene() applies it. A driver may refuse, and then keeps its space.
		printf("---- runtime colour space changes ----\n");
		SIrrlichtCreationParameters runtimeParams = params;
		runtimeParams.WindowSize = core::dimension2d<u32>(320, 240);
		IrrlichtDevice* runtimeDevice = createDeviceEx(runtimeParams);
		check(runtimeDevice != 0, "createDeviceEx for runtime colour space changes");
		if (runtimeDevice)
		{
			video::IVideoDriver* runtimeDriver = runtimeDevice->getVideoDriver();
			io::IAttributes& runtimeAttrs = const_cast<io::IAttributes&>(runtimeDriver->getDriverAttributes());
			check(runtimeDriver->getSwapchainColorSpace() == ESCS_SRGB_NONLINEAR, "the default colour space is ESCS_SRGB_NONLINEAR");
			checkEncodedFrames(runtimeDevice, ESCS_SRGB_NONLINEAR, "default");

			const E_SWAPCHAIN_COLOR_SPACE changes[8] = { ESCS_SCRGB_LINEAR, ESCS_SRGB_NONLINEAR, ESCS_HDR10_ST2084, ESCS_SCRGB_LINEAR,
				ESCS_SRGB_LINEAR, ESCS_HDR10_ST2084, ESCS_HDR10_ST2084, ESCS_SRGB_NONLINEAR };
			for (u32 i = 0; i < 8; ++i)
			{
				const bool insideScene = i % 2 != 0;
				const E_SWAPCHAIN_COLOR_SPACE before = runtimeDriver->getSwapchainColorSpace();
				if (insideScene)
					runtimeDriver->beginScene(true, true, video::SColor(255, 0, 0, 0));
				const bool accepted = runtimeDriver->setSwapchainColorSpace(changes[i]);
				if (insideScene)
				{
					check(runtimeDriver->getSwapchainColorSpace() == before, "a change inside a scene waits for endScene()");
					check(runtimeDriver->endScene(), "endScene() applying a colour space change");
				}
				const E_SWAPCHAIN_COLOR_SPACE now = runtimeDriver->getSwapchainColorSpace();
				printf("INFO: change %d -> %d %s: %s, now %d\n", (int)before, (int)changes[i], insideScene ? "inside a scene" : "between scenes",
					accepted ? "accepted" : "refused", (int)now);
				check(now == changes[i] || now == before, "the colour space asked for, or the previous one");
				check(insideScene || accepted == (now == changes[i]), "setSwapchainColorSpace() between scenes reports the outcome");
				check(runtimeAttrs.getAttributeAsInt("SwapchainColorSpace") == (s32)now, "the attribute follows the change");
				checkEncodedFrames(runtimeDevice, now, "after the change");
			}
			runtimeDevice->drop();
		}
	}

	if (!skipped("defaulttarget"))
		checkDefaultTarget(params);

	printf("%s PARITY CHECK %s (%d failures)\n", driverName, failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
