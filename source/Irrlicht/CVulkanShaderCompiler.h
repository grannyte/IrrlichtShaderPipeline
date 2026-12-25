// Copyright (C) 2012 Patryk Nadrowski
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Source-to-SPIR-V front end for the Vulkan driver's user shader materials, the ones
// addHighLevelShaderMaterial() and friends create. Pure translation: no VkDevice and no vk::* call,
// so turning the words into a VkShaderModule stays the caller's job.
//
// E_GPU_SHADING_LANGUAGE picks the language, and every language but the pre-compiled one is
// optional and macro-gated, the way _IRR_COMPILE_WITH_CG_ gates Cg:
//   EGSL_PCMP    -- already SPIR-V, so only validated and copied. Always available, no dependency.
//   EGSL_DEFAULT -- GLSL under _IRR_COMPILE_WITH_VULKAN_GLSLANG_, and HLSL under
//                   _IRR_COMPILE_WITH_VULKAN_DXC_ when only that one is built in.
//   EGSL_CG      -- never: Cg has no SPIR-V back end.

#ifndef __C_VULKAN_SHADER_COMPILER_H_INCLUDED__
#define __C_VULKAN_SHADER_COMPILER_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include <vector>

#include "irrTypes.h"
#include "irrString.h"
#include "EShaderTypes.h"
#include "IGPUProgrammingServices.h" // E_GPU_SHADING_LANGUAGE
#include "CVulkanHelpers.h"

namespace irr
{
	namespace io
	{
		class IFileSystem;
	}

	namespace video
	{
		class CShaderCache;

		//! First word of every SPIR-V module, in host byte order.
		static const u32 SpirvMagicWord = 0x07230203u;

		//! Smallest module possible, in bytes: the five-word SPIR-V header and nothing else.
		static const u32 SpirvHeaderSize = 20;

		//! First binding of each stage's b# registers in a graphics compile: per stage, as D3D11 binds constant
		//! buffers per stage, so a VS b0 and a PS b0 stay two descriptors. Textures and samplers are shared.
		static const u32 VulkanGraphicsCbvBindingBase = 64;
		static const u32 VulkanGraphicsCbvBindingsPerStage = 16;

		//! What a stage needs from DXC beyond its profile; ignored by every other front end.
		struct SVulkanHlslStageOptions
		{
			//! -fvk-invert-y: set on the last stage before rasterization only, D3D's y-up clip space.
			bool InvertY = false;
			//! Release: keep branches rather than flatten them, decided for the whole material as CD3D11MaterialRenderer::init() does.
			bool PreferFlowControl = false;
			//! -Gis in every configuration, decided for the whole material as CD3D11MaterialRenderer::init() does.
			bool IeeeStrict = false;
			//! Storage images take the format of the texture bound instead of one guessed from the
			//! element type (SVulkanContext::HasFormatlessStorage).
			bool FormatlessStorage = false;
			//! Constant and structured buffers packed as D3D packs them, so one C++ struct serves every
			//! driver (SVulkanContext::HasScalarBlockLayout).
			bool DirectXLayout = false;
			//! -fvk-support-nonzero-base-vertex/-instance: SV_VertexID and SV_InstanceID leave the first
			//! values of the draw out, as on D3D (SVulkanContext::HasDrawParameters).
			bool DrawParameters = false;
			//! IrrBindless.hlsl may be included (SVulkanContext::HasBindless).
			bool Bindless = false;
			//! SVulkanContext::HlslTarget.
			SVulkanHlslTarget Target;
			//! Diagnostics name of an in-memory source; 0 for none.
			const c8* SourceName = 0;
		};

		//! Translates shader source into SPIR-V. All static: the two optional back ends are
		//! process-wide, and there is no per-instance state worth keeping.
		class CVulkanShaderCompiler
		{
		public:
			//! Compiles the source of one pipeline stage.
			/** \param sourceLength Length of source in BYTES; 0 means "null-terminated, measure it".
			\param entryPoint 0 or "" is read as "main". EGSL_PCMP ignores it, having it baked in.
			\param stage EST_STREAM_OUTPUT_SHADER has no Vulkan equivalent and is rejected; the .cpp
			carries the full stage table.
			\param outSpirv One entry per SPIR-V word. Cleared on entry, left empty on failure.
			\param outError The front end's own diagnostics (glslang's info log, DXC's error blob) or
			the reason the language is unavailable, for the driver to log. Always set on failure.
			\param includeFileSystem Where an HLSL `#include "x"` is looked up: `includeDirectory`/x
			first (the including file's own directory), then x as given, then media/shaders/x -- the
			same convention the D3D11/D3D12 drivers' include handlers use. 0 falls back to plain
			fopen() on the same candidates. GLSL takes no includes.
			\param includeDirectory Directory of the source file, or 0 for an in-memory source.
			\param reflectSemantics HLSL only: keep the semantic names of the stage variables in the
			module (DXC's -fspv-reflect), which the stream-output patch matches a vertexTypeOut
			against. The extensions this adds are stripped again by that patch.
			\param hlslOptions Graphics-stage DXC switches; 0 means none of them.
			\param cache Where compiled HLSL is kept, 0 to compile in any case. */
			static bool compileToSpirv(const c8* source, u32 sourceLength, const c8* entryPoint,
				E_SHADER_TYPE stage, E_GPU_SHADING_LANGUAGE lang,
				std::vector<u32>& outSpirv, core::stringc& outError,
				io::IFileSystem* includeFileSystem = 0, const c8* includeDirectory = 0,
				bool reflectSemantics = false, const SVulkanHlslStageOptions* hlslOptions = 0, CShaderCache* cache = 0);

			//! Compiles a trivial HLSL pixel shader once, so a missing or SPIR-V-less dxcompiler.dll shows
			//! at start-up rather than on the first material.
			/** \param outError why HLSL cannot be compiled, when it cannot.
			\return true when HLSL compiles to SPIR-V; always false without _IRR_COMPILE_WITH_VULKAN_DXC_. */
			static bool probeHlsl(core::stringc& outError);

			//! The flow-control choice CD3D11MaterialRenderer::init() makes for a material.
			/** \param pixelSource top-level pixel source, includes unresolved; may be 0.
			\param pixelSourceLength bytes in pixelSource, 0 for null-terminated.
			\param pixelEntry pixel entry point name; may be 0.
			\return true for -Gfp, false for -Gfa. */
			static bool prefersFlowControl(const c8* pixelSource, u32 pixelSourceLength, const c8* pixelEntry);

			//! The IEEE-strictness choice CD3D11MaterialRenderer::init() makes for a material.
			/** \param pixelSource top-level pixel source, includes unresolved; may be 0.
			\param pixelSourceLength bytes in pixelSource, 0 for null-terminated.
			\return true when the source carries the IEEE_STRICT marker. */
			static bool requiresIeeeStrictness(const c8* pixelSource, u32 pixelSourceLength);

			//! Whether this build handles that language at all, so a caller can refuse a material up
			//! front instead of compiling every stage only to find out on the first one.
			static bool isLanguageSupported(E_GPU_SHADING_LANGUAGE lang);

			//! What compileToSpirv() would parse this language as ("GLSL", "HLSL", "pre-compiled
			//! SPIR-V", ...), for log messages. Never 0.
			static const c8* getLanguageName(E_GPU_SHADING_LANGUAGE lang);

			//! Releases what the optional back ends hold process-wide: glslang's per-process pools.
			//! Call at driver shutdown; a later compile sets them up again.
			static void shutdown();
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
