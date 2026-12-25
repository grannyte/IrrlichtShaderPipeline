# DirectX Shader Compiler (DXC)

`Irrlicht10.0.vcxproj` needs Microsoft's DirectX Shader Compiler in this folder. It is not in
the repository because of its size, so a fresh clone does not build until you add it. Without it
the build stops on a missing `dxcapi.h`, `dxcompiler.dll` or `dxil.dll`.

The Vulkan driver uses it to compile HLSL to SPIR-V, and the Direct3D 12 driver to compile
shader model 6.

## Setup

Download `dxc_2026_09_29.zip` from the
[v1.9.2609 release](https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.9.2609)
and unpack it into this folder. Or, in PowerShell, from the root of the repository:

```powershell
$ProgressPreference = 'SilentlyContinue'
$zip = "$env:TEMP\dxc_2026_09_29.zip"
Invoke-WebRequest -UseBasicParsing -OutFile $zip https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609/dxc_2026_09_29.zip
(Get-FileHash $zip).Hash -eq 'AD31B1FC8443175D204F77A611FDB3EF2EC42759BDC2F1167368DE24A4A7E7F1'   # must print True
Expand-Archive $zip source\Irrlicht\dxc
```

The build uses these parts; the rest of the zip is not needed:

```
source/Irrlicht/dxc/inc/                      headers
source/Irrlicht/dxc/bin/x64/dxcompiler.dll    copied beside Irrlicht.dll by the x64 build
source/Irrlicht/dxc/bin/x64/dxil.dll          same
```

## Good to know

- Ship both DLLs beside your executable.
- Do not use the `dxcompiler.dll` of the Windows SDK: it cannot produce SPIR-V, so the Vulkan
  driver would refuse HLSL shaders.
- The project looks in `$(SolutionDir)dxc`. If you build it as part of your own solution, put the
  `dxc` folder beside that `.sln` file instead.
- v1.9.2609 is the version the drivers were tested with.
- `git clean -fd` deletes the unpacked files.
