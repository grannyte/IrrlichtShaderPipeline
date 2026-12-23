// SRenderPassDesc::ViewMask: one draw into several slices, with SV_ViewID in the shaders. On the driver and again in a
// deferred context, with PreferShaderModel6, which SV_ViewID needs.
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
		if (video::IVideoDriver* ctx = d->createDeferredContext())
		{
			test.On = ctx;
			test.Control = ctx->getDeferredContextControl();
			test.Prefix = "deferred: ";
			viewsCascades(test, mat);
			viewsDrawing(test, mat);
			ctx->drop();
		}
	}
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
