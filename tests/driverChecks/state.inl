// The pipeline state of a material beyond the classic flags (stencil, blend equations, depth bias, depth clamp,
// samplers), scissors and depth ranges. The drawing part runs on the driver and again in a deferred context.
static const char* kState = VS_FLAT
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kStateTargets = VS_FLAT
	"struct Out { float4 a : SV_Target0; float4 b : SV_Target1; float4 c : SV_Target2; };\n"
	"Out psMain(VSOut i) { Out o; o.a = o.b = o.c = i.col; return o; }\n";
static const char* kStateViewports =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct GSIn { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"struct GSOut { float4 pos : SV_Position; float4 col : COLOR0; uint vp : SV_ViewportArrayIndex; };\n"
	"GSIn vsMain(VSIn i) { GSIn o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
	"[maxvertexcount(6)]\n"
	"void gsMain(triangle GSIn input[3], inout TriangleStream<GSOut> stream)\n"
	"{ for (uint v = 0; v < 2; ++v) { for (int k = 0; k < 3; ++k) { GSOut o; o.pos = input[k].pos; o.col = input[k].col; o.vp = v; stream.Append(o); } stream.RestartStrip(); } }\n"
	"float4 psMain(GSOut i) : SV_Target { return i.col; }\n";
static const char* kStateVolume = VS_FLAT
	"Texture3D tex : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleLevel(smp, float3(0.5, 0.5, 1.1), 0); }\n";
static const char* kStateLevel = VS_FLAT
	"Texture2D tex : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleLevel(smp, float2(0.5, 0.5), 3); }\n";

struct SStatePixels
{
	u8 Data[32][32][4];
	long at(u32 x, u32 y) const { return Data[y][x][1]; }
	long alpha(u32 x, u32 y) const { return Data[y][x][3]; }
};

struct SStateTest
{
	IrrlichtDevice* Device;
	video::IVideoDriver* D;
	video::IVideoDriver* On; // D, or a deferred context
	video::IDeferredContext* Control;
	video::ITexture* Target;
	std::vector<Mesh*> Meshes;
	size_t Used = 0;
	const char* Prefix = "";
	SStatePixels P;

	//! For the values of pixels: one more or less is taken as well. Not for counts and conditions.
	void expect(long got, long want, const char* what)
	{
		char text[160];
		sprintf_s(text, "%s%s", Prefix, what);
		check(close(got, want), text, got, want);
	}
	template<class T, class = typename std::enable_if<std::is_same<T, bool>::value>::type>
	void expect(T ok, long want, const char* what) = delete; // false would pass for true

	void expectTrue(bool ok, const char* what, long got = 0, long want = 1)
	{
		char text[200];
		sprintf_s(text, "%s%s", Prefix, what);
		check(ok, text, got, want);
	}

	//! A rectangle in clip space with a depth per side. `flip`: seen from behind.
	void rect(const video::SMaterial& m, u32 grey, f32 x0 = -1, f32 x1 = 1, f32 z0 = .5f, f32 z1 = -100, bool flip = false, u32 alpha = 255)
	{
		if (z1 < -50)
			z1 = z0;
		// A mesh of its own per draw of a frame.
		if (Used == Meshes.size())
		{
			Meshes.push_back(new Mesh(D->getVertexDescriptor(0)));
			fill(Meshes.back(), 0);
		}
		Mesh* mesh = Meshes[Used++];
		video::S3DVertex* v = static_cast<video::S3DVertex*>(mesh->getVertexBuffer(0)->getVertices());
		const f32 x[4] = { x0, x0, x1, x1 }, y[4] = { -1, 1, 1, -1 };
		for (u32 i = 0; i < 4; ++i)
		{
			const u32 at = flip ? 3 - i : i;
			v[at].Pos.set(x[i], y[i], i < 2 ? z0 : z1);
			v[at].Color = video::SColor(alpha, grey, grey, grey);
		}
		mesh->setDirty();
		On->setMaterial(m);
		On->drawMeshBuffer(mesh);
	}

	template<class T> void frame(u32 background, const T& draw)
	{
		Used = 0;
		Device->run();
		D->beginScene(true, true, video::SColor(255, 0, 0, 0));
		if (Control)
			Control->beginRecording();
		On->setRenderTarget(Target, true, true, video::SColor(100, background, background, background));
		draw();
		On->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		if (Control)
			D->executeDeferredContext(Control);
		const u8* p = static_cast<const u8*>(Target->lock(video::ETLM_READ_ONLY));
		for (u32 y = 0; p && y < 32; ++y)
			memcpy(P.Data[y], p + y * Target->getPitch(), sizeof(P.Data[y]));
		Target->unlock();
		D->endScene();
		if (Control)
			Control->waitForCompletion();
	}
};

static void stateDrawing(SStateTest& t, s32 flatMat, s32 addMat, s32 viewportMat)
{
	using namespace video;
	const SMaterial plain = flat(flatMat);
	const u32 L = 5, R = 26; // columns in the left and in the right half

	// ---- stencil
	auto stencil = [&](u8 func, u8 ref, u8 pass = ESO_KEEP)
	{
		SMaterial m = plain;
		m.Stencil.Enable = true;
		m.Stencil.Ref = ref;
		m.Stencil.Front.Func = m.Stencil.Back.Func = func;
		m.Stencil.Front.PassOp = m.Stencil.Back.PassOp = pass;
		return m;
	};
	auto marker = [&](u8 ref, u8 op = ESO_REPLACE)
	{
		SMaterial m = stencil(ECFN_ALWAYS, ref, op);
		m.ColorMask = ECP_NONE;
		return m;
	};
	t.frame(30, [&]
	{
		t.rect(marker(5), 255, -1, 0);
		t.rect(stencil(ECFN_EQUAL, 5), 200);
	});
	t.expect(t.P.at(L, 5), 200, "stencil: drawn where the reference was written");
	t.expect(t.P.at(R, 5), 30, "stencil: not elsewhere, and the marker left no color");
	t.frame(30, [&]
	{
		t.rect(marker(5), 255, -1, 0);
		t.rect(stencil(ECFN_EQUAL, 5), 100);
		t.rect(stencil(ECFN_EQUAL, 0), 200);
	});
	t.expect(t.P.at(L, 5), 100, "stencil: a change of the reference alone (left)");
	t.expect(t.P.at(R, 5), 200, "stencil: a change of the reference alone (right)");
	t.frame(30, [&]
	{
		t.rect(marker(5), 255);
		t.rect(stencil(ECFN_LESS, 3), 100, -1, 0);
		t.rect(stencil(ECFN_LESS, 7), 100, 0, 1);
	});
	t.expect(t.P.at(L, 5), 100, "stencil: the reference stands left of the comparison (3 < 5)");
	t.expect(t.P.at(R, 5), 30, "stencil: (7 < 5)");
	t.frame(30, [&]
	{
		SMaterial two = marker(0, ESO_INCR);
		two.Stencil.Back.PassOp = ESO_DECR;
		for (u32 i = 0; i < 3; ++i)
			t.rect(two, 0);
		t.rect(two, 0, -1, 0, .5f, .5f, true);
		t.rect(stencil(ECFN_EQUAL, 2), 100);
		t.rect(stencil(ECFN_EQUAL, 3), 200);
	});
	t.expect(t.P.at(L, 5), 100, "stencil: three front faces up, one back face down");
	t.expect(t.P.at(R, 5), 200, "stencil: three front faces up");
	t.frame(30, [&]
	{
		SMaterial two = stencil(ECFN_ALWAYS, 0);
		two.Stencil.Back.Func = ECFN_NEVER;
		t.rect(two, 200, -1, 0);
		t.rect(two, 200, 0, 1, .5f, .5f, true);
	});
	t.expect(t.P.at(L, 5), 200, "stencil: the front face has its own comparison");
	t.expect(t.P.at(R, 5), 30, "stencil: and the back face too");
	t.frame(30, [&]
	{
		SMaterial write = marker(0xff);
		write.Stencil.WriteMask = 0x0f;
		t.rect(write, 0);
		t.rect(stencil(ECFN_EQUAL, 0x0f), 100, -1, 0);
		SMaterial read = stencil(ECFN_EQUAL, 0x33);
		read.Stencil.ReadMask = 0x03;
		t.rect(read, 200, 0, 1);
	});
	t.expect(t.P.at(L, 5), 100, "stencil: write mask");
	t.expect(t.P.at(R, 5), 200, "stencil: read mask");
	t.frame(30, [&]
	{
		SMaterial nearer = plain;
		nearer.ZBuffer = ECFN_ALWAYS;
		nearer.ZWriteEnable = true;
		t.rect(nearer, 60, -1, 0, .9f);
		SMaterial fails = marker(0, ESO_KEEP);
		fails.ZBuffer = ECFN_GREATER;
		fails.Stencil.Front.DepthFailOp = ESO_INVERT;
		t.rect(fails, 0);
		t.rect(stencil(ECFN_EQUAL, 0xff), 200);
	});
	t.expect(t.P.at(L, 5), 200, "stencil: the operation of a failed depth test");
	t.expect(t.P.at(R, 5), 30, "stencil: not where it passed");
	const struct { u8 Op, From, To; const char* What; } steps[] =
	{
		{ ESO_KEEP, 9, 9, "stencil: ESO_KEEP" },
		{ ESO_ZERO, 9, 0, "stencil: ESO_ZERO" },
		{ ESO_INCR_SAT, 255, 255, "stencil: ESO_INCR_SAT" },
		{ ESO_DECR_SAT, 0, 0, "stencil: ESO_DECR_SAT" },
		{ ESO_INVERT, 9, 246, "stencil: ESO_INVERT" },
		{ ESO_INCR, 255, 0, "stencil: ESO_INCR" },
		{ ESO_DECR, 0, 255, "stencil: ESO_DECR" },
	};
	for (const auto& step : steps)
	{
		t.frame(30, [&]
		{
			t.rect(marker(step.From), 0);
			SMaterial never = stencil(ECFN_NEVER, 77);
			never.Stencil.Front.FailOp = step.Op;
			t.rect(never, 255);
			t.rect(stencil(ECFN_EQUAL, step.To), 200);
		});
		t.expect(t.P.at(L, 5), 200, step.What);
	}
	t.frame(30, [&]
	{
		t.rect(stencil(ECFN_NEVER, 0), 100);
		t.rect(plain, 200);
	});
	t.expect(t.P.at(L, 5), 200, "stencil: gone with the next material");

	// ---- blending
	auto blended = [&](u8 src, u8 dst, u8 op, u8 srcAlpha, u8 dstAlpha, u8 alphaOp)
	{
		SMaterial m = plain;
		m.BlendOperation = (E_BLEND_OPERATION)op;
		m.BlendFactor = pack_textureBlendFuncSeparate((E_BLEND_FACTOR)src, (E_BLEND_FACTOR)dst, (E_BLEND_FACTOR)srcAlpha,
			(E_BLEND_FACTOR)dstAlpha, EMFN_MODULATE_1X, EAS_TEXTURE, (E_BLEND_OPERATION)alphaOp);
		return m;
	};
	t.frame(100, [&]
	{
		SMaterial fade = blended(EBF_CONSTANT, EBF_ONE_MINUS_CONSTANT, EBO_ADD, EBF_CONSTANT, EBF_ZERO, EBO_ADD);
		fade.BlendConstant = SColorf(.25f, .25f, .25f, .5f);
		t.rect(fade, 200, -1, 0, .5f, .5f, false, 200);
		fade.BlendConstant = SColorf(.75f, .75f, .75f, 1.f);
		t.rect(fade, 200, 0, 1, .5f, .5f, false, 200);
	});
	t.expect(t.P.at(L, 5), 125, "blend: a quarter by the constant");
	t.expect(t.P.at(R, 5), 175, "blend: three quarters, a change of the constant alone");
	t.expect(t.P.alpha(L, 5), 100, "blend: the alpha of the constant for the alpha channel");
	t.expect(t.P.alpha(R, 5), 200, "blend: and after its change");
	const struct { u8 V[6]; long Color, Alpha; const char* What; } equations[] =
	{
		{ { EBF_ONE, EBF_ONE, EBO_ADD, EBF_ONE, EBF_ONE, EBO_MAX }, 140, 100, "blend: add the color, maximum of the alpha" },
		{ { EBF_ONE, EBF_ONE, EBO_MIN, EBF_ONE, EBF_ONE, EBO_ADD }, 40, 160, "blend: minimum of the color, add the alpha" },
		{ { EBF_ONE, EBF_ONE, EBO_REVSUBTRACT, EBF_ONE, EBF_ZERO, EBO_ADD }, 60, 60, "blend: target minus source" },
		{ { EBF_ONE, EBF_ONE, EBO_SUBTRACT, EBF_ZERO, EBF_ONE, EBO_ADD }, 0, 100, "blend: source minus target, target alpha kept" },
		{ { EBF_ONE, EBF_ZERO, EBO_ADD, EBF_SRC_COLOR, EBF_ZERO, EBO_NONE }, 40, 14, "blend: a color factor in an alpha slot" },
		{ { EBF_DST_COLOR, EBF_ZERO, EBO_ADD, EBF_ONE, EBF_ZERO, EBO_ADD }, 16, 60, "blend: times the target" },
		{ { EBF_ONE, EBF_ONE, EBO_REVSUBTRACT, EBF_ONE, EBF_ONE, EBO_NONE }, 60, 40, "blend: the alpha takes the operation of the color" },
	};
	for (const auto& e : equations)
	{
		t.frame(100, [&] { t.rect(blended(e.V[0], e.V[1], e.V[2], e.V[3], e.V[4], e.V[5]), 40, -1, 1, .5f, .5f, false, 60); });
		char what[96];
		sprintf_s(what, "%s (color)", e.What);
		t.expect(t.P.at(L, 5), e.Color, what);
		sprintf_s(what, "%s (alpha)", e.What);
		t.expect(t.P.alpha(L, 5), e.Alpha, what);
	}
	t.frame(100, [&]
	{
		SMaterial replace = blended(EBF_ONE, EBF_ZERO, EBO_ADD, EBF_ONE, EBF_ZERO, EBO_ADD);
		replace.MaterialType = (E_MATERIAL_TYPE)addMat;
		t.rect(replace, 40, -1, 0);
		t.rect(flat(addMat), 40, 0, 1);
	});
	t.expect(t.P.at(L, 5), 40, "blend: wins over the material type");
	t.expect(t.P.at(R, 5), 140, "blend: and leaves it as it was");
	t.frame(100, [&]
	{
		SMaterial add = blended(EBF_ONE, EBF_ONE, EBO_ADD, EBF_ONE, EBF_ONE, EBO_ADD);
		add.ColorMask = ECP_ALPHA;
		t.rect(add, 40, -1, 0, .5f, .5f, false, 50);
		t.rect(plain, 40, 0, 1);
	});
	t.expect(t.P.at(L, 5), 100, "blend: the color mask still counts");
	t.expect(t.P.alpha(L, 5), 150, "blend: for the alpha too");
	t.expect(t.P.at(R, 5), 40, "blend: gone with the next material");

	// ---- whatever comes next starts from its own state: the same type, another one, a 2D draw
	SMaterial odd = blended(EBF_CONSTANT, EBF_ONE, EBO_MAX, EBF_ZERO, EBF_ONE, EBO_MIN);
	odd.Stencil = stencil(ECFN_EQUAL, 0).Stencil;
	odd.Stencil.Front.PassOp = ESO_INCR; // leaves 1: a test that stayed on hides the next draw
	odd.DepthClamp = true;
	odd.ColorMask = ECP_RED;
	odd.PolygonOffsetDepthBias = 100;
	SMaterial transparent = flat(addMat);
	transparent.BlendFactor = pack_textureBlendFunc(EBF_ZERO, EBF_ONE); // no operation, so without effect
	const SColor half(128, 200, 200, 200);
	for (u32 kind = 0; kind < 3; ++kind)
	{
		for (u32 round = 0; round < 2; ++round) // the second time, every description has been built once
		{
			t.frame(100, [&]
			{
				t.rect(odd, 0);
				if (kind == 0)
					t.rect(plain, 60);
				else if (kind == 1)
					t.rect(transparent, 60);
				else
					t.On->draw2DRectangle(half, core::rect<s32>(0, 0, 32, 32));
				t.rect(odd, 0);
			});
			t.expect(t.P.at(L, 5), kind == 0 ? 60 : kind == 1 ? 160 : 150, kind == 0 ? "after stencil and blend: a solid material" :
				kind == 1 ? "after stencil and blend: an additive material" : "after stencil and blend: a 2D draw with alpha");
		}
	}

	// ---- depth bias
	auto depth = [&](u8 test)
	{
		SMaterial m = plain;
		m.ZBuffer = test;
		m.ZWriteEnable = true;
		return m;
	};
	const struct { u8 Test; f32 Bias, Slope, Clamp, Gap; bool Sloped; long Want; const char* What; } biases[] =
	{
		{ ECFN_GREATER, 0, 0, 0, 0, false, 50, "bias: none, coplanar" },
		{ ECFN_GREATER, -8, 0, 0, 0, false, 200, "bias: negative is towards the viewer" },
		{ ECFN_GREATEREQUAL, 8, 0, 0, 0, false, 50, "bias: positive is away" },
		{ ECFN_LESS, -8, 0, 0, 0, false, 200, "bias: negative is towards the viewer with ECFN_LESS" },
		{ ECFN_LESSEQUAL, 8, 0, 0, 0, false, 50, "bias: positive is away with ECFN_LESSEQUAL" },
		{ ECFN_GREATER, 0, -1, 0, 0, true, 200, "bias: by the slope of a sloped polygon" },
		{ ECFN_GREATER, 0, -1, 0, 0, false, 50, "bias: by the slope of a flat one" },
		{ ECFN_GREATER, -1e6f, 0, 0, 1e-3f, false, 200, "bias: a large one crosses a gap" },
		{ ECFN_GREATER, -1e6f, 0, -1e-5f, 1e-3f, false, 50, "bias: unless clamped" },
		{ ECFN_GREATEREQUAL, 1e6f, 0, 1e-5f, -1e-3f, false, 200, "bias: clamped, away" },
	};
	for (const auto& bias : biases)
	{
		t.frame(0, [&]
		{
			const f32 slope = bias.Sloped ? .2f : 0.f;
			t.rect(depth(ECFN_ALWAYS), 50, -1, 1, .5f - slope, .5f + slope);
			SMaterial m = depth(bias.Test);
			m.PolygonOffsetDepthBias = bias.Bias;
			m.PolygonOffsetSlopeScale = bias.Slope;
			m.PolygonOffsetClamp = bias.Clamp;
			t.rect(m, 200, -1, 1, .5f - slope - bias.Gap, .5f + slope - bias.Gap);
		});
		t.expect(t.P.at(L, 5), bias.Want, bias.What);
	}

	// ---- depth clamp
	if (t.D->queryFeature(EVDF_DEPTH_CLAMP))
	{
		t.frame(30, [&]
		{
			SMaterial clamped = depth(ECFN_ALWAYS);
			clamped.DepthClamp = true;
			t.rect(clamped, 200, -1, 0, 1.5f);
			t.rect(depth(ECFN_GREATER), 100, -1, 0, .99f);
			t.rect(depth(ECFN_ALWAYS), 100, 0, 1, 1.5f);
		});
		t.expect(t.P.at(L, 5), 200, "depth clamp: drawn in front of the near plane, at its depth");
		t.expect(t.P.at(R, 5), 30, "depth clamp: gone with the next material");
		t.frame(30, [&]
		{
			SMaterial clamped = depth(ECFN_ALWAYS);
			clamped.DepthClamp = true;
			t.rect(clamped, 200, -1, 0, -.5f);
			t.rect(depth(ECFN_GREATER), 100, -1, 0, .01f);
			t.rect(clamped, 200, 0, 1, -.5f);
		});
		t.expect(t.P.at(L, 5), 100, "depth clamp: behind the far plane, at its depth");
		t.expect(t.P.at(R, 5), 200, "depth clamp: drawn there");
	}

	// ---- scissors and depth ranges
	auto one = [](s32 x0, s32 y0, s32 x1, s32 y1)
	{
		core::array<core::rect<s32> > r;
		r.push_back(core::rect<s32>(x0, y0, x1, y1));
		return r;
	};
	const core::rect<s32> all(0, 0, 32, 32), clip(0, 20, 12, 24);
	bool accepted = false;
	t.frame(30, [&]
	{
		accepted = t.On->setScissorRects(one(8, 4, 16, 40));
		t.rect(plain, 200);
		t.On->draw2DRectangle(SColor(255, 90, 90, 90), core::rect<s32>(0, 0, 32, 8));
		t.On->draw2DRectangle(SColor(255, 150, 150, 150), all, &clip);
		t.rect(plain, 220, 0.75f, 1);
	});
	check(accepted, "setScissorRects()");
	t.expect(t.P.at(10, 10), 200, "scissor: inside");
	t.expect(t.P.at(7, 10), 30, "scissor: left of it");
	t.expect(t.P.at(16, 10), 30, "scissor: right of it");
	t.expect(t.P.at(10, 3), 30, "scissor: above it");
	t.expect(t.P.at(10, 6), 90, "scissor: a 2D draw inside");
	t.expect(t.P.at(20, 6), 30, "scissor: a 2D draw outside");
	t.expect(t.P.at(10, 22), 150, "scissor: with the clip of a 2D draw, in both");
	t.expect(t.P.at(4, 22), 30, "scissor: with the clip of a 2D draw, in the clip only");
	t.expect(t.P.at(14, 22), 200, "scissor: with the clip of a 2D draw, in the scissor only");
	t.expect(t.P.at(30, 10), 30, "scissor: still there after a clipped 2D draw");
	t.frame(30, [&]
	{
		t.On->setScissorRects(one(8, 0, 16, 32));
		t.On->setScissorRects(core::array<core::rect<s32> >());
		t.rect(plain, 200);
	});
	t.expect(t.P.at(R, 5), 200, "scissor: an empty array removes it");
	t.frame(30, [&]
	{
		t.On->setScissorRects(one(8, 0, 16, 32));
		t.On->setViewPort(all);
		t.rect(plain, 200);
	});
	t.expect(t.P.at(R, 5), 200, "scissor: a new viewport removes it, even an equal one");
	t.frame(30, [&]
	{
		t.On->setScissorRects(one(8, 0, 16, 32));
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		t.rect(plain, 200);
	});
	t.expect(t.P.at(R, 5), 200, "scissor: a new target removes it");
	core::array<core::rect<s32> > many;
	for (u32 i = 0; i < 17; ++i)
		many.push_back(all);
	check(!t.On->setScissorRects(many), "scissor: more than 16 are refused");

	IVideoDriver::SViewport range;
	range.Area = all;
	range.MaxDepth = .25f;
	core::array<IVideoDriver::SViewport> ranges;
	ranges.push_back(range);
	t.frame(30, [&]
	{
		accepted = t.On->setViewPortRanges(ranges);
		t.rect(depth(ECFN_ALWAYS), 60, -1, 0); // 0.125 in the buffer
		t.On->setViewPort(all);
		t.rect(depth(ECFN_ALWAYS), 60, 0, 1);
		t.rect(depth(ECFN_GREATER), 200, -1, 1, .2f);
	});
	check(accepted, "setViewPortRanges()");
	t.expect(t.P.at(L, 5), 200, "depth range: a quarter of the depth");
	t.expect(t.P.at(R, 5), 60, "depth range: back to all of it with the next setViewPort()");
	ranges[0].MinDepth = .5f;
	check(!t.On->setViewPortRanges(ranges), "depth range: minimum over maximum is refused");
	check(!t.On->setViewPortRanges(core::array<IVideoDriver::SViewport>()), "depth range: no viewport is refused");

	if (viewportMat >= 0)
	{
		core::array<core::rect<s32> > halves;
		halves.push_back(core::rect<s32>(0, 0, 16, 32));
		halves.push_back(core::rect<s32>(16, 0, 32, 32));
		const SMaterial both = flat(viewportMat);
		t.frame(30, [&]
		{
			t.On->setViewPorts(halves);
			t.On->setScissorRects(halves); // no change to the picture
			core::array<core::rect<s32> > parts;
			parts.push_back(core::rect<s32>(0, 0, 32, 16));
			parts.push_back(core::rect<s32>(0, 16, 32, 32));
			t.On->setScissorRects(parts);
			t.rect(both, 200);
		});
		t.expect(t.P.at(L, 5), 200, "scissor per viewport: first, inside");
		t.expect(t.P.at(L, 26), 30, "scissor per viewport: first, outside");
		t.expect(t.P.at(R, 26), 200, "scissor per viewport: second, inside");
		t.expect(t.P.at(R, 5), 30, "scissor per viewport: second, outside");
		t.frame(30, [&]
		{
			t.On->setViewPorts(halves);
			t.On->setScissorRects(one(0, 0, 32, 16));
			t.rect(both, 200);
			t.On->setViewPort(core::rect<s32>(0, 0, 16, 32)); // the first of the two again
			t.rect(plain, 90);
		});
		t.expect(t.P.at(R, 5), 200, "scissor per viewport: one for all, inside");
		t.expect(t.P.at(R, 26), 30, "scissor per viewport: one for all, outside");
		t.expect(t.P.at(L, 26), 90, "one viewport after two of which it was the first");
	}

	if (t.Control)
		return;
	t.frame(30, [&]
	{
		t.On->setScissorRects(one(8, 0, 16, 32));
		t.rect(plain, 100);
		setTexture(t.D->findTexture("stateUpload"), 40); // splits the pass on a driver that has one
		texel(t.D->findTexture("stateUpload"));
		t.rect(plain, 200);
	});
	t.expect(t.P.at(10, 10), 200, "scissor: after a readback in the scene");
	t.expect(t.P.at(R, 10), 30, "scissor: still there after a readback in the scene");
}

// The shadow passes keep their own state, whatever the material before them had.
static void stateShadows(SStateTest& t, s32 flatMat)
{
	using namespace video;
	long seen[4][2] = {};
	core::array<core::vector3df> volume;
	const f32 corners[6][2] = { { -1, -1 }, { -1, 1 }, { 0, 1 }, { -1, -1 }, { 0, 1 }, { 0, -1 } };
	core::array<core::vector3df> inFront;
	for (const auto& c : corners)
	{
		volume.push_back(core::vector3df(c[0], c[1], .3f)); // behind the floor
		inFront.push_back(core::vector3df(c[0], c[1], .7f));
	}
	for (u32 i = 0; i < 3; ++i)
		t.D->setTransform(i == 0 ? ETS_WORLD : i == 1 ? ETS_VIEW : ETS_PROJECTION, core::IdentityMatrix);
	for (u32 round = 0; round < 4; ++round)
	{
		t.frame(0, [&]
		{
			SMaterial floor = flat(flatMat);
			floor.ZBuffer = ECFN_ALWAYS;
			floor.ZWriteEnable = true;
			t.rect(floor, 200);
			// A lit and fogged draw outside of the target, whose lights must not reach the shadow.
			SMaterial lit;
			lit.EmissiveColor = SColor(255, 255, 255, 255);
			lit.FogEnable = true;
			t.rect(lit, 255, 2, 3);
			if (round == 1)
			{
				SMaterial odd = flat(flatMat);
				odd.ColorMask = ECP_NONE;
				odd.DepthClamp = true;
				odd.Stencil.Enable = true;
				odd.Stencil.Ref = 7;
				odd.Stencil.ReadMask = odd.Stencil.WriteMask = 0;
				odd.Stencil.Front.Func = odd.Stencil.Back.Func = ECFN_EQUAL;
				odd.BlendOperation = EBO_MAX;
				odd.BlendFactor = pack_textureBlendFunc(EBF_CONSTANT, EBF_ZERO);
				t.rect(odd, 10);
			}
			t.D->drawStencilShadowVolume(round == 3 ? inFront : volume, round < 2);
			const SColor half(128, 0, 0, 0);
			t.D->drawStencilShadow(true, half, half, half, half);
			if (round == 0)
			{
				SMaterial unmarked = flat(flatMat);
				unmarked.Stencil.Enable = true;
				unmarked.Stencil.Front.Func = ECFN_EQUAL;
				t.rect(unmarked, 60, -1, -.9f); // columns 0 and 1
			}
		});
		seen[round][0] = t.P.at(5, 5);
		seen[round][1] = t.P.at(26, 5);
		if (!round)
			t.expect(t.P.at(0, 5), 60, "stencil shadow: the stencil is cleared behind it");
		if (!round)
			t.expect(t.P.alpha(5, 5), 255, "stencil shadow: the alpha of the target");
	}
	t.expect(seen[0][0], 100, "stencil shadow");
	t.expect(seen[0][1], 200, "outside of the stencil shadow");
	t.expect(seen[1][0], seen[0][0], "stencil shadow after a material with stencil, blending and depth clamp");
	t.expect(seen[1][1], seen[0][1], "outside of it");
	t.expect(seen[2][0], 200, "stencil shadow, depth pass: none by a volume behind the floor");
	t.expect(seen[3][0], 100, "stencil shadow, depth pass");
	t.expect(seen[3][1], 200, "outside of the depth pass shadow");
}

//! Materials that blend differently into the same three render targets.
static void stateTargets(SStateTest& t, s32 mrtMat, s32 mrtAddMat, s32 flatMat)
{
	using namespace video;
	const u32 L = 5, R = 26;
	static ITexture* targets[3];
	if (!t.Control)
		for (u32 i = 0; i < 3; ++i)
		{
			char name[32];
			sprintf_s(name, "stateMrt%u", i);
			targets[i] = t.D->addRenderTargetTexture(core::dimension2d<u32>(32, 32), name, ECF_A8R8G8B8);
		}
	SStatePixels seen[3];
	core::array<IRenderTarget> entries;
	for (u32 i = 0; i < 3; ++i)
		entries.push_back(IRenderTarget(targets[i]));
	// All targets start at 100, with an alpha of 100.
	auto frame = [&](const std::function<void()>& draw)
	{
		t.Used = 0;
		t.Device->run();
		t.D->beginScene(true, true, SColor(255, 0, 0, 0));
		if (t.Control)
			t.Control->beginRecording();
		core::array<bool> clear;
		clear.push_back(true);
		t.On->setRenderTarget(entries, clear, true, SColor(100, 100, 100, 100));
		draw();
		t.On->setRenderTarget((ITexture*)0, false, false, SColor(0));
		if (t.Control)
			t.D->executeDeferredContext(t.Control);
		for (u32 i = 0; i < 3; ++i)
		{
			const u8* p = static_cast<const u8*>(targets[i]->lock(ETLM_READ_ONLY));
			for (u32 y = 0; p && y < 32; ++y)
				memcpy(seen[i].Data[y], p + y * targets[i]->getPitch(), sizeof(seen[i].Data[y]));
			targets[i]->unlock();
		}
		t.D->endScene();
		if (t.Control)
			t.Control->waitForCompletion();
	};
	auto expect = [&](u32 x, long a, long b, long c, const char* what)
	{
		const long want[3] = { a, b, c };
		for (u32 i = 0; i < 3; ++i)
		{
			char text[128];
			sprintf_s(text, "targets: %s, target %u", what, i);
			t.expect(seen[i].at(x, 5), want[i], text);
		}
	};
	const SMaterial plain = flat(mrtMat);
	const f32 add = pack_textureBlendFunc(EBF_ONE, EBF_ONE), replace = pack_textureBlendFunc(EBF_ONE, EBF_ZERO);

	for (u32 round = 0; round < 2; ++round) // the second time, every pipeline has been built once
	{
		frame([&]
		{
			SMaterial first = plain;
			first.setTargetBlend(0, EBO_ADD, add);
			first.setTargetBlend(1, EBO_REVSUBTRACT, add);
			t.rect(first, 40, -1, 0);
			SMaterial second = plain;
			second.setTargetBlend(1, EBO_ADD, pack_textureBlendFuncSeparate(EBF_CONSTANT, EBF_ONE_MINUS_CONSTANT, EBF_ONE, EBF_ONE,
				EMFN_MODULATE_1X, EAS_TEXTURE, EBO_MAX));
			second.setTargetBlend(2, EBO_MAX, add);
			second.BlendConstant = SColorf(.25f, .25f, .25f, .25f);
			t.rect(second, 40, 0, 1, .5f, .5f, false, 60);
		});
		expect(L, 140, 60, 140, "add, subtract, and one that follows the first");
		expect(R, 40, 85, 100, "none, by the constant, and maximum, by another material");
		t.expect(seen[0].alpha(R, 5), 60, "targets: the alpha of target 0");
		t.expect(seen[1].alpha(R, 5), 100, "targets: an operation for the alpha of target 1 alone");
	}
	frame([&]
	{
		SMaterial odd = plain;
		odd.setTargetBlend(1, EBO_ADD, add);
		odd.setTargetBlend(2, EBO_MIN, add);
		t.rect(odd, 0);
		t.rect(plain, 70, -1, 0);
		SMaterial type = flat(mrtAddMat);
		type.setTargetBlend(1, EBO_ADD, replace);
		t.rect(type, 40, 0, 1);
	});
	expect(L, 70, 70, 70, "gone with the next material");
	expect(R, 40, 40, 40, "one written plainly beside a transparent material type");
	frame([&]
	{
		SMaterial mask = plain;
		mask.ColorMask = ECP_ALPHA;
		mask.setTargetBlend(1, EBO_ADD, add);
		t.rect(mask, 40, -1, 0, .5f, .5f, false, 50);
		SMaterial source = plain;
		source.setTargetBlend(1, EBO_ADD, pack_textureBlendFunc(EBF_SRC1_COLOR, EBF_ONE));
		t.rect(source, 40, 0, 1);
	});
	expect(L, 100, 100, 100, "the color mask still counts");
	t.expect(seen[1].alpha(L, 5), 150, "targets: for the alpha too");
	expect(R, 40, 140, 40, "a second shader output counts as one there");

	// Channels of their own for each target.
	frame([&]
	{
		SMaterial first = plain;
		first.setTargetColorMask(1, ECP_NONE);
		first.setTargetColorMask(2, ECP_ALPHA);
		t.rect(first, 40, -1, 0, .5f, .5f, false, 60);
		SMaterial second = plain;
		second.setTargetColorMask(0, ECP_ALPHA);
		second.setTargetBlend(1, EBO_ADD, add);
		second.setTargetColorMask(1, ECP_RGB);
		t.rect(second, 40, 0, 1, .5f, .5f, false, 60);
	});
	expect(L, 40, 100, 100, "all, no and one channel");
	expect(R, 100, 140, 40, "other masks and a blend by another material");
	t.expect(seen[1].alpha(L, 5), 100, "target masks: no alpha in target 1");
	t.expect(seen[2].alpha(L, 5), 60, "target masks: but in target 2");
	t.expect(seen[0].alpha(R, 5), 60, "target masks: alpha alone in target 0");
	t.expect(seen[1].alpha(R, 5), 100, "target masks: all but alpha in target 1");
	frame([&]
	{
		SMaterial planes = plain;
		planes.setTargetColorMask(0, ECP_RED);
		planes.setTargetColorMask(1, ECP_GREEN);
		planes.setTargetColorMask(2, ECP_BLUE);
		t.rect(planes, 40, -1, 0);
		planes.ColorMask = ECP_RED | ECP_GREEN;
		t.rect(planes, 40, 0, 1);
	});
	for (u32 i = 0; i < 3; ++i)
		for (u32 channel = 0; channel < 3; ++channel) // red first
		{
			char text[96];
			sprintf_s(text, "target masks: target %u, channel %u", i, channel);
			t.expect(seen[i].Data[5][L][channel], channel == i ? 40 : 100, text);
			sprintf_s(text, "target masks: on top of ColorMask, target %u, channel %u", i, channel);
			t.expect(seen[i].Data[5][R][channel], channel == i && i != 2 ? 40 : 100, text);
		}
	// A logic op doesn't go with a state per target on D3D. Copying is the one that gives the same without it.
	auto copy = [&]
	{
		SMaterial op = plain;
		op.LogicOp = ELO_COPY;
		op.setTargetColorMask(1, ECP_NONE);
		t.rect(op, 40, -1, 0);
		op.setTargetColorMask(1, ECP_ALL);
		op.setTargetColorMask(5, ECP_NONE);
		t.rect(op, 40, 0, 1);
	};
	frame(copy);
	expect(L, 40, 100, 40, "a logic op and a mask");
	expect(R, 40, 40, 40, "a logic op and the mask of a target that is not there");

	// The entries of setRenderTarget() are for what the material leaves open, and only on demand.
	entries[1] = IRenderTarget(targets[1], ECP_ALL, EBF_ONE, EBF_ONE, EBO_ADD);
	entries[2] = IRenderTarget(targets[2], ECP_ALL, EBF_CONSTANT, EBF_ONE, EBO_ADD);
	auto both = [&]
	{
		SMaterial open = plain;
		open.BlendConstant = SColorf(.5f, .5f, .5f, .5f);
		t.rect(open, 40, -1, 0);
		SMaterial own = open;
		own.setTargetBlend(1, EBO_REVSUBTRACT, add);
		t.rect(own, 40, 0, 1);
	};
	frame(both);
	expect(L, 40, 40, 40, "entries without setPerTargetBlend()");
	expect(R, 40, 60, 40, "the material without setPerTargetBlend()");
	t.On->setPerTargetBlend(true);
	frame(both);
	expect(L, 40, 140, 120, "entries with setPerTargetBlend()");
	expect(R, 40, 60, 120, "the material wins over an entry");
	entries[1] = IRenderTarget(targets[1], ECP_NONE);
	frame(both);
	expect(R, 40, 100, 120, "and leaves the color mask of the entry");
	entries[2] = IRenderTarget(targets[2]);
	frame(copy);
	expect(R, 40, 100, 40, "a logic op beside entries");
	t.On->setPerTargetBlend(false);

	// A single target after all that.
	t.frame(100, [&]
	{
		SMaterial single = flat(flatMat);
		single.setTargetBlend(1, EBO_ADD, add);
		t.rect(single, 40, -1, 0);
		single.setTargetBlend(0, EBO_ADD, add);
		single.setTargetColorMask(1, ECP_NONE);
		t.rect(single, 40, 0, 1);
		single.setTargetColorMask(0, ECP_NONE);
		t.rect(single, 90);
	});
	t.expect(t.P.at(L, 5), 40, "targets: a single target ignores the others");
	t.expect(t.P.at(R, 5), 140, "targets: and blends as the first");
}

static void stateValues(video::IVideoDriver* d)
{
	using namespace video;
	SMaterial all;
	all.Stencil.Enable = true;
	all.Stencil.Ref = 200;
	all.Stencil.ReadMask = 0x7f;
	all.Stencil.WriteMask = 0x81;
	all.Stencil.Front.Func = ECFN_LESS;
	all.Stencil.Front.PassOp = ESO_REPLACE;
	all.Stencil.Back.Func = ECFN_NEVER;
	all.Stencil.Back.FailOp = ESO_INVERT;
	all.Stencil.Back.DepthFailOp = ESO_DECR;
	all.BlendOperation = EBO_REVSUBTRACT;
	all.BlendFactor = pack_textureBlendFuncSeparate(EBF_CONSTANT, EBF_ONE_MINUS_CONSTANT, EBF_DST_ALPHA, EBF_ONE,
		EMFN_MODULATE_1X, EAS_TEXTURE, EBO_MAX_ALPHA);
	all.setTargetBlend(1, EBO_ADD, pack_textureBlendFunc(EBF_ONE, EBF_ONE));
	all.setTargetBlend(7, EBO_MAX_ALPHA, pack_textureBlendFunc(EBF_ONE_MINUS_CONSTANT, EBF_ZERO));
	check(all.getTargetBlendOperation(0) == EBO_REVSUBTRACT && all.getTargetBlendFactor(0) == all.BlendFactor &&
		all.getTargetBlendOperation(1) == EBO_ADD && all.getTargetBlendOperation(7) == EBO_MAX_ALPHA && all.hasTargetBlend(7) &&
		!all.hasTargetBlend(2), "the blend of each target is kept apart");
	SMaterial other = all;
	other.setTargetBlend(7, EBO_MAX_ALPHA, pack_textureBlendFunc(EBF_ONE, EBF_ZERO));
	check(other != all, "materials that differ in the factors of one target differ");
	other = all;
	other.setTargetBlend(7, EBO_NONE, all.getTargetBlendFactor(7));
	check(other != all && !other.hasTargetBlend(7), "and in the operation of one target");
	all.setTargetColorMask(0, ECP_RED);
	all.setTargetColorMask(7, ECP_RGB);
	check(all.getTargetColorMask(0) == ECP_RED && all.getTargetColorMask(1) == ECP_ALL && all.getTargetColorMask(7) == ECP_RGB &&
		SMaterial().getTargetColorMask(0) == ECP_ALL, "the color mask of each target is kept apart");
	other = all;
	other.setTargetColorMask(7, ECP_ALL);
	check(other != all, "materials that differ in the color mask of one target differ");
	other.setFlag(EMF_COLOR_MASK, true);
	check(other.TargetColorMask == SMaterial().TargetColorMask, "setFlag(EMF_COLOR_MASK, true) takes them back");
	check(IR(pack_textureBlendFunc(EBF_SRC_ALPHA, EBF_ONE_MINUS_SRC_ALPHA)) == 0x00216767, "packed factors keep their old value");
	bool kept = true;
	for (u32 a = 0; a <= EBF_ONE_MINUS_CONSTANT; ++a)
		for (u32 b = 0; b <= EBF_ONE_MINUS_CONSTANT; ++b)
			for (u32 op = 0; op <= EBO_MAX_ALPHA; ++op)
			{
				const f32 packed = pack_textureBlendFuncSeparate((E_BLEND_FACTOR)a, (E_BLEND_FACTOR)b, (E_BLEND_FACTOR)b,
					(E_BLEND_FACTOR)a, EMFN_MODULATE_4X, EAS_VERTEX_COLOR | EAS_TEXTURE, (E_BLEND_OPERATION)op);
				E_BLEND_FACTOR f[4];
				E_MODULATE_FUNC modulate;
				u32 source;
				unpack_textureBlendFuncSeparate(f[0], f[1], f[2], f[3], modulate, source, packed);
				kept = kept && f[0] == (E_BLEND_FACTOR)a && f[1] == (E_BLEND_FACTOR)b && f[2] == (E_BLEND_FACTOR)b &&
					f[3] == (E_BLEND_FACTOR)a && modulate == EMFN_MODULATE_4X && source == (EAS_VERTEX_COLOR | EAS_TEXTURE) &&
					unpack_textureBlendAlphaOperation(packed) == (E_BLEND_OPERATION)op && packed == packed;
			}
	check(kept, "every factor and operation comes back from its packed form");
	const IRenderTarget entry((ITexture*)0, ECP_ALL, EBF_ONE_MINUS_CONSTANT, EBF_DST_ALPHA, EBO_MAX_ALPHA);
	check(entry.BlendFuncSrc == EBF_ONE_MINUS_CONSTANT && entry.BlendFuncDst == EBF_DST_ALPHA && entry.BlendOp == EBO_MAX_ALPHA,
		"a render target entry keeps every factor and operation");
	all.BlendConstant = SColorf(.25f, .5f, .75f, 1.f);
	all.PolygonOffsetDepthBias = -12.5f;
	all.PolygonOffsetSlopeScale = 1.5f;
	all.PolygonOffsetClamp = .125f;
	all.DepthBoundsMin = .25f;
	all.DepthBoundsMax = .75f;
	all.DepthClamp = true;
	all.TextureLayer[1].TextureWrapW = ETC_MIRROR;
	all.TextureLayer[1].MaxLod = 3.5f;

	check(SMaterial(all) == all && all != SMaterial(), "a copy of a material has the new fields");
	io::IAttributes* attributes = d->createAttributesFromMaterial(all);
	SMaterial read;
	d->fillMaterialStructureFromAttributes(read, attributes);
	attributes->drop();
	check(read == all, "attributes keep the new fields");

	const struct { u32 Flag; void (*Copy)(SMaterial&, const SMaterial&); const char* What; } overrides[] =
	{
		{ EMF_STENCIL, [](SMaterial& to, const SMaterial& from) { to.Stencil = from.Stencil; }, "an override of the stencil changes only that" },
		{ EMF_BLEND_OPERATION, [](SMaterial& to, const SMaterial& from)
			{
				to.BlendOperation = from.BlendOperation;
				to.TargetBlendOperation = from.TargetBlendOperation;
			}, "an override of the blend operation changes only that" },
		{ EMF_BLEND_FACTOR | EMF_BLEND_OPERATION, [](SMaterial& to, const SMaterial& from)
			{
				to.BlendConstant = from.BlendConstant;
				for (u32 i = 0; i < MATERIAL_MAX_BLEND_TARGETS; ++i)
					to.setTargetBlend(i, from.getTargetBlendOperation(i), from.getTargetBlendFactor(i));
			}, "an override of the whole blending changes only that" },
		{ EMF_COLOR_MASK, [](SMaterial& to, const SMaterial& from)
			{
				to.ColorMask = from.ColorMask;
				to.TargetColorMask = from.TargetColorMask;
			}, "an override of the color mask changes only that" },
		{ EMF_DEPTH_CLAMP, [](SMaterial& to, const SMaterial& from) { to.DepthClamp = from.DepthClamp; }, "an override of the depth clamp changes only that" },
	};
	for (const auto& o : overrides)
	{
		SOverrideMaterial over;
		over.Enabled = true;
		over.Material = all;
		over.EnableFlags = o.Flag;
		SMaterial got, want;
		over.apply(got);
		o.Copy(want, all);
		check(got == want, o.What);
	}
	SMaterial flags;
	flags.setFlag(EMF_DEPTH_CLAMP, true);
	check(flags.DepthClamp && flags.getFlag(EMF_DEPTH_CLAMP), "setFlag(EMF_DEPTH_CLAMP)");
	flags.PolygonOffsetDepthBias = 4;
	flags.setFlag(EMF_POLYGON_OFFSET, false);
	check(flags.PolygonOffsetDepthBias == 0.f, "setFlag(EMF_POLYGON_OFFSET, false) clears the bias");
}

//! D3D11 has a deferred context only when `multithreaded`.
static void stateChecks(video::E_DRIVER_TYPE type, bool multithreaded)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.Stencilbuffer = true;
	params.DriverMultithreaded = multithreaded;
	params.LoggingLevel = ELL_WARNING;
	params.PreferShaderModel6 = getenv("IRR_TEST_SM6") != 0;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, multithreaded ? "device, multithreaded" : "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	for (const u32 flag : { video::EVDF_STENCIL_STATE, video::EVDF_MRT_BLEND, video::EVDF_SCISSOR, video::EVDF_DEPTH_CLAMP })
		check(d->queryFeature((video::E_VIDEO_DRIVER_FEATURE)flag), "a feature every driver here has", flag);

	const core::dimension2d<u32> size(32, 32);
	auto material = [&](const char* source, video::E_MATERIAL_TYPE base, bool geometry = false)
	{
		const s32 id = gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_4_0, source, "psMain", video::EPST_PS_4_0,
			geometry ? source : (const c8*)0, "gsMain", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP,
			geometry ? 6 : 0, 0, base, 0, 0, video::EGSL_DEFAULT);
		check(id >= 0, "shader");
		return id;
	};
	const s32 flatMat = material(kState, video::EMT_SOLID), addMat = material(kState, video::EMT_TRANSPARENT_ADD_COLOR);
	const s32 viewportMat = d->queryFeature(video::EVDF_MULTIPLE_VIEWPORTS) ? material(kStateViewports, video::EMT_SOLID, true) : -1;
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	d->addTexture(size, "stateUpload", video::ECF_A8R8G8B8);

	SStateTest test;
	test.Device = device;
	test.D = test.On = d;
	test.Control = 0;
	test.Target = d->addRenderTargetTexture(size, "state", video::ECF_A8R8G8B8);
	stateValues(d);
	stateDrawing(test, flatMat, addMat, viewportMat);
	stateShadows(test, flatMat);
	const s32 mrtMat = material(kStateTargets, video::EMT_SOLID), mrtAddMat = material(kStateTargets, video::EMT_TRANSPARENT_ADD_COLOR);
	stateTargets(test, mrtMat, mrtAddMat, flatMat);

	// ---- samplers
	core::array<video::IImage*> images;
	for (u32 i = 0; i < 5; ++i)
	{
		images.push_back(d->createImage(video::ECF_A8R8G8B8, core::dimension2d<u32>(8, 8)));
		images[i]->fill(video::SColor(255, 40 + 30 * i, 40 + 30 * i, 40 + 30 * i));
	}
	video::SMaterial volume = flat(material(kStateVolume, video::EMT_SOLID));
	volume.setTexture(0, d->addTextureArray(images, video::ETT_3D, "stateVolume"));
	for (u32 i = 0; i < images.size(); ++i)
		images[i]->drop();
	test.frame(0, [&]
	{
		test.rect(volume, 0, -1, 0);
		volume.TextureLayer[0].TextureWrapW = video::ETC_CLAMP;
		test.rect(volume, 0, 0, 1);
	});
	test.expect(test.P.at(5, 5), 40, "TextureWrapW: repeats by default");
	test.expect(test.P.at(26, 5), 160, "TextureWrapW: clamped");

	// Left half black, right half white: the last level is the average of both.
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, true);
	video::IImage* image = d->createImage(video::ECF_A8R8G8B8, core::dimension2d<u32>(8, 8));
	for (u32 y = 0; y < 8; ++y)
		for (u32 x = 0; x < 8; ++x)
			image->setPixel(x, y, x < 5 && y < 5 ? video::SColor(255, 200, 200, 200) : video::SColor(255, 0, 0, 0));
	video::SMaterial level = flat(material(kStateLevel, video::EMT_SOLID));
	level.setTexture(0, d->addTexture("stateMips", image));
	level.UseMipMaps = true;
	level.TextureLayer[0].BilinearFilter = true;
	image->drop();
	test.frame(0, [&]
	{
		test.rect(level, 0, -1, 0);
		level.TextureLayer[0].MaxLod = 0;
		test.rect(level, 0, 0, 1);
	});
	const long last = test.P.at(5, 5);
	check(last > 50 && last < 110, "MaxLod: no limit by default, the average of the last level", last, 78);
	test.expect(test.P.at(26, 5), 200, "MaxLod: 0 keeps to the first level");

	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		test.On = ctx;
		test.Control = ctx->getDeferredContextControl();
		test.Prefix = "deferred: ";
		stateDrawing(test, flatMat, addMat, viewportMat);
		stateTargets(test, mrtMat, mrtAddMat, flatMat);
		ctx->drop();
	}

	for (Mesh* mesh : test.Meshes)
		mesh->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
