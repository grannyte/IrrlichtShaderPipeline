// Acceleration structures and RayQuery, against rays traced here on the CPU. The tracing part runs on the driver and again
// in a deferred context.

struct SRay
{
	core::vector3df Origin;
	f32 Min;
	core::vector3df Direction;
	f32 Max;
	u32 Flags, Mask, Pad[2];
};
static const u32 RaySide = 32, RayCount = RaySide * RaySide;

// What isn't opaque only counts for odd triangles.
#define RAY_TRACE \
	"RaytracingAccelerationStructure Scene : register(t5);\n" \
	"struct Ray { float3 o; float tMin; float3 d; float tMax; uint flags; uint mask; uint2 pad; };\n" \
	"StructuredBuffer<Ray> rays : register(t1);\n" \
	"uint4 trace(Ray r)\n" \
	"{ RayQuery<RAY_FLAG_NONE> q; RayDesc d; d.Origin = r.o; d.TMin = r.tMin; d.Direction = r.d; d.TMax = r.tMax;\n" \
	"  q.TraceRayInline(Scene, r.flags, r.mask, d);\n" \
	"  while (q.Proceed()) if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && (q.CandidatePrimitiveIndex() & 1)) q.CommitNonOpaqueTriangleHit();\n" \
	"  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return 0;\n" \
	"  return uint4(1 + q.CommittedInstanceIndex(), q.CommittedInstanceID(), q.CommittedPrimitiveIndex() | q.CommittedGeometryIndex() << 16 |\n" \
	"    (q.CommittedTriangleFrontFace() ? 0x80000000u : 0), asuint(q.CommittedRayT())); }\n" \
	"float4 shorter(uint4 hit) { return float4(hit.x & 255, hit.y & 255, (hit.z & 31) + (hit.z >> 16 & 3) * 32 + (hit.z >> 31) * 128, asfloat(hit.w) * 8) / 255.0; }\n"
static const char* kRayCompute = RAY_TRACE
	"RWByteAddressBuffer hits : register(u0);\n"
	"[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { hits.Store4(16 * id.x, trace(rays[id.x])); }\n";
static const char* kRayPixel = VS_FLAT RAY_TRACE
	"float4 psMain(VSOut i) : SV_Target { return shorter(trace(rays[uint(i.pos.y) * 32 + uint(i.pos.x)])); }\n";
// One ray for each corner; all four are the same one.
static const char* kRayVertex = RAY_TRACE
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = shorter(trace(rays[uint(i.col.r * 255.0 + 0.5)])); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kRayMesh = RAY_TRACE
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"cbuffer Params : register(b0) { uint chosen; };\n"
	"[outputtopology(\"triangle\")] [numthreads(1, 1, 1)]\n"
	"void msMain(out vertices VSOut v[3], out indices uint3 t[1])\n"
	"{ SetMeshOutputCounts(3, 1); const float4 hit = shorter(trace(rays[chosen])); t[0] = uint3(0, 1, 2);\n"
	"  for (uint i = 0; i < 3; ++i) { v[i].pos = float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.5, 1); v[i].col = hit; } }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
// A floor of 8 by 8 at height 0 and a light.
#define RAY_SHADOW \
	"RaytracingAccelerationStructure Scene : register(t5);\n" \
	"uint grey(float2 texel)\n" \
	"{ RayDesc d; d.Origin = float3(texel.x / 4 - 4, 0, texel.y / 4 - 4); d.Direction = float3(1.5, 6, -1.125) - d.Origin; d.TMin = 0.001; d.TMax = 1;\n" \
	"  RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;\n" \
	"  q.TraceRayInline(Scene, RAY_FLAG_NONE, 0x7f, d); q.Proceed(); return q.CommittedStatus() == COMMITTED_NOTHING ? 200 : 50; }\n"
static const char* kRayShadowCompute = RAY_SHADOW
	"RWByteAddressBuffer lit : register(u0);\n"
	"[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { lit.Store(4 * (id.y * 32 + id.x), grey(id.xy + 0.5)); }\n";
static const char* kRayShadowPixel = VS_FLAT RAY_SHADOW
	"float4 psMain(VSOut i) : SV_Target { return (grey(i.pos.xy) / 255.0).xxxx; }\n";
// The texture of slot 5 and the structure of slot 5 in one frame.
static const char* kRaySlotTexture = VS_FLAT
	"Texture2D tex : register(t5);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Load(int3(1, 1, 0)); }\n";
// Seen from above; the id of what a ray hits is the bindless index of its texture.
#define RAY_BINDLESS \
	"#include \"IrrBindless.hlsl\"\n" \
	"RaytracingAccelerationStructure Scene : register(t5);\n" \
	"float4 seen(float2 pixel)\n" \
	"{ RayDesc d; d.Origin = float3(pixel.x / 4, 5, pixel.y / 4); d.Direction = float3(0, -1, 0); d.TMin = 0; d.TMax = 10;\n" \
	"  RayQuery<RAY_FLAG_FORCE_OPAQUE> q; q.TraceRayInline(Scene, RAY_FLAG_NONE, 0xff, d); q.Proceed();\n" \
	"  if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return 0;\n" \
	"  return IrrTextures2D[NonUniformResourceIndex(q.CommittedInstanceID())].Load(int3(1, 1, 0)); }\n"
static const char* kRayBindlessPixel = VS_FLAT RAY_BINDLESS "float4 psMain(VSOut i) : SV_Target { return seen(i.pos.xy); }\n";
static const char* kRayBindlessCompute = RAY_BINDLESS
	"RWByteAddressBuffer lit : register(u0);\n"
	"[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { lit.Store(4 * (id.y * 32 + id.x), uint(seen(id.xy + 0.5).g * 255 + 0.5)); }\n";
static const char* kRayMove =
	"struct Element { float3 pos; float2 other; };\n"
	"RWStructuredBuffer<Element> points : register(u0);\n"
	"[numthreads(8, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ if (id.x < 8) points[id.x].pos = float3(id.x & 1 ? 1.5 : -0.5, id.x & 2 ? 2 : -1, id.x & 4 ? 1 : -1.25); }\n";
static const char* kRayStream =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct GSIn { float3 pos : POSITION; float4 col : COLOR0; };\n"
	"GSIn vsMain(VSIn i) { GSIn o; o.pos = i.pos * float3(2, 1.5, 1) + float3(0.25, 0, i.pos.x); o.col = i.col; return o; }\n"
	"struct SOVert { float3 pos : POSITION; float4 col : COLOR0; };\n"
	"[maxvertexcount(3)]\n"
	"void gsMain(triangle GSIn input[3], inout TriangleStream<SOVert> stream)\n"
	"{ for (int k = 0; k < 3; ++k) { SOVert v; v.pos = input[k].pos; v.col = input[k].col; stream.Append(v); } }\n"
	"float4 psMain(SOVert i) : SV_Target { return i.col; }\n";

template<u32 Bytes> struct SRayVertex
{
	u8 Data[Bytes];
	bool operator==(const SRayVertex& other) const { return !memcmp(this, &other, sizeof(other)); }
};
struct SRayElement { core::vector3df Pos; f32 Other[2]; };

//! A mesh as the driver has it and as the CPU traces it.
struct SRayPart
{
	std::vector<core::vector3df> Points;
	std::vector<u32> Indices; // none: every three points
	scene::IMeshBuffer* Buffer = 0;
	u32 triangles() const { return (u32)(Indices.empty() ? Points.size() : Indices.size()) / 3; }
	const core::vector3df& corner(u32 triangle, u32 i) const { return Points[Indices.empty() ? triangle * 3 + i : Indices[triangle * 3 + i]]; }
};
struct SRayShape
{
	std::vector<SRayPart> Parts;
	video::IAccelerationStructure* S = 0;
};
struct SRayPlaced
{
	SRayShape Shape;
	video::SRayInstance Instance;
};
struct SRayHit
{
	u32 Instance = 0, Id = 0, Triangle = 0; // as the shader gives them
	f32 T = 0;
	bool Unsure = false; // passes an edge
};

static SRayPart rayBox(const core::vector3df& a, const core::vector3df& b)
{
	SRayPart part;
	for (u32 i = 0; i < 8; ++i)
		part.Points.push_back(core::vector3df(i & 1 ? b.X : a.X, i & 2 ? b.Y : a.Y, i & 4 ? b.Z : a.Z));
	const u32 faces[6][4] = { { 0, 2, 3, 1 }, { 5, 7, 6, 4 }, { 4, 6, 2, 0 }, { 1, 3, 7, 5 }, { 2, 6, 7, 3 }, { 4, 0, 1, 5 } };
	for (const u32* f : faces)
		for (const u32 i : { 0, 1, 2, 0, 2, 3 })
			part.Indices.push_back(f[i]);
	return part;
}

struct SRayChosen : public video::IShaderConstantSetCallBack
{
	u32 Chosen = 0;
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32) { s->setVertexShaderConstant(s->getVertexShaderConstantID("chosen"), &Chosen, 1); }
};

struct SRayTest : public SStateTest
{
	s32 MeshStage = -1;
	SRayChosen* Chosen;
	s32 Compute, Pixel, Vertex, ShadowCompute, ShadowPixel, Flat, SlotTexture, Move, Stream;
	video::IVertexDescriptor *Float4, *Half, *Snorm, *Captured, *Short;
	video::ITexture* Image;
	scene::ComputeBuffer<SRay>* Rays;
	std::vector<SRay> CpuRays;
	SCacheLog* Log;

	void ok(bool good, const char* what, long got = 0, long want = 1)
	{
		char text[200];
		sprintf_s(text, "%s%s", Prefix, what);
		check(good, text, got, want);
	}

	//! `format` 0: S3DVertex, 1: Float4, 2: Half, 3: Snorm.
	scene::IMeshBuffer* buffer(const SRayPart& part, u32 format = 0, video::E_INDEX_TYPE type = video::EIT_16BIT, scene::E_HARDWARE_MAPPING mapping = scene::EHM_STATIC)
	{
		scene::IMeshBuffer* mb = format == 1 ? (scene::IMeshBuffer*)new scene::CMeshBuffer<SRayVertex<16> >(Float4, type) :
			format == 2 ? (scene::IMeshBuffer*)new scene::CMeshBuffer<SRayVertex<12> >(Half, type) :
			format == 3 ? (scene::IMeshBuffer*)new scene::CMeshBuffer<SRayVertex<12> >(Snorm, type) : (scene::IMeshBuffer*)new Mesh(D->getVertexDescriptor(0), type);
		for (const core::vector3df& p : part.Points)
		{
			const f32 xyz[4] = { p.X, p.Y, p.Z, 77 };
			if (format == 0)
			{
				const video::S3DVertex v(p.X, p.Y, p.Z, 0, 0, 1, video::SColor(255, 9, 9, 9), 0, 0);
				mb->getVertexBuffer(0)->addVertex(&v);
			}
			else if (format == 1)
				mb->getVertexBuffer(0)->addVertex(xyz);
			else
			{
				u16 packed[6] = { 1, 2 };
				for (u32 k = 0; k < 3; ++k)
					packed[2 + k] = format == 2 ? toHalf(xyz[k]) : (u16)(s16)floorf(xyz[k] * 32767 + .5f);
				mb->getVertexBuffer(0)->addVertex(packed);
			}
		}
		for (const u32 i : part.Indices)
			mb->getIndexBuffer()->addIndex(i);
		mb->setHardwareMappingHint(mapping);
		mb->setDirty();
		return mb;
	}
	SRayShape shape(std::vector<SRayPart> parts, bool update = false, u32 format = 0, video::E_INDEX_TYPE type = video::EIT_16BIT,
		scene::E_HARDWARE_MAPPING mapping = scene::EHM_STATIC)
	{
		SRayShape s;
		core::array<video::SRayGeometry> geometry;
		for (SRayPart& part : parts)
		{
			part.Buffer = buffer(part, format, type, mapping);
			geometry.push_back(video::SRayGeometry(part.Buffer));
		}
		s.Parts = parts;
		s.S = On->createMeshAccelerationStructure(geometry, update);
		if (!s.S)
			ok(false, "a mesh is made");
		return s;
	}
	static void drop(SRayShape& s)
	{
		for (SRayPart& part : s.Parts)
			part.Buffer->drop();
		if (s.S)
			s.S->drop();
		s = SRayShape();
	}

	static core::matrix4 place(const core::vector3df& at, const core::vector3df& degrees = core::vector3df(0, 0, 0),
		const core::vector3df& scale = core::vector3df(1, 1, 1))
	{
		core::matrix4 turn, size;
		turn.setRotationDegrees(degrees);
		turn.setTranslation(at);
		size.setScale(scale);
		return turn * size;
	}
	static SRayPlaced placed(const SRayShape& shape, const core::matrix4& transform, u32 id = 0, u8 mask = 0xff, bool opaque = true, bool cull = true)
	{
		SRayPlaced p;
		p.Shape = shape;
		p.Instance.Mesh = shape.S;
		p.Instance.Transform = transform;
		p.Instance.Id = id;
		p.Instance.Mask = mask;
		p.Instance.Opaque = opaque;
		p.Instance.BackfaceCulling = cull;
		return p;
	}
	bool build(video::IAccelerationStructure* scene, const std::vector<SRayPlaced>& world)
	{
		std::vector<video::SRayInstance> instances;
		for (const SRayPlaced& p : world)
			instances.push_back(p.Instance);
		return On->buildSceneAccelerationStructure(scene, instances.data(), (u32)instances.size());
	}

	static SRayHit hit(const std::vector<SRayPlaced>& world, const SRay& r, bool shadow = false)
	{
		SRayHit best;
		f32 nearest = r.Max;
		for (u32 i = 0; i < world.size(); ++i)
		{
			const video::SRayInstance& instance = world[i].Instance;
			if (!instance.Mesh || !(instance.Mask & r.Mask))
				continue;
			const bool opaque = instance.Opaque || (r.Flags & 1) || shadow;
			if (((r.Flags & 0x40) && opaque) || ((r.Flags & 0x80) && !opaque))
				continue;
			for (u32 g = 0; g < world[i].Shape.Parts.size(); ++g)
			{
				const SRayPart& part = world[i].Shape.Parts[g];
				for (u32 k = 0; k < part.triangles(); ++k)
				{
					core::vector3df p[3];
					for (u32 c = 0; c < 3; ++c)
						instance.Transform.transformVect(p[c], part.corner(k, c));
					const core::vector3df e1 = p[1] - p[0], e2 = p[2] - p[0], n = e1.crossProduct(e2);
					const f32 facing = n.dotProduct(r.Direction); // clockwise is the front: against the ray
					if (facing == 0 || (!opaque && !(k & 1)))
						continue;
					if (instance.BackfaceCulling && (((r.Flags & 0x10) && facing > 0) || ((r.Flags & 0x20) && facing < 0)))
						continue;
					const f32 t = n.dotProduct(p[0] - r.Origin) / facing;
					const core::vector3df at = r.Origin + r.Direction * t - p[0];
					const f32 v = at.crossProduct(e2).dotProduct(n) / n.getLengthSQ(), w = e1.crossProduct(at).dotProduct(n) / n.getLengthSQ();
					const f32 inside = core::min_(v, w, 1 - v - w);
					const f32 edge = 2e-4f, near_ = edge * r.Max;
					if (!(t > r.Min) || t > nearest + near_ || inside < -edge)
						continue;
					if (inside < edge || (best.Instance && fabsf(t - best.T) < near_) || fabsf(facing) < 1e-3f * n.getLength() * r.Direction.getLength())
						best.Unsure = true;
					if (t < nearest)
					{
						best.Instance = 1 + i;
						best.Id = instance.Id;
						best.Triangle = k | g << 16 | (facing < 0 ? 0x80000000u : 0);
						best.T = nearest = t;
					}
				}
			}
		}
		return best;
	}

	void bindRays(video::IAccelerationStructure* scene)
	{
		On->bindGraphicsBuffer(1, Rays);
		On->bindAccelerationStructure(5, scene);
	}
	//! Traces the rays in a compute shader.
	void compute(DrawBuffer* hits)
	{
		On->setMaterial(flat(Compute));
		On->bindComputeBuffer(1, Rays, video::EHBT_SHADER_RESOURCE);
		On->bindComputeBuffer(0, hits, video::EHBT_COMPUTE);
		On->dispatchComputeShaderBound(core::vector3d<u32>(RayCount / 64, 1, 1));
		On->unbindComputeResources();
		On->computeBarrierAll();
	}
	void computeShadow(DrawBuffer* lit)
	{
		On->setMaterial(flat(ShadowCompute));
		On->bindComputeBuffer(0, lit, video::EHBT_COMPUTE);
		On->dispatchComputeShaderBound(core::vector3d<u32>(RaySide / 8, RaySide / 8, 1));
		On->unbindComputeResources();
		On->computeBarrierAll();
	}
	//! After the frame: what compute() left, and the picture unless `pictured` is false.
	void verify(DrawBuffer* hits, const std::vector<SRayPlaced>& world, const char* what, bool pictured = true)
	{
		hits->downloadFromGPU();
		long wrong = 0, wrongPixels = 0, unsure = 0, found = 0;
		for (u32 i = 0; i < RayCount; ++i)
		{
			const SRayHit want = hit(world, CpuRays[i]);
			if (want.Unsure)
			{
				++unsure;
				continue;
			}
			found += want.Instance != 0;
			u32 got[4];
			for (u32 k = 0; k < 4; ++k)
				got[k] = hits->getElement(i * 4 + k);
			f32 t;
			memcpy(&t, &got[3], 4);
			if (got[0] != want.Instance || got[1] != want.Id || got[2] != want.Triangle || !(fabsf(t - want.T) <= 1e-3f * (1 + want.T)))
			{
				if (!wrong++)
					printf("  ray %u flags %x mask %x: instance %u id %u triangle %x t %f, wanted %u %u %x %f\n", i, CpuRays[i].Flags, CpuRays[i].Mask,
						got[0], got[1], got[2], t, want.Instance, want.Id, want.Triangle, want.T);
			}
			const u32 z = want.Triangle;
			const long pixel[4] = { (long)want.Instance & 255, (long)want.Id & 255, (long)((z & 31) + (z >> 16 & 3) * 32 + (z >> 31) * 128), core::min_((long)(want.T * 8 + .5f), 255l) };
			const u8* const rgba = P.Data[i / RaySide][i % RaySide];
			if (rgba[0] != pixel[0] || rgba[1] != pixel[1] || rgba[2] != pixel[2] || !close(rgba[3], pixel[3]))
				++wrongPixels;
		}
		char text[200];
		sprintf_s(text, "%s, compute shader, %ld of %u hit, %ld at an edge", what, found, RayCount, unsure);
		ok(wrong == 0 && unsure < RayCount / 20, text, wrong, 0);
		if (pictured)
		{
			sprintf_s(text, "%s, pixel shader", what);
			ok(wrongPixels == 0, text, wrongPixels, 0);
		}
	}
	//! A frame that does `before`, then traces in both kinds of shader.
	template<class T> void trace(video::IAccelerationStructure* scene, const std::vector<SRayPlaced>& world, const char* what, const T& before)
	{
		DrawBuffer* hits = drawBuffer(RayCount * 4, 0);
		frame(0, [&]
		{
			before();
			bindRays(scene);
			compute(hits);
			rect(flat(Pixel), 0);
			bindRays(0);
			On->unbindGraphicsBuffers();
		});
		verify(hits, world, what);
		hits->drop();
	}
	void trace(video::IAccelerationStructure* scene, const std::vector<SRayPlaced>& world, const char* what)
	{
		trace(scene, world, what, [&] { ok(build(scene, world), "a scene is built"); });
	}
};

static std::vector<SRay> rayBundle()
{
	std::vector<SRay> rays;
	u32 dice = 4711;
	auto random = [&](f32 from, f32 to)
	{
		dice = dice * 1664525u + 1013904223u;
		return from + (to - from) * (dice >> 8) / 16777216.f;
	};
	const u32 flags[] = { 0, 0x10, 0x20, 1, 0x40, 0x80, 0x11 }, masks[] = { 0xff, 0x0f, 0xf0, 0x01 };
	for (u32 i = 0; i < RayCount; ++i)
	{
		SRay r = {};
		r.Origin.X = random(-9, 9);
		r.Origin.Y = random(-9, 9);
		r.Origin.Z = i & 1 ? 9.f : -9.f;
		core::vector3df to;
		to.X = random(-6, 6);
		to.Y = random(-6, 6);
		to.Z = random(-3, 3);
		r.Direction = (to - r.Origin).normalize();
		r.Min = .001f;
		r.Max = i % 11 ? 30.f : 9.f;
		r.Flags = flags[i % 7];
		r.Mask = masks[i / 7 % 4];
		rays.push_back(r);
	}
	return rays;
}

// Instances: transformations, masks, ids, culling, formats of the positions.
static void rayScenes(SRayTest& t)
{
	using namespace video;
	typedef core::vector3df V;
	const SRayPart cube = rayBox(V(-1, -1, -1), V(1, 1, 1)), small = rayBox(V(-.5f, -.5f, -.5f), V(.5f, .5f, .5f));
	SRayPart loose; // without indices
	for (u32 i = 0; i < cube.Indices.size(); ++i)
		loose.Points.push_back(cube.Points[cube.Indices[i]]);
	SRayPart slab = rayBox(V(-1.5f, 1.25f, -1), V(1.5f, 1.5f, 1));

	SRayShape plain = t.shape({ cube }), wide = t.shape({ cube }, false, 1, EIT_32BIT), half = t.shape({ cube }, false, 2),
		snorm = t.shape({ small }, false, 3), bare = t.shape({ loose }), two = t.shape({ cube, slab, small }, false, 0, EIT_16BIT, scene::EHM_DYNAMIC);
	for (core::vector3df& p : snorm.Parts[0].Points)
		p = V(floorf(p.X * 32767 + .5f), floorf(p.Y * 32767 + .5f), floorf(p.Z * 32767 + .5f)) / 32767.f;

	IAccelerationStructure* scene = t.On->createSceneAccelerationStructure(20);
	t.ok(scene && scene->isScene() && !plain.S->isScene() && scene->getDriverType() == t.D->getDriverType() && plain.S->getMemorySize() && scene->getMemorySize(), "structures and what they say");
	if (!scene)
		return;

	std::vector<SRayPlaced> world, none;
	t.trace(scene, none, "a scene as it is made", [] {});
	t.trace(0, none, "a slot without a scene", [] {});
	t.trace(scene, none, "a scene of nothing");

	world.push_back(t.placed(plain, core::matrix4()));
	t.trace(scene, world, "one cube");
	world.clear();
	world.push_back(t.placed(plain, t.place(V(-4, 3, 1)), 1));
	world.push_back(t.placed(wide, t.place(V(4, 3, -1), V(20, 30, 40), V(1.5f, .5f, 1)), 0xffffff));
	world.push_back(t.placed(half, t.place(V(-4, -3, 0), V(10, 80, -35), V(-1, 1, 1)), 2)); // mirrored
	world.push_back(t.placed(snorm, t.place(V(4, -3, 1), V(45, 0, 45), V(3, 2, 4)), 3, 0x10));
	world.push_back(t.placed(bare, t.place(V(0, 3.5f, 0), V(0, 45, 0)), 4, 0x01));
	world.push_back(t.placed(two, t.place(V(0, -3, 0), V(0, 0, 15), V(1, -1.25f, .75f)), 5, 0xff, false)); // mirrored, not opaque
	world.push_back(t.placed(plain, t.place(V(0, 0, 2), V(5, 6, 7), V(-1, -1, -1)), 6, 0x82, true, false)); // mirrored, never culled
	world.push_back(t.placed(plain, t.place(V(0, 0, -2), V(5, 60, 7)), 7, 0x3c, false, false));
	t.trace(scene, world, "all kinds of instances");
	std::vector<SRayPlaced> holes = world;
	holes[1].Instance.Mesh = 0;
	core::matrix4 squashed = holes[2].Instance.Transform, broken = squashed;
	squashed.setScale(V(1, 0, 1));
	squashed[1] = squashed[9] = squashed[4] = squashed[6] = 0;
	holes[2].Instance.Transform = squashed;
	broken[13] = std::numeric_limits<f32>::quiet_NaN();
	holes[4].Instance.Transform = broken;
	std::vector<SRayPlaced> kept = holes;
	kept[2].Instance.Mesh = kept[4].Instance.Mesh = 0; // for the reference
	t.trace(scene, kept, "places left empty", [&] { t.ok(t.build(scene, holes), "a scene with empty places"); });
	core::matrix4 shear = t.place(V(1, 1, 0));
	shear[4] = .5f;
	shear[2] = -.25f;
	std::vector<SRayPlaced> sheared(1, t.placed(two, shear, 0x123456));
	t.trace(scene, sheared, "sheared, and fewer than before");

	// ---- several scenes in one frame, and one that changes in the frame
	IAccelerationStructure* other = t.On->createSceneAccelerationStructure(1);
	std::vector<SRayPlaced> moved = world;
	for (SRayPlaced& p : moved)
		p.Instance.Transform.setTranslation(p.Instance.Transform.getTranslation() + V(.5f, -.25f, 1));
	DrawBuffer* hits[4];
	for (DrawBuffer*& h : hits)
		h = drawBuffer(RayCount * 4, 0);
	t.frame(0, [&]
	{
		t.build(scene, world);
		t.build(other, sheared);
		t.bindRays(scene);
		t.compute(hits[0]);
		t.bindRays(other);
		t.compute(hits[1]);
		t.build(scene, moved);
		t.compute(hits[2]);
		t.bindRays(scene);
		t.compute(hits[3]);
		t.rect(flat(t.Pixel), 0);
		t.build(scene, none);
		t.bindRays(0);
		t.On->unbindGraphicsBuffers();
	});
	t.verify(hits[0], world, "before a change in the same frame", false);
	t.verify(hits[1], sheared, "another scene", false);
	t.verify(hits[2], sheared, "another scene, after the change", false);
	t.verify(hits[3], moved, "after a change in the same frame, before the next");

	// ---- all of it goes while the frame uses it
	t.frame(0, [&]
	{
		t.build(scene, world);
		t.bindRays(scene);
		t.compute(hits[0]);
		t.rect(flat(t.Pixel), 0);
		t.bindRays(0);
		t.On->unbindGraphicsBuffers();
		scene->drop();
		other->drop();
		for (SRayShape* s : { &plain, &wide, &half, &snorm, &bare, &two })
		{
			s->S->drop();
			s->S = 0;
		}
	});
	t.verify(hits[0], world, "dropped in the frame that uses them");
	for (SRayShape* s : { &plain, &wide, &half, &snorm, &bare, &two })
		SRayTest::drop(*s);
	for (DrawBuffer* h : hits)
		h->drop();
}

// Hard shadows of one light, the vertex shader, and the slot shared with a texture.
static void rayShadows(SRayTest& t)
{
	using namespace video;
	typedef core::vector3df V;
	SRayShape cube = t.shape({ rayBox(V(-1, -1, -1), V(1, 1, 1)) });
	IAccelerationStructure* scene = t.On->createSceneAccelerationStructure(4);
	std::vector<SRayPlaced> world;
	world.push_back(t.placed(cube, t.place(V(-1.5f, 1.2f, 1), V(0, 30, 0), V(.5f, 1, .75f))));
	world.push_back(t.placed(cube, t.place(V(1.8f, 2, .4f), V(20, 10, 45), V(-.6f, .6f, .6f)), 0, 1));
	world.push_back(t.placed(cube, t.place(V(-1, 3, -2)), 0, 0x80)); // the light goes through
	DrawBuffer* lit = drawBuffer(RayCount, 0);
	SMaterial textured = flat(t.SlotTexture);
	textured.setTexture(5, t.Image);
	long slots[2] = {};
	t.frame(0, [&]
	{
		t.build(scene, world);
		t.On->bindAccelerationStructure(5, scene);
		t.rect(textured, 0);
		t.rect(flat(t.ShadowPixel), 0);
		t.computeShadow(lit);
		t.On->bindAccelerationStructure(5, 0);
	});
	lit->downloadFromGPU();
	long wrong = 0, wrongPixels = 0, dark = 0, unsure = 0;
	for (u32 i = 0; i < RayCount; ++i)
	{
		SRay r = {};
		r.Origin.set((i % RaySide + .5f) / 4 - 4, 0, (i / RaySide + .5f) / 4 - 4);
		r.Direction = V(1.5f, 6, -1.125f) - r.Origin;
		r.Min = .001f;
		r.Max = 1;
		r.Mask = 0x7f;
		const SRayHit h = t.hit(world, r, true);
		if (h.Unsure)
		{
			++unsure;
			continue;
		}
		const long want = h.Instance ? 50 : 200;
		dark += want == 50;
		wrong += (long)lit->getElement(i) != want;
		wrongPixels += !close(t.P.at(i % RaySide, i / RaySide), want);
	}
	char text[120];
	sprintf_s(text, "shadows in a compute shader, %ld of %u dark, %ld at an edge", dark, RayCount, unsure);
	t.ok(wrong == 0 && dark > 60 && dark < 900 && unsure < 60, text, wrong, 0);
	t.ok(wrongPixels == 0, "shadows in a pixel shader", wrongPixels, 0);
	long apart = 0;
	for (u32 i = 0; i < RayCount; ++i)
		apart += !close(t.P.at(i % RaySide, i / RaySide), (long)lit->getElement(i));
	t.ok(apart == 0, "both shaders agree everywhere", apart, 0);

	t.frame(0, [&]
	{
		t.On->bindAccelerationStructure(5, scene);
		t.rect(textured, 0, -1, 0);
		t.rect(flat(t.ShadowPixel), 0, 0, 1);
		t.rect(textured, 0, .5f, 1);
		t.On->bindAccelerationStructure(5, 0);
	});
	slots[0] = t.P.at(3, 5);
	slots[1] = t.P.at(28, 5);
	const long texture = slots[0];
	t.ok(texture != 0 && texture != 50 && texture != 200, "a texture in the slot of a scene", texture);
	t.expect(slots[1], texture, "a texture in the slot of a scene, after a trace");
	t.expect(t.P.at(18, 5), (long)lit->getElement(5 * RaySide + 18), "and the scene between them");

	// ---- vertex shader
	u32 chosen = 0;
	SRayHit want;
	for (; chosen < 255; ++chosen)
	{
		want = t.hit(world, t.CpuRays[chosen]);
		if (want.Instance && !want.Unsure)
			break;
	}
	t.frame(0, [&]
	{
		t.bindRays(scene);
		t.rect(flat(t.Vertex), chosen);
		t.bindRays(0);
		t.On->unbindGraphicsBuffers();
	});
	t.ok(want.Instance != 0, "a ray for the vertex shader");
	t.expect(t.P.Data[9][9][0], want.Instance, "a ray of a vertex shader hits the instance");
	t.expect(t.P.Data[9][9][2], (want.Triangle & 31) + (want.Triangle >> 31) * 128, "and the triangle");
	if (t.MeshStage >= 0)
	{
		t.Chosen->Chosen = chosen;
		t.frame(0, [&]
		{
			t.bindRays(scene);
			t.On->setMaterial(flat(t.MeshStage));
			t.On->dispatchMesh(core::vector3d<u32>(1, 1, 1));
			t.bindRays(0);
			t.On->unbindGraphicsBuffers();
		});
		t.expect(t.P.Data[9][9][0], want.Instance, "a ray of a mesh shader hits the instance");
	}
	lit->drop();
	scene->drop();
	SRayTest::drop(cube);
}

// 64 boxes with a texture each, which the shader finds by what it has hit.
static void rayBindless(SRayTest& t)
{
	if (!t.D->queryFeature(video::EVDF_BINDLESS))
	{
		printf("SKIP: hits that pick their texture, no EVDF_BINDLESS\n");
		return;
	}
	video::IGPUProgrammingServices* const gpu = t.D->getGPUProgrammingServices();
	const s32 pixel = gpu->addHighLevelShaderMaterial(kRayBindlessPixel, "vsMain", video::EVST_VS_5_0, kRayBindlessPixel, "psMain", video::EPST_PS_5_0,
		(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	const s32 compute = gpu->addComputeShader(kRayBindlessCompute, "main", video::ECST_CS_5_0, 0);
	t.ok(pixel >= 0 && compute >= 0, "shaders with ray queries and bindless textures");
	SRayShape box = t.shape({ rayBox(core::vector3df(-.25f, -.25f, -.25f), core::vector3df(.25f, .25f, .25f)) });
	std::vector<video::ITexture*> textures;
	std::vector<SRayPlaced> world;
	for (u32 i = 0; i < 64; ++i)
	{
		textures.push_back(t.D->addTexture(core::dimension2d<u32>(4, 4), (core::stringc("rayBindless") + core::stringc(i)).c_str(), video::ECF_A8R8G8B8));
		setTexture(textures[i], 40 + 3 * i);
		world.push_back(t.placed(box, SRayTest::place(core::vector3df(i % 8 + .5f, 0, i / 8 + .5f)), t.On->getBindlessIndex(textures[i])));
	}
	video::IAccelerationStructure* const scene = t.On->createSceneAccelerationStructure(64);
	DrawBuffer* const lit = drawBuffer(RayCount, 0);
	t.frame(0, [&]
	{
		t.ok(t.build(scene, world), "a scene of textured boxes is built");
		t.On->bindAccelerationStructure(5, scene);
		t.On->setMaterial(flat(compute));
		t.On->bindComputeBuffer(0, lit, video::EHBT_COMPUTE);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(RaySide / 8, RaySide / 8, 1));
		t.On->unbindComputeResources();
		t.On->computeBarrierAll();
		t.rect(flat(pixel), 0);
		t.On->bindAccelerationStructure(5, 0);
	});
	lit->downloadFromGPU();
	long wrong = 0, wrongPixels = 0;
	for (u32 y = 0; y < RaySide; ++y)
		for (u32 x = 0; x < RaySide; ++x)
		{
			const bool inside = (x % 4 == 1 || x % 4 == 2) && (y % 4 == 1 || y % 4 == 2);
			const long want = inside ? 40 + 3 * (y / 4 * 8 + x / 4) : 0;
			wrong += (long)lit->getElement(y * RaySide + x) != want;
			wrongPixels += t.P.at(x, y) != want;
		}
	t.ok(wrong == 0, "64 hits pick their texture by index, compute shader", wrong, 0);
	t.ok(wrongPixels == 0, "64 hits pick their texture by index, pixel shader", wrongPixels, 0);
	lit->drop();
	scene->drop();
	SRayTest::drop(box);
	for (video::ITexture* texture : textures)
		t.D->removeTexture(texture);
}

// The front of a triangle is that of the rasterizer.
static void rayFacing(SRayTest& t)
{
	using namespace video;
	typedef core::vector3df V;
	SRayPart quad;
	quad.Points = { V(-1, -1, .5f), V(-1, 1, .5f), V(1, 1, .5f), V(1, -1, .5f) };
	quad.Indices = { 0, 1, 2, 0, 2, 3 };
	SRayShape s = t.shape({ quad });
	IAccelerationStructure* scene = t.On->createSceneAccelerationStructure(1);
	for (u32 mirrored = 0; mirrored < 2; ++mirrored)
	{
		std::vector<SRayPlaced> world(1, t.placed(s, t.place(V(0, 0, 0), V(0, 0, 0), V(mirrored ? -1.f : 1.f, 1, 1))));
		SMaterial m = flat(t.Flat);
		m.BackfaceCulling = true;
		t.frame(20, [&] { t.rect(m, 200, -1, 1, .5f, -100, mirrored != 0); });
		const bool drawn = close(t.P.at(9, 9), 200);
		SRay ray = {};
		ray.Origin.set(.1f, .3f, -1);
		ray.Direction.set(0, 0, 1);
		ray.Max = 5;
		ray.Mask = 255;
		ray.Flags = 0x10;
		const SRay old = t.CpuRays[3];
		t.Rays->SetElement(3, ray);
		t.Rays->setDirty();
		DrawBuffer* hits = drawBuffer(RayCount * 4, 0);
		t.frame(0, [&]
		{
			t.build(scene, world);
			t.bindRays(scene);
			t.compute(hits);
			t.bindRays(0);
			t.On->unbindGraphicsBuffers();
		});
		hits->downloadFromGPU();
		t.ok(drawn == !mirrored && (hits->getElement(12) != 0) == drawn, mirrored ? "a mirrored quad is culled by both" : "a quad is seen by both", hits->getElement(12), drawn);
		t.Rays->SetElement(3, old);
		t.Rays->setDirty();
		hits->drop();
	}
	scene->drop();
	SRayTest::drop(s);
}

static void rayMove(SRayPart& part, const std::function<core::vector3df(const core::vector3df&)>& to)
{
	for (u32 i = 0; i < part.Points.size(); ++i)
	{
		part.Points[i] = to(part.Points[i]);
		static_cast<video::S3DVertex*>(part.Buffer->getVertexBuffer(0)->getVertices())[i].Pos = part.Points[i];
	}
	part.Buffer->setDirty(scene::EBT_VERTEX);
}

// Meshes that move: by the CPU, by a compute shader, by stream output.
static void rayUpdates(SRayTest& t)
{
	using namespace video;
	typedef core::vector3df V;
	IAccelerationStructure* scene = t.On->createSceneAccelerationStructure(3);
	const V places[3] = { V(-4, 2, 0), V(4, 2, 0), V(0, -3, 0) };
	const scene::E_HARDWARE_MAPPING mappings[3] = { scene::EHM_STATIC, scene::EHM_DYNAMIC, scene::EHM_STREAM };
	SRayShape shapes[3];
	for (u32 i = 0; i < 3; ++i)
		shapes[i] = t.shape({ rayBox(V(-1, -1, -1), V(1, 1, 1)), rayBox(V(-.5f, 1.5f, -.5f), V(.5f, 2, .5f)) }, true, 0, EIT_16BIT, mappings[i]);
	std::vector<SRayPlaced> world;
	auto placeAll = [&]
	{
		world.clear();
		for (u32 i = 0; i < 3; ++i)
			world.push_back(t.placed(shapes[i], t.place(places[i], V(0, 30.f * i, 0)), i));
	};
	placeAll();
	t.trace(scene, world, "meshes that can move");
	for (u32 step = 0; step < 4; ++step)
	{
		for (SRayShape& s : shapes)
			for (SRayPart& part : s.Parts)
				rayMove(part, [&](const V& p) { return V(p.X * 1.1f + .1f, p.Y + p.X * .2f, p.Z * (step & 1 ? 1.5f : .75f)); });
		if (step == 2) // the other way round: needs a full build
			for (SRayPart& part : shapes[1].Parts)
			{
				for (u32 k = 0; k < part.triangles(); ++k)
				{
					std::swap(part.Indices[k * 3], part.Indices[k * 3 + 1]);
					for (u32 c = 0; c < 3; ++c)
						part.Buffer->getIndexBuffer()->setIndex(k * 3 + c, part.Indices[k * 3 + c]);
				}
				part.Buffer->setDirty(scene::EBT_INDEX);
			}
		placeAll();
		t.trace(scene, world, step == 1 ? "refitted, one built anew" : step == 2 ? "other indices" : "refitted", [&]
		{
			bool good = true;
			for (u32 i = 0; i < 3; ++i)
				good &= t.On->updateAccelerationStructure(shapes[i].S, step == 1 && i == 0);
			t.ok(good, "the meshes are updated");
			t.build(scene, world);
		});
	}

	// ---- twice in a frame, with a trace between
	DrawBuffer* first = drawBuffer(RayCount * 4, 0);
	std::vector<SRayPlaced> before;
	t.trace(scene, world, "refitted again after a trace in the frame", [&]
	{
		for (u32 pass = 0; pass < 2; ++pass)
		{
			for (SRayPart& part : shapes[1].Parts)
				rayMove(part, [](const V& p) { return p + V(0, -.5f, .25f); });
			placeAll();
			t.On->updateAccelerationStructure(shapes[1].S);
			t.build(scene, world);
			if (pass)
				break;
			before = world;
			t.bindRays(scene);
			t.compute(first);
		}
	});
	t.verify(first, before, "and the trace before it", false);
	first->drop();

	// ---- positions from a compute shader
	scene::ComputeBuffer<SRayElement>* points = layoutBuffer<SRayElement>(8);
	for (u32 i = 0; i < 8; ++i)
	{
		SRayElement e = { shapes[0].Parts[0].Points[i], { 5, 6 } };
		points->SetElement(i, e);
	}
	SRayShape skinned;
	skinned.Parts.push_back(shapes[0].Parts[0]);
	skinned.Parts[0].Buffer->grab();
	core::array<SRayGeometry> geometry;
	geometry.push_back(SRayGeometry(skinned.Parts[0].Buffer, points));
	skinned.S = t.On->createMeshAccelerationStructure(geometry, true);
	std::vector<SRayPlaced> one(1, t.placed(skinned, t.place(V(1, 0, 0), V(0, 20, 0))));
	t.trace(scene, one, "positions in a compute buffer");
	for (u32 i = 0; i < 8; ++i)
		skinned.Parts[0].Points[i].set(i & 1 ? 1.5f : -.5f, i & 2 ? 2.f : -1.f, i & 4 ? 1.f : -1.25f);
	one[0] = t.placed(skinned, t.place(V(1, 0, 0), V(0, 20, 0)));
	t.trace(scene, one, "positions a compute shader wrote in the frame", [&]
	{
		t.On->setMaterial(flat(t.Move));
		t.On->bindComputeBuffer(0, points, EHBT_COMPUTE);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		t.On->unbindComputeResources();
		t.On->computeBarrierAll();
		t.On->updateAccelerationStructure(skinned.S);
		t.build(scene, one);
	});

	// ---- vertices from stream output
	scene::CMeshBuffer<SCaptured>* stream = new scene::CMeshBuffer<SCaptured>(t.Captured);
	stream->getVertexBuffer(0)->setBufferType(scene::EBT_STREAM);
	stream->getVertexBuffer(0)->setHardwareMappingHint(scene::EHM_DYNAMIC);
	const SCaptured zero = {};
	for (u32 i = 0; i < 6; ++i)
		stream->getVertexBuffer(0)->addVertex(&zero);
	stream->setDirty();
	SRayShape captured;
	captured.Parts.resize(1);
	captured.Parts[0].Buffer = stream;
	core::array<SRayGeometry> streamed;
	streamed.push_back(SRayGeometry(stream));
	captured.S = t.On->createMeshAccelerationStructure(streamed, true); // of points in one place so far
	const f32 x[6] = { -1, -1, 1, -1, 1, 1 }, y[6] = { -1, 1, 1, -1, 1, -1 };
	for (u32 i = 0; i < 6; ++i)
		captured.Parts[0].Points.push_back(V(x[i] * 2 + .25f, y[i] * 1.5f, .5f + x[i]));
	one[0] = t.placed(captured, t.place(V(0, 0, 0)));
	for (u32 pass = 0; captured.S && pass < 2; ++pass)
		t.trace(scene, one, pass ? "stream output, built at once" : "stream output, updated", [&]
		{
			const bool bound = t.On->setStreamOutputBuffer(stream->getVertexBuffer(0));
			t.rect(flat(t.Stream), 0);
			t.On->setStreamOutputBuffer(0);
			t.ok(bound, "stream output is bound");
			if (pass && !t.Control) // ahead of a recording
			{
				captured.S->drop();
				captured.S = t.On->createMeshAccelerationStructure(streamed);
				one[0].Instance.Mesh = captured.S;
			}
			else
				t.On->updateAccelerationStructure(captured.S, pass != 0);
			t.build(scene, one);
			t.On->setRenderTarget(t.Target, true, true, SColor(0));
		});
	t.ok(captured.S != 0, "a mesh of a stream output buffer");

	points->drop();
	scene->drop();
	SRayTest::drop(captured);
	SRayTest::drop(skinned);
	for (SRayShape& s : shapes)
		SRayTest::drop(s);
}

static SRayPart rayGrid(u32 side)
{
	SRayPart part;
	for (u32 i = 0; i < side * side; ++i)
		part.Points.push_back(core::vector3df((i % side) * 8.f / (side - 1) - 4, (i / side) * 8.f / (side - 1) - 4, sinf(i % side * .5f) * cosf(i / side * .4f)));
	for (u32 y = 0; y + 1 < side; ++y)
		for (u32 x = 0; x + 1 < side; ++x)
			for (const u32 i : { 0u, side, side + 1, 0u, side + 1, 1u })
				part.Indices.push_back(y * side + x + i);
	return part;
}

// Compaction, what is given back, a loader thread, the compute queue. Not in a deferred context.
static void rayMemory(SRayTest& t)
{
	using namespace video;
	SRayShape grid = t.shape({ rayGrid(33) }), moving = t.shape({ rayGrid(33) }, true);
	IAccelerationStructure* scene = t.On->createSceneAccelerationStructure(3);
	// Its triangles have numbers above 31 and most rays pass close to an edge: only few are compared.
	std::vector<SRayPlaced> world(1, t.placed(grid, t.place(core::vector3df(0, 0, 0), core::vector3df(0, 10, 0))));
	const u64 large = grid.S->getMemorySize(), keeps = moving.S->getMemorySize();
	t.trace(scene, world, "a larger mesh");
	for (u32 i = 0; i < 4; ++i)
		t.frame(0, [&] { t.build(scene, world); });
	const u64 compact = grid.S->getMemorySize();
	printf("MEMORY of 2048 triangles: %u KB, compacted %u KB, that can move %u KB; a scene of 3: %u KB\n", (u32)(large >> 10), (u32)(compact >> 10), (u32)(keeps >> 10),
		(u32)(scene->getMemorySize() >> 10));
	check(compact && compact <= large, "compaction does not make it larger", (long)compact, (long)large);
	t.trace(scene, world, "the same mesh, compacted");
	check(moving.S->getMemorySize() == keeps, "a mesh that can move keeps its size", (long)moving.S->getMemorySize(), (long)keeps);

	// ---- a loader thread makes meshes while the scene is drawn
	std::vector<SRayShape> loaded(6);
	DrawBuffer* hits = drawBuffer(RayCount * 4, 0);
	for (u32 round = 0; round < 2; ++round)
	{
		std::thread loader([&] { for (u32 i = 0; i < 3; ++i) loaded[round * 3 + i] = t.shape({ rayBox(core::vector3df(-1, -1, -1), core::vector3df(1, 1, 1.f + i)) }, i == 1); });
		t.trace(scene, world, "while another thread makes meshes");
		loader.join();
	}
	std::vector<SRayPlaced> all;
	for (u32 i = 0; i < 3; ++i)
		all.push_back(t.placed(loaded[i + 2], t.place(core::vector3df(4.f * i - 4, 1.f * i, 0))));
	t.trace(scene, all, "the meshes of the other thread");

	// ---- on the compute queue
	std::vector<SRayPlaced> both(all.begin(), all.begin() + 2);
	t.frame(0, [&]
	{
		t.build(scene, both);
		t.bindRays(scene);
		t.D->beginQueue(EGQ_COMPUTE);
		t.compute(hits);
		t.D->endQueue();
		t.build(scene, all);
		t.rect(flat(t.Pixel), 0);
		t.bindRays(0);
		t.D->unbindGraphicsBuffers();
	});
	t.verify(hits, both, "on the compute queue, before a change", false);

	// ---- outside a scene
	t.D->beginScene(true, true, SColor(0));
	t.D->endScene();
	const bool built = t.build(scene, both);
	t.bindRays(scene);
	t.compute(hits);
	t.bindRays(0);
	t.D->unbindGraphicsBuffers();
	t.verify(hits, both, "outside a scene", false);
	check(built, "a scene is built outside a scene of the driver");
	hits->drop();
	for (SRayShape& s : loaded)
		SRayTest::drop(s);

	// ---- a recording that is thrown away
	if (IVideoDriver* ctx = t.D->createDeferredContext())
	{
		IDeferredContext* control = ctx->getDeferredContextControl();
		const s32 before = scene->getReferenceCount();
		SRayInstance instance = world[0].Instance;
		t.D->executeDeferredContext(control);
		check(!ctx->buildSceneAccelerationStructure(scene, &instance, 1), "no build without a recording");
		for (u32 i = 0; i < 2; ++i)
		{
			control->beginRecording();
			check(ctx->buildSceneAccelerationStructure(scene, &instance, 1), "a recording");
		}
		ctx->drop();
		check(scene->getReferenceCount() == before, "a recording thrown away lets go", scene->getReferenceCount(), before);
	}
	scene->drop();

	// ---- the memory comes back
	SRayTest::drop(grid);
	SRayTest::drop(moving);
	if (!t.D->queryFeature(EVDF_VIDEO_MEMORY_INFO))
	{
		printf("SKIP: the video memory in use, no EVDF_VIDEO_MEMORY_INFO\n");
		return;
	}
	if (t.D->getVendorInfo().find("llvmpipe") >= 0)
	{
		printf("SKIP: the video memory in use, which is that of the whole system for a driver on the CPU\n");
		return;
	}
	const SRayPart part = rayGrid(129); // 32768 triangles
	auto settle = [&] { for (u32 i = 0; i < 8; ++i) t.frame(0, [] {}); };
	auto usage = [&] { IVideoDriver::SVideoMemoryInfo info; t.D->getVideoMemoryInfo(info); return (s64)info.Usage; };
	// The driver keeps some of the first rounds for the next: the first one shows the growth, the last whether it goes on.
	for (u32 round = 0; round < 8; ++round)
	{
		settle();
		const s64 start = usage();
		SRayShape shapes[6];
		u64 said = 0;
		for (u32 i = 0; i < 6; ++i)
		{
			shapes[i] = t.shape({ part }, (i & 1) != 0);
			said += shapes[i].S->getMemorySize();
		}
		settle();
		const s64 with = usage();
		for (SRayShape& s : shapes)
			SRayTest::drop(s);
		settle();
		const s64 after = usage();
		printf("MEMORY of 6 meshes of 32768 triangles: %d KB said, %d KB more in use, %d KB after they went\n", (s32)(said >> 10), (s32)((with - start) / 1024), (s32)((after - start) / 1024));
		if (!round)
			check(with - start >= (s64)said * 3 / 4, "the memory in use grows", (long)((with - start) / 1024), (long)(said >> 10));
		if (round == 7)
			check(after - start < (s64)said / 20, "and goes back", (long)((after - start) / 1024), 0);
	}
}

//! Each reason logs one line, however often it happens. `line` 0: a call before gave the same reason.
static void rayRefusals(SRayTest& t)
{
	using namespace video;
	typedef core::vector3df V;
	SRayShape cube = t.shape({ rayBox(V(-1, -1, -1), V(1, 1, 1)) }), moving = t.shape({ rayBox(V(-1, -1, -1), V(1, 1, 1)) }, true);
	IAccelerationStructure* scene = t.On->createSceneAccelerationStructure(2);
	auto refused = [&](const char* line, const char* what, const std::function<bool()>& call)
	{
		const long before = line ? t.Log->times(line) : 0;
		const bool any = call() || call();
		const long lines = line ? t.Log->times(line) - before : 0;
		t.ok(!any, what);
		if (line && !*t.Prefix) // once per driver
			check(lines == 1, "and says so once", lines, 1);
	};
	auto make = [&](scene::IMeshBuffer* mb, scene::IComputeBuffer* positions = 0)
	{
		core::array<SRayGeometry> parts;
		parts.push_back(SRayGeometry(mb, positions));
		IAccelerationStructure* s = t.On->createMeshAccelerationStructure(parts);
		if (s)
			s->drop();
		return s != 0;
	};
	t.D->beginScene(true, true, SColor(0));
	if (t.Control)
		t.Control->beginRecording();
	refused("no part", "a mesh of nothing", [&] { return t.On->createMeshAccelerationStructure(core::array<SRayGeometry>()) != 0; });
	refused("no mesh buffer", "a part without a mesh buffer", [&] { return make(0); });
	Mesh* mb = new Mesh(t.D->getVertexDescriptor(0));
	refused("a part has no triangle", "a mesh without vertices", [&] { return make(mb); });
	fill(mb, 0);
	mb->setPrimitiveType(scene::EPT_TRIANGLE_STRIP);
	refused("only EPT_TRIANGLES", "a strip", [&] { return make(mb); });
	mb->setPrimitiveType(scene::EPT_TRIANGLES);
	mb->getIndexBuffer()->setIndex(4, 4);
	refused("past the last vertex", "an index past the end", [&] { return make(mb); });
	mb->drop();
	scene::CMeshBuffer<SRayVertex<8> >* half2 = new scene::CMeshBuffer<SRayVertex<8> >(t.Short);
	const SRayVertex<8> zero = {};
	for (u32 i = 0; i < 3; ++i)
		half2->getVertexBuffer(0)->addVertex(&zero);
	refused("positions have to be", "positions of two elements", [&] { return make(half2); });
	half2->drop();
	scene::ComputeBuffer<core::vector2df>* pairs = layoutBuffer<core::vector2df>(8);
	refused("the stride of the positions", "positions of 8 bytes", [&] { return make(cube.Parts[0].Buffer, pairs); });
	pairs->drop();
	refused("maxInstances", "a scene for nothing", [&] { return t.On->createSceneAccelerationStructure(0) != 0; });
	refused("made without allowUpdate", "an update without allowUpdate", [&] { return t.On->updateAccelerationStructure(cube.S); });
	refused("not a mesh of this driver", "an update of a scene", [&] { return t.On->updateAccelerationStructure(scene) || t.On->updateAccelerationStructure(0); });
	const u32 indices = moving.Parts[0].Buffer->getIndexBuffer()->getIndexCount();
	moving.Parts[0].Buffer->getIndexBuffer()->set_used(indices - 3);
	refused("other counts or formats", "an update with fewer triangles", [&] { return t.On->updateAccelerationStructure(moving.S); });
	moving.Parts[0].Buffer->getIndexBuffer()->set_used(indices);
	SRayInstance instances[3];
	for (SRayInstance& i : instances)
		i.Mesh = cube.S;
	refused("more instances", "too many instances", [&] { return t.On->buildSceneAccelerationStructure(scene, instances, 3) || t.On->buildSceneAccelerationStructure(scene, 0, 1); });
	instances[1].Id = 1 << 24;
	refused("24 bits", "a large id", [&] { return t.On->buildSceneAccelerationStructure(scene, instances, 2); });
	instances[1].Id = 0;
	instances[1].Mesh = scene;
	refused(0, "a scene in a scene", [&] { return t.On->buildSceneAccelerationStructure(scene, instances, 2); });
	refused("not a scene of this driver", "a mesh as a scene", [&] { return t.On->buildSceneAccelerationStructure(cube.S, instances, 1); });
	refused("bindAccelerationStructure: slot", "a slot too far", [&] { return t.On->bindAccelerationStructure(IVideoDriver::EMCS_MAX_COMPUTE_SRV_SLOTS, scene); });
	refused(0, "a mesh bound", [&] { return t.On->bindAccelerationStructure(5, cube.S); });
	if (t.Control)
		t.D->executeDeferredContext(t.Control);
	t.D->endScene();
	if (t.Control)
		t.Control->waitForCompletion();
	scene->drop();
	SRayTest::drop(cube);
	SRayTest::drop(moving);
}

//! Every call without the feature.
static void rayAbsent(video::IVideoDriver* d, SCacheLog& log, const char* what)
{
	Mesh* mb = new Mesh(d->getVertexDescriptor(0));
	fill(mb, 0);
	core::array<video::SRayGeometry> parts;
	parts.push_back(video::SRayGeometry(mb));
	auto any = [&](video::IVideoDriver* on)
	{
		return on->createMeshAccelerationStructure(parts) || on->createSceneAccelerationStructure(1) || on->updateAccelerationStructure(0) ||
			on->buildSceneAccelerationStructure(0, 0, 0) || on->bindAccelerationStructure(5, 0);
	};
	d->beginScene(true, true, video::SColor(255, 0, 0, 0));
	const bool some = any(d) || any(d);
	check(!some && !d->queryFeature(video::EVDF_RAY_QUERY), what);
	const long lines = log.times("EVDF_RAY_QUERY is absent");
	check(lines == 1, "and says so once", lines, 1);
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		video::IDeferredContext* control = ctx->getDeferredContextControl();
		control->beginRecording();
		check(!any(ctx) && !ctx->queryFeature(video::EVDF_RAY_QUERY), "nor in a deferred context");
		d->executeDeferredContext(control);
		ctx->drop();
	}
	d->endScene();
	mb->drop();
}

static bool rayMaterials(SRayTest& t)
{
	using namespace video;
	IGPUProgrammingServices* gpu = t.D->getGPUProgrammingServices();
	auto graphics = [&](const char* source)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", EVST_VS_5_0, source, "psMain", EPST_PS_5_0,
			(const c8*)0, "main", EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, EMT_SOLID, 0, 0, EGSL_DEFAULT);
	};
	t.Compute = gpu->addComputeShader(kRayCompute, "main", ECST_CS_5_0, 0);
	t.Pixel = graphics(kRayPixel);
	t.Vertex = graphics(kRayVertex);
	t.ShadowCompute = gpu->addComputeShader(kRayShadowCompute, "main", ECST_CS_5_0, 0);
	t.ShadowPixel = graphics(kRayShadowPixel);
	t.Flat = graphics(kState);
	t.SlotTexture = graphics(kRaySlotTexture);
	t.Move = gpu->addComputeShader(kRayMove, "main", ECST_CS_5_0, 0);
	IVertexDescriptor** const layouts[4] = { &t.Float4, &t.Half, &t.Snorm, &t.Short };
	const E_VERTEX_ATTRIBUTE_TYPE types[4] = { EVAT_FLOAT, EVAT_HALF, EVAT_SHORT_NORM, EVAT_HALF };
	const char* const names[4] = { "rayFloat4", "rayHalf", "raySnorm", "rayShort" };
	for (u32 i = 0; i < 4; ++i)
	{
		*layouts[i] = t.D->addVertexDescriptor(names[i]);
		if (i) // the positions don't come first
			(*layouts[i])->addAttribute("uv", 2, EVAS_TEXCOORD0, EVAT_HALF, 0);
		(*layouts[i])->addAttribute("pos", i == 3 ? 2 : 4, EVAS_POSITION, types[i], 0);
	}
	t.Captured = t.D->addVertexDescriptor("rayStream");
	t.Captured->addAttribute("inPos", 3, EVAS_POSITION, EVAT_FLOAT, 0);
	t.Captured->addAttribute("inColor", 4, EVAS_COLOR, EVAT_FLOAT, 0);
	t.Stream = gpu->addHighLevelShaderMaterial(kRayStream, "vsMain", EVST_VS_4_0, kRayStream, "psMain", EPST_PS_4_0, kRayStream, "gsMain", EGST_GS_4_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 3, 0, EMT_SOLID, t.Captured, 0, EGSL_DEFAULT);
	bool ok = true;
	for (const s32 id : { t.Compute, t.Pixel, t.Vertex, t.ShadowCompute, t.ShadowPixel, t.Flat, t.SlotTexture, t.Move, t.Stream })
		ok = ok && id >= 0;
	if (t.D->queryFeature(EVDF_MESH_SHADER))
	{
		SMeshShaderDesc desc;
		desc.Mesh.Source = desc.Pixel.Source = kRayMesh;
		desc.Mesh.EntryPoint = "msMain";
		desc.Pixel.EntryPoint = "psMain";
		desc.Callback = t.Chosen;
		t.MeshStage = gpu->addMeshShaderMaterial(desc);
		ok = ok && t.MeshStage >= 0;
	}
	else
		printf("SKIP: rays of a mesh shader, no EVDF_MESH_SHADER\n");
	check(ok, "shaders with ray queries");
	return ok;
}

static void rayChecks(video::E_DRIVER_TYPE type)
{
	SCacheLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = video::EDT_NULL;
	params.LoggingLevel = ELL_WARNING;
	params.EventReceiver = &log;
	IrrlichtDevice* device = createDeviceEx(params);
	rayAbsent(device->getVideoDriver(), log, "null driver: no ray queries");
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
	rayAbsent(device->getVideoDriver(), log, "no ray queries without shader model 6");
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
	const bool present = d->queryFeature(video::EVDF_RAY_QUERY);
	check(!present || (type != video::EDT_DIRECT3D11 && d->queryFeature(video::EVDF_SHADER_MODEL_6)), "EVDF_RAY_QUERY only with shader model 6");
	if (!present)
	{
		printf("SKIP: what needs EVDF_RAY_QUERY, which this device has not\n");
		rayAbsent(d, log, "no ray queries on this device");
	}
	video::IAccelerationStructure *late = 0, *lateScene = 0;
	if (present)
	{
		SRayTest t;
		t.Device = device;
		t.D = t.On = d;
		t.Control = 0;
		t.Log = &log;
		t.Target = d->addRenderTargetTexture(core::dimension2d<u32>(RaySide, RaySide), "ray", video::ECF_A8R8G8B8);
		d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
		t.Image = d->addTexture(core::dimension2d<u32>(8, 8), "rayImage", video::ECF_A8R8G8B8);
		setTexture(t.Image, 10);
		t.CpuRays = rayBundle();
		t.Rays = layoutBuffer<SRay>(RayCount);
		for (u32 i = 0; i < RayCount; ++i)
			t.Rays->SetElement(i, t.CpuRays[i]);
		t.Chosen = new SRayChosen();
		if (rayMaterials(t))
		{
			auto tracing = [&]
			{
				rayScenes(t);
				rayShadows(t);
				rayBindless(t);
				rayFacing(t);
				rayUpdates(t);
				rayRefusals(t);
			};
			tracing();
			rayMemory(t);
			if (video::IVideoDriver* ctx = d->createDeferredContext())
			{
				check(ctx->queryFeature(video::EVDF_RAY_QUERY), "deferred: EVDF_RAY_QUERY");
				t.On = ctx;
				t.Control = ctx->getDeferredContextControl();
				t.Prefix = "deferred: ";
				tracing();
				ctx->drop();
			}
			// They stay behind when the driver goes.
			t.On = d;
			t.Control = 0;
			t.Prefix = "";
			SRayShape cube = t.shape({ rayBox(core::vector3df(-1, -1, -1), core::vector3df(1, 1, 1)) });
			late = cube.S;
			late->grab();
			lateScene = d->createSceneAccelerationStructure(1);
			t.build(lateScene, std::vector<SRayPlaced>(1, t.placed(cube, core::matrix4())));
			d->bindAccelerationStructure(5, lateScene);
			SRayTest::drop(cube);
		}
		for (Mesh* mesh : t.Meshes)
			mesh->drop();
		t.Rays->drop();
		t.Chosen->drop();
	}
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	if (late && lateScene)
	{
		check(late->getDriverType() == video::EDT_NULL && !late->getMemorySize() && lateScene->isScene() && !lateScene->getMemorySize(), "structures that outlive the driver");
		check(late->getReferenceCount() == 1 && lateScene->getReferenceCount() == 1, "and nothing else holds them", late->getReferenceCount() * 10 + lateScene->getReferenceCount(), 11);
		late->drop();
		lateScene->drop();
	}
	printf("%s", log.Text.c_str());
}
