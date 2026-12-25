// SIrrlichtCreationParameters::PreferShaderModel6: wave intrinsics, 16 and 64 bit types,
// newer models. The same numbers on Direct3D 12 and Vulkan, whatever the size of a wave.
static const char* kWave =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ uint sum = WaveActiveSum(1); if (WaveIsFirstLane()) InterlockedAdd(outp[0], sum); if (id.x == 0) outp[1] = amount; }\n";
static const char* kSmall =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { uint16_t v = (uint16_t)(65535 + (amount - amount) + 3); float16_t f = (float16_t)amount;\n"
	"outp[0] = v; outp[1] = (uint)f; }\n";
static const char* kLong =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { uint64_t v = (uint64_t)amount << 40; outp[0] = (uint)(v >> 32); outp[1] = (uint)v; }\n";
static const char* kOldSampler =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
	"sampler2D tex : register(s0);\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.uv = i.uv; return o; }\n"
	"float4 psMain(VSOut i) : COLOR0 { return tex2D(tex, i.uv) * 0.5; }\n";

// Every lane knows how many come before it; the last one of a wave has the sum of the wave. 64 and 1 + .. + 64.
static const char* kPrefix =
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ const uint v = id.x + 1, before = WavePrefixSum(v), lanes = WaveActiveCountBits(true), place = WavePrefixCountBits(true);\n"
	"  if (before + v <= WaveActiveSum(v) && WavePrefixSum(1u) == place) InterlockedAdd(outp[0], 1);\n"
	"  if (place == lanes - 1) InterlockedAdd(outp[1], before + v); }\n";
static const char* kHalfBuffer =
	"struct Small { float16_t a; uint16_t b; float16_t2 c; };\n"
	"StructuredBuffer<Small> source : register(t0);\n"
	"RWStructuredBuffer<Small> outp : register(u0);\n"
	"[numthreads(4, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ Small s = source[id.x]; s.a = s.a * (float16_t)2.0 + s.c.x; s.b += (uint16_t)65535; s.c = s.c.yx; outp[id.x] = s; }\n";
static const char* kPackedDot =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { outp[0] = dot4add_u8packed(0x01020304, 0x05060708, amount); outp[1] = amount; }\n";
static const char* kWaveSizes =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[WaveSize(4, 128)] [numthreads(128, 1, 1)] void main() { InterlockedAdd(outp[0], WaveIsFirstLane() ? WaveActiveSum(1) : 0); outp[1] = amount; }\n";
// Quads of one color: the wave agrees, and the average is the color.
static const char* kPixelWaves =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { if (!WaveActiveAllTrue(i.col.g > 0.5)) return 0; return WaveActiveSum(i.col) / WaveActiveCountBits(true) * 0.5; }\n";

struct SSmall { u32 Words[2]; };

static void shaderModel6Checks(video::E_DRIVER_TYPE type)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(96, 64);
	params.LoggingLevel = ELL_ERROR;
	params.PreferShaderModel6 = false;
	IrrlichtDevice* device = createDeviceEx(params);
	if (device)
	{
		video::IVideoDriver* d = device->getVideoDriver();
		check(!d->queryFeature(video::EVDF_SHADER_MODEL_6) && !d->queryFeature(video::EVDF_SHADER_16BIT_TYPES), "no shader model 6 unless asked for");
		const long model = d->getDriverAttributes().getAttributeAsInt("ShaderModel");
		check(model == (type == video::EDT_DIRECT3D12 ? 51 : 50), "\"ShaderModel\" without it", model, 50);
		device->drop();
	}
	params.PreferShaderModel6 = true;
	params.DriverMultithreaded = true;
	device = createDeviceEx(params);
	check(device != 0, "device with PreferShaderModel6");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	io::IAttributes& attributes = const_cast<io::IAttributes&>(d->getDriverAttributes()); // the getters are not const
	const long model = attributes.getAttributeAsInt("ShaderModel");
	const bool small = d->queryFeature(video::EVDF_SHADER_16BIT_TYPES), wide = attributes.getAttributeAsBool("ShaderInt64");
	printf("INFO: shader model %ld, int64=%d, 16 bit types=%d\n", model, wide, small);
	check(d->queryFeature(video::EVDF_SHADER_MODEL_6) == (model >= 60), "EVDF_SHADER_MODEL_6 goes with \"ShaderModel\"");
	if (type == video::EDT_DIRECT3D11)
		check(model == 50 && !small, "shader model 5.0 on Direct3D 11", model, 50);
	else if (model < 60)
		printf("SKIP: no wave intrinsics on this device\n");
	else
	{
		video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
		video::IVideoDriver* context = d->createDeferredContext();
		video::IDeferredContext* control = context ? context->getDeferredContextControl() : 0;
		check(control && context->queryFeature(video::EVDF_SHADER_MODEL_6) && context->queryFeature(video::EVDF_SHADER_16BIT_TYPES) == small &&
			context->getDriverAttributes().getAttributeAsInt("ShaderModel") == model, "a deferred context says the same");
		scene::ComputeBuffer<SSmall>* in = layoutBuffer<SSmall>(4);
		// float16_t 1.5 and i, float16_t2(0.25, 3)
		for (u32 i = 0; i < 4; ++i)
		{
			const SSmall v = { { 0x3e00 | (i << 16), 0x3400 | (0x4200 << 16) } };
			in->SetElement(i, v);
		}
		u32 result[8];
		// Compiled once, run by the driver and then by a deferred context, with the same outcome.
		auto run = [&](const char* source, u32 constant, auto element)
		{
			typedef decltype(element) T;
			const u32 perElement = sizeof(T) / 4;
			memset(&element, 0, sizeof(element));
			SAmount* amount = new SAmount();
			const s32 kernel = gpu->addComputeShader(source, "main", video::ECST_CS_5_0, amount);
			amount->drop();
			bool same = kernel >= 0;
			for (u32 deferred = 0; deferred < (control ? 2u : 1u); ++deferred)
			{
				scene::ComputeBuffer<T>* out = layoutBuffer<T>(8 / perElement);
				for (u32 i = 0; i < 8 / perElement; ++i)
					out->SetElement(i, element);
				gAmount = constant;
				video::IVideoDriver* on = deferred ? context : d;
				if (deferred)
					control->beginRecording();
				d->beginScene(true, true, video::SColor(255, 0, 0, 0));
				on->setMaterial(flat(kernel));
				on->bindComputeBuffer(0, in, video::EHBT_SHADER_RESOURCE);
				on->bindComputeBuffer(0, out, video::EHBT_COMPUTE);
				on->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
				on->unbindComputeResources();
				if (deferred)
					d->executeDeferredContext(control);
				d->endScene();
				out->downloadFromGPU();
				u32 got[8];
				for (u32 i = 0; i < 8 / perElement; ++i)
				{
					const T value = out->getElement(i);
					memcpy(got + i * perElement, &value, sizeof(value));
				}
				same = same && (!deferred || !memcmp(got, result, sizeof(got)));
				memcpy(result, got, sizeof(got));
				if (deferred)
					control->waitForCompletion();
				out->drop();
			}
			return same;
		};
		check(run(kWave, 17, u32()), "a kernel with wave intrinsics");
		check(result[0] == 64 && result[1] == 17, "counts its threads", result[0], 64);
		check(run(kPrefix, 0, u32()), "a kernel with prefix sums");
		check(result[0] == 64 && result[1] == 2080, "adds them up", result[1], 2080);
		if (small)
		{
			check(run(kSmall, 5, u32()), "a kernel with 16 bit types");
			check(result[0] == 2 && result[1] == 5, "wraps at 16 bits", result[0], 2);
			check(run(kHalfBuffer, 0, SSmall()), "float16_t in a structured buffer");
			for (u32 i = 0; i < 4; ++i)
			{
				const u32 low = 0x4280 | (((i + 65535) & 0xffff) << 16), high = 0x4200 | (0x3400 << 16); // 3.25, i - 1, (3, 0.25)
				check(result[2 * i] == low && result[2 * i + 1] == high, "keeps its layout and its values", result[2 * i], low);
			}
		}
		else
			printf("SKIP: no 16 bit types on this device\n");
		if (wide)
		{
			check(run(kLong, 3, u32()), "a kernel with 64 bit integers");
			check(result[0] == 3 << 8 && result[1] == 0, "shifts past 32 bits", result[0], 3 << 8);
		}
		if (model >= 64)
		{
			check(run(kPackedDot, 9, u32()), "a kernel of shader model 6.4");
			check(result[0] == 70 + 9 && result[1] == 9, "takes the dot product of packed bytes", result[0], 79);
		}
		else
			printf("SKIP: no shader model 6.4 on this device\n");
		if (model >= 68)
		{
			check(run(kWaveSizes, 4, u32()), "a kernel of shader model 6.8");
			check(result[0] == 128 && result[1] == 4, "picks its wave size from a range", result[0], 128);
		}
		else
			printf("SKIP: no shader model 6.8 on this driver\n");

		auto material = [&](const char* source, video::E_VERTEX_SHADER_TYPE vs, video::E_PIXEL_SHADER_TYPE ps)
		{
			return gpu->addHighLevelShaderMaterial(source, "vsMain", vs, source, "psMain", ps,
				(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
		};
		const s32 old = material(kOldSampler, video::EVST_VS_2_0, video::EPST_PS_2_0);
		const s32 waves = material(kPixelWaves, video::EVST_VS_5_0, video::EPST_PS_5_0);
		check(old >= 0, "a Direct3D 9 style material still compiles");
		check(waves >= 0, "wave intrinsics in a pixel shader");
		const core::dimension2d<u32> size(32, 32);
		video::ITexture* target = d->addRenderTargetTexture(size, "sm6Out", video::ECF_A8R8G8B8);
		video::ITexture* source = d->addTexture(size, "sm6In", video::ECF_A8R8G8B8);
		setTexture(source, 200);
		Mesh* quad = new Mesh(d->getVertexDescriptor(0));
		fill(quad, 200);
		for (u32 pass = 0; pass < 2; ++pass)
		{
			d->beginScene(true, true, video::SColor(255, 0, 0, 0));
			d->setRenderTarget(target, true, true, video::SColor(255, 0, 0, 0));
			video::SMaterial m = flat(pass ? waves : old);
			m.setTexture(0, source);
			d->setMaterial(m);
			d->drawMeshBuffer(quad);
			d->setRenderTarget((video::ITexture*)0, false, false);
			d->endScene();
			check(close(texel(target), 100), pass ? "which average a color" : "and draws", texel(target), 100);
		}
		quad->drop();
		in->drop();
		if (context)
			context->drop();
		validationCheck(d);
	}
	device->drop();
}
