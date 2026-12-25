# Vulkan driver parity check

A standalone program that exercises the IVideoDriver entry points the Vulkan backend shares
with the D3D11/D3D12 drivers and prints one PASS/FAIL line per check:

- device creation, `queryFeature()` / `disableFeature()`
- cube maps built from six slices (`getTexture(files, ETT_CUBE)`)
- `.dds` files, sampled back through a screenshot. `dxt1_mips.dds`, `dxt5_flat.dds` and
  `cube_dxt1.dds` are the original three; `makeDds.cpp` writes the rest (run it with this
  directory as its argument to regenerate them): BC4 via the legacy `ATI1` FourCC, BC5 and sRGB
  BC1 via DX10 headers, DXT2 (has to stay `ECF_DXT2`, not become DXT3), legacy uncompressed
  A8R8G8B8 / A8B8G8R8 / 8-bit luminance surfaces, an uncompressed cube map, a DXT1 volume, and
  a file with an unknown FourCC that must be refused cleanly
- render-target textures, render-target arrays + `setRenderTargetSlice()`, `copyTexture()`
- render states the three drivers have to agree on, each rendered into its own 64x64 target and
  read back: a 4x multisampled target (a quarter-covered edge pixel has to resolve to 25% grey),
  alpha to coverage (an alpha-128 quad has to resolve to partial coverage), a two-target MRT with
  per-target `IRenderTarget` blend and colour mask (target 1 additive on red only, with
  `setPerTargetBlend(true)`; the same pair drawn with the default has target 1 follow the
  material), stream output
  (a geometry shader with a `vertexTypeOut` layout captures a shifted quad that is drawn back from
  the captured buffer), plus an informational line on the vertex colour channel order of the
  built-in solid material (D3D11 and D3D12 draw a red vertex blue, Vulkan red; see
  `doc/d3d11-feature-plan.md`)
- deferred contexts (`createDeferredContext()` / `executeDeferredContext()`), used the way the
  production D3D11 code uses them: a `std::thread` records `setRenderTarget(<the test's RTT>)` and
  a grey rectangle, the main thread executes the recording (inside the frame on D3D11, whose
  command list is spliced into the immediate context; before the loop on D3D12 and Vulkan, which
  submit their own), and the frame draws the RTT 1:1. D3D12 and Vulkan also get two rounds into
  their built-in default target (`CD3D12DeferredContext_Target` / `CVulkanDeferredContext_Target`
  in the immediate driver's cache), the second after `beginRecording()`
- the D3D11.x feature set of `doc/d3d11-feature-api.md`, each check skipped (not failed) when
  `queryFeature()` says the driver lacks it, rendered into a 32x32 tile of the grid at (300,150)
  and read back: dual-source blend, logic op XOR (only where `LogicOpOnUnorm` is set),
  conservative rasterization on/off, sample mask 0, min/max reduction filters, `MinLod`,
  multiple viewports (a geometry shader writing `SV_ViewportArrayIndex`), pixel-stage UAVs (a
  texture store and an atomic counter read back), predication on a hidden and a visible node,
  GPU timers and pipeline statistics, and tiled resources (a 256x256 texture of 2x2 tiles over a
  4-tile pool: the mapped tile shows its upload, an unmapped one reads zero on tier 2, a tile
  mapped and filled after the first frame shows up)
- swapchain colour space: after the main device is dropped, a second device with
  `ColorSpace = ESCS_SRGB_LINEAR` clears to 128 and reads back 188 through a screenshot. Then
  `ESCS_SCRGB_LINEAR` and `ESCS_HDR10_ST2084`: each is either obtained or falls back, as
  `SwapchainColorSpace` says, and a colour encoded for the space obtained has to read back as the
  same SDR screenshot, before and after a resize. A last device goes through the four spaces at
  runtime (`setSwapchainColorSpace()`), between scenes and inside one, with the same colour check
  after each change. This needs no HDR display; what the display reports is printed
  (`getDisplayColorInfo()`)
- stencil shadow volumes (`addShadowVolumeSceneNode()`), occlusion queries
- compute: `addComputeShaderFromFile()` with pre-compiled SPIR-V, `dispatchComputeShader()`,
  the slot-based `bindComputeBuffer()`/`dispatchComputeShaderBound()` path,
  `dispatchComputeShaderIndirect()`, `beginComputeReadback()`/`tryReadComputeBuffer()`,
  `addUAVTexture()` + `dispatchComputeShaderToTexture()`

The compute shaders are GLSL (`*.comp`) compiled to SPIR-V (`*.spv`) with glslang:

```
glslang.exe -V --target-env vulkan1.2 compute_add.comp -o compute_add.spv
```

They follow the binding convention documented at the top of `source/Irrlicht/CVulkanCompute.h`
(SRV slot s = binding s, UAV slot u = binding 16 + u, uniform blocks from 32).

## Build and run (x64, Debug library)

From a Visual Studio x64 developer prompt, in this directory:

```
cl /nologo /EHsc /MDd /Zi /std:c++latest /DWIN32 /DWIN64 /D_DEBUG /I..\..\include ^
   /I..\..\source\Irrlicht main.cpp ^
   /link /LIBPATH:..\..\lib\Win64-visualStudio Irrlicht.lib /OUT:vulkanParity.exe
copy ..\..\source\Irrlicht\x64\Debug\Irrlicht.dll .
vulkanParity.exe ..\..\media\ .\
```

The second include path is for `IDeferredContext.h`, which lives with the sources rather than
in `include/`.

Arguments: media directory (default `../../media/`), shader directory (default `./`, also where
the `.dds` files are looked up), driver (`vulkan`, `d3d11` or `d3d12`; default `vulkan`). On the
D3D drivers the compute section is skipped, its shaders being pre-compiled SPIR-V; everything else,
the `.dds` matrix included, runs identically so the three can be compared.

Environment variables:

- `PARITY_SKIP=name,name,...` disables feature checks by name (`dual`, `logic`, `cons`, `mask`,
  `minmax`, `viewports`, `psuav`, `timers`, `predication`, `tiled`, `colorspace`), to bisect a
  crash a debug layer turns into a process exit.
- `PARITY_SM6=1` sets `PreferShaderModel6`, so on D3D12 every user material of the run compiles
  as Shader Model 6 through DXC; `dxcompiler.dll` and `dxil.dll` must sit beside the exe (the
  first is also what the Vulkan driver's HLSL path needs). The run then checks that
  `EVDF_SHADER_MODEL_6` is reported.
- `IRR_D3D12_NO_BREAK=1` (read by the D3D12 driver in Debug builds) stops the debug layer from
  breaking into the debugger on an error, so the message reaches the log and the run continues.

A Hyper-V guest with a shared GPU has the host's Vulkan driver in
`C:\Windows\System32\HostDriverStore\FileRepository`, but nothing registers it. Set `VK_DRIVER_FILES` to
the driver's `.json` there (`amd-vulkan64.json` for AMD).

On a machine without a Vulkan-capable GPU driver, Mesa's lavapipe software implementation
works: extract a `mesa3d-*-release-msvc` build and set `VK_DRIVER_FILES` to its
`x64\lvp_icd.x86_64.json` before running. Do not start the window minimised: a 0x0 surface
cannot back a swapchain. The Windows lavapipe build reports neither conservative rasterization
nor sparse residency, so those two checks are skipped there and need a real GPU.
