// addRayTracingMaterial() and dispatchRays(), against rays traced on the CPU as in ray.inl, whose helpers this uses. The
// tracing part runs on the driver and again in a deferred context.
#define PIPE_COMMON \
	"RaytracingAccelerationStructure Scene : register(t5);\n" \
	"struct Ray { float3 o; float tMin; float3 d; float tMax; uint flags; uint mask; uint2 pad; };\n" \
	"StructuredBuffer<Ray> rays : register(t1);\n" \
	"struct Payload { uint4 hit; };\n" \
	"struct Second { uint4 hit; };\n" \
	"typedef BuiltInTriangleIntersectionAttributes Where;\n" \
	"cbuffer Params : register(b0) { uint contribution; uint multiplier; uint miss; uint mark; };\n" \
	"uint number() { return DispatchRaysIndex().y * DispatchRaysDimensions().x + DispatchRaysIndex().x; }\n" \
	"uint4 found() { return uint4(1 + InstanceIndex(), InstanceID(), PrimitiveIndex() | GeometryIndex() << 16 |\n" \
	"	(HitKind() == HIT_KIND_TRIANGLE_FRONT_FACE ? 0x80000000u : 0), asuint(RayTCurrent())); }\n" \
	"RayDesc desc(Ray r) { RayDesc d; d.Origin = r.o; d.TMin = r.tMin; d.Direction = r.d; d.TMax = r.tMax; return d; }\n"
static const char* kPipeFirst = PIPE_COMMON
	"RWByteAddressBuffer hits : register(u0);\n"
	"RWTexture2D<float4> picture : register(u1);\n"
	"ByteAddressBuffer other : register(t2);\n"
	"Texture2D tex : register(t3);\n"
	"SamplerState smp : register(s0);\n"
	"uint4 traced(Ray r) { Payload p; p.hit = 99; TraceRay(Scene, r.flags, r.mask, contribution, multiplier, miss, desc(r), p); return p.hit; }\n"
	"[shader(\"raygeneration\")] void rgMain() { const uint i = number(); hits.Store4(16 * i, traced(rays[i])); }\n"
	"[shader(\"raygeneration\")] void rgPicture()\n"
	"{ const uint4 hit = traced(rays[number()]); hits.Store4(16 * number(), hit);\n"
	"  picture[DispatchRaysIndex().xy] = float4(hit.x & 255, hit.y & 255, (hit.z & 31) + (hit.z >> 16 & 3) * 32 + (hit.z >> 31) * 128, min(asfloat(hit.w) * 8, 255)) / 255.0; }\n"
	// Half of the answers are those of an earlier dispatch.
	"[shader(\"raygeneration\")] void rgHalf() { const uint i = number(); hits.Store4(16 * i, i & 1 ? other.Load4(16 * i) : traced(rays[i])); }\n"
	"[shader(\"miss\")] void missMain(inout Payload p) { p.hit = 0; }\n"
	"[shader(\"miss\")] void missSeven(inout Payload p) { p.hit = 7; }\n"
	"[shader(\"closesthit\")] void hitMain(inout Payload p, Where w) { p.hit = found(); }\n"
	"[shader(\"closesthit\")] void hitTwo(inout Payload p, Where w) { p.hit = found(); p.hit.y = 2; }\n"
	"[shader(\"closesthit\")] void hitTexture(inout Payload p, Where w) { p.hit = found(); p.hit.y = uint(tex.SampleLevel(smp, float2(0.5, 0.5), 0).g * 255 + 0.5); }\n"
	"[shader(\"anyhit\")] void anyOdd(inout Payload p, Where w) { if (!(PrimitiveIndex() & 1)) IgnoreHit(); }\n";
// Functions with the names of those above that do something else, and a constant buffer only they have.
static const char* kPipeSecond = PIPE_COMMON
	"cbuffer Other : register(b1) { uint third; };\n"
	"[shader(\"closesthit\")] void hitMain(inout Payload p, Where w) { p.hit = found(); p.hit.y = third + mark; }\n"
	"[shader(\"miss\")] void missMain(inout Payload p) { p.hit = third + 1; }\n";
// A second ray from where the first one hit: from the closest hit shader, or in the ray generation shader when mark is 1.
static const char* kPipeBounce = PIPE_COMMON
	"RWByteAddressBuffer hits : register(u0);\n"
	"RayDesc onward(float3 at) { RayDesc d; d.Origin = at; d.Direction = float3(0.36, 0.48, 0.8); d.TMin = 0.01; d.TMax = 30; return d; }\n"
	"[shader(\"raygeneration\")] void rgMain()\n"
	"{ const Ray r = rays[number()]; Payload p; p.hit = 99; TraceRay(Scene, 0, 0xff, 0, 0, 0, desc(r), p);\n"
	"  if (mark == 1 && p.hit.x) { Second s; s.hit = 98; TraceRay(Scene, 0, 0xff, 1, 0, 1, onward(r.o + r.d * asfloat(p.hit.w)), s); p.hit = s.hit; }\n"
	"  hits.Store4(16 * number(), p.hit); }\n"
	"[shader(\"miss\")] void missMain(inout Payload p) { p.hit = 0; }\n"
	"[shader(\"miss\")] void missSecond(inout Second p) { p.hit = 5; }\n"
	"[shader(\"closesthit\")] void hitMain(inout Payload p, Where w) { p.hit = found(); }\n"
	"[shader(\"closesthit\")] void hitSecond(inout Second p, Where w) { p.hit = found(); }\n"
	"[shader(\"closesthit\")] void hitBounce(inout Payload p, Where w)\n"
	"{ Second s; s.hit = 98; TraceRay(Scene, 0, 0xff, 1, 0, 1, onward(WorldRayOrigin() + WorldRayDirection() * RayTCurrent()), s); p.hit = s.hit; }\n";
// Only a miss shader, and a ray query beside it.
static const char* kPipeShadow = RAY_SHADOW
	"RWByteAddressBuffer lit : register(u0);\n"
	"struct Payload { uint light; };\n"
	"[shader(\"raygeneration\")] void rgMain()\n"
	"{ const uint2 id = DispatchRaysIndex().xy; const float2 texel = id + 0.5;\n"
	"  RayDesc d; d.Origin = float3(texel.x / 4 - 4, 0, texel.y / 4 - 4); d.Direction = float3(1.5, 6, -1.125) - d.Origin; d.TMin = 0.001; d.TMax = 1;\n"
	"  Payload p; p.light = 50; TraceRay(Scene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER, 0x7f, 0, 0, 0, d, p);\n"
	"  lit.Store(4 * (id.y * 32 + id.x), p.light | grey(texel) << 16); }\n"
	"[shader(\"miss\")] void missMain(inout Payload p) { p.light = 200; }\n";
static const char* kPipeBindless =
	"#include \"IrrBindless.hlsl\"\n"
	"RaytracingAccelerationStructure Scene : register(t5);\n"
	"RWByteAddressBuffer lit : register(u0);\n"
	"struct Payload { float4 color; };\n"
	"[shader(\"raygeneration\")] void rgMain()\n"
	"{ const uint2 id = DispatchRaysIndex().xy;\n"
	"  RayDesc d; d.Origin = float3((id.x + 0.5) / 4, 5, (id.y + 0.5) / 4); d.Direction = float3(0, -1, 0); d.TMin = 0; d.TMax = 10;\n"
	"  Payload p; p.color = 0; TraceRay(Scene, 0, 0xff, 0, 0, 0, d, p); lit.Store(4 * (id.y * 32 + id.x), uint(p.color.g * 255 + 0.5)); }\n"
	"[shader(\"closesthit\")] void hitMain(inout Payload p, BuiltInTriangleIntersectionAttributes w)\n"
	"{ p.color = IrrTextures2D[NonUniformResourceIndex(InstanceID())].Load(int3(1, 1, 0)); }\n";
static const char* kPipeCopy =
	"ByteAddressBuffer from : register(t0);\n"
	"RWByteAddressBuffer to : register(u0);\n"
	"[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { to.Store4(16 * id.x, from.Load4(16 * id.x)); }\n";
static const char* kPipePicture = VS_FLAT
	"Texture2D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Load(int3(i.pos.xy, 0)); }\n";

struct SPipeParams : public video::IShaderConstantSetCallBack
{
	u32 Contribution = 0, Multiplier = 0, Miss = 0, Mark = 0, Third = 3;
	s32 UserData = 0;
	void reset() { Contribution = Multiplier = Miss = Mark = 0; }
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32 userData)
	{
		UserData = userData;
		const char* const names[] = { "contribution", "multiplier", "miss", "mark", "third" };
		const u32 values[] = { Contribution, Multiplier, Miss, Mark, Third };
		for (u32 i = 0; i < 5; ++i)
			if (s->getComputeShaderConstantID(names[i]) >= 0)
				s->setComputeShaderConstant(s->getComputeShaderConstantID(names[i]), &values[i], 1);
	}
};

static video::SShaderStage pipeStage(const char* source, const char* entry)
{
	video::SShaderStage stage;
	stage.Source = source;
	stage.EntryPoint = entry;
	return stage;
}
static video::SRayHitGroup pipeGroup(const video::SShaderStage& closest, const video::SShaderStage& any = video::SShaderStage())
{
	video::SRayHitGroup group;
	group.ClosestHit = closest;
	group.AnyHit = any;
	return group;
}

struct SPipeTest : public SRayTest
{
	SPipeParams* Params;
	s32 Plain, Pictured, Half, Many, Shadow, Copy, Show, Bounce = -1, Loop, Seen = -1;
	video::ITexture* Picture;

	bool rays(s32 type, scene::IComputeBuffer* target, const core::vector3d<u32>& size = core::vector3d<u32>(RaySide, RaySide, 1))
	{
		On->setMaterial(flat(type));
		On->bindComputeBuffer(1, Rays, video::EHBT_SHADER_RESOURCE);
		On->bindComputeBuffer(0, target, video::EHBT_COMPUTE);
		const bool traced = On->dispatchRays(size);
		On->unbindComputeResources();
		On->computeBarrierAll();
		return traced;
	}
	//! What a ray finds when its hits run the groups of Many: x, or 99 for a group that does nothing, and the mark of the shader.
	void verifyGroups(DrawBuffer* hits, const std::vector<SRayPlaced>& world, u32 contribution, u32 multiplier, u32 miss, const char* what)
	{
		// hitMain, hitTwo, the other hitMain, nothing, hitMain and anyOdd, only anyOdd, the other hitMain and anyOdd, hitTexture and anyOdd
		hits->downloadFromGPU();
		long wrong = 0, unsure = 0;
		u32 ran = 0;
		for (u32 i = 0; i < RayCount; ++i)
		{
			const SRayHit want = hit(world, CpuRays[i]);
			if (want.Unsure)
			{
				++unsure;
				continue;
			}
			u32 x = want.Instance, y;
			if (x)
			{
				const u32 group = world[x - 1].Instance.HitGroup + contribution + multiplier * (want.Triangle >> 16 & 0x7fff);
				ran |= 1 << group;
				const u32 marks[8] = { want.Id, 2, Params->Third + Params->Mark, 99, want.Id, 99, Params->Third + Params->Mark, 10 };
				y = marks[group];
				if (group == 3 || group == 5)
					x = 99;
			}
			else
			{
				const u32 misses[4] = { 0, 7, 99, Params->Third + 1 };
				x = y = misses[miss];
			}
			if (hits->getElement(i * 4) != x || hits->getElement(i * 4 + 1) != y)
				if (!wrong++)
					printf("  ray %u: %u %u, wanted %u %u\n", i, hits->getElement(i * 4), hits->getElement(i * 4 + 1), x, y);
		}
		char text[200];
		sprintf_s(text, "%s, groups %x", what, ran);
		ok(wrong == 0 && unsure < RayCount / 20, text, wrong, 0);
	}
};

static bool pipeMaterials(SPipeTest& t)
{
	using namespace video;
	IGPUProgrammingServices* const gpu = t.D->getGPUProgrammingServices();
	SRayTracingDesc plain;
	plain.RayGeneration = pipeStage(kPipeFirst, "rgMain");
	plain.Miss.push_back(pipeStage(kPipeFirst, "missMain"));
	plain.HitGroups.push_back(pipeGroup(pipeStage(kPipeFirst, "hitMain"), pipeStage(kPipeFirst, "anyOdd")));
	plain.MaxPayloadSize = 16;
	plain.Callback = t.Params;
	plain.UserData = 77;
	const s32 references = t.Params->getReferenceCount();
	t.Plain = gpu->addRayTracingMaterial(plain);
	check(t.Params->getReferenceCount() == references + 1, "the material holds its callback", t.Params->getReferenceCount(), references + 1);
	plain.RayGeneration.EntryPoint = "rgPicture";
	t.Pictured = gpu->addRayTracingMaterial(plain);
	plain.RayGeneration.EntryPoint = "rgHalf";
	t.Half = gpu->addRayTracingMaterial(plain);

	// The second source as another string of the same text: one source all the same.
	static const std::string again = kPipeFirst;
	SRayTracingDesc many = plain;
	many.RayGeneration.EntryPoint = "rgMain";
	many.HitGroups.clear();
	const SShaderStage any = pipeStage(again.c_str(), "anyOdd"), first = pipeStage(kPipeFirst, "hitMain"), second = pipeStage(kPipeSecond, "hitMain");
	many.HitGroups.push_back(pipeGroup(first));
	many.HitGroups.push_back(pipeGroup(pipeStage(kPipeFirst, "hitTwo")));
	many.HitGroups.push_back(pipeGroup(second));
	many.HitGroups.push_back(SRayHitGroup());
	many.HitGroups.push_back(pipeGroup(first, any));
	many.HitGroups.push_back(pipeGroup(SShaderStage(), any));
	many.HitGroups.push_back(pipeGroup(second, any));
	many.HitGroups.push_back(pipeGroup(pipeStage(kPipeFirst, "hitTexture"), any));
	many.Miss.push_back(pipeStage(kPipeFirst, "missSeven"));
	many.Miss.push_back(SShaderStage());
	many.Miss.push_back(pipeStage(kPipeSecond, "missMain"));
	t.Many = gpu->addRayTracingMaterial(many);

	SRayTracingDesc shadow;
	shadow.RayGeneration = pipeStage(kPipeShadow, "rgMain");
	shadow.Miss.push_back(pipeStage(kPipeShadow, "missMain"));
	shadow.MaxPayloadSize = 4;
	t.Shadow = gpu->addRayTracingMaterial(shadow);

	SRayTracingDesc bounce;
	bounce.RayGeneration = pipeStage(kPipeBounce, "rgMain");
	bounce.Miss.push_back(pipeStage(kPipeBounce, "missMain"));
	bounce.Miss.push_back(pipeStage(kPipeBounce, "missSecond"));
	bounce.HitGroups.push_back(pipeGroup(pipeStage(kPipeBounce, "hitMain")));
	bounce.HitGroups.push_back(pipeGroup(pipeStage(kPipeBounce, "hitSecond")));
	bounce.Callback = t.Params;
	t.Loop = gpu->addRayTracingMaterial(bounce);
	bool good = true;
	if (t.D->getDriverAttributes().getAttributeAsInt("MaxRayRecursion") > 1)
	{
		bounce.HitGroups[0] = pipeGroup(pipeStage(kPipeBounce, "hitBounce"));
		bounce.MaxRecursion = 2;
		t.Bounce = gpu->addRayTracingMaterial(bounce);
		good = t.Bounce >= 0;
	}
	else
		printf("SKIP: rays from a closest hit shader, MaxRayRecursion is 1\n");
	if (t.D->queryFeature(EVDF_BINDLESS))
	{
		SRayTracingDesc seen;
		seen.RayGeneration = pipeStage(kPipeBindless, "rgMain");
		seen.HitGroups.push_back(pipeGroup(pipeStage(kPipeBindless, "hitMain")));
		t.Seen = gpu->addRayTracingMaterial(seen);
		good = good && t.Seen >= 0;
	}
	else
		printf("SKIP: hits that pick their texture, no EVDF_BINDLESS\n");
	t.Copy = gpu->addComputeShader(kPipeCopy, "main", ECST_CS_5_0, 0);
	t.Show = gpu->addHighLevelShaderMaterial(kPipePicture, "vsMain", EVST_VS_5_0, kPipePicture, "psMain", EPST_PS_5_0,
		(const c8*)0, "main", EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, EMT_SOLID, 0, 0, EGSL_DEFAULT);
	for (const s32 id : { t.Plain, t.Pictured, t.Half, t.Many, t.Shadow, t.Loop, t.Copy, t.Show })
		good = good && id >= 0;
	check(good, "ray tracing materials");
	return good;
}

static void pipeTracing(SPipeTest& t)
{
	using namespace video;
	typedef core::vector3df V;
	SRayShape cube = t.shape({ rayBox(V(-1, -1, -1), V(1, 1, 1)) }), three = t.shape({ rayBox(V(-1, -1, -1), V(1, 1, 1)),
		rayBox(V(-1.5f, 1.25f, -1), V(1.5f, 1.5f, 1)), rayBox(V(-.5f, -1.75f, -.5f), V(.5f, -1.25f, .5f)) });
	IAccelerationStructure* const scene = t.On->createSceneAccelerationStructure(8);
	IAccelerationStructure* const other = t.On->createSceneAccelerationStructure(8);
	std::vector<SRayPlaced> world;
	world.push_back(t.placed(cube, t.place(V(-4, 3, 1)), 1));
	world.push_back(t.placed(cube, t.place(V(4, 3, -1), V(20, 30, 40), V(1.5f, .5f, 1)), 0xffffff));
	world.push_back(t.placed(three, t.place(V(-4, -3, 0), V(10, 80, -35), V(-1, 1, 1)), 2)); // mirrored
	world.push_back(t.placed(cube, t.place(V(4, -3, 1), V(45, 0, 45), V(1.5f, 1, 2)), 3, 0x10));
	world.push_back(t.placed(three, t.place(V(0, 3.5f, 0), V(0, 45, 0)), 4, 0xff, false));
	world.push_back(t.placed(cube, t.place(V(0, -3, 0), V(0, 0, 15), V(1, -1.25f, .75f)), 5, 0xff, false));
	world.push_back(t.placed(cube, t.place(V(0, 0, 2), V(5, 6, 7), V(-1, -1, -1)), 6, 0x82, true, false)); // never culled
	std::vector<SRayPlaced> moved = world;
	for (SRayPlaced& p : moved)
		p.Instance.Transform.setTranslation(p.Instance.Transform.getTranslation() + V(.5f, -.25f, 1));
	DrawBuffer* hits[5];
	for (DrawBuffer*& h : hits)
		h = drawBuffer(RayCount * 4, 0);
	t.Params->reset();

	// ---- one group, beside the same with ray queries, and a picture drawn in the frame
	SMaterial show = flat(t.Show);
	show.setTexture(0, t.Picture);
	bool traced = true;
	t.frame(0, [&]
	{
		t.ok(t.build(scene, world), "a scene is built");
		t.On->bindAccelerationStructure(5, scene);
		traced &= t.rays(t.Plain, hits[0]);
		t.compute(hits[1]);
		t.On->bindComputeTexture(1, t.Picture, true);
		traced &= t.rays(t.Pictured, hits[2]);
		t.rect(show, 0);
		t.On->bindAccelerationStructure(5, 0);
	});
	t.ok(traced, "dispatchRays() says it traced");
	t.ok(t.Params->UserData == 77, "the callback gets its user data", t.Params->UserData, 77);
	t.verify(hits[0], world, "TraceRay", false);
	t.verify(hits[1], world, "RayQuery in the same frame", false);
	t.verify(hits[2], world, "TraceRay into a texture");

	// ---- what one leaves for the next, and a scene that changes between
	t.frame(0, [&]
	{
		t.build(scene, world);
		t.build(other, moved);
		t.On->bindAccelerationStructure(5, scene);
		t.compute(hits[0]);
		t.On->bindComputeBuffer(2, hits[0], EHBT_SHADER_RESOURCE);
		traced &= t.rays(t.Half, hits[1]); // reads what compute wrote
		t.On->setMaterial(flat(t.Copy));
		t.On->bindComputeBuffer(0, hits[1], EHBT_SHADER_RESOURCE);
		t.On->bindComputeBuffer(0, hits[2], EHBT_COMPUTE);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(RayCount / 64, 1, 1)); // reads what the rays wrote
		t.On->unbindComputeResources();
		t.On->computeBarrierAll();
		t.On->bindAccelerationStructure(5, other);
		traced &= t.rays(t.Plain, hits[3]);
		t.build(scene, moved);
		t.On->bindAccelerationStructure(5, scene);
		t.rect(flat(t.Flat), 90);
		traced &= t.rays(t.Plain, hits[4]);
		t.On->bindAccelerationStructure(5, 0);
	});
	t.ok(traced && t.P.at(9, 9) == 90, "a draw between two of them", t.P.at(9, 9), 90);
	t.verify(hits[1], world, "half from a compute shader before it", false);
	t.verify(hits[2], world, "copied by a compute shader after it", false);
	t.verify(hits[3], moved, "another scene", false);
	t.verify(hits[4], moved, "the scene built anew in the frame", false);

	// ---- which shader runs
	std::vector<SRayPlaced> mixed = world;
	const u32 groups[7] = { 1, 2, 0, 7, 4, 5, 3 };
	for (u32 i = 0; i < 7; ++i)
		mixed[i].Instance.HitGroup = groups[i];
	std::vector<SRayPlaced> any = world;
	for (SRayPlaced& p : any)
		p.Instance.HitGroup = p.Instance.Opaque ? 0 : 4;
	const struct { std::vector<SRayPlaced>* World; u32 Contribution, Multiplier, Miss; const char* What; } cases[5] = {
		{ &mixed, 0, 0, 0, "a group for each instance" }, { &mixed, 0, 1, 1, "groups for the parts of a mesh, miss shader 1" },
		{ &any, 2, 0, 2, "groups moved by the ray, no miss shader" }, { &any, 1, 1, 3, "both, the miss shader of the other source" },
		{ &world, 6, 0, 0, "a closest hit and an any hit shader of two sources" } };
	for (const auto& c : cases)
	{
		t.Params->Contribution = c.Contribution;
		t.Params->Multiplier = c.Multiplier;
		t.Params->Miss = c.Miss;
		t.Params->Mark = 40;
		bool built = false;
		t.frame(0, [&]
		{
			built = t.build(scene, *c.World);
			t.On->bindAccelerationStructure(5, scene);
			t.On->bindComputeTexture(3, t.Image, false);
			traced = t.rays(t.Many, hits[0]);
			t.On->bindAccelerationStructure(5, 0);
		});
		t.ok(built && traced, "a scene with hit groups");
		t.verifyGroups(hits[0], *c.World, c.Contribution, c.Multiplier, c.Miss, c.What);
	}
	t.Params->reset();

	// ---- constants that change between two of them in one frame
	std::vector<SRayPlaced> marked(world.begin(), world.begin() + 4);
	for (SRayPlaced& p : marked)
		p.Instance.HitGroup = 2;
	t.frame(0, [&]
	{
		t.build(scene, marked);
		t.On->bindAccelerationStructure(5, scene);
		t.On->bindComputeTexture(3, t.Image, false);
		for (u32 i = 0; i < 2; ++i)
		{
			t.Params->Mark = 10 + i * 20;
			t.rays(t.Many, hits[i]);
		}
		t.On->bindAccelerationStructure(5, 0);
	});
	for (u32 i = 0; i < 2; ++i)
	{
		t.Params->Mark = 10 + i * 20;
		t.verifyGroups(hits[i], marked, 0, 0, 0, i ? "the constants of the second" : "the constants of the first");
	}
	t.Params->reset();

	// ---- shapes of the dispatch: one row, and layers; nothing past the end
	const core::vector3d<u32> sizes[3] = { core::vector3d<u32>(RayCount, 1, 1), core::vector3d<u32>(RaySide, RaySide / 2, 1), core::vector3d<u32>(1, 1, 7) };
	for (const core::vector3d<u32>& size : sizes)
	{
		for (u32 i = 0; i < RayCount * 4; ++i)
			hits[0]->SetElement(i, 12345);
		hits[0]->setDirty();
		t.frame(0, [&]
		{
			t.build(scene, world);
			t.On->bindAccelerationStructure(5, scene);
			t.rays(t.Plain, hits[0], size);
			t.On->bindAccelerationStructure(5, 0);
		});
		hits[0]->downloadFromGPU();
		const u32 count = size.X * size.Y;
		long wrong = 0;
		for (u32 i = 0; i < RayCount; ++i)
		{
			const SRayHit want = t.hit(world, t.CpuRays[i]);
			wrong += i < count ? !want.Unsure && hits[0]->getElement(i * 4) != want.Instance : hits[0]->getElement(i * 4) != 12345;
		}
		char text[80];
		sprintf_s(text, "%u x %u x %u rays", size.X, size.Y, size.Z);
		t.ok(wrong == 0, text, wrong, 0);
	}

	// ---- a second ray from where the first hit
	std::vector<SRayPlaced> solid;
	for (const SRayPlaced& p : world)
		if (p.Instance.Opaque)
			solid.push_back(p);
	for (u32 deep = 0; deep < (t.Bounce >= 0 ? 2u : 1u); ++deep)
	{
		t.Params->Mark = !deep;
		t.frame(0, [&]
		{
			t.build(scene, solid);
			t.On->bindAccelerationStructure(5, scene);
			traced = t.rays(deep ? t.Bounce : t.Loop, hits[deep]);
			t.On->bindAccelerationStructure(5, 0);
		});
		hits[deep]->downloadFromGPU();
		long wrong = 0, second = 0, unsure = 0;
		for (u32 i = 0; i < RayCount; ++i)
		{
			SRay ray = t.CpuRays[i];
			ray.Flags = 0;
			ray.Mask = 0xff;
			const SRayHit one = t.hit(solid, ray);
			SRayHit two;
			if (one.Instance)
			{
				ray.Origin += ray.Direction * one.T;
				ray.Direction.set(.36f, .48f, .8f);
				ray.Min = .01f;
				ray.Max = 30;
				two = t.hit(solid, ray);
				// One that starts in the surface and leaves it at a flat angle could go either way.
				two.Unsure = two.Unsure || (two.Instance && two.T < .05f);
			}
			if (one.Unsure || two.Unsure)
			{
				++unsure;
				continue;
			}
			second += two.Instance != 0;
			const u32 want = !one.Instance ? 0 : two.Instance ? two.Instance : 5;
			if (hits[deep]->getElement(i * 4) != want || (two.Instance && hits[deep]->getElement(i * 4 + 2) != two.Triangle))
				++wrong;
		}
		char text[160];
		sprintf_s(text, "a second ray traced by the %s, %ld hit, %ld unsure", deep ? "closest hit shader" : "ray generation shader", second, unsure);
		t.ok(traced && wrong == 0 && second > 20 && unsure < RayCount / 10, text, wrong, 0);
	}
	t.Params->reset();

	// ---- shadows without a hit group, and a ray query in the same shader
	std::vector<SRayPlaced> roof;
	roof.push_back(t.placed(cube, t.place(V(-1.5f, 1.2f, 1), V(0, 30, 0), V(.5f, 1, .75f))));
	roof.push_back(t.placed(cube, t.place(V(1.8f, 2, .4f), V(20, 10, 45), V(-.6f, .6f, .6f)), 0, 1));
	t.frame(0, [&]
	{
		t.build(scene, roof);
		t.On->bindAccelerationStructure(5, scene);
		t.computeShadow(hits[0]);
		traced = t.rays(t.Shadow, hits[1]);
		t.On->bindAccelerationStructure(5, 0);
	});
	hits[0]->downloadFromGPU();
	hits[1]->downloadFromGPU();
	long wrong = 0, dark = 0;
	for (u32 i = 0; i < RayCount; ++i)
	{
		const u32 want = hits[0]->getElement(i);
		dark += want == 50;
		wrong += hits[1]->getElement(i) != (want | want << 16);
	}
	t.ok(traced && wrong == 0 && dark > 50 && dark < (long)RayCount - 50, "shadows with only a miss shader, and a ray query beside them", wrong, 0);

	// ---- bindless
	if (t.Seen >= 0)
	{
		SRayShape box = t.shape({ rayBox(V(-.25f, -.25f, -.25f), V(.25f, .25f, .25f)) });
		std::vector<ITexture*> textures;
		std::vector<SRayPlaced> shelf;
		for (u32 i = 0; i < 64; ++i)
		{
			textures.push_back(t.D->addTexture(core::dimension2d<u32>(4, 4), (core::stringc("pipeBindless") + core::stringc(i)).c_str(), ECF_A8R8G8B8));
			setTexture(textures[i], 40 + 3 * i);
			shelf.push_back(t.placed(box, SRayTest::place(V(i % 8 + .5f, 0, i / 8 + .5f)), t.On->getBindlessIndex(textures[i])));
		}
		IAccelerationStructure* const boxes = t.On->createSceneAccelerationStructure(64);
		t.frame(0, [&]
		{
			t.build(boxes, shelf);
			t.On->bindAccelerationStructure(5, boxes);
			traced = t.rays(t.Seen, hits[0]);
			t.On->bindAccelerationStructure(5, 0);
		});
		hits[0]->downloadFromGPU();
		wrong = 0;
		for (u32 y = 0; y < RaySide; ++y)
			for (u32 x = 0; x < RaySide; ++x)
			{
				const bool inside = (x % 4 == 1 || x % 4 == 2) && (y % 4 == 1 || y % 4 == 2);
				wrong += hits[0]->getElement(y * RaySide + x) != (inside ? 40 + 3 * (y / 4 * 8 + x / 4) : 0);
			}
		t.ok(traced && wrong == 0, "64 hits pick their texture by index", wrong, 0);
		boxes->drop();
		SRayTest::drop(box);
		for (ITexture* texture : textures)
			t.D->removeTexture(texture);
	}
	for (DrawBuffer* h : hits)
		h->drop();
	scene->drop();
	other->drop();
	SRayTest::drop(cube);
	SRayTest::drop(three);
}

// The compute queue, and outside a scene. Not in a deferred context.
static void pipeQueue(SPipeTest& t)
{
	using namespace video;
	typedef core::vector3df V;
	SRayShape cube = t.shape({ rayBox(V(-1, -1, -1), V(1, 1, 1)) });
	IAccelerationStructure* const scene = t.On->createSceneAccelerationStructure(2);
	std::vector<SRayPlaced> world, moved;
	world.push_back(t.placed(cube, t.place(V(-2, 1, 1), V(20, 30, 40), V(3, 2, 1)), 1));
	moved.push_back(t.placed(cube, t.place(V(2, -1, 0), V(10, 0, 40), V(2, 3, 1)), 2));
	DrawBuffer *hits = drawBuffer(RayCount * 4, 0), *after = drawBuffer(RayCount * 4, 0);
	bool traced = false;
	t.frame(0, [&]
	{
		t.build(scene, world);
		t.D->bindAccelerationStructure(5, scene);
		t.D->beginQueue(EGQ_COMPUTE);
		traced = t.rays(t.Plain, hits);
		t.D->endQueue();
		t.build(scene, moved);
		traced = t.rays(t.Plain, after) && traced;
		t.D->bindAccelerationStructure(5, 0);
	});
	t.ok(traced, "rays on the compute queue");
	t.verify(hits, world, "on the compute queue, before a change", false);
	t.verify(after, moved, "and after it", false);

	t.D->beginScene(true, true, SColor(0));
	t.D->endScene();
	t.build(scene, world);
	t.D->bindAccelerationStructure(5, scene);
	traced = t.rays(t.Plain, hits);
	t.D->bindAccelerationStructure(5, 0);
	t.ok(traced, "rays outside a scene");
	t.verify(hits, world, "outside a scene", false);

	// ---- more groups than fit a small table, the last one in use
	SRayTracingDesc large;
	large.RayGeneration = pipeStage(kPipeFirst, "rgMain");
	large.Miss.push_back(pipeStage(kPipeFirst, "missMain"));
	for (u32 i = 0; i < 4001; ++i)
		large.HitGroups.push_back(i % 3 ? SRayHitGroup() : pipeGroup(pipeStage(i % 2 ? kPipeFirst : kPipeSecond, "hitMain")));
	large.HitGroups[4000] = pipeGroup(pipeStage(kPipeFirst, "hitMain"));
	large.Callback = t.Params;
	const s32 type = t.D->getGPUProgrammingServices()->addRayTracingMaterial(large);
	world[0].Instance.HitGroup = 4000;
	t.frame(0, [&]
	{
		t.build(scene, world);
		t.D->bindAccelerationStructure(5, scene);
		traced = t.rays(type, hits);
		t.D->bindAccelerationStructure(5, 0);
	});
	t.ok(type >= 0 && traced, "a material with 4001 hit groups");
	t.verify(hits, world, "the last of 4001 hit groups", false);
	hits->drop();
	after->drop();
	scene->drop();
	SRayTest::drop(cube);
}

//! See rayRefusals().
static void pipeRefusals(SPipeTest& t)
{
	using namespace video;
	auto refused = [&](const char* line, const char* what, const std::function<bool()>& call)
	{
		const long before = t.Log->times(line);
		const bool any = call() || call();
		const long lines = t.Log->times(line) - before;
		t.ok(!any, what);
		if (!*t.Prefix) // once per driver
			check(lines == 1, "and says so once", lines, 1);
	};
	SRayShape cube = t.shape({ rayBox(core::vector3df(-1, -1, -1), core::vector3df(1, 1, 1)) });
	IAccelerationStructure* const scene = t.On->createSceneAccelerationStructure(1);
	std::vector<SRayPlaced> world(1, t.placed(cube, core::matrix4()));
	DrawBuffer* const hits = drawBuffer(RayCount * 4, 0);
	for (u32 i = 0; i < RayCount * 4; ++i)
		hits->SetElement(i, 12345);
	hits->setDirty();
	auto untouched = [&]
	{
		hits->downloadFromGPU();
		for (u32 i = 0; i < RayCount * 4; ++i)
			if (hits->getElement(i) != 12345)
				return false;
		return true;
	};
	t.frame(0, [&]
	{
		t.build(scene, world);
		t.On->bindAccelerationStructure(5, scene);
		refused("the size is 0", "no rays", [&] { return t.rays(t.Plain, hits, core::vector3d<u32>(8, 0, 1)); });
		refused("more than 2^30 rays", "too many rays", [&] { return t.rays(t.Plain, hits, core::vector3d<u32>(1 << 16, 1 << 14, 2)); });
		if (!t.Control) // a recording only knows when it is played
		{
			refused("not one of addRayTracingMaterial", "rays with a compute shader, and with a material for drawing", [&] { return t.rays(t.Compute, hits) || t.rays(t.Flat, hits); });
		}
		else
			t.rays(t.Compute, hits);
		// The other way round.
		t.On->setMaterial(flat(t.Plain));
		t.On->bindComputeBuffer(1, t.Rays, EHBT_SHADER_RESOURCE);
		t.On->bindComputeBuffer(0, hits, EHBT_COMPUTE);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		t.On->unbindComputeResources();
		std::vector<SRayPlaced> past = world;
		past[0].Instance.HitGroup = 1;
		t.ok(t.build(scene, past), "a scene whose hit group only some materials have");
		if (!t.Control)
			refused("a HitGroup the material does not have", "a hit group too far", [&] { return t.rays(t.Plain, hits); });
		else
			t.rays(t.Plain, hits);
		past[0].Instance.HitGroup = 1 << 24;
		refused("24 bits", "a hit group of 25 bits", [&] { return t.build(scene, past); });
		t.On->bindAccelerationStructure(5, 0);
	});
	t.ok(untouched(), "and none of them wrote anything");

	if (!t.Control)
	{
		IGPUProgrammingServices* const gpu = t.D->getGPUProgrammingServices();
		SRayTracingDesc good;
		good.RayGeneration = pipeStage(kPipeFirst, "rgMain");
		good.Miss.push_back(pipeStage(kPipeFirst, "missMain"));
		good.HitGroups.push_back(pipeGroup(pipeStage(kPipeFirst, "hitMain")));
		good.Callback = t.Params;
		const s32 references = t.Params->getReferenceCount();
		SRayTracingDesc bad = good;
		bad.RayGeneration = SShaderStage();
		refused("the ray generation shader has to be there", "no ray generation shader", [&] { return gpu->addRayTracingMaterial(bad) >= 0; });
		bad = good;
		bad.MaxRecursion = 0;
		refused("MaxRecursion is 0", "no recursion at all", [&] { return gpu->addRayTracingMaterial(bad) >= 0; });
		bad.MaxRecursion = t.D->getDriverAttributes().getAttributeAsInt("MaxRayRecursion") + 1;
		t.ok(gpu->addRayTracingMaterial(bad) < 0, "deeper than MaxRayRecursion");
		bad = good;
		bad.MaxPayloadSize = 0;
		refused("MaxPayloadSize is 0", "no payload", [&] { return gpu->addRayTracingMaterial(bad) >= 0; });
		const auto fails = [&](const char* line, const char* what)
		{
			const long before = t.Log->times(line);
			const bool any = gpu->addRayTracingMaterial(bad) >= 0;
			t.ok(!any && t.Log->times(line) > before, what, any, 0);
		};
		bad = good;
		bad.Miss[0].EntryPoint = "missNowhere";
		fails("missNowhere", "a function that is not in the source");
		bad = good;
		bad.Miss[0].EntryPoint = "hitMain";
		fails("[shader(\"miss\")]", "a function of another stage");
		bad = good;
		bad.HitGroups[0].ClosestHit.Source = "this is no shader";
		fails("ray tracing", "a source that does not compile");
		static const std::string clash = std::string(PIPE_COMMON).replace(std::string(PIPE_COMMON).find("uint contribution; uint multiplier;"), 35, "uint contribution;") +
			"[shader(\"closesthit\")] void hitMain(inout Payload p, Where w) { p.hit = found() + mark; }\n";
		bad = good;
		bad.HitGroups[0].ClosestHit.Source = clash.c_str();
		fails("declare different things", "a constant buffer that is another one in the second source");
		t.ok(t.Params->getReferenceCount() == references, "a refused material lets go of its callback", t.Params->getReferenceCount(), references);
	}
	hits->drop();
	scene->drop();
	SRayTest::drop(cube);
}

//! Every call without the feature.
static void pipeAbsent(video::IVideoDriver* d, SCacheLog& log, const char* what)
{
	video::SRayTracingDesc desc;
	desc.RayGeneration = pipeStage(kPipeFirst, "rgMain");
	const auto any = [&](video::IVideoDriver* on) { return on->dispatchRays(core::vector3d<u32>(1, 1, 1)); };
	video::IGPUProgrammingServices* const gpu = d->getGPUProgrammingServices();
	d->beginScene(true, true, video::SColor(255, 0, 0, 0));
	const bool some = any(d) || any(d) || (gpu && gpu->addRayTracingMaterial(desc) >= 0);
	check(!some && !d->queryFeature(video::EVDF_RAY_TRACING_PIPELINE), what);
	const long lines = log.times("EVDF_RAY_TRACING_PIPELINE is absent"), depth = d->getDriverAttributes().getAttributeAsInt("MaxRayRecursion");
	check(lines == 1, "and says so once", lines, 1);
	check(depth == 0, "MaxRayRecursion is 0", depth, 0);
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		video::IDeferredContext* control = ctx->getDeferredContextControl();
		control->beginRecording();
		check(!any(ctx) && !ctx->queryFeature(video::EVDF_RAY_TRACING_PIPELINE), "nor in a deferred context");
		d->executeDeferredContext(control);
		ctx->drop();
	}
	d->endScene();
}

static void pipeChecks(video::E_DRIVER_TYPE type)
{
	SCacheLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = video::EDT_NULL;
	params.LoggingLevel = ELL_WARNING;
	params.EventReceiver = &log;
	IrrlichtDevice* device = createDeviceEx(params);
	pipeAbsent(device->getVideoDriver(), log, "null driver: no ray tracing materials");
	device->drop();

	log.Text.clear();
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true;
	device = createDeviceEx(params);
	check(device != 0, "device without PreferShaderModel6");
	if (!device)
		return;
	pipeAbsent(device->getVideoDriver(), log, "no ray tracing materials without shader model 6");
	device->drop();

	log.Text.clear();
	params.PreferShaderModel6 = true;
	device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	const bool present = d->queryFeature(video::EVDF_RAY_TRACING_PIPELINE);
	check(!present || d->queryFeature(video::EVDF_RAY_QUERY), "EVDF_RAY_TRACING_PIPELINE only with ray queries");
	if (!present)
	{
		printf("SKIP: what needs EVDF_RAY_TRACING_PIPELINE, which this device has not\n");
		pipeAbsent(d, log, "no ray tracing materials on this device");
	}
	else
	{
		printf("MaxRayRecursion %d\n", d->getDriverAttributes().getAttributeAsInt("MaxRayRecursion"));
		SPipeTest t;
		t.Device = device;
		t.D = t.On = d;
		t.Control = 0;
		t.Log = &log;
		t.Target = d->addRenderTargetTexture(core::dimension2d<u32>(RaySide, RaySide), "ray", video::ECF_A8R8G8B8);
		t.Picture = d->addUAVTexture(core::dimension2d<u32>(RaySide, RaySide), "rayPicture", video::ECF_A32B32G32R32F);
		d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
		t.Image = d->addTexture(core::dimension2d<u32>(8, 8), "rayImage", video::ECF_A8R8G8B8);
		setTexture(t.Image, 10);
		t.CpuRays = rayBundle();
		t.Rays = layoutBuffer<SRay>(RayCount);
		for (u32 i = 0; i < RayCount; ++i)
			t.Rays->SetElement(i, t.CpuRays[i]);
		t.Chosen = new SRayChosen();
		t.Params = new SPipeParams();
		if (rayMaterials(t) && pipeMaterials(t))
		{
			pipeTracing(t);
			pipeQueue(t);
			pipeRefusals(t);
			if (video::IVideoDriver* ctx = d->createDeferredContext())
			{
				check(ctx->queryFeature(video::EVDF_RAY_TRACING_PIPELINE), "deferred: EVDF_RAY_TRACING_PIPELINE");
				t.On = ctx;
				t.Control = ctx->getDeferredContextControl();
				t.Prefix = "deferred: ";
				pipeTracing(t);
				pipeRefusals(t);
				ctx->drop();
			}
		}
		for (Mesh* mesh : t.Meshes)
			mesh->drop();
		t.Rays->drop();
		t.Chosen->drop();
		validationCheck(d);
		if (gQueue)
			gQueue->Release();
		gQueue = 0;
		device->drop();
		check(t.Params->getReferenceCount() == 1, "the driver lets go of the callback", t.Params->getReferenceCount(), 1);
		t.Params->drop();
		printf("%s", log.Text.c_str());
		return;
	}
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	printf("%s", log.Text.c_str());
}
