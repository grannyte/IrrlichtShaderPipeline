# Texture formats across the D3D11, D3D12 and Vulkan drivers

Status of what the engine can load and sample, what was closed on 2026-09-04, and what the
remaining gaps would take. The three drivers are meant to behave identically for anything that
reaches them; the loader in front of them (`CImageLoaderDDS`) and the `ECOLOR_FORMAT` enum are
where most limits live, so most of this document is about those two.

## 1. What a modern GPU compresses

| Family | Block | Native on | Notes |
|---|---|---|---|
| BC1 / DXT1 | 4x4, 8 B | every desktop GPU (D3D, Vulkan `textureCompressionBC`) | RGB + 1 bit alpha |
| BC2 / DXT3, BC3 / DXT5 | 4x4, 16 B | desktop | explicit / interpolated alpha; DXT2/DXT4 are the premultiplied twins |
| BC4, BC5 | 4x4, 8 / 16 B | desktop | one / two channels; the usual normal map and mask formats |
| BC6H | 4x4, 16 B | desktop (D3D11+ hardware) | HDR half floats, signed or unsigned |
| BC7 | 4x4, 16 B | desktop (D3D11+ hardware) | highest quality LDR RGBA |
| ETC2 / EAC | 4x4, 8 / 16 B | every mobile GPU, GLES 3; Vulkan `textureCompressionETC2` | **no DXGI format**: never native on D3D11/D3D12. Desktop NVIDIA and AMD report the Vulkan feature as false |
| ASTC LDR | 4x4 .. 12x12, 16 B | recent mobile GPUs, Apple, Intel integrated; Vulkan `textureCompressionASTC_LDR` | 14 block footprints, each with an sRGB variant. Same D3D and desktop story as ETC2 |
| ASTC HDR | as LDR | subset of the above (`VK_EXT_texture_compression_astc_hdr`) | |
| PVRTC 1 / 2 | 2 / 4 bpp | PowerVR and older Apple only (`VK_IMG_format_pvrtc`) | effectively legacy |
| Basis Universal ETC1S / UASTC | n/a (transcoded) | not a GPU format | a CPU transcoder emits BC7, BC3, BC5, ETC2 or ASTC for whatever the device has; the modern "one asset for every GPU" answer, usually inside a KTX2 container |

Two consequences drive the plan below: (1) for the D3D drivers, and for Vulkan on desktop NVIDIA
and AMD, the "mobile" families can only be supported through transcoding or CPU decoding;
(2) the only family every one of the three drivers samples natively is BC, so BC is what a
transcoder should target on this engine.

## 2. What was closed (2026-09-04)

All three drivers now agree on the following, verified by `tests/vulkanParity` on D3D11, D3D12
and Vulkan (lavapipe):

- **`ECOLOR_FORMAT` gained** `ECF_DXT1_SRGB`, `ECF_DXT3_SRGB`, `ECF_DXT5_SRGB`, `ECF_BC4_U`,
  `ECF_BC4_S`, `ECF_BC5_U`, `ECF_BC5_S`. `IImage` gained `getBlockBytes()`,
  `getSurfaceSizeInBytes()` and `hasAlphaFormat()`, so the per-driver "8 or 16 bytes per block"
  guesses are gone.
- **DDS loader rewrite** (`CImageLoaderDDS.cpp`, GPU path). Every DXGI format DDSTextureLoader
  understands and the engine has a value for is accepted: BC1..BC7 in UNORM, sRGB, SNORM and
  TYPELESS flavours, the float formats, R8/R8G8/R16/R16G16, R8_SNORM, R8G8B8A8_SNORM, the 8/16 bit
  BGRA/RGBA/BGRX/565/5551/4444/A8 layouts. Legacy FourCCs `ATI1`, `ATI2`, `BC4U`, `BC4S`, `BC5U`,
  `BC5S` and the D3DFORMAT float codes 111..116 map too. Unknown formats are refused with a log
  line naming the FourCC or DXGI value; the `__debugbreak()` is gone.
- **DXT2 / DXT4** survive as `ECF_DXT2` / `ECF_DXT4` on all three drivers instead of collapsing
  into DXT3 / DXT5 (the GPU format is the same BC2 / BC3; the flag tells the material the alpha is
  premultiplied).
- **Legacy uncompressed layouts**: any RGB, luminance or alpha-only mask layout at 8, 16, 24 or
  32 bits decodes to A8R8G8B8 (the four layouts `CImage` holds natively, A8R8G8B8 / R8G8B8 /
  R5G6B5 / A1R5G5B5, are copied as-is). G16R16 and L16 go through as `ECF_R16G16` / `ECF_R16`.
  Previously A8B8G8R8 was swizzled and then dropped, and anything else was silently rejected.
- **Uncompressed cube maps, arrays and volumes** are repacked into a canonical, tightly pitched
  raw file (A8R8G8B8 or a 16 bit native) that the drivers consume like a compressed one, so their
  faces, slices and mips are kept.
- **Volume (3D) DDS files** load on all three drivers (`ETT_3D`). Vulkan creates a 3D image,
  D3D11 reads the Texture3D description after DDSTextureLoader, D3D12 already did.
- **D3D11 / D3D12 uncompressed 2D `.dds`** used to be broken: both drivers routed every `.dds`
  file name to DDSTextureLoader, but the loader had given them pixels without a header. They now
  branch on `IImage::isCompressed()` like Vulkan. D3D11 also reports `ETT_CUBE` / `ETT_2D_ARRAY`
  / `ETT_3D` for DDS files instead of always `ETT_2D`.
- **D3D11 `ECF_R8G8`** maps to `DXGI_FORMAT_R8G8_UNORM` instead of `DXGI_FORMAT_UNKNOWN`, and the
  D3D11 forward table gained the whole BC family (it had none of DXT1..5).
- `HasAlpha` is now `IImage::hasAlphaFormat()` everywhere; DXT1/BC1 count as opaque on every
  driver (Vulkan already did, D3D11 did not).
- D3D12 `.dds` textures reported `hasMipMaps() == false` whatever the file carried (the
  `MipMaps` flag was never set on that path); fixed. Running the parity test on D3D12 also showed
  `disableFeature()` being ignored by `CD3D12Driver::queryFeature()` (fixed, one line) and
  `setRenderTargetSlice()` having no D3D12 override at all. The override now exists:
  `CD3D12Texture::getTargetView()` creates a one-slice `TEXTURE2DARRAY` RTV on first
  use, and the driver binds it with no depth buffer, the same choice D3D11 and Vulkan make. The
  parity test passes on all three drivers.

## 3. Remaining gaps and what each would take

### 3.1 sRGB for uncompressed textures

Done, as `ECF_A8R8G8B8_SRGB`. It is a choice of the application: a PNG or JPG is still sampled as stored, and a
`.dds` tagged `R8G8B8A8_UNORM_SRGB` still loads as plain A8R8G8B8. To have a loaded file decoded, copy its image
into one of the new format and create the texture from that:

```cpp
video::IImage* linear = driver->createImage(video::ECF_A8R8G8B8_SRGB, loaded->getDimension());
loaded->copyTo(linear);	// the bytes as they are
```

Or sample the texture through a view with that format, `createTextureView()`. Its mips are then those that were
averaged as stored.

Filtering, blending, mip chains and the averaging of samples are done in linear, alpha is never encoded. A clear
color counts as linear. No format of this kind is a compute-write (UAV) texture. The swapchain has
`SIrrlichtCreationParameters::ColorSpace`.

Left: a texture creation flag, so that image loaders make color textures sRGB on their own.

### 3.2 Packed and integer formats

Done: every UINT and SINT format with 1, 2 or 4 channels of 8, 16 or 32 bits, `ECF_R10G10B10A2`,
`ECF_R11G11B10F`, `ECF_R9G9B9E5`, `ECF_R16G16B16A16` and `ECF_R16G16B16A16S`. `queryTextureFormat()` answers what
the device can do with each, texture creation returns 0 for the rest, and `.dds` files with these formats load.

- **`IImage`** knows their size but holds no colors in them: `createImage()` refuses them, and textures are filled
  through `ITexture::lock()` or `addTexture(size, name, format)`.
- **Integer targets** have one sample and one mip level, are never blended into, and are cleared to the numbers of
  the clear color, 0 to 255: red goes into the first channel, without the swap of red and blue the other targets
  have. Integer textures have no mips and no filter; a shader uses `Load()`.
- **Atomics** work on `ECF_R32_UINT` and `ECF_R32_SINT` textures from `addUAVTexture()`.
- **`ECF_R9G9B9E5`** is for sampling. Some devices can render to it as well.

The D3D drivers take their formats from one table, `CDXGIFormats.h`, Vulkan from
`CVulkanTexture::getVulkanFormat()`.

### 3.3 The mobile compressed families: ETC2 / EAC, ASTC, PVRTC

This is the large item. The hardware reality from section 1 means the deliverable is not "a KTX
loader" but a small pipeline:

1. **A container-neutral compressed image description.** Today a compressed image is "a
   `CImage` holding the raw `.dds` file" and each driver re-parses the DDS header (D3D through
   DDSTextureLoader, Vulkan through `uploadDdsFile()`). Adding KTX and PVR that way means three
   more parsers per driver. Replace it with a description on the image: format, width, height,
   depth, mip count, array layers, faces, and one `(offset, size)` per subresource into a single
   payload blob. Every loader (DDS included) fills it; each driver consumes it through one upload
   path. Vulkan's `uploadDdsFile()` region loop is already that shape; D3D11 becomes one
   `CreateTexture2D/3D` with an initial-data array, D3D12 one `UpdateSubresources`. This also
   retires DDSTextureLoader and DDSTextureLoader12 as texture creators (they can stay as
   reference). One to two days; it touches all three texture constructors, so it needs the parity
   test green before and after.

2. **Enum growth.** ETC2 RGB8, RGB8A1, RGBA8, EAC R11, RG11 (signed and unsigned), ASTC in all
   14 LDR footprints, each with an sRGB twin, plus ASTC HDR; PVRTC 2/4 bpp RGB/RGBA if wanted.
   Around 40 values. `getBlockBytes()` must become a `(blockWidth, blockHeight, blockBytes)`
   table since ASTC blocks are not 4x4, and `getSurfaceSizeInBytes()` follows. PVRTC needs a
   minimum-size rule (surfaces are padded to 8x8 / 16x8).

3. **Driver tables and capability.** Vulkan: the `VK_FORMAT_ETC2_*`, `EAC_*`, `ASTC_*` entries,
   `textureCompressionETC2` / `textureCompressionASTC_LDR` enabled in `createLogicalDevice()`
   when present, `VK_EXT_texture_compression_astc_hdr` and `VK_IMG_format_pvrtc` when present.
   D3D11 / D3D12: no DXGI format exists; the table returns `UNKNOWN`. New `EVDF_*` flags
   (`TEXTURE_COMPRESSED_BC`, `_ETC2`, `_ASTC_LDR`, `_ASTC_HDR`, `_PVRTC`) so an application can
   choose an asset set up front and so the loader below can decide.

4. **Loaders.** KTX 1 (GL enum based, 64 byte header), KTX 2 (VkFormat based, level index,
   optional supercompression) and PVR v3 (52 byte header plus metadata). Each is a few hundred
   lines once step 1 exists; they only fill the description. Register them in `CNullDriver`
   behind `_IRR_COMPILE_WITH_KTX_LOADER_` / `_PVR_LOADER_` like the others.

5. **Transcoding / decoding fallback.** When the device lacks the file's family (always on D3D,
   usually on desktop Vulkan):
   - Basis Universal / UASTC payloads in KTX2 are *meant* to be transcoded: vendor
     `basisu_transcoder.cpp/.h` (Apache 2.0, like the vendored DXC header) plus zstd for
     supercompressed files, and transcode to BC7 (colour), BC5 (normal maps, from RG), BC4 or
     BC3 as the device allows. This is the path that makes mobile-authored assets work on D3D.
   - Raw ETC2 / ASTC payloads either pass straight through (Vulkan with the feature) or are
     CPU-decoded to A8R8G8B8 with a one-time warning; the Basis transcoder library carries
     ETC/ASTC decoders, or a single-header decoder such as `bcdec` / `astc-decoder` can be used.
     Memory grows 4x to 8x on the fallback, so the warning matters.
   - The same hook can replace the `_IRR_COMPILE_WITH_DDS_DECODER_LOADER_` path, which today
     knows only DXT1..5 and produces a mip-less A8R8G8B8 image; a `bcdec`-style decoder would
     give BC4..BC7 too and serve any software / null driver.

6. **Tests.** KTX2 files in ETC1S, UASTC, raw ASTC 4x4 and 6x6, raw ETC2, one PVR; checked on
   D3D11, D3D12, lavapipe with the features on (it reports ETC2 and ASTC LDR), and lavapipe
   with them masked off to exercise the fallback. A `makeKtx.cpp` next to `makeDds.cpp` for the
   raw payloads; the Basis files need the `basisu` command line tool once.

Rough effort: step 1 one to two days, steps 2 to 4 two days, step 5 two to three days with the
vendored transcoder, step 6 one day. KTX2 + Basis should come first: that single path covers the
"one asset, every GPU" case, and PVR and raw ETC2 / ASTC pass-through become footnotes on the
same plumbing.

### 3.4 3D textures beyond loading

Volume `.dds` files load now, but there is no `addRenderTargetTexture()` / `addUAVTexture()`
overload that creates a 3D texture, no `IImage` with depth to create one from memory, and
`lock()` on a 3D texture addresses slice 0 only (D3D11 has a Texture3D lock path, Vulkan and
D3D12 do not). A day per driver to add a depth parameter to the empty-texture constructors, a
3D UAV, and a slice parameter to `lock()`; the compute pipeline is the first consumer.

### 3.5 Smaller items

- **Mips of a 2D uncompressed `.dds` are dropped**: the loader hands over the top level as
  pixels and the driver regenerates the chain. Keeping the file's own chain needs a mip array on
  `IImage` (which the container-neutral description of 3.3 provides).
- **Partial cube maps** (fewer than six faces) are refused by the loader; D3D would accept them
  as a 2D array. Rare in practice.
- **`lock()` on a block-compressed texture**: D3D11 / D3D12 return the block data, Vulkan
  returns 0. Unify by having Vulkan return the staging copy of the block data, or by having all
  three refuse; the former is a few lines in `CVulkanTexture::lock()`.
- **Legacy `.dds` row pitch**: the loader honours the header pitch of level 0 only, and assumes
  every deeper level is tightly packed (as DDSTextureLoader does). Files written with padded
  mip rows are not known to exist.
- **DXT2 / DXT4 premultiplied alpha** is now visible on the texture, but no built-in material
  uses it: `EMT_TRANSPARENT_ALPHA_CHANNEL` still blends as straight alpha. A premultiplied blend
  mode (`SrcBlend = One`) keyed on the format is a few lines per driver.
- **Vulkan optional 16 bit formats**: `A1R5G5B5` / `R5G6B5` are optional in Vulkan and are not
  checked against the device before creating a texture from a 16 bit image; the `.dds` path
  checks, the plain image path does not. Add the same `VkFormatProperties` test and promote to
  A8R8G8B8 when unsupported.
