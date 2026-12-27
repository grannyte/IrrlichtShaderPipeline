# Driver checks

A standalone program that runs the same work on the Direct3D 11, Direct3D 12 and Vulkan drivers and
compares what comes back with what an immediate Direct3D 11 context gives. One PASS/FAIL line per
check; the exit code is 0 when all pass. `tests/vulkanParity` covers the breadth of the driver
interface, this one the order of commands, resource lifetimes, limits and memory layout.

```
driverChecks.exe vulkan|d3d11|d3d12           ordering, shapes, samplers, limits, layout, 2D, deferred contexts
driverChecks.exe <driver> devices             pipeline and shader cache, adapters, multisampled back buffer, shader model 6
driverChecks.exe <driver> materials           what one material leaves behind for the next
driverChecks.exe <driver> capabilities        every EVDF_* flag beside what the driver does
driverChecks.exe <driver> state               stencil, blend equations, depth bias and clamp, scissors, depth ranges
driverChecks.exe <driver> formats             integer, packed, 16 bit and sRGB textures and render targets, compact vertices
driverChecks.exe <driver> draws               draw ranges, step rates, indirect draws, patches, adjacency, stream output
driverChecks.exe <driver> buffers             buffers read by graphics shaders, typed buffers
driverChecks.exe <driver> bindless            textures and buffers that shaders pick by index
driverChecks.exe <driver> queues              tickets for the progress of the GPU, compute work beside the frames
driverChecks.exe <driver> transfers           parts of textures updated, copied and read back, slices through lock()
driverChecks.exe <driver> presentation        frame latency and HDR metadata
driverChecks.exe <driver> sharing             video memory in use, textures shared between two devices
driverChecks.exe <driver> raster              depth bounds, shading rate, sample positions
driverChecks.exe <driver> renderpass          render passes, texture views, multisampled textures
driverChecks.exe <driver> transient           render targets that share their memory
driverChecks.exe <driver> mesh                mesh and amplification shaders
driverChecks.exe <driver> views               several slices in one draw, shading rate images
driverChecks.exe <driver> ray                 acceleration structures and ray queries
driverChecks.exe <driver> raypipe             ray tracing pipelines
driverChecks.exe <driver> threads             a scene that several threads take turns in, loading beside it
driverChecks.exe <driver> constants           constants that each material holds
driverChecks.exe <driver> fixedfunction       the built-in materials against Direct3D 9
driverChecks.exe <driver> window              window modes; takes the whole screen, run one at a time
```

All but the last may run side by side, and so may the three drivers.

- `layout.inl`: C++ structs in constant and structured buffers, packed as Direct3D packs them
- `deferred.inl`, `draw2d.inl`, `limits.inl`, `samplers.inl`, `shapes.inl`: what their names say
- `cache.inl`: a second device finds the pipelines of the first one, prepared before its first draw; damaged files
- `shadercache.inl`: the same source compiles once, across threads and devices; changed includes, defines and files
- `adapter.inl`: checks that create devices of their own
- `sm6.inl`: the same, for `PreferShaderModel6`: wave intrinsics, 16 and 64 bit types, newer shader models
- `features.inl`: pixel-stage UAVs, predication, timers, statistics and tiled resources, most of them across a
  submission in the middle of a scene
- `materials.inl`: textures, samplers, blending, vertex layouts and constants across changes of material
- `capabilities.inl`: a probe per flag where there is a cheap one, and the direction of the polygon offset
- `state.inl`: the material state behind `EVDF_STENCIL_STATE` and `EVDF_DEPTH_CLAMP`, blending, also into several render
  targets at once, scissors and samplers, on the driver and in a deferred context
- `formats.inl`: every texture format created as `queryTextureFormat()` says, locked, copied, cleared, rendered to and
  read in a shader, `.dds` files, and compact vertex attributes, on the driver and in a deferred context
- `draws.inl`: `drawMeshBufferRange()`, `drawMeshBufferIndirect()`, the primitive types and `setStreamOutputBuffers()`,
  on the driver and in a deferred context
- `buffers.inl`: `bindGraphicsBuffer()` in every stage, between dispatches, beside textures, on the driver and in a
  deferred context; `IComputeBuffer::setElementFormat()`; prints what a draw costs with and without a buffer
- `bindless.inl`: `getBindlessIndex()`: 1000 textures in one draw and one dispatch, every kind of texture, reads behind
  all that writes, buffers that grow, indices that come back while the GPU is busy, the compute queue, a deferred
  context, threads that take turns or load; with FXC and as shader model 6; prints what a draw costs with and without
- `queues.inl`: `insertFence()` and what goes with it, while the GPU is busy; `beginQueue()` and what the two queues
  share; textures that another thread loads. The Direct3D 12 debug layer runs one queue at a time, so a debug build
  skips the checks for the overlap there
- `transfers.inl`: random boxes in every kind of texture against a copy in system memory, their order against draws,
  refusals, and textures that go away with a readback on its way
- `presentation.inl`: how many frames may wait for the GPU, over changes of vsync, size and colour space, and what
  `setHDRMetadata()` takes
- `sharing.inl`: the video memory reported, before and after a large texture; textures that the driver of the run and
  each of the three drivers pass to each other, and what happens when the one that made them goes away
- `raster.inl`: rasterizer state only Direct3D 12 and Vulkan have, on the driver, across a submission in the middle of a
  scene and in a deferred context
- `renderpass.inl`: `setRenderPass()` with mips, slices, layers, integer targets, read-only depth and no target,
  `createTextureView()`, and textures read as `Texture2DMS`, on the driver and in a deferred context
- `transient.inl`: a chain of passes over the targets of `addTransientTargets()` against the same chain over separate
  ones, bit for bit, many starts in one frame, removal while in use, between the driver and a recording, several
  threads in turn, the memory that is saved, and the one line in the log for a target used at the wrong time
- `mesh.inl`: `addMeshShaderMaterial()`, `dispatchMesh()` and `dispatchMeshIndirect()` with the state of the material, the
  render target and every kind of resource; meshlets of a mesh beside its indexed draw, all of them and those that a
  compute shader chooses; refusals; on the driver and in a deferred context, and the pipeline cache
- `views.inl`: `SRenderPassDesc::ViewMask`: four shadow cascades in one pass against four passes, bit for bit, slices
  left out of the mask, every shader stage, and what is refused; `ShadingRateImage`: the rate of each tile, with the
  rate of the material and after the pass, and the pixel shader runs, on the driver and in a deferred context
- `ray.inl`: acceleration structures and `RayQuery` in compute, pixel, vertex and mesh shaders against rays traced on
  the CPU: transformations, masks, ids, culling, formats of the positions, shadows of a light, meshes moved by the CPU, a
  compute shader and stream output, compaction, the memory that comes back, refusals; on the driver and in a deferred
  context
- `raypipe.inl`: `addRayTracingMaterial()` and `dispatchRays()` against the same rays: which hit group and miss shader runs,
  any hit shaders, two sources with functions of the same name, rays from a closest hit shader, constants, textures,
  bindless, dispatches and draws before and after, the compute queue, refusals; on the driver and in a deferred context
- `threads.inl`: draws, mips, dispatches, copies and tickets of one scene from several threads in turn, and a thread that
  loads textures and buffers meanwhile
- `constants.inl`: `SMaterial::Constants`: objects of one material type set and drawn by several threads, with and without
  a callback, whole buffers, every kind of matrix; what a callback leaves in the material; how often a buffer is written;
  materials that change or go away between recording and execution; dispatches outside a frame, in one, in a deferred context
  and on the compute queue; lit normal and parallax maps; prints what a draw costs
- `fixedfunction.inl`: every built-in material type with textures and colors, fog, lights, texture coordinates, clip planes
  and 2D against the formulas of Direct3D 9, on the driver and in a deferred context; prints what a draw costs
- `windowmode.inl`: `IrrlichtDevice::setWindowMode()` and the size of everything after it
- `crash.cpp`: prints a stack on a crash, or after 60 seconds without a finished check

Environment:

- `IRR_TEST_SM6=1`: Direct3D 12 and Vulkan compile every user shader of the main run, `state`, `draws` and
  `buffers` as shader model 6 (`PARITY_SM6=1` for `tests/vulkanParity`)
- `IRR_TEST_CACHE=<folder>`: every device keeps its shaders and pipelines there. Run a group twice: the second run
  loads or prepares all of them, and must pass like a run without the folder
- `IRR_D3D12_NO_BREAK=1`: a debug build logs a Direct3D 12 error instead of breaking. A validation
  message fails the run
- `VK_DRIVER_FILES`: the manifest of a software Vulkan driver, on a machine without another

Build with `build.cmd`, after a Debug x64 build of `source/Irrlicht/Irrlicht10.0.sln`.
