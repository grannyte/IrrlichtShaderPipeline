// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// The file under SIrrlichtCreationParameters::PipelineCacheDirectory a driver keeps its compiled
// pipelines in between two runs. The content is the driver's own; this only names, checks and
// replaces the file, so that a damaged or foreign one is read as no file at all.

#ifndef __C_PIPELINE_CACHE_FILE_H_INCLUDED__
#define __C_PIPELINE_CACHE_FILE_H_INCLUDED__

#include "irrTypes.h"
#include "path.h"
#include <vector>
#include <string>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#define _getpid getpid
#endif

namespace irr
{
namespace video
{
	//! FNV-1a taken eight bytes at a time; pass the previous result as `seed` to continue it.
	inline u64 hashPipelineBytes(const void* data, size_t size, u64 seed = 0xcbf29ce484222325ull)
	{
		const u8* bytes = static_cast<const u8*>(data);
		u64 h = seed;
		for (; size >= 8; size -= 8, bytes += 8)
		{
			u64 word;
			memcpy(&word, bytes, 8);
			h = (h ^ word) * 0x100000001b3ull;
			h ^= h >> 32; // the product only carries upwards
		}
		for (; size; --size, ++bytes)
			h = (h ^ *bytes) * 0x100000001b3ull;
		return h;
	}

	class CPipelineCacheFile
	{
	public:
		/** \param directory SIrrlichtCreationParameters::PipelineCacheDirectory, empty for no file.
		\param api Prefix of the file name, "vulkan" or "d3d12".
		\param vendor,device PCI ids: every adapter has a file of its own.
		\param format What the content was written with; a file of another format is ignored. */
		void init(const io::path& directory, const c8* api, u32 vendor, u32 device, u32 format)
		{
			Format = format;
			File.clear();
			if (directory.size() == 0)
				return;
			c8 name[96];
#ifdef _DEBUG
			// The validation of a debug build alters what the driver compiles.
			const c8* const suffix = "-debug";
#else
			const c8* const suffix = "";
#endif
			snprintf(name, sizeof(name), "%s-%04x-%04x%s.psocache", api, vendor, device, suffix);
			File = getPath(directory) / name;
		}

		//! For a file with a name of its own.
		void init(const std::filesystem::path& file, u32 format)
		{
			Format = format;
			File = file;
		}

		//! PipelineCacheDirectory is UTF-8 whatever the code page of the process.
		static std::filesystem::path getPath(const io::path& directory)
		{
			return std::filesystem::path(std::u8string(directory.c_str(), directory.c_str() + directory.size()));
		}

		static const c8* getTemporaryExtension() { return ".tmp"; }

		bool isEnabled() const { return !File.empty(); }

		//! False when there is no file, or none this build can use.
		bool read(std::vector<u8>& out) const
		{
			out.clear();
			if (!isEnabled())
				return false;
			std::ifstream stream(File, std::ios::binary | std::ios::ate);
			if (!stream)
				return false;
			const std::streamoff total = stream.tellg();
			SHeader header;
			if (total < (std::streamoff)sizeof(header) || (u64)total > MaxFileSize)
				return false;
			stream.seekg(0);
			if (!stream.read(reinterpret_cast<char*>(&header), sizeof(header)) ||
				header.Magic != Magic || header.Format != Format ||
				header.Size != (u64)total - sizeof(header))
				return false;
			out.resize((size_t)header.Size);
			if (!out.empty() && !stream.read(reinterpret_cast<char*>(out.data()), (std::streamsize)out.size()))
				out.clear();
			if (out.size() != header.Size || hashPipelineBytes(out.data(), out.size()) != header.Checksum)
				out.clear();
			return !out.empty();
		}

		//! Written beside the old file and renamed over it: a reader sees one or the other, whole.
		bool write(const void* data, size_t size) const
		{
			if (!isEnabled() || !size || size > MaxFileSize - sizeof(SHeader))
				return false;
			std::error_code error;
			std::filesystem::create_directories(File.parent_path(), error);
			std::filesystem::path temporary = File;
			// Two drivers may close at once, in one process or in two.
			temporary += "." + std::to_string(_getpid()) + "." + std::to_string((u64)(size_t)this) + getTemporaryExtension();
			SHeader header;
			header.Magic = Magic;
			header.Format = Format;
			header.Size = size;
			header.Checksum = hashPipelineBytes(data, size);
			bool ok = false;
			{
				std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
				ok = stream.write(reinterpret_cast<const char*>(&header), sizeof(header)) &&
					stream.write(static_cast<const char*>(data), (std::streamsize)size) && stream.flush();
			}
			if (ok)
			{
				std::filesystem::rename(temporary, File, error);
				ok = !error;
			}
			if (!ok)
				std::filesystem::remove(temporary, error);
			return ok;
		}

	private:
		struct SHeader
		{
			u32 Magic;
			u32 Format;
			u64 Size;
			u64 Checksum;
		};
		static const u32 Magic = 0x43505249; // "IRPC"
		//! Past this the file is dropped and started again.
		static const u64 MaxFileSize = 512ull * 1024 * 1024;

		std::filesystem::path File;
		u32 Format = 0;
	};

} // end namespace video
} // end namespace irr

#endif
