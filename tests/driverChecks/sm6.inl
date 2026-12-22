// SIrrlichtCreationParameters::PreferShaderModel6: DXIL where DXC takes the source, FXC where it does not.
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

static void shaderModel6Checks(video::E_DRIVER_TYPE type)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(96, 64);
	params.LoggingLevel = ELL_ERROR;
	params.PreferShaderModel6 = true;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device with PreferShaderModel6");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	// Every Vulkan device the checks run on has wave intrinsics.
	check(d->queryFeature(video::EVDF_SHADER_MODEL_6) == (type != video::EDT_DIRECT3D11), "EVDF_SHADER_MODEL_6");
	if (type != video::EDT_DIRECT3D11)
	{
		video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
		io::IAttributes& attributes = const_cast<io::IAttributes&>(d->getDriverAttributes());
		printf("INFO: int64=%d int16=%d\n", attributes.getAttributeAsBool("ShaderInt64"), attributes.getAttributeAsBool("ShaderInt16"));
		auto run = [&](const char* source, u32 constant, u32& first, u32& second)
		{
			SAmount* amount = new SAmount();
			const s32 kernel = gpu->addComputeShader(source, "main", video::ECST_CS_5_0, amount);
			amount->drop();
			scene::ComputeBuffer<u32>* out = layoutBuffer<u32>(4);
			for (u32 i = 0; i < 4; ++i)
				out->SetElement(i, 0);
			gAmount = constant;
			d->beginScene(true, true, video::SColor(255, 0, 0, 0));
			d->setMaterial(flat(kernel));
			d->bindComputeBuffer(0, out, video::EHBT_COMPUTE);
			d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
			d->unbindComputeResources();
			d->endScene();
			out->downloadFromGPU();
			first = out->getElement(0);
			second = out->getElement(1);
			out->drop();
			return kernel >= 0;
		};
		u32 a = 0, b = 0;
		check(run(kWave, 17, a, b), "a kernel with wave intrinsics compiles");
		check(a == 64 && b == 17, "and counts its threads", a, 64);
		if (type == video::EDT_DIRECT3D12 && attributes.getAttributeAsBool("ShaderInt16"))
		{
			check(run(kSmall, 5, a, b), "a kernel with 16 bit types compiles");
			check(a == 2 && b == 5, "and wraps at 16 bits", a, 2);
		}
		if (attributes.getAttributeAsBool("ShaderInt64"))
		{
			check(run(kLong, 3, a, b), "a kernel with 64 bit integers compiles");
			check(a == 3 << 8 && b == 0, "and shifts past 32 bits", a, 3 << 8);
		}
		const s32 old = gpu->addHighLevelShaderMaterial(kOldSampler, "vsMain", video::EVST_VS_2_0, kOldSampler, "psMain", video::EPST_PS_2_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
		check(old >= 0, "a Direct3D 9 style material falls back to FXC");
		const core::dimension2d<u32> size(32, 32);
		video::ITexture* target = d->addRenderTargetTexture(size, "sm6Out", video::ECF_A8R8G8B8);
		video::ITexture* source = d->addTexture(size, "sm6In", video::ECF_A8R8G8B8);
		setTexture(source, 200);
		Mesh* quad = new Mesh(d->getVertexDescriptor(0));
		fill(quad, 200);
		d->beginScene(true, true, video::SColor(255, 0, 0, 0));
		d->setRenderTarget(target, true, true, video::SColor(255, 0, 0, 0));
		video::SMaterial m = flat(old);
		m.setTexture(0, source);
		d->setMaterial(m);
		d->drawMeshBuffer(quad);
		d->setRenderTarget((video::ITexture*)0, false, false);
		d->endScene();
		check(close(texel(target), 100), "and draws", texel(target), 100);
		quad->drop();
		validationCheck(d);
	}
	device->drop();
}
