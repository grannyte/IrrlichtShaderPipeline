# API plan for the features the engine does not expose

Proposal of 2026-12-22. Phases 0 and 1 are implemented. So are section 3, the draws of section 4 (`SDrawRange`,
`SIndirectDraw`, step rates, primitives and stream output) and its buffers (`bindGraphicsBuffer()` and
`setElementFormat()`), the texture views and multisampled textures of section 5, shader model 6 on Vulkan, sample
positions, mesh shaders, bindless textures and buffers, ray queries, ray tracing pipelines, and all of section 6. The
rest is not. It says how the public headers would grow to cover the gaps listed in `unexposed-features.md`. The
conventions of `d3d11-feature-api.md` stay in force; the signatures below are drafts to be settled when each phase
starts.

Pixel-stage UAVs, predication, timers by id, pipeline statistics and tiled resources were ported to the
three drivers separately and are not planned here.

## 1. Design

**State goes to one of four places.**

| Kind | Where | Examples |
|---|---|---|
| Pipeline state of a draw | `SMaterial`, `SMaterialLayer` | stencil, depth bias, shading rate |
| What a pass renders to | new `SRenderPassDesc` | mips, slices, read-only depth, views |
| What a draw covers | new `SDrawRange`, `SIndirectDraw` | first index, base vertex, draw count |
| Resources that outlive a draw | slots on the driver | buffers, acceleration structures |

**Structs instead of long parameter lists.** Each new entry point takes a struct with defaults. Read-only
depth, layered rendering, multiview, rate images and passes without a target then become fields of one
struct instead of five virtuals.

**Upstream names.** Irrlicht trunk (r6955, December 2026) has no D3D11, D3D12 or Vulkan driver, but it already
has a few of these features for D3D9 and OpenGL. Where it does, this plan uses its names, so a later merge
has less to reconcile:
- `SMaterial::PolygonOffsetDepthBias` and `PolygonOffsetSlopeScale`, under the existing `EVDF_POLYGON_OFFSET`
  and `EMF_POLYGON_OFFSET`
- `SMaterialLayer::TextureWrapW`
- `queryTextureFormat()`, here with an added usage argument
- `EVDF_DEPTH_CLAMP`, only a capability there
- `ITexture::lock()` with a `layer` argument, for the slice of an array
- `addRenderTargetTexture()` with `multiSamples`, and `ITexture::getNumMultiSamples()`

Trunk also has an `IRenderTarget` object that picks one cube face per color texture. It has no mip, array
slice, read-only depth or multiview, so section 3 still adds a pass description.

**Unchanged rules**
- New virtuals go last in `IVideoDriver`, with a default body, so the older drivers compile untouched.
- Each capability has an `EVDF_*` value. A call on a driver without it logs once and does nothing.
- Defaults reproduce today's picture.
- D3D register numbers are the slot numbers on every driver.
- The software command recorder copies the struct and replays the call. A native deferred context
  implements the call, or refuses it with one log line.

**Rebuilds.** Any new field in `SMaterial` changes its size, so every application has to be rebuilt. All
the material and layer fields below therefore land in one header change, in phase 1. Until a driver honors a
field, its capability stays absent.

## 2. Material state

```cpp
enum E_STENCIL_OP { ESO_KEEP = 0, ESO_ZERO, ESO_REPLACE, ESO_INCR_SAT, ESO_DECR_SAT,
	ESO_INVERT, ESO_INCR, ESO_DECR };

struct SStencilFace
{
	u8 Func = ECFN_ALWAYS;		// E_COMPARISON_FUNC
	u8 FailOp = ESO_KEEP;
	u8 DepthFailOp = ESO_KEEP;
	u8 PassOp = ESO_KEEP;
};

struct SStencilState
{
	bool Enable = false;
	u8 Ref = 0;			// dynamic state, not part of a pipeline key
	u8 ReadMask = 0xff;
	u8 WriteMask = 0xff;
	SStencilFace Front, Back;
};

// SMaterial
SStencilState Stencil;
SColorf BlendConstant;			// dynamic state, for EBF_CONSTANT
void setTargetBlend(u32 target, E_BLEND_OPERATION operation, f32 factor);	// 0: BlendOperation, BlendFactor
void setTargetColorMask(u32 target, u32 mask);	// on top of ColorMask
f32 PolygonOffsetDepthBias = 0.f;	// upstream names; both 0: PolygonOffsetFactor decides
f32 PolygonOffsetSlopeScale = 0.f;
f32 PolygonOffsetClamp = 0.f;
bool DepthClamp = false;
f32 DepthBoundsMin = 0.f, DepthBoundsMax = 1.f;	// 0..1 = off, of the depth in the buffer (reversed)
u8 ShadingRate = ESR_1X1;		// E_SHADING_RATE

// SMaterialLayer
u8 TextureWrapW:4;			// upstream name; ETC_REPEAT, as today
f32 MaxLod;				// no limit, as today
```

- `BlendOperation` and the packed `BlendFactor` stay the one way to describe blending. `E_BLEND_FACTOR` gains
  `EBF_CONSTANT` and `EBF_ONE_MINUS_CONSTANT`, and the packed value an operation for the alpha channel. Both go
  into its 8 free upper bits, so values packed before mean the same.
- Blending per render target belongs to the material: two materials can draw into the same targets and blend
  differently. A target without a setting follows target 0. The blending of `IRenderTarget`, the same for
  everything drawn into the targets, remains for existing code behind `setPerTargetBlend()`.
- The bias means what it means upstream: positive pushes away from the camera, negative pulls closer. The
  APIs add it to the stored depth, so the driver negates it when depth is reversed. It tells from the
  material's depth test: `ECFN_GREATER` and `ECFN_GREATEREQUAL` are reversed, `ECFN_LESS` and
  `ECFN_LESSEQUAL` are not, anything else follows the engine's default, reversed.
- The depth bounds are dynamic state; whether the test is on belongs to the pipeline. A draw whose minimum is above
  its maximum is skipped, since D3D12 refuses such limits. Without a depth buffer the test passes.
- Of a shading rate the device lacks, the largest allowed one that is neither wider nor taller is used, so a picture
  never gets coarser than asked for. The attribute `ShadingRates` holds a bit per allowed `E_SHADING_RATE`, and
  `ShadingRateTileSize` what a texel of `SRenderPassDesc::ShadingRateImage` covers.
- New override flags start at `0x800000`: `EMF_STENCIL`, `EMF_DEPTH_CLAMP`.
  `EMF_BLEND_OPERATION` and `EMF_BLEND_FACTOR` cover all render targets.
- To extend with the fields: assignment, comparison, attribute reading and writing, and the pipeline and
  sampler keys. The D3D12 key already has stencil fields, used by the shadow volumes.

## 3. Render passes

```cpp
struct SRenderPassTarget
{
	ITexture* Texture = 0;
	u32 MipLevel = 0;
	u32 FirstSlice = 0;		// slice of an array or cube, depth slice of a 3D texture
	u32 SliceCount = 1;		// more than 1: layered rendering; 0: all from FirstSlice
	bool Clear = false;
	SColorf ClearColor;		// integer formats: whole numbers, what a shader would write
	u8 ColorMask = ECP_ALL;
};

struct SRenderPassDesc
{
	core::array<SRenderPassTarget> Color;	// empty: depth only, or no target at all
	SRenderPassTarget DepthStencil;
	bool ClearDepth = false, ClearStencil = false;
	bool ReadOnlyDepth = false;		// the depth texture may be sampled in this pass
	bool ReadOnlyStencil = false;
	u32 ViewMask = 0;			// multiview, bit n = slice n
	ITexture* ShadingRateImage = 0;
	core::dimension2d<u32> Size;		// used only without any target
	u32 SampleCount = 1;			// used only without any target
};

virtual bool setRenderPass(const SRenderPassDesc& desc) { return false; }

struct SViewport { core::rect<s32> Area; f32 MinDepth = 0.f, MaxDepth = 1.f; };
virtual bool setViewPortRanges(const core::array<SViewport>& viewports) { return false; }
virtual bool setScissorRects(const core::array<core::rect<s32> >& rects) { return false; }
```

- The pass ends at the next `setRenderPass()` or `setRenderTarget()`. The existing `setRenderTarget()`
  calls and `setRenderTargetSlice()` keep working, and the drivers route them through the same code.
- Inside a scene only. No `DepthStencil` means no depth: the drivers add none of their own, as `setRenderTarget()`
  does. A depth texture needs at least the slices of the colors.
- Blending belongs to the material (`SMaterial::setTargetBlend()`), also per target. Only a write mask is part of the
  pass too, on top of those of the material (`ColorMask`, `setTargetColorMask()`).
- `ClearColor` is what a shader would write. `setRenderTarget()` still changes red and blue where it always did.
- A material that would write a read-only depth or stencil is not drawn, with a line in the log. Everything else that a
  pass can't have is refused, and the targets stay the ones from before.
- Without a target the sample count is 1, 2, 4 or 8.
- A bit of `ViewMask` counts from `FirstSlice`, and `SV_ViewID` is its number. A pass clears and draws to the slices of the
  mask only, so a gap in it keeps what is there: cascades can be drawn at different intervals. The mask replaces
  `SV_RenderTargetArrayIndex`; D3D12 would add the two, Vulkan has only one of them.
- The rate image is an ordinary `ECF_R8_UINT` texture, since both APIs read the same numbers from one. Its rate and the one
  of the material combine to the larger width and height, and all slices of the targets share the image.
- A scissor lasts until the next viewport or target change, which resets it to the viewport as today.
- Rendering to one mip while sampling another needs a texture view (section 5) for the sampled part, and
  state tracking per subresource in D3D12 and Vulkan. This is the largest internal change of the first
  phases.

## 4. Draws and buffers

```cpp
struct SDrawRange
{
	u32 ElementCount = 0;		// indices, or vertices without an index buffer; 0: all
	u32 FirstElement = 0;
	s32 BaseVertex = 0;
	u32 InstanceCount = 0;		// 0: what the per-instance buffers hold from FirstInstance on
	u32 FirstInstance = 0;
};
virtual bool drawMeshBufferRange(const scene::IMeshBuffer* mb, const SDrawRange& range) { return false; }

struct SIndirectDraw
{
	scene::IComputeBuffer* Arguments = 0;
	u32 ArgumentOffset = 0;
	u32 ArgumentStride = 0;		// 0: tightly packed
	u32 MaxDrawCount = 1;
	scene::IComputeBuffer* Count = 0;	// 0: exactly MaxDrawCount draws
	u32 CountOffset = 0;
	scene::IComputeBuffer* InstanceBuffer = 0;	// as drawMeshBufferInstancedIndirect()
	u32 InstanceStride = 0;		// the size the vertex descriptor gives
};
virtual bool drawMeshBufferIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw) { return false; }

//! Buffer read by every graphics stage at t<slot>, until unbindGraphicsBuffers().
virtual bool bindGraphicsBuffer(u32 slot, scene::IComputeBuffer* buffer) { return false; }
virtual void unbindGraphicsBuffers() {}

// IComputeBuffer, non-virtual: format of a Buffer<T> / RWBuffer<T>, set before the first bind
void setElementFormat(video::ECOLOR_FORMAT format);
```

- **Slots.** Buffers and the material's textures share the numbers `t0` to `t15`. The shader's declaration
  decides which one a slot reads: `StructuredBuffer`, `ByteAddressBuffer` and `Buffer` take the bound
  buffer, a texture type takes the material layer. A buffer left bound therefore never hides a texture of
  the next material. The driver reserves no `t#` for itself. A slot without a buffer reads zero, and so does one
  whose buffer is also bound for the pixel stage to write.
- **Same number in two stages.** A `t#` means one resource for all graphics stages, as for textures today.
  A material whose vertex shader declares a buffer at `t0` and whose pixel shader declares a texture at
  `t0` is refused at creation with an error naming the register, on every driver. D3D11 alone could run it.
  The check compares the kind of resource found by shader reflection, not the HLSL name: a texture called
  `heightMap` in one stage and `baseMap` in another is the same resource and stays valid. There are three kinds:
  texture, `Buffer<T>`, and structured or raw buffer. Two types of texture in one slot are accepted, as before.
- **Typed buffers.** Direct3D reads zero when a `Buffer<T>` meets a buffer without an element format, or a
  `StructuredBuffer` one with it. Vulkan reads the data in the format that the shader declares.
- **Limit.** 16 textures and buffers together. Vulkan maps `t#` to bindings 0 to 15 and `u#` to 16 and up,
  so `t16` would be taken for `u0` there. A shader that needs more uses bindless (section 7).
- **Draw identity.** The APIs disagree on whether an instance ID includes `FirstInstance`. The portable
  way is a per-instance vertex stream holding 0, 1, 2 and so on: `FirstInstance` then selects the draw's
  number. It works on the three drivers, and also inside a multi-draw.
  In HLSL the drivers do agree: D3D leaves `StartVertexLocation`, `BaseVertexLocation` and
  `StartInstanceLocation` out of `SV_VertexID` and `SV_InstanceID`. Vulkan's `VertexIndex` and `InstanceIndex`
  include them, so DXC is told to subtract them, which needs `shaderDrawParameters`. `EVDF_DRAW_RANGE` is
  false without it. GLSL shaders see Vulkan's values.
- **Checks.** A range past the end of the indices, the vertices or the per-instance records is refused, and so
  is an argument buffer that is too short. What the indices and the arguments say is not checked.
- **Multi-draw on D3D11** is a loop over `MaxDrawCount`. A count buffer can't be honored, so unused
  draws need an instance count of 0. A draw with a count buffer is refused there.
- **Primitives.** `E_PRIMITIVE_TYPE` gains the four adjacency types and `EPT_PATCHES_1` to `EPT_PATCHES_32`.
  `EPT_CONTROL_POINT` stays a patch of 3.
- **Vertex formats** (done). `E_VERTEX_ATTRIBUTE_TYPE` gains half float, packed 10:10:10:2, normalized 16 bit
  and integer 8 bit. The packed type counts as one element of 4 bytes, the others refuse 3 elements, for which no
  API has a format.
- **Step rate.** `IVertexDescriptor::getInstancesPerRecord()` returns the rate of a per-instance buffer, 1 by default.
- **Stream output.** `setStreamOutputBuffers(core::array<IVertexBuffer*>)`, empty to end, and
  `getStreamOutputResult(result, stream, wait)` with the written and needed counts of the last capture that
  has finished. The output descriptor of the material says which attributes go into which buffer, and
  `IVertexDescriptor::setOutputStream(buffer, stream)` which stream fills a buffer. With more than one stream the
  geometry shader puts out points only, a rule of all three APIs. Deferred contexts capture but don't count.

## 5. Textures

```cpp
struct STextureViewDesc
{
	E_TEXTURE_TYPE Type = ETT_2D;
	ECOLOR_FORMAT Format = ECF_UNKNOWN;	// unknown: that of the texture
	u32 FirstMip = 0, MipCount = 0;		// 0: all the rest
	u32 FirstSlice = 0, SliceCount = 0;
};
//! An ITexture on the same memory. It keeps the texture alive; the caller drops it.
virtual ITexture* createTextureView(ITexture* texture, const STextureViewDesc& desc) { return 0; }

struct STextureRegion
{
	u32 MipLevel = 0, ArraySlice = 0;
	u32 X = 0, Y = 0, Z = 0;
	u32 Width = 0, Height = 0, Depth = 1;	// 0: to the edge of the mip
};
virtual bool updateTextureRegion(ITexture* dst, const STextureRegion& region,
	const void* data, u32 rowPitch = 0, u32 slicePitch = 0) { return false; }	// 0: no gaps
virtual bool copyTextureRegion(ITexture* dst, const STextureRegion& dstRegion,
	ITexture* src, const STextureRegion& srcRegion) { return false; }

// ITexture, upstream's signature. The only lock flag concerns OpenGL render targets.
virtual void* lock(E_TEXTURE_LOCK_MODE mode = ETLM_READ_WRITE, u32 mipmapLevel = 0, u32 layer = 0,
	E_TEXTURE_LOCK_FLAGS lockFlags = ETLF_FLIP_Y_UP_RTT) = 0;

//! Same scheme as beginComputeReadback() / tryReadComputeBuffer(): four slots per texture, rows without gaps.
virtual bool beginTextureReadback(ITexture* src, const STextureRegion& region, u32 slot) { return false; }
virtual bool tryReadTexture(ITexture* src, u32 slot, void* dst, u32 bytes, bool wait = false) { return false; }

enum E_FORMAT_USAGE { EFU_SAMPLE = 1, EFU_FILTER = 2, EFU_RENDER_TARGET = 4, EFU_BLEND = 8,
	EFU_UNORDERED_ACCESS = 16 };
virtual bool queryTextureFormat(ECOLOR_FORMAT format, u32 usage = EFU_SAMPLE) const { return false; }
```

- The region calls, the readbacks and `lock()` with a layer are done. A region is refused, not clipped, when it leaves
  the mip level or cuts through 4x4 blocks. A copy takes its size from the source region, and the format of both textures
  has to be the same one on the GPU. Depth and multisampled textures have no regions.
- One format query (done) replaces a capability flag per format. It is about textures: vertex attributes have their
  own types, which every device supports.
- **Multisampled textures read sample by sample** (done) are a second kind of render target, with the API upstream
  has for OpenGL:

  ```cpp
  virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size, const io::path& name,
  	const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap = false) { return 0; }
  u32 ITexture::getNumMultiSamples() const;	// 0 for every other texture
  ```

  A shader reads it as `Texture2DMS`, no averaged copy exists, and depth formats work too. An unsupported
  sample count returns 0. The existing overloads with `sampleCount` and `sampleQuality` keep giving a target
  that is averaged automatically and read as `Texture2D`. On `IVideoDriver` the new overload takes 4 or 5
  arguments and the existing ones 3 or at least 6, so no existing call changes meaning. `CD3D11Driver`
  declared default arguments that would have made 4 and 5 ambiguous; they are gone. `multiSamples` of 0 and 1 give an
  ordinary target, the only kind that `mipmap` is about. A depth texture with samples was never averaged, so
  `getNumMultiSamples()` counts them for both overloads. A shader that declares one kind for a texture of the other
  reads zero, logged once. An array has one sample on every driver, with a warning.
- New formats (done) go before `ECF_UNKNOWN`, as the last block-compressed ones did: 8, 16 and 32-bit integers
  with 1, 2 and 4 channels, `R11G11B10F`, `R10G10B10A2`, `R9G9B9E5`, 16-bit normalized RGBA, and
  `ECF_A8R8G8B8_SRGB`. Existing textures don't become sRGB on their own.
- Existing formats keep their numeric values, because applications may store them in files. A compile-time
  check in the engine pins them. Only `ECF_UNKNOWN` moves.
- A view (done) is an ordinary `ITexture`, so materials, compute slots and render passes take it unchanged. Its other
  format is the same with or without sRGB: `ECF_A8R8G8B8` and the block-compressed ones that come in both. A `SliceCount`
  of 0 means one slice for `ETT_2D` and six for `ETT_CUBE`. A volume has views of its mips, as `ETT_3D`. Copies, mip
  generation and compute writes want the texture itself, and a texture with samples has no views.

## 6. Queues, presentation and memory

```cpp
enum E_GPU_QUEUE { EGQ_GRAPHICS = 0, EGQ_COMPUTE };

//! Compute calls go to this queue until endQueue(). Draws stay on the graphics queue.
virtual bool beginQueue(E_GPU_QUEUE queue) { return false; }
//! Submits, and returns a ticket for the end of that work. 0: failed.
virtual u64 endQueue() { return 0; }
//! A ticket for everything recorded so far on the graphics queue.
virtual u64 insertFence() { return 0; }
virtual bool isTicketDone(u64 ticket) { return ticket == 0; }
virtual bool waitForTicket(u64 ticket) { return ticket == 0; }

virtual bool setMaxFrameLatency(u32 frames) { return false; }
virtual void waitForNextFrame() {}
virtual bool setHDRMetadata(const SHDRMetadata& metadata) { return false; }

struct SVideoMemoryInfo { u64 Budget = 0, Usage = 0; };
virtual bool getVideoMemoryInfo(SVideoMemoryInfo& out) const { return false; }

struct SSharedTexture { void* Memory; void* Fence; E_DRIVER_TYPE Driver; core::dimension2d<u32> Size; ECOLOR_FORMAT Format; };
virtual ITexture* addSharedTexture(const core::dimension2d<u32>& size, const io::path& name, ECOLOR_FORMAT format,
	SSharedTexture& out) { return 0; }
virtual ITexture* openSharedTexture(const SSharedTexture& shared, const io::path& name) { return 0; }
virtual u64 sendSharedTexture(ITexture* texture, u64 after = 0) { return 0; }
virtual u64 receiveSharedTexture(ITexture* texture, u64 after) { return 0; }

struct STransientTarget { core::dimension2d<u32> Size; ECOLOR_FORMAT Format; io::path Name; u32 SampleCount = 1, ArraySlices = 1, MipLevels = 1; };
struct STransientMemory { u64 Bytes = 0, SeparateBytes = 0; };
virtual bool addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
	STransientMemory* memory = 0) { return false; }
virtual bool startTransientTarget(ITexture* target) { return false; }
```

- **Tickets** (done, `EVDF_FENCES`). A ticket is a number rather than an object, so there is nothing to release.
  Asking about one submits what is still being recorded, or a poll inside a scene would never end.
  Tickets are ordered within a queue, not between the two.
- **Queues** (done, `EVDF_ASYNC_COMPUTE`). On D3D11, or without the hardware queue, `beginQueue()` succeeds and the
  work runs on the main queue in call order. The application has one code path, and the flag tells whether it runs in
  parallel.
- There is no call that makes one queue wait for the other. The drivers know which buffers and textures a job uses and
  add the waits themselves, so the result never depends on the queue; the application decides when it looks at one.
- **Uploads** stay internal to the drivers. On Vulkan the copy into a new texture of 1 MB or more goes through the copy
  queue, where the device has one, if another thread than the rendering one loads it. That thread waits for the copy,
  so no frame has to; when `addTexture()` returns, the texture can be drawn. Measured with uncompressed 4096 x 4096
  textures (64 MB each) loaded beside frames of 5 to 9 ms on a Radeon Pro V620: the median of the longest frame around
  an upload was 18.0 ms against 11.2 ms without one, and with the copy queue 9.5 ms against 8.3 ms. On D3D12 the direct
  queue showed no longer frames (10.7 ms against 14.4 ms), so it has no copy queue. The machine was not quiet, the
  numbers are of one run each.
- `setMaxFrameLatency()` and `waitForNextFrame()` are done (`EVDF_FRAME_LATENCY`). The wait is part of `beginScene()`, so an
  application calls `waitForNextFrame()` only to read its input later. A waitable swapchain has to be created as one, which
  is why the D3D drivers replace theirs on the first limit instead of always having one: without a limit nothing changes.
- `setHDRMetadata()` is done (`EVDF_HDR_METADATA`). It is refused on a SDR swapchain and with values out of range.
- `getVideoMemoryInfo()` is done (`EVDF_VIDEO_MEMORY_INFO`), for the memory of the card only.
- Uploads through CPU-visible video memory were measured and left out. On a Radeon Pro V620 with the whole memory
  visible, medians of a Release build, dynamic vertex buffers and the rings for constants and immediate draws moved there:

  | | D3D12, system memory | D3D12, video memory | Vulkan, system memory | Vulkan, video memory |
  |---|---|---|---|---|
  | 500 meshes of 24 vertices written per frame, CPU | 5.0 ms | 4.9 ms | 4.3 ms | - |
  | 1 mesh of 60000 vertices written per frame, CPU | 0.42 ms | 0.38 ms | 0.33 ms | 69 ms |
  | 20 meshes of 60000 vertices written per frame, CPU | 4.8 ms | 5.3 ms | 5.8 ms | - |
  | 20 meshes of 60000 vertices only drawn, GPU | 0.04 ms | 0.03 ms | 1.6 ms | 0.11 ms |
  | 3000 draws of a small mesh, CPU | 23 ms | 29 ms | 24 ms | 31 ms |

  (-: not finished in the time given.) D3D12 already copies large dynamic buffers to video memory once per version, so the
  GPU gains nothing. On Vulkan it does read them faster, but the driver allocated new memory every few updates of a dynamic
  buffer then, and the first write to new memory is slow: 30 ms for 2 MB in a test outside of the engine, 0.2 ms from the
  second on. That fits the 69 ms above. It reuses the memory of these buffers since, which took the slow frames away in
  system memory too; video memory was not measured again. Reading back what was written is slower there as well, 14 MB/s
  instead of 200.
- Shared textures are done (`EVDF_SHARED_TEXTURES`). Each device draws into a render target of its own, and sending and
  receiving copy between that and the shared memory. The copy is what keeps the rest of the drivers out of it: a
  Direct3D 12 texture that Direct3D 11 can open falls back to the common state after every submission, which the state
  tracking of ordinary textures does not know. It also lets both sides keep their picture. The tickets are values of one
  fence that both devices wait for and signal on the GPU. They belong to that texture: `isTicketDone()` and
  `waitForTicket()` know those of `insertFence()` and `endQueue()` only, and neither kind can stand in for the other.
- **Transient targets** are done (`EVDF_TRANSIENT_TARGETS`). The targets of one `addTransientTargets()` all begin at the
  same byte, so one of them is in use at a time and the set takes as much as its largest. `startTransientTarget()` says
  which one. An application puts the steps of a chain in two sets in turn, as each step reads the one before it.
  - *Why no offsets.* Packing several targets that live at the same time beside a larger one saves a little more, but
    then the call has to be told which ones overlap in time, and that is the frame graph this leaves out. More sets do
    the same.
  - *Why no call for the end.* The start of the next one is the end of the one before. A target whose use goes on over
    frames needs nothing.
  - *D3D11* has tiled resources only, which not every device has for render targets and which need a barrier of their
    own. There the call makes ordinary targets and starting one does nothing, as `beginQueue()` does without its queue:
    one code path, and the flag and `STransientMemory` tell that nothing is saved. A refusal would have meant a second
    path in every application, for the same picture.
  - *D3D12.* Placed resources at the start of a heap for render targets only, which is what heap tier 1 allows, color and
    depth together. Targets that are not in use wait in the state they are drawn to in. A start brings the one before
    back to that state while it still has the memory, then come the aliasing barrier and `DiscardResource()`, which wants
    that state and counts as the clear a placed target needs before a draw. In a deferred context the states are those of
    the recording, as for any texture.
  - *Vulkan.* Images bound to the start of one allocation, of a memory type all of them allow. A start ends the pass that
    is bound, then one barrier covers all earlier writes to the memory and brings the image from `UNDEFINED` to the
    sampled layout. `VK_IMAGE_CREATE_ALIAS_BIT` is for images that read each other's texels, which these never do.
  - *Lifetime.* Every texture holds the memory, and gives it to the retire list with its own handles.
  - *Wrong use.* The immediate driver knows which target of a set started last and logs one line when a pass or a
    material uses another. The order of recordings is only known on the GPU, so sets that a deferred context starts are
    left alone, and so are copies and compute shaders. `disableFeature(EVDF_TRANSIENT_TARGETS)` before the targets are
    made shows the picture without sharing.
  - A chain of 7 targets, 256 x 256 and smaller, with depth, mips, slices and 4 samples: 904 KB instead of 1817 on Vulkan
    (Radeon Pro V620), 4672 KB instead of 5760 on D3D12, where the multisampled one alone takes 4096. Four targets of
    32 MB each raise the video memory in use by 32 MB instead of 129.

## 7. Features of D3D12 and Vulkan

```cpp
// Bindless (done): an index valid until the resource is destroyed. ~0u: unsupported.
virtual u32 getBindlessIndex(ITexture* texture) { return ~0u; }
virtual u32 getBindlessIndex(scene::IComputeBuffer* buffer) { return ~0u; }

// Mesh shaders (done), in IGPUProgrammingServices
struct SShaderStage { const c8* Source = 0; const c8* EntryPoint = "main"; };
struct SMeshShaderDesc
{
	SShaderStage Amplification;	// optional
	SShaderStage Mesh, Pixel;
	IShaderConstantSetCallBack* Callback = 0;
	E_MATERIAL_TYPE BaseMaterial = EMT_SOLID;
	s32 UserData = 0;
};
virtual s32 addMeshShaderMaterial(const SMeshShaderDesc& desc) { return -1; }

// on the driver, with the material of setMaterial()
virtual bool dispatchMesh(const core::vector3d<u32>& groupCount) { return false; }
virtual bool dispatchMeshIndirect(const SIndirectDraw& draw) { return false; }

// Ray tracing (done), inline queries only
struct SRayGeometry { const scene::IMeshBuffer* MeshBuffer = 0; scene::IComputeBuffer* Positions = 0; };
struct SRayInstance
{
	IAccelerationStructure* Mesh = 0;
	core::matrix4 Transform;
	u32 Id = 0;
	u8 Mask = 0xff;
	bool Opaque = true, BackfaceCulling = true;
};
virtual IAccelerationStructure* createMeshAccelerationStructure(
	const core::array<SRayGeometry>& parts, bool allowUpdate = false) { return 0; }
virtual IAccelerationStructure* createSceneAccelerationStructure(u32 maxInstances) { return 0; }
virtual bool updateAccelerationStructure(IAccelerationStructure* mesh, bool rebuild = false) { return false; }
virtual bool buildSceneAccelerationStructure(IAccelerationStructure* scene,
	const SRayInstance* instances, u32 count) { return false; }
virtual bool bindAccelerationStructure(u32 slot, IAccelerationStructure* scene) { return false; }
```

- **Bindless** (done) uses unbounded arrays in reserved register spaces (`Texture2D IrrTextures2D[] : register(t0,
  space100)`). `ResourceDescriptorHeap` would be shorter to write, but it needs shader model 6.6 and, on Vulkan,
  another descriptor extension. `#include "IrrBindless.hlsl"` declares the arrays; the drivers have the file built in.
  - There are arrays for 2D, 2D array, cube and 3D textures, and one of `ByteAddressBuffer`. Depth textures and render
    targets are 2D textures there. Cube arrays, integer formats and textures whose samples are read one by one are
    refused, and so are transient targets, which must be left alone while another one has the memory. A texture view has
    an index of its own.
  - On Vulkan the textures share one descriptor set, with a binding for each kind, and the buffers have another. A set for
    each space would make ten with those of a material, and a device need only allow eight at once.
  - The arrays are in the root signature or pipeline layout of the shaders that read them only.
  - The rule for states: before a draw or dispatch that reads the arrays, the driver makes everything with an index
    readable, except what that draw or dispatch has bound for output, which it must not read by index. Each
    recorder keeps a list of what has an index and is not readable, so this costs nothing per indexed resource. A depth
    texture that a pass has read only is in neither state, and is read through a slot of the material.
  - The driver can not tell what is read, so for the order between the two queues all indexed resources count as
    one. Render targets belong to the graphics queue on Vulkan: while one has an index, such a dispatch runs there.
- **Mesh shaders** (done, `EVDF_MESH_SHADER`). The callback sets the constants of the mesh stage with the calls for the vertex
  shader and those of the amplification stage with the calls for the hull shader, whose places in the pipeline they take.
  The pixel stage has to be there. `SIndirectDraw` works as for `drawMeshBufferIndirect()`, count buffer included, with
  three group counts per record. They need `PreferShaderModel6`. Only their own materials are compiled as shader model 6.5 on
  Vulkan, all others as before. Making meshlets is left to the application.
- **Shader models** (done). `getDriverAttributes()` has `"ShaderModel"` (66 = 6.6), next to `EVDF_SHADER_MODEL_6`, and
  `EVDF_SHADER_16BIT_TYPES` tells about native 16-bit types. `PreferShaderModel6` turns all of it on, on Vulkan as on D3D12:
  without it user shaders compile exactly as before.
- **Variable rate shading, multiview and depth bounds** need no call of their own: they are fields of the
  material and the render pass.
- **Sample positions** have `setSamplePositions(positions, count)`, on the driver: offsets from the center in pixels,
  for the targets with `count` samples that are set from then on, until the next call. Both APIs tie the depth in a
  buffer to the positions it was drawn with, so each depth buffer keeps those it was cleared with, and a target set
  without a clear follows them.
- **Ray queries** (done, `EVDF_RAY_QUERY`). A shader declares `RaytracingAccelerationStructure Scene : register(t5);`. The
  slot is that of textures and buffers, and what the shader declares there decides which of them it gets.
  - Positions are 3 or 4 `EVAT_FLOAT`, 4 `EVAT_HALF` or 4 `EVAT_SHORT_NORM`, which both APIs promise, with 16 or 32 bit
    indices or none. Skinned vertices come from a buffer of type `EBT_STREAM`, or from a compute buffer in
    `SRayGeometry::Positions`. Indices are checked against the number of vertices, since the GPU does not.
  - A mesh is built when it is made, also on a loader thread and on a deferred context. Updates and scenes take their place
    among draws and dispatches. An update refits, unless `rebuild` is set or the indices changed.
  - A mesh without `allowUpdate` moves to less memory when the immediate driver builds a scene with it after the GPU has
    told the size. Scenes built before hold on to the old memory.
  - What is front is the same as for the rasterizer, mirrored instances included. An instance whose matrix has no inverse is
    left out.
  - On Vulkan every vertex, index and compute buffer gets the usage bits for it: they cannot be added later, and the
    specification names no price. D3D12 needs none.
- **Ray tracing pipelines** (done, `EVDF_RAY_TRACING_PIPELINE`), for scenes whose hits need many different shaders:

```cpp
// IGPUProgrammingServices.h
struct SRayHitGroup
{
	SShaderStage ClosestHit;	// optional
	SShaderStage AnyHit;		// optional, for instances with Opaque = false
};
struct SRayTracingDesc
{
	SShaderStage RayGeneration;
	core::array<SShaderStage> Miss;			// MissShaderIndex of TraceRay()
	core::array<SRayHitGroup> HitGroups;	// see SRayInstance::HitGroup
	u32 MaxPayloadSize = 32;	// bytes, of the largest payload
	u32 MaxRecursion = 1;		// 1: only the ray generation shader traces
	IShaderConstantSetCallBack* Callback = 0;
	s32 UserData = 0;
};
virtual s32 addRayTracingMaterial(const SRayTracingDesc& desc) { return -1; }

// IAccelerationStructure.h, a new last member
struct SRayInstance { /* ... */ u32 HitGroup = 0; };

// IVideoDriver.h, with the material of setMaterial()
virtual bool dispatchRays(const core::vector3d<u32>& size) { return false; }
```

  - The acceleration structures are those of ray queries, unchanged. A shader of a pipeline may use ray queries too.
  - `dispatchRays()` takes the place of a dispatch: the same slots (`bindComputeBuffer()`, `bindComputeTexture()`,
    `bindAccelerationStructure()`), the bindless arrays, the callback with the calls for the compute shader, the same
    order with draws and dispatches, and deferred contexts. All shaders of a pipeline see the same slots and constants.
  - The driver makes the shader tables, the application never sees one. The hit group is `HitGroup` of the instance +
    `RayContributionToHitGroupIndex` + `MultiplierForGeometryContributionToHitGroupIndex` * the part of the mesh, the last
    two from `TraceRay()`. That is the rule of both APIs. An index past the end is undefined, so `dispatchRays()` can only
    check what the instances give. A material without hit groups takes instances with `HitGroup` 0: nothing runs for a hit.
  - No data of its own per hit group. A hit reads what it needs from a buffer by `InstanceID()` and `GeometryIndex()`, and its
    textures by bindless index. Tables with data have different rules on each API.
  - Several stages may come from one source with different entry points, which is then compiled once. Functions of two
    sources may have the same name. What two sources declare at one register has to be the same, constant buffers member
    by member, or the material is refused.
  - Driver attribute `"MaxRayRecursion"`: Vulkan only promises 1, D3D12 has 31. A loop in the ray generation shader is
    the portable way to follow a ray over several bounces.
  - D3D12 has it with the ray queries (tier 1.1), as a state object. Vulkan needs `VK_KHR_ray_tracing_pipeline`. D3D11
    refuses.
  - Left out: intersection shaders, which need acceleration structures of boxes; callable shaders; indirect
    `dispatchRays()`; adding shaders to a pipeline that exists; reordering of hits.

## 8. Capabilities

Appended before `EVDF_COUNT`:

| Phase | Flags |
|---|---|
| 1 | `EVDF_STENCIL_STATE`, `EVDF_DEPTH_CLAMP`, `EVDF_SCISSOR` |
| 2 | `EVDF_GRAPHICS_BUFFERS`, `EVDF_TYPED_BUFFERS`, `EVDF_DRAW_RANGE`, `EVDF_INSTANCE_STEP_RATE`, `EVDF_TEXTURE_REGIONS` |
| 3 | `EVDF_RENDER_PASS`, `EVDF_READ_ONLY_DEPTH`, `EVDF_TEXTURE_VIEWS`, `EVDF_MULTISAMPLE_TEXTURES`, `EVDF_LAYERED_RENDERING`, `EVDF_LAYER_FROM_VERTEX_SHADER` |
| any | `EVDF_FRAME_LATENCY`, `EVDF_HDR_METADATA`, `EVDF_VIDEO_MEMORY_INFO`, `EVDF_SHARED_TEXTURES`, `EVDF_TRANSIENT_TARGETS` |
| 4 | `EVDF_MULTI_DRAW_INDIRECT`, `EVDF_INDIRECT_COUNT`, `EVDF_FENCES`, `EVDF_ASYNC_COMPUTE`, `EVDF_BINDLESS` |
| any | `EVDF_TESSELLATION`, `EVDF_STREAM_OUTPUT_BUFFERS` |
| 5 | `EVDF_MESH_SHADER`, `EVDF_RAY_QUERY`, `EVDF_RAY_TRACING_PIPELINE`, `EVDF_VARIABLE_RATE_SHADING`, `EVDF_SHADING_RATE_IMAGE`, `EVDF_MULTIVIEW`, `EVDF_DEPTH_BOUNDS`, `EVDF_SAMPLE_POSITIONS` |

## 9. Phases

| Phase | Content | Needs |
|---|---|---|
| 0 (done) | Correct capability flags, and the test that checks them | nothing |
| 1 (done) | All new material and layer fields in one header change; stencil, blend, bias, clamp, scissor, W address | 0 |
| 2 | Integer and packed formats (done), buffers in graphics shaders, draw ranges (done), texture updates and readback | 1 |
| 3 (done) | Render passes, texture views, multisampled textures, layered rendering on Vulkan, read-only depth | 1 |
| 4 (done) | Vulkan shader model 6, tickets and async compute, multi-draw indirect, bindless | 2 |
| 5 (done) | Multiview, variable rate shading, mesh shaders, ray queries, ray tracing pipelines | 3 and 4 |

Vertex formats, adjacency, larger patches, stream output, frame latency, HDR metadata, the memory budget and transient
targets are done.

Each phase ends with:
- a parity check per feature in `tests/vulkanParity`: same picture or same values on the three drivers
- a capability probe in `tests/driverChecks`, run in Debug and Release
- no message from the D3D debug layers or the Vulkan validation layers
- the software recorder and the native deferred contexts covered by one check each

Vulkan runs on a software device and on a real one, which do not behave alike: run both. Async compute gains,
frame latency and most of phase 5 have to be measured on the real one.

## 10. Risks

- **The packed blend factors** are read in many places. The old bits keep their meaning, so none of them changes.
- **State tracking per subresource** touches every barrier of the D3D12 and Vulkan drivers. It goes in as
  its own change, before `setRenderPass()`.
- **`SMaterial` size.** It grows by roughly 80 bytes. Most of its size is the 16 texture layers.
