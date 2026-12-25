# Proposed public interface for the D3D11.x features

Companion to `d3d11-feature-plan.md`: that document says what each feature needs per driver, this
one says what the application calls. Everything below is implemented on the D3D11, D3D12 and
Vulkan drivers as of 2026-09-05 and exercised by `tests/vulkanParity`; the plan's section 0.1
lists what each check verifies and what lavapipe cannot run (sparse images, checked on AMD instead).
Where an implementation limits what the declaration promises, the limit is stated next to it.

## Conventions, so the additions look like the engine

- **Capability first.** Every feature gets an `E_VIDEO_DRIVER_FEATURE` value. Calling an entry
  point on a driver that reports it absent is not an error: the call logs once and does nothing
  (the pattern `bindComputeBuffer()` and friends already follow), and a material field the driver
  cannot honour is ignored with the same one-time warning. Code written for one driver keeps
  running on the other two.
- **Default bodies on `IVideoDriver`.** New virtuals get an empty default (or `return false`),
  as the compute pipeline's did, so the OpenGL and D3D9 drivers compile untouched.
- **Material state stays in `SMaterial`.** Anything a PSO or a pipeline key can be built from
  (blend, logic op, raster mode, sample mask) is a material field, because all three drivers
  already key their pipelines on `SMaterial` and the renderer-services/`setBasicRenderStates()`
  path applies it. Nothing that is pipeline state gets a `set*()` on the driver.
- **Bindings that outlive a draw are slots on the driver**, like `bindComputeBuffer()`: bound
  until an explicit unbind, validated at draw time.
- **Resources are `ITexture` / `IComputeBuffer`.** No new resource class unless the API has an
  object the engine has nothing for (the tile pool is the one case).
- **Slot numbers are D3D register numbers** on every driver, as the compute path does (`t#`,
  `u#`); the Vulkan driver maps them onto its binding convention.

## `EDriverFeatures.h`

Appended before `EVDF_COUNT`, one per feature so an application can pick a path per capability:

```cpp
//! Pixel-stage UAVs: bindPixelShaderBuffer()/bindPixelShaderTexture() (section 1).
EVDF_PIXEL_SHADER_UAV,
//! RasterizerOrdered* resource types in the pixel shader (section 1).
EVDF_RASTERIZER_ORDERED_VIEWS,
//! EBF_SRC1_* blend factors on render target 0 (section 2).
EVDF_DUAL_SOURCE_BLEND,
//! SMaterial::LogicOp on integer/UNORM targets (section 3).
EVDF_LOGIC_OP,
//! SMaterial::ConservativeRaster (section 3).
EVDF_CONSERVATIVE_RASTERIZATION,
//! SV_StencilRef written by the pixel shader (section 3). Capability only.
EVDF_PIXEL_SHADER_STENCIL_REF,
//! beginPredicatedDraws()/endPredicatedDraws() (section 4).
EVDF_PREDICATION,
//! GPU timestamp queries, beginTimer()/endTimer() (section 4).
EVDF_TIMER_QUERY,
//! Shader model 6 (wave intrinsics, 16-bit types) for user shaders (section 5). D3D12 with
//! dxcompiler.dll present, Vulkan always; never D3D11.
EVDF_SHADER_MODEL_6,
//! setViewPorts() with more than one entry and SV_ViewportArrayIndex (section 6).
EVDF_MULTIPLE_VIEWPORTS,
//! ETMINF_* min/max sampler filters (section 6).
EVDF_MINMAX_FILTER,
//! createTilePool()/addTiledTexture()/updateTileMappings() (section 8). The tier is in
//! getDriverAttributes() as "TiledResourcesTier" (1..3).
EVDF_TILED_RESOURCES,
//! createDeferredContext() returns a native recording (section 9), not the software recorder.
EVDF_NATIVE_DEFERRED_CONTEXT,
```

Existing but worth a note: `EVDF_MRT_BLEND`, `EVDF_MRT_COLOR_MASK`, `EVDF_MRT_BLEND_FUNC`,
`EVDF_ALPHA_TO_COVERAGE`, `EVDF_TEXTURE_MULTISAMPLING` are already reported by the three drivers
after the parity pass. The per-target MRT blend itself is behind `IVideoDriver::setPerTargetBlend(bool)`
(default off), the model every material-visible behaviour change below follows: the capability
is reported, the behaviour is opted into, existing programs render as before.

## `SMaterial.h`

### Blend factors (section 2)

Four values appended to `E_BLEND_FACTOR`; they fit the 4 bits `pack_textureBlendFunc()` reserves
per factor (11 values before, 15 after):

```cpp
EBF_SRC1_COLOR,            //!< second pixel shader output (SV_Target1), colour
EBF_ONE_MINUS_SRC1_COLOR,
EBF_SRC1_ALPHA,
EBF_ONE_MINUS_SRC1_ALPHA
```

Legal on render target 0 only; a driver seeing one in an `IRenderTarget` or in `SMaterial::setTargetBlend()` for slot 1..7 falls back
to `EBF_ONE` and warns. The pixel shader declares the second source as `SV_Target1` (HLSL for all
three drivers; on Vulkan DXC needs `[[vk::location(0), vk::index(1)]]` on that output, documented
next to `addHighLevelShaderMaterial()`).

### New fields

Added next to `BlendOperation`, all defaulting to "off" so the material hash of existing content
does not change:

```cpp
//! Logic operation applied instead of blending, integer/UNORM targets only. ELO_NONE = blend.
enum E_LOGIC_OP : u8
{
    ELO_NONE = 0, ELO_CLEAR, ELO_SET, ELO_COPY, ELO_COPY_INVERTED, ELO_NOOP, ELO_INVERT,
    ELO_AND, ELO_NAND, ELO_OR, ELO_NOR, ELO_XOR, ELO_EQUIV,
    ELO_AND_REVERSE, ELO_AND_INVERTED, ELO_OR_REVERSE, ELO_OR_INVERTED
};

class SMaterial
{
    ...
    //! Section 3. Applies to every bound target (the APIs allow one logic op per pipeline).
    E_LOGIC_OP LogicOp : 5;
    //! Section 3. Rasterize every pixel a primitive touches, not only covered centres.
    bool ConservativeRaster : 1;
    //! Section 3. Coverage mask applied after alpha to coverage; all ones = no effect.
    u32 SampleMask;
    ...
};
```

`E_MATERIAL_FLAG` gets `EMF_CONSERVATIVE_RASTER` so `setFlag()`/`getFlag()` and the scene node
`setMaterialFlag()` reach it like `EMF_WIREFRAME`. `LogicOp` and `SampleMask` are set directly,
as `BlendOperation` is.

### `SMaterialLayer.h`

```cpp
//! Section 6. Reduction mode of the filter: ETMINF_AVERAGE is the ordinary weighted filter.
enum E_TEXTURE_MINMAX_FILTER : u8 { ETMINF_AVERAGE = 0, ETMINF_MINIMUM, ETMINF_MAXIMUM };

class SMaterialLayer
{
    ...
    E_TEXTURE_MINMAX_FILTER MinMaxFilter : 2;   //!< needs EVDF_MINMAX_FILTER, else ignored
    //! Section 8. Lowest mip the sampler may touch, for tiled textures whose finer mips are not
    //! resident yet. 0 = no clamp. Fractional on tier 2 (per-sample clamp), whole mips elsewhere.
    f32 MinLod;
    ...
};
```

## `IVideoDriver.h`

### Pixel-stage UAVs (section 1)

The compute trio, for the pixel stage. Bindings persist across draws until unbound, and are
validated on each draw against the bound render target count (D3D11 shares the slot space:
`slot >= number of render targets`).

```cpp
//! Bind a compute buffer as a UAV of the pixel stage (register u<slot>).
/** buffer needs EHBF_COMPUTE_RAW/STRUCTURED/APPEND/CONSUME. 0 clears the slot. A slot below the
number of bound render targets is refused (logged) on every driver, for D3D11 parity. */
virtual bool bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer) { return false; }

//! Bind an addUAVTexture() texture as a UAV of the pixel stage (register u<slot>).
virtual bool bindPixelShaderTexture(u32 slot, ITexture* texture) { return false; }

//! Clear every pixel-stage UAV binding. Must precede any use of those resources as SRVs or
//! copy sources (the driver transitions them back here).
virtual void unbindPixelShaderResources() {}
```

`resetStructureCount()`, `copyStructureCount()`, `computeBarrier()`, `beginComputeReadback()` and
`tryReadComputeBuffer()` apply unchanged to buffers bound here: a per-pixel linked list is an
append buffer plus a head-pointer UAV texture, resolved by a second material that reads both as
SRVs. Rasterizer ordered views add nothing to this API: the shader declares
`RasterizerOrderedBuffer` / `RasterizerOrderedTexture2D` and the application checks
`EVDF_RASTERIZER_ORDERED_VIEWS` before choosing that shader.

### Predication (section 4)

Built on the occlusion queries that exist, so a node is the handle:

```cpp
//! Skip, on the GPU, every draw until endPredicatedDraws() if node's last occlusion query
//! returned zero. A node without a completed query draws normally. Not nestable.
virtual void beginPredicatedDraws(std::shared_ptr<scene::ISceneNode> node) {}
virtual void endPredicatedDraws() {}
```

### Timer queries (section 4)

Ids are application-chosen small integers, like the compute readback slots; results arrive a
frame or two later, like `getOcclusionQueryResult()`.

```cpp
//! Record a GPU timestamp pair around the draws between the two calls. Up to 64 ids per frame;
//! a nested pair is fine, an id used twice in a frame is refused (logged).
virtual void beginTimer(u32 id) {}
virtual void endTimer(u32 id) {}

//! Last completed result for id, in nanoseconds of GPU time. False while none has completed
//! (the first frames) or when the frequency was unreliable (D3D11 disjoint).
virtual bool getTimerResult(u32 id, u64& nanoseconds) const { return false; }

//! Optional: per-frame pipeline statistics, the same plumbing.
struct SPipelineStatistics
{
    u64 VerticesIn, PrimitivesIn, VertexShaderInvocations, GeometryShaderInvocations,
        RasterizedPrimitives, PixelShaderInvocations, ComputeShaderInvocations;
};
virtual bool getPipelineStatistics(SPipelineStatistics& out) const { return false; }
```

### Multiple viewports (section 6)

```cpp
//! Bind up to 16 viewports, each with a matching scissor equal to its rectangle, selected by
//! SV_ViewportArrayIndex in the geometry (or vertex) shader. setViewPort(rect) is the
//! one-element case and keeps working. More than one entry needs EVDF_MULTIPLE_VIEWPORTS.
virtual void setViewPorts(const core::array<core::rect<s32> >& areas) { if (areas.size()) setViewPort(areas[0]); }
```

### Tiled resources (section 8)

The one place a new object appears, because D3D11.2, D3D12 and Vulkan all have a physical page
pool separate from the resource. Declarations in a new `include/ITilePool.h`:

```cpp
namespace irr { namespace video {

//! Physical backing for tiled resources, in 64 KB tiles. Created by IVideoDriver::createTilePool().
class ITilePool : public virtual IReferenceCounted
{
public:
    virtual u32  getTileCount() const = 0;          //!< current capacity in tiles
    virtual bool resize(u32 tileCount) = 0;         //!< grow or shrink; shrinking below a mapped tile fails
    virtual u64  getTileSizeInBytes() const = 0;    //!< 65536 on every current API
};

//! One rectangular run of tiles of one subresource of a tiled texture, in tile coordinates.
struct STileRegion
{
    u32 MipLevel = 0;
    u32 ArraySlice = 0;
    u32 X = 0, Y = 0, Z = 0;          //!< first tile
    u32 Width = 1, Height = 1, Depth = 1;
};

//! What the driver reports about a tiled texture's layout.
struct STileShape
{
    u32 TexelsWide, TexelsHigh, TexelsDeep;   //!< texels per tile at mip 0 (e.g. 128x128x1 for BC-less RGBA8)
    u32 TilesWide, TilesHigh, TilesDeep;      //!< tiles across mip 0
    u32 MipTailStart;                         //!< first mip stored packed; those map as one unit
    u32 MipTailTiles;                         //!< tiles the packed tail occupies
    u32 TotalTiles;
};

} }
```

And on `IVideoDriver`:

```cpp
//! Section 8. All of these need EVDF_TILED_RESOURCES; the tier is getDriverAttributes()
//! "TiledResourcesTier". Tier 2 guarantees unmapped tiles read zero and
//! CheckAccessFullyMapped() works in the shader; tier 1 makes such reads undefined.

virtual ITilePool* createTilePool(u32 tileCount) { return 0; }

//! A texture whose tiles are unmapped until updateTileMappings(). Sampled like any other; a
//! render target when isRenderTarget is set (tier 2+). Mip levels 0 = full chain.
virtual ITexture* addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
    ECOLOR_FORMAT format, u32 mipLevels = 0, u32 arraySlices = 1, bool isRenderTarget = false) { return 0; }

virtual bool getTileShape(const ITexture* texture, STileShape& out) const { return false; }

//! Map regions[i] to consecutive tiles of pool starting at poolTileIndices[i], or unmap them when
//! pool is 0.
virtual bool updateTileMappings(ITexture* texture, const STileRegion* regions, u32 regionCount,
    ITilePool* pool, const u32* poolTileIndices) { return false; }

//! Upload one region's texels: regionTileCount * tileSizeInBytes bytes, tile after tile in the
//! region's row-major order, each tile a tightly packed TexelsWide x TexelsHigh block.
virtual bool updateTiles(ITexture* texture, const STileRegion& region, const void* data) { return false; }
```

What the implementation does with it, on the three drivers alike:

- **Textures only.** Tiled buffers (`EHBF_TILED`) were in the plan and are not implemented: the
  streaming consumer the plan waits for is a texture atlas, and a tiled buffer has no shape to
  report. The declaration set above is complete.
- **The pool is reference-counted by its mappings.** A texture that maps into a pool grabs it;
  dropping the pool early is safe. `resize()` refuses to shrink under a tile that is still mapped
  (returns false, logged). On D3D12 and Vulkan a pool is a list of heaps / memory blocks, so
  growing appends a block and shrinking only frees whole trailing blocks; D3D11 resizes its tile
  pool buffer in place.
- **Packed mips map but do not upload.** A region at `MipLevel == MipTailStart` addresses the
  tail linearly (`X` .. `X + Width` of `MipTailTiles`) in `updateTileMappings()`; `updateTiles()`
  refuses it, because no API defines a per-tile layout for the tail. Write those levels through
  `lock()` or a copy. On Vulkan an array whose layers share one tail (`SINGLE_MIPTAIL`) addresses
  it through `ArraySlice` 0.
- **Ordering.** A mapping or an upload takes effect after the draws issued so far and before the
  ones that follow, inside a scene as well. D3D12 and Vulkan submit what the scene recorded before
  a change of mapping; Vulkan also waits for the GPU on both sides of it, so pass the regions of a
  frame in one call there.
- **Aliasing.** A pool tile keeps its texels when it is mapped somewhere else, and
  `updateTileMappings()` with a pool issues the barrier that makes them visible to a texture of the
  same size and format. Writing through one mapping and reading through another that both already
  exist is not covered: no call tells the driver about it.
- **D3D11 quirk, handled.** Unmapping with a null tile pool made the AMD driver drop every
  mapping of the resource; the driver now issues NULL ranges against a pool the texture maps into.
- **Formats.** Any colour format the driver's texture path knows; depth formats are refused.
  `isRenderTarget` needs D3D12 resource heap tier 2 (warned otherwise) and D3D tier 2.
- **Threading.** Call the five entry points on the driver that created the texture, from the thread
  whose turn it is in the scene (see `IVideoDriver::beginScene()`). A deferred context does not record a mapping or an upload: both take effect at once, on
  the immediate driver.

The engine-side residency manager (feedback, budget, streaming source) from the plan sits above
this, in `scene/` or a helper, and is not part of the driver interface.

### sRGB and HDR swapchains (section 7)

No driver call; a creation parameter, since a swapchain format is fixed at creation:

```cpp
// SIrrCreationParameters.h
enum E_SWAPCHAIN_COLOR_SPACE : u8
{
    ESCS_SRGB_NONLINEAR = 0,  //!< today's 8-bit back buffer
    ESCS_SRGB_LINEAR,         //!< 8-bit *_SRGB back buffer: the driver linearizes on write
    ESCS_SCRGB_LINEAR,        //!< R16G16B16A16_FLOAT, linear, values above 1 allowed
    ESCS_HDR10_ST2084         //!< R10G10B10A2, PQ transfer, Rec.2020
};
E_SWAPCHAIN_COLOR_SPACE ColorSpace = ESCS_SRGB_NONLINEAR;
```

Reported back through `getDriverAttributes()` "SwapchainColorSpace" with the value actually
obtained (a driver falls back to `ESCS_SRGB_NONLINEAR` and warns when the display or the API
refuses). `HandleSRGB` keeps its current meaning for textures.

As implemented:

- `ESCS_SRGB_LINEAR` keeps the 8-bit UNORM swapchain buffer on D3D11 and D3D12 (a flip-model
  swapchain refuses an `_SRGB` buffer) and puts the encoding on the back buffer's render target
  view; clears and draws are encoded on write, a screenshot returns the encoded bytes. Vulkan
  picks the `B8G8R8A8_SRGB` surface format. The parity check clears to 128 and reads back 188 on
  the drivers that implement it.
- `ESCS_SCRGB_LINEAR` is an `R16G16B16A16_FLOAT` swapchain with
  `DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709` (`SetColorSpace1` after `CheckColorSpaceSupport`),
  `ESCS_HDR10_ST2084` an `R10G10B10A2_UNORM` one with `G2084_NONE_P2020`. The colour space is
  declared again after every resize. When DXGI refuses it, at creation or later, the swapchain goes
  back to a real 8-bit buffer (DXGI reads a float one as linear, so sRGB values would show wrong)
  and the attribute reports `ESCS_SRGB_NONLINEAR`, with one warning in the log.
- `IVideoDriver::setSwapchainColorSpace()` changes it on a running device, through the same path as a
  resize: at once between two scenes, in `endScene()` when a scene is open. A refused change keeps the
  previous space. `getSwapchainColorSpace()` and the attribute give the space in use; choose the output
  encoding from them after every change and resize, never from what was asked for.
- The back buffer is never multisampled, since a flip-model swapchain cannot be. `AntiAlias` above 1
  used to make D3D11 device creation fail; it now logs a warning and only affects materials.
- Vulkan is expected to ask the surface for `R16G16B16A16_SFLOAT` + `EXTENDED_SRGB_LINEAR_EXT` /
  `A2B10G10R10_UNORM_PACK32` + `HDR10_ST2084_EXT` (`VK_EXT_swapchain_colorspace`) with the same
  fallback and attribute.
- Only the back buffer changes format. A render target created without one is still 8-bit.
- `createScreenShot()` converts an HDR back buffer to SDR: the display's SDR white level becomes 255
  and highlights clip. Asked for `ECF_A16B16G16R16F` on scRGB it returns the raw float values.

**What the display can do.** `IVideoDriver::getDisplayColorInfo(SDisplayColorInfo&)`, for the monitor
showing the window: `HdrSupported` (display and connection can do HDR), `HdrActive` (HDR is switched on
in Windows), the luminance range, and `SdrWhiteLuminance`. The swapchain's colour space says what the
swapchain accepted, which is not the same thing: Windows takes HDR swapchains on an SDR desktop too and
clips them. Offer HDR when `HdrSupported`, use it when `HdrActive`.
It can be called every frame: the answer is kept, and Windows is asked again when the window is on another
monitor or the display setup changed (switching HDR included), and once a second for the rest, so a new SDR
white level can take up to a second to show.

**What the application draws.** The driver does not encode: whatever is drawn into the back buffer,
2D images and the GUI included, has to be in the space obtained. The usual arrangement is to render
everything in linear Rec.709 to a float target and finish with one full-screen pass. With `c`
linear and 1.0 = paper white (`SdrWhiteLuminance` is the natural choice, in nits):

```hlsl
// ESCS_SCRGB_LINEAR: 1.0 is 80 nits
return float4(c * PaperWhiteNits / 80.0, 1.0);

// ESCS_HDR10_ST2084
static const float3x3 Rec709ToRec2020 = { 0.627404, 0.329283, 0.043313,
                                          0.069097, 0.919540, 0.011362,
                                          0.016391, 0.088013, 0.895595 };
float3 nitsToPQ(float3 nits)
{
    float3 y = pow(saturate(nits / 10000.0), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}
return float4(nitsToPQ(mul(Rec709ToRec2020, c) * PaperWhiteNits), 1.0);
```

Tone map to `MaxLuminance` before that step; it is 0 when the display does not report it. Alpha
blending in a PQ back buffer is wrong, since the values are not linear.

### Shader model 6 (section 5)

Opt-in, so existing D3D12 shaders keep compiling through FXC exactly as today (DXC is stricter
and warns differently; switching compilers under a shipped shader set is not a change to make
silently):

```cpp
// SIrrCreationParameters.h
//! D3D12 only: compile user shaders with DXC as shader model 6 when dxcompiler.dll is present,
//! FXC/SM 5.1 otherwise. Off = FXC always, today's behaviour.
bool PreferShaderModel6 = false;
```

A shader that requires SM6 checks `EVDF_SHADER_MODEL_6`, which is only true when the flag is on
and the DLL loaded.

As implemented on D3D12: both `dxcompiler.dll` and `dxil.dll` have to load (the second signs the
DXIL; an unsigned blob is refused outside developer mode) and the device has to report SM 6.0,
otherwise a warning and FXC as before. With it on, every user stage (VS, PS, GS, HS, DS and the
compute shaders of `addComputeShader()`) compiles at `xs_6_0`, the requested SM 4/5 targets
ignored; built-in materials stay on FXC. The source is parsed as HLSL 2018 (`-HV 2018`, the
dialect closest to FXC's, so shaders written for SM 5 compile unchanged) with `IRR_SM6=1` defined,
so a source can opt into wave intrinsics behind an `#ifdef`. Reflection goes through
`IDxcUtils::CreateReflection` (D3DReflect cannot read DXIL) into the same cbuffer tables, and
`#include` resolves through the engine file system as with FXC. The parity test runs its whole
material matrix through this path with `PARITY_SM6=1`. Vulkan compiles HLSL through DXC already
and D3D11 never reports the capability.

## Deferred contexts (section 9)

The API exists. Three changes make it usable without touching driver-private headers:

1. **Move `IDeferredContext.h` into `include/`**, leaving a one-line forwarding header at the
   old path so code that includes it through a `source/Irrlicht` include path keeps building. It
   is the only public-facing header an application needs that lives in `source/Irrlicht/` (the
   parity test adds that directory to its include path for this reason).
2. **Put the render target on the interface**, so D3D12 and Vulkan users do not need the concrete
   class:

```cpp
class IDeferredContext
{
public:
    virtual void   execute(IVideoDriver* driver = nullptr) = 0;
    virtual void   beginRecording() = 0;
    virtual size_t pendingCommandCount() const = 0;
    virtual void   waitForCompletion() = 0;

    //! The texture a recording that binds no target of its own draws into, or 0 on a driver
    //! whose recording lands in the immediate frame (D3D11). Owned by the immediate driver's
    //! texture cache; valid to draw after execute() returned.
    virtual ITexture* getRenderTarget() const { return 0; }

    //! The size the recording's default target has; the value to size a user RTT to. 0x0 on
    //! a driver whose recording lands in the immediate frame.
    virtual core::dimension2d<u32> getRecordingSize() const { return core::dimension2d<u32>(0, 0); }
};
```

Both new methods have default bodies, so an `IDeferredContext` implementation outside the
engine keeps compiling.

```cpp
```

3. **Write the recorder contract down**, as a comment block on `IDeferredContext` and a section
   of the driver documentation. The rules the three implementations already follow:

   - Record from one thread at a time per context; `executeDeferredContext()` from the thread
     whose turn it is on the immediate driver.
   - The first thing a recording does is `setRenderTarget(<its RTT>)` (or nothing, to get the
     default target where one exists). This is what production D3D11 code does, and it is the
     only form that behaves identically on the three drivers.
   - Allowed from a recorder: every draw, `setMaterial()`, `setTransform()`, `setViewPort()`,
     `setRenderTarget()` with a render target texture, `getTexture()`/`getMaterialRenderer()`
     lookups (forwarded to the immediate driver), first use of a mesh buffer (hardware buffers
     are created through the immediate driver under a lock).
   - Refused (logged) from a recorder: occlusion queries, compute dispatches, stream output,
     `createDeferredContext()`, `beginScene()`/`endScene()` (no-ops), `OnResize()`, screenshots.
   - One texture is bound from one side per frame (both drivers track a single layout/state per
     resource); a texture the recording renders into is read by the immediate driver only after
     `executeDeferredContext()` returned.

Once the splice work of plan section 9.2 lands, a fourth rule replaces the second on D3D12 and
Vulkan: a recording that binds no target draws into the immediate frame at the execute point, as
D3D11 does today.

## Two examples, to see the shape

Order-independent transparency with a per-pixel linked list, on any driver reporting
`EVDF_PIXEL_SHADER_UAV`:

```cpp
// setup
auto heads = driver->addUAVTexture(screen, "oitHeads", video::ECF_R32_UINT);
auto nodes = new scene::CComputeBuffer(...);            // EHBF_COMPUTE_STRUCTURED | EHBF_COMPUTE_APPEND
video::SMaterial build;  build.MaterialType = oitBuildMaterial;  build.ColorMask = 0;  // no colour writes
video::SMaterial resolve; resolve.MaterialType = oitResolveMaterial;

// per frame
driver->resetStructureCount(nodes);
driver->bindPixelShaderTexture(1, heads);   // u1 (u0 is the single render target's slot on D3D11)
driver->bindPixelShaderBuffer(2, nodes);    // u2
driver->setMaterial(build);
for (auto& mb : transparentBuffers) driver->drawMeshBuffer(mb);
driver->unbindPixelShaderResources();       // back to SRV state
resolve.setTexture(0, heads);               // nodes bound as t# through the material's SRV slots
driver->setMaterial(resolve);
driver->draw2DImage(fullscreenQuad ...);
```

A tiled terrain atlas streaming a few tiles per frame:

```cpp
video::STileShape shape;
video::ITexture* atlas = driver->addTiledTexture({16384, 16384}, "terrain", video::ECF_DXT1);
driver->getTileShape(atlas, shape);
video::ITilePool* pool = driver->createTilePool(512);          // 32 MB resident

// per frame, from the residency manager's decisions
video::STileRegion region; region.MipLevel = mip; region.X = tx; region.Y = ty;
u32 poolIndex = allocator.take();
driver->updateTileMappings(atlas, &region, 1, pool, &poolIndex);
driver->updateTiles(atlas, region, source.readTile(mip, tx, ty));
terrainMaterial.TextureLayer[0].MinLod = (f32)coarsestResidentMip;   // tier 1 safety, tier 2 refinement
```

## Is it additive?

Source-compatible and default-preserving, yes: every enum value is appended, every new virtual
has a default body, every new field defaults to the current behaviour, and no existing signature
changes. Three things stop short of "purely" and are worth knowing before it is built:

- **Binary layout changes.** `SMaterial`, `SMaterialLayer` and `SIrrlichtCreationParameters`
  grow, and `IVideoDriver` / `IDeferredContext` gain vtable entries. Anything compiled against
  the old headers and linked to the new DLL without a rebuild (a plugin, a tool built earlier)
  breaks. A full rebuild of the application is required; that is already true of every engine
  update in this repository.
- **The three structs have hand-written copy and compare code.** `SMaterial` and
  `SMaterialLayer` copy field by field in their constructors, `operator=` and `operator!=`, and
  `CNullDriver::createAttributesFromMaterial()` / `fillMaterialStructureFromAttributes()`
  serialize them; `SIrrlichtCreationParameters::operator=` copies field by field too. A new
  field missed in `operator!=` is the dangerous case: the drivers use it to decide whether to
  re-apply state, so a material toggling only `LogicOp` would not be noticed. Each field lands
  with all five sites in one change; old scene files load unchanged because the attribute
  readers skip absent keys.
- **One future behaviour change is deliberate.** When the splice of plan section 9.2 lands, a
  D3D12 or Vulkan recording that binds no render target will draw into the immediate frame at
  the execute point (D3D11's behaviour) instead of into the context's default target. Code that
  relies on `getRenderTarget()` today would need to bind a target explicitly, which is the rule
  the contract above already asks for.

Two items were changed in this document to keep the rest additive: shader model 6 on D3D12 is
opt-in (`PreferShaderModel6`), not automatic when the DLL is present, and the two methods added
to `IDeferredContext` have default bodies. The header move keeps a forwarding stub.

## What is deliberately not exposed

- Raw API objects (`ID3D11Device3*`, `VkPipeline`): the drivers keep them private, as today.
- Per-draw root constants / push constants: user materials already have constant setters; a
  faster path is an internal optimization, not an interface.
- Bundles / secondary command buffers as an application object: plan item 9.3.5 would use them
  under `IMeshSceneNode` static flags, not through a public handle.
