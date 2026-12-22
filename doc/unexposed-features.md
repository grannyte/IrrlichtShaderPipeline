# D3D11, D3D12 and Vulkan features the engine does not expose

Inventory of 2026-12-22, `Scenenodes_shared_ptr` at `78a62041`. Made by reading the public headers and
the three drivers; nothing was run. Section 1 was updated after the port it mentions. Formats and
compressed families are covered in more depth by `texture-formats.md`.

"Exposed" means reachable through the public headers. A feature a user shader can use without any
engine call (wave intrinsics with shader model 6, clip distances, `CheckAccessFullyMapped`) counts as
exposed on the drivers whose compiler and device setup allow it.

In the API columns: **yes** = the API has it, **opt** = optional, depends on the device or an
extension, **no** = the API does not have it.

## 1. Declared in the interface, wrong or partial in a driver

Pixel-stage UAVs, predication, timers by id, pipeline statistics and tiled resources were declared but
missing in one or more drivers when this inventory was made. They have since been ported to all three, see
`d3d11-feature-api.md`. Tiled resources on Vulkan have only run over an emulation of sparse images, not
on a real driver that has them.

Several capability flags did not match the drivers either. They have been corrected, and
`tests/driverChecks` compares them with what each driver does. The current values and the reason behind
every "no" are in `driver-capabilities.md`. Two gaps remain behind them:

| Where | Problem |
|---|---|
| D3D11 `SMaterial::BlendOperation`, `BlendFactor` | Read by no renderer, so `EVDF_BLEND_OPERATIONS` and `EVDF_BLEND_SEPARATE` are false. D3D12 and Vulkan apply both |
| Vulkan `EVDF_SHADER_MODEL_6` | False. HLSL is compiled for `vulkan1.0`, and wave intrinsics need 1.1 |

Partly exposed, or different from one driver to the next:

| Feature | State |
|---|---|
| Structured/raw buffers read by a graphics shader | Vulkan only, through `bindComputeBuffer(slot, buffer, EHBT_SHADER_RESOURCE)`. On D3D11 and D3D12 the graphics `t#` slots take textures only |
| Layered rendering (`SV_RenderTargetArrayIndex`) | D3D11 and D3D12 bind every slice. Vulkan renders with `layerCount = 1` |
| Instance step rate | `setInstanceDataStepRate()` takes a rate, but the D3D drivers always use 1 and Vulkan has no divisor extension enabled |
| `regenerateMipMapLevels()` after a lock | Does nothing on D3D11 for a 32-bit color texture that is not a render target: its mips were built on the CPU at creation. D3D12 and Vulkan rebuild them |
| Deferred context drawing into the current frame | D3D11 only |
| Multisampled render target arrays | D3D12 and Vulkan warn and create a single-sample array. D3D11 creates a multisampled one that only a `Texture2DMSArray` can read |

## 2. Missing from the interface, available on all three APIs

### Output and depth-stencil state

| Feature | D3D11 | D3D12 | Vulkan | Today |
|---|---|---|---|---|
| Stencil test: function, operations, masks, reference | yes | yes | yes | Only used internally for shadow volumes |
| Blend constant (`BLEND_FACTOR`) | yes | yes | yes | No such `EBF_*` value |
| Separate blend operation for alpha | yes | yes | yes | One operation for both; the factors can differ |
| Read-only depth (test and sample the same buffer) | yes | yes | yes | Depth views are always writable |
| Dual-source blend, logic op, sample mask, alpha to coverage | yes | yes | yes | Exposed |

### Rasterizer

| Feature | D3D11 | D3D12 | Vulkan | Today |
|---|---|---|---|---|
| Free depth bias, slope and clamp values | yes | yes | yes | 0 to 7, slope fixed at 1 or -1, no clamp |
| Depth clip off / depth clamp | yes | yes | opt | Always clips |
| Scissor rectangle independent of the viewport | yes | yes | yes | Always equal to the viewport |
| Viewport depth range | yes | yes | yes | Always 0 to 1 |
| Rasterizing with more samples than the target has | yes | yes | opt | `ForcedSampleCount` is always 0 |

### Geometry and draws

| Feature | D3D11 | D3D12 | Vulkan | Today |
|---|---|---|---|---|
| Drawing part of a mesh buffer (first index, base vertex, first instance) | yes | yes | yes | Offsets are always 0 |
| Indirect draw without an index buffer | yes | yes | yes | Only `drawMeshBufferInstancedIndirect()` (indexed) |
| Patches of other than 3 control points | yes | yes | yes | Fixed at 3 |
| Primitives with adjacency | yes | yes | yes | No such `EPT_*` value |
| Several stream-output buffers or streams | yes | yes | opt | One buffer, stream 0 |
| Stream-output statistics and overflow queries | yes | yes | opt | None |
| Vertex formats: half float, 10:10:10:2, normalized 16 bit, integer 8 bit | yes | yes | yes | 8-bit is always normalized, 16-bit always integer |

### Textures, views and samplers

| Feature | D3D11 | D3D12 | Vulkan | Today |
|---|---|---|---|---|
| Rendering into a chosen mip level | yes | yes | yes | Mip 0 only; slices through `setRenderTargetSlice()` |
| Rendering into a 3D texture | yes | yes | yes | 3D textures are load or compute-write only |
| Views of a mip or slice range, or in another format | yes | yes | yes | A texture has one view |
| Reading single samples of a multisampled target (`Texture2DMS`) | yes | yes | yes | Only the resolved copy can be sampled |
| Updating or copying a rectangle | yes | yes | yes | `lock()` maps a whole level, `copyTexture()` copies a whole texture |
| Locking a given array slice | yes | yes | yes | `lock()` has no slice parameter |
| Texture readback without a stall | yes | yes | yes | Compute buffers only (`beginComputeReadback`) |
| 1D textures | yes | yes | yes | `ETT_1D` exists, no driver creates one |
| Address mode for W | yes | yes | yes | Always wraps |
| Highest mip the sampler may use (`MaxLOD`) | yes | yes | yes | Only `MinLod` |
| More than 16 textures per material | yes | yes | yes | `_IRR_MATERIAL_MAX_TEXTURES_` |
| Typed buffers | yes | yes | yes | Raw and structured only |

Formats without an `ECF_*` value: every UINT/SINT format, `R10G10B10A2`, `R11G11B10_FLOAT`,
`R9G9B9E5`, `R16G16B16A16_UNORM/SNORM`, and sRGB for uncompressed textures. The example in
`d3d11-feature-api.md` uses `ECF_R32_UINT`, which does not exist. Atomics on a UAV texture need it.

### Presentation

| Feature | D3D11 | D3D12 | Vulkan | Today |
|---|---|---|---|---|
| HDR metadata of the content | yes | yes | opt | Color space only |
| Frame latency limit / waitable swapchain | yes | yes | opt | Tearing with vsync off is handled |
| Stereo swapchain | yes | yes | opt | `Stereobuffer` is ignored |
| Sharing textures with another device or process | yes | yes | opt | None |

## 3. Missing from the interface, D3D12 and Vulkan only

| Feature | D3D12 | Vulkan | Note |
|---|---|---|---|
| Async compute queue, copy queue | yes | opt | Both drivers use one graphics queue |
| Multi-draw indirect, with a GPU-written count | yes | opt | `ExecuteIndirect` is called with a count of 1 |
| Bindless resources | opt | opt | Needs a new root signature / descriptor indexing |
| Mesh and amplification/task shaders | opt | opt | |
| Ray tracing: pipelines and inline ray queries | opt | opt | |
| Variable rate shading | opt | opt | |
| Depth bounds test | opt | opt | |
| Programmable sample positions | opt | opt | |
| Rendering several views in one draw (view instancing, multiview) | opt | opt | Shadow cascades, cube maps, VR |
| Memory budget and residency priority | yes | opt | |
| Resource aliasing (transient targets sharing memory) | yes | yes | |
| CPU-visible video memory for uploads | opt | opt | |
| Application-visible fences / timeline semaphores | yes | opt | |
| Cooperative vectors / matrices | opt | opt | |
| 16-bit types in user shaders | opt | opt | Works on D3D12 with `PreferShaderModel6`; Vulkan enables `shaderInt16` only |

## 4. One API only

**D3D11**
- Dynamic shader linkage (class instances). Obsolete, not worth adding.

**D3D12**
- Shader models above 6.6: the driver's probe starts at 6.6.
- Sampler feedback.
- Work graphs.
- Bundles, render passes, enhanced barriers, DRED crash data: internal matters, no public API needed.

**Vulkan**
- Specialization constants.
- Wide and stippled lines through `VK_EXT_line_rasterization`. `wideLines` is enabled.
- Descriptor buffers, shader objects, extended dynamic state: internal.

Video decode/encode and protected content exist in all three families and are not covered here.

## 5. Suggested order

1. Capability reports of section 1: done.
2. Buffers readable from graphics shaders on D3D11 and D3D12. Vulkan already has it, and GPU-driven
   instancing and per-pixel lists depend on it.
3. Stencil state, scissor, read-only depth and free depth bias: small, on every API, and common in
   ordinary rendering code.
4. UINT/SINT and packed formats, starting with `R32_UINT`.
5. Mip and slice targets, Vulkan layered rendering, partial texture updates and async texture readback.
6. Draw ranges and multi-draw indirect, then async compute.
7. Bindless, mesh shaders, ray tracing and variable rate shading: large, and they need a use first.
