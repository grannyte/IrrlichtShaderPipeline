// addTransientTargets(): a chain of passes over targets that share their memory gives the picture of the same chain over
// targets of their own, bit for bit, and takes less. On the driver and in a deferred context, over frames that overlap.
static const char* kTransientScene = VS_FLAT
	"float4 psMain(VSOut i) : SV_Target { float2 p = i.pos.xy; return float4(frac(p.x * 0.137 + i.col.r * 7), frac(p.x * p.y * 0.0031), frac(p.y * 0.21 + i.pos.z), 1) * (0.5 + i.col.r * 2); }\n";
// Five texels around the place in the source, which is color / 16 as large.
#define TRANSIENT_READ(type, at) VS_FLAT \
	type " tex : register(t0);\n" \
	"float4 psMain(VSOut i) : SV_Target { int2 p = int2(i.pos.xy * (i.col.r * 255.0 / 16.0)); float4 sum = 0;\n" \
	"	for (int k = -2; k <= 2; ++k) sum += tex.Load(" at ") * (3 - abs(k)); return sum / 8; }\n"
static const char* kTransientBlur = TRANSIENT_READ("Texture2D", "int3(p + int2(k, k >> 1), 0)");
static const char* kTransientSamples = TRANSIENT_READ("Texture2DMS<float4>", "p + int2(k, 0), abs(k)");
static const char* kTransientSlices = TRANSIENT_READ("Texture2DArray", "int4(p + int2(0, k), (uint)(k + 3) % 3, 0)");
static const char* kTransientDepth = TRANSIENT_READ("Texture2D<float>", "int3(p + k, 0)");
static const char* kTransientTexel = VS_FLAT
	"Texture2D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Load(int3(5, 6, 0)).rrrr; }\n";
static const char* kTransientCopy =
	"Texture2D<float4> from : register(t0);\n"
	"RWTexture2D<float4> target : register(u0);\n"
	"[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { target[id.xy] = from.Load(int3(id.xy, 0)); }\n";

struct STransientMaterials
{
	s32 Scene, Blur, Samples, Slices, Depth, Texel, NoColor, Copy;
};

static video::STransientTarget transientTarget(u32 size, video::ECOLOR_FORMAT format, const char* name, u32 samples = 1, u32 slices = 1, u32 mips = 1)
{
	video::STransientTarget target;
	target.Size.set(size, size);
	target.Format = format;
	target.Name = name;
	target.SampleCount = samples;
	target.ArraySlices = slices;
	target.MipLevels = mips;
	return target;
}

//! The targets of the chain below, where no two neighbours are in one set, and what the sets take.
struct STransientChain
{
	core::array<video::ITexture*> Even, Odd;
	video::ITexture* Mips[3] = {};
	video::STransientMemory EvenMemory, OddMemory;
	std::vector<video::ITexture*> Finals;

	static const u32 Size = 256;

	bool make(video::IVideoDriver* d, u32 frames, bool samples)
	{
		using namespace video;
		core::array<STransientTarget> even, odd;
		even.push_back(transientTarget(Size, ECF_A16B16G16R16F, "scene"));
		odd.push_back(transientTarget(Size, ECF_DF32S8, "sceneDepth"));
		odd.push_back(transientTarget(Size / 2, ECF_A8R8G8B8, "bright"));
		even.push_back(transientTarget(Size / 4, ECF_A16B16G16R16F, "bloom", 1, 1, 3));
		odd.push_back(transientTarget(Size / 2, ECF_A8R8G8B8, "samples", samples ? 4 : 1));
		even.push_back(transientTarget(Size / 2, ECF_A8R8G8B8, "slices", 1, 3));
		odd.push_back(transientTarget(Size, ECF_A8R8G8B8, "graded"));
		if (!d->addTransientTargets(even, Even, &EvenMemory) || !d->addTransientTargets(odd, Odd, &OddMemory))
			return false;
		for (u32 i = 0; i < 3; ++i)
		{
			STextureViewDesc view;
			view.FirstMip = i;
			view.MipCount = 1;
			Mips[i] = d->createTextureView(Even[1], view);
			if (!Mips[i])
				return false;
		}
		for (u32 i = 0; i < frames; ++i)
			Finals.push_back(d->addRenderTargetTexture(core::dimension2d<u32>(Size, Size), "final", ECF_A8R8G8B8));
		return Finals.back() != 0;
	}

	void remove(video::IVideoDriver* d)
	{
		for (u32 i = 0; i < 3; ++i)
			if (Mips[i])
				Mips[i]->drop();
		for (u32 i = 0; i < Even.size(); ++i)
			d->removeTexture(Even[i]);
		for (u32 i = 0; i < Odd.size(); ++i)
			d->removeTexture(Odd[i]);
		for (video::ITexture* final : Finals)
			d->removeTexture(final);
	}
};

static void transientFrame(SStateTest& t, const STransientMaterials& mat, STransientChain& chain, u32 frame, bool samples)
{
	using namespace video;
	auto start = [&](ITexture* target) { check(t.On->startTransientTarget(target), "chain: start"); };
	auto pass = [&](const SRenderPassDesc& desc) { check(t.On->setRenderPass(desc), "chain: pass"); };
	auto read = [&](s32 material, ITexture* from)
	{
		SMaterial m = flat(material);
		m.setTexture(0, from);
		return m;
	};

	// A scene with depth: two planes that cross.
	start(chain.Even[0]);
	start(chain.Odd[0]);
	SRenderPassDesc scene = passOf(passTarget(chain.Even[0], 0, 0, 40 + frame));
	scene.DepthStencil.Texture = chain.Odd[0];
	scene.ClearDepth = scene.ClearStencil = true;
	pass(scene);
	SMaterial solid = flat(mat.Scene);
	solid.ZBuffer = ECFN_GREATER;
	solid.ZWriteEnable = true;
	t.rect(solid, 60 + frame * 5, -.9f, .9f, .2f, .8f);
	t.rect(solid, 160 - frame * 5, -.7f, 1, .7f, .1f);

	// The depth is read once more before its memory goes to the next.
	pass(passOf(passTarget(chain.Finals[frame], 0, 0, 0)));
	t.rect(read(mat.Depth, chain.Odd[0]), 16);

	start(chain.Odd[1]);
	pass(passOf(passTarget(chain.Odd[1])));
	t.rect(read(mat.Blur, chain.Even[0]), 32);

	start(chain.Even[1]);
	for (u32 mip = 0; mip < 3; ++mip)
	{
		pass(passOf(passTarget(mip == 1 ? chain.Mips[1] : chain.Even[1], mip == 1 ? 0 : mip, 0, 9)));
		t.rect(read(mat.Blur, mip ? chain.Mips[mip - 1] : chain.Odd[1]), 32, -1, 1 - mip * .25f);
	}

	start(chain.Odd[2]);
	pass(passOf(passTarget(chain.Odd[2], 0, 0, 70)));
	for (u32 mip = 0; mip < 3; ++mip)
		t.rect(read(mat.Blur, chain.Mips[mip]), 8 >> mip, -.8f + mip * .61f, -.3f + mip * .57f);

	start(chain.Even[2]);
	for (u32 slice = 0; slice < 3; ++slice)
	{
		pass(passOf(passTarget(chain.Even[2], 0, slice, slice * 20)));
		t.rect(read(samples ? mat.Samples : mat.Blur, chain.Odd[2]), 16 - slice * 4, -1 + slice * .3f, 1);
	}

	start(chain.Odd[3]);
	pass(passOf(passTarget(chain.Odd[3], 0, 0, 0)));
	t.rect(read(mat.Slices, chain.Even[2]), 8);
	pass(passOf(passTarget(chain.Finals[frame])));
	t.rect(read(mat.Blur, chain.Odd[3]), 16, -1, .5f);
}

//! All the frames, without a wait between them, and then their pictures.
static std::vector<u8> transientRun(SStateTest& t, const STransientMaterials& mat, STransientChain& chain, bool samples)
{
	t.Used = 0;
	for (u32 frame = 0; frame < chain.Finals.size(); ++frame)
	{
		t.Device->run();
		t.D->beginScene(true, true, video::SColor(255, 0, 0, 0));
		if (t.Control)
			t.Control->beginRecording();
		transientFrame(t, mat, chain, frame, samples);
		t.On->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		if (t.Control)
			t.D->executeDeferredContext(t.Control);
		t.D->endScene();
	}
	if (t.Control)
		t.Control->waitForCompletion();
	std::vector<u8> pictures;
	for (video::ITexture* final : chain.Finals)
	{
		const u8* const p = static_cast<const u8*>(final->lock(video::ETLM_READ_ONLY));
		for (u32 y = 0; p && y < STransientChain::Size; ++y)
			pictures.insert(pictures.end(), p + y * final->getPitch(), p + y * final->getPitch() + STransientChain::Size * 4);
		final->unlock();
	}
	return pictures;
}

static void transientChain(SStateTest& t, const STransientMaterials& mat)
{
	const u32 frames = 5;
	const bool samples = mat.Samples >= 0, shares = t.D->queryFeature(video::EVDF_TRANSIENT_TARGETS);
	STransientChain shared, separate;
	check(shared.make(t.D, frames, samples), "chain: targets that share");
	t.D->disableFeature(video::EVDF_TRANSIENT_TARGETS);
	check(separate.make(t.D, frames, samples) && !separate.EvenMemory.Bytes && !separate.OddMemory.Bytes, "chain: targets of their own");
	t.D->disableFeature(video::EVDF_TRANSIENT_TARGETS, false);
	if (shared.Finals.empty() || separate.Finals.empty())
		return;

	if (shares)
	{
		const video::STransientMemory &a = shared.EvenMemory, &b = shared.OddMemory;
		printf("MEMORY of the chain: %u KB shared, %u KB apart\n", (u32)((a.Bytes + b.Bytes) / 1024), (u32)((a.SeparateBytes + b.SeparateBytes) / 1024));
		check(a.Bytes >= STransientChain::Size * STransientChain::Size * 8 && a.Bytes < a.SeparateBytes, "chain: the memory of the first set");
		check(b.Bytes >= STransientChain::Size * STransientChain::Size * 4 && b.Bytes < b.SeparateBytes, "chain: the memory of the second set");
	}
	else
		check(!shared.EvenMemory.Bytes, "chain: nothing shared without EVDF_TRANSIENT_TARGETS");

	const std::vector<u8> want = transientRun(t, mat, separate, samples), got = transientRun(t, mat, shared, samples);
	const size_t picture = STransientChain::Size * STransientChain::Size * 4;
	check(want.size() == picture * frames && got.size() == want.size(), "chain: pictures", (long)got.size(), (long)want.size());
	if (got.size() != want.size())
		return;
	std::vector<bool> values(256);
	for (u32 frame = 0; frame < frames; ++frame)
	{
		long different = 0;
		for (size_t i = frame * picture; i < (frame + 1) * picture; ++i)
		{
			different += got[i] != want[i];
			values[want[i]] = true;
		}
		check(!different, "chain: a frame is the same bit for bit, bytes that differ", different, 0);
	}
	check(memcmp(&want[0], &want[picture], picture) != 0, "chain: the frames are not all the same");
	check(std::count(values.begin(), values.end(), true) > 100, "chain: and show something", (long)std::count(values.begin(), values.end(), true), 100);
	shared.remove(t.D);
	separate.remove(t.D);
}

// Many starts in one frame, in no order, each target cleared to a value of its own and read before the next start.
static void transientOrder(SStateTest& t, const STransientMaterials& mat)
{
	using namespace video;
	core::array<STransientTarget> wanted;
	wanted.push_back(transientTarget(64, ECF_A8R8G8B8, "o0"));
	wanted.push_back(transientTarget(200, ECF_A16B16G16R16F, "o1"));
	wanted.push_back(transientTarget(128, ECF_R32F, "o2"));
	wanted.push_back(transientTarget(300, ECF_D32, "o3"));
	wanted.push_back(transientTarget(16, ECF_A8R8G8B8, "o4", 1, 1, 0));
	wanted.push_back(transientTarget(64, ECF_A8R8G8B8, "o5"));
	core::array<ITexture*> targets;
	check(t.D->addTransientTargets(wanted, targets) && targets.size() == wanted.size(), "order: targets");
	if (targets.size() != wanted.size())
		return;
	for (u32 i = 0; i < targets.size(); ++i)
		check(targets[i]->getSize() == wanted[i].Size && targets[i]->getColorFormat() == wanted[i].Format &&
			t.D->findTexture(wanted[i].Name) == targets[i], "order: a target as any other", (long)i);
	STextureViewDesc whole;
	ITexture* const view = t.D->createTextureView(targets[5], whole);
	ITexture* const copy = t.D->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "orderCopy", ECF_A8R8G8B8);
	ITexture* const written = t.D->addUAVTexture(core::dimension2d<u32>(16, 16), "orderWritten", ECF_A8R8G8B8);
	check(view && copy && written, "order: textures");

	u32 seed = 99;
	auto random = [&] { return (seed = seed * 214013 + 2531011) >> 16 & 0x7fff; };
	std::vector<u32> columns;
	auto fillOne = [&](u32 which, u32 value)
	{
		if (which != 3)
		{
			t.On->setRenderPass(passOf(passTarget(targets[which], 0, 0, value)));
			return;
		}
		SRenderPassDesc desc;
		desc.DepthStencil.Texture = targets[3];
		t.On->setRenderPass(desc);
		SMaterial m = flat(mat.NoColor);
		m.ZBuffer = ECFN_ALWAYS;
		m.ZWriteEnable = true;
		t.rect(m, 0, -1, 1, value / 255.f);
	};
	auto show = [&](ITexture* from, u32 column)
	{
		SMaterial m = flat(mat.Texel);
		m.setTexture(0, from);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		t.rect(m, 0, -1 + column / 16.f, -1 + (column + 1) / 16.f);
	};
	for (u32 frame = 0; frame < 3; ++frame)
	{
		columns.clear();
		bool started = true;
		t.frame(3, [&]
		{
			for (u32 i = 0; i < 32; ++i)
			{
				const u32 which = random() % 6, value = 20 + random() % 230;
				started = t.On->startTransientTarget(which == 5 && i % 2 ? view : targets[which]) && started;
				fillOne(which, value);
				show(which == 5 && i % 3 ? view : targets[which], i);
				columns.push_back(value);
			}
		});
		check(started, "order: starts");
		long wrong = 0;
		for (u32 i = 0; i < 32; ++i)
			wrong += !close(t.P.at(i, 9), columns[i]);
		check(!wrong, "order: what each target had, columns that differ", wrong, 0);
	}

	// ---- the bound target starts again, or another one starts while it is bound
	t.frame(3, [&]
	{
		t.On->startTransientTarget(targets[0]);
		fillOne(0, 100);
		t.On->startTransientTarget(targets[0]);
		fillOne(0, 120);
		show(targets[0], 0);
		fillOne(0, 140);
		t.On->startTransientTarget(targets[2]);
		t.On->startTransientTarget(targets[5]);
		fillOne(5, 160);
		show(targets[5], 1);
	});
	t.expect(t.P.at(0, 9), 120, "order: started twice");
	t.expect(t.P.at(1, 9), 160, "order: two starts, the second one is used");

	// ---- it lasts over frames, and a copy and a dispatch read it
	t.frame(3, [&] { t.On->startTransientTarget(targets[5]); fillOne(5, 77); });
	t.frame(3, [&]
	{
		show(targets[5], 0);
		check(t.On->copyTexture(copy, targets[5]), "order: copied");
		t.On->setMaterial(flat(mat.Copy));
		t.On->bindComputeTexture(0, targets[5], false);
		t.On->bindComputeTexture(0, written, true);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(2, 2, 1));
		t.On->unbindComputeResources();
		t.On->startTransientTarget(targets[1]);
		fillOne(1, 210);
		show(targets[1], 1);
		show(copy, 2);
		show(written, 3);
	});
	t.expect(t.P.at(0, 9), 77, "order: read in the frame after");
	t.expect(t.P.at(1, 9), 210, "order: and gone after that");
	t.expect(t.P.at(2, 9), 77, "order: the copy");
	t.expect(t.P.at(3, 9), 77, "order: what the shader read");
	if (!t.Control)
	{
		t.frame(3, [&] { t.On->startTransientTarget(targets[0]); fillOne(0, 33); check(passTexel(targets[0], 1, 0, 0, 5) == 33, "order: lock()"); });
		check(t.D->startTransientTarget(targets[4]), "order: started outside a scene");
		t.frame(3, [&] { fillOne(4, 180); show(targets[4], 0); });
		t.expect(t.P.at(0, 9), 180, "order: and used in the next");
	}

	// ---- the memory stays as long as one is left, and the GPU is not done with the rest
	t.frame(3, [&]
	{
		t.On->startTransientTarget(targets[2]);
		fillOne(2, 90);
		show(targets[2], 0);
	});
	for (u32 i = 0; i < 5; ++i)
		if (i != 2)
			t.D->removeTexture(targets[i]);
	t.D->removeTexture(targets[5]); // the view has it
	t.frame(3, [&]
	{
		show(targets[2], 0);
		t.On->startTransientTarget(view);
		t.On->setRenderPass(passOf(passTarget(view, 0, 0, 50)));
		show(view, 1);
	});
	t.expect(t.P.at(0, 9), 90, "order: the others were removed");
	t.expect(t.P.at(1, 9), 50, "order: a view keeps its texture");
	t.frame(3, [&]
	{
		t.On->startTransientTarget(targets[2]);
		fillOne(2, 111);
		show(targets[2], 0);
		if (!t.Control)
			t.D->removeTexture(targets[2]);
	});
	t.expect(t.P.at(0, 9), 111, "order: removed in the frame that uses it");
	if (t.Control)
		t.D->removeTexture(targets[2]);
	view->drop();
	for (u32 i = 0; i < 4; ++i)
		t.frame(3, [] {});
	t.D->removeTexture(copy);
	t.D->removeTexture(written);
}

// A recording takes the memory from the driver between two uses there, while the target of the first is bound.
static void transientMixed(SStateTest& t, const STransientMaterials& mat)
{
	using namespace video;
	core::array<STransientTarget> wanted;
	wanted.push_back(transientTarget(128, ECF_A8R8G8B8, "ofDriver"));
	wanted.push_back(transientTarget(128, ECF_A16B16G16R16F, "ofRecording"));
	core::array<ITexture*> targets;
	check(t.D->addTransientTargets(wanted, targets), "mixed: targets");
	ITexture* copies[3];
	for (u32 i = 0; i < 3; ++i)
		copies[i] = t.D->addRenderTargetTexture(core::dimension2d<u32>(128, 128), "mixedCopy", ECF_A8R8G8B8);
	if (targets.size() != 2 || !copies[2])
		return;
	auto show = [&](IVideoDriver* on, ITexture* target, ITexture* from)
	{
		on->setRenderPass(passOf(passTarget(target, 0, 0, 0)));
		SMaterial m = flat(mat.Texel);
		m.setTexture(0, from);
		IVideoDriver* const before = t.On;
		t.On = on;
		t.rect(m, 0);
		t.On = before;
	};
	for (u32 frame = 0; frame < 3; ++frame)
	{
		t.Used = 0;
		t.Device->run();
		t.D->beginScene(true, true, SColor(255, 0, 0, 0));
		t.Control->beginRecording();
		t.On->startTransientTarget(targets[1]);
		t.On->setRenderPass(passOf(passTarget(targets[1], 0, 0, 60 + frame)));
		t.D->startTransientTarget(targets[0]);
		t.D->setRenderPass(passOf(passTarget(targets[0], 0, 0, 90 + frame)));
		show(t.D, copies[0], targets[0]);
		t.D->setRenderPass(passOf(passTarget(targets[0])));
		t.D->executeDeferredContext(t.Control);
		show(t.D, copies[1], targets[1]);
		t.D->startTransientTarget(targets[0]);
		t.D->setRenderPass(passOf(passTarget(targets[0], 0, 0, 120 + frame)));
		show(t.D, copies[2], targets[0]);
		t.D->setRenderTarget((ITexture*)0, false, false, SColor(0));
		t.D->endScene();
		t.Control->waitForCompletion();
		t.expect(passTexel(copies[0], 1, 0, 0, 100, 90), 90 + frame, "mixed: before the recording runs");
		t.expect(passTexel(copies[1], 1, 0, 0, 100, 90), 60 + frame, "mixed: what the recording left");
		t.expect(passTexel(copies[2], 1, 0, 0, 100, 90), 120 + frame, "mixed: after it");
	}
	for (u32 i = 0; i < 3; ++i)
		t.D->removeTexture(copies[i]);
	for (u32 i = 0; i < 2; ++i)
		t.D->removeTexture(targets[i]);
}

// The passes of one scene by several threads in turn, each of which starts a target first, and sets made beside it.
static void transientTurns(SStateTest& t, const STransientMaterials& mat)
{
	using namespace video;
	const u32 count = 12;
	core::array<STransientTarget> wanted;
	wanted.push_back(transientTarget(64, ECF_A8R8G8B8, "turn0"));
	wanted.push_back(transientTarget(64, ECF_A8R8G8B8, "turn1", 1, 1, 3));
	core::array<ITexture*> targets;
	check(t.D->addTransientTargets(wanted, targets), "turns: targets");
	ITexture* copies[count];
	for (u32 i = 0; i < count; ++i)
		copies[i] = t.D->addRenderTargetTexture(core::dimension2d<u32>(64, 64), "turnCopy", ECF_A8R8G8B8);
	if (targets.size() != 2 || !copies[count - 1])
		return;
	auto turn = [&](u32 i, u32 value)
	{
		ITexture* const target = targets[i % 2];
		SRenderPassDesc desc = passOf(passTarget(target, 0, 0, value));
		bool good = t.D->startTransientTarget(target) && t.D->setRenderPass(desc);
		desc.Color[0] = passTarget(copies[i], 0, 0, 0);
		good = good && t.D->setRenderPass(desc);
		SMaterial m = flat(mat.Texel);
		m.setTexture(0, target);
		t.rect(m, 0);
		return good;
	};
	for (u32 frame = 0; frame < 3; ++frame)
	{
		bool good = true, made = true;
		t.Used = 0;
		t.Device->run();
		t.D->beginScene(true, true, SColor(255, 0, 0, 0));
		core::array<ITexture*> beside[10];
		// Direct3D 11 clears a new target on its context, which takes one caller at a time.
		std::thread maker([&]
		{
			if (t.D->queryFeature(EVDF_TRANSIENT_TARGETS))
				for (core::array<ITexture*>& set : beside)
					made = t.D->addTransientTargets(wanted, set) && made;
		});
		for (u32 i = 0; i < count; ++i)
			if (i % 3)
				std::thread([&] { good = turn(i, 20 + i * 15 + frame) && good; }).join();
			else
				good = turn(i, 20 + i * 15 + frame) && good;
		t.D->setRenderTarget((ITexture*)0, false, false, SColor(0));
		maker.join();
		t.D->endScene();
		for (core::array<ITexture*>& set : beside)
			for (u32 i = 0; i < set.size(); ++i)
				t.D->removeTexture(set[i]);
		check(good, "turns: started and drawn");
		check(made, "turns: sets made by a thread beside them");
		for (u32 i = 0; i < count; ++i)
			t.expect(passTexel(copies[i], 1, 0, 0, 40, 30), 20 + i * 15 + frame, "turns: what a turn left");
	}
	for (u32 i = 0; i < count; ++i)
		t.D->removeTexture(copies[i]);
	for (u32 i = 0; i < 2; ++i)
		t.D->removeTexture(targets[i]);

	// ---- a picture of the scene before is read, then another thread gives its memory away
	const u32 size = 256;
	wanted.clear();
	wanted.push_back(transientTarget(size, ECF_A8R8G8B8, "turnLarge"));
	wanted.push_back(transientTarget(128, ECF_A8R8G8B8, "turnSmall"));
	wanted.push_back(transientTarget(128, ECF_D32, "turnDepth"));
	wanted.push_back(transientTarget(64, ECF_A8R8G8B8, "turnSamples", mat.Samples >= 0 ? 4 : 1));
	check(t.D->addTransientTargets(wanted, targets), "turns: targets of several sizes");
	ITexture* const copy = t.D->addRenderTargetTexture(core::dimension2d<u32>(size, size), "turnCopy", ECF_A8R8G8B8);
	if (targets.size() != wanted.size() || !copy)
		return;
	t.D->beginScene(true, true, SColor(255, 0, 0, 0));
	t.D->startTransientTarget(targets[0]);
	t.D->setRenderPass(passOf(passTarget(targets[0], 0, 0, 170)));
	t.D->endScene();
	t.D->beginScene(true, true, SColor(255, 0, 0, 0));
	bool good = t.D->copyTexture(copy, targets[0]);
	std::thread([&]
	{
		for (u32 i = 1; i < targets.size(); ++i)
			good = t.D->startTransientTarget(targets[i]) && good;
	}).join();
	t.D->setRenderTarget((ITexture*)0, false, false, SColor(0));
	t.D->endScene();
	check(good, "turns: copied and started");
	long wrong = 0;
	const u8* const p = static_cast<const u8*>(copy->lock(ETLM_READ_ONLY));
	for (u32 y = 0; p && y < size; ++y)
		for (u32 x = 0; x < size; ++x)
			wrong += p[y * copy->getPitch() + x * 4 + 1] != 170;
	check(p && !wrong, "turns: read before another thread starts the next, texels that differ", wrong, 0);
	copy->unlock();
	t.D->removeTexture(copy);
	for (u32 i = 0; i < targets.size(); ++i)
		t.D->removeTexture(targets[i]);
}

//! What the operating system says about it, with targets large enough to tell.
static void transientVideoMemory(SStateTest& t)
{
	using namespace video;
	IVideoDriver::SVideoMemoryInfo before, after;
	if (!t.D->queryFeature(EVDF_VIDEO_MEMORY_INFO) || !t.D->queryFeature(EVDF_TRANSIENT_TARGETS) || t.D->getVendorInfo().find("llvmpipe") >= 0)
	{
		printf("SKIPPED: the video memory in use, no EVDF_VIDEO_MEMORY_INFO or EVDF_TRANSIENT_TARGETS, or a software device\n");
		return;
	}
	const long MB = 1024 * 1024;
	core::array<STransientTarget> wanted;
	for (u32 i = 0; i < 4; ++i)
		wanted.push_back(transientTarget(2048, ECF_A16B16G16R16F, "large"));
	long grown[2];
	for (u32 shared = 0; shared < 2; ++shared)
	{
		for (u32 i = 0; i < 8; ++i)
			t.frame(0, [] {});
		t.D->getVideoMemoryInfo(before);
		core::array<ITexture*> targets;
		t.D->disableFeature(EVDF_TRANSIENT_TARGETS, !shared);
		check(t.D->addTransientTargets(wanted, targets), "large targets");
		t.frame(0, [&]
		{
			for (u32 i = 0; i < targets.size(); ++i)
			{
				t.On->startTransientTarget(targets[i]);
				t.On->setRenderPass(passOf(passTarget(targets[i], 0, 0, 0)));
			}
		});
		t.D->getVideoMemoryInfo(after);
		grown[shared] = (long)((s64)(after.Usage - before.Usage) / MB);
		for (u32 i = 0; i < targets.size(); ++i)
			t.D->removeTexture(targets[i]);
	}
	printf("MEMORY of 4 targets of 32 MB, from the operating system: %ld MB apart, %ld MB shared\n", grown[0], grown[1]);
	check(grown[0] >= 128 && grown[1] <= 40, "the memory in use grows by one target", grown[1], 32);
}

static void transientRefusals(SStateTest& t, SRasterLog& log)
{
	using namespace video;
	core::array<ITexture*> targets;
	STransientMemory memory;
	const s32 before = t.D->getTextureCount();
	auto refused = [&](const std::vector<STransientTarget>& list, const char* what)
	{
		core::array<STransientTarget> wanted;
		for (const STransientTarget& target : list)
			wanted.push_back(target);
		targets.push_back(t.Target);
		memory.Bytes = 1;
		check(!t.D->addTransientTargets(wanted, targets, &memory) && targets.empty() && !memory.Bytes, what);
	};
	printf("The refusals below log a line each.\n");
	refused({}, "refused: no targets");
	refused({ transientTarget(64, ECF_A8R8G8B8, "x"), transientTarget(0, ECF_A8R8G8B8, "x") }, "refused: a target without a size");
	refused({ transientTarget(64, ECF_A8R8G8B8, "x"), transientTarget(64, ECF_DXT1, "x") }, "refused: a format that can not be drawn to");
	refused({ transientTarget(64, ECF_A8R8G8B8, "x", 4, 2) }, "refused: slices with samples");
	refused({ transientTarget(64, ECF_A8R8G8B8, "x"), transientTarget(64, ECF_A8R8G8B8, "x", 4, 1, 0) }, "refused: mips with samples");
	refused({ transientTarget(64, ECF_A8R8G8B8, "x"), transientTarget(64, ECF_A8R8G8B8, "x", 3) }, "refused: 3 samples");
	check(t.D->getTextureCount() == before, "refused: and nothing is left of them", t.D->getTextureCount(), before);
	check(!t.D->startTransientTarget(0), "refused: no target to start");
	ITexture* const plain = t.D->addTexture(core::dimension2d<u32>(16, 16), "transientPlain", ECF_A8R8G8B8);
	check(!t.D->startTransientTarget(plain), "refused: a texture that is no target");
	t.D->removeTexture(plain);
	check(t.D->startTransientTarget(t.Target), "a target with memory of its own has nothing to do");

	core::array<STransientTarget> wanted;
	wanted.push_back(transientTarget(64, ECF_A8R8G8B8, "one"));
	wanted.push_back(transientTarget(64, ECF_A8R8G8B8, "two"));
	check(t.D->addTransientTargets(wanted, targets, &memory), "targets to use at the wrong time");
	if (t.D->beginQueue(EGQ_COMPUTE))
	{
		check(!t.D->startTransientTarget(targets[0]), "refused: inside a queue");
		t.D->endQueue();
	}
	// ---- the log says when a target is used without its memory
	const char* const line = "this transient target is used";
	const long logged = log.count(line);
	t.frame(0, [&]
	{
		t.On->startTransientTarget(targets[0]);
		t.On->setRenderPass(passOf(passTarget(targets[0], 0, 0, 10)));
		t.On->startTransientTarget(targets[1]);
		t.On->setRenderPass(passOf(passTarget(targets[1], 0, 0, 10)));
	});
	check(log.count(line) == logged, "used the right way: nothing is logged", log.count(line), logged);
	for (u32 i = 0; i < 2; ++i)
		t.frame(0, [&] { t.On->setRenderPass(passOf(passTarget(targets[0], 0, 0, 10))); });
	check(log.count(line) == logged + (t.D->queryFeature(EVDF_TRANSIENT_TARGETS) ? 1 : 0), "used the wrong way: logged once", log.count(line), logged + 1);
	for (u32 i = 0; i < targets.size(); ++i)
		t.D->removeTexture(targets[i]);
}

static void transientChecks(video::E_DRIVER_TYPE type, bool multithreaded)
{
	SRasterLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.Stencilbuffer = true;
	params.DriverMultithreaded = multithreaded;
	params.LoggingLevel = ELL_WARNING;
	params.EventReceiver = &log;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, multithreaded ? "device, multithreaded" : "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	check(d->queryFeature(video::EVDF_TRANSIENT_TARGETS) == (type != video::EDT_DIRECT3D11), "EVDF_TRANSIENT_TARGETS on Direct3D 12 and Vulkan");

	auto material = [&](const char* source)
	{
		const s32 id = gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "gsMain", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
		check(id >= 0, "shader");
		return id;
	};
	STransientMaterials mat;
	mat.Scene = material(kTransientScene);
	mat.Blur = material(kTransientBlur);
	mat.Slices = material(kTransientSlices);
	mat.Depth = material(kTransientDepth);
	mat.Texel = material(kTransientTexel);
	mat.Samples = d->queryFeature(video::EVDF_MULTISAMPLE_TEXTURES) ? material(kTransientSamples) : -1;
	if (mat.Samples < 0)
		printf("SKIPPED: a multisampled target in the chain, no EVDF_MULTISAMPLE_TEXTURES\n");
	mat.NoColor = material(kPassNoColor);
	mat.Copy = gpu->addComputeShader(kTransientCopy, "main", video::ECST_CS_5_0, 0);

	SStateTest test;
	test.Device = device;
	test.D = test.On = d;
	test.Control = 0;
	test.Target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "transientTarget", video::ECF_A8R8G8B8);
	transientChain(test, mat);
	transientOrder(test, mat);
	if (multithreaded)
		transientTurns(test, mat);
	transientRefusals(test, log);
	transientVideoMemory(test);
	// Direct3D 11 has none on a device for one thread.
	if (video::IVideoDriver* ctx = multithreaded || type != video::EDT_DIRECT3D11 ? d->createDeferredContext() : 0)
	{
		test.On = ctx;
		test.Control = ctx->getDeferredContextControl();
		test.Prefix = "deferred: ";
		transientChain(test, mat);
		transientOrder(test, mat);
		transientMixed(test, mat);
		core::array<video::STransientTarget> wanted;
		wanted.push_back(transientTarget(64, video::ECF_A8R8G8B8, "ofContext"));
		core::array<video::ITexture*> targets;
		check(ctx->addTransientTargets(wanted, targets) && targets.size() == 1, "targets made through a deferred context");
		if (targets.size())
			ctx->removeTexture(targets[0]);
		ctx->drop();
	}

	// The device goes with a set that is in use, one of it held.
	core::array<video::STransientTarget> wanted;
	wanted.push_back(transientTarget(64, video::ECF_A8R8G8B8, "last"));
	wanted.push_back(transientTarget(64, video::ECF_D32, "lastDepth"));
	core::array<video::ITexture*> last;
	d->addTransientTargets(wanted, last);
	d->beginScene(true, true, video::SColor(0));
	check(last.size() == 2 && d->startTransientTarget(last[0]) && d->setRenderPass(passOf(passTarget(last[0], 0, 0, 5))), "a target in use at the end");
	d->endScene();
	if (last.size())
		last[0]->grab();

	for (Mesh* mesh : test.Meshes)
		mesh->drop();
	check(log.count("this transient target is used") == (d->queryFeature(video::EVDF_TRANSIENT_TARGETS) ? 1 : 0), "only the wrong use was logged");
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	if (last.size())
		last[0]->drop();
}
