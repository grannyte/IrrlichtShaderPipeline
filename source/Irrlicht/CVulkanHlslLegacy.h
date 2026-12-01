// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// What FXC's backwards-compatibility mode accepts and DXC rejects or misreads, rewritten in the source: D3D9 sampler
// objects with the tex* intrinsics, and the D3D9 interface semantics (POSITION out, COLOR/DEPTH from a pixel shader).

#ifndef __C_VULKAN_HLSL_LEGACY_H_INCLUDED__
#define __C_VULKAN_HLSL_LEGACY_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include <set>
#include <string>
#include "irrTypes.h"
#include "EShaderTypes.h"

namespace irr
{
	namespace video
	{
		//! Rewrites one graphics stage's source: the top-level file first, then each file it includes.
		class CVulkanHlslLegacyRewriter
		{
		public:
			/** \param stage stage being compiled; decides which side of its interface a struct is on.
			\param entryPoint entry function, whose signature names the interface structs. */
			CVulkanHlslLegacyRewriter(E_SHADER_TYPE stage, const c8* entryPoint);

			//! Prepends the D3D9 sampler emulation and rewrites the top-level source.
			/** \param text source, rewritten in place; lines after the prelude keep their numbers.
			\param sourceName name diagnostics should show, or 0. */
			void rewriteMain(std::string& text, const c8* sourceName);

			//! Rewrites a file the source includes, with what the top-level source revealed.
			/** \param text included file, rewritten in place. */
			void rewriteInclude(std::string& text);

			//! Whether a D3D9 sampler type was met: DXC at -Od cannot legalize the structs that emulate them.
			bool usesLegacySamplers() const { return LegacySamplers; }

		private:
			void rewrite(std::string& text);

			E_SHADER_TYPE Stage;
			std::string EntryPoint;
			std::set<std::string> InputStructs;
			std::set<std::string> OutputStructs;
			bool EntryFound;
			bool LegacySamplers;
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
