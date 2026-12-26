// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Compiled HLSL kept between two runs, the same for every driver: what FXC or DXC made of a source
// is read from SIrrlichtCreationParameters::PipelineCacheDirectory instead of compiled again.
//
// A file is named by everything the compiler was given but the includes, which are only known once
// it has run. The file lists those it opened with a hash of each, and serves as long as every one
// of them, looked up again as the compiler would, still has that content.

#ifndef __C_SHADER_CACHE_H_INCLUDED__
#define __C_SHADER_CACHE_H_INCLUDED__

#include "irrTypes.h"
#include "path.h"
#include "IVideoDriver.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace irr
{
namespace video
{
	//! All a compile depends on, except for the includes.
	class CShaderCacheKey
	{
	public:
		//! \param kind What comes out: "DXBC", "DXIL" or "SPIR-V".
		explicit CShaderCacheKey(const c8* kind) { addText(kind); }

		void addBytes(const void* data, size_t size);
		//! 0 is not the same as "".
		void addText(const c8* text);
		void addText(const wchar_t* text);
		void addNumber(u64 number);
		//! The content of a DLL of the compiler, which has to be loaded. Without it nothing is cached.
		void addLibrary(const wchar_t* name, bool required = true);

		bool isUsable() const { return Usable; }

		typedef std::array<u8, 32> Digest;
		Digest getDigest() const;

	private:
		std::vector<u8> Bytes;
		bool Usable = true;
	};

	//! The files a compiler includes: opens them for it and notes what they were.
	class CShaderIncludes
	{
	public:
		/** \return false when there is no such file. It must not log that: a lookup asks as well. */
		typedef std::function<bool(const std::string& name, std::vector<c8>& out)> Reader;

		explicit CShaderIncludes(const Reader& reader) : Read(reader) {}

		struct SOpened
		{
			std::string Name;	//!< as the compiler asked for it
			u64 Size;			//!< NotThere if there was none
			u64 Hash;			//!< of the file, before any rewriting
		};
		static const u64 NotThere = ~0ull;

		//! For the include handler of a compiler.
		bool open(const std::string& name, std::vector<c8>& out);

		//! Whether the files are now what they were.
		bool matches(const std::vector<SOpened>& opened) const;

		const std::vector<SOpened>& getOpened() const { return Opened; }
		//! A file was edited while the compiler ran, so it is not known what the code was made of.
		bool isMixed() const { return Mixed; }

	private:
		SOpened look(const std::string& name, std::vector<c8>& out) const;

		Reader Read;
		std::vector<SOpened> Opened;
		bool Mixed = false;
	};

	//! One per device, shared with its deferred contexts. For any thread.
	class CShaderCache
	{
	public:
		~CShaderCache();

		//! \param directory PipelineCacheDirectory. Without one get() only compiles and counts.
		//! \param verify VerifyShaderCache.
		//! \param readOnly ReadOnlyShaderCache.
		void init(const io::path& directory, bool verify, bool readOnly);

		/** \param store To be cleared when the code should not be kept. true at first.
		\return false when it did not compile. */
		typedef std::function<bool(std::vector<u8>& code, bool& store)> Compiler;
		//! Whether two outputs that differ are the same code, for a compiler that never writes the same bytes twice.
		typedef std::function<bool(const std::vector<u8>& a, const std::vector<u8>& b)> Comparer;

		//! The code for `key`, from the file or from `compile`. Of several threads with one key, one compiles.
		/** \param label For the log.
		\param includes Those `compile` uses. */
		bool get(const CShaderCacheKey& key, CShaderIncludes& includes, const c8* label, const Compiler& compile,
			std::vector<u8>& outCode, const Comparer& same = Comparer());

		SShaderCompileStatistics getStatistics() const;

	private:
		struct SVariant
		{
			std::vector<CShaderIncludes::SOpened> Includes;
			std::vector<u8> Code;
		};
		class CTurn;

		static bool parse(const std::vector<u8>& content, const CShaderCacheKey::Digest& digest, std::vector<SVariant>& out);
		static void serialize(const CShaderCacheKey::Digest& digest, const std::vector<SVariant>& variants, std::vector<u8>& out);
		void removeOld() const;

		std::filesystem::path Folder;
		bool Verify = false;
		bool ReadOnly = false;

		std::mutex Mutex;
		std::condition_variable TurnOver;
		//! What some thread is reading or compiling.
		std::set<CShaderCacheKey::Digest> Busy;

		std::atomic<u32> Compiled = 0, Loaded = 0, Mismatched = 0;
		std::atomic<bool> WriteFailed = false;
	};

} // end namespace video
} // end namespace irr

#endif
