// Texels moved in pieces: updateTextureRegion(), copyTextureRegion(), readbacks that do not wait, and lock() of
// one array slice. A copy of every texture in system memory says what has to come back.
static u32 gTransferSeed = 1;
static u32 transferRandom(u32 below)
{
	gTransferSeed = gTransferSeed * 1103515245 + 12345;
	return below ? (gTransferSeed >> 8) % below : 0;
}

struct STransferTexture
{
	const char* Name;
	video::ITexture* Texture;
	u32 Width, Height, Depth, Mips, Slices;
	u32 Block, Bytes; // texels per block side, bytes per block
	char Kind;        // copies go between textures of one kind
	std::vector<std::vector<u8>> Levels = std::vector<std::vector<u8>>(Mips * Slices); // slice after slice

	u32 side(u32 whole, u32 mip) const { return core::max_(whole >> mip, 1u); }
	u32 blocks(u32 texels) const { return (texels + Block - 1) / Block; }
	std::vector<u8>& level(const video::STextureRegion& r)
	{
		std::vector<u8>& bytes = Levels[r.ArraySlice * Mips + r.MipLevel];
		bytes.resize(size_t(blocks(side(Width, r.MipLevel))) * blocks(side(Height, r.MipLevel)) * side(Depth, r.MipLevel) * Bytes);
		return bytes;
	}
	video::STextureRegion whole(u32 mip, u32 slice) const
	{
		video::STextureRegion r(0, 0, side(Width, mip), side(Height, mip), mip, slice);
		r.Depth = side(Depth, mip);
		return r;
	}
	u32 rowBytes(const video::STextureRegion& r) const { return blocks(r.Width) * Bytes; }
	size_t size(const video::STextureRegion& r) const { return size_t(rowBytes(r)) * blocks(r.Height) * r.Depth; }

	//! Between the model and texels without gaps.
	void move(const video::STextureRegion& r, u8* tight, bool store)
	{
		std::vector<u8>& bytes = level(r);
		const size_t rowPitch = size_t(blocks(side(Width, r.MipLevel))) * Bytes, slicePitch = rowPitch * blocks(side(Height, r.MipLevel));
		for (u32 z = 0; z < r.Depth; ++z)
			for (u32 y = 0; y < blocks(r.Height); ++y, tight += rowBytes(r))
			{
				u8* const at = bytes.data() + (r.Z + z) * slicePitch + (r.Y / Block + y) * rowPitch + size_t(r.X / Block) * Bytes;
				if (store)
					memcpy(at, tight, rowBytes(r));
				else
					memcpy(tight, at, rowBytes(r));
			}
	}
	bool fits(const video::STextureRegion& r) const
	{
		const u32 w = side(Width, r.MipLevel), h = side(Height, r.MipLevel);
		return r.X + r.Width <= w && r.Y + r.Height <= h && r.Z + r.Depth <= side(Depth, r.MipLevel) &&
			(r.Width % Block == 0 || r.X + r.Width == w) && (r.Height % Block == 0 || r.Y + r.Height == h);
	}
	video::STextureRegion any() const
	{
		video::STextureRegion r = whole(transferRandom(Mips), transferRandom(Slices));
		const u32 w = r.Width, h = r.Height, d = r.Depth;
		r.X = transferRandom(blocks(w)) * Block;
		r.Y = transferRandom(blocks(h)) * Block;
		r.Z = transferRandom(d);
		r.Width = core::min_((1 + transferRandom(blocks(w - r.X))) * Block, w - r.X);
		r.Height = core::min_((1 + transferRandom(blocks(h - r.Y))) * Block, h - r.Y);
		r.Depth = 1 + transferRandom(d - r.Z);
		return r;
	}

	bool update(video::IVideoDriver* on, const video::STextureRegion& r)
	{
		std::vector<u8> tight(size(r));
		for (u8& b : tight)
			b = (u8)(1 + transferRandom(250));
		move(r, tight.data(), true);
		if (transferRandom(2))
			return on->updateTextureRegion(Texture, r, tight.data());
		// The same texels with room between the rows and the slices.
		const u32 rowPitch = rowBytes(r) + 12, rows = blocks(r.Height), slicePitch = rowPitch * (rows + 1);
		std::vector<u8> loose(size_t(slicePitch) * r.Depth, 0xEE);
		for (u32 z = 0; z < r.Depth; ++z)
			for (u32 y = 0; y < rows; ++y)
				memcpy(&loose[z * slicePitch + y * rowPitch], &tight[(z * rows + y) * rowBytes(r)], rowBytes(r));
		return on->updateTextureRegion(Texture, r, loose.data(), rowPitch, slicePitch);
	}
	bool copy(video::IVideoDriver* on, const video::STextureRegion& to, STransferTexture& from, const video::STextureRegion& r)
	{
		std::vector<u8> tight(from.size(r));
		from.move(r, tight.data(), false);
		move(to, tight.data(), true);
		return on->copyTextureRegion(Texture, to, from.Texture, r);
	}
	//! Bytes that differ from the model, over all levels and slices; -1 when a readback failed.
	long differences(video::IVideoDriver* d, bool byLock)
	{
		long wrong = 0;
		for (u32 slice = 0; slice < Slices; ++slice)
			for (u32 mip = 0; mip < Mips; ++mip)
			{
				const video::STextureRegion r = whole(mip, slice);
				std::vector<u8> want(size(r)), got(size(r));
				move(r, want.data(), false);
				if (byLock)
				{
					for (u32 z = 0; z < (Depth > 1 ? r.Depth : 1); ++z)
					{
						const u8* p = static_cast<const u8*>(Texture->lock(video::ETLM_READ_ONLY, mip, Depth > 1 ? z : slice));
						if (!p)
							return -1;
						for (u32 y = 0; y < blocks(r.Height); ++y)
							memcpy(&got[(z * blocks(r.Height) + y) * rowBytes(r)], p + y * Texture->getPitch(), rowBytes(r));
						Texture->unlock();
					}
				}
				else if (!d->beginTextureReadback(Texture, r, mip % 4) || !d->tryReadTexture(Texture, mip % 4, got.data(), (u32)got.size(), true))
					return -1;
				for (size_t i = 0; i < got.size(); ++i)
					wrong += got[i] != want[i];
			}
		return wrong;
	}
};

//! A .dds file of BC1 blocks with `mips` levels.
static video::ITexture* transferBlocks(IrrlichtDevice* device, const char* name, u32 width, u32 height, u32 mips)
{
	std::vector<u32> dds(32);
	dds[0] = 0x20534444;
	dds[1] = 124;
	dds[2] = 0xA1007;
	dds[3] = height;
	dds[4] = width;
	dds[5] = ((width + 3) / 4) * ((height + 3) / 4) * 8;
	dds[7] = mips;
	dds[19] = 32;
	dds[20] = 4;
	dds[21] = 0x31545844; // "DXT1"
	dds[27] = 0x401008;
	for (u32 mip = 0; mip < mips; ++mip)
		dds.resize(dds.size() + (core::max_(width >> mip, 1u) + 3) / 4 * ((core::max_(height >> mip, 1u) + 3) / 4) * 2, 0x84108410);
	io::IReadFile* file = device->getFileSystem()->createMemoryReadFile(dds.data(), (s32)dds.size() * 4, name);
	video::ITexture* texture = device->getVideoDriver()->getTexture(file);
	file->drop();
	return texture;
}

struct STransferTest
{
	IrrlichtDevice* Device;
	video::IVideoDriver* D;
	video::IVideoDriver* On; // D, or a deferred context
	video::IDeferredContext* Control;
	const char* Prefix;

	void expect(bool ok, const char* what, long got = 0, long want = 0)
	{
		char text[200];
		sprintf_s(text, "%s%s", Prefix, what);
		check(ok, text, got, want);
	}
	void value(long got, long want, const char* what) { expect(close(got, want), what, got, want); }

	template<class T, class U> void frame(const T& record, const U& after)
	{
		Device->run();
		D->beginScene(true, true, video::SColor(255, 0, 0, 0));
		if (Control)
			Control->beginRecording();
		record();
		if (Control)
			D->executeDeferredContext(Control);
		after();
		D->endScene();
		if (Control)
			Control->waitForCompletion();
	}
	template<class T> void frame(const T& record) { frame(record, [] {}); }

	//! The green byte of one texel of an ECF_A8R8G8B8 texture, waiting for it.
	long at(video::ITexture* t, u32 x, u32 y, u32 mip = 0, u32 slice = 0)
	{
		u8 texel[4] = {};
		if (!D->beginTextureReadback(t, video::STextureRegion(x, y, 1, 1, mip, slice), 3) || !D->tryReadTexture(t, 3, texel, 4, true))
			return -1;
		return texel[1];
	}
	bool paint(video::IVideoDriver* on, video::ITexture* t, u32 grey, const video::STextureRegion& r, u32 texels)
	{
		std::vector<u32> data(texels, 0xFF000000 | grey * 0x10101);
		return on->updateTextureRegion(t, r, data.data());
	}
};

//! Random boxes in all levels and slices of every kind of texture, outside a scene and inside of one.
static void transferContent(STransferTest& t, std::vector<STransferTexture>& textures)
{
	for (STransferTexture& texture : textures)
	{
		bool done = true;
		auto work = [&]
		{
			for (u32 slice = 0; slice < texture.Slices; ++slice)
				for (u32 mip = 0; mip < texture.Mips; ++mip)
					done &= texture.update(t.On, texture.whole(mip, slice));
			for (u32 i = 0; i < 24; ++i)
			{
				done &= texture.update(t.On, texture.any());
				// From a texture of the same format, itself more often than not.
				STransferTexture* from = &textures[transferRandom((u32)textures.size())];
				if (from->Kind != texture.Kind || from->Levels[0].empty())
					from = &texture;
				for (u32 attempt = 0; attempt < 40; ++attempt)
				{
					const video::STextureRegion source = from->any();
					video::STextureRegion to = texture.any();
					to.Width = source.Width;
					to.Height = source.Height;
					to.Depth = source.Depth;
					if (!texture.fits(to))
						continue;
					done &= texture.copy(t.On, to, *from, source);
					break;
				}
			}
		};
		char what[120];
		if (!t.Control)
		{
			work();
			const long wrong = texture.differences(t.D, false);
			sprintf_s(what, "%s: outside a scene", texture.Name);
			t.expect(done && !wrong, what, wrong, 0);
		}
		long wrong = 0;
		t.frame(work, [&] { wrong = texture.differences(t.D, false); });
		sprintf_s(what, "%s: read inside the scene", texture.Name);
		t.expect(done && !wrong, what, wrong, 0);
		wrong = texture.differences(t.D, true);
		sprintf_s(what, "%s: read with lock()", texture.Name);
		t.expect(!wrong, what, wrong, 0);
	}
}

//! Between draws, on textures that are bound and on the render target itself.
static void transferOrder(STransferTest& t, s32 flatMat, s32 texturedMat, video::ITexture* target, video::ITexture* other,
	video::ITexture* sampled, Mesh** meshes)
{
	using namespace video;
	const SColor clear(255, 0, 0, 0);
	u32 used = 0;
	auto draw = [&](const SMaterial& m, u32 grey, f32 x0, f32 x1)
	{
		Mesh* mesh = meshes[used++];
		S3DVertex* v = static_cast<S3DVertex*>(mesh->getVertexBuffer(0)->getVertices());
		const f32 x[4] = { x0, x0, x1, x1 };
		for (u32 i = 0; i < 4; ++i)
		{
			v[i].Pos.X = x[i];
			v[i].Color = SColor(255, grey, grey, grey);
		}
		mesh->setDirty();
		t.On->setMaterial(m);
		t.On->drawMeshBuffer(mesh);
	};
	SMaterial textured = flat(texturedMat);
	textured.setTexture(0, sampled);
	const SMaterial plain = flat(flatMat);

	t.frame([&]
	{
		t.On->setRenderTarget(target, true, true, clear);
		t.paint(t.On, sampled, 50, STextureRegion(), 32 * 32);
		draw(textured, 255, -1, 0);
		t.paint(t.On, sampled, 200, STextureRegion(), 32 * 32);
		draw(textured, 255, 0, 1);
		t.paint(t.On, sampled, 90, STextureRegion(), 32 * 32);
	});
	t.value(t.at(target, 5, 5), 50, "a draw samples what was uploaded before it");
	t.value(t.at(target, 26, 5), 200, "and the next one what was uploaded in between");
	t.value(t.at(sampled, 5, 5), 90, "an upload after both");

	used = 0;
	t.frame([&]
	{
		t.On->setRenderTarget(target, true, true, clear);
		draw(plain, 100, -1, 1);
		t.paint(t.On, target, 250, STextureRegion(2, 2, 8, 8), 64); // into the bound target
		t.On->copyTextureRegion(other, STextureRegion(0, 0, 0, 0), target, STextureRegion());
		draw(plain, 40, 0, 1);
		t.On->copyTextureRegion(target, STextureRegion(20, 20, 0, 0), other, STextureRegion(2, 2, 4, 4));
	});
	t.value(t.at(target, 5, 5), 250, "an upload into the bound render target");
	t.value(t.at(target, 13, 13), 100, "not beside the box");
	t.value(t.at(target, 26, 5), 40, "a draw after it");
	t.value(t.at(target, 21, 21), 250, "a copy after that draw");
	t.value(t.at(other, 26, 5), 100, "a copy of the target between two draws");
	t.value(t.at(other, 5, 5), 250, "with the upload in it");

	// Later boxes win over earlier ones.
	t.frame([&]
	{
		for (u32 i = 0; i < 8; ++i)
			t.paint(t.On, sampled, 20 + 20 * i, STextureRegion(i, i, 0, 0), 32 * 32);
	});
	for (u32 i = 0; i < 8; ++i)
		if (!close(t.at(sampled, i, i), 20 + 20 * i))
			t.value(t.at(sampled, i, i), 20 + 20 * i, "boxes on top of each other");
	t.value(t.at(sampled, 31, 31), 160, "boxes on top of each other: the last one");

	// Four readbacks between the draws of one frame.
	used = 0;
	bool begun = true;
	u8 texel[4][4] = {};
	t.frame([&]
	{
		t.On->setRenderTarget(target, true, true, clear);
		for (u32 i = 0; i < 4; ++i)
		{
			draw(plain, 40 + 50 * i, -1, 1);
			begun &= t.On->beginTextureReadback(target, STextureRegion(7 + i, 9, 1, 1), i);
		}
		if (t.Control)
			t.expect(!t.D->tryReadTexture(target, 0, texel[0], 4, true), "nothing to read before the recording is executed");
	});
	t.expect(begun, "readbacks begun");
	for (u32 i = 0; i < 4; ++i)
	{
		u32 frames = 0;
		while (frames < 8 && !t.D->tryReadTexture(target, i, texel[i], 4))
		{
			++frames;
			t.Device->run();
			t.D->beginScene(true, true, clear);
			t.D->endScene();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		t.expect(frames < 8, "a readback arrives without waiting for it", frames, 8);
		t.value(texel[i][1], 40 + 50 * i, "it has the picture of its place in the frame");
	}
	texel[0][1] = 0;
	t.expect(t.D->tryReadTexture(target, 0, texel[0], 4) && close(texel[0][1], 40), "a slot can be read twice", texel[0][1], 40);

	if (t.Control)
	{
		// A recording that is thrown away.
		t.Control->beginRecording();
		t.On->setRenderTarget(target, true, true, clear);
		t.On->beginTextureReadback(target, STextureRegion(0, 0, 1, 1), 0);
		t.expect(!t.On->tryReadTexture(target, 1, texel[1], 4), "a deferred context does not fetch readbacks");
		if (t.D->getDriverType() != EDT_DIRECT3D11) // which can only execute
		{
			t.Control->beginRecording();
			t.D->executeDeferredContext(t.Control);
			t.Control->waitForCompletion();
			t.expect(!t.D->tryReadTexture(target, 0, texel[0], 4, true), "the readback of a recording thrown away never arrives");
		}
		else
			t.D->executeDeferredContext(t.Control);
	}
}

static void transferRefusals(STransferTest& t, const std::vector<STransferTexture>& textures, video::ITexture* blocks, video::ITexture* volume)
{
	using namespace video;
	const u32 big = 0xFFFFFFF8;
	std::vector<u8> data(64 * 64 * 16, 0);
	ITexture* const plain = textures[0].Texture;
	STextureRegion deep(0, 0, 4, 4), under(0, 0, 4, 4), slice(0, 0, 4, 4, 0, 1);
	deep.Z = 6;
	deep.Depth = 4;
	under.Z = 8;
	ITexture* const depth = t.D->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "transferDepth", ECF_D32);
	ITexture* const samples = t.D->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "transferSamples", ECF_A8R8G8B8, 4, 0, 1);
	const struct { ITexture* Texture; STextureRegion Region; const char* What; } refused[] =
	{
		{ plain, STextureRegion(30, 0, 4, 4), "over the right edge" },
		{ plain, STextureRegion(0, 30, 4, 4), "over the lower edge" },
		{ plain, STextureRegion(32, 0, 0, 4), "beside the texture" },
		{ plain, STextureRegion(8, 0, big, 4), "a width that wraps around" },
		{ plain, STextureRegion(big, 0, 16, 4), "a position that wraps around" },
		{ plain, STextureRegion(0, 0, 20, 4, 1), "too wide for its mip level" },
		{ plain, STextureRegion(0, 0, 1, 1, 6), "a mip level that does not exist" },
		{ plain, slice, "a slice that does not exist" },
		{ plain, under, "a depth slice of a flat texture" },
		{ volume, deep, "behind the last slice of a volume" },
		{ volume, slice, "an array slice of a volume" },
		{ blocks, STextureRegion(2, 0, 4, 4), "a box that starts inside a block" },
		{ blocks, STextureRegion(0, 0, 3, 4), "a box that ends inside a block" },
		{ depth, STextureRegion(), "a depth texture" },
		{ samples, STextureRegion(), "a multisampled texture" },
		{ 0, STextureRegion(), "no texture" },
	};
	for (const auto& r : refused)
	{
		const bool any = t.On->updateTextureRegion(r.Texture, r.Region, data.data()) || t.On->beginTextureReadback(r.Texture, r.Region, 0) ||
			t.On->copyTextureRegion(plain, STextureRegion(), r.Texture, r.Region);
		t.expect(!any, r.What);
	}
	t.expect(!t.On->updateTextureRegion(plain, STextureRegion(), 0), "no data");
	t.expect(!t.On->beginTextureReadback(plain, STextureRegion(), IVideoDriver::EMCS_MAX_READBACK_SLOTS), "a slot that does not exist");
	t.expect(!t.On->copyTextureRegion(plain, STextureRegion(20, 0, 0, 0), plain, STextureRegion(0, 0, 16, 16)), "a copy over the edge of the target");
	t.expect(!t.On->copyTextureRegion(plain, STextureRegion(), blocks, STextureRegion(0, 0, 4, 4)), "a copy between two formats");
	t.D->removeTexture(depth);
	t.D->removeTexture(samples);
}

//! Slices through lock(), and readbacks at the end of a texture's life.
static void transferLocks(STransferTest& t)
{
	using namespace video;
	core::array<IImage*> images;
	for (u32 i = 0; i < 2; ++i)
	{
		images.push_back(t.D->createImage(ECF_A8R8G8B8, core::dimension2d<u32>(16, 16)));
		images[i]->fill(SColor(255, 60 + 60 * i, 60 + 60 * i, 60 + 60 * i));
	}
	ITexture* const slices = t.D->addTextureArray(images, ETT_2D_ARRAY, "transferSlices");
	for (u32 i = 0; i < 2; ++i)
		images[i]->drop();
	const u8* p = static_cast<const u8*>(slices->lock(ETLM_READ_ONLY, 0, 1));
	t.value(p ? p[slices->getPitch() * 3 + 13] : -1, 120, "lock() reads slice 1");
	slices->unlock();
	if (u8* w = static_cast<u8*>(slices->lock(ETLM_READ_WRITE, 0, 1)))
		for (u32 y = 0; y < 8; ++y)
			memset(w + y * slices->getPitch(), 200, 16 * 4);
	slices->unlock();
	t.value(t.at(slices, 3, 3, 0, 1), 200, "lock() writes slice 1");
	t.value(t.at(slices, 3, 12, 0, 1), 120, "and keeps what was not written");
	t.value(t.at(slices, 3, 3, 0, 0), 60, "slice 0 is as it was");
	p = static_cast<const u8*>(slices->lock(ETLM_READ_ONLY, 1)); // one level, so this is slice 1 as before
	t.value(p ? p[1] : -1, 200, "a level past the last one goes on in the next slice");
	slices->unlock();
	t.expect(!slices->lock(ETLM_READ_ONLY, 0, 2), "no slice 2");
	slices->unlock();
	t.expect(!slices->lock(ETLM_READ_ONLY, 2), "no level 2");
	slices->unlock();

	// Gone while its readbacks are on their way, in an open scene and before one.
	for (u32 i = 0; i < 6; ++i)
	{
		ITexture* const gone = t.D->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "transferGone", ECF_A8R8G8B8);
		if (i % 2)
			t.expect(t.D->beginTextureReadback(gone, STextureRegion(), 0), "a readback of a texture about to go");
		t.frame([&]
		{
			t.On->beginTextureReadback(gone, STextureRegion(), 1);
			if (!t.Control)
				t.D->removeTexture(gone);
		});
		if (t.Control)
			t.D->removeTexture(gone);
	}
	// A slot that needs more room while its last copy is under way.
	ITexture* const grows = t.D->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "transferGrows", ECF_A8R8G8B8);
	t.paint(t.D, grows, 70, STextureRegion(), 256 * 256);
	std::vector<u32> all(256 * 256);
	t.frame([&]
	{
		for (u32 size = 1; size <= 256; size *= 4)
			t.On->beginTextureReadback(grows, STextureRegion(0, 0, size, size), 2);
	});
	t.expect(!t.D->tryReadTexture(grows, 2, all.data(), 256 * 256 * 4 - 1, true), "a destination that is too small");
	t.expect(t.D->tryReadTexture(grows, 2, all.data(), 256 * 256 * 4, true) && (all[256 * 256 - 1] & 0xFF) == 70, "a slot reused in the same frame",
		all[256 * 256 - 1] & 0xFF, 70);
	t.D->removeTexture(grows);
	t.D->removeTexture(slices);
}

//! Tile by tile into an atlas, as many as a frame would bring.
static void transferAtlas(STransferTest& t)
{
	using namespace video;
	const u32 tiles = 256, tile = 64, across = 16;
	ITexture* const atlas = t.D->addTexture(core::dimension2d<u32>(tile * across, tile * across), "transferAtlas", ECF_A8R8G8B8);
	std::vector<u32> texels(tile * tile);
	// The first frames write to upload memory that is new, which is far slower than writing to it again.
	const u32 rounds = 12;
	f64 first = 0, later = 0;
	for (u32 round = 0; round < rounds; ++round)
		t.frame([&]
		{
			for (u32 i = 0; i < tiles; ++i)
			{
				std::fill(texels.begin(), texels.end(), 0xFF000000 | ((i + round) % 200) * 0x10101);
				const auto start = std::chrono::steady_clock::now();
				t.On->updateTextureRegion(atlas, STextureRegion(i % across * tile, i / across * tile, tile, tile), texels.data());
				(round < rounds / 2 ? first : later) += std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - start).count();
			}
		});
	u32 wrong = 0;
	for (u32 i = 0; i < tiles; i += 7)
		wrong += !close(t.at(atlas, i % across * tile + i % tile, i / across * tile + 5), (i + rounds - 1) % 200);
	t.expect(!wrong, "tiles of an atlas", wrong, 0);
	printf("INFO: %s%.1f us for a tile of 64x64 in the first frames, %.1f us later\n", t.Prefix, first / (rounds / 2 * tiles), later / (rounds / 2 * tiles));
	t.D->removeTexture(atlas);
}

static void transferChecks(video::E_DRIVER_TYPE type, bool multithreaded)
{
	using namespace video;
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
	IVideoDriver* d = device->getVideoDriver();
	IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	check(d->queryFeature(EVDF_TEXTURE_REGIONS), "EVDF_TEXTURE_REGIONS");

	const core::dimension2d<u32> size(32, 32);
	auto image = [&](u32 width, u32 height)
	{
		IImage* i = d->createImage(ECF_A8R8G8B8, core::dimension2d<u32>(width, height));
		i->fill(SColor(255, 30, 30, 30));
		return i;
	};
	d->setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, true);
	IImage* flatImage = image(32, 32);
	ITexture* mipped = d->addTexture("transferMips", flatImage);
	flatImage->drop();
	d->setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, false);
	core::array<IImage*> images;
	for (u32 i = 0; i < 5; ++i)
		images.push_back(image(20, 12));
	ITexture* arrayTexture = d->addTextureArray(images, ETT_2D_ARRAY, "transferArray");
	ITexture* slicedVolume = d->addTextureArray(images, ETT_3D, "transferSlicedVolume");
	for (u32 i = 0; i < 5; ++i)
		images[i]->drop();
	ITexture* const volume = d->addUAVTexture3D(core::vector3d<u32>(16, 12, 8), "transferVolume", ECF_A8R8G8B8, 3);

	// The plain ones hold BGRA, render targets and UAV textures RGBA.
	std::vector<STransferTexture> textures = {
		{ "2D with mips", mipped, 32, 32, 1, 6, 1, 1, 4, 'b' },
		{ "2D array", arrayTexture, 20, 12, 1, 1, 5, 1, 4, 'b' },
		{ "volume of slices", slicedVolume, 20, 12, 5, 1, 1, 1, 4, 'b' },
		{ "volume with mips, UAV", volume, 16, 12, 8, 3, 1, 1, 4, 'r' },
		{ "UAV texture", d->addUAVTexture(size, "transferUav", ECF_A8R8G8B8), 32, 32, 1, 1, 1, 1, 4, 'r' },
		{ "render target", d->addRenderTargetTexture(size, "transferTarget", ECF_A8R8G8B8), 32, 32, 1, 1, 1, 1, 4, 'r' },
		{ "render target array with mips", d->addRenderTargetTexture(size, "transferTargets", ECF_A8R8G8B8, 1, 0, 3, ETT_2D_ARRAY, 0), 32, 32, 1, 6, 3, 1, 4, 'r' },
		{ "cube", d->addRenderTargetTexture(size, "transferCube", ECF_A8R8G8B8, 1, 0, 6, ETT_CUBE, 0), 32, 32, 1, 6, 6, 1, 4, 'r' },
		{ "cube array", d->addRenderTargetTexture(size, "transferCubes", ECF_A8R8G8B8, 1, 0, 12, ETT_CUBE_ARRAY, 1), 32, 32, 1, 1, 12, 1, 4, 'r' },
		{ "one float", d->addRenderTargetTexture(size, "transferId", ECF_R32F), 32, 32, 1, 1, 1, 1, 4, 'f' },
		{ "four halves", d->addRenderTargetTexture(size, "transferHalf", ECF_A16B16G16R16F), 32, 32, 1, 1, 1, 1, 8, 'h' },
		{ "four floats", d->addRenderTargetTexture(size, "transferFloat", ECF_A32B32G32R32F), 32, 32, 1, 1, 1, 1, 16, '4' },
		{ "one byte", d->addRenderTargetTexture(core::dimension2d<u32>(33, 7), "transferByte", ECF_R8), 33, 7, 1, 1, 1, 1, 1, '1' },
		{ "BC1 with mips", transferBlocks(device, "transferBlocks.dds", 32, 32, 6), 32, 32, 1, 6, 1, 4, 8, 'c' },
		{ "BC1 of 12x20 with mips", transferBlocks(device, "transferOdd.dds", 12, 20, 5), 12, 20, 1, 5, 1, 4, 8, 'c' },
		{ "2 MB", d->addTexture(core::dimension2d<u32>(1024, 512), "transferLarge", ECF_A8R8G8B8), 1024, 512, 1, 1, 1, 1, 4, 'b' },
	};
	// Every other format, as a texture and as a render target.
	static const struct { ECOLOR_FORMAT Format; const char* Name; } formats[] =
	{
		{ ECF_R8_UINT, "R8_UINT" }, { ECF_R8G8_UINT, "R8G8_UINT" }, { ECF_R8G8B8A8_UINT, "R8G8B8A8_UINT" }, { ECF_R16_UINT, "R16_UINT" },
		{ ECF_R16G16_UINT, "R16G16_UINT" }, { ECF_R16G16B16A16_UINT, "R16G16B16A16_UINT" }, { ECF_R32_UINT, "R32_UINT" },
		{ ECF_R32G32_UINT, "R32G32_UINT" }, { ECF_R32G32B32A32_UINT, "R32G32B32A32_UINT" }, { ECF_R8_SINT, "R8_SINT" },
		{ ECF_R8G8_SINT, "R8G8_SINT" }, { ECF_R8G8B8A8_SINT, "R8G8B8A8_SINT" }, { ECF_R16_SINT, "R16_SINT" }, { ECF_R16G16_SINT, "R16G16_SINT" },
		{ ECF_R16G16B16A16_SINT, "R16G16B16A16_SINT" }, { ECF_R32_SINT, "R32_SINT" }, { ECF_R32G32_SINT, "R32G32_SINT" },
		{ ECF_R32G32B32A32_SINT, "R32G32B32A32_SINT" }, { ECF_R10G10B10A2, "R10G10B10A2" }, { ECF_R11G11B10F, "R11G11B10F" },
		{ ECF_R9G9B9E5, "R9G9B9E5" }, { ECF_R16G16B16A16, "R16G16B16A16" }, { ECF_R16G16B16A16S, "R16G16B16A16S" },
		{ ECF_A8R8G8B8_SRGB, "A8R8G8B8_SRGB" }, { ECF_R5G6B5, "R5G6B5" }, { ECF_A1R5G5B5, "A1R5G5B5" },
	};
	const u32 formatCount = sizeof(formats) / sizeof(formats[0]);
	static char names[formatCount][2][48];
	for (u32 i = 0; i < formatCount; ++i)
		for (u32 asTarget = 0; asTarget < 2; ++asTarget)
		{
			char* const name = names[i][asTarget];
			sprintf_s(name, sizeof(names[0][0]), "%s%s", formats[i].Name, asTarget ? ", render target" : "");
			if (!d->queryTextureFormat(formats[i].Format, asTarget ? EFU_RENDER_TARGET : EFU_SAMPLE))
			{
				printf("SKIPPED: %s, not on this device\n", name);
				continue;
			}
			const bool ordered = asTarget && formats[i].Format == ECF_A8R8G8B8_SRGB; // RGBA against BGRA
			textures.push_back({ name, asTarget ? d->addRenderTargetTexture(size, name, formats[i].Format) : d->addTexture(size, name, formats[i].Format),
				32, 32, 1, 1, 1, 1, IImage::getBitsPerPixelFromFormat(formats[i].Format) / 8, char(-1 - (int)(ordered ? formatCount : i)) });
		}
	for (size_t i = 0; i < textures.size(); ++i)
		if (!textures[i].Texture)
		{
			check(false, textures[i].Name);
			textures.erase(textures.begin() + i--);
		}
	auto named = [&](const char* name) -> ITexture*
	{
		for (STransferTexture& texture : textures)
			if (!strcmp(texture.Name, name))
				return texture.Texture;
		return 0;
	};

	auto material = [&](const char* source)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", EVST_VS_4_0, source, "psMain", EPST_PS_4_0,
			(const c8*)0, "gsMain", EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, EMT_SOLID, 0, 0, EGSL_DEFAULT);
	};
	const s32 flatMat = material(kFlat), texturedMat = material(kTextured);
	ITexture* const target = d->addRenderTargetTexture(size, "transferPicture", ECF_A8R8G8B8);
	ITexture* const other = d->addRenderTargetTexture(size, "transferCopy", ECF_A8R8G8B8);
	ITexture* const sampled = d->addTexture(size, "transferSampled", ECF_A8R8G8B8);
	Mesh* meshes[4];
	for (Mesh*& mesh : meshes)
	{
		mesh = new Mesh(d->getVertexDescriptor(0));
		fill(mesh, 255);
	}

	STransferTest test = { device, d, d, 0, "" };
	auto all = [&]
	{
		gTransferSeed = 1;
		transferContent(test, textures);
		transferOrder(test, flatMat, texturedMat, target, other, sampled, meshes);
		transferLocks(test);
		transferAtlas(test);
		if (test.Control)
			test.Control->beginRecording();
		device->getLogger()->setLogLevel(ELL_NONE); // every refusal logs
		transferRefusals(test, textures, named("BC1 with mips"), volume);
		device->getLogger()->setLogLevel(ELL_WARNING);
		if (test.Control)
			d->executeDeferredContext(test.Control);
	};
	all();
	if (IVideoDriver* context = d->createDeferredContext())
	{
		test.On = context;
		test.Control = context->getDeferredContextControl();
		test.Prefix = "deferred: ";
		all();
		context->drop();
	}
	else
		check(type == EDT_DIRECT3D11 && !multithreaded, "a deferred context");

	for (Mesh* mesh : meshes)
		mesh->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
