// Command ordering check: every result has to be what an immediate context would give, i.e. each
// upload, dispatch, copy and readback takes effect exactly where it was issued.
//   driverChecks.exe [vulkan|d3d11|d3d12] [devices|materials|capabilities|state|formats|draws|buffers|bindless|transfers|presentation|sharing|transient|mesh|views|constants|fixedfunction|window], see README.md
#include <irrlicht.h>
#include <IDeferredContext.h>
#include <ComputeBuffer.h>
#include <CMeshBuffer.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdio.h>
#include <string.h>
#include <string>
#include <thread>
#include <vector>
#include <functional>

using namespace irr;

static int failures = 0;
extern volatile long gProgress;
#include <dxgi1_3.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#undef small
static ID3D12InfoQueue* gQueue = 0;
static UINT64 gQueueRead = 0;
static void newMessages()
{
	for (; gQueue && gQueueRead < gQueue->GetNumStoredMessages(); ++gQueueRead)
	{
		SIZE_T bytes = 0;
		gQueue->GetMessage(gQueueRead, 0, &bytes);
		std::vector<char> storage(bytes);
		D3D12_MESSAGE* message = (D3D12_MESSAGE*)storage.data();
		if (SUCCEEDED(gQueue->GetMessage(gQueueRead, message, &bytes)) && message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING &&
			!strstr(message->pDescription, "Ignoring InitialState"))
			printf("D3D12 message here: %.700s\n", message->pDescription);
	}
}
static void check(bool ok, const char* what, long got = 0, long want = 0)
{
	newMessages();
	++gProgress;
	printf("%s: %s", ok ? "PASS" : "FAIL", what);
	if (!ok)
	{
		printf(" (got %ld, want %ld)", got, want);
		++failures;
	}
	printf("\n");
}

static const char* kFlat =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kTextured =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
	"Texture2D tex : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.uv = i.uv; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Sample(smp, i.uv); }\n";
// Adds a per-dispatch constant to every element.
static const char* kAdd =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { data[id.x] += amount; }\n";
// Appends one texel (as 0..255) at the slot given by the constant.
static const char* kSample =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"Texture2D tex : register(t0);\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { data[amount] = (uint)(tex.Load(int3(5, 5, 0)).g * 255.0 + 0.5); }\n";

// Fills a UAV texture with amount / 255.
static const char* kFillTexture =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWTexture2D<float4> target : register(u0);\n"
	"[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { target[id.xy] = (amount / 255.0).xxxx; }\n";
#define VS_FLAT \
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n" \
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n" \
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
// Grey from a structured buffer read in the vertex stage, plus an unbound one in the pixel stage.
static const char* kBufferRead =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"StructuredBuffer<uint> values : register(t2);\n"
	"StructuredBuffer<uint> nothing : register(t5);\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = (values[3] / 255.0).xxxx; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col + nothing[1]; }\n";
static const char* kPixelUav = VS_FLAT
	"RWStructuredBuffer<uint> count : register(u1);\n"
	"RWTexture2D<float4> target : register(u2);\n"
	"float4 psMain(VSOut i) : SV_Target { uint old; InterlockedAdd(count[2], 1, old); target[uint2(i.pos.xy)] = i.col * 0.5; return i.col; }\n";
static const char* kPixelAppend = VS_FLAT
	"AppendStructuredBuffer<uint> list : register(u1);\n"
	"float4 psMain(VSOut i) : SV_Target { if (i.pos.x < 4.0) list.Append((uint)i.pos.y); return i.col; }\n";
static const char* kBlockArray = VS_FLAT
	"struct S { float4 v; };\n"
	"ConstantBuffer<S> parts[3] : register(b0);\n"
	"float4 psMain(VSOut i) : SV_Target { return parts[0].v + parts[1].v + parts[2].v; }\n";
static const char* kPushConstant = VS_FLAT
	"struct P { float4 low; float4 high; };\n"
	"[[vk::push_constant]] P push;\n"
	"float4 psMain(VSOut i) : SV_Target { return push.low + push.high; }\n";

struct SParts : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		const char* names[3] = { "v", "parts[1].v", "parts[2].v" };
		for (u32 i = 0; i < 3; ++i)
		{
			const f32 v[4] = { (10 << i) / 255.f, (10 << i) / 255.f, (10 << i) / 255.f, 0.f };
			s->setPixelShaderConstant(s->getPixelShaderConstantID(names[i]), v, 4);
		}
	}
};
struct SPush : public video::IShaderConstantSetCallBack
{
	f32 Grey;
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		const f32 low[4] = { 5 / 255.f, 5 / 255.f, 5 / 255.f, 0.f }, high[4] = { Grey, Grey, Grey, 1.f };
		s->setPixelShaderConstant(s->getPixelShaderConstantID("low"), low, 4);
		s->setPixelShaderConstant(s->getPixelShaderConstantID("high"), high, 4);
	}
};

static u32 gAmount = 0;
struct SAmount : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setComputeShaderConstant(s->getComputeShaderConstantID("amount"), &gAmount, 1);
	}
};

static video::SMaterial flat(s32 type)
{
	video::SMaterial m;
	m.MaterialType = (video::E_MATERIAL_TYPE)type;
	m.Lighting = false;
	m.ZBuffer = video::ECFN_DISABLED;
	m.ZWriteEnable = false;
	m.BackfaceCulling = false;
	return m;
}

typedef scene::CMeshBuffer<video::S3DVertex> Mesh;
static void fill(Mesh* mb, u32 grey)
{
	const video::SColor c(255, grey, grey, grey);
	const f32 x[4] = { -1, -1, 1, 1 }, y[4] = { -1, 1, 1, -1 };
	const bool fresh = mb->getVertexBuffer(0)->getVertexCount() == 0;
	for (u32 i = 0; i < 4; ++i)
	{
		const video::S3DVertex v(x[i], y[i], 0.5f, 0, 0, 1, c, x[i] * .5f + .5f, y[i] * .5f + .5f);
		if (fresh)
			mb->getVertexBuffer(0)->addVertex(&v);
		else
			static_cast<video::S3DVertex*>(mb->getVertexBuffer(0)->getVertices())[i] = v;
	}
	if (fresh)
	{
		const u16 idx[6] = { 0, 1, 2, 0, 2, 3 };
		for (u32 i = 0; i < 6; ++i)
			mb->getIndexBuffer()->addIndex(idx[i]);
	}
	mb->setDirty();
}

static long texel(video::ITexture* t, u32 x = 5)
{
	const u8* p = static_cast<const u8*>(t->lock(video::ETLM_READ_ONLY));
	if (!p)
		return -1;
	const long g = p[t->getPitch() * 5 + x * 4 + 1]; // green: the same byte in RGBA and BGRA
	t->unlock();
	return g;
}

static void setTexture(video::ITexture* t, u32 grey)
{
	u8* p = static_cast<u8*>(t->lock(video::ETLM_WRITE_ONLY));
	if (!p)
		return;
	for (u32 y = 0; y < t->getSize().Height; ++y)
		memset(p + y * t->getPitch(), (int)grey, t->getSize().Width * 4);
	t->unlock();
}

static bool close(long a, long b) { return a >= b - 1 && a <= b + 1; }

//! IRR_TEST_CACHE=<folder> gives every device a pipeline cache; the second time all is loaded or prepared.
static IrrlichtDevice* createCheckDevice(const SIrrlichtCreationParameters& params)
{
	SIrrlichtCreationParameters all = params;
	if (const char* folder = getenv("IRR_TEST_CACHE"))
		if (!all.PipelineCacheDirectory.size())
			all.PipelineCacheDirectory = folder;
	return createDeviceEx(all);
}
#define createDeviceEx createCheckDevice

#include "deferred.inl"
#include "shapes.inl"
#include "samplers.inl"
#include "limits.inl"
#include "draw2d.inl"
#include "layout.inl"
#include "cache.inl"
#include "shadercache.inl"
#include "adapter.inl"
#include "sm6.inl"
#include "windowmode.inl"
#include "features.inl"
#include "materials.inl"
#include "capabilities.inl"
#include "state.inl"
#include "formats.inl"
#include "draws.inl"
#include "buffers.inl"
#include "queues.inl"
#include "transfers.inl"
#include "presentation.inl"
#include "sharing.inl"
#include "raster.inl"
#include "renderpass.inl"
#include "transient.inl"
#include "mesh.inl"
#include "views.inl"
#include "bindless.inl"
#include "ray.inl"
#include "raypipe.inl"
#include "threads.inl"
#include "constants.inl"
#include "fixedfunction.inl"

int main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	const auto begin = std::chrono::steady_clock::now();
	const char* name = argc > 1 ? argv[1] : "vulkan";
	SIrrlichtCreationParameters params;
	params.DriverType = !strcmp(name, "d3d11") ? video::EDT_DIRECT3D11 : !strcmp(name, "d3d12") ? video::EDT_DIRECT3D12 : video::EDT_VULKAN;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true;
	params.LoggingLevel = ELL_WARNING;
	params.PreferShaderModel6 = getenv("IRR_TEST_SM6") != 0;
	if (argc > 2 && !strcmp(argv[2], "window"))
	{
		windowModeChecks(params.DriverType);
		printf("%s WINDOW CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "materials"))
	{
		materialChecks(params.DriverType);
		printf("%s MATERIAL CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "capabilities"))
	{
		capabilityChecks(params.DriverType);
		printf("%s CAPABILITY CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "state"))
	{
		stateChecks(params.DriverType, false);
		stateChecks(params.DriverType, true);
		printf("%s STATE CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "formats"))
	{
		formatChecks(params.DriverType, false);
		formatChecks(params.DriverType, true);
		printf("%s FORMAT CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "draws"))
	{
		drawChecks(params.DriverType, false);
		drawChecks(params.DriverType, true);
		printf("%s DRAW CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "buffers"))
	{
		bufferRefusals();
		bufferChecks(params.DriverType, false);
		bufferChecks(params.DriverType, true);
		printf("%s BUFFER CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "bindless"))
	{
		bindlessRefusals();
		bindlessChecks(params.DriverType, false);
		if (params.DriverType != video::EDT_DIRECT3D11)
			bindlessChecks(params.DriverType, true);
		printf("%s BINDLESS CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "queues"))
	{
		queueChecks(params.DriverType);
		printf("%s QUEUE CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "transfers"))
	{
		transferChecks(params.DriverType, false);
		transferChecks(params.DriverType, true);
		printf("%s TRANSFER CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "presentation"))
	{
		presentationChecks(params.DriverType);
		printf("%s PRESENTATION CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "sharing"))
	{
		sharingChecks(params.DriverType);
		printf("%s SHARING CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "raster"))
	{
		rasterChecks(params.DriverType);
		printf("%s RASTER CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures != 0;
	}
	if (argc > 2 && !strcmp(argv[2], "renderpass"))
	{
		renderPassChecks(params.DriverType, false);
		renderPassChecks(params.DriverType, true);
		printf("%s RENDER PASS CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "transient"))
	{
		transientChecks(params.DriverType, false);
		transientChecks(params.DriverType, true);
		printf("%s TRANSIENT CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "mesh"))
	{
		meshChecks(params.DriverType);
		printf("%s MESH CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "views"))
	{
		viewsChecks(params.DriverType, false);
		viewsChecks(params.DriverType, true);
		printf("%s VIEW CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "ray"))
	{
		rayChecks(params.DriverType);
		printf("%s RAY CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "raypipe"))
	{
		pipeChecks(params.DriverType);
		printf("%s RAY PIPELINE CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "threads"))
	{
		threadChecks(params.DriverType);
		printf("%s THREAD CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "constants"))
	{
		constantChecks(params.DriverType);
		printf("%s CONSTANT CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[2], "fixedfunction"))
	{
		fixedFunctionChecks(params.DriverType);
		printf("%s FIXED FUNCTION CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	if (argc > 2) // the checks that create devices of their own, as a process beside the others
	{
		cacheChecks(params.DriverType);
		shaderCacheChecks(params.DriverType);
		adapterChecks(params.DriverType);
		multisampledTargetChecks(params.DriverType);
		shaderModel6Checks(params.DriverType);
		tiledLifetimeChecks(params.DriverType);
		printf("%s DEVICE CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return 1;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	video::IVertexDescriptor* standard = d->getVertexDescriptor(0);
	if (params.DriverType == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	const auto t0 = std::chrono::steady_clock::now();

	const s32 flatMat = gpu->addHighLevelShaderMaterial(kFlat, "vsMain", video::EVST_VS_4_0, kFlat, "psMain", video::EPST_PS_4_0,
		0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	const s32 texMat = gpu->addHighLevelShaderMaterial(kTextured, "vsMain", video::EVST_VS_4_0, kTextured, "psMain", video::EPST_PS_4_0,
		0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	SAmount* cb = new SAmount();
	const s32 addMat = gpu->addComputeShader(kAdd, "main", video::ECST_CS_5_0, cb);
	const s32 sampleMat = gpu->addComputeShader(kSample, "main", video::ECST_CS_5_0, cb);
	const s32 fillMat = gpu->addComputeShader(kFillTexture, "main", video::ECST_CS_5_0, cb);
	cb->drop();
	const bool vulkan = params.DriverType == video::EDT_VULKAN;
	auto graphics = [&](const char* source, video::IShaderConstantSetCallBack* callback)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, callback, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	};
	STint* tintCallback = new STint();
	const s32 tintMat = graphics(kTint, tintCallback);
	check(tintMat >= 0, "material with a constant");
	SParts* partsCallback = new SParts();
	SPush* pushCallback = new SPush();
	const bool pixelUavs = d->queryFeature(video::EVDF_PIXEL_SHADER_UAV);
	const s32 uavMat = pixelUavs ? graphics(kPixelUav, 0) : -1, appendMat = pixelUavs ? graphics(kPixelAppend, 0) : -1;
	check(!pixelUavs || (uavMat >= 0 && appendMat >= 0), "materials with pixel-stage UAVs");
	const s32 bufferMat = vulkan ? graphics(kBufferRead, 0) : -1, arrayMat = vulkan ? graphics(kBlockArray, partsCallback) : -1,
		pushMat = vulkan ? graphics(kPushConstant, pushCallback) : -1;
	if (vulkan)
		check(bufferMat >= 0 && arrayMat >= 0 && pushMat >= 0, "materials with graphics-stage buffers, block arrays, push constants");
	check(flatMat >= 0 && texMat >= 0 && addMat >= 0 && sampleMat >= 0, "materials");

	const core::dimension2d<u32> size(32, 32);
	video::ITexture* a = d->addRenderTargetTexture(size, "a", video::ECF_A8R8G8B8);
	video::ITexture* b = d->addRenderTargetTexture(size, "b", video::ECF_A8R8G8B8);
	video::ITexture* c = d->addRenderTargetTexture(size, "c", video::ECF_A8R8G8B8);
	video::ITexture* e = d->addRenderTargetTexture(size, "e", video::ECF_A8R8G8B8);
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	video::ITexture* t = d->addTexture(size, "t", video::ECF_A8R8G8B8);
	setTexture(t, 30);
	video::ITexture* uav = d->addUAVTexture(size, "uav", video::ECF_A32B32G32R32F);
	video::ITexture* uavFresh = d->addUAVTexture(size, "uavFresh", video::ECF_A32B32G32R32F);
	video::ITexture* uavPixel = pixelUavs ? d->addUAVTexture(size, "uavPixel", video::ECF_A32B32G32R32F) : 0;

	typedef scene::ComputeBuffer<u32> Buffer;
	auto makeBuffer = [](u32 n)
	{
		Buffer* buffer = new Buffer();
		buffer->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
		buffer->setHardwareMappingHint(scene::EHM_DYNAMIC); // D3D11 maps every other hint to a usage that refuses a UAV
		buffer->set_used(n);
		for (u32 i = 0; i < n; ++i)
			buffer->SetElement(i, 0);
		return buffer;
	};
	auto add = [&](Buffer* buffer, u32 amount)
	{
		gAmount = amount;
		d->setMaterial(flat(addMat));
		d->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
		d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		d->unbindComputeResources();
	};
	auto sample = [&](video::ITexture* texture, Buffer* buffer, u32 slot)
	{
		gAmount = slot;
		d->setMaterial(flat(sampleMat));
		d->bindComputeTexture(0, texture, false);
		d->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
		d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		d->unbindComputeResources();
	};
	auto grey = [](u32 g) { return video::SColor(255, g, g, g); };
	Mesh* quad = new Mesh(standard);
	auto draw = [&](Mesh* mb, s32 type, video::ITexture* tex)
	{
		video::SMaterial m = flat(type);
		m.setTexture(0, tex);
		d->setMaterial(m);
		d->drawMeshBuffer(mb);
	};

	// ---- outside a scene
	Buffer* outside = makeBuffer(16);
	const auto s0 = std::chrono::steady_clock::now();
	for (u32 i = 1; i <= 600; ++i)
		add(outside, i);
	const auto s1 = std::chrono::steady_clock::now();
	outside->downloadFromGPU();
	check(outside->getElement(7) == 600 * 601 / 2, "600 dispatches outside a scene, a constant each", outside->getElement(7), 600 * 601 / 2);
	printf("INFO: 600 dispatches recorded in %.1f ms\n", std::chrono::duration<double, std::milli>(s1 - s0).count());

	device->run();
	Buffer* inside = makeBuffer(16);
	Buffer* samples = makeBuffer(16);
	Buffer* async = makeBuffer(16);
	Buffer* values = makeBuffer(16);
	Buffer* counted = makeBuffer(16);
	Buffer* counter = makeBuffer(4);
	counter->setBufferFlags(video::EHBF_DRAW_INDIRECT_ARGS); // D3D11 copies no counter into a structured buffer
	Buffer* appended = makeBuffer(256);
	appended->setBufferFlags(video::EHBF_COMPUTE_APPEND);
	u32 countedBefore = 0;
	u32 readback[16] = {};
	for (u32 frame = 0; frame < 3; ++frame)
	{
		device->run();
		if (!d->beginScene(true, true, grey(10)))
		{
			check(false, "beginScene");
			break;
		}
		const bool report = frame == 1;
		#define CHECK(cond, what, got, want) do { const long g = (got); if (report || !(cond)) check(cond, what, g, want); } while (0)

		// A readback in the middle of the frame sees the clears issued before it, not those after.
		d->setRenderTarget(a, true, true, grey(50));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		CHECK(close(g, 50), "readback after a clear, mid-frame", texel(a), 50);
		d->setRenderTarget(a, true, true, grey(90));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		CHECK(close(g, 90), "readback after a second clear", texel(a), 90);

		// A dispatch reads what was rendered before it, although the target is redrawn afterwards.
		d->setRenderTarget(b, true, true, grey(60));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		sample(b, samples, 0);
		d->setRenderTarget(b, true, true, grey(120));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		sample(b, samples, 1);
		samples->downloadFromGPU();
		CHECK(close(g, 60), "dispatch between two passes on one target: first", samples->getElement(0), 60);
		CHECK(close(g, 120), "dispatch between two passes on one target: second", samples->getElement(1), 120);

		// Geometry rewritten between two draws.
		fill(quad, 70 + frame);
		d->setRenderTarget(a, true, true, grey(0));
		draw(quad, flatMat, 0);
		d->setRenderTarget(b, true, true, grey(0));
		fill(quad, 170 + frame);
		draw(quad, flatMat, 0);
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		CHECK(close(g, 70 + frame), "draw before a vertex update keeps the old vertices", texel(a), 70 + frame);
		CHECK(close(g, 170 + frame), "draw after a vertex update has the new ones", texel(b), 170 + frame);

		// A texture rewritten between two draws; the update lands inside an open pass.
		setTexture(t, 40 + frame);
		d->setRenderTarget(a, true, true, grey(0));
		draw(quad, texMat, t);
		d->setRenderTarget(b, true, true, grey(0));
		setTexture(t, 140 + frame);
		draw(quad, texMat, t);
		setTexture(t, 240);
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		CHECK(close(g, 40 + frame), "draw before a texture update keeps the old texels", texel(a), 40 + frame);
		CHECK(close(g, 140 + frame), "draw after a texture update has the new ones", texel(b), 140 + frame);

		// A copy between two passes.
		d->setRenderTarget(a, true, true, grey(33));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		d->copyTexture(c, a);
		d->setRenderTarget(a, true, true, grey(99));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		CHECK(close(g, 33), "copyTexture takes the source as it was", texel(c), 33);

		// A pass interrupted by a dispatch and a readback goes on where it was: no clear, same viewport.
		d->setRenderTarget(e, true, true, grey(20));
		d->setViewPort(core::rect<s32>(0, 0, 16, 32));
		add(inside, 0);
		inside->downloadFromGPU();
		fill(quad, 200);
		draw(quad, flatMat, 0);
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		{
			const u8* p = static_cast<const u8*>(e->lock(video::ETLM_READ_ONLY));
			const long left = p ? p[e->getPitch() * 5 + 5 * 4 + 1] : -1, right = p ? p[e->getPitch() * 5 + 25 * 4 + 1] : -1;
			e->unlock();
			CHECK(close(g, 200), "interrupted pass: drawn half", left, 200);
			CHECK(close(g, 20), "interrupted pass: untouched half keeps its clear, viewport kept", right, 20);
		}

		// Textures sampled in whatever state the last use left them.
		fill(quad, 200);
		auto unset = [&] { d->setRenderTarget((video::ITexture*)0, false, false, grey(0)); };
		d->setRenderTarget(a, true, true, grey(50));
		draw(quad, texMat, a);
		unset();
		CHECK(g == 0, "a target sampled while it is bound reads zero", texel(a), 0);
		d->setRenderTarget(a, true, true, grey(77));
		d->setRenderTarget(b, true, true, grey(0));
		draw(quad, texMat, a);
		unset();
		CHECK(close(g, 77), "and its content once it is not", texel(b), 77);
		d->setRenderTarget(b, true, true, grey(90));
		draw(quad, texMat, 0);
		unset();
		CHECK(g == 255, "an unset layer reads white in a user shader", texel(b), 255);
		gAmount = 110 + frame;
		d->setMaterial(flat(fillMat));
		d->bindComputeTexture(0, uav, true);
		d->setRenderTarget(b, true, true, grey(0));
		d->setMaterial(flat(fillMat));
		d->dispatchComputeShaderBound(core::vector3d<u32>(4, 4, 1));
		d->unbindComputeResources();
		draw(quad, texMat, uav);
		unset();
		CHECK(close(g, 110 + frame), "a UAV texture sampled by the draw after the dispatch", texel(b), 110 + frame);
		d->setRenderTarget(b, true, true, grey(90));
		draw(quad, texMat, uavFresh);
		unset();
		CHECK(g == 0, "a UAV texture nobody wrote yet reads zero", texel(b), 0);

		if (vulkan)
		{
			// A buffer filled by a dispatch in the middle of the pass, read by the vertex stage.
			d->setRenderTarget(b, true, true, grey(0));
			for (u32 i = 0; i < 16; ++i)
				values->SetElement(i, 20);
			values->setDirty();
			add(values, 40 + frame);
			d->bindComputeBuffer(2, values, video::EHBT_SHADER_RESOURCE);
			draw(quad, bufferMat, 0);
			add(values, 1);
			d->unbindComputeResources();
			unset();
			CHECK(close(g, 60 + frame), "a structured buffer in the vertex stage", texel(b), 60 + frame);
		}
		if (pixelUavs)
		{
			// Pixel-stage UAVs: what they wrote is there for a dispatch, a sample and a readback.
			d->setRenderTarget(b, true, true, grey(0));
			CHECK(!g, "a UAV slot below the render targets is refused", (long)d->bindPixelShaderBuffer(0, counted), 0);
			d->bindPixelShaderBuffer(1, counted);
			d->bindPixelShaderTexture(2, uavPixel);
			draw(quad, uavMat, 0);
			draw(quad, uavMat, 0);
			d->unbindPixelShaderResources();
			d->setRenderTarget(a, true, true, grey(0));
			draw(quad, texMat, uavPixel);
			unset();
			add(counted, 1);
			counted->downloadFromGPU();
			CHECK(g == 2 * 32 * 32 + 1, "atomics of two pixel-stage draws and a dispatch", (long)(counted->getElement(2) - countedBefore), 2 * 32 * 32 + 1);
			countedBefore = counted->getElement(2);
			CHECK(close(g, 100), "a texture written by the pixel stage, sampled by the next pass", texel(a), 100);
			CHECK(close(g, 200), "and the target drawn at the same time", texel(b), 200);

			d->setRenderTarget(b, true, true, grey(0));
			d->bindPixelShaderBuffer(1, appended);
			d->resetStructureCount(appended, 0); // of a bound buffer only, on D3D11
			draw(quad, appendMat, 0);
			d->unbindPixelShaderResources();
			unset();
			d->copyStructureCount(counter, 0, appended);
			counter->downloadFromGPU();
			CHECK(g == 4 * 32, "an append buffer in the pixel stage counts", counter->getElement(0), 4 * 32);
			appended->downloadFromGPU();
			long sum = 0;
			for (u32 i = 0; i < 4 * 32; ++i)
				sum += appended->getElement(i);
			CHECK(g == 4 * 31 * 32 / 2, "and holds what was appended", sum, 4 * 31 * 32 / 2);
		}
		if (vulkan)
		{
			d->setRenderTarget(b, true, true, grey(0));
			draw(quad, arrayMat, 0);
			unset();
			CHECK(close(g, 70), "an array of constant buffers", texel(b), 70);
			pushCallback->Grey = 60 / 255.f;
			d->setRenderTarget(b, true, true, grey(0));
			draw(quad, pushMat, 0);
			pushCallback->Grey = 160 / 255.f;
			d->setRenderTarget(a, true, true, grey(0));
			draw(quad, pushMat, 0);
			unset();
			CHECK(close(g, 65), "push constants", texel(b), 65);
			CHECK(close(g, 165), "push constants of a second draw", texel(a), 165);
		}

		// Many dispatches in one frame, each with its own constant; the CPU rewrites the buffer between.
		for (u32 i = 0; i < 16; ++i)
			inside->SetElement(i, 1000);
		inside->setDirty();
		for (u32 i = 1; i <= 300; ++i)
			add(inside, i);
		inside->downloadFromGPU();
		CHECK(g == 1000 + 300 * 301 / 2, "300 dispatches in a frame after a CPU rewrite", inside->getElement(3), 1000 + 300 * 301 / 2);

		// An asynchronous readback holds the value at the time it was queued.
		if (frame == 0)
		{
			add(async, 5);
			check(d->beginComputeReadback(async, 0), "beginComputeReadback in a frame");
			add(async, 7);
			if (params.DriverType == video::EDT_VULKAN)
				check(!d->tryReadComputeBuffer(async, 0, readback, sizeof(readback), false), "not ready while its frame is still being recorded");
		}

		// Resources that die in the frame that used them.
		for (u32 i = 0; i < 20; ++i)
		{
			Mesh* shortLived = new Mesh(standard);
			fill(shortLived, 80);
			video::ITexture* temp = d->addTexture(core::dimension2d<u32>(16, 16), "temp", video::ECF_A8R8G8B8);
			setTexture(temp, 80);
			d->setRenderTarget(c, true, true, grey(0));
			draw(shortLived, texMat, temp);
			d->setMaterial(flat(flatMat));
			shortLived->drop();
			d->removeTexture(temp);
			Buffer* gone = makeBuffer(16);
			add(gone, 1);
			gone->drop();
		}
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		CHECK(close(g, 80), "resources dropped right after use", texel(c), 80);
		check(d->endScene(), "endScene");
	}

	bool ready = false;
	for (u32 i = 0; i < 200 && !ready; ++i)
	{
		ready = d->tryReadComputeBuffer(async, 0, readback, sizeof(readback), false);
		if (!ready)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	check(ready && readback[2] == 5, "asynchronous readback, polled: value as queued", readback[2], 5);
	async->downloadFromGPU();
	check(async->getElement(2) == 12, "and the later dispatch is in the buffer", async->getElement(2), 12);

	// Another thread creating textures and meshes while frames go on.
	if (params.DriverType == video::EDT_VULKAN)
	{
		std::atomic<bool> stop(false);
		std::atomic<u32> made(0);
		std::thread loader([&]
		{
			while (!stop && made < 400)
			{
				char n[32];
				sprintf_s(n, "load%u", (unsigned)made);
				Mesh* mb = new Mesh(standard);
				fill(mb, 10);
				d->createHardwareBuffer(mb->getVertexBuffer(0));
				mb->drop();
				++made;
			}
		});
		bool ok = true;
		for (u32 frame = 0; frame < 60 && ok; ++frame)
		{
			device->run();
			ok = d->beginScene(true, true, grey(10));
			fill(quad, 50 + frame);
			d->setRenderTarget(a, true, true, grey(0));
			draw(quad, flatMat, 0);
			d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
			if (frame % 10 == 0)
				ok = ok && close(texel(a), 50 + frame);
			ok = d->endScene() && ok;
		}
		stop = true;
		loader.join();
		printf("INFO: %u buffers created by the loader thread\n", (unsigned)made);
		check(ok && made > 0, "loader thread beside the frame loop");
	}

	shapeChecks(d);
	samplerChecks(d);
	limitChecks(d);
	layoutChecks(d);
	draw2dChecks(device, d);
	featureChecks(device, flatMat, texMat, addMat, uavMat);
	deferredChecks(device, params.DriverType, flatMat, addMat, tintMat, tintCallback);
	tintCallback->drop();
	printf("INFO: total %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
	quad->drop();
	outside->drop();
	inside->drop();
	samples->drop();
	async->drop();
	values->drop();
	counted->drop();
	appended->drop();
	counter->drop();
	partsCallback->drop();
	pushCallback->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	const auto t1 = std::chrono::steady_clock::now();
	device->drop();
	printf("INFO: device creation %.0f ms, teardown %.0f ms\n", std::chrono::duration<double, std::milli>(t0 - begin).count(),
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count());
	printf("%s ORDER CHECK %s (%d failures)\n", name, failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
