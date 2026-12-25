// Compact vertex attributes, and integer, packed, 16 bit and sRGB texture formats: what queryTextureFormat() promises beside what the driver
// creates, clears, renders, blends, writes from compute shaders, copies and reads back. Every value is the
// same on all drivers. The drawing part runs on the driver and again in a deferred context.
static const video::ECOLOR_FORMAT kUints[9] = { video::ECF_R8_UINT, video::ECF_R8G8_UINT, video::ECF_R8G8B8A8_UINT, video::ECF_R16_UINT,
	video::ECF_R16G16_UINT, video::ECF_R16G16B16A16_UINT, video::ECF_R32_UINT, video::ECF_R32G32_UINT, video::ECF_R32G32B32A32_UINT };
static video::ECOLOR_FORMAT signedTwin(video::ECOLOR_FORMAT format) { return (video::ECOLOR_FORMAT)(format + video::ECF_R8_SINT - video::ECF_R8_UINT); }
static u32 channelsOf(u32 i) { return i % 3 == 2 ? 4 : i % 3 + 1; }
static u32 channelBytesOf(u32 i) { return 1u << (i / 3); }

// One integer per channel from the pixel's position, filling the bits of the channel; TYPE and SCALE come with the format.
static const char* kIntegerPixels = VS_FLAT
	"uint4 pixel(uint2 p) { uint n = p.x + p.y * 8; return uint4(n, n + 50, n + 100, 255 - n) * SCALE; }\n"
	"TYPE psMain(VSOut i) : SV_Target { return TYPE_FROM(pixel(uint2(i.pos.xy))); }\n";
static u32 integerPixel(u32 x, u32 y, u32 channel, u32 bytes)
{
	const u32 n = x + y * 8, v[4] = { n, n + 50, n + 100, 255 - n };
	return v[channel] * (bytes == 1 ? 1 : bytes == 2 ? 0x101 : 0x1010101);
}
// All channels of one texel, as a shader reads them.
static const char* kLoadUint =
	"Texture2D<uint4> tex : register(t0);\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { uint4 v = tex.Load(int3(3, 2, 0)); data[0] = v.r; data[1] = v.g; data[2] = v.b; data[3] = v.a; }\n";
static const char* kLoadSint =
	"Texture2D<int4> tex : register(t0);\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { uint4 v = asuint(tex.Load(int3(3, 2, 0))); data[0] = v.r; data[1] = v.g; data[2] = v.b; data[3] = v.a; }\n";
static const char* kStoreUint =
	"RWTexture2D<uint4> target : register(u0);\n"
	"[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { target[id.xy] = uint4(id.x, id.y + 10, id.x + 20, id.y + 30); }\n";
// Four threads meet on each of the 64 texels.
static const char* kAtomicUint =
	"RWTexture2D<uint> target : register(u0);\n"
	"[numthreads(16, 16, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ uint old; InterlockedAdd(target[id.xy / 2], 1000000 + id.x, old); }\n";
static const char* kAtomicSint =
	"RWTexture2D<int> target : register(u0);\n"
	"[numthreads(16, 16, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ int old; InterlockedMin(target[id.xy / 2], -(int)(id.x + 16 * id.y), old); }\n";
static const char* kPixelAtomic = VS_FLAT
	"RWTexture2D<uint> count : register(u1);\n"
	"float4 psMain(VSOut i) : SV_Target { uint old; InterlockedAdd(count[uint2(i.pos.xy)], 7, old); return i.col; }\n";
// A color and an object number at once.
static const char* kColorAndId = VS_FLAT
	"struct Out { float4 color : SV_Target0; uint id : SV_Target1; };\n"
	"Out psMain(VSOut i) { Out o; o.color = i.col; o.id = 3000000000u + (uint)i.pos.x; return o; }\n";
static const char* kIdAndFloat = VS_FLAT
	"struct Out { uint id : SV_Target0; float value : SV_Target1; };\n"
	"Out psMain(VSOut i) { Out o; o.id = 9; o.value = i.col.r; return o; }\n";
// Three gradients and an alpha.
static const char* kGradient = VS_FLAT
	"float4 psMain(VSOut i) : SV_Target { return float4(i.pos.x / 32.0, i.pos.y / 32.0, 1.0 - i.pos.x / 32.0, i.pos.y < 16.0 ? 1.0 : 1.0 / 3.0); }\n";
static const char* kSignedGradient = VS_FLAT
	"float4 psMain(VSOut i) : SV_Target { return float4(i.pos.x / 32.0, -i.pos.y / 32.0, i.pos.x / 16.0 - 1.0, -0.5); }\n";
static const char* kLoadFloat =
	"Texture2D<float4> tex : register(t0);\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { float4 v = tex.Load(int3(3, 2, 0)); data[0] = asuint(v.r); data[1] = asuint(v.g); data[2] = asuint(v.b); data[3] = asuint(v.a); }\n";
static const char* kMipLevel = VS_FLAT
	"Texture2D tex : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleLevel(smp, float2(0.5, 0.5), i.col.a * 255.0); }\n";

typedef scene::ComputeBuffer<u32> FormatBuffer;
struct SFormatTest
{
	IrrlichtDevice* Device;
	video::IVideoDriver* D;
	video::IVideoDriver* On; // D, or a deferred context
	video::IDeferredContext* Control;
	const char* Prefix;
	Mesh* Quad;
	FormatBuffer* Data;
	s32 FlatMat, AddMat, TexturedMat, GradientMat, SignedMat, ColorIdMat, IdFloatMat, MipMat;
	s32 IntegerMat[6]; // unsigned and signed, by size of a channel
	std::vector<u8> Bytes; // read back, without padding
	u32 Texel; // bytes
	u32 Width;

	void expect(bool ok, const char* what, long got = 0, long want = 0)
	{
		char text[200];
		sprintf_s(text, "%s%s", Prefix, what);
		check(ok, text, got, want);
	}

	//! `draw` records on On; what it did is on the GPU's way before the read backs in `after`.
	template<class T, class A> void frame(const T& draw, const A& after)
	{
		Device->run();
		D->beginScene(true, true, video::SColor(255, 0, 0, 0));
		if (Control)
			Control->beginRecording();
		draw();
		On->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		if (Control)
			D->executeDeferredContext(Control);
		after();
		D->endScene();
		if (Control)
			Control->waitForCompletion();
	}

	void quad(const video::SMaterial& m, video::SColor color = video::SColor(255, 100, 100, 100))
	{
		video::S3DVertex* v = static_cast<video::S3DVertex*>(Quad->getVertexBuffer(0)->getVertices());
		for (u32 i = 0; i < 4; ++i)
			v[i].Color = color;
		Quad->setDirty();
		On->setMaterial(m);
		On->drawMeshBuffer(Quad);
	}

	//! A compute shader with a texture in t0 or u0, and the buffer.
	void compute(s32 type, video::ITexture* texture, bool uav, u32 groups = 1)
	{
		D->setMaterial(flat(type));
		D->bindComputeTexture(0, texture, uav);
		if (!uav)
			D->bindComputeBuffer(0, Data, video::EHBT_COMPUTE);
		D->dispatchComputeShaderBound(core::vector3d<u32>(groups, groups, 1));
		D->unbindComputeResources();
	}
	u32 result(u32 i) { return Data->getElement(i); }

	bool read(video::ITexture* t)
	{
		Texel = video::IImage::getBitsPerPixelFromFormat(t->getColorFormat()) / 8;
		Width = t->getSize().Width;
		Bytes.assign(Texel * Width * t->getSize().Height, 0xCD);
		const u8* p = static_cast<const u8*>(t->lock(video::ETLM_READ_ONLY));
		for (u32 y = 0; p && y < t->getSize().Height; ++y)
			memcpy(&Bytes[y * Width * Texel], p + y * t->getPitch(), Width * Texel);
		if (p)
			t->unlock();
		return p != 0;
	}

	u32 value(u32 x, u32 y, u32 channel, u32 bytes) const
	{
		u32 v = 0;
		memcpy(&v, &Bytes[(y * Width + x) * Texel + channel * bytes], bytes);
		return v;
	}
	f32 real(u32 x, u32 y, u32 channel) const
	{
		f32 v;
		memcpy(&v, &Bytes[(y * Width + x) * Texel + channel * 4], 4);
		return v;
	}
	u32 packed(u32 x, u32 y) const { return value(x, y, 0, 4); }
};

//! Each promise of queryTextureFormat() against what the driver creates.
static void formatQueryChecks(video::IVideoDriver* d)
{
	using namespace video;
	const core::dimension2d<u32> size(16, 16);
	u32 wrongSampled = 0, wrongTargets = 0, wrongUavs = 0, depths = 0;
	for (u32 i = 0; i < ECF_UNKNOWN; ++i)
	{
		const ECOLOR_FORMAT format = (ECOLOR_FORMAT)i;
		if (IImage::isCompressedFormat(format))
		{
			if (d->queryTextureFormat(format, EFU_RENDER_TARGET) || d->queryTextureFormat(format, EFU_UNORDERED_ACCESS))
				check(false, "a block-compressed format is only for sampling", i);
			continue;
		}
		const bool sample = d->queryTextureFormat(format), target = d->queryTextureFormat(format, EFU_RENDER_TARGET),
			uav = d->queryTextureFormat(format, EFU_UNORDERED_ACCESS);
		auto made = [&](ITexture* t, ECOLOR_FORMAT asked)
		{
			if (!t)
				return false;
			const bool right = t->getColorFormat() == asked || (asked == ECF_R8G8B8 && t->getColorFormat() == ECF_A8R8G8B8);
			d->removeTexture(t);
			return right;
		};
		printf("  format %u: %s%s%s%s%s\n", i, sample ? "sample " : "", d->queryTextureFormat(format, EFU_FILTER) ? "filter " : "",
			target ? "target " : "", d->queryTextureFormat(format, EFU_BLEND) ? "blend " : "", uav ? "uav" : "");
		if (IImage::isDepthFormat(format))
			depths += made(d->addTexture(size, "queried", format), format);
		else
			wrongSampled += made(d->addTexture(size, "queried", format), format) != sample;
		wrongTargets += made(d->addRenderTargetTexture(size, "queried", format), format) != target;
		wrongUavs += made(d->addUAVTexture(size, "queried", format), format) != uav;
	}
	check(!wrongSampled, "addTexture() creates what queryTextureFormat() says", wrongSampled);
	check(!wrongTargets, "addRenderTargetTexture() creates what queryTextureFormat() says", wrongTargets);
	check(!wrongUavs, "addUAVTexture() creates what queryTextureFormat() says", wrongUavs);
	check(!depths, "addTexture() refuses depth formats", depths);

	u32 missing = 0, filtered = 0;
	for (u32 i = 0; i < 18; ++i)
	{
		const ECOLOR_FORMAT format = i < 9 ? kUints[i] : signedTwin(kUints[i - 9]);
		missing += !d->queryTextureFormat(format, EFU_SAMPLE | EFU_RENDER_TARGET);
		missing += !d->queryTextureFormat(format, EFU_UNORDERED_ACCESS);
		filtered += d->queryTextureFormat(format, EFU_FILTER) || d->queryTextureFormat(format, EFU_RENDER_TARGET | EFU_BLEND);
	}
	check(!missing, "integer formats can be read, rendered to and written", missing);
	check(!filtered, "but neither filtered nor blended", filtered);
	check(d->queryTextureFormat(ECF_R10G10B10A2, EFU_FILTER | EFU_BLEND) && d->queryTextureFormat(ECF_R11G11B10F, EFU_FILTER | EFU_BLEND) &&
		d->queryTextureFormat(ECF_A8R8G8B8_SRGB, EFU_FILTER | EFU_BLEND) && d->queryTextureFormat(ECF_A8R8G8B8, EFU_FILTER | EFU_BLEND),
		"packed and sRGB targets can be blended into");
	check(d->queryTextureFormat(ECF_R9G9B9E5, EFU_FILTER), "R9G9B9E5 is filtered");
	check(!d->queryTextureFormat(ECF_A8R8G8B8_SRGB, EFU_UNORDERED_ACCESS), "no shader writes to sRGB as a UAV");
	check(d->queryTextureFormat(ECF_D16, EFU_SAMPLE | EFU_RENDER_TARGET) && !d->queryTextureFormat(ECF_D16, EFU_UNORDERED_ACCESS), "a depth format");
	check(!d->queryTextureFormat(ECF_UNKNOWN) && !d->queryTextureFormat(ECF_FORCE_32BIT), "no answer for no format");

	// The sizes a lock is walked with.
	const u32 bits[] = { 8, 16, 32, 16, 32, 64, 32, 64, 128 };
	u32 wrongBits = 0;
	for (u32 i = 0; i < 9; ++i)
		wrongBits += IImage::getBitsPerPixelFromFormat(kUints[i]) != bits[i] || IImage::getBitsPerPixelFromFormat(signedTwin(kUints[i])) != bits[i];
	for (u32 i = 0; i < ECF_UNKNOWN; ++i)
		wrongBits += !IImage::getBitsPerPixelFromFormat((ECOLOR_FORMAT)i);
	check(!wrongBits, "IImage knows the size of every format", wrongBits);
}

//! Bytes written through lock() come back from it, from a copy and from an image.
static void formatLockChecks(video::IVideoDriver* d)
{
	using namespace video;
	const core::dimension2d<u32> size(21, 9); // rows no driver packs tightly
	u32 lost = 0, uncopied = 0, imaged = 0, mips = 0, done = 0;
	for (u32 i = 0; i < ECF_UNKNOWN; ++i)
	{
		const ECOLOR_FORMAT format = (ECOLOR_FORMAT)i;
		if (IImage::isCompressedFormat(format) || IImage::isDepthFormat(format) || format == ECF_R8G8B8 || !d->queryTextureFormat(format))
			continue;
		ITexture* a = d->addTexture(size, "locked", format);
		ITexture* b = d->addTexture(size, "copied", format);
		if (!a || !b)
		{
			check(false, "a texture to lock", i);
			continue;
		}
		++done;
		const u32 row = size.Width * IImage::getBitsPerPixelFromFormat(format) / 8;
		auto byteAt = [](u32 x, u32 y) { return (u8)(((x * 7 + y * 31) & 0x3F) | 1); }; // no NaN in any format
		u8* p = static_cast<u8*>(a->lock(ETLM_WRITE_ONLY));
		for (u32 y = 0; p && y < size.Height; ++y)
			for (u32 x = 0; x < row; ++x)
				p[y * a->getPitch() + x] = byteAt(x, y);
		if (p)
			a->unlock();
		auto differs = [&](const u8* got, u32 pitch, u32 fromX, u32 fromY, u32 width, u32 height)
		{
			const u32 texel = row / size.Width;
			for (u32 y = 0; got && y < height; ++y)
				for (u32 x = 0; x < width * texel; ++x)
					if (got[y * pitch + x] != byteAt(x + fromX * texel, y + fromY))
						return true;
			return !got;
		};
		const u8* got = static_cast<const u8*>(a->lock(ETLM_READ_ONLY));
		if (differs(got, a->getPitch(), 0, 0, size.Width, size.Height))
			++lost, printf("  format %u: bytes lost\n", i);
		a->unlock();
		const bool copied = d->copyTexture(b, a);
		got = static_cast<const u8*>(b->lock(ETLM_READ_ONLY));
		if (!copied || differs(got, b->getPitch(), 0, 0, size.Width, size.Height))
			++uncopied, printf("  format %u: not copied\n", i);
		b->unlock();
		IImage* whole = d->createImage(a, core::position2di(0, 0), size);
		IImage* part = d->createImage(a, core::position2di(5, 3), core::dimension2d<u32>(4, 5));
		if (!whole || !part || differs(static_cast<const u8*>(whole->lock()), whole->getPitch(), 0, 0, size.Width, size.Height) ||
			differs(static_cast<const u8*>(part->lock()), part->getPitch(), 5, 3, 4, 5))
			++imaged, printf("  format %u: wrong image\n", i);
		if (whole)
			whole->drop();
		if (part)
			part->drop();
		mips += IImage::isIntegerFormat(format) && a->hasMipMaps();
		d->removeTexture(a);
		d->removeTexture(b);
	}
	check(done >= 30, "formats locked", done, 30);
	check(!lost, "lock() gives back what was written", lost);
	check(!uncopied, "copyTexture()", uncopied);
	check(!imaged, "createImage() of a texture has its bytes", imaged);
	check(!mips, "an integer texture has no mips", mips);

	check(!d->createImage(ECF_R32_UINT, size) && !d->createImage(ECF_R10G10B10A2, size) && !d->createImage(ECF_R9G9B9E5, size),
		"images refuse the formats they have no colors for");
	u32 raw[4] = { 1, 2, 3, 4 };
	check(!d->createImageFromData(ECF_R32_UINT, core::dimension2d<u32>(2, 2), raw, false, false), "createImageFromData() too");
	ITexture* ints = d->addTexture(core::dimension2d<u32>(2, 2), "ints", ECF_R32_UINT);
	IImage* image = d->createImage(ints, core::position2di(0, 0), core::dimension2d<u32>(2, 2));
	image->setPixel(0, 0, SColor(1, 2, 3, 4));
	check(image->getPixel(0, 0) == SColor(0), "an integer image has no colors");
	image->drop();
	u32 blocks[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }; // 8x8 texels of BC1
	image = d->createImageFromData(ECF_DXT1, core::dimension2d<u32>(8, 8), blocks, true, false);
	ITexture* compressed = d->addTexture("blocks", image);
	image->drop();
	image = compressed ? d->createImage(compressed, core::position2di(0, 0), core::dimension2d<u32>(8, 8)) : 0;
	check(compressed && !image, "createImage() refuses a block compressed texture");
	if (image)
		image->drop();
}

//! Everything rendered, on the driver or in a deferred context.
static void formatDrawing(SFormatTest& t)
{
	using namespace video;
	IVideoDriver* d = t.D;
	const core::dimension2d<u32> size(8, 8);
	char what[160];

	// ---- integer targets
	for (u32 i = 0; i < 18; ++i)
	{
		const bool negative = i >= 9;
		const ECOLOR_FORMAT format = negative ? signedTwin(kUints[i - 9]) : kUints[i];
		const u32 channels = channelsOf(i % 9), bytes = channelBytesOf(i % 9);
		ITexture* target = d->addRenderTargetTexture(size, "integers", format);
		if (!target)
		{
			t.expect(false, "integer render target", format);
			continue;
		}
		t.frame([&] { t.On->setRenderTarget(target, true, true, SColor(210, 11, 22, 233)); }, [&] { t.read(target); });
		const u32 clear[4] = { 11, 22, 233, 210 };
		bool ok = true;
		for (u32 c = 0; c < channels; ++c)
			ok = ok && t.value(3, 2, c, bytes) == (negative && bytes == 1 ? core::min_(clear[c], 127u) : clear[c]) && t.value(7, 7, c, bytes) == t.value(3, 2, c, bytes);
		sprintf_s(what, "format %d cleared to integers", format);
		t.expect(ok, what, t.value(3, 2, 0, bytes), clear[0]);

		t.frame([&]
		{
			t.On->setRenderTarget(target, true, true, SColor(0));
			t.quad(flat(t.IntegerMat[(negative ? 3 : 0) + bytes / 2]));
		}, [&] { t.read(target); });
		u32 wrong = 0;
		for (u32 y = 0; y < 8; ++y)
			for (u32 x = 0; x < 8; ++x)
				for (u32 c = 0; c < channels; ++c)
					wrong += t.value(x, y, c, bytes) != integerPixel(x, y, c, bytes);
		sprintf_s(what, "format %d rendered exactly", format);
		t.expect(!wrong, what, wrong);
		d->removeTexture(target);
	}

	// ---- one object number, a transparent material
	ITexture* color = d->addRenderTargetTexture(size, "color", ECF_A8R8G8B8);
	ITexture* ids = d->addRenderTargetTexture(size, "ids", ECF_R32_UINT);
	core::array<IRenderTarget> targets;
	targets.push_back(IRenderTarget(color));
	targets.push_back(IRenderTarget(ids));
	core::array<bool> clears;
	clears.push_back(true);
	clears.push_back(true);
	long red = 0, first = 0, last = 0;
	t.frame([&]
	{
		t.On->setRenderTarget(targets, clears, true, SColor(50, 50, 50, 50), 0);
		t.quad(flat(t.ColorIdMat), SColor(255, 100, 100, 100));
	}, [&]
	{
		t.read(color);
		red = t.value(2, 2, 1, 1);
		t.read(ids);
		first = (long)(t.packed(0, 5) - 3000000000u);
		last = (long)(t.packed(7, 5) - 3000000000u);
	});
	t.expect(close(red, 150), "the color beside an integer target is blended", red, 150);
	t.expect(first == 0 && last == 7, "the integer target is not", first * 10 + last, 7);
	// Cleared apart from each other, and the integer one with a material that blends on its own.
	t.frame([&]
	{
		clears[0] = false;
		t.On->setRenderTarget(targets, clears, true, SColor(1, 2, 3, 4), 0);
		clears[0] = true;
	}, [&]
	{
		t.read(color);
		red = t.value(2, 2, 1, 1);
		t.read(ids);
	});
	t.expect(close(red, 150) && t.packed(4, 4) == 2, "clearing only the integer target of two", red, 150);

	// ---- a logic op with a target in the second place that no device has it for
	if (d->queryFeature(EVDF_LOGIC_OP))
	{
		ITexture* numbers = d->addRenderTargetTexture(size, "numbers", ECF_R32F);
		core::array<IRenderTarget> mixed;
		mixed.push_back(IRenderTarget(ids));
		mixed.push_back(IRenderTarget(numbers));
		SMaterial op = flat(t.IdFloatMat);
		op.LogicOp = ELO_COPY; // the same picture with and without it
		t.frame([&]
		{
			t.On->setRenderTarget(mixed, clears, true, SColor(0), 0);
			t.quad(op, SColor(255, 255, 255, 255));
		}, [&]
		{
			t.read(ids);
			first = (long)t.packed(4, 4);
			t.read(numbers);
			last = (long)t.packed(4, 4);
		});
		t.expect(first == 9, "a logic op beside a float target, the integer target is drawn", first, 9);
		t.expect(last == 0x3f800000, "a logic op beside a float target, the float target is drawn", last, 0x3f800000);
		d->removeTexture(numbers);
	}
	else
		printf("SKIP: %sa logic op beside a float target, no EVDF_LOGIC_OP\n", t.Prefix);

	// ---- one slice of an integer array
	ITexture* array = d->addRenderTargetTexture(size, "integerArray", ECF_R16_UINT, 1, 0, 3, ETT_2D_ARRAY);
	if (array)
	{
		u32 slices[3] = {};
		t.frame([&]
		{
			for (u32 s = 0; s < 3; ++s)
				t.On->setRenderTargetSlice(array, s, true, SColor(0, 200 + s, 0, 0));
		}, [&]
		{
			for (u32 s = 0; s < 3; ++s)
			{
				const u16* p = static_cast<const u16*>(array->lock(ETLM_READ_ONLY, s));
				slices[s] = p ? p[5] : 0;
				if (p)
					array->unlock();
			}
		});
		t.expect(slices[0] == 200 && slices[1] == 201 && slices[2] == 202, "each slice of an integer array cleared", slices[0], 200);
	}
	else
		t.expect(false, "integer array");

	// ---- gradients in the packed and 16 bit formats, from the center of the texel
	const core::dimension2d<u32> large(32, 32);
	auto gradient = [&](ECOLOR_FORMAT format, s32 material)
	{
		ITexture* target = d->queryTextureFormat(format, EFU_RENDER_TARGET) ? d->addRenderTargetTexture(large, "gradient", format) : 0;
		if (!target)
		{
			printf("SKIP: format %d is no render target here\n", format);
			return false;
		}
		t.frame([&]
		{
			t.On->setRenderTarget(target, true, true, SColor(0));
			t.quad(flat(material));
		}, [&] { t.read(target); });
		d->removeTexture(target);
		return true;
	};
	auto worst = [&](const std::function<f32(u32, u32, u32)>& got, const std::function<f32(f32, f32, u32)>& want, u32 channels)
	{
		f32 error = 0;
		for (u32 y = 0; y < 32; ++y)
			for (u32 x = 0; x < 32; ++x)
				for (u32 c = 0; c < channels; ++c)
					error = core::max_(error, core::abs_(got(x, y, c) - want((x + .5f) / 32.f, (y + .5f) / 32.f, c)));
		return error;
	};
	const auto plainWant = [](f32 x, f32 y, u32 c) { return c == 0 ? x : c == 1 ? y : c == 2 ? 1.f - x : y < .5f ? 1.f : 1.f / 3.f; };
	const auto signedWant = [](f32 x, f32 y, u32 c) { return c == 0 ? x : c == 1 ? -y : c == 2 ? x * 2.f - 1.f : -.5f; };
	auto within = [&](f32 error, f32 limit, const char* name) { t.expect(error <= limit, name, (long)(error * 1e6f), (long)(limit * 1e6f)); };
	if (gradient(ECF_R10G10B10A2, t.GradientMat))
		within(worst([&](u32 x, u32 y, u32 c) { return c == 3 ? (t.packed(x, y) >> 30) / 3.f : ((t.packed(x, y) >> (10 * c)) & 1023) / 1023.f; }, plainWant, 4),
			1.f / 1023.f, "gradient in R10G10B10A2");
	if (gradient(ECF_R11G11B10F, t.GradientMat))
	{
		const auto small = [](u32 bits, u32 mantissa)
		{
			const u32 e = bits >> mantissa, m = bits & ((1u << mantissa) - 1);
			return e ? ldexpf(1.f + m / (f32)(1u << mantissa), (int)e - 15) : ldexpf(m / (f32)(1u << mantissa), -14);
		};
		within(worst([&](u32 x, u32 y, u32 c) { return c == 2 ? small(t.packed(x, y) >> 22, 5) : small((t.packed(x, y) >> (11 * c)) & 2047, 6); }, plainWant, 3),
			1.f / 32.f, "gradient in R11G11B10F");
	}
	if (gradient(ECF_R16G16B16A16, t.GradientMat))
		within(worst([&](u32 x, u32 y, u32 c) { return t.value(x, y, c, 2) / 65535.f; }, plainWant, 4), 1.5f / 65535.f, "gradient in R16G16B16A16");
	if (gradient(ECF_R16G16B16A16S, t.SignedMat))
		within(worst([&](u32 x, u32 y, u32 c) { return (s16)t.value(x, y, c, 2) / 32767.f; }, signedWant, 4), 1.5f / 32767.f, "gradient in R16G16B16A16S");

	// ---- sRGB targets: 100 / 255 linear is stored as 168
	ITexture* srgb = d->addRenderTargetTexture(size, "srgb", ECF_A8R8G8B8_SRGB);
	ITexture* linear = d->addRenderTargetTexture(size, "linear", ECF_A8R8G8B8);
	long stored = 0, plain = 0, alpha = 0;
	t.frame([&]
	{
		t.On->setRenderTarget(srgb, true, true, SColor(0));
		t.quad(flat(t.FlatMat), SColor(100, 100, 100, 100));
		t.On->setRenderTarget(linear, true, true, SColor(0));
		t.quad(flat(t.FlatMat), SColor(100, 100, 100, 100));
	}, [&]
	{
		t.read(srgb);
		stored = t.value(3, 3, 1, 1);
		alpha = t.value(3, 3, 3, 1);
		t.read(linear);
		plain = t.value(3, 3, 1, 1);
	});
	t.expect(close(stored, 168), "an sRGB target encodes what is drawn", stored, 168);
	t.expect(close(alpha, 100), "but not its alpha", alpha, 100);
	t.expect(plain == 100, "an ordinary target does not", plain, 100);
	t.frame([&]
	{
		t.On->setRenderTarget(srgb, true, true, SColor(255, 100, 100, 100));
		t.quad(flat(t.AddMat), SColor(255, 100, 100, 100));
		t.On->setRenderTarget(linear, true, true, SColor(255, 9, 9, 9));
	}, [&] { t.read(srgb); });
	stored = t.value(3, 3, 1, 1);
	t.expect(close(stored, 229), "cleared and blended in linear: 200 is stored as 229", stored, 229);
	ITexture* samples = d->addRenderTargetTexture(size, "srgbSamples", ECF_A8R8G8B8_SRGB, 4, 0, 1, ETT_2D);
	SMaterial through = flat(t.TexturedMat);
	t.frame([&]
	{
		t.On->setRenderTarget(samples, true, true, SColor(0));
		t.quad(flat(t.FlatMat), SColor(255, 100, 100, 100));
		t.On->setRenderTarget(linear, true, true, SColor(0));
		through.setTexture(0, samples);
		t.quad(through);
		t.On->setRenderTarget(srgb, true, true, SColor(0));
		through.setTexture(0, linear);
		t.quad(through);
	}, [&]
	{
		t.read(linear);
		plain = t.value(3, 3, 1, 1);
		t.read(srgb);
		stored = t.value(3, 3, 1, 1);
	});
	t.expect(close(plain, 100), "a multisampled sRGB target sampled as linear", plain, 100);
	t.expect(close(stored, 168), "and stored again through an sRGB target", stored, 168);
	d->removeTexture(color);
	d->removeTexture(ids);
	if (array)
		d->removeTexture(array);
	d->removeTexture(srgb);
	d->removeTexture(linear);
	d->removeTexture(samples);
}

//! Integer textures in shaders, and what an integer target cannot have.
static void formatShaderChecks(SFormatTest& t)
{
	using namespace video;
	IVideoDriver* d = t.D;
	IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	auto computeShader = [&](const char* source, const char* what)
	{
		const s32 id = gpu->addComputeShader(source, "main", ECST_CS_5_0, 0);
		check(id >= 0, what);
		return id;
	};
	const s32 loadUint = computeShader(kLoadUint, "shader reading unsigned integers"), loadSint = computeShader(kLoadSint, "shader reading signed integers"),
		loadFloat = computeShader(kLoadFloat, "shader reading packed floats"), store = computeShader(kStoreUint, "shader writing integers"),
		atomicUint = computeShader(kAtomicUint, "atomics on a texture"), atomicSint = computeShader(kAtomicSint, "signed atomics on a texture");
	const core::dimension2d<u32> size(8, 8);
	char what[160];

	for (u32 i = 0; i < 18; ++i)
	{
		const bool negative = i >= 9;
		const ECOLOR_FORMAT format = negative ? signedTwin(kUints[i - 9]) : kUints[i];
		const u32 channels = channelsOf(i % 9), bytes = channelBytesOf(i % 9);
		ITexture* texture = d->addTexture(size, "loaded", format);
		u8* p = static_cast<u8*>(texture->lock(ETLM_WRITE_ONLY));
		for (u32 y = 0; p && y < 8; ++y)
			for (u32 x = 0; x < 8; ++x)
				for (u32 c = 0; c < channels; ++c)
				{
					const u32 v = 0xF0F1F2F3u + c * 0x01010101u + x + 8 * y; // the top bit of every size
					memcpy(p + y * texture->getPitch() + (x * channels + c) * bytes, &v, bytes);
				}
		if (p)
			texture->unlock();
		t.frame([&] { t.compute(negative ? loadSint : loadUint, texture, false); }, [&] { t.Data->downloadFromGPU(); });
		bool ok = true;
		for (u32 c = 0; c < 4; ++c)
		{
			u32 want = 0xF0F1F2F3u + c * 0x01010101u + 3 + 8 * 2;
			if (c >= channels)
				want = c == 3; // what a missing channel reads as
			else if (negative)
				want = bytes == 1 ? (u32)(s32)(s8)want : bytes == 2 ? (u32)(s32)(s16)want : want;
			else
				want &= bytes == 1 ? 0xFFu : bytes == 2 ? 0xFFFFu : 0xFFFFFFFFu;
			ok = ok && t.result(c) == want;
		}
		sprintf_s(what, "format %d read by a shader", format);
		check(ok, what, t.result(0));
		d->removeTexture(texture);

		if (negative || !d->queryTextureFormat(format, EFU_UNORDERED_ACCESS))
			continue;
		ITexture* written = d->addUAVTexture(size, "written", format);
		t.frame([&] { t.compute(store, written, true); }, [&] { t.read(written); });
		const u32 want[4] = { 6, 15, 26, 35 };
		ok = true;
		for (u32 c = 0; c < channels; ++c)
			ok = ok && t.value(6, 5, c, bytes) == want[c];
		sprintf_s(what, "format %d written by a compute shader", format);
		check(ok, what, t.value(6, 5, 0, bytes), want[0]);
		d->removeTexture(written);
	}

	ITexture* counts = d->addUAVTexture(size, "counts", ECF_R32_UINT);
	ITexture* lowest = d->addUAVTexture(size, "lowest", ECF_R32_SINT);
	t.frame([&]
	{
		t.compute(atomicUint, counts, true);
		t.compute(atomicUint, counts, true);
		t.compute(atomicSint, lowest, true);
	}, [&]
	{
		u32 wrong = 0;
		t.read(counts);
		for (u32 y = 0; y < 8; ++y)
			for (u32 x = 0; x < 8; ++x)
				wrong += t.packed(x, y) != 8000000 + 4 * (4 * x + 1);
		check(!wrong, "InterlockedAdd on R32_UINT, two dispatches", t.packed(0, 0), 8000004);
		t.read(lowest);
		for (u32 y = 0; y < 8; ++y)
			for (u32 x = 0; x < 8; ++x)
				wrong += (s32)t.packed(x, y) != -(s32)(2 * x + 1 + 16 * (2 * y + 1));
		check(!wrong, "InterlockedMin on R32_SINT", (s32)t.packed(7, 7), -255);
	});
	if (d->queryFeature(EVDF_PIXEL_SHADER_UAV))
	{
		const s32 pixelAtomic = gpu->addHighLevelShaderMaterial(kPixelAtomic, "vsMain", EVST_VS_5_0, kPixelAtomic, "psMain", EPST_PS_5_0,
			(const c8*)0, "main", EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, EMT_SOLID, 0, 0, EGSL_DEFAULT);
		ITexture* target = d->addRenderTargetTexture(size, "counted", ECF_A8R8G8B8);
		t.frame([&]
		{
			d->setRenderTarget(target, true, true, SColor(0));
			d->bindPixelShaderTexture(1, counts);
			t.quad(flat(pixelAtomic));
			t.quad(flat(pixelAtomic));
			d->unbindPixelShaderResources();
		}, [&]
		{
			t.read(counts);
			check(t.packed(5, 6) == 8000000 + 4 * 21 + 14, "InterlockedAdd from a pixel shader", t.packed(5, 6), 8000098);
		});
	}
	else
		printf("SKIP: no UAVs in pixel shaders\n");

	// R9G9B9E5: 1.0, 0.5 and 0.25 share the exponent 16.
	ITexture* shared = d->addTexture(size, "sharedExponent", ECF_R9G9B9E5);
	u8* p = static_cast<u8*>(shared->lock(ETLM_WRITE_ONLY));
	for (u32 y = 0; p && y < 8; ++y)
		for (u32 x = 0; x < 8; ++x)
		{
			const u32 texelValue = 256 | (128 << 9) | (64 << 18) | (16u << 27);
			memcpy(p + y * shared->getPitch() + x * 4, &texelValue, 4);
		}
	if (p)
		shared->unlock();
	t.frame([&] { t.compute(loadFloat, shared, false); }, [&] { t.Data->downloadFromGPU(); });
	const f32 wanted[4] = { 1.f, .5f, .25f, 1.f };
	bool same = true;
	for (u32 c = 0; c < 4; ++c)
	{
		const u32 bits = t.result(c);
		same = same && !memcmp(&bits, &wanted[c], 4);
	}
	check(same, "R9G9B9E5 read as floats", t.result(0), 0x3F800000);

	// .dds files with a DX10 header: 1.0, 0.5 and 0.25 again, and two integers.
	u32 dds[37 + 256] = { 0x20534444, 124, 0x1007, 8, 8 };
	dds[19] = 32; // size and flags of the pixel format
	dds[20] = 4;
	dds[21] = 0x30315844; // "DX10"
	dds[27] = 0x1000;
	dds[33] = 3; // 2D
	dds[35] = 1; // one slice
	for (u32 i = 0; i < 2; ++i)
	{
		dds[32] = i ? DXGI_FORMAT_R16G16_UINT : DXGI_FORMAT_R11G11B10_FLOAT;
		for (u32 n = 0; n < 64; ++n)
			dds[37 + n] = i ? n | (60000 + n) << 16 : 0x3C0 | 0x380 << 11 | 0x1A0u << 22;
		io::IReadFile* file = t.Device->getFileSystem()->createMemoryReadFile(dds, sizeof(dds), i ? "integers.dds" : "floats.dds");
		ITexture* loaded = d->getTexture(file);
		file->drop();
		check(loaded && loaded->getColorFormat() == (i ? ECF_R16G16_UINT : ECF_R11G11B10F), "the format of a .dds file");
		if (!loaded)
			continue;
		t.frame([&] { t.compute(i ? loadUint : loadFloat, loaded, false); }, [&] { t.Data->downloadFromGPU(); });
		if (i)
			check(t.result(0) == 19 && t.result(1) == 60019, "the integers of a .dds file", t.result(1), 60019);
		else
			check(t.result(0) == 0x3F800000 && t.result(1) == 0x3F000000 && t.result(2) == 0x3E800000, "the floats of a .dds file", t.result(2), 0x3E800000);
	}
	const u32 others[][2] = { { DXGI_FORMAT_R8_SNORM, ECF_R8S }, { DXGI_FORMAT_R8G8B8A8_SNORM, ECF_A8R8G8B8S }, { DXGI_FORMAT_R16G16_FLOAT, ECF_G16R16F },
		{ DXGI_FORMAT_R32G32B32_FLOAT, ECF_B32G32R32F }, { DXGI_FORMAT_R8_UINT, ECF_R8_UINT }, { DXGI_FORMAT_R16G16B16A16_SINT, ECF_R16G16B16A16_SINT },
		{ DXGI_FORMAT_R32G32B32A32_UINT, ECF_R32G32B32A32_UINT }, { DXGI_FORMAT_R10G10B10A2_UNORM, ECF_R10G10B10A2 }, { DXGI_FORMAT_R9G9B9E5_SHAREDEXP, ECF_R9G9B9E5 },
		{ DXGI_FORMAT_R16G16B16A16_UNORM, ECF_R16G16B16A16 }, { DXGI_FORMAT_R16G16B16A16_SNORM, ECF_R16G16B16A16S }, { DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, ECF_A8R8G8B8 } };
	for (u32 i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
	{
		const ECOLOR_FORMAT format = (ECOLOR_FORMAT)others[i][1];
		if (!d->queryTextureFormat(format))
		{
			printf("SKIP: no .dds file of format %u, the device can't sample it\n", others[i][1]);
			continue;
		}
		dds[32] = others[i][0];
		char name[32];
		sprintf_s(name, "other%u.dds", i);
		io::IReadFile* file = t.Device->getFileSystem()->createMemoryReadFile(dds, sizeof(dds), name);
		ITexture* loaded = d->getTexture(file);
		file->drop();
		check(loaded && loaded->getColorFormat() == format, "a .dds file keeps its format", loaded ? loaded->getColorFormat() : -1, format);
	}

	// What an integer target is not given. Each is refused with a line in the log.
	ITexture* single = d->addRenderTargetTexture(size, "samplesRefused", ECF_R32_UINT, 4, 0, 1, ETT_2D);
	ITexture* flatOne = d->addRenderTargetTexture(size, "mipsRefused", ECF_R16_UINT, 1, 0, 1, ETT_2D, 0);
	check(single && flatOne && !flatOne->hasMipMaps(), "an integer target asked for samples and mips has none");
	t.frame([&] { d->setRenderTarget(single, true, true, SColor(0, 77, 0, 0)); t.quad(flat(t.IntegerMat[2])); }, [&] { t.read(single); });
	check(t.packed(4, 4) == integerPixel(4, 4, 0, 4), "and can be rendered to", t.packed(4, 4), integerPixel(4, 4, 0, 4));
	check(!d->addRenderTargetTexture(size, "noTarget", ECF_DXT1), "a format that is no render target gives 0");
	check(!d->addUAVTexture(size, "noUav", ECF_A8R8G8B8_SRGB) && !d->addUAVTexture3D(core::vector3d<u32>(4, 4, 4), "noUav", ECF_A8R8G8B8_SRGB), "a format that is no UAV gives 0");
	check(!d->copyTexture(single, flatOne), "copying between two formats is refused");
}

//! sRGB textures: decoded when sampled, averaged in linear, their stored values left alone.
static void formatSrgbChecks(SFormatTest& t)
{
	using namespace video;
	IVideoDriver* d = t.D;
	const core::dimension2d<u32> size(16, 16);
	// The channels apart from each other, to see their order: 188, 99 and 10 are 128, 32 and 1 in linear.
	IImage* source = d->createImage(ECF_A8R8G8B8, size);
	source->fill(SColor(77, 188, 99, 10));
	IImage* image = d->createImage(ECF_A8R8G8B8_SRGB, size);
	check(image != 0, "an sRGB image");
	source->copyTo(image);
	check(image->getPixel(3, 3) == SColor(77, 188, 99, 10), "copying into it keeps the values", image->getPixel(3, 3).color);
	image->setPixel(0, 0, SColor(1, 2, 3, 4));
	check(image->getPixel(0, 0) == SColor(1, 2, 3, 4) && image->getRedMask() == 0xFF0000 && image->getAlphaMask() == 0xFF000000, "its pixels");
	image->setPixel(0, 0, SColor(77, 188, 99, 10));

	d->setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, false);
	ITexture* srgb = d->addTexture("srgbTexture", image);
	ITexture* plain = d->addTexture("plainTexture", source);
	check(srgb && srgb->getColorFormat() == ECF_A8R8G8B8_SRGB && srgb->hasAlpha() && plain->getColorFormat() == ECF_A8R8G8B8, "their textures");
	IImage* back = d->createImage(srgb, core::position2di(0, 0), size);
	check(back && back->getColorFormat() == ECF_A8R8G8B8_SRGB && back->getPixel(5, 5) == SColor(77, 188, 99, 10), "and back to an image");
	if (back)
		back->drop();
	ITexture* target = d->addRenderTargetTexture(size, "sampled", ECF_A32B32G32R32F);
	SMaterial m = flat(t.TexturedMat);
	auto sampled = [&](ITexture* texture, const char* what, f32 r, f32 g, f32 b)
	{
		t.frame([&]
		{
			m.setTexture(0, texture);
			d->setRenderTarget(target, true, true, SColor(0));
			t.quad(m);
		}, [&] { t.read(target); });
		const f32 want[4] = { r, g, b, 77 / 255.f };
		bool ok = true;
		for (u32 c = 0; c < 4; ++c)
			ok = ok && core::abs_(t.real(4, 4, c) - want[c]) < .002f;
		check(ok, what, (long)(t.real(4, 4, 0) * 1000), (long)(r * 1000));
	};
	sampled(srgb, "an sRGB texture is read as linear, its alpha as it is", .5029f, .1248f, .0030f);
	sampled(plain, "an ordinary one with the same bytes as before", 188 / 255.f, 99 / 255.f, 10 / 255.f);
	image->drop();
	source->drop();

	// Black and white texels: half the light is 188 in sRGB, and 128 where nothing is decoded.
	auto checker = [&](ECOLOR_FORMAT format)
	{
		IImage* c = d->createImage(format, size);
		for (u32 y = 0; y < size.Height; ++y)
			for (u32 x = 0; x < size.Width; ++x)
				c->setPixel(x, y, (x ^ y) & 1 ? SColor(255, 255, 255, 255) : SColor(255, 0, 0, 0));
		return c;
	};
	auto level = [&](ITexture* texture, u32 mip)
	{
		m = flat(t.MipMat);
		m.UseMipMaps = true;
		m.setTexture(0, texture);
		t.frame([&]
		{
			d->setRenderTarget(target, true, true, SColor(0));
			t.quad(m, SColor(mip, 0, 0, 0));
		}, [&] { t.read(target); });
		return t.real(4, 4, 1);
	};
	d->setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, true);
	for (u32 i = 0; i < 2; ++i)
	{
		const ECOLOR_FORMAT format = i ? ECF_A8R8G8B8 : ECF_A8R8G8B8_SRGB;
		IImage* c = checker(format);
		ITexture* mipped = d->addTexture(i ? "plainMips" : "srgbMips", c);
		c->drop();
		check(mipped->hasMipMaps(), "a mip chain");
		const f32 one = level(mipped, 1), three = level(mipped, 3);
		check(core::abs_(one - .5f) < .01f && core::abs_(three - .5f) < .01f, i ? "ordinary mips average the bytes" : "sRGB mips average the light", (long)(one * 1000), 500);
		const u8* p = static_cast<const u8*>(mipped->lock(ETLM_READ_ONLY, 1));
		const long stored = p ? p[1] : -1, want = i ? 128 : 188;
		if (p)
			mipped->unlock();
		check(close(stored, want), "what the first mip stores", stored, want);

		// The same for a render target that makes its own chain.
		ITexture* rendered = d->addRenderTargetTexture(size, i ? "plainChain" : "srgbChain", format, 1, 0, 1, ETT_2D, 0);
		check(rendered && rendered->hasMipMaps(), "a render target with a mip chain");
		if (!rendered)
			continue;
		m = flat(t.TexturedMat);
		m.setTexture(0, mipped);
		m.TextureLayer[0].AnisotropicFilter = 0;
		m.UseMipMaps = false;
		t.frame([&] { d->setRenderTarget(rendered, true, true, SColor(0)); t.quad(m); }, [&] { rendered->regenerateMipMapLevels(); });
		const f32 again = level(rendered, 2);
		check(core::abs_(again - .5f) < .01f, i ? "regenerated in bytes" : "regenerated in linear", (long)(again * 1000), 500);
	}
	d->setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, false);
}

// ---- vertex attributes: a bumpy patch with every attribute in 32 bits, and with the compact types.
struct SWideVertex
{
	f32 Pos[3], Normal[3], Tangent[4], UV[2];
	u32 Ids[4];
	s32 Signed[4];
	bool operator==(const SWideVertex& other) const { return !memcmp(this, &other, sizeof(other)); }
};
struct SCompactVertex
{
	u16 Pos[4]; // EVAT_HALF
	u32 Normal; // EVAT_UINT_10_10_10_2
	s16 Tangent[4]; // EVAT_SHORT_NORM
	u16 UV[2]; // EVAT_USHORT_NORM
	u8 Ids[4]; // EVAT_UBYTE_INT
	s8 Signed[4]; // EVAT_BYTE_INT
	bool operator==(const SCompactVertex& other) const { return !memcmp(this, &other, sizeof(other)); }
};
//! For the vertex shader of the built-in materials.
struct SCompactStandardVertex
{
	u16 Pos[4]; // EVAT_HALF
	s16 Normal[4]; // EVAT_SHORT_NORM
	video::SColor Color;
	u16 UV[2]; // EVAT_HALF
	bool operator==(const SCompactStandardVertex& other) const { return !memcmp(this, &other, sizeof(other)); }
};

static const char* kPackedVertex =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 t : TANGENT; float2 uv : TEXCOORD0; uint4 ids : BLENDINDICES; int4 s : TEXCOORD1; };\n"
	"struct VSOut { float4 pos : SV_Position; float3 n : TEXCOORD0; float4 t : TEXCOORD1; float2 uv : TEXCOORD2; nointerpolation uint4 ids : TEXCOORD3; nointerpolation int4 s : TEXCOORD4; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.n = UNPACK(i.n); o.t = i.t; o.uv = i.uv; o.ids = i.ids; o.s = i.s; return o; }\n"
	"struct Out { float4 a : SV_Target0; float4 b : SV_Target1; float4 c : SV_Target2; uint4 d : SV_Target3; };\n"
	"Out psMain(VSOut i) { Out o; o.a = float4(i.n * 0.5 + 0.5, 1); o.b = i.t * 0.5 + 0.5; o.c = float4(i.uv, 0, 1);\n"
	"o.d = uint4(i.ids.x + 256 * i.ids.y, i.ids.z + 256 * i.ids.w, i.s.x + 1000, i.s.y + 1000); return o; }\n";

//! For numbers between 2^-14 and 65504, and 0.
static u16 toHalf(f32 v)
{
	s32 e;
	const f32 m = frexpf(fabsf(v), &e); // 0.5 to 1
	return (u16)((v < 0 ? 0x8000 : 0) | (v == 0 ? 0 : ((e + 14) << 10) + (s32)(m * 2048 + .5f) - 1024));
}

static u32 differing(const std::vector<u8>& a, const std::vector<u8>& b)
{
	u32 count = a.size() != b.size();
	for (size_t i = 0; i < a.size() && i < b.size(); ++i)
		count += core::abs_((s32)a[i] - (s32)b[i]) > 1;
	return count;
}

static void formatVertexDrawing(SFormatTest& t, s32 wideMat, s32 compactMat)
{
	using namespace video;
	IVideoDriver* d = t.D;
	IVertexDescriptor* wideLayout = d->addVertexDescriptor("formatWideVertex");
	IVertexDescriptor* compactLayout = d->addVertexDescriptor("formatCompactVertex");
	IVertexDescriptor* standardLayout = d->addVertexDescriptor("formatCompactStandardVertex");
	if (!t.Control)
	{
		const E_VERTEX_ATTRIBUTE_TYPE types[2][6] = { { EVAT_FLOAT, EVAT_FLOAT, EVAT_FLOAT, EVAT_FLOAT, EVAT_UINT, EVAT_INT },
			{ EVAT_HALF, EVAT_UINT_10_10_10_2, EVAT_SHORT_NORM, EVAT_USHORT_NORM, EVAT_UBYTE_INT, EVAT_BYTE_INT } };
		for (u32 i = 0; i < 2; ++i)
		{
			IVertexDescriptor* layout = i ? compactLayout : wideLayout;
			layout->addAttribute("pos", i ? 4 : 3, EVAS_POSITION, types[i][0], 0);
			layout->addAttribute("normal", 3, EVAS_NORMAL, types[i][1], 0);
			layout->addAttribute("tangent", 4, EVAS_TANGENT, types[i][2], 0);
			layout->addAttribute("uv", 2, EVAS_TEXCOORD0, types[i][3], 0);
			layout->addAttribute("ids", 4, EVAS_BLEND_INDICES, types[i][4], 0);
			layout->addAttribute("signed", 4, EVAS_TEXCOORD1, types[i][5], 0);
			check(layout->getVertexSize(0) == (i ? sizeof(SCompactVertex) : sizeof(SWideVertex)), "size of a vertex",
				layout->getVertexSize(0), i ? sizeof(SCompactVertex) : sizeof(SWideVertex));
		}
		standardLayout->addAttribute("inPosition", 4, EVAS_POSITION, EVAT_HALF, 0);
		standardLayout->addAttribute("inNormal", 4, EVAS_NORMAL, EVAT_SHORT_NORM, 0);
		standardLayout->addAttribute("inColor", 4, EVAS_COLOR, EVAT_UBYTE, 0);
		standardLayout->addAttribute("inTexCoord0", 2, EVAS_TEXCOORD0, EVAT_HALF, 0);
	}
	scene::CMeshBuffer<SWideVertex>* wide = new scene::CMeshBuffer<SWideVertex>(wideLayout);
	scene::CMeshBuffer<SCompactVertex>* compact = new scene::CMeshBuffer<SCompactVertex>(compactLayout);
	Mesh* standard = new Mesh(d->getVertexDescriptor(0));
	scene::CMeshBuffer<SCompactStandardVertex>* compactStandard = new scene::CMeshBuffer<SCompactStandardVertex>(standardLayout);
	scene::IMeshBuffer* meshes[4] = { wide, compact, standard, compactStandard };
	const u32 side = 9;
	for (u32 i = 0; i < side * side; ++i)
	{
		const f32 x = (i % side) / 4.f - 1, y = (i / side) / 4.f - 1; // exact in 16 bits: the same pixels are covered
		const core::vector3df n = core::vector3df(x * .8f, y * .6f, -1).normalize(), side3 = core::vector3df(1, x * y, x).normalize();
		const f32 u = x * .5f + .5f, v = .5f - y * .5f;
		const u8 id = (u8)(i * 3);
		const SWideVertex w = { { x, y, .5f }, { n.X, n.Y, n.Z }, { side3.X, side3.Y, side3.Z, x < 0 ? -1.f : 1.f }, { u, v },
			{ id, 255, 7, 200 }, { -128, (s32)i, 0, 127 } };
		wide->getVertexBuffer(0)->addVertex(&w);
		auto snorm = [](f32 f) { return (s16)core::round32(f * 32767); };
		auto ten = [](f32 f) { return (u32)core::round32((f * .5f + .5f) * 1023); };
		const SCompactVertex c = { { toHalf(x), toHalf(y), toHalf(.5f), toHalf(1) }, ten(n.X) | ten(n.Y) << 10 | ten(n.Z) << 20,
			{ snorm(side3.X), snorm(side3.Y), snorm(side3.Z), snorm(x < 0 ? -1.f : 1.f) }, { (u16)core::round32(u * 65535), (u16)core::round32(v * 65535) },
			{ id, 255, 7, 200 }, { -128, (s8)i, 0, 127 } };
		compact->getVertexBuffer(0)->addVertex(&c);
		const SColor color(255, 100 + i, 200 - i, 90);
		const S3DVertex s(core::vector3df(x, y, .5f), n, color, core::vector2df(u, v));
		standard->getVertexBuffer(0)->addVertex(&s);
		const SCompactStandardVertex cs = { { toHalf(x), toHalf(y), toHalf(.5f), toHalf(1) }, { snorm(n.X), snorm(n.Y), snorm(n.Z), 0 }, color, { toHalf(u), toHalf(v) } };
		compactStandard->getVertexBuffer(0)->addVertex(&cs);
	}
	for (u32 m = 0; m < 4; ++m)
	{
		for (u32 y = 0; y + 1 < side; ++y)
			for (u32 x = 0; x + 1 < side; ++x)
			{
				const u32 a = y * side + x, corners[6] = { a, a + side, a + side + 1, a, a + side + 1, a + 1 };
				for (u32 i = 0; i < 6; ++i)
					meshes[m]->getIndexBuffer()->addIndex(corners[i]);
			}
		meshes[m]->setDirty();
	}

	const core::dimension2d<u32> size(64, 64);
	core::array<IRenderTarget> targets;
	const c8* names[4] = { "vertexNormal", "vertexTangent", "vertexUV", "vertexIds" };
	for (u32 i = 0; i < 4; ++i)
		targets.push_back(IRenderTarget(d->addRenderTargetTexture(size, names[i], i < 3 ? ECF_A8R8G8B8 : ECF_R32G32B32A32_UINT)));
	core::array<bool> clears;
	clears.push_back(true);
	std::vector<u8> pictures[2][4];
	for (u32 m = 0; m < 2; ++m)
		t.frame([&]
		{
			t.On->setRenderTarget(targets, clears, true, SColor(0), 0);
			t.On->setMaterial(flat(m ? compactMat : wideMat));
			t.On->drawMeshBuffer(meshes[m]);
		}, [&]
		{
			for (u32 i = 0; i < 4; ++i)
			{
				t.read(targets[i].RenderTexture);
				pictures[m][i] = t.Bytes;
			}
		});
	const c8* what[4] = { "half positions and 10:10:10:2 normals, bytes that differ from floats", "16 bit signed normalized tangents",
		"16 bit normalized texture coordinates", "8 bit integers" };
	for (u32 i = 0; i < 4; ++i)
		t.expect(differing(pictures[0][i], pictures[1][i]) == 0, what[i], differing(pictures[0][i], pictures[1][i]), 0);
	// The first vertex of a triangle gives the integers. t.Bytes is the last target: pixel 34, 50 is in the cell 4, 1 seen from below.
	const u32 first = t.value(34, 50, 0, 4) & 255, id = 255 * 256 + first;
	t.expect(first == (u32)(u8)(3 * t.value(34, 50, 3, 4) - 3000), "both integers of one vertex", first, (u8)(3 * t.value(34, 50, 3, 4) - 3000));
	t.expect(t.value(34, 50, 0, 4) == id && t.value(34, 50, 1, 4) == 200 * 256 + 7 && t.value(34, 50, 2, 4) == 872, "8 bit integers, their values",
		t.value(34, 50, 2, 4), 872);
	const long normal = pictures[1][0][(32 * 64 + 32) * 4 + 1];
	t.expect(close(normal, 126), "Y of the normal beside the middle", normal, 126);

	// ---- built-in material, lit
	SMaterial lit;
	lit.BackfaceCulling = false;
	lit.ZBuffer = ECFN_DISABLED;
	SLight light;
	light.Type = ELT_DIRECTIONAL;
	light.Direction = core::vector3df(.3f, -.2f, 1).normalize();
	light.DiffuseColor = SColorf(1, 1, 1);
	light.AmbientColor = light.SpecularColor = SColorf(0, 0, 0);
	for (u32 m = 0; m < 2; ++m)
		t.frame([&]
		{
			t.On->setRenderTarget(targets[0].RenderTexture, true, true, SColor(0));
			for (u32 i = 0; i < 3; ++i)
				t.On->setTransform((E_TRANSFORMATION_STATE)(ETS_VIEW + i), core::IdentityMatrix);
			t.On->deleteAllDynamicLights();
			t.On->addDynamicLight(light);
			t.On->setMaterial(lit);
			t.On->drawMeshBuffer(meshes[2 + m]);
			t.On->deleteAllDynamicLights();
		}, [&] { t.read(targets[0].RenderTexture); pictures[m][0] = t.Bytes; });
	const long middle = pictures[0][0][(32 * 64 + 32) * 4 + 1], corner = pictures[0][0][(2 * 64 + 2) * 4 + 1];
	t.expect(middle > 40 && corner != middle, "a lit built-in material, from the middle to a corner", middle, corner);
	t.expect(differing(pictures[0][0], pictures[1][0]) == 0, "the same with compact vertices", differing(pictures[0][0], pictures[1][0]), 0);

	if (!t.Control)
	{
		// The box is of floats only.
		compact->getBoundingBox() = core::aabbox3df(-1, -1, 0, 1, 1, 1);
		compact->recalculateBoundingBox();
		check(compact->getBoundingBox() == core::aabbox3df(-1, -1, 0, 1, 1, 1), "the box of half positions is left alone");
		scene::CMeshBuffer<SCompactVertex>* welded = new scene::CMeshBuffer<SCompactVertex>(compactLayout);
		compact->getVertexBuffer(0)->addVertex(compact->getVertexBuffer(0)->getVertices());
		t.Device->getSceneManager()->getMeshManipulator()->createWelded(compact, welded);
		check(welded->getVertexBuffer(0)->getVertexCount() == side * side, "compact vertices welded", welded->getVertexBuffer(0)->getVertexCount(), side * side);
		welded->drop();
	}
	for (u32 i = 0; i < 4; ++i)
	{
		meshes[i]->drop();
		d->removeTexture(targets[i].RenderTexture);
	}
}

static void formatDescriptorChecks(video::IVideoDriver* d)
{
	using namespace video;
	IVertexDescriptor* layout = d->addVertexDescriptor("formatDescriptor");
	const E_VERTEX_ATTRIBUTE_TYPE types[5] = { EVAT_HALF, EVAT_SHORT_NORM, EVAT_USHORT_NORM, EVAT_BYTE_INT, EVAT_UBYTE_INT };
	u32 taken = 0;
	for (u32 i = 0; i < 5; ++i)
		taken += layout->addAttribute("three", 3, EVAS_CUSTOM, types[i], 0);
	check(!taken && !layout->getAttributeCount(), "three elements of 8 or 16 bits are refused", taken, 0);
	layout->addAttribute("pos", 3, EVAS_POSITION, EVAT_FLOAT, 0);
	layout->addAttribute("normal", 4, EVAS_NORMAL, EVAT_UINT_10_10_10_2, 0);
	layout->addAttribute("uv", 2, EVAS_TEXCOORD0, EVAT_HALF, 0);
	layout->addAttribute("instance", 4, EVAS_TEXCOORD1, EVAT_HALF, 1);
	check(layout->getVertexSize(0) == 20 && layout->getVertexSize(1) == 8, "sizes of two buffers", layout->getVertexSize(0), 20);
	layout->removeAttribute(0);
	IVertexAttribute* uv = layout->getAttributeBySemantic(EVAS_TEXCOORD0);
	check(layout->getVertexSize(0) == 8 && uv && uv->getSemantic() == EVAS_TEXCOORD0 && uv->getOffset() == 4, "the attributes after a removed one", layout->getVertexSize(0), 8);
}

static void formatChecks(video::E_DRIVER_TYPE type, bool multithreaded)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = multithreaded;
	params.LoggingLevel = ELL_WARNING;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, multithreaded ? "device, multithreaded" : "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	auto material = [&](const char* source, video::E_MATERIAL_TYPE base = video::EMT_SOLID)
	{
		const s32 id = gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_4_0, source, "psMain", video::EPST_PS_4_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, base, 0, 0, video::EGSL_DEFAULT);
		check(id >= 0, "shader");
		return id;
	};
	SFormatTest t;
	t.Device = device;
	t.D = t.On = d;
	t.Control = 0;
	t.Prefix = "";
	t.Quad = new Mesh(d->getVertexDescriptor(0));
	fill(t.Quad, 100);
	t.Data = new FormatBuffer();
	t.Data->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	t.Data->setHardwareMappingHint(scene::EHM_DYNAMIC);
	t.Data->set_used(4);
	for (u32 i = 0; i < 4; ++i)
		t.Data->SetElement(i, 0);
	t.FlatMat = material(kFlat);
	t.AddMat = material(kFlat, video::EMT_TRANSPARENT_ADD_COLOR);
	t.TexturedMat = material(kTextured);
	t.GradientMat = material(kGradient);
	t.SignedMat = material(kSignedGradient);
	t.ColorIdMat = material(kColorAndId, video::EMT_TRANSPARENT_ADD_COLOR);
	t.IdFloatMat = material(kIdAndFloat);
	t.MipMat = material(kMipLevel);
	const char* scales[3] = { "1", "0x101", "0x1010101" };
	for (u32 i = 0; i < 6; ++i)
	{
		const std::string source = std::string("#define SCALE ") + scales[i % 3] +
			(i < 3 ? "\n#define TYPE uint4\n#define TYPE_FROM(v) v\n" : "\n#define TYPE int4\n#define TYPE_FROM(v) toSigned(v)\n") +
			"int4 toSigned(uint4 v) { return asint(v << (32 - BITS)) >> (32 - BITS); }\n" + kIntegerPixels;
		const std::string bits = std::string("#define BITS ") + (i % 3 == 0 ? "8" : i % 3 == 1 ? "16" : "32") + "\n" + source;
		// Blending is asked for, and has to stay off.
		t.IntegerMat[i] = material(bits.c_str(), i % 2 ? video::EMT_TRANSPARENT_ADD_COLOR : video::EMT_SOLID);
	}
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, true); // integer textures have none all the same
	if (!multithreaded)
		formatQueryChecks(d);
	formatLockChecks(d);
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	formatDrawing(t);
	formatShaderChecks(t);
	formatSrgbChecks(t);
	formatDescriptorChecks(d);
	const s32 wideMat = material((std::string("#define UNPACK(n) (n)\n") + kPackedVertex).c_str());
	const s32 compactMat = material((std::string("#define UNPACK(n) ((n) * 2.0 - 1.0)\n") + kPackedVertex).c_str());
	formatVertexDrawing(t, wideMat, compactMat);

	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		t.On = ctx;
		t.Control = ctx->getDeferredContextControl();
		t.Prefix = "deferred: ";
		check(ctx->queryTextureFormat(video::ECF_R32_UINT, video::EFU_RENDER_TARGET) && !ctx->queryTextureFormat(video::ECF_R32_UINT, video::EFU_FILTER),
			"a deferred context answers for its driver");
		formatDrawing(t);
		formatVertexDrawing(t, wideMat, compactMat);
		ctx->drop();
	}
	t.Quad->drop();
	t.Data->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
