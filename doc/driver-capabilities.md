# Capability flags of the D3D11, D3D12 and Vulkan drivers

What `IVideoDriver::queryFeature()` answers for every `EVDF_*` value. `disableFeature()` turns any of them
off. `driverChecks.exe <driver> capabilities` prints the values on the current machine and, for the flags
marked "probed", fails when the answer differs from what the driver does.

- **yes** / **no**: always
- **level**: from this Direct3D feature level on
- **device**: depends on the GPU, its driver or an optional extension
- **build with**: depends on the shader compiler the engine was built with

| Flag | D3D11 | D3D12 | Vulkan | Probed |
|---|---|---|---|---|
| `RENDER_TO_TARGET` | yes | yes | yes | yes |
| `HARDWARE_TL` | yes | yes | yes |  |
| `MULTITEXTURE` | yes | yes | yes |  |
| `BILINEAR_FILTER` | yes | yes | yes |  |
| `MIP_MAP` | yes | yes | yes | yes |
| `MIP_MAP_AUTO_UPDATE` | yes | yes | yes | yes |
| `STENCIL_BUFFER` | if `Stencilbuffer` was asked for | yes | if the depth format has one |  |
| `VERTEX_SHADER_1_1` | yes | yes | build with DXC | yes |
| `VERTEX_SHADER_2_0` | yes | yes | build with DXC | yes |
| `VERTEX_SHADER_3_0` | yes | yes | build with DXC | yes |
| `PIXEL_SHADER_1_1` | yes | yes | build with DXC | yes |
| `PIXEL_SHADER_1_2` | yes | yes | build with DXC | yes |
| `PIXEL_SHADER_1_3` | yes | yes | build with DXC | yes |
| `PIXEL_SHADER_1_4` | yes | yes | build with DXC | yes |
| `PIXEL_SHADER_2_0` | yes | yes | build with DXC | yes |
| `PIXEL_SHADER_3_0` | yes | yes | build with DXC | yes |
| `ARB_VERTEX_PROGRAM_1` | no | no | no |  |
| `ARB_FRAGMENT_PROGRAM_1` | no | no | no |  |
| `ARB_GLSL` | no | no | build with glslang |  |
| `HLSL` | yes | yes | build with DXC | yes |
| `TEXTURE_NSQUARE` | yes | yes | yes | yes |
| `TEXTURE_NPOT` | yes | yes | yes | yes |
| `TEXTURE_ARRAY` | yes | yes | yes | yes |
| `FRAMEBUFFER_OBJECT` | yes | yes | yes |  |
| `VERTEX_BUFFER_OBJECT` | yes | yes | yes |  |
| `ALPHA_TO_COVERAGE` | yes | yes | yes |  |
| `COLOR_MASK` | yes | yes | yes |  |
| `MULTIPLE_RENDER_TARGETS` | hardware device only | yes | yes |  |
| `MRT_BLEND` | yes | yes | device | by the `state` run |
| `MRT_COLOR_MASK` | yes | yes | device |  |
| `MRT_BLEND_FUNC` | yes | yes | device |  |
| `GEOMETRY_SHADER` | level 10.0 | yes | device | yes |
| `OCCLUSION_QUERY` | yes | yes | device |  |
| `POLYGON_OFFSET` | yes | yes | yes | yes |
| `BLEND_OPERATIONS` | yes | yes | yes | yes |
| `BLEND_SEPARATE` | yes | yes | yes | yes |
| `TEXTURE_MATRIX` | no | no | no |  |
| `TEXTURE_COMPRESSED_DXT` | yes | yes | yes | yes |
| `VERTEX_SHADER_4_0` | level 10.0 | yes | build with DXC | yes |
| `PIXEL_SHADER_4_0` | level 10.0 | yes | build with DXC | yes |
| `GEOMETRY_SHADER_4_0` | level 10.0 | yes | device | yes |
| `COMPUTING_SHADER_4_0` | device | yes | device | yes |
| `VERTEX_SHADER_4_1` | level 10.1 | yes | build with DXC | yes |
| `PIXEL_SHADER_4_1` | level 10.1 | yes | build with DXC | yes |
| `GEOMETRY_SHADER_4_1` | level 10.1 | yes | device |  |
| `COMPUTING_SHADER_4_1` | device | yes | device | yes |
| `VERTEX_SHADER_5_0` | level 11.0 | yes | build with DXC | yes |
| `PIXEL_SHADER_5_0` | level 11.0 | yes | build with DXC | yes |
| `GEOMETRY_SHADER_5_0` | level 11.0 | yes | device |  |
| `COMPUTING_SHADER_5_0` | level 11.0 | yes | device | yes |
| `TEXTURE_MULTISAMPLING` | yes | yes | yes |  |
| `BOUND_COMPUTE_PIPELINE` | level 11.0 | yes | device | yes |
| `PIXEL_SHADER_UAV` | level 11.0 | yes | device | yes |
| `RASTERIZER_ORDERED_VIEWS` | device | device | device |  |
| `DUAL_SOURCE_BLEND` | level 10.0 | yes | device |  |
| `LOGIC_OP` | device | device | device |  |
| `CONSERVATIVE_RASTERIZATION` | device | device | device |  |
| `PIXEL_SHADER_STENCIL_REF` | device | device | device |  |
| `PREDICATION` | yes | yes | device |  |
| `TIMER_QUERY` | immediate driver | immediate driver, device | immediate driver, device |  |
| `SHADER_MODEL_6` | no | if `PreferShaderModel6` was asked for, device | if `PreferShaderModel6` was asked for, device | by the `devices` run |
| `MULTIPLE_VIEWPORTS` | level 10.0 | yes | device |  |
| `MINMAX_FILTER` | device | yes | device |  |
| `TILED_RESOURCES` | device | device | device | yes |
| `NATIVE_DEFERRED_CONTEXT` | if `DriverMultithreaded` was asked for | yes | yes |  |
| `GPU_TIMER` | yes | device | device |  |
| `STENCIL_STATE` | yes | yes | yes | by the `state` run |
| `DEPTH_CLAMP` | level 10.0 | yes | device | by the `state` run |
| `SCISSOR` | yes | yes | yes | by the `state` run |
| `DRAW_RANGE` | level 10.0 | yes | device | by the `draws` run |
| `INSTANCE_STEP_RATE` | level 10.0 | yes | device | by the `draws` run |
| `TESSELLATION` | level 11.0 | yes | device | by the `draws` run |
| `STREAM_OUTPUT_BUFFERS` | level 11.0 | yes | device | by the `draws` run |
| `MULTI_DRAW_INDIRECT` | level 11.0 | yes | device | by the `draws` run |
| `INDIRECT_COUNT` | no | yes | device | by the `draws` run |
| `GRAPHICS_BUFFERS` | level 11.0 | yes | yes | yes, and by the `buffers` run |
| `TYPED_BUFFERS` | level 11.0 | yes | device | yes, and by the `buffers` run |
| `TEXTURE_REGIONS` | yes | yes | yes | yes, and by the `transfers` run |
| `VIDEO_MEMORY_INFO` | yes | yes | device | by the `sharing` run |
| `SHARED_TEXTURES` | immediate driver, Windows 10 | immediate driver | immediate driver, device | by the `sharing` run |
| `HDR_METADATA` | immediate driver | immediate driver | immediate driver, device | by the `presentation` run |
| `FRAME_LATENCY` | immediate driver | immediate driver | immediate driver | by the `presentation` run |
| `DEPTH_BOUNDS` | no | device | device | yes, and by the `raster` run |
| `VARIABLE_RATE_SHADING` | no | device | device | by the `raster` run |
| `SAMPLE_POSITIONS` | no | device | device | by the `raster` run |
| `SHADER_16BIT_TYPES` | no | with `SHADER_MODEL_6`, device | with `SHADER_MODEL_6`, device | by the `devices` run |
| `FENCES` | yes | yes | yes | by the `queues` run |
| `ASYNC_COMPUTE` | no | yes | device | by the `queues` run |
| `RENDER_PASS` | yes | yes | yes | by the `renderpass` run |
| `LAYERED_RENDERING` | level 10.0 | yes | device | by the `renderpass` run |
| `LAYER_FROM_VERTEX_SHADER` | device | device | device | by the `renderpass` run |
| `READ_ONLY_DEPTH` | level 11.0 | yes | yes | by the `renderpass` run |
| `MULTIVIEW` | no | with `SHADER_MODEL_6`, device | with `SHADER_MODEL_6`, device | by the `views` run |
| `SHADING_RATE_IMAGE` | no | device | device | by the `views` run |
| `TEXTURE_VIEWS` | yes | yes | yes | by the `renderpass` run |
| `MULTISAMPLE_TEXTURES` | level 10.1 | yes | yes | by the `renderpass` run |
| `TRANSIENT_TARGETS` | no | yes | yes | yes |
| `MESH_SHADER` | no | with `SHADER_MODEL_6`, device | with `SHADER_MODEL_6`, device | by the `mesh` run |
| `BINDLESS` | no | device | device | yes, and by the `bindless` run |
| `RAY_QUERY` | no | with `SHADER_MODEL_6`, device | with `SHADER_MODEL_6`, device | by the `ray` run |
| `RAY_TRACING_PIPELINE` | no | with `RAY_QUERY` | with `RAY_QUERY`, device | by the `raypipe` run |

## Why a flag is "no"

- `ARB_VERTEX_PROGRAM_1`, `ARB_FRAGMENT_PROGRAM_1`: OpenGL assembly programs.
- `ARB_GLSL`: the D3D drivers have no GLSL compiler.
- `TEXTURE_MATRIX`: none of the built-in shaders applies the texture matrix of a material.
- `INDIRECT_COUNT` on D3D11: the API has no draw that reads its count from a buffer.
- `DEPTH_BOUNDS`, `VARIABLE_RATE_SHADING`, `SAMPLE_POSITIONS` on D3D11: only through vendor extensions.
- `SHADER_MODEL_6`, `MESH_SHADER`, `RAY_QUERY` and `RAY_TRACING_PIPELINE` on D3D11: the API stops at shader model 5.0.
- `BINDLESS` on D3D11: a shader has 128 texture registers and the draw says what is in them.

## What some flags mean

- Shader models below 4.0 are compiled as 5.0 by the D3D drivers. Compute 4.0 and 4.1 are compiled as 5.0 by
  D3D12. Vulkan compiles all HLSL the same way whatever the target says.
- `MIP_MAP_AUTO_UPDATE`: `regenerateMipMapLevels()` builds the levels on the GPU, of a render target or of a
  texture changed through `lock()`. Not for compressed formats.
- `TEXTURE_COMPRESSED_DXT`: from `.dds` files. D3D11 can't make a compressed texture from an `IImage` that holds
  bare blocks.
- `POLYGON_OFFSET`: `EPO_FRONT` pulls towards the viewer and `EPO_BACK` pushes away, for reversed depth
  (`ECFN_GREATER`, the engine's default) and for normal depth (`ECFN_LESS`, `ECFN_LESSEQUAL`).
  `PolygonOffsetDepthBias` and `PolygonOffsetSlopeScale` take any value and replace the two older fields when
  one of them is set: positive is away from the viewer in both cases. `PolygonOffsetClamp` needs a device
  feature on Vulkan and is ignored without it.
- `BLEND_OPERATIONS`, `BLEND_SEPARATE`: `SMaterial::BlendOperation` together with `BlendFactor`. With a
  `BlendFactor` of 0 the material type keeps its own blending. The packed factors include the constant ones
  (`EBF_CONSTANT`, the color is `SMaterial::BlendConstant`) and may name another operation for the alpha channel.
- `STENCIL_STATE`: `SMaterial::Stencil`, on a target whose depth buffer has a stencil plane. The scene manager's
  stencil shadows use the same plane.
- `MRT_BLEND`, `MRT_BLEND_FUNC`: `SMaterial::setTargetBlend()`, so that materials drawn into the same targets
  can each blend differently. A target the material doesn't set follows target 0, or its `IRenderTarget` entry
  after `setPerTargetBlend(true)`. `LogicOp` replaces all blending.
- `MRT_COLOR_MASK`: `SMaterial::setTargetColorMask()`, on top of `ColorMask` and the mask of the render pass. On D3D11
  and D3D12 a material with different masks for the bound targets can't have a `LogicOp`: it is ignored.
- `DEPTH_CLAMP`: `SMaterial::DepthClamp`.
- `GRAPHICS_BUFFERS`: `bindGraphicsBuffer()`, for `StructuredBuffer`, `ByteAddressBuffer` and `Buffer<T>` in the
  five graphics stages.
- `TYPED_BUFFERS`: `IComputeBuffer::setElementFormat()`, for `Buffer<T>` and `RWBuffer<T>` in compute and graphics
  shaders. Vulkan needs storage images without a format in the shader. Without them the format is the one that the
  shader declares, 32 bit per channel for a plain `Buffer<float4>`.
- `SCISSOR`: `setScissorRects()` and `setViewPortRanges()`. Both last until the next viewport or render target.
- `DRAW_RANGE`: `drawMeshBufferRange()`. On Vulkan it needs `shaderDrawParameters`, with which HLSL is compiled so
  that `SV_VertexID` and `SV_InstanceID` leave out the first vertex, base vertex and first instance as on D3D.
- `INSTANCE_STEP_RATE`: `setInstanceDataStepRate()` with more than one instance per record. On Vulkan it needs the
  vertex attribute divisor. Without it a draw with a higher rate is refused.
- `TESSELLATION`: hull and domain shaders, and `EPT_PATCHES_1` to `EPT_PATCHES_32`.
- `STREAM_OUTPUT_BUFFERS`: `setStreamOutputBuffers()` and `getStreamOutputResult()`, with 4 buffers and 4 streams.
  `setStreamOutputBuffer()` works without it.
- `MULTI_DRAW_INDIRECT`: `drawMeshBufferIndirect()`. On D3D11 a loop over the draws on the CPU.
- `INDIRECT_COUNT`: `SIndirectDraw::Count`.
- `TEXTURE_REGIONS`: `updateTextureRegion()`, `copyTextureRegion()`, `beginTextureReadback()` and `tryReadTexture()`.
  Not for depth and multisampled textures. A copy needs the same format on both sides, and an `ECF_A8R8G8B8`
  render target or UAV texture holds its bytes as RGBA where a plain texture has BGRA, so there is no copy between them.
  Deferred contexts do all but `tryReadTexture()`.
- `VIDEO_MEMORY_INFO`: `getVideoMemoryInfo()`, the memory of the card. An application can use it to pick texture sizes; the
  drivers don't act on it.
- `SHARED_TEXTURES`: `addSharedTexture()` and its three companions. The devices have to be on one graphics card. Direct3D 11 and
  12 open each other's textures; Vulkan opens those of all three, but nothing else opens a Vulkan one. Vulkan needs
  `VK_KHR_external_memory_win32`, `VK_KHR_external_semaphore_win32` and timeline semaphores, which llvmpipe does not have.
- `HDR_METADATA`: `setHDRMetadata()`, while the swapchain is a HDR one. Tested on D3D, where the calls
  succeed. The Vulkan call needs a HDR surface, which neither driver at hand offers, and what a HDR screen makes of the values
  was never looked at.
- `FRAME_LATENCY`: `setMaxFrameLatency()` and `waitForNextFrame()`. The D3D drivers replace the swapchain with a waitable
  one, which counts a frame until it is shown. Vulkan waits for the GPU to finish the frame; frames that wait for the display
  after that are not counted, as neither driver at hand has `VK_KHR_present_wait`. It never has more than two frames under way.
- `DEPTH_BOUNDS`: `SMaterial::DepthBoundsMin` and `DepthBoundsMax`, compared with the depth in the buffer, which is
  reversed: 0 is far and cleared.
- `VARIABLE_RATE_SHADING`: `SMaterial::ShadingRate`, a rate per draw. 1x1, 1x2, 2x1 and 2x2 are common; the
  attribute `ShadingRates` tells which ones the device has, and another one becomes the largest allowed rate that
  is neither wider nor taller. See `SHADING_RATE_IMAGE` for a rate per tile.
- `SHADING_RATE_IMAGE`: `SRenderPassDesc::ShadingRateImage`, an `ECF_R8_UINT` texture with a texel per tile of
  `ShadingRateTileSize` pixels, which holds `log2(width) * 4 + log2(height)` on both APIs. Of the image and the material
  the larger width and the larger height count. Vulkan needs `VK_KHR_fragment_shading_rate` with attachments, a square
  tile, combiners beyond keep and replace, and the format for it; llvmpipe has no shading rates at all.
- `SAMPLE_POSITIONS`: `setSamplePositions()`, one pattern for all pixels of the targets with that many samples. A
  Vulkan device may refuse some sample counts. The depth buffer has to be cleared for a change, and a target set
  without that goes on with the positions of its depth buffer. The drivers keep them with each depth buffer and
  depth texture, for copies and for reading in a shader.
- `SHADER_MODEL_6`: wave intrinsics in compute and pixel shaders. Without `PreferShaderModel6` HLSL compiles as before:
  FXC on D3D12, DXC for `vulkan1.0` on Vulkan. With it Vulkan compiles for 1.2, or 1.1 on such a device.
  The driver attribute `ShaderModel` is the model used: 66 is 6.6. D3D12 takes the newest one that the device, the
  runtime and `dxcompiler.dll` know. Vulkan stops at 6.4 (6.2 without `shaderIntegerDotProduct`): 6.5 and later
  want operations that few Vulkan devices have. Materials of `addMeshShaderMaterial()` are compiled as 6.5 there, and
  with `RAY_QUERY` all are. One that uses `WaveMultiPrefix*` is refused with an error.
- `SHADER_16BIT_TYPES`: a source that names `float16_t`, `int16_t` or `uint16_t` gets the native types, also in
  structured and constant buffers, and a `half` of 16 bits. Passing them from one stage to the next needs
  `storageInputOutput16` on Vulkan; without it such a shader is refused with an error.
- `FENCES`: `insertFence()`, `isTicketDone()` and `waitForTicket()`, on the immediate driver. Behind them are the fences
  the driver has for its frames and submissions, and an event query on D3D11: asking costs no submission of its own,
  except when the ticket is still in the command list being recorded.
- `ASYNC_COMPUTE`: what `beginQueue(EGQ_COMPUTE)` and `endQueue()` enclose runs on a compute queue. The calls work
  wherever `FENCES` is set; without the flag the work runs on the graphics queue, in order. Vulkan needs a queue
  family with compute and without graphics, and timeline semaphores. Buffers and images are shared between the two
  families, except for render targets: a dispatch that binds one runs on the graphics queue. The graphics queue waits
  for a job when a command of its own uses what the job writes or writes what it reads; executing a deferred context
  waits for every job.
- `RENDER_PASS`: `setRenderPass()`, inside a scene. A sample count without any target is 1, 2, 4 or 8, as far as the
  device has it.
- `LAYERED_RENDERING`: `SRenderPassTarget::SliceCount` above 1, and `setRenderTarget()` with an array. A geometry
  shader says which slice. `LAYER_FROM_VERTEX_SHADER`: a vertex or domain shader may do so as well.
- `READ_ONLY_DEPTH`: `SRenderPassDesc::ReadOnlyDepth`. A material that would write what is read-only is not drawn.
- `MULTIVIEW`: `SRenderPassDesc::ViewMask`, a draw into several slices, with `SV_ViewID` in the shaders. It needs shader
  model 6.1, so `PreferShaderModel6`. The attribute `MaxViews` is 4 on D3D12 and at least 6 on Vulkan. A pass with a mask has
  no stream output, no occlusion queries, no mesh shaders and no `SV_RenderTargetArrayIndex`. A user shader that only FXC
  compiles can not be drawn there on D3D12.
- `TEXTURE_VIEWS`: `createTextureView()`. The other format is the same with or without sRGB. D3D12 needs a device
  feature for that one, which every current driver has.
- `TEXTURE_MULTISAMPLING` is the averaged kind, `MULTISAMPLE_TEXTURES` the one that a shader reads as `Texture2DMS`:
  `addRenderTargetTexture()` with `sampleCount` or with `multiSamples`. A depth texture is always the second kind.
- `TRANSIENT_TARGETS`: `addTransientTargets()` and `startTransientTarget()`. Without the flag the same calls work with
  ordinary targets. `disableFeature()` turns the sharing off, to compare. On D3D12 a multisampled target takes a
  multiple of 4 MB, a small one as well, and so does the memory of its set.
- `RAY_QUERY`: `RayQuery` in every kind of shader, `createMeshAccelerationStructure()`,
  `createSceneAccelerationStructure()`, `updateAccelerationStructure()`, `buildSceneAccelerationStructure()` and
  `bindAccelerationStructure()`. D3D12 needs raytracing tier 1.1 and shader model 6.5. Vulkan needs Vulkan 1.2,
  `shaderIntegerDotProduct`, `VK_KHR_acceleration_structure` and `VK_KHR_ray_query`. Each structure has memory
  of its own, in units of 64 KB on D3D12: many small meshes belong together as the parts of one.
- `RAY_TRACING_PIPELINE`: `addRayTracingMaterial()` and `dispatchRays()`, with the acceleration structures of `RAY_QUERY`.
  Vulkan needs `VK_KHR_ray_tracing_pipeline`. The attribute `MaxRayRecursion` is 31 on D3D12 and at least 1 on Vulkan.
  A Vulkan device also limits the rays in each direction, to the compute shader runs it allows there in one dispatch.
- `MESH_SHADER`: `addMeshShaderMaterial()`, `dispatchMesh()` and `dispatchMeshIndirect()`, with and without an
  amplification shader. D3D12 needs mesh shader tier 1 and shader model 6.5. Vulkan needs `VK_EXT_mesh_shader` with
  `meshShader` and `taskShader`, Vulkan 1.2, `shaderIntegerDotProduct` and wave intrinsics in both stages. A dispatch has at
  most 65535 groups in each direction and 4194304 in all, which is what both APIs promise. Vulkan links the attributes
  of the pixel shader to the mesh shader by semantic, as D3D12 does, and `getPipelineStatistics()` leaves out these draws.
  Two faults of the AMD driver at hand: on Vulkan it crashes on a mesh shader that writes `SV_RenderTargetArrayIndex`
  (`SV_ViewportArrayIndex` works), and on both APIs `getPipelineStatistics()` counts too little, mostly 0, once an
  amplification shader has run on the device.
- `BINDLESS`: `getBindlessIndex()` and `#include "IrrBindless.hlsl"`. D3D12 needs resource binding tier 2. Vulkan needs
  descriptor indexing: arrays without a size, with holes, indexed differently from pixel to pixel and updated while they are
  bound. HLSL only, on both. A draw with such a shader costs more than one without, as the driver checks that nothing in the
  arrays is still in the state of an output; other draws cost what they did.

## Formats

No flag tells which texture formats work: `queryTextureFormat(format, usage)` does, for sampling, filtering,
rendering, blending and compute writes, from what the device reports. The `formats` run checks its answers against
what the drivers create, and draws with, clears, copies and reads back the integer, packed, 16 bit and sRGB formats.
The compact vertex attributes (`EVAT_HALF` and after) work on every device.
