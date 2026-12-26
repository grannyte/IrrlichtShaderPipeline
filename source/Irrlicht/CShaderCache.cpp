// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CShaderCache.h"
#include "CPipelineCacheFile.h"
#include "aesGladman/sha2.h"
#include "os.h"
#include <chrono>
#include <fstream>
#include <map>
#include <string.h>
#include <wchar.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace irr
{
namespace video
{
	namespace
	{
		//! Of the content of a file. Another one is read as no file.
		const u32 FileFormat = 1;
		const wchar_t* const FileExtension = L".shader";
		//! Sets of includes one source is kept with, the last used first.
		const size_t MaxVariants = 8;
		//! A file nobody read for that long goes away.
		const std::chrono::hours MaxAge(24 * 90);
		//! How often the date of a file that is read is brought up to date.
		const std::chrono::hours DateStep(24);

		//! The path of a loaded DLL and the hash of its file, 0 when there is none.
		u64 identifyLibrary(const wchar_t* name)
		{
#ifdef _WIN32
			const HMODULE module = GetModuleHandleW(name);
			if (!module)
				return 0;
			std::wstring path(32768, L'\0');
			path.resize(GetModuleFileNameW(module, &path[0], (DWORD)path.size()));

			static std::mutex mutex;
			static std::map<std::wstring, u64> known;
			std::lock_guard<std::mutex> lock(mutex);
			u64& hash = known[path];
			if (!hash)
			{
				std::ifstream stream(std::filesystem::path(path), std::ios::binary | std::ios::ate);
				const std::streamoff size = stream ? (std::streamoff)stream.tellg() : 0;
				std::vector<c8> bytes((size_t)(size > 0 ? size : 0));
				stream.seekg(0);
				if (!bytes.empty() && stream.read(bytes.data(), size))
					hash = hashPipelineBytes(bytes.data(), bytes.size());
			}
			return hash;
#else
			(void)name;
			return 0;
#endif
		}

		void append(std::vector<u8>& out, const void* data, size_t size)
		{
			const u8* const bytes = static_cast<const u8*>(data);
			out.insert(out.end(), bytes, bytes + size);
		}

		void append(std::vector<u8>& out, u64 number)
		{
			append(out, &number, sizeof(number));
		}

		//! Reads what append() wrote, never past the end.
		struct SParser
		{
			const u8* At;
			size_t Left;

			bool take(void* out, u64 size)
			{
				if (size > Left)
					return false;
				if (size)
					memcpy(out, At, (size_t)size);
				At += size;
				Left -= (size_t)size;
				return true;
			}
			bool take(u64& number) { return take(&number, sizeof(number)); }
			template <class T> bool takeSized(T& out)
			{
				u64 size = 0;
				if (!take(size) || size > Left)
					return false;
				out.resize((size_t)size);
				return take(size ? &out[0] : 0, size);
			}
		};
	}

	void CShaderCacheKey::addBytes(const void* data, size_t size)
	{
		// With the size in front, two parts can not pass for two others.
		append(Bytes, (u64)size);
		append(Bytes, data, size);
	}

	void CShaderCacheKey::addText(const c8* text)
	{
		if (text)
			addBytes(text, strlen(text));
		else
			append(Bytes, ~0ull);
	}

	void CShaderCacheKey::addText(const wchar_t* text)
	{
		if (text)
			addBytes(text, wcslen(text) * sizeof(wchar_t));
		else
			append(Bytes, ~0ull);
	}

	void CShaderCacheKey::addNumber(u64 number)
	{
		append(Bytes, number);
	}

	void CShaderCacheKey::addLibrary(const wchar_t* name, bool required)
	{
		const u64 identity = identifyLibrary(name);
		addText(name);
		addNumber(identity);
		if (required && !identity)
			Usable = false;
	}

	CShaderCacheKey::Digest CShaderCacheKey::getDigest() const
	{
		Digest digest;
		sha256_ctx context;
		sha256_begin(&context);
		sha256_hash(Bytes.data(), (unsigned long)Bytes.size(), &context);
		sha256_end(digest.data(), &context);
		return digest;
	}

	CShaderIncludes::SOpened CShaderIncludes::look(const std::string& name, std::vector<c8>& out) const
	{
		out.clear();
		SOpened result = { name, NotThere, 0 };
		if (Read && Read(name, out))
		{
			result.Size = out.size();
			result.Hash = hashPipelineBytes(out.data(), out.size());
		}
		return result;
	}

	bool CShaderIncludes::open(const std::string& name, std::vector<c8>& out)
	{
		const SOpened now = look(name, out);
		for (const SOpened& before : Opened)
			if (before.Name == name)
			{
				Mixed = Mixed || before.Size != now.Size || before.Hash != now.Hash;
				return now.Size != NotThere;
			}
		Opened.push_back(now);
		return now.Size != NotThere;
	}

	bool CShaderIncludes::matches(const std::vector<SOpened>& opened) const
	{
		std::vector<c8> content;
		for (const SOpened& before : opened)
		{
			const SOpened now = look(before.Name, content);
			if (now.Size != before.Size || now.Hash != before.Hash)
				return false;
		}
		return true;
	}

	//! Holds a key for one thread. Also gives it back when the compiler throws.
	class CShaderCache::CTurn
	{
	public:
		CTurn(CShaderCache& cache, const CShaderCacheKey::Digest& digest) : Cache(cache), Digest(digest)
		{
			std::unique_lock<std::mutex> lock(Cache.Mutex);
			Cache.TurnOver.wait(lock, [this] { return Cache.Busy.find(Digest) == Cache.Busy.end(); });
			Cache.Busy.insert(Digest);
		}
		~CTurn()
		{
			{
				std::lock_guard<std::mutex> lock(Cache.Mutex);
				Cache.Busy.erase(Digest);
			}
			Cache.TurnOver.notify_all();
		}

	private:
		CTurn(const CTurn&);
		CTurn& operator=(const CTurn&);

		CShaderCache& Cache;
		const CShaderCacheKey::Digest Digest;
	};

	CShaderCache::~CShaderCache()
	{
		if (Folder.empty())
			return;
		if (!ReadOnly)
			removeOld();
		const core::stringc text = core::stringc(Compiled.load()) + " compiled, " + core::stringc(Loaded.load()) + " loaded";
		os::Printer::log("Shader cache: shaders", text.c_str(), ELL_INFORMATION);
	}

	void CShaderCache::init(const io::path& directory, bool verify, bool readOnly)
	{
		Verify = verify;
		ReadOnly = readOnly;
		if (directory.size())
			Folder = CPipelineCacheFile::getPath(directory) / L"shaders";
	}

	SShaderCompileStatistics CShaderCache::getStatistics() const
	{
		SShaderCompileStatistics result;
		result.Compiled = Compiled;
		result.Loaded = Loaded;
		result.Mismatched = Mismatched;
		return result;
	}

	bool CShaderCache::get(const CShaderCacheKey& key, CShaderIncludes& includes, const c8* label, const Compiler& compile,
		std::vector<u8>& outCode, const Comparer& same)
	{
		outCode.clear();
		bool store = true;
		if (Folder.empty() || !key.isUsable())
		{
			++Compiled;
			return compile(outCode, store);
		}

		const CShaderCacheKey::Digest digest = key.getDigest();
		std::wstring name;
		for (u8 byte : digest)
		{
			name += L"0123456789abcdef"[byte >> 4];
			name += L"0123456789abcdef"[byte & 15];
		}
		const std::filesystem::path path = Folder / (name + FileExtension);
		CPipelineCacheFile file;
		file.init(path, FileFormat);

		const CTurn turn(*this, digest);
		std::vector<SVariant> variants;
		std::vector<u8> content;
		if (file.read(content) && !parse(content, digest, variants))
			variants.clear();
		size_t found = 0;
		while (found < variants.size() && !includes.matches(variants[found].Includes))
			++found;
		const bool known = found < variants.size();

		if (known && !Verify)
		{
			outCode.swap(variants[found].Code);
			++Loaded;
			if (ReadOnly)
				return true;
			std::error_code error;
			const std::filesystem::file_time_type now = std::filesystem::file_time_type::clock::now();
			const std::filesystem::file_time_type date = std::filesystem::last_write_time(path, error);
			if (!error && now - date > DateStep)
				std::filesystem::last_write_time(path, now, error);
			return true;
		}

		++Compiled;
		if (!compile(outCode, store))
			return false;
		if (known)
		{
			if (variants[found].Code == outCode || (same && same(variants[found].Code, outCode)))
			{
				outCode.swap(variants[found].Code); // the very bytes the saved pipelines were made of
				return true;
			}
			++Mismatched;
			os::Printer::log("Shader cache: the compiler gives other code than the saved one", label, ELL_ERROR);
			variants.erase(variants.begin() + found);
		}
		if (ReadOnly || !store || includes.isMixed())
			return true;

		SVariant fresh;
		fresh.Includes = includes.getOpened();
		fresh.Code = outCode;
		variants.insert(variants.begin(), fresh);
		if (variants.size() > MaxVariants)
			variants.resize(MaxVariants);
		serialize(digest, variants, content);
		if (!file.write(content.data(), content.size()) && !WriteFailed.exchange(true))
			os::Printer::log("Shader cache: a file could not be written, more will not be said", label, ELL_WARNING);
		return true;
	}

	bool CShaderCache::parse(const std::vector<u8>& content, const CShaderCacheKey::Digest& digest, std::vector<SVariant>& out)
	{
		SParser parser = { content.data(), content.size() };
		CShaderCacheKey::Digest saved;
		u64 count = 0;
		if (!parser.take(saved.data(), saved.size()) || saved != digest || !parser.take(count) || count > MaxVariants)
			return false;
		out.resize((size_t)count);
		for (SVariant& variant : out)
		{
			u64 includes = 0;
			if (!parser.take(includes))
				return false;
			for (; includes; --includes)
			{
				CShaderIncludes::SOpened opened;
				if (!parser.takeSized(opened.Name) || !parser.take(opened.Size) || !parser.take(opened.Hash))
					return false;
				variant.Includes.push_back(opened);
			}
			if (!parser.takeSized(variant.Code) || variant.Code.empty())
				return false;
		}
		return parser.Left == 0;
	}

	void CShaderCache::serialize(const CShaderCacheKey::Digest& digest, const std::vector<SVariant>& variants, std::vector<u8>& out)
	{
		out.clear();
		append(out, digest.data(), digest.size());
		append(out, (u64)variants.size());
		for (const SVariant& variant : variants)
		{
			append(out, (u64)variant.Includes.size());
			for (const CShaderIncludes::SOpened& opened : variant.Includes)
			{
				append(out, (u64)opened.Name.size());
				append(out, opened.Name.data(), opened.Name.size());
				append(out, opened.Size);
				append(out, opened.Hash);
			}
			append(out, (u64)variant.Code.size());
			append(out, variant.Code.data(), variant.Code.size());
		}
	}

	void CShaderCache::removeOld() const
	{
		const std::filesystem::file_time_type now = std::filesystem::file_time_type::clock::now();
		std::error_code error, ignored;
		std::vector<std::filesystem::path> old;
		for (std::filesystem::directory_iterator at(Folder, error), end; !error && at != end; at.increment(error))
		{
			const bool temporary = at->path().extension() == CPipelineCacheFile::getTemporaryExtension();
			if (!temporary && at->path().extension() != FileExtension)
				continue;
			// A temporary file only stays behind when its process ended while writing.
			const std::filesystem::file_time_type date = at->last_write_time(ignored);
			if (!ignored && now - date > (temporary ? DateStep : MaxAge))
				old.push_back(at->path());
		}
		for (const std::filesystem::path& path : old)
			std::filesystem::remove(path, ignored);
	}

} // end namespace video
} // end namespace irr
