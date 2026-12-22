// Everything a deferred context records, checked against what the immediate driver would give.
static const char* kTint =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; };\n"
	"cbuffer VSParams : register(b0) { float4 shift; };\n"
	"cbuffer PSParams : register(b1) { float4 tint; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0) + shift; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return tint; }\n";
static const char* kStreamOut =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct GSIn { float3 pos : POSITION; float4 col : COLOR0; };\n"
	"GSIn vsMain(VSIn i) { GSIn o; o.pos = i.pos; o.col = i.col; return o; }\n"
	"struct SOVert { float3 pos : POSITION; float4 col : COLOR0; };\n"
	"[maxvertexcount(3)]\n"
	"void gsMain(triangle GSIn input[3], inout TriangleStream<SOVert> stream)\n"
	"{ for (int k = 0; k < 3; ++k) { SOVert v; v.pos = input[k].pos; v.col = input[k].col * 0.5; stream.Append(v); } }\n"
	"float4 psMain(SOVert i) : SV_Target { return i.col; }\n";
static const char* kStreamDraw =
	"struct VSIn { float3 pos : POSITION; float4 col : COLOR0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";

static thread_local f32 tGrey = 0;
struct STint : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		const f32 tint[4] = { tGrey, tGrey, tGrey, 1.f }, shift[4] = { 0, 0, 0, 0 };
		s->setVertexShaderConstant(s->getVertexShaderConstantID("shift"), shift, 4);
		s->setPixelShaderConstant(s->getPixelShaderConstantID("tint"), tint, 4);
	}
};

struct SCaptured
{
	core::vector3df Pos;
	f32 Color[4];
	bool operator==(const SCaptured& o) const { return !memcmp(this, &o, sizeof(o)); }
	bool operator<(const SCaptured& o) const { return memcmp(this, &o, sizeof(o)) < 0; }
};

static void deferredChecks(IrrlichtDevice* device, video::E_DRIVER_TYPE type, s32 flatMat, s32 addMat, s32 tintMat, STint*)
{
	video::IVideoDriver* d = device->getVideoDriver();
	const bool d3d11 = type == video::EDT_DIRECT3D11;
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	video::IVertexDescriptor* standard = d->getVertexDescriptor(0);
	auto grey = [](u32 g) { return video::SColor(255, g, g, g); };
	const core::dimension2d<u32> size(32, 32);
	video::ITexture* t[4];
	for (u32 i = 0; i < 4; ++i)
		t[i] = d->addRenderTargetTexture(size, "deferredRt", video::ECF_A8R8G8B8);
	Mesh* quad = new Mesh(standard);
	fill(quad, 200);
	d->createHardwareBuffer(quad->getVertexBuffer(0));
	d->createHardwareBuffer(quad->getIndexBuffer());

	video::IVideoDriver* ctx = d->createDeferredContext();
	video::IDeferredContext* control = ctx ? ctx->getDeferredContextControl() : 0;
	check(control != 0, "deferred context");
	if (!control)
		return;
	auto draw = [&](video::IVideoDriver* on, s32 mat)
	{
		on->setMaterial(flat(mat));
		on->drawMeshBuffer(quad);
	};
	control->beginRecording();

	// ---- compute, outside and inside a scene of the immediate driver
	typedef scene::ComputeBuffer<u32> Buffer;
	Buffer* data = new Buffer();
	data->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	data->setHardwareMappingHint(scene::EHM_DYNAMIC);
	data->set_used(16);
	for (u32 i = 0; i < 16; ++i)
		data->SetElement(i, 0);
	auto add = [&](video::IVideoDriver* on, u32 amount)
	{
		gAmount = amount;
		on->setMaterial(flat(addMat));
		on->bindComputeBuffer(0, data, video::EHBT_COMPUTE);
		on->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		on->unbindComputeResources();
	};
	add(d, 1);
	for (u32 i = 1; i <= 50; ++i)
		add(ctx, i);
	d->executeDeferredContext(control);
	add(d, 1);
	data->downloadFromGPU();
	check(data->getElement(5) == 2 + 50 * 51 / 2, "50 dispatches recorded in a deferred context", data->getElement(5), 2 + 50 * 51 / 2);
	control->waitForCompletion();
	control->beginRecording();

	// ---- executed in the middle of a scene: after what came before the call, before what follows
	const s32 copyMat = gpu->addHighLevelShaderMaterial(kTextured, "vsMain", video::EVST_VS_4_0, kTextured, "psMain", video::EPST_PS_4_0,
		0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	for (u32 round = 0; round < 3; ++round)
	{
		ctx->setRenderTarget(t[1], true, true, grey(0));
		video::SMaterial m = flat(copyMat);
		m.setTexture(0, t[0]);
		ctx->setMaterial(m);
		ctx->drawMeshBuffer(quad);
		device->run();
		d->beginScene(true, true, grey(0));
		d->setRenderTarget(t[0], true, true, grey(40 + round));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		d->executeDeferredContext(control);
		d->setRenderTarget(t[0], true, true, grey(140 + round));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		const long seen = texel(t[1]), after = texel(t[0]);
		d->endScene();
		check(close(seen, 40 + round), "a recording executed mid-scene sees what came before it", seen, 40 + round);
		check(close(after, 140 + round), "and not what follows", after, 140 + round);
		control->waitForCompletion();
		control->beginRecording();
	}

	// ---- one material, two threads, a constant per draw
	{
		auto cells = [&](video::IVideoDriver* on, video::ITexture* target, bool inverse)
		{
			on->setRenderTarget(target, true, true, grey(0));
			for (u32 i = 0; i < 256; ++i)
			{
				const s32 x = (i % 16) * 2, y = (i / 16) * 2;
				on->setViewPort(core::rect<s32>(x, y, x + 2, y + 2));
				tGrey = (inverse ? 255 - i : i) / 255.f;
				draw(on, tintMat);
			}
			on->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		};
		auto wrong = [&](video::ITexture* target, bool inverse)
		{
			const u8* p = static_cast<const u8*>(target->lock(video::ETLM_READ_ONLY));
			long bad = p ? 0 : 256;
			for (u32 i = 0; p && i < 256; ++i)
				bad += !close(p[(i / 16) * 2 * target->getPitch() + (i % 16) * 2 * 4 + 1], inverse ? 255 - i : i);
			target->unlock();
			return bad;
		};
		long bad = 0;
		for (u32 round = 0; round < 6; ++round)
		{
			device->run();
			d->beginScene(true, true, grey(0));
			if (!round || d3d11) // D3D11 materials hold their constants themselves
			{
				cells(ctx, t[2], true);
				cells(d, t[3], false);
			}
			else
			{
				std::thread worker([&] { cells(ctx, t[2], true); });
				cells(d, t[3], false);
				worker.join();
			}
			d->executeDeferredContext(control);
			d->endScene();
			bad += wrong(t[2], true) + wrong(t[3], false);
			control->waitForCompletion();
			control->beginRecording();
		}
		check(bad == 0, "one material drawn by two recordings, each with its own constants: wrong cells", bad, 0);
	}

	// ---- one clear flag per target
	for (u32 pass = 0; pass < 2; ++pass)
	{
		video::IVideoDriver* on = pass ? ctx : d;
		device->run();
		d->beginScene(true, true, grey(0));
		for (u32 i = 0; i < 3; ++i)
			on->setRenderTarget(t[i], true, true, grey(10));
		core::array<video::IRenderTarget> targets;
		for (u32 i = 0; i < 3; ++i)
			targets.push_back(video::IRenderTarget(t[i]));
		core::array<bool> flags;
		flags.push_back(false);
		flags.push_back(true);
		flags.push_back(false);
		on->setRenderTarget(targets, flags, true, grey(90));
		on->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		if (pass)
			d->executeDeferredContext(control);
		long got[3] = { texel(t[0]), texel(t[1]), texel(t[2]) };
		const char* what = pass ? "clears per target, deferred" : "clears per target";
		check(close(got[0], 10) && close(got[1], 90) && close(got[2], 10), what, got[0] * 1000000 + got[1] * 1000 + got[2], 10090010);
		d->endScene();
	}
	control->waitForCompletion();
	control->beginRecording();

	// ---- stream output
	{
		video::IVertexDescriptor* layout = d->addVertexDescriptor("orderStreamVertex");
		layout->addAttribute("inPos", 3, video::EVAS_POSITION, video::EVAT_FLOAT, 0);
		layout->addAttribute("inColor", 4, video::EVAS_COLOR, video::EVAT_FLOAT, 0);
		const s32 captureMat = gpu->addHighLevelShaderMaterial(kStreamOut, "vsMain", video::EVST_VS_4_0,
			kStreamOut, "psMain", video::EPST_PS_4_0, kStreamOut, "gsMain", video::EGST_GS_4_0,
			scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 3, 0, video::EMT_SOLID, layout, 0, video::EGSL_DEFAULT);
		const s32 replayMat = gpu->addHighLevelShaderMaterial(kStreamDraw, "vsMain", video::EVST_VS_4_0,
			kStreamDraw, "psMain", video::EPST_PS_4_0, 0, "main", video::EGST_GS_4_0,
			scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
		scene::CMeshBuffer<SCaptured>* stream = new scene::CMeshBuffer<SCaptured>(layout);
		stream->getVertexBuffer(0)->setBufferType(scene::EBT_STREAM);
		stream->getVertexBuffer(0)->setHardwareMappingHint(scene::EHM_DYNAMIC);
		const SCaptured zero = {};
		for (u32 i = 0; i < 6; ++i)
			stream->getVertexBuffer(0)->addVertex(&zero);
		stream->setDirty();
		ctx->setRenderTarget(t[1], true, true, grey(0));
		const bool bound = ctx->setStreamOutputBuffer(stream->getVertexBuffer(0));
		draw(ctx, captureMat);
		ctx->setStreamOutputBuffer(0);
		ctx->setMaterial(flat(replayMat));
		ctx->drawMeshBuffer(stream);
		ctx->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		d->executeDeferredContext(control);
		const long got = texel(t[1]);
		check(bound && close(got, 100), "stream output captured and drawn in a deferred context", got, 100);
		control->waitForCompletion();
		control->beginRecording();
		stream->drop();
	}

	// ---- occlusion queries: ID3D11DeviceContext::GetData() is refused on a deferred context
	if (!d3d11 && ctx->queryFeature(video::EVDF_OCCLUSION_QUERY))
	{
		auto node = device->getSceneManager()->addEmptySceneNode();
		scene::SMesh* mesh = new scene::SMesh();
		mesh->addMeshBuffer(quad);
		ctx->addOcclusionQuery(node, mesh);
		mesh->drop();
		for (u32 i = 0; i < 3; ++i)
		{
			ctx->setTransform(video::ETS_VIEW, core::IdentityMatrix);
			ctx->setTransform(video::ETS_PROJECTION, core::IdentityMatrix);
			ctx->setRenderTarget(t[1], true, true, grey(0));
			ctx->runOcclusionQuery(node, false);
			if (i == 1) // discarded: nothing may wait for it
			{
				control->beginRecording();
				ctx->updateOcclusionQuery(node, true);
				continue;
			}
			d->executeDeferredContext(control);
			ctx->updateOcclusionQuery(node, true);
			const long pixels = ctx->getOcclusionQueryResult(node);
			check(pixels == 32 * 32, "occlusion query of a deferred context", pixels, 32 * 32);
			control->waitForCompletion();
			control->beginRecording();
		}
		ctx->removeOcclusionQuery(node);
		node->remove();
	}
	{
		// Blocking on a query of the scene being recorded, twice in one frame.
		auto node = device->getSceneManager()->addEmptySceneNode();
		scene::SMesh* mesh = new scene::SMesh();
		mesh->addMeshBuffer(quad);
		d->addOcclusionQuery(node, mesh);
		mesh->drop();
		device->run();
		d->beginScene(true, true, grey(0));
		d->setTransform(video::ETS_VIEW, core::IdentityMatrix);
		d->setTransform(video::ETS_PROJECTION, core::IdentityMatrix);
		long pixels[2];
		for (u32 i = 0; i < 2; ++i)
		{
			d->setRenderTarget(t[i], true, true, grey(0));
			if (i)
				d->setViewPort(core::rect<s32>(0, 0, 16, 32));
			d->runOcclusionQuery(node, false);
			d->updateOcclusionQuery(node, true);
			pixels[i] = d->getOcclusionQueryResult(node);
		}
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		d->endScene();
		check(pixels[0] == 32 * 32 && pixels[1] == 16 * 32, "blocking on an occlusion query in its own scene", pixels[0] * 10000 + pixels[1], 10240512);
		d->removeOcclusionQuery(node);
		node->remove();
	}

	// ---- its own target follows OnResize() from the next recording on
	if (control->getRenderTarget())
	{
		bool ok = true;
		const core::dimension2d<u32> first = control->getRecordingSize();
		long got = 0;
		for (u32 i = 0; i < 6; ++i)
		{
			const core::dimension2d<u32> next(40 + i * 24, 90 - i * 10);
			ctx->OnResize(core::dimension2d<u32>(17, 19));
			ctx->OnResize(next);
			ok = ok && (i || control->getRecordingSize() == first);
			device->run();
			d->beginScene(true, true, grey(0));
			d->executeDeferredContext(control);
			control->beginRecording();
			ok = ok && control->getRecordingSize() == next && ctx->getScreenSize() == next &&
				control->getRenderTarget()->getSize() == next && ctx->getCurrentRenderTargetSize() == next;
			fill(quad, 60 + i);
			draw(ctx, flatMat);
			d->executeDeferredContext(control);
			d->setMaterial(flat(copyMat));
			d->draw2DImage(control->getRenderTarget(), core::position2d<s32>(0, 0));
			const u8* p = static_cast<const u8*>(control->getRenderTarget()->lock(video::ETLM_READ_ONLY));
			got = p ? p[(next.Height - 1) * control->getRenderTarget()->getPitch() + (next.Width - 1) * 4 + 1] : -1;
			control->getRenderTarget()->unlock();
			ok = ok && close(got, 60 + i);
			d->endScene();
			control->beginRecording();
		}
		check(ok, "a deferred context resizes its target", got, 65);
	}
	ctx->OnResize(core::dimension2d<u32>(17, 19)); // left pending at destruction

	data->drop();
	quad->drop();
	ctx->drop();
}
