# D3D11.x features not yet exposed by the D3D11 / D3D12 / Vulkan drivers

Companion to `texture-formats.md`. This is the plan for the features a modern D3D11 (11.1 to
11.4) device offers that the engine has no API for on any of its three drivers, ordered by
what they unlock. The first section records what was just brought to parity, so the baseline
is clear. The public interface each section would add is collected in `d3d11-feature-api.md`.

## 0. Baseline after the 2026-09-04 parity pass

The features the engine already exposed but only some drivers implemented are now on all three,
verified by `tests/vulkanParity` on D3D11, D3D12 and Vulkan (lavapipe):

| Feature | D3D11 | D3D12 | Vulkan |
|---|---|---|---|
| Multisampled render target textures, sampleable afterwards | fixed twice: the pooled depth buffer ignored the sample count (nothing drew), and the SRV was a Texture2DMS nothing could sample (a resolve twin was added) | yes | yes, resolve attachment per pass |
| Alpha to coverage (`EAAM_ALPHA_TO_COVERAGE`) | yes | added to the PSO key | added to the pipeline key |
| Per-target blend / colour mask on MRT (`IRenderTarget`), opt-in through `setPerTargetBlend(true)`; off by default so every target follows the material, which is what D3D11 always did in practice | fixed: the material state reset wiped slots 1..7 | added (`IndependentBlendEnable`) | added (`independentBlend`) |
| Stream output (`setStreamOutputBuffer`, `vertexTypeOut`) | yes | yes | added through `VK_EXT_transform_feedback` |
| User shaders with a different entry point per stage | yes | yes | fixed (one name was used for every stage) |

Vulkan stream output deserves a note because it is the one place the engine's D3D-shaped API
has no direct Vulkan counterpart: the capture layout lives in the shader, not in an API call. The
driver patches transform feedback decorations into the geometry stage's SPIR-V from the
`vertexTypeOut` descriptor (`CVulkanSpirvXfb.cpp`), matching attributes to outputs by HLSL
semantic (DXC's `-fspv-reflect`). A draw from a captured buffer uses
`vkCmdDrawIndirectByteCountEXT`, the equivalent of the D3D11 `DrawAuto` the D3D11 driver takes
for an index-less buffer. GLSL materials that declare `layout(xfb_*)` themselves are left alone.

**Vertex colour byte order is the one convention the three drivers do not share, and it needs
a decision.** `S3DVertex::Color` is `0xAARRGGBB`, so B,G,R,A in memory. The D3D11 driver declares
the attribute as `R8G8B8A8_UNORM`, which hands the shader B,G,R,A; the engine's own HLSL
compensates with a `.bgra` swizzle, but the D3D11 built-in materials do not
(`CD3D11FixedPipelineRenderer.cpp`: `diffuseSwizzle = input.color.rgba`), so a red vertex drawn
with `EMT_SOLID` comes out blue on D3D11. The D3D12 driver reproduces that exactly. The Vulkan
driver declares `B8G8R8A8_UNORM` and its built-in GLSL draws the true colour, red.

What was done: Vulkan now presents the D3D byte order to *user* materials (their HLSL carries the
`.bgra`), so a D3D-authored shader draws the same colour on all three drivers; the built-in
materials were left as they are on every driver, and the parity test prints the result instead
of failing. What remains is a project call: either fix D3D11 and D3D12 (`.bgra` on every
`input.Color` read in the built-in shaders, one line each) so a red vertex is red everywhere, or
make Vulkan's built-ins swap too. The first is what Irrlicht semantics say; the second is what the
shipped D3D11 build does. Content authored with pre-swapped vertex colours to look right on D3D11
would change under the first option.

Three D3D11-side observations came out of the same test and are left as they are:

- `CD3D11Driver::setRenderTarget()` swaps red and blue in the clear colour of a render target
  texture (a clear to blue shows red). D3D12 and Vulkan do not. Whether content relies on it is
  unknown; the parity test avoids coloured clears on textures.
- The D3D11 driver drew every index-less mesh buffer with `DrawAuto`, as if it were a stream-output
  result. Since fixed: only a captured buffer is drawn that way. The test still builds its ordinary
  geometry indexed.
- The D3D11 pooled depth buffers were keyed on size alone and their depth-stencil views were
  always created as `TEXTURE2D`, so a multisampled render target got a single-sample depth
  buffer (nothing drew) and, once that was fixed, a null view that crashed the next clear. Both
  are fixed; the pool now keys on sample count too and refuses a target rather than binding a
  null view.

## 0.1 Status after the 2026-09-05 implementation pass

Every section below except 9.2/9.3 (the deferred-context splice and the parallel frame) is now
implemented on the three drivers, behind the interface of `d3d11-feature-api.md`, each entry
point guarded by its `queryFeature()` value. `tests/vulkanParity` checks them on D3D11, D3D12 and
Vulkan (lavapipe, and the AMD driver since 2026-12-22); the table says what the check renders and
where a driver stops short. All of them pass on Vulkan (AMD).

| Feature | Check | D3D11 (AMD) | D3D12 (AMD) | Vulkan (lavapipe) |
|---|---|---|---|---|
| Pixel-stage UAVs (1) | PS stores a colour into a UAV texture and counts pixels in a buffer | yes | yes | yes |
| Dual-source blend (2) | `SRC1_COLOR` factor | yes | yes | yes |
| Logic op (3) | XOR over a cleared target; skipped where UNORM targets lack it (`LogicOpOnUnorm`) | skipped (AMD) | skipped (AMD) | yes |
| Conservative rasterization (3) | a 0.2 px sliver shades a column | yes | yes | not offered by lavapipe |
| Sample mask (3) | mask 0 draws nothing | yes | yes | yes |
| Predication (4) | draws predicated on a hidden and a visible node | yes | yes | yes |
| Timers / pipeline statistics (4) | `beginTimer` around `drawAll`, stats polled | yes | yes | yes |
| Shader model 6 (5) | whole material matrix through DXC with `PARITY_SM6=1` | n/a | yes | n/a |
| Multiple viewports (6) | GS routes a quad to viewport 1 | yes | yes | yes |
| Min/max filter, MinLod (6) | checkerboard min/max, mip clamp | yes | yes | yes |
| sRGB / scRGB swapchain (7) | second device: clear 128 reads back 188; scRGB obtained or fallen back | yes / obtained | yes / obtained | yes / falls back |
| Tiled resources (8) | 2x2-tile texture: mapped tile shows its upload, unmapped reads zero, remap + unmap | yes, tier 2 | yes, tier 3 | yes on AMD; this lavapipe build reports no sparse images |
| Native deferred context (9.1) | worker-thread recording into a user RTT and the default target | spliced | yes | yes |

Two things learned on the way that the code now accounts for: the AMD D3D11 driver drops every
mapping of a tiled resource when `UpdateTileMappings` is given a null tile pool for a NULL range
(the driver names a live pool instead), and reading a pool tile through a second alias in the
same texture is undefined without a tiled-resource barrier on D3D11/D3D12 (issued at a change of
mapping only, see the API document). Tiled buffers (`EHBF_TILED`) were left out of section 8, see the API document.

## 1. Pixel-shader UAVs, then rasterizer ordered views (order-independent transparency)

**Why first.** Every OIT technique (per-pixel linked lists, k-buffers, adaptive transparency,
weighted blended with a coverage pass) and a good part of modern deferred work (light list
building in the pixel stage, decal accumulation) needs a UAV bound while rasterizing. Today every
UAV bind in all three drivers goes to the compute stage only.

**API.** Two entry points on `IVideoDriver`, mirroring the compute pair:

```
bool bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer);   // u<slot> in the pixel stage
bool bindPixelShaderTexture(u32 slot, ITexture* texture);              // an addUAVTexture() texture
void unbindPixelShaderResources();
```

Slots share the D3D numbering with render targets (a UAV slot must be ≥ the render target
count on D3D11), so the driver validates `slot >= currentRenderTargetCount`. The existing
`resetStructureCount()` / `copyStructureCount()` and the readback API apply unchanged to the
buffers bound here.

**Per driver.**

- D3D11: `OMSetRenderTargetsAndUnorderedAccessViews` in place of `OMSetRenderTargets`, called
  from the same place, with the UAV array kept beside `CurrentRTVs`; the call bridge caches it.
  Counter initial values through the `pUAVInitialCounts` argument. Half a day.
- D3D12: a second descriptor range (UAV u0..u7, `DESCRIPTORS_VOLATILE`) in the graphics root
  signature, filled from the same shader-visible heap ring the compute path uses; resource
  transitions to `UNORDERED_ACCESS` before the draw and back to `PIXEL_SHADER_RESOURCE` after
  `unbindPixelShaderResources()`. One day, mostly root signature plumbing and PSO key changes
  (the root signature hash is already in the key).
- Vulkan: storage buffer / storage image bindings in the fragment stage of the user material's
  descriptor set layout. The reflector already records them for compute; the graphics layout
  builder has to accept `STORAGE_BUFFER` / `STORAGE_IMAGE` descriptors with
  `VK_SHADER_STAGE_FRAGMENT_BIT`, and the driver writes the descriptors from the slot table at
  draw time. Image layout `GENERAL` for a storage image while bound. `fragmentStoresAndAtomics`
  must be enabled in `createLogicalDevice()` (it is a core feature every desktop device has). One
  day.

**Rasterizer ordered views** on top of that are a capability plus a shader declaration:

- D3D11: `ID3D11Device3` via `QueryInterface`, then `D3D11_FEATURE_D3D11_OPTIONS2::ROVsSupported`.
  The shader declares `RasterizerOrderedBuffer` / `RasterizerOrderedTexture2D`; nothing changes
  on the binding side.
- D3D12: `D3D12_FEATURE_D3D12_OPTIONS::ROVsSupported`; same shader types.
- Vulkan: `VK_EXT_fragment_shader_interlock` (`fragmentShaderPixelInterlock`); DXC maps the HLSL
  ROV types onto `beginInvocationInterlock` / `endInvocationInterlock` when compiled with
  `-fspv-extension=SPV_EXT_fragment_shader_interlock`, which the compiler wrapper adds when the
  feature is on.
- Engine: `EVDF_RASTERIZER_ORDERED_VIEWS` so an application picks the sort-free path only where
  it exists (AMD gained it with RDNA, NVIDIA with Maxwell 2, Intel with Haswell).

Half a day once the UAV binding exists. A sample OIT material (linked list build + resolve pass)
in `tests/vulkanParity` is the natural acceptance test: two overlapping half-transparent quads
drawn back to front and front to back have to produce the same pixel.

## 2. Dual-source blending

`E_BLEND_FACTOR` has no `SRC1` values, so subpixel text rendering and per-channel alpha
(coverage) blends are impossible. Add `EBF_SRC1_COLOR`, `EBF_ONE_MINUS_SRC1_COLOR`,
`EBF_SRC1_ALPHA`, `EBF_ONE_MINUS_SRC1_ALPHA` to the enum (`pack_textureBlendFunc` reserves 4
bits per factor, and the enum has 11 values, so they fit), map them in the three blend factor
tables, enable `dualSrcBlend` on the Vulkan device, and refuse them on render target slots other
than 0 (the API allows dual-source blending on the first target only). The pixel shader
declares `SV_Target1` as the second source; DXC needs `[[vk::location(0), vk::index(1)]]` on
that output, which the compiler wrapper cannot add automatically, so document it. Half a day.

## 3. Logic operations, conservative rasterization, sample mask, stencil reference from the pixel shader

Four small items that share one prerequisite on D3D11: the driver holds only the base
`ID3D11Device` / `ID3D11DeviceContext`. A `QueryInterface` to `ID3D11Device1`..`5` and
`ID3D11DeviceContext1`..`4` at creation (kept null when the runtime is older) unlocks the
11.1+ state descriptors. Then:

- **Logic ops (11.1).** `SMaterial` gains `LogicOp` (an `E_LOGIC_OP` enum, `ELO_NONE` default).
  D3D11: `D3D11_BLEND_DESC1::RenderTarget[0].LogicOpEnable` through `CreateBlendState1`. D3D12:
  `LogicOpEnable` in the PSO. Vulkan: `logicOpEnable` in the colour blend state, `logicOp`
  device feature. Integer / UNORM targets only; the driver refuses it on float targets.
- **Conservative rasterization (11.3).** `SMaterial::ConservativeRaster` flag.
  D3D11: `D3D11_RASTERIZER_DESC2::ConservativeRaster` through `CreateRasterizerState2`
  (`ID3D11Device3`), capability from `D3D11_FEATURE_D3D11_OPTIONS2`. D3D12:
  `ConservativeRaster` in the PSO, `D3D12_OPTIONS::ConservativeRasterizationTier`. Vulkan:
  `VK_EXT_conservative_rasterization`, a `VkPipelineRasterizationConservativeStateCreateInfoEXT`
  chained into the pipeline. `EVDF_CONSERVATIVE_RASTERIZATION`.
- **Sample mask.** `SMaterial::SampleMask` (u32, all ones default): `OMSetBlendState`'s third
  argument on D3D11, `SampleMask` in the PSO on D3D12, `pSampleMask` in the multisample state on
  Vulkan. Free once the material carries it.
- **Stencil reference from the pixel shader (11.3, `SV_StencilRef`).** Capability only:
  `D3D11_FEATURE_D3D11_OPTIONS2::PSSpecifiedStencilRefSupported`,
  `D3D12_OPTIONS::PSSpecifiedStencilRefSupported`, `VK_EXT_shader_stencil_export`. Report it
  through `EVDF_PIXEL_SHADER_STENCIL_REF`; the shader does the rest.

One day for the four, plus the interface query.

## 4. Predication and timer queries

Both are query-pool work the occlusion queries already paved:

- **Predication (11.0).** `IVideoDriver::beginPredicatedDraws(node)` /
  `endPredicatedDraws()`: draws between the two are skipped when the node's last occlusion
  query returned zero, decided on the GPU. D3D11: `SetPredication` with a
  `D3D11_QUERY_OCCLUSION_PREDICATE` query. D3D12: `SetPredication` on a resolved query buffer.
  Vulkan: `VK_EXT_conditional_rendering` (`vkCmdBeginConditionalRenderingEXT` over the resolved
  32-bit result). Half a day per driver; the query records already exist.
- **Timestamp queries.** `IVideoDriver::beginTimer(id)` / `endTimer(id)` /
  `getTimerResult(id, u64& nanoseconds)`. D3D11: `D3D11_QUERY_TIMESTAMP` pairs bracketed by a
  `D3D11_QUERY_TIMESTAMP_DISJOINT` for the frequency. D3D12: `D3D12_QUERY_TYPE_TIMESTAMP` heap,
  `GetTimestampFrequency`. Vulkan: a `VK_QUERY_TYPE_TIMESTAMP` pool, `timestampPeriod` from the
  device limits; the result read a frame later like the occlusion results. Pipeline statistics
  (`D3D11_QUERY_PIPELINE_STATISTICS` / `VK_QUERY_TYPE_PIPELINE_STATISTICS`) come almost free
  on the same plumbing. One day for the three.

## 5. Shader model 6 on D3D12

The D3D12 driver compiles user shaders with FXC (`vs_5_1`), so wave intrinsics, 16-bit types
and everything else SM 6 brought is unreachable even though the device and API support it. The
Vulkan driver already ships the DXC header and loads `dxcompiler.dll` at run time; the D3D12
driver can call the same wrapper with `-T vs_6_0` and no `-spirv`, keeping FXC as the fallback
when the DLL is absent. `dxil.dll` must sit next to `dxcompiler.dll` for the signed DXIL a
release driver requires (a debug layer accepts unsigned code). Half a day, plus a test that
compiles a wave-op shader. D3D11 stays at SM 5.0; that is a hard limit of the API.

## 6. Multiple viewports and scissors, min/max filtering

- `setViewPorts(const core::array<core::rect<s32>>&)` binding up to 16 viewports and matching
  scissors, selected by `SV_ViewportArrayIndex` from a geometry shader (or the vertex shader with
  `VK_EXT_shader_viewport_index_layer` / D3D12 `VPAndRTArrayIndexFromAnyShaderFeedingRasterizer`).
  Vulkan's pipelines declare one viewport today; the count moves into the pipeline key. Half a
  day.
- Min/max sampler filtering (11.2, `D3D11_FILTER_MINIMUM_*` / `VK_EXT_sampler_filter_minmax`)
  as a new `E_TEXTURE_FILTER` pair, for hierarchical depth and soft-shadow kernels. Small.

## 7. sRGB and HDR swapchains

Listed in `texture-formats.md` under sRGB. The swapchain half: a `ColorSpace` field on
`SIrrlichtCreationParameters` (sRGB linear, scRGB, HDR10), `DXGI_FORMAT_R16G16B16A16_FLOAT` or
`R10G10B10A2` back buffers with `IDXGISwapChain3::SetColorSpace1` on D3D11/D3D12, and the
`VK_EXT_swapchain_colorspace` formats on Vulkan. Medium, and only worth it together with an sRGB
texture path.

## 8. Tiled / sparse resources (11.2)

Nothing in any of the three drivers touches tiled resources today. The feature exists on all
three APIs with the same shape, so it can be built once behind one engine API.

**What it is.** A texture or buffer whose virtual address range is reserved up front but whose
64 KB tiles are mapped to physical memory (from a tile pool) on demand, and remapped at run time
without recreating the resource. It is the hardware side of virtual texturing (one huge terrain or
world atlas with only the tiles near the camera resident), sparse shadow maps and voxel volumes
(tier 3), and streaming that never allocates during play.

**Tiers, which decide what the engine may rely on.**

| Tier | D3D11 / D3D12 | Vulkan equivalent | What it means for the engine |
|---|---|---|---|
| 1 | tier 1 | `sparseBinding` + `sparseResidencyImage2D` | reads from an unmapped tile are undefined, no shader feedback, packed mip tail |
| 2 | tier 2 | `residencyNonResidentStrict` + `SparseResidency` shader capability | unmapped tiles read as zero, `CheckAccessFullyMapped` / `sparseTexture*` tell the shader what was resident, per-sample min-LOD clamp |
| 3 | tier 3 | `sparseResidencyImage3D` | volumes |

Every desktop GPU since 2014 is tier 2 or better; lavapipe reports sparse binding and residency,
so the VM can run the tests.

**API** (on `IVideoDriver`, mirroring D3D11.2's three objects):

```
ITilePool*  createTilePool(u64 bytes);                          // physical pages, grows on demand
ITexture*   addTiledTexture(size, ECOLOR_FORMAT, u32 mipLevels, u32 arraySlices = 1);
IComputeBuffer support: EHBF_TILED on setBufferFlags()
bool        updateTileMappings(ITexture*, const STileRegion* regions, u32 count,
                               ITilePool*, const u32* poolTileIndices);   // NULL pool = unmap
STileShape  getTileShape(ITexture*);                            // texels per tile, mip tail start
bool        copyTiles(ITexture*, const STileRegion&, const void* data);  // upload one tile
```

plus `EVDF_TILED_RESOURCES` (tier in `getDriverAttributes()`) and a min-LOD clamp on the sampler
(`SMaterialLayer::MinLod`) so a tier-2 shader can keep sampling while tiles stream in.

**Per driver.**

- D3D11: `ID3D11Device2::CreateTexture2D` with `D3D11_RESOURCE_MISC_TILED`, a buffer with
  `D3D11_RESOURCE_MISC_TILE_POOL`, `ID3D11DeviceContext2::UpdateTileMappings`, `CopyTiles` /
  `UpdateTiles` for uploads, `GetResourceTiling` for the shape and mip-tail, capability from
  `D3D11_FEATURE_D3D11_OPTIONS1`. Needs the `ID3D11Device2` / `DeviceContext2` interfaces from
  section 3. The mapping call is on the immediate context, ordered with the draws: nothing to
  synchronize. Two days.
- D3D12: `CreateReservedResource`, `CreateHeap` for the pool, `ID3D12CommandQueue::UpdateTileMappings`
  and `CopyTiles`. Mapping updates run on the queue timeline, so a remap has to be fenced against
  the frames in flight that still sample the old mapping: queue the update behind the current
  frame's fence, or double-buffer the pool pages. Reserved resources are `COMMON` at creation and
  follow the normal state tracking afterwards. Two to three days, the fence ordering being the
  part that needs care.
- Vulkan: `VK_IMAGE_CREATE_SPARSE_BINDING_BIT | SPARSE_RESIDENCY_BIT`,
  `vkGetImageSparseMemoryRequirements` for the block shape and mip tail, a pool of
  `VkDeviceMemory` blocks in 64 KB units, `vkQueueBindSparse` for the mapping. Binding is a
  queue operation that needs a queue with `VK_QUEUE_SPARSE_BINDING_BIT`; on most desktop drivers
  the graphics queue has it, otherwise a second queue and a semaphore into the frame submission.
  `vkQueueBindSparse` takes semaphores like `vkQueueSubmit`, so the same frame fence scheme
  orders it. Uploads are ordinary `vkCmdCopyBufferToImage` into mapped regions. Two to three days.
- Engine side, shared: a tile allocator over the pool (free list of page indices), a residency
  manager that turns feedback into map/unmap/upload requests with a per-frame budget, and the
  streaming source (a tiled `.dds`/`.ktx` file read by tile). Three days, plus the sampler
  min-LOD plumbing.
- Test: a 16k x 16k virtual texture with a handful of resident tiles, sampled through a shader
  using `CheckAccessFullyMapped`; resident texels have to return their colour, non-resident ones
  zero with the feedback bit clear; a remap between two frames has to show the new tile and not
  fault. Runs on the three drivers.

Total about two weeks including the engine-side manager. Worth doing only with a consumer in
sight (terrain or world atlas streaming); the API and the three driver halves are each small,
the residency manager is where the time goes.

## 9. Multithreading

### 9.1 Where the three drivers stand

The engine already has the D3D11-shaped API: `IVideoDriver::createDeferredContext()` returns a
second `IVideoDriver` to record into, `executeDeferredContext()` on the real driver consumes it,
and `IDeferredContext` (`getDeferredContextControl()`) carries `execute()`, `beginRecording()`,
`waitForCompletion()`. What sits behind it differs completely per driver:

| Driver | Behind `createDeferredContext()` | Records on a worker thread | Splices into the current frame | GPU work moved off the main thread |
|---|---|---|---|---|
| D3D11 | `CD3D11DeferredContext`: a separate driver object on an `ID3D11DeviceContext` deferred context, `FinishCommandList` / `ExecuteCommandList` (in production) | yes (needs `SIrrlichtCreationParameters::DriverMultithreaded`, or the device is created single-threaded and the call fails) | the list is injected where `executeDeferredContext()` is called; a deferred D3D11 context starts with nothing bound, so the recording binds its target itself (production code records `setRenderTarget(<its RTT>)` first) | yes |
| D3D12 | `CD3D12DeferredContext`: a real command list on its own allocator ring, own fence | yes | no: it draws into its own offscreen render target texture (`getRenderTarget()`, `CD3D12DeferredContext_Target` in the texture cache); the immediate driver draws that texture in a later frame | partly |
| Vulkan | `CVulkanDeferredContext` (added 2026-09-04, replacing the generic `CCommandBufferDriver` fallback): a real `VkCommandBuffer` per frame slot on the shared device, own command pools, descriptor pools, uniform and immediate rings, pipeline cache, depth pool and fence | yes | no, same model as D3D12: own render target texture (`CVulkanDeferredContext_Target`), submitted on the shared queue under a lock, drawn by the immediate driver afterwards | partly |

So the same API is now backed by a native recording on all three, verified by the deferred-context
check of `tests/vulkanParity`: a recording made on a `std::thread` binds a render target texture
of the caller's, draws a rectangle into it, is executed on the main thread, and the texture is
drawn into the frame and read back, on D3D11, D3D12 and Vulkan. The same usage works on all three:
bind your RTT at the start of the recording, execute, draw the RTT from the immediate driver. Two
fixes fell out of that test. The D3D12 context never marked its recording as an open scene, so the
driver's "draw outside beginScene()" guard dropped every draw, and after a recording had bound a
user texture it kept that texture's size and format for the next recording into its default
target (nothing visible); it now refreshes the render-target bookkeeping at recording start and
`setRenderTarget(0)` on it means its own target, as on Vulkan. The D3D11 context had no null
texture of its own, so a material without a texture at stage 0 sampled an unbound slot and drew
black (it now shares the immediate driver's, grabbed); it otherwise stays as it is in production.

What the Vulkan context shares with the immediate driver and how: the device, queue and entry
points (one `SVulkanContext` copy), the descriptor set layouts and built-in pipeline layout, the
null texture, and the material registry and texture cache through forwarding, as on D3D12.
Resources created while recording (hardware buffers of a mesh drawn for the first time, textures)
are created against the immediate driver's context and upload path under a recursive upload lock,
so they outlive the deferred context and a worker thread may trigger them. The graphics queue is
externally synchronized in Vulkan, so a queue mutex owned by the immediate driver wraps its
submit and present, every upload submit, and the deferred context's submit. The pipeline cache is
per context (creation is thread-safe, the map is not; a few pipelines may be built twice). Not
available from a deferred context: occlusion queries, compute dispatches and stream output, which
need the immediate driver's pools and frame counter; `queryFeature()` reports them absent there.

What D3D11 still has that the two explicit APIs lack is the splice: a D3D11 recording that binds
the *back buffer* (or whatever the immediate driver is drawing to) lands inside the frame, in
order, at the point `executeDeferredContext()` is called. On D3D12 and Vulkan a recording can only
target textures, and the built-in default target is what a recording that binds nothing gets.

### 9.2 Bringing the deferred context to parity

The obstacle on both explicit APIs is the same: a command list inherits no state and the drivers
track resource state (`CD3D12Texture::CurrentState`, `CVulkanTexture::CurrentLayout`) as a single
value per resource, which two threads recording at once would corrupt. The plan keeps the
D3D11 semantics by giving the deferred context a *state prologue* and a *transition list* instead
of letting it transition anything itself.

- **Rule for recorders:** a deferred context never records a layout or state transition. It
  records the resources it reads (textures bound to materials, vertex/index buffers) into a list;
  the main thread applies whatever transitions those need at `executeDeferredContext()`, before
  the splice, using the existing single-value tracking. Render targets it draws into are declared
  up front (`setRenderTarget()` on the deferred context records the request and the main thread
  performs the bind and the transition at splice time). This is the rule Unreal's RHI and most
  engines with parallel command lists follow, and it removes the need for split or pending
  barriers.
- **D3D12.** Split the frame at the splice point: close the immediate list, remember the
  deferred list in order, open a fresh list for the rest; `endScene()` submits them all in one
  `ExecuteCommandLists`. The prologue (render targets, viewport, scissor, descriptor heaps) is
  recorded by the main thread into the deferred list's head via a callback when
  `executeDeferredContext()` runs, or the deferred context is given the current bindings at
  `beginRecording()` and re-checked at execute. Per-context frame resources: its own constant,
  vertex and shader-visible descriptor rings (or a partition of the frame's heap handed out by an
  atomic bump), since the frame rings are single-threaded. The PSO and root signature caches
  become mutex-protected (creation is rare; lookups can take a shared lock). Three to four days,
  most of it the `endScene()` restructuring and the resource-state resolution at splice.
- **Vulkan.** The per-context pools, rings, pipeline cache and the upload lock exist since the
  native context landed (9.1). What remains is the splice itself: record the deferred work as a
  secondary command buffer with `VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT` and a
  `VkCommandBufferInheritanceRenderingInfo` naming the target's formats and sample count (the
  immediate driver hands those over at `beginRecording()`). At execute the primary ends its
  inline rendering instance, begins one with `VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT`
  over the same attachments, `vkCmdExecuteCommands`, ends it, and resumes inline (the
  suspend/resume helpers added for compute already do the instance handling). Layout transitions
  follow the recorder rule above; today a texture bound from both sides in one frame has one
  `CurrentLayout` written by two threads, which is the reason for the "one side per frame" rule in
  `CVulkanDeferredContext.h`. One to two days.
- **D3D11.** Already there; two small items: `getDeferredContextControl()` on the immediate
  driver still returns `this` in one legacy path, and the completion query created per execute
  should be pooled.
- **Shared, and the real precondition:** everything a worker may call while recording has to be
  thread-safe or forbidden. Texture creation is already behind a reader-writer lock; material
  renderer registration, vertex descriptor creation, `addRenderTargetTexture()`, occlusion queries
  and stream output are main-thread only and the deferred contexts should refuse them loudly
  (D3D12's already forwards the cache calls to the immediate driver). A short "what may be called
  from a recorder" contract on `IDeferredContext` is worth more than any of the code.
- **Test:** N `std::thread`s, each recording one deferred context drawing a coloured quad into a
  region of the frame, executed in a fixed order on the main thread; the screenshot has to show
  every quad in that order, on the three drivers, with the immediate driver drawing before and
  after them in the same frame.

About a week for the two splices and the recorder rule, after which the API the engine already
exposes does the same thing everywhere. Until then the three contexts are used the same way as
D3D11 is in production: bind your RTT in the recording (on any thread), `executeDeferredContext()`,
draw the RTT from the immediate driver, and call `beginRecording()` before the next recording.

### 9.3 If the deferred-context model is not enough

The deferred context parallelizes *recording*. Whether that is the bottleneck depends on where the
frame's CPU time goes, and in this engine most of it is not in recording. The other models, in
the order they usually pay off:

1. **Parallel scene traversal, single-threaded submission.** `ISceneManager::drawAll()` walks the
   node tree, culls, registers nodes per pass and sorts, all serially, before any draw is issued.
   Splitting the traversal and culling across a job system (the node tree is read-only during
   the walk; each job fills its own registration list, merged before sorting) needs no driver
   change at all and usually recovers more CPU than any recording scheme, because the draws
   themselves are cheap once the drivers' pipeline caches are warm. Two to three days in the
   scene manager plus a job system (a fixed pool of `std::thread`s and a work-stealing queue, or
   the PPL that `CD3D11MaterialRenderer.cpp` already links against).
2. **A render thread with a frame packet.** The game thread builds a frame's worth of
   commands, the render thread consumes them and owns the device: simulation and rendering
   overlap by one frame. `CCommandBufferDriver` already is that frame packet (a queue of
   recorded calls plus resource calls that execute immediately), so the change is to run its
   `execute()` on a dedicated thread and route every resource-creating call through the render
   thread's queue (or make those calls thread-safe, see 9.2). Double-buffer the packet, hand
   over at `endScene()`. This is the model D3D11-era engines used to get their second core, and
   it composes with 9.2: the render thread can itself fan out deferred contexts. Three to four
   days; the hard part is finding the calls the application makes from the wrong thread.
3. **Async compute for the physics pipeline.** The bullet3 pipeline dispatches on the graphics
   queue with a submit-and-wait per dispatch (the reason D3D12 was four times slower than D3D11
   in the harness). A compute queue (`D3D12_COMMAND_LIST_TYPE_COMPUTE`, a Vulkan compute-only
   family) with one fence per step lets the physics frame run alongside rendering, and batching
   the dispatches of one step into one submission removes the per-dispatch waits even without a
   second queue. Two days for the batching, three more for the second queue with proper
   cross-queue barriers. D3D11 has no queues, but its single context already pipelines
   dispatches without waits.
4. **A render graph.** Each pass declares what it reads and writes; the graph orders passes,
   derives every barrier and layout transition from the declarations, and records passes in
   parallel with one command list per pass. It replaces the per-resource state tracking that makes
   9.2 delicate and is the natural home for tiled-resource residency updates and async compute.
   It is also the largest change: the scene manager's immediate-mode `drawAll()` has to become
   a pass that records into a graph node. Two to three weeks, only justified once 1 to 3 are in
   and barrier management is the remaining cost.
5. **Recorded static geometry.** D3D12 bundles and Vulkan secondary command buffers can hold
   the draws of geometry that does not change from frame to frame, replayed each frame. Not
   parallelism, but it removes CPU from the frame for the same class of content, and it reuses
   the secondary-command-buffer path 9.2 builds for Vulkan.

Recommended order: 9.2 first, because the API is already public and the engine treats it as
available; then 1 (scene traversal), which is where the CPU time is; then 3 for the physics
pipeline; 2 if an application's simulation grows enough to want its own frame; 4 last, if at all.

## 10. Not planned

- **Mesh shaders, variable rate shading, ray tracing, sampler feedback.** D3D12 Ultimate and
  Vulkan only, outside the D3D11 comparison. Sampler feedback would be the modern replacement
  for the tier-2 residency feedback of section 8, if it is ever needed.

## Suggested order

1. Pixel-shader UAVs, then rasterizer ordered views (section 1): the largest capability gain. Done.
2. Deferred contexts to parity on D3D12 and Vulkan (section 9.2): the API is already public. The
   native recordings exist (9.1); the splice into the immediate frame remains.
3. Shader model 6 on D3D12 (section 5): half a day, unlocks wave ops for the compute pipeline. Done.
4. Timer queries (section 4): the profiling data every later item is measured with. Done.
5. Parallel scene traversal and the physics dispatch batching (section 9.3, items 1 and 3).
6. Dual-source blending, logic ops, conservative rasterization, sample mask (sections 2, 3). Done.
7. Predication, multiple viewports, min/max filtering (sections 4, 6). Done.
8. sRGB / HDR swapchains (section 7), together with the sRGB texture work. Swapchain half done.
9. Tiled resources (section 8) when a streaming consumer exists; a render graph (section 9.3,
   item 4) only if barrier management becomes the limiting cost after all of the above. The driver
   half of tiled resources is done (textures; no tiled buffers); the residency manager is not.

Each step ends with a `tests/vulkanParity` check that runs on the three drivers, the way the
MSAA, alpha-to-coverage, MRT and stream-output checks do now.
