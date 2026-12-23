// SRenderPassDesc::ViewMask: one draw into several slices, with SV_ViewID in the shaders, which needs
// PreferShaderModel6. SRenderPassDesc::ShadingRateImage: a shading rate per tile. On the driver and again in a deferred
// context.
// A position through one of four matrices, given as rows; VIEW says which.
#define VIEWS_CASCADE(argument, VIEW) \
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n" \
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n" \
	"cbuffer Views : register(b0) { float4 rows[16]; float4 pick; };\n" \
	"VSOut vsMain(VSIn i" argument ") { VSOut o; const uint v = " VIEW "; const float4 p = float4(i.pos, 1.0); o.col = i.col;\n" \
	"	o.pos = float4(dot(p, rows[4 * v]), dot(p, rows[4 * v + 1]), dot(p, rows[4 * v + 2]), dot(p, rows[4 * v + 3])); return o; }\n" \
	"void psMain(VSOut i) { }\n"
static const char* kViewsCascades = VIEWS_CASCADE(", uint view : SV_ViewID", "view");
static const char* kViewsCascade = VIEWS_CASCADE("", "(uint)pick.x");
// The color of the vertex and 30 more per view, added by one stage or another.
#define VIEWS_MORE " + 30.0 * view / 255.0"
static const char* kViewsPixel = VS_FLAT
	"float4 psMain(VSOut i, uint view : SV_ViewID) : SV_Target { return i.col" VIEWS_MORE "; }\n";
static const char* kViewsGeometry = VS_FLAT
	"[maxvertexcount(3)]\n"
	"void gsMain(triangle VSOut input[3], uint view : SV_ViewID, inout TriangleStream<VSOut> stream)\n"
	"{ for (int k = 0; k < 3; ++k) { VSOut o = input[k]; o.col = o.col" VIEWS_MORE "; stream.Append(o); } }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kViewsDomain =
	"struct V { float3 pos : POSITION; float4 col : COLOR; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"struct F { float edge[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };\n"
	"V vsMain(V i) { return i; }\n"
	"F factors(InputPatch<V, 3> p) { F f; f.edge[0] = f.edge[1] = f.edge[2] = f.inside = 2; return f; }\n"
	"[domain(\"tri\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")] [outputcontrolpoints(3)] [patchconstantfunc(\"factors\")]\n"
	"V hsMain(InputPatch<V, 3> p, uint i : SV_OutputControlPointID) { return p[i]; }\n"
	"[domain(\"tri\")] VSOut dsMain(F f, float3 at : SV_DomainLocation, const OutputPatch<V, 3> p, uint view : SV_ViewID)\n"
	"{ VSOut o; o.pos = float4(p[0].pos * at.x + p[1].pos * at.y + p[2].pos * at.z, 1); o.col = p[0].col" VIEWS_MORE "; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
// How far the surface is in front of the depth of its own slice.
static const char* kViewsSoft = VS_FLAT
	"Texture2DArray<float> depth : register(t0);\n"
	"float4 psMain(VSOut i, uint view : SV_ViewID) : SV_Target { return (i.pos.z - depth.Load(int4(i.pos.xy, view, 0))).rrrr; }\n";
static const char* kViewsLayers = VS_FLAT
	"struct Out { float4 pos : SV_Position; float4 col : COLOR0; uint layer : SV_RenderTargetArrayIndex; };\n"
	"[maxvertexcount(3)]\n"
	"void gsMain(triangle VSOut input[3], inout TriangleStream<Out> stream)\n"
	"{ for (int k = 0; k < 3; ++k) { Out o; o.pos = input[k].pos; o.col = input[k].col; o.layer = 2; stream.Append(o); } }\n"
	"float4 psMain(Out i) : SV_Target { return i.col; }\n";
// The bits of four slices of 64 x 64.
static const char* kViewsBits =
	"Texture2DArray<float> tex : register(t0);\n"
	"RWStructuredBuffer<uint> bits : register(u0);\n"
	"[numthreads(8, 8, 4)] void main(uint3 id : SV_DispatchThreadID) { bits[(id.z * 64 + id.y) * 64 + id.x] = asuint(tex.Load(int4(id, 0))); }\n";

// 10 times the first texel of a rate image, and 7: 7 alone when it reads zero.
static const char* kViewsRateRead = VS_FLAT
	"Texture2D<uint> image : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return (image.Load(int3(0, 0, 0)) * 10 + 7).xxxx / 255.0; }\n";
// 2x2 in the left half of the image and 1x1 in the right one.
static const char* kViewsRateFill =
	"RWTexture2D<uint> image : register(u0);\n"
	"[numthreads(1, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ uint2 size; image.GetDimensions(size.x, size.y); const uint2 rate = id.x < size.x / 2 ? 2 : 1;\n"
	"	image[id.xy] = (uint)log2(rate.x) * 4 + (uint)log2(rate.y); }\n";

struct SViewsRows : public video::IShaderConstantSetCallBack
{
	f32 Rows[64], Pick[4];
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setVertexShaderConstant(s->getVertexShaderConstantID("rows"), Rows, 64);
		const s32 pick = s->getVertexShaderConstantID("pick");
		if (pick >= 0)
			s->setVertexShaderConstant(pick, Pick, 4);
	}
};

struct SViewsMaterials
{
	s32 Flat, NoColor, Cascades, Cascade, Pixel, Geometry, Domain, Soft, Layers, Capture, Bits, Show;
	SViewsRows* Rows;
	video::IVertexDescriptor* Captured;
};

//! The first `count` slices of a pass.
static video::SRenderPassTarget viewsTarget(video::ITexture* texture, u32 count, long clear = -1, u32 first = 0, u32 mip = 0)
{
	video::SRenderPassTarget target = passTarget(texture, mip, first, clear);
	target.SliceCount = count;
	return target;
}

//! Four shadow maps in one pass and in four.
static void viewsCascades(SStateTest& t, const SViewsMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(64, 64);
	static ITexture* maps[2];
	if (!t.Control)
		for (ITexture*& map : maps)
			map = t.D->addRenderTargetTexture(size, "viewsCascades", ECF_D32, 1, 0, 4, ETT_2D_ARRAY);
	check(maps[0] && maps[1], "views: shadow maps");
	if (!maps[0] || !maps[1])
		return;
	// Each cascade twice as close as the one before, turned a little, off its center.
	for (u32 v = 0; v < 4; ++v)
	{
		const f32 scale = .6f * (f32)(1 << v), c = scale * cosf(.3f * v), s = scale * sinf(.3f * v);
		const f32 rows[16] = { c, -s, .1f, .07f * v, s, c, -.2f, -.11f * v, .013f, .021f, .7f, .05f * v, 0, 0, 0, 1 };
		memcpy(mat.Rows->Rows + 16 * v, rows, sizeof(rows));
	}
	SMaterial m = flat(mat.Cascades);
	m.ZBuffer = ECFN_GREATER;
	m.ZWriteEnable = true;
	m.PolygonOffsetSlopeScale = 1.5f;
	auto scene = [&](s32 type)
	{
		m.MaterialType = (E_MATERIAL_TYPE)type;
		for (u32 i = 0; i < 12; ++i)
			t.rect(m, 0, -1 + .13f * i, -.7f + .14f * i, .1f + .37f * (i % 5) / 4, .75f - .09f * (i % 7));
	};
	t.frame(0, [&]
	{
		SRenderPassDesc desc;
		desc.DepthStencil = viewsTarget(maps[0], 4);
		desc.ClearDepth = true;
		desc.ViewMask = 15;
		check(t.On->setRenderPass(desc), "views: four cascades in one pass");
		scene(mat.Cascades);
		desc.ViewMask = 0;
		for (u32 v = 0; v < 4; ++v)
		{
			desc.DepthStencil = viewsTarget(maps[1], 1, -1, v);
			check(t.On->setRenderPass(desc), "views: one of them alone");
			mat.Rows->Pick[0] = (f32)v;
			scene(mat.Cascade);
		}
	});
	scene::ComputeBuffer<u32>* bits[2];
	for (u32 i = 0; i < 2; ++i)
		bits[i] = layoutBuffer<u32>(4 * 64 * 64);
	t.D->beginScene(true, true, SColor(0));
	for (u32 i = 0; i < 2; ++i)
	{
		t.D->setMaterial(flat(mat.Bits));
		t.D->bindComputeTexture(0, maps[i], false);
		t.D->bindComputeBuffer(0, bits[i], EHBT_COMPUTE);
		t.D->dispatchComputeShaderBound(core::vector3d<u32>(8, 8, 1));
		t.D->unbindComputeResources();
	}
	t.D->endScene();
	for (scene::ComputeBuffer<u32>* b : bits)
		b->downloadFromGPU();
	for (u32 v = 0; v < 4; ++v)
	{
		long differ = 0, drawn = 0, own = 0;
		for (u32 i = v * 4096; i < (v + 1) * 4096; ++i)
		{
			differ += bits[0]->getElement(i) != bits[1]->getElement(i);
			drawn += bits[0]->getElement(i) != 0;
			own += v && bits[0]->getElement(i) != bits[0]->getElement(i - 4096);
		}
		char text[96];
		sprintf_s(text, "%sviews: cascade %u, bit for bit", t.Prefix, v);
		check(!differ, text, differ);
		check(drawn > 500 && (!v || own > 500), "views: which has something in it, and nothing of the one before", drawn, own);
	}
	for (scene::ComputeBuffer<u32>* b : bits)
		b->drop();
}

static void viewsDrawing(SStateTest& t, const SViewsMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(16, 16);
	static ITexture *array, *chain, *depth, *cube, *volume, *other, *four;
	if (!t.Control)
	{
		array = t.D->addRenderTargetTexture(size, "viewsArray", ECF_A8R8G8B8, 1, 0, 6, ETT_2D_ARRAY);
		chain = t.D->addRenderTargetTexture(size, "viewsChain", ECF_A8R8G8B8, 1, 0, 4, ETT_2D_ARRAY, 2);
		depth = t.D->addRenderTargetTexture(size, "viewsDepth", ECF_D24S8, 1, 0, 4, ETT_2D_ARRAY);
		cube = t.D->addRenderTargetTexture(size, "viewsCube", ECF_A8R8G8B8, 1, 0, 6, ETT_CUBE);
		volume = t.D->addRenderTargetTexture(size, "viewsVolume", ECF_A8R8G8B8, 1, 0, 8, ETT_3D);
		other = t.D->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "viewsOther", ECF_A8R8G8B8);
		four = t.D->addRenderTargetTexture(size, "viewsFour", ECF_A8R8G8B8, 4, 0, 1);
	}
	check(array && chain && depth && cube && volume && other && four, "views: textures");
	if (!array || !chain || !depth || !cube || !volume || !other || !four)
		return;
	const SMaterial more = flat(mat.Pixel), plain = flat(mat.Flat);
	auto pass = [&](const SRenderPassTarget& color, u32 mask, bool withDepth = false, bool clearDepth = false)
	{
		SRenderPassDesc desc = passOf(color);
		desc.ViewMask = mask;
		if (withDepth)
			desc.DepthStencil = viewsTarget(depth, 4);
		desc.ClearDepth = desc.ClearStencil = clearDepth;
		check(t.On->setRenderPass(desc), "views: bound");
	};
	auto slices = [&](ITexture* texture, u32 x, std::initializer_list<long> want, const char* what, u32 mips = 1, u32 mip = 0)
	{
		u32 slice = 0;
		for (long grey : want)
		{
			char text[128];
			sprintf_s(text, "views: %s, slice %u", what, slice);
			t.expect(passTexel(texture, mips, mip, slice++, x), grey, text);
		}
	};
	const u32 L = 2, R = 12;

	t.frame(0, [&]
	{
		pass(viewsTarget(array, 6, 5), 0);
		pass(viewsTarget(array, 4, 10, 1), 15);
		t.rect(more, 40, -1, 0);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		t.rect(plain, 90, -1, 0);
	});
	slices(array, L, { 5, 40, 70, 100, 130, 5 }, "SV_ViewID counts from FirstSlice");
	slices(array, R, { 5, 10, 10, 10, 10, 5 }, "and the clear has the same slices");
	t.expect(t.P.at(L, 5), 90, "views: an ordinary target afterwards");
	t.expect(t.P.at(26, 5), 0, "views: and beside the draw");

	// ---- slices without a bit keep what they have, the depth as well
	t.frame(0, [&]
	{
		SMaterial deep = more;
		deep.ZBuffer = ECFN_GREATER;
		deep.ZWriteEnable = true;
		pass(viewsTarget(array, 4, 77), 15, true, true);
		t.rect(deep, 77, 0, 1, .9f);
		pass(viewsTarget(array, 4, 10), 5, true, true);
		t.rect(deep, 100, -1, 1, .5f);
		pass(viewsTarget(array, 4), 15, true);
		t.rect(deep, 150, 0, 1, .7f); // hidden where the depth was not cleared
	});
	slices(array, L, { 100, 77, 160, 77 }, "a mask with a gap draws beside it");
	slices(array, R, { 150, 77 + 30, 210, 77 + 90 }, "a mask with a gap leaves the depth beside it");
	t.frame(0, [&]
	{
		SMaterial deep = plain;
		deep.ZBuffer = ECFN_GREATER;
		deep.ZWriteEnable = true;
		pass(viewsTarget(array, 4, 10), 15, true, true);
		t.rect(deep, 30, -1, 1, .9f);
		pass(viewsTarget(array, 4), 10, true);
		t.On->clearZBuffer();
		pass(viewsTarget(array, 4), 15, true);
		t.rect(deep, 100, -1, 1, .5f);
	});
	slices(array, L, { 30, 100, 30, 100 }, "clearZBuffer() goes by the mask");
	for (u32 mask : { 3u, 6u }) // no gap, but fewer slices than the targets have
	{
		t.frame(0, [&]
		{
			SMaterial deep = plain;
			deep.ZBuffer = ECFN_GREATER;
			deep.ZWriteEnable = true;
			pass(viewsTarget(array, 4, 10), 15, true, true);
			t.rect(deep, 30, -1, 1, .9f);
			pass(viewsTarget(array, 4, 50), mask, true, true);
			pass(viewsTarget(array, 4), 15, true);
			t.rect(deep, 100, -1, 0, .5f);
		});
		slices(array, L, { mask & 1 ? 100 : 30, 100, mask & 4 ? 100 : 30, 30 }, "the depth cleared for some of the slices");
		slices(array, R, { mask & 1 ? 50 : 30, 50, mask & 4 ? 50 : 30, 30 }, "the color cleared for some of the slices");
	}

	// ---- every stage has SV_ViewID, and a material without it draws the same everywhere
	const io::IAttributes& attributes = t.D->getDriverAttributes();
	const bool geometry = attributes.getAttributeAsInt("MultiviewGeometry") != 0, tessellation = attributes.getAttributeAsInt("MultiviewTessellation") != 0;
	t.frame(0, [&]
	{
		pass(viewsTarget(array, 4, 10), 15);
		t.rect(plain, 50, -1, 0);
		SMaterial solid = plain;
		solid.MaterialType = EMT_SOLID;
		for (u32 i = 0; i < 3; ++i)
			t.On->setTransform(i == 0 ? ETS_WORLD : i == 1 ? ETS_VIEW : ETS_PROJECTION, core::IdentityMatrix);
		t.rect(solid, 60, 0, 1);
	});
	slices(array, L, { 50, 50, 50, 50 }, "a user material without SV_ViewID");
	slices(array, R, { 60, 60, 60, 60 }, "a built-in material");
	t.frame(0, [&]
	{
		pass(viewsTarget(array, 4, 200), 15, true, true);
		core::array<core::vector3df> volume;
		const f32 corners[6][2] = { { -1, -1 }, { -1, 1 }, { 0, 1 }, { -1, -1 }, { 0, 1 }, { 0, -1 } };
		for (const auto& c : corners)
			volume.push_back(core::vector3df(c[0], c[1], .3f));
		SMaterial floor = plain;
		floor.ZBuffer = ECFN_ALWAYS;
		floor.ZWriteEnable = true;
		t.rect(floor, 200);
		t.On->drawStencilShadowVolume(volume, true);
		const SColor half(128, 0, 0, 0);
		t.On->drawStencilShadow(true, half, half, half, half);
		const SColor white(255, 255, 255, 255);
		t.On->draw2DRectangle(core::rect<s32>(12, 0, 16, 16), white, white, white, white);
	});
	slices(array, L, { 100, 100, 100, 100 }, "a stencil shadow");
	slices(array, 9, { 200, 200, 200, 200 }, "beside the shadow");
	slices(array, 14, { 255, 255, 255, 255 }, "a 2D draw");
	const long left = 10;
	t.frame(0, [&] { pass(viewsTarget(array, 4, left), 15); t.rect(flat(mat.Geometry), 50); });
	slices(array, L, { geometry ? 50 : left, geometry ? 80 : left, geometry ? 110 : left, geometry ? 140 : left }, "a geometry shader");
	if (mat.Domain >= 0)
	{
		t.frame(0, [&] { pass(viewsTarget(array, 4, left), 15); t.rect(flat(mat.Domain), 50); });
		slices(array, L, { tessellation ? 50 : left, tessellation ? 80 : left, tessellation ? 110 : left, tessellation ? 140 : left }, "a domain shader");
	}
	if (!geometry || !tessellation)
		printf("SKIP: in views, no %s\n", geometry ? "tessellation" : tessellation ? "geometry shaders" : "geometry shaders and tessellation");

	// ---- other kinds of targets
	t.frame(0, [&]
	{
		pass(viewsTarget(chain, 4, 20, 0, 1), 15);
		t.rect(more, 40, -1, 0);
		pass(viewsTarget(cube, 6, 5), 0);
		pass(viewsTarget(cube, 4, 10, 2), 15);
		t.rect(more, 40, -1, 0);
	});
	t.frame(0, [&]
	{
		pass(viewsTarget(volume, 8, 5), 0);
		pass(viewsTarget(volume, 3, 10, 4), 5);
		t.rect(more, 40, -1, 0);
	});
	slices(chain, 1, { 40, 70, 100, 130 }, "a mip", 2, 1);
	slices(chain, 6, { 20, 20, 20, 20 }, "the clear of a mip", 2, 1);
	slices(cube, L, { 5, 5, 40, 70, 100, 130 }, "faces of a cube");
	slices(cube, R, { 5, 5, 10, 10, 10, 10 }, "the clear of faces");
	std::vector<u8> texels(16 * 16 * 8 * 4);
	STextureRegion whole(0, 0, 16, 16);
	whole.Depth = 8;
	t.D->beginScene(true, true, SColor(0));
	check(t.D->beginTextureReadback(volume, whole, 0), "views: a readback of the volume");
	t.D->endScene();
	check(t.D->tryReadTexture(volume, 0, texels.data(), (u32)texels.size(), true), "views: which arrives");
	const long inVolume[8] = { 5, 5, 5, 5, 40, 5, 100, 5 }, besideIt[8] = { 5, 5, 5, 5, 10, 5, 10, 5 };
	for (u32 z = 0; z < 8; ++z)
	{
		t.expect(texels[(z * 256 + L) * 4 + 1], inVolume[z], "views: slices of a volume");
		t.expect(texels[(z * 256 + R) * 4 + 1], besideIt[z], "views: the clear of a volume");
	}
	t.frame(0, [&]
	{
		pass(viewsTarget(four, 1, 10), 1);
		t.rect(more, 40, -1, 0);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		SMaterial show = flat(mat.Show);
		show.setTexture(0, four);
		t.rect(show, 255);
	});
	t.expect(t.P.at(5, 5), 40, "views: a single view, averaged from 4 samples");
	t.expect(t.P.at(26, 5), 10, "views: and its clear");

	// ---- the depth of each view, read while it is tested
	if (t.D->queryFeature(EVDF_READ_ONLY_DEPTH))
	{
		t.frame(0, [&]
		{
			SMaterial write = flat(mat.NoColor);
			write.ZBuffer = ECFN_ALWAYS;
			write.ZWriteEnable = true;
			for (u32 v = 0; v < 4; ++v)
			{
				SRenderPassDesc desc;
				desc.DepthStencil = viewsTarget(depth, 1, -1, v);
				desc.ClearDepth = true;
				t.On->setRenderPass(desc);
				t.rect(write, 0, -1, 1, .1f * (v + 1));
			}
			SRenderPassDesc desc = passOf(viewsTarget(array, 4, 10));
			desc.DepthStencil = viewsTarget(depth, 4);
			desc.ReadOnlyDepth = true;
			desc.ViewMask = 7;
			check(t.On->setRenderPass(desc), "views: with a read-only depth");
			SMaterial soft = flat(mat.Soft);
			soft.ZBuffer = ECFN_GREATER;
			soft.setTexture(0, depth);
			t.rect(soft, 0, -1, 1, .25f);
		});
		slices(array, L, { 38, 13, 10 }, "the depth of the view, tested and sampled");
	}

	// ---- what a mask rules out is left out, and the pass goes on
	t.frame(0, [&]
	{
		pass(viewsTarget(array, 4, 10), 15);
		t.rect(flat(mat.Layers), 200);
		t.rect(more, 40, -1, 0);
		t.On->setMaterial(plain);
	});
	slices(array, L, { 40, 70, 100, 130 }, "a pass that goes on behind a draw that is left out");
	slices(array, R, { 10, 10, 10, 10 }, "SV_RenderTargetArrayIndex is left out");
	{
		scene::CMeshBuffer<SCaptured>* stream = new scene::CMeshBuffer<SCaptured>(mat.Captured);
		stream->getVertexBuffer(0)->setBufferType(scene::EBT_STREAM);
		stream->getVertexBuffer(0)->setHardwareMappingHint(scene::EHM_DYNAMIC);
		const SCaptured zero = {};
		for (u32 i = 0; i < 6; ++i)
			stream->getVertexBuffer(0)->addVertex(&zero);
		stream->setDirty();
		t.frame(0, [&]
		{
			pass(viewsTarget(array, 4, 10), 15);
			t.On->setStreamOutputBuffer(stream->getVertexBuffer(0));
			t.rect(flat(mat.Capture), 200);
			t.On->setStreamOutputBuffer(0);
			t.rect(more, 40, -1, 0);
		});
		slices(array, L, { 40, 70, 100, 130 }, "a pass that goes on behind stream output that is left out");
		slices(array, R, { 10, 10, 10, 10 }, "stream output is left out");
		stream->drop();
	}

	// ---- across a submission and a dispatch in the middle of the pass
	if (!t.Control)
	{
		t.frame(0, [&]
		{
			pass(viewsTarget(array, 4, 10), 15);
			pass(viewsTarget(array, 4, 20), 5);
			t.rect(more, 40, -1, 0);
			texel(other);
			t.rect(more, 60, 0, 1);
		});
		slices(array, L, { 40, 10, 100, 10 }, "before a submission in the middle");
		slices(array, R, { 60, 10, 120, 10 }, "and after it");
	}
}

//! What counts and measures inside a pass with views, on the driver itself.
static void viewsQueries(SStateTest& t, const SViewsMaterials& mat, SRasterLog& log)
{
	using namespace video;
	ITexture* large = t.D->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "viewsLarge", ECF_A8R8G8B8, 1, 0, 4, ETT_2D_ARRAY);
	check(large != 0, "views: a larger target");
	if (!large)
		return;
	const SMaterial more = flat(mat.Pixel);
	auto views = [&](u32 mask) { SRenderPassDesc desc = passOf(viewsTarget(large, 4, 0)); desc.ViewMask = mask; return desc; };
	IVideoDriver::SPipelineStatistics stats;
	unsigned long long one = 0;
	for (u32 mask : { 1u, 15u, 5u })
	{
		bool counted = false, timed = false;
		u64 outer = 0, inner = 0;
		for (u32 i = 0; i < 8; ++i)
		{
			t.frame(0, [&]
			{
				t.D->beginTimer(3);
				t.On->setRenderPass(views(mask));
				t.rect(more, 40);
				t.D->beginTimer(7);
				t.rect(more, 50);
				t.D->endTimer(7);
				t.On->setRenderTarget(t.Target, false, false, SColor(0));
				t.D->endTimer(3);
			});
			counted = t.D->getPipelineStatistics(stats);
			timed = t.D->getTimerResult(3, outer) && t.D->getTimerResult(7, inner) && inner > 0 && outer >= inner;
		}
		if (mask == 1)
			one = stats.PixelShaderInvocations;
		const long share = one ? (long)(stats.PixelShaderInvocations * 100 / one) : 0, want = mask == 1 ? 100 : mask == 15 ? 400 : 200;
		printf("views 0x%x: %llu pixel shader invocations\n", mask, (unsigned long long)stats.PixelShaderInvocations);
		check(counted && one >= 2 * 65536 && one < 3 * 65536 && share > want - 3 && share < want + 3, "views: every view is counted", share, want);
		check(timed, "views: a timer inside the pass and one around it", (long)inner, (long)outer);
	}
	t.expect(passTexel(large, 1, 0, 2, 200), 110, "views: the counted picture");

	// ---- an occlusion query has one result, so it is left out
	if (t.D->queryFeature(EVDF_OCCLUSION_QUERY))
	{
		auto node = t.Device->getSceneManager()->addEmptySceneNode();
		scene::SMesh* mesh = new scene::SMesh();
		mesh->addMeshBuffer(t.Meshes[0]);
		t.D->addOcclusionQuery(node, mesh);
		mesh->drop();
		t.frame(0, [&]
		{
			t.On->setRenderPass(views(15));
			t.D->runOcclusionQuery(node, true);
			t.rect(more, 40);
		});
		check(log.count("runOcclusionQuery") == 1, "views: an occlusion query is refused", log.count("runOcclusionQuery"));
		t.expect(passTexel(large, 1, 0, 3, 200), 130, "views: and the pass goes on");
		t.D->removeOcclusionQuery(node);
		node->remove();
	}
	t.D->removeTexture(large);
}

//! A scene that ends inside a pass leaves nothing of the pass to the next one.
static void viewsUnfinished(SStateTest& t, const SViewsMaterials& mat, SRasterLog& log)
{
	using namespace video;
	const core::dimension2d<u32> size(32, 32);
	ITexture* depth = t.D->addRenderTargetTexture(size, "viewsEndDepth", ECF_D24S8, 1, 0, 2, ETT_2D_ARRAY);
	ITexture* color = t.D->addRenderTargetTexture(size, "viewsEnd", ECF_A8R8G8B8, 1, 0, 2, ETT_2D_ARRAY);
	check(depth && color, "views: targets of a scene that ends early");
	if (!depth || !color)
		return;
	SMaterial write = flat(mat.Flat);
	write.ZBuffer = ECFN_ALWAYS;
	write.ZWriteEnable = true;
	SMaterial test = flat(mat.Flat);
	test.ZBuffer = ECFN_GREATER;
	for (u32 kind = 0; kind < 2; ++kind) // a read-only depth, a mask
	{
		if (!t.D->queryFeature(kind ? EVDF_MULTIVIEW : EVDF_READ_ONLY_DEPTH))
			continue;
		t.Used = 0;
		t.D->beginScene(true, true, SColor(0));
		SRenderPassDesc desc = passOf(viewsTarget(color, kind + 1, 10));
		desc.DepthStencil = viewsTarget(depth, kind + 1);
		if (kind)
			desc.ViewMask = 3;
		else
			desc.ReadOnlyDepth = true;
		check(t.D->setRenderPass(desc), "views: a pass that the scene ends in");
		t.rect(flat(mat.Flat), 90);
		t.D->endScene();
		t.expect(passTexel(color, 1, 0, 0, 5), 90, "views: which is drawn");
		t.D->beginScene(true, true, SColor(0));
		t.rect(write, 50);
		desc = passOf(viewsTarget(color, 1, 10));
		desc.DepthStencil = viewsTarget(depth, 1);
		desc.ClearDepth = true;
		t.D->setRenderPass(desc);
		t.rect(write, 100, -1, 0, .8f);
		t.rect(test, 200, -1, 1, .5f);
		t.D->setRenderTarget((ITexture*)0, false, false, SColor(0));
		t.D->endScene();
		check(!log.count("read only is left out"), "views: a scene that ended in a pass does not keep the next from writing depth");
		t.expect(passTexel(color, 1, 0, 0, 5), 100, "views: and the pass after it does not either");
		t.expect(passTexel(color, 1, 0, 0, 26), 200, "views: the rest of it is drawn");
	}
}

static void viewsRefusals(IrrlichtDevice* device, SRasterLog& log, bool has)
{
	using namespace video;
	IVideoDriver* d = device->getVideoDriver();
	const core::dimension2d<u32> size(16, 16);
	ITexture* array = d->addRenderTargetTexture(size, "viewsRefused", ECF_A8R8G8B8, 1, 0, 40, ETT_2D_ARRAY);
	check(array != 0, "views: a target of 40 slices");
	d->beginScene(true, true, SColor(0));
	auto refused = [&](const SRenderPassDesc& desc, const char* line, const char* what)
	{
		const long before = log.count(line);
		check(!d->setRenderPass(desc) && log.count(line) == before + 1, what);
	};
	SRenderPassDesc desc = passOf(viewsTarget(array, 2));
	desc.ViewMask = 3;
	if (!has)
		refused(desc, "EVDF_MULTIVIEW", "views: refused without the feature");
	else
	{
		check(d->setRenderPass(desc), "views: a mask of two slices");
		desc.ViewMask = 4;
		refused(desc, "MaxViews", "views: a slice that is not a target");
		desc.Color[0].SliceCount = 0;
		const s32 most = d->getDriverAttributes().getAttributeAsInt("MaxViews");
		check(most >= 4 && most <= 32, "views: \"MaxViews\"", most, 4);
		desc.ViewMask = 1u << (most - 1);
		check(d->setRenderPass(desc), "views: the last view");
		if (most < 32)
		{
			desc.ViewMask = 1u << most;
			refused(desc, "MaxViews", "views: one past it");
		}
		SRenderPassDesc none;
		none.Size = size;
		none.ViewMask = 1;
		refused(none, "needs a target", "views: without a target");
	}
	d->setRenderTarget((ITexture*)0, false, false, SColor(0));
	d->endScene();
	d->removeTexture(array);
}

struct SRateMaterials
{
	s32 Flat, Position, Read, Fill;
};

static video::SRenderPassDesc ratePass(video::ITexture* color, video::ITexture* image)
{
	video::SRenderPassDesc desc = passOf(passTarget(color, 0, 0, 0));
	desc.ShadingRateImage = image;
	return desc;
}

//! The same rate for all of an image.
static void rateFill(video::IVideoDriver* d, video::ITexture* image, u8 rate)
{
	const core::dimension2d<u32> size = image->getSize();
	std::vector<u8> texels(size.Width * size.Height, video::getShadingRateTexel((video::E_SHADING_RATE)rate));
	check(d->updateTextureRegion(image, video::STextureRegion(0, 0, size.Width, size.Height), texels.data()), "rate image: updated");
}

static void rateDrawing(SStateTest& t, const SRateMaterials& mat)
{
	using namespace video;
	const io::IAttributes& attributes = t.D->getDriverAttributes();
	const u32 tile = attributes.getAttributeAsInt("ShadingRateTileSize"), allowed = attributes.getAttributeAsInt("ShadingRates");
	const core::dimension2d<u32> size(100, 60); // no multiple of a tile
	const core::dimension2d<u32> tiles((size.Width + tile - 1) / tile, (size.Height + tile - 1) / tile);
	static ITexture *color, *image, *second, *depth, *samples, *other;
	if (!t.Control)
	{
		color = t.D->addRenderTargetTexture(size, "rateColor", ECF_A8R8G8B8, 1, 0, 2, ETT_2D_ARRAY, 1);
		depth = t.D->addRenderTargetTexture(size, "rateDepth", ECF_D24S8);
		samples = t.D->addRenderTargetTexture(size, "rateSamples", ECF_A8R8G8B8, 4, 0, 1);
		other = t.D->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "rateOther", ECF_A8R8G8B8);
		image = t.D->addTexture(tiles, "rateImage", ECF_R8_UINT);
		second = t.D->addUAVTexture(core::dimension2d<u32>(tiles.Width + 3, tiles.Height + 1), "rateSecond", ECF_R8_UINT);
	}
	check(color && image && second && depth && samples && other, "rate image: textures");
	if (!color || !image || !second || !depth || !samples || !other)
		return;
	std::vector<u8> rates;
	for (u8 rate = ESR_1X1; rate <= ESR_4X4; ++rate)
		if (allowed & (1u << rate))
			rates.push_back(rate);
	auto inTile = [&](u32 x, u32 y) { return rates[(x + 3 * y) % rates.size()]; };
	// A rate per tile, written through lock() once and from then on by updateTextureRegion().
	auto pattern = [&](bool lock)
	{
		std::vector<u8> texels;
		for (u32 y = 0; y < tiles.Height; ++y)
			for (u32 x = 0; x < tiles.Width; ++x)
				texels.push_back(getShadingRateTexel((E_SHADING_RATE)inTile(x, y)));
		if (!lock)
		{
			t.D->updateTextureRegion(image, STextureRegion(0, 0, tiles.Width, tiles.Height), texels.data());
			return;
		}
		u8* p = static_cast<u8*>(image->lock(ETLM_WRITE_ONLY));
		check(p != 0, "rate image: lock");
		for (u32 y = 0; p && y < tiles.Height; ++y)
			memcpy(p + y * image->getPitch(), &texels[y * tiles.Width], tiles.Width);
		image->unlock();
	};
	SMaterial position = flat(mat.Position);
	// Green of the first pixel of a tile is 25, 50 or 100 for 1, 2 or 4 columns together, and alpha the same for the rows.
	auto expectTiles = [&](u8 material, bool withImage, const char* what, u32 slice = 0, u32 fromTile = 0)
	{
		long wrong = 0, got = 0, want = 0;
		for (u32 y = 0; y < tiles.Height; ++y)
			for (u32 x = fromTile; x < tiles.Width; ++x)
				for (u32 axis = 0; axis < 2; ++axis)
				{
					const u8 ofImage = withImage ? inTile(x, y) : (u8)ESR_1X1;
					const long expected = 25 * core::max_(kRasterRates[material][axis], kRasterRates[ofImage][axis]);
					const long value = passTexel(color, 1, 0, slice, x * tile, y * tile, axis ? 3 : 1);
					if (!close(value, expected) && !wrong++)
					{
						got = value;
						want = expected;
					}
				}
		char text[160];
		sprintf_s(text, "%srate image: %s, %ld tiles differ", t.Prefix, what, wrong);
		check(!wrong, text, got, want);
	};
	auto bind = [&](const SRenderPassDesc& desc) { check(t.On->setRenderPass(desc), "rate image: bound"); };

	pattern(!t.Control);
	t.frame(0, [&] { bind(ratePass(color, image)); t.rect(position, 0); });
	expectTiles(ESR_1X1, true, "a rate per tile");
	for (u8 rate : rates)
	{
		position.ShadingRate = rate;
		t.frame(0, [&] { bind(ratePass(color, image)); t.rect(position, 0); });
		char what[64];
		sprintf_s(what, "with a material of %u x %u", kRasterRates[rate][0], kRasterRates[rate][1]);
		expectTiles(rate, true, what);
	}
	position.ShadingRate = ESR_1X1;

	// ---- over and done with the pass
	t.frame(0, [&]
	{
		bind(ratePass(color, image));
		t.rect(position, 0);
		bind(ratePass(color, 0));
		t.rect(position, 0);
	});
	expectTiles(ESR_1X1, false, "a pass without one behind it");
	t.frame(0, [&]
	{
		position.ShadingRate = ESR_2X1;
		bind(ratePass(color, image));
		t.rect(position, 0);
		bind(ratePass(color, 0));
		t.rect(position, 0);
		position.ShadingRate = ESR_1X1;
	});
	expectTiles(ESR_2X1, false, "the rate of the material without one behind it");
	t.frame(0, [&]
	{
		bind(ratePass(color, image));
		t.rect(position, 0);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		t.rect(position, 0);
	});
	t.expect(t.P.at(0, 0), 25, "rate image: a target without a pass behind it");

	// ---- a depth buffer that is cleared again, and one that is read only
	if (t.D->queryFeature(EVDF_READ_ONLY_DEPTH))
	{
		t.frame(0, [&]
		{
			SRenderPassDesc desc = ratePass(color, image);
			desc.DepthStencil.Texture = depth;
			desc.ClearDepth = desc.ClearStencil = true;
			bind(desc);
			SMaterial write = flat(mat.Flat);
			write.ZBuffer = ECFN_ALWAYS;
			write.ZWriteEnable = true;
			t.rect(write, 0, -1, 1, .9f);
			t.On->clearZBuffer();
			desc.ClearDepth = desc.ClearStencil = false;
			desc.ReadOnlyStencil = true;
			bind(desc);
			t.rect(write, 0, -1, 1, .9f);
			t.On->clearZBuffer(); // the depth alone
			desc.ReadOnlyDepth = true;
			bind(desc);
			SMaterial tested = position;
			tested.ZBuffer = ECFN_GREATER;
			t.rect(tested, 0, -1, 1, .2f);
		});
		expectTiles(ESR_1X1, true, "with a depth buffer");
	}

	// ---- 2D draws belong to the pass
	t.frame(0, [&]
	{
		bind(ratePass(color, image));
		const SColor left(255, 0, 0, 0), right(255, 255, 255, 255);
		t.On->draw2DRectangle(core::rect<s32>(0, 0, 100, 60), left, right, left, right);
	});
	for (u32 x = 0; x < core::min_(tiles.Width, 4u); ++x)
	{
		const bool wide = kRasterRates[inTile(x, 0)][0] > 1;
		const long difference = passTexel(color, 1, 0, 0, x * tile + 1) - passTexel(color, 1, 0, 0, x * tile);
		check(wide ? difference == 0 : difference > 0, "rate image: of a 2D draw", difference, wide ? 0 : 2);
	}

	// ---- filled by a shader right in front of the pass, and larger than it needs to be
	const core::dimension2d<u32> all = second->getSize();
	auto fill = [&]
	{
		t.On->setMaterial(flat(mat.Fill));
		t.On->bindComputeTexture(0, second, true);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(all.Width, all.Height, 1));
		t.On->unbindComputeResources();
	};
	auto expectHalves = [&](const char* what, u32 slice = 0)
	{
		char text[128];
		sprintf_s(text, "rate image: %s, left", what);
		t.expect(passTexel(color, 1, 0, slice, 0), 50, text);
		sprintf_s(text, "rate image: %s, right", what);
		t.expect(passTexel(color, 1, 0, slice, all.Width / 2 * tile), 25, text);
	};
	t.frame(0, [&] { fill(); bind(ratePass(color, second)); t.rect(position, 0); });
	expectHalves("filled by a dispatch");
	rateFill(t.D, second, ESR_1X1);
	t.frame(0, [&]
	{
		bind(ratePass(color, second));
		t.rect(position, 0);
		fill(); // in the middle of the pass, for the draws that follow
		t.rect(position, 0);
	});
	expectHalves("filled by a dispatch in the middle of the pass");

	// ---- a draw can not read what the pass takes its rates from
	rateFill(t.D, second, ESR_1X2);
	SMaterial read = flat(mat.Read);
	read.setTexture(0, second);
	t.frame(0, [&]
	{
		bind(ratePass(color, second));
		t.rect(read, 0, -1, 0);
		bind(ratePass(color, 0));
	});
	t.expect(passTexel(color, 1, 0, 0, 5), 0, "rate image: the clear of a pass that follows");
	t.frame(0, [&]
	{
		SRenderPassDesc desc = ratePass(color, second);
		bind(desc);
		t.rect(read, 0, -1, 0);
		desc.ShadingRateImage = 0;
		desc.Color[0].Clear = false;
		bind(desc);
		t.rect(read, 0, 0, 1);
	});
	t.expect(passTexel(color, 1, 0, 0, 5), 7, "rate image: reads 0 in its own pass");
	t.expect(passTexel(color, 1, 0, 0, 95), 17, "rate image: and what it holds in the next");

	// ---- multisampled, and several slices
	t.frame(0, [&]
	{
		bind(ratePass(samples, image));
		t.rect(position, 0);
		check(t.On->setRenderPass(ratePass(color, 0)), "rate image: behind a multisampled pass");
	});
	if (t.D->queryFeature(EVDF_MULTIVIEW))
	{
		t.frame(0, [&]
		{
			SRenderPassDesc desc = ratePass(color, image);
			desc.Color[0].SliceCount = 2;
			desc.ViewMask = 3;
			bind(desc);
			t.rect(position, 0);
		});
		expectTiles(ESR_1X1, true, "two views, the first");
		expectTiles(ESR_1X1, true, "two views, the second", 1);
	}

	// ---- across a submission in the middle of the pass
	if (!t.Control)
	{
		t.frame(0, [&]
		{
			bind(ratePass(color, image));
			t.rect(position, 0, -1, 0);
			texel(other);
			t.rect(position, 0);
		});
		expectTiles(ESR_1X1, true, "behind a submission in the middle");

		// The same on another thread than that of beginScene(), which then changes the image.
		rateFill(t.D, image, ESR_1X1);
		t.frame(0, [&]
		{
			std::thread([&]
			{
				SRenderPassDesc desc = ratePass(color, image);
				bind(desc);
				t.rect(position, 0, -1, 0);
				texel(other);
				t.rect(position, 0);
				pattern(false);
				desc.Color[0].FirstSlice = 1;
				bind(desc);
				t.rect(position, 0);
			}).join();
		});
		expectTiles(ESR_1X1, false, "another thread, the draws before it changes the image");
		expectTiles(ESR_1X1, true, "another thread, the draw behind that", 1);
	}
	else
	{
		// Filled between the recording and its execution: the last of it counts, as with any other texture.
		rateFill(t.D, image, ESR_1X1);
		t.frame(0, [&]
		{
			bind(ratePass(color, image));
			t.rect(position, 0);
			pattern(false);
		});
		expectTiles(ESR_1X1, true, "filled behind the recording");
	}
}

//! Pixel shader runs in either half of a target, 2x2 on the left and 1x1 on the right.
static void rateCount(SStateTest& t, const SRateMaterials& mat)
{
	using namespace video;
	const u32 tile = t.D->getDriverAttributes().getAttributeAsInt("ShadingRateTileSize");
	ITexture* color = t.D->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "rateCount", ECF_A8R8G8B8);
	ITexture* image = t.D->addUAVTexture(core::dimension2d<u32>(256 / tile, 256 / tile), "rateCountImage", ECF_R8_UINT);
	check(color && image, "rate image: to count with");
	if (!color || !image)
		return;
	t.D->beginScene(true, true, SColor(0));
	t.D->setMaterial(flat(mat.Fill));
	t.D->bindComputeTexture(0, image, true);
	t.D->dispatchComputeShaderBound(core::vector3d<u32>(256 / tile, 256 / tile, 1));
	t.D->unbindComputeResources();
	t.D->endScene();
	const struct { bool Image, Right; u8 Rate; long Share; } cases[] =
	{
		{ false, false, ESR_1X1, 1000 }, { true, false, ESR_1X1, 250 }, { true, true, ESR_1X1, 1000 },
		{ true, false, ESR_1X2, 250 }, { true, true, ESR_1X2, 500 }, { true, true, ESR_2X2, 250 },
	};
	u64 full = 0;
	for (const auto& c : cases)
	{
		IVideoDriver::SPipelineStatistics stats;
		bool counted = false;
		for (u32 i = 0; i < 8; ++i) // a result comes one or two frames late
		{
			t.frame(0, [&]
			{
				t.On->setRenderPass(ratePass(color, c.Image ? image : 0));
				SMaterial m = flat(mat.Flat);
				m.ShadingRate = c.Rate;
				t.rect(m, 200, c.Right ? 0.f : -1.f, c.Right ? 1.f : 0.f);
			});
			counted = t.D->getPipelineStatistics(stats);
		}
		if (!full)
			full = stats.PixelShaderInvocations;
		const long share = full ? (long)(stats.PixelShaderInvocations * 1000 / full) : 0;
		printf("rate image %d, %s half, material rate %u: %llu pixel shader invocations\n", c.Image, c.Right ? "right" : "left", c.Rate,
			(unsigned long long)stats.PixelShaderInvocations);
		check(counted && full >= 128 * 256 && share >= c.Share && share <= c.Share + 30, "rate image: share of the pixel shader invocations, in 1/1000",
			share, c.Share);
	}
	t.expect(passTexel(color, 1, 0, 0, 200, 100), 200, "rate image: the counted picture");
}

static void rateRefusals(IrrlichtDevice* device, SRasterLog& log, bool has)
{
	using namespace video;
	IVideoDriver* d = device->getVideoDriver();
	const u32 tile = has ? d->getDriverAttributes().getAttributeAsInt("ShadingRateTileSize") : 16;
	const core::dimension2d<u32> size(2 * tile + 1, tile), needed(3, 1);
	ITexture* color = d->addRenderTargetTexture(size, "rateRefused", ECF_A8R8G8B8);
	ITexture* good = d->addTexture(needed, "rateGood", ECF_R8_UINT);
	ITexture* small = d->addTexture(core::dimension2d<u32>(2, 1), "rateSmall", ECF_R8_UINT);
	ITexture* format = d->addTexture(needed, "rateFormat", ECF_A8R8G8B8);
	ITexture* target = d->addRenderTargetTexture(needed, "rateTarget", ECF_R8_UINT);
	ITexture* view = good && d->queryFeature(EVDF_TEXTURE_VIEWS) ? d->createTextureView(good, STextureViewDesc()) : 0;
	check(color && good && small && format && target, "rate image: textures to refuse");
	d->beginScene(true, true, SColor(0));
	auto refused = [&](ITexture* image, const char* line, const char* what)
	{
		const long before = log.count(line);
		check(!d->setRenderPass(ratePass(color, image)) && log.count(line) == before + 1, what);
	};
	if (!has)
		refused(good, "EVDF_SHADING_RATE_IMAGE", "rate image: refused without the feature");
	else
	{
		check(d->setRenderPass(ratePass(color, good)), "rate image: one that fits");
		refused(small, "fewer texels", "rate image: too small by a part of a tile");
		refused(format, "ECF_R8_UINT", "rate image: another format");
		refused(target, "ECF_R8_UINT", "rate image: a render target");
		if (view)
			refused(view, "ECF_R8_UINT", "rate image: a view");
	}
	d->setRenderTarget((ITexture*)0, false, false, SColor(0));
	d->endScene();
	if (view)
		view->drop();
}

//! Pipelines with views in the file of the pipeline cache: `run` 1 loads what run 0 compiled.
static void viewsCacheRun(video::E_DRIVER_TYPE type, const std::string& directory, u32 run)
{
	SRasterLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(64, 64);
	params.LoggingLevel = ELL_INFORMATION;
	params.EventReceiver = &log;
	params.PreferShaderModel6 = true;
	params.PipelineCacheDirectory = directory.c_str();
	IrrlichtDevice* device = createDeviceEx(params);
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	SStateTest t;
	t.Device = device;
	t.D = t.On = d;
	t.Control = 0;
	t.Target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "viewsCache", video::ECF_A8R8G8B8);
	video::ITexture* array = d->addRenderTargetTexture(core::dimension2d<u32>(16, 16), "viewsCacheArray", video::ECF_A8R8G8B8, 1, 0, 4, video::ETT_2D_ARRAY);
	const s32 mat = d->getGPUProgrammingServices()->addHighLevelShaderMaterial(kViewsPixel, "vsMain", video::EVST_VS_5_0, kViewsPixel, "psMain",
		video::EPST_PS_5_0, 0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	t.frame(0, [&]
	{
		for (u32 count = 2; count <= 4; count += 2)
		{
			video::SRenderPassDesc desc = passOf(viewsTarget(array, count, 0));
			desc.ViewMask = count == 2 ? 3 : 15;
			t.On->setRenderPass(desc);
			t.rect(flat(mat), 40);
		}
	});
	t.expect(passTexel(array, 1, 0, 3, 5), 130, run ? "views: a pipeline of the previous run" : "views: with a pipeline cache");
	for (Mesh* mesh : t.Meshes)
		mesh->drop();
	device->drop();
	if (run)
		check(log.count("pipelines: 0 compiled") == 1 && !log.count("does not match"), "views: every pipeline came from the file");
}

static void viewsChecks(video::E_DRIVER_TYPE type, bool model6)
{
	SRasterLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true; // or Direct3D 11 has no deferred context
	params.Stencilbuffer = true;
	params.LoggingLevel = ELL_WARNING;
	params.EventReceiver = &log;
	params.PreferShaderModel6 = model6;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	const bool views = d->queryFeature(video::EVDF_MULTIVIEW);
	const io::IAttributes& attributes = d->getDriverAttributes();
	printf("PreferShaderModel6 %d: EVDF_MULTIVIEW %d, MaxViews %d, MultiviewGeometry %d, MultiviewTessellation %d\n", model6, views,
		attributes.getAttributeAsInt("MaxViews"), attributes.getAttributeAsInt("MultiviewGeometry"), attributes.getAttributeAsInt("MultiviewTessellation"));
	check(!views || (type != video::EDT_DIRECT3D11 && d->queryFeature(video::EVDF_SHADER_MODEL_6)), "views: only with shader model 6");

	SViewsMaterials mat = {};
	SViewsRows* rows = mat.Rows = new SViewsRows();
	auto material = [&](const char* source, bool geometry = false, bool tessellation = false, video::IShaderConstantSetCallBack* callback = 0, bool out = false)
	{
		const s32 id = gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			geometry ? source : 0, "gsMain", video::EGST_GS_5_0, tessellation ? source : 0, "hsMain", video::EHST_HS_5_0,
			tessellation ? source : 0, "dsMain", video::EDST_DS_5_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP,
			geometry ? 3 : 0, callback, video::EMT_SOLID, out ? mat.Captured : 0);
		check(id >= 0, "shader");
		return id;
	};
	mat.Flat = material(kState);
	SStateTest test;
	test.Device = device;
	test.D = test.On = d;
	test.Control = 0;
	test.Target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "views", video::ECF_A8R8G8B8);
	viewsRefusals(device, log, views);
	viewsUnfinished(test, mat, log);

	const bool rateImages = d->queryFeature(video::EVDF_SHADING_RATE_IMAGE);
	const s32 tileSize = attributes.getAttributeAsInt("ShadingRateTileSize");
	printf("EVDF_SHADING_RATE_IMAGE %d, ShadingRateTileSize %d\n", rateImages, tileSize);
	check(rateImages == (tileSize != 0), "rate image: a tile size goes with the feature", tileSize);
	check(!rateImages || (type != video::EDT_DIRECT3D11 && d->queryFeature(video::EVDF_VARIABLE_RATE_SHADING)), "rate image: only with shading rates");
	rateRefusals(device, log, rateImages);
	SRateMaterials rateMat = { mat.Flat, -1, -1, -1 };
	if (!rateImages)
		printf("SKIP: what needs EVDF_SHADING_RATE_IMAGE, which this device has not\n");
	else
	{
		rateMat.Position = material(kRasterPosition);
		rateMat.Read = material(kViewsRateRead);
		rateMat.Fill = gpu->addComputeShader(kViewsRateFill, "main", video::ECST_CS_5_0);
		check(rateMat.Fill >= 0, "compute shader");
		rateDrawing(test, rateMat);
		rateCount(test, rateMat);
	}
	video::IVideoDriver* ctx = rateImages || views ? d->createDeferredContext() : 0;
	auto deferred = [&](bool on)
	{
		test.On = on ? ctx : d;
		test.Control = on ? ctx->getDeferredContextControl() : 0;
		test.Prefix = on ? "deferred: " : "";
	};
	if (ctx && rateImages)
	{
		deferred(true);
		rateDrawing(test, rateMat);
		deferred(false);
	}

	if (!views)
		printf("SKIP: what needs EVDF_MULTIVIEW, which this device has not\n");
	else
	{
		mat.NoColor = material(VS_FLAT "void psMain(VSOut i) { }\n");
		mat.Cascades = material(kViewsCascades, false, false, rows);
		mat.Cascade = material(kViewsCascade, false, false, rows);
		mat.Pixel = material(kViewsPixel);
		mat.Soft = material(kViewsSoft);
		mat.Show = material(kTextured);
		mat.Layers = material(kViewsLayers, true);
		mat.Geometry = attributes.getAttributeAsInt("MultiviewGeometry") ? material(kViewsGeometry, true) : -1;
		mat.Domain = attributes.getAttributeAsInt("MultiviewTessellation") ? material(kViewsDomain, false, true) : -1;
		mat.Captured = d->addVertexDescriptor("viewsCaptured");
		mat.Captured->addAttribute("inPos", 3, video::EVAS_POSITION, video::EVAT_FLOAT, 0);
		mat.Captured->addAttribute("inColor", 4, video::EVAS_COLOR, video::EVAT_FLOAT, 0);
		mat.Capture = material(kStreamOut, true, false, 0, true);
		mat.Bits = gpu->addComputeShader(kViewsBits, "main", video::ECST_CS_5_0);
		check(mat.Bits >= 0, "compute shader");
		viewsCascades(test, mat);
		viewsDrawing(test, mat);
		viewsQueries(test, mat, log);
		check(log.count("not from SV_RenderTargetArrayIndex") == 1 && log.count("has no stream output") == 1, "views: what is left out says so once");
		if (ctx)
		{
			deferred(true);
			viewsCascades(test, mat);
			viewsDrawing(test, mat);
			deferred(false);
		}
	}
	if (ctx)
		ctx->drop();
	rows->drop();
	for (Mesh* mesh : test.Meshes)
		mesh->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();

	if (views && type == video::EDT_DIRECT3D12)
	{
		const std::filesystem::path directory = std::filesystem::current_path() / "cache-views";
		std::error_code error;
		std::filesystem::remove_all(directory, error);
		for (u32 run = 0; run < 2; ++run)
			viewsCacheRun(type, directory.string(), run);
	}
}
