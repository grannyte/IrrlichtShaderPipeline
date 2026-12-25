// Textures that are not a plain 2D image: cube and cube array targets, target mip chains, volumes.
#define VS_SHAPES \
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n" \
	"struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n" \
	"cbuffer PSParams : register(b0) { float4 sel; };\n" \
	"SamplerState smp : register(s0);\n" \
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.uv = i.uv; return o; }\n"
static const char* kCubeSample = VS_SHAPES
	"TextureCube tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleLevel(smp, sel.xyz, sel.w); }\n";
static const char* kCubeArraySample = VS_SHAPES
	"TextureCubeArray tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleLevel(smp, float4(sel.xyz, sel.w), 0); }\n";
static const char* kLodSample = VS_SHAPES
	"Texture2D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleLevel(smp, sel.xy, sel.w); }\n";
static const char* kVolumeSample = VS_SHAPES
	"Texture3D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Load(int4(sel)); }\n";
static const char* kVolumeRed = VS_SHAPES
	"Texture3D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Load(int4(sel)).rrrr; }\n";
static const char* kVolumeFill =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWTexture3D<float4> target : register(u0);\n"
	"[numthreads(4, 4, 4)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ target[id] = float4(200.0, amount + id.z * 8.0, 10.0, 255.0) / 255.0; }\n";

static f32 gSel[4];
struct SSel : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setPixelShaderConstant(s->getPixelShaderConstantID("sel"), gSel, 4);
	}
};

static void shapeChecks(video::IVideoDriver* d)
{
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	SSel* sel = new SSel();
	auto material = [&](const char* source)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, sel, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	};
	const s32 cubeMat = material(kCubeSample), cubeArrayMat = material(kCubeArraySample), lodMat = material(kLodSample),
		volumeMat = material(kVolumeSample), redMat = material(kVolumeRed);
	SAmount* amount = new SAmount();
	const s32 fillMat = gpu->addComputeShader(kVolumeFill, "main", video::ECST_CS_5_0, amount);
	amount->drop();
	check(cubeMat >= 0 && cubeArrayMat >= 0 && lodMat >= 0 && volumeMat >= 0 && redMat >= 0 && fillMat >= 0, "shape materials");

	const core::dimension2d<u32> size(32, 32);
	auto grey = [](u32 g) { return video::SColor(255, g, g, g); };
	video::ITexture* out = d->addRenderTargetTexture(size, "shapeOut", video::ECF_A8R8G8B8);
	video::ITexture* cube = d->addRenderTargetTexture(size, "cubeRt", video::ECF_A8R8G8B8, 1, 0, 6, video::ETT_CUBE, 0);
	video::ITexture* cubes = d->addRenderTargetTexture(size, "cubesRt", video::ECF_A8R8G8B8, 1, 0, 12, video::ETT_CUBE_ARRAY);
	video::ITexture* mips = d->addRenderTargetTexture(size, "mipRt", video::ECF_A8R8G8B8, 1, 0, 1, video::ETT_2D, 4);
	video::ITexture* flatRt = d->addRenderTargetTexture(size, "flatRt", video::ECF_A8R8G8B8, 1, 0, 1, video::ETT_2D, 1);
	video::ITexture* volume = d->addUAVTexture3D(core::vector3d<u32>(16, 16, 8), "volume", video::ECF_A8R8G8B8, 3);
	video::ITexture* halfVolume = d->addUAVTexture3D(core::vector3d<u32>(16, 8, 4), "halfVolume", video::ECF_A16B16G16R16F);
	core::array<video::IImage*> images;
	for (u32 i = 0; i < 5; ++i)
	{
		images.push_back(d->createImage(video::ECF_A8R8G8B8, core::dimension2d<u32>(8, 8)));
		images[i]->fill(grey(40 + 30 * i));
	}
	video::ITexture* stack = d->addTextureArray(images, video::ETT_3D, "imageVolume");
	for (u32 i = 0; i < images.size(); ++i)
		images[i]->drop();
	check(cube && cube->getTextureType() == video::ETT_CUBE && cube->hasMipMaps() && cube->isRenderTarget(), "cube target with a mip chain");
	check(cubes && cubes->getTextureType() == video::ETT_CUBE_ARRAY && !cubes->hasMipMaps(), "cube array target");
	check(mips && mips->hasMipMaps() && flatRt && !flatRt->hasMipMaps(), "2D target with and without a mip chain");
	check(volume && volume->getTextureType() == video::ETT_3D && volume->isUnorderedAccess() && volume->hasMipMaps(), "volume UAV texture");
	check(halfVolume && !halfVolume->hasMipMaps(), "half float volume UAV texture");
	check(stack && stack->getTextureType() == video::ETT_3D, "volume from images");
	if (!cube || !cubes || !mips || !volume || !halfVolume || !stack || !out)
		return;

	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 200);
	auto probe = [&](s32 type, video::ITexture* texture, f32 x, f32 y, f32 z, f32 w)
	{
		gSel[0] = x; gSel[1] = y; gSel[2] = z; gSel[3] = w;
		d->setRenderTarget(out, true, true, grey(0));
		video::SMaterial m = flat(type);
		m.setTexture(0, texture);
		m.TextureLayer[0].TrilinearFilter = true;
		m.UseMipMaps = true;
		d->setMaterial(m);
		d->drawMeshBuffer(quad);
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		return texel(out);
	};
	auto dispatch = [&](video::ITexture* target, u32 mip, u32 value, u32 x, u32 y, u32 z)
	{
		gAmount = value;
		d->setMaterial(flat(fillMat));
		d->bindComputeTexture(0, target, true, mip);
		d->dispatchComputeShaderBound(core::vector3d<u32>(x, y, z));
		d->unbindComputeResources();
	};
	const f32 dirs[6][3] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };

	for (u32 frame = 0; frame < 2; ++frame)
	{
		if (!d->beginScene(true, true, grey(10)))
		{
			check(false, "beginScene (shapes)");
			break;
		}
		// Cube faces, sampled at the base and from the regenerated chain.
		for (u32 face = 0; face < 6; ++face)
			d->setRenderTargetSlice(cube, face, true, grey(20 + 30 * face + frame));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		cube->regenerateMipMapLevels();
		for (u32 face = 0; face < 6; ++face)
		{
			const long want = 20 + 30 * face + frame;
			const long base = probe(cubeMat, cube, dirs[face][0], dirs[face][1], dirs[face][2], 0);
			check(close(base, want), "cube face", base, want);
			const long small = probe(cubeMat, cube, dirs[face][0], dirs[face][1], dirs[face][2], 3);
			check(close(small, want), "cube face, level 3", small, want);
		}
		// Only the slices asked for are regenerated.
		d->setRenderTargetSlice(cube, 2, true, grey(210));
		d->setRenderTargetSlice(cube, 3, true, grey(220));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		cube->regenerateMipMapLevels(2, 1);
		long got = probe(cubeMat, cube, 0, 1, 0, 3);
		check(close(got, 210), "regenerated slice", got, 210);
		got = probe(cubeMat, cube, 0, -1, 0, 3);
		check(close(got, 110 + frame), "slice outside the range keeps its chain", got, 110 + frame);
		got = probe(cubeMat, cube, 0, -1, 0, 0);
		check(close(got, 220), "and its new base", got, 220);
		// A cube bound whole is drawn into face 0.
		d->setRenderTarget(cube, true, true, grey(0));
		fill(quad, 66);
		d->setMaterial(flat(video::EMT_SOLID));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		got = probe(cubeMat, cube, 1, 0, 0, 0);
		check(got == 0, "a cube bound as a plain target is cleared", got, 0);

		for (u32 slice = 0; slice < 12; ++slice)
			d->setRenderTargetSlice(cubes, slice, true, grey(10 + 20 * slice));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		for (u32 slice = 0; slice < 12; slice += 5)
		{
			got = probe(cubeArrayMat, cubes, dirs[slice % 6][0], dirs[slice % 6][1], dirs[slice % 6][2], (f32)(slice / 6));
			check(close(got, 10 + 20 * slice), "cube array slice", got, 10 + 20 * slice);
		}

		// A target with a chain: rendered into, regenerated, sampled at a level past its end.
		d->setRenderTarget(mips, true, true, grey(150 + frame));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		mips->regenerateMipMapLevels();
		d->setRenderTarget(mips, true, true, grey(30));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		got = probe(lodMat, mips, .5f, .5f, 0, 0);
		check(close(got, 30), "target level 0 after a new pass", got, 30);
		got = probe(lodMat, mips, .5f, .5f, 0, 3);
		check(close(got, 150 + frame), "target level 3 from before it", got, 150 + frame);
		got = probe(lodMat, mips, .5f, .5f, 0, 9);
		check(close(got, 150 + frame), "the last level answers past the end", got, 150 + frame);

		// Volumes: each level written on its own, read back at two depths.
		dispatch(volume, 0, 20 + frame, 4, 4, 2);
		dispatch(volume, 1, 90 + frame, 2, 2, 1);
		dispatch(volume, 2, 160 + frame, 1, 1, 1);
		dispatch(halfVolume, 0, 50, 4, 2, 1);
		got = probe(volumeMat, volume, 15, 15, 7, 0);
		check(close(got, 20 + frame + 56), "volume level 0", got, 20 + frame + 56);
		got = probe(volumeMat, volume, 7, 7, 3, 1);
		check(close(got, 90 + frame + 24), "volume level 1", got, 90 + frame + 24);
		got = probe(volumeMat, volume, 3, 3, 1, 2);
		check(close(got, 160 + frame + 8), "volume level 2", got, 160 + frame + 8);
		got = probe(redMat, volume, 1, 1, 1, 0);
		check(close(got, 200), "volume red channel", got, 200);
		got = probe(volumeMat, halfVolume, 15, 7, 3, 0);
		check(close(got, 74), "half float volume", got, 74);
		for (u32 z = 0; z < 5; z += 2)
		{
			got = probe(volumeMat, stack, 4, 4, (f32)z, 0);
			check(close(got, 40 + 30 * z), "volume from images, slice", got, 40 + 30 * z);
		}
		check(d->endScene(), "endScene (shapes)");
	}
	const u8* p = d->getDriverType() == video::EDT_VULKAN ? static_cast<const u8*>(volume->lock(video::ETLM_READ_ONLY, 1)) : 0;
	if (p)
	{
		const u8* texel = p + volume->getPitch() * 8 * 2 + 4; // slice 2 of an 8x8x4 level
		check(texel[0] == 200 && close(texel[1], 91 + 16) && texel[2] == 10, "locked volume level, red first", texel[1], 91 + 16);
		volume->unlock();
	}
	sel->drop();
	quad->drop();
}
