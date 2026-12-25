// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Every pipeline of a device, for the drivers whose API has pipeline objects (D3D12 and Vulkan):
// shared by the immediate driver and its deferred contexts, and kept between two runs when
// SIrrlichtCreationParameters::PipelineCacheDirectory is set.
//
// The file has two parts. The recipes (key and vertex layout of each pipeline) are ours: they tell
// which pipelines a shader is going to need, so that background threads create them as soon as that
// shader is registered, see prepare(). The native part is what the API saved of the compiled ones. It
// may be refused after a driver update; the recipes stay good, and the pipelines are compiled again.
//
// Keys go by content. The caches of the contexts in front of this one go by address, without a lock.

#ifndef __C_PIPELINE_STORE_H_INCLUDED__
#define __C_PIPELINE_STORE_H_INCLUDED__

#include "IVideoDriver.h"
#include "CPipelineCacheFile.h"
#include "os.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace irr
{
namespace video
{
	//! The background threads that create pipelines and write the file.
	class CPipelineJobs
	{
	public:
		~CPipelineJobs() { stop(); }

		void add(const std::function<void()>& job);
		//! Forgets what waits, and returns once what runs is done. Nothing is accepted from then on.
		void stop();
		//! Waiting or running.
		u32 getPending() const;

	private:
		void work();

		mutable std::mutex Mutex;
		std::condition_variable Added;
		std::deque<std::function<void()>> Jobs;
		std::vector<std::thread> Workers;
		u32 Running = 0;
		bool Stopped = false;
	};

	//! For the content of the file.
	class CPipelineWriter
	{
	public:
		template <class T> void put(const T& value)
		{
			static_assert(std::is_trivially_copyable<T>::value, "written as bytes");
			putBytes(&value, sizeof(T));
		}
		void putBytes(const void* data, size_t size)
		{
			const u8* const bytes = static_cast<const u8*>(data);
			Content.insert(Content.end(), bytes, bytes + size);
		}
		template <class T> void putAll(const std::vector<T>& values)
		{
			put((u32)values.size());
			for (const T& value : values)
				put(value);
		}
		void putText(const std::string& text)
		{
			put((u32)text.size());
			putBytes(text.data(), text.size());
		}

		std::vector<u8> Content;
	};

	class CPipelineReader
	{
	public:
		explicit CPipelineReader(const std::vector<u8>& content) : Next(content.data()), Left(content.size()) {}

		template <class T> bool take(T& value)
		{
			static_assert(std::is_trivially_copyable<T>::value, "read as bytes");
			if (Left < sizeof(T))
				return false;
			memcpy(&value, Next, sizeof(T));
			skip(sizeof(T));
			return true;
		}
		template <class T> bool takeAll(std::vector<T>& values)
		{
			u32 count = 0;
			if (!take(count) || count > Left / sizeof(T))
				return false;
			values.resize(count);
			for (T& value : values)
				take(value);
			return true;
		}
		bool takeText(std::string& text)
		{
			u32 size = 0;
			if (!take(size) || size > Left)
				return false;
			text.assign(reinterpret_cast<const char*>(Next), size);
			skip(size);
			return true;
		}
		//! All there is.
		void takeRest(std::vector<u8>& out)
		{
			out.assign(Next, Next + Left);
			skip(Left);
		}

	private:
		void skip(size_t size)
		{
			Next += size;
			Left -= size;
		}

		const u8* Next;
		size_t Left;
	};

	//! What a pipeline was created from, for the statistics and the file.
	struct SPipelineOrigin
	{
		bool Saved = false;		//!< the native part of the file has it; the creator updates this
		bool Loaded = false;	//!< set by the creator when it was taken from there
	};

	/** \param Key Everything a pipeline is made of, by content. Trivially copyable, with operator==, computeHash()
	and getShadersHash(), the hash of what is known when a shader is registered.
	\param Layout What the key only has a hash of, with write(CPipelineWriter&) const and read(CPipelineReader&).
	\param Pipeline A handle, false when null. */
	template <class Key, class Layout, class Pipeline>
	class CPipelineStore
	{
	public:
		//! Of the calling thread or a background one. Null when it failed, already logged.
		typedef std::function<Pipeline(const Key& key, const Layout& layout, SPipelineOrigin& origin)> Creator;

		virtual ~CPipelineStore() {}

		bool isSaving() const { return File.isEnabled(); }

		//! The pipeline for a draw. Blocks for as long as it takes; one that another thread creates is waited for.
		Pipeline obtain(const Key& key, const Layout& layout, const Creator& create)
		{
			std::unique_lock<std::mutex> lock(Mutex);
			SNode& node = getNode(key, layout);
			SEntry& entry = node.second;
			entry.Used = true;
			while (entry.State == EState::Creating)
				Created.wait(lock);
			// Idle, or queued: the thread that comes to that job finds it taken.
			if (entry.State != EState::Ready)
				createNow(node, create, lock);
			return entry.Object;
		}

		//! Creates in the background all this shader was drawn with in earlier runs.
		void prepare(u64 shadersHash, const Creator& create)
		{
			std::lock_guard<std::mutex> lock(Mutex);
			const auto known = ByShaders.equal_range(shadersHash);
			for (auto it = known.first; it != known.second; ++it)
				enqueue(*it->second, create);
		}

		//! Creates this one in the background, whether an earlier run had it or not.
		void prepare(const Key& key, const Layout& layout, const Creator& create)
		{
			std::lock_guard<std::mutex> lock(Mutex);
			SNode& node = getNode(key, layout);
			node.second.Used = true;
			enqueue(node, create);
		}

		//! For a pipeline that is kept elsewhere.
		void count(bool loaded, bool prepared)
		{
			std::lock_guard<std::mutex> lock(Mutex);
			countLocked(loaded, prepared);
		}

		//! Before what the creators use goes away. Pipelines are still created for draws, nothing in the background.
		void stopJobs() { Jobs.stop(); }

		//! Any other work for the background.
		void run(const std::function<void()>& job) { Jobs.add(job); }

		SPipelineCacheStatistics getStatistics() const
		{
			SPipelineCacheStatistics out;
			{
				std::lock_guard<std::mutex> lock(Mutex);
				out = Statistics;
			}
			out.Pending = Jobs.getPending();
			return out;
		}

		//! Writes the file in the background if there is anything new for it.
		void save()
		{
			if (File.isEnabled())
				Jobs.add([this] { write(false); });
		}

	protected:
		//! Reads the file. \return the native part, empty without one.
		std::vector<u8> open(const io::path& directory, const c8* api, u32 vendor, u32 device, u32 format)
		{
			File.init(directory, api, vendor, device, format);
			std::vector<u8> content, native;
			if (File.read(content))
			{
				CPipelineReader in(content);
				if (readRecipes(in))
					in.takeRest(native);
				else
					Entries.clear();
			}
			for (SNode& node : Entries)
				ByShaders.emplace(node.first.getShadersHash(), &node);
			return native;
		}

		void disableSaving() { File.init(io::path(), "", 0, 0, 0); }

		//! The native part was refused: all has to be compiled again.
		void forgetSaved()
		{
			std::lock_guard<std::mutex> lock(Mutex);
			for (SNode& node : Entries)
				node.second.Saved = false;
		}

		//! To be called by the destructor of the derived class, which has what is still needed here.
		void close(const c8* name)
		{
			Jobs.stop();
			if (File.isEnabled())
			{
				c8 text[96];
				snprintf(text, sizeof(text), "%u compiled, %u loaded, %u of them in the background",
					Statistics.Compiled, Statistics.Loaded, Statistics.Prepared);
				os::Printer::log(name, text, ELL_INFORMATION);
				write(true);
			}
			ByShaders.clear();
			disableSaving();
		}

		//! Every pipeline, once nothing else uses the store. They are not released by it.
		template <class T> void forEach(const T& use)
		{
			for (SNode& node : Entries)
				if (node.second.Object)
					use(node.first, node.second.Object, node.second.Saved, isKept(node.second));
		}
		void clear() { Entries.clear(); }

		//! Appends the native part. False when it cannot be had.
		/** \param last No other thread uses the store any more.
		\param expired Some pipelines in it are not wanted any longer, or are not what their name says. */
		virtual bool writeNative(CPipelineWriter& out, bool last, bool expired) = 0;

		//! A pipeline of the native part does not match its key.
		void setMismatch()
		{
			std::lock_guard<std::mutex> lock(Mutex);
			Mismatch = true;
		}

	private:
		enum class EState { Idle, Queued, Creating, Ready };

		struct SEntry
		{
			Layout Recipe;
			Pipeline Object = Pipeline();
			EState State = EState::Idle;
			bool Saved = false;		//!< the native part has it
			bool FromFile = false;
			bool Used = false;		//!< asked for in this run
			u32 Age = 0;			//!< runs since it was last used, before this one
			u32 WrittenAge = 0;		//!< what the file says
		};

		struct SKeyHash
		{
			size_t operator()(const Key& key) const { return key.computeHash(); }
		};
		typedef std::unordered_map<Key, SEntry, SKeyHash> SEntries;
		typedef typename SEntries::value_type SNode;

		//! A pipeline no run asked for in this many is forgotten.
		static const u32 MaxAge = 20;
		static u32 getAge(const SEntry& entry) { return entry.Used ? 0 : entry.Age + 1; }
		//! Neither a failure of this run nor one that got too old.
		static bool isKept(const SEntry& entry) { return (entry.Object || entry.FromFile) && getAge(entry) <= MaxAge; }

		//! References to nodes stay valid: none is removed before clear().
		SNode& getNode(const Key& key, const Layout& layout)
		{
			const auto found = Entries.find(key);
			if (found != Entries.end())
				return *found;
			SNode& node = *Entries.emplace(key, SEntry()).first;
			node.second.Recipe = layout;
			return node;
		}

		void enqueue(SNode& node, const Creator& create)
		{
			if (node.second.State != EState::Idle)
				return;
			node.second.State = EState::Queued;
			Jobs.add([this, &node, create]
			{
				std::unique_lock<std::mutex> lock(Mutex);
				if (node.second.State != EState::Queued)
					return; // a draw was faster
				createNow(node, create, lock);
				if (node.second.State == EState::Ready)
					++Statistics.Prepared;
			});
		}

		//! The entry is this thread's until it leaves the Creating state.
		void createNow(SNode& node, const Creator& create, std::unique_lock<std::mutex>& lock)
		{
			SEntry& entry = node.second;
			entry.State = EState::Creating;
			SPipelineOrigin origin;
			origin.Saved = entry.Saved;
			lock.unlock();
			const Pipeline object = create(node.first, entry.Recipe, origin);
			lock.lock();
			entry.Object = object;
			entry.Saved = origin.Saved;
			entry.State = object ? EState::Ready : EState::Idle;
			if (object)
				countLocked(origin.Loaded, false);
			Created.notify_all();
		}

		void countLocked(bool loaded, bool prepared)
		{
			++(loaded ? Statistics.Loaded : Statistics.Compiled);
			Statistics.Prepared += prepared;
			Changed = Changed || !loaded;
		}

		bool readRecipes(CPipelineReader& in)
		{
			u32 count = 0;
			if (!in.take(count))
				return false;
			for (; count; --count)
			{
				Key key;
				SEntry entry;
				if (!in.take(key) || !in.take(entry.Age) || !in.take(entry.Saved) || !entry.Recipe.read(in))
					return false;
				entry.WrittenAge = entry.Age;
				entry.FromFile = true;
				Entries.emplace(key, entry);
			}
			return true;
		}

		void write(bool last)
		{
			std::lock_guard<std::mutex> writing(WriteMutex);
			CPipelineWriter out;
			bool expired = false;
			{
				std::lock_guard<std::mutex> lock(Mutex);
				bool aged = false;
				for (const SNode& node : Entries)
				{
					expired = expired || (node.second.Saved && !isKept(node.second));
					aged = aged || getAge(node.second) != node.second.WrittenAge;
				}
				expired = expired || Mismatch;
				if (!Changed && !(last && (aged || expired)))
					return;
				if (!last)
					writeRecipes(out);
				Changed = false;
			}
			// The recipes come first in the file and in time: the native part has all they say it has. At the end it
			// may be made anew instead, which changes what it has.
			CPipelineWriter native;
			const bool done = writeNative(native, last, last && expired);
			if (last)
				writeRecipes(out);
			// Past this it is not worth its size any more, and starts again.
			if (native.Content.size() < MaxNativeSize)
				out.putBytes(native.Content.data(), native.Content.size());
			if (done && File.write(out.Content.data(), out.Content.size()))
				return;
			os::Printer::log("The pipeline cache file could not be written", ELL_WARNING);
			std::lock_guard<std::mutex> lock(Mutex);
			Changed = true;
		}

		void writeRecipes(CPipelineWriter& out)
		{
			u32 count = 0;
			for (const SNode& node : Entries)
				count += isKept(node.second);
			out.put(count);
			for (SNode& node : Entries)
			{
				SEntry& entry = node.second;
				if (!isKept(entry))
					continue;
				entry.WrittenAge = getAge(entry);
				out.put(node.first);
				out.put(entry.WrittenAge);
				out.put(entry.Saved);
				entry.Recipe.write(out);
			}
		}

		static const size_t MaxNativeSize = 256u * 1024 * 1024;

		CPipelineCacheFile File;
		std::mutex WriteMutex;

		//! Guards all below.
		mutable std::mutex Mutex;
		std::condition_variable Created;
		SEntries Entries;
		std::unordered_multimap<u64, SNode*> ByShaders; //!< those of the file
		SPipelineCacheStatistics Statistics;
		bool Changed = false;	//!< compiled something the file does not have
		bool Mismatch = false;

	protected:
		//! Last: its threads use all of the above.
		CPipelineJobs Jobs;
	};

} // end namespace video
} // end namespace irr

#endif
