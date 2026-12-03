// FO76Loader: lets Fallout 4 read original Fallout 76 models, materials, animations
// and behaviours.
//
// The engine finds and opens the files itself, loose or in an archive. This plugin
// steps in between opening and parsing, and hands the parser a translated copy.
// Files that are not from Fallout 76 pass through untouched. Gloss maps are the one
// thing written to disk: they are built once and kept in Data\textures\fo76loader.
#include <RE/Fallout.h>
#include <F4SE/F4SE.h>
#include <REX/LOG.h>

#include "ReplayStream.h"
#include "Textures.h"
#include "Translate.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <utility>

namespace
{
	// Everything below was read from this executable; layouts differ in others.
	constexpr REL::Version kGame{ 1, 11, 240, 0 };

	constexpr REL::ID kBSStreamVtable{ 605694 };
	constexpr REL::ID kLoadStream{ 2276179 };
	constexpr REL::ID kReadMaterialFile{ 2274954 };
	constexpr REL::ID kParseBinaryMaterial{ 2316346 };
	constexpr REL::ID kGetOrCreateStream{ 2269490 };
	constexpr REL::ID kFileStream{ 2269830 };         // BSResourceNiBinaryStream(file, writeable, location, fullReadHint)
	constexpr REL::ID kCloseFileStream{ 2269832 };    // ~BSResourceNiBinaryStream

	constexpr REL::ID kHkLoaderLoad{ 2260517 };       // hkLoader::load
	constexpr REL::ID kSerializeLoad{ 2256095 };      // hkSerializeUtil::load
	constexpr REL::ID kOpenMemory{ 2259341 };         // hkIstream(const void*, int)
	constexpr REL::ID kCloseMemory{ 2259343 };        // ~hkIstream

	constexpr REL::ID kOffsetsLoad{ 2256720 };        // SubgraphAndOffsetDBData::Load
	constexpr REL::ID kOffsetsParse{ 2256741 };
	constexpr REL::ID kClipsFolder{ 2256763 };        // reads ClipGeneratorData at start-up
	constexpr REL::ID kClipsParse{ 2256802 };
	constexpr REL::ID kEventsFolder{ 2188806 };       // reads AnimEventInfo at start-up
	constexpr REL::ID kEventsParse{ 2188838 };
	constexpr REL::ID kSpeedsLoad{ 2257106 };         // AnimationSpeedInformationDBData::Load
	constexpr REL::ID kSpeedsParse{ 2257824 };

	constexpr std::size_t    kLoadStreamSlot = 14;
	constexpr std::ptrdiff_t kIstrOffset = 0x398;
	constexpr std::ptrdiff_t kParseCallOffset = 0x1C0;

	std::atomic<std::uint32_t> g_nifs{ 0 }, g_materials{ 0 }, g_hkx{ 0 };

	// Fills a_in with the rest of a stream.
	template <class Read>
	void ReadRest(fo76::Bytes& a_in, Read a_read)
	{
		for (std::size_t n = 1; n != 0;) {
			const auto at = a_in.size();
			a_in.resize(at + 0x10000);
			n = a_read(a_in.data() + at, std::size_t{ 0x10000 });
			a_in.resize(at + n);
		}
	}

	// Redirects the 5-byte call at a_function + a_offset, if it is the expected one.
	template <class F>
	bool HookCall(const char* a_what, REL::ID a_function, std::ptrdiff_t a_offset, REL::ID a_target, F*& a_original, F* a_hook)
	{
		const auto site = REL::Relocation<std::uintptr_t>{ a_function }.address() + a_offset;
		const auto target = REL::Relocation<std::uintptr_t>{ a_target }.address();
		const auto rel = *reinterpret_cast<const std::int32_t*>(site + 1);
		if (*reinterpret_cast<const std::uint8_t*>(site) != 0xE8 || site + 5 + rel != target) {
			REX::ERROR("{} hook not installed: unexpected code at the call site", a_what);
			return false;
		}
		a_original = reinterpret_cast<F*>(target);
		REL::GetTrampoline().write_call<5>(site, a_hook);
		REX::INFO("{} hook installed", a_what);
		return true;
	}

	// ---- models ----

	class MemoryStream final : public RE::NiBinaryStream
	{
	public:
		explicit MemoryStream(const fo76::Bytes& a_data) : data(a_data) {}
		~MemoryStream() override = default;

		explicit operator bool() const override { return true; }

		void Seek(std::ptrdiff_t a_n) override
		{
			auto to = static_cast<std::ptrdiff_t>(pos) + a_n;
			pos = to < 0 ? 0 : std::min(static_cast<std::size_t>(to), data.size());
		}

		std::size_t GetPosition() const override { return pos; }

		void GetBufferInfo(BufferInfo& a_info) override
		{
			a_info = {};
			a_info.fileSize = data.size();
			a_info.absCurrentPos = pos;
		}

		std::size_t DoRead(void* a_to, std::size_t a_n) override
		{
			a_n = std::min(a_n, data.size() - pos);
			std::memcpy(a_to, data.data() + pos, a_n);
			pos += a_n;
			return a_n;
		}

		std::size_t DoWrite(const void*, std::size_t) override { return 0; }

	private:
		const fo76::Bytes& data;
		std::size_t        pos{ 0 };
	};

	using LoadStream_t = bool (*)(RE::NiStream*);
	LoadStream_t g_loadStream{ nullptr };

	bool LoadStream(RE::NiStream* a_this)
	{
		auto& istr = *reinterpret_cast<RE::NiBinaryStream**>(reinterpret_cast<std::uintptr_t>(a_this) + kIstrOffset);
		auto* original = istr;
		if (!original || original->absoluteCurrentPos != 0) {
			return g_loadStream(a_this);
		}

		// Just enough to see the stream number. Never seek back: see ReplayStream.h.
		std::uint8_t head[56];
		const auto   got = original->DoRead(head, sizeof(head));
		if (!fo76::LooksLikeFo76Nif(head, got)) {
			fo76::ReplayStream<RE::NiBinaryStream> replay(*original, head, got);
			istr = &replay;
			const bool ok = g_loadStream(a_this);
			original->absoluteCurrentPos = replay.absoluteCurrentPos;
			istr = original;
			return ok;
		}

		fo76::Bytes in(head, head + got), out;
		ReadRest(in, [&](void* a_to, std::size_t a_n) { return original->DoRead(a_to, a_n); });

		std::string why;
		const char* name = a_this->fileName;
		if (fo76::TranslateNif(in, out, why) != fo76::Result::kTranslated) {
			// Feeding the engine a stream-155 file could crash it: report "not loaded".
			REX::WARN("model skipped ({}): {}", why, name);
			return false;
		}

		MemoryStream mem(out);
		istr = &mem;
		const bool ok = g_loadStream(a_this);
		istr = original;
		++g_nifs;
		REX::INFO("model #{} {}: {}", g_nifs.load(), ok ? "loaded" : "REJECTED by engine", name);
		if (!why.empty()) {
			REX::WARN("{}: not everything was carried over ({})", name, why);
		}
		return ok;
	}

	// ---- materials ----

	// The engine's read cursor over a whole material file in memory.
	struct MaterialBuffer
	{
		const std::uint8_t* data;    // 00
		std::uint32_t       size;    // 08
		const std::uint8_t* cursor;  // 10
	};
	static_assert(offsetof(MaterialBuffer, cursor) == 0x10);

	// CommonLibF4's BSResource::Stream has the reference count at 0x0C; in 1.11.240
	// it is at 0x10. So the stream is handled raw here, never through a smart pointer.
	bool EngineSees(const std::string& a_path)
	{
		using Open_t = std::uint32_t (*)(const char*, void**, bool, void*);
		static REL::Relocation<Open_t> open{ kGetOrCreateStream };

		void*      stream = nullptr;
		const auto path = "textures\\" + a_path;
		const auto error = open(path.c_str(), &stream, false, nullptr);
		if (stream) {
			auto& flags = *reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uintptr_t>(stream) + 0x10);
			if (((std::atomic_ref(flags).fetch_sub(0x1000) - 0x1000) & 0xFFFFF000) == 0) {
				using Delete_t = void* (*)(void*, std::uint32_t);
				(*reinterpret_cast<Delete_t**>(stream))[0](stream, 1);
			}
		}
		return error == 0 && stream;
	}

	// Reads a whole game file (path below Data), loose or from an archive. The engine's
	// file stream holds a BSResource::Stream, so it is driven raw as well: its own
	// constructor and destructor, CommonLibF4's class only for the read call.
	bool ReadGameFile(const std::string& a_path, fo76::Bytes& a_out)
	{
		using Open_t = void* (*)(void*, const char*, bool, void*, bool);
		using Close_t = void (*)(void*);
		static REL::Relocation<Open_t>  open{ kFileStream };
		static REL::Relocation<Close_t> close{ kCloseFileStream };

		alignas(16) std::byte memory[0x30]{};
		const auto            at = reinterpret_cast<std::uintptr_t>(memory);
		open(memory, a_path.c_str(), false, nullptr, false);
		const bool found = *reinterpret_cast<void**>(at + 0x10) && *reinterpret_cast<std::uint32_t*>(at + 0x28) == 0;
		if (found) {
			auto* stream = reinterpret_cast<RE::NiBinaryStream*>(memory);
			ReadRest(a_out, [&](void* a_to, std::size_t a_n) { return stream->DoRead(a_to, a_n); });
		}
		close(memory);
		return found;
	}

	fo76::TextureSource g_textures{ "Data" };

	bool TextureExists(const std::string& a_path) { return g_textures.Has(a_path) || EngineSees(a_path); }

	constexpr std::uint32_t kGlossVersion = 1;  // raise when MakeSpecular changes
	constexpr std::uint32_t kGlossMaxSide = 1024;

	std::string BuildSpecular(const std::string& a_reflect, const std::string& a_light)
	{
		static std::mutex                         lock;
		static std::map<std::string, std::string> done;

		const auto              key = fo76::NormalPath(a_reflect) + "|" + fo76::NormalPath(a_light);
		const std::scoped_lock guard(lock);
		if (const auto it = done.find(key); it != done.end()) {
			return it->second;
		}
		auto& result = done[key];
		try {
			std::uint64_t hash = 0xCBF29CE484222325 + kGlossVersion;  // FNV-1a
			for (unsigned char c : key) {
				hash = (hash ^ c) * 0x100000001B3;
			}
			const auto path = std::format("fo76loader\\{:016x}_s.dds", hash);
			const auto file = std::filesystem::path("Data") / "textures" / "fo76loader" / std::format("{:016x}_s.dds", hash);
			const bool old = std::filesystem::exists(file);
			if (!old) {
				fo76::Image reflect, light;
				if (!g_textures.Load(a_light, kGlossMaxSide, light)) {
					REX::WARN("no gloss: texture not found: {}", a_light);
					return result;
				}
				const bool hasReflect = !a_reflect.empty() && g_textures.Load(a_reflect, kGlossMaxSide, reflect);
				const auto dds = fo76::MakeSpecular(hasReflect ? &reflect : nullptr, light);

				std::filesystem::create_directories(file.parent_path());
				auto temp = file;
				temp += ".tmp";  // never leave a half-written texture under the real name
				{
					std::ofstream out(temp, std::ios::binary);
					out.write(reinterpret_cast<const char*>(dds.data()), static_cast<std::streamsize>(dds.size()));
					out.close();
					if (!out) {
						throw std::runtime_error("cannot write " + temp.string());
					}
				}
				std::filesystem::rename(temp, file);
			}
			const bool seen = EngineSees(path);
			REX::INFO("gloss {} for {}: {}{}", old ? "reused" : "built", a_light, path, seen ? "" : " (NOT visible to the engine)");
			if (seen) {
				result = path;
			}
		} catch (const std::exception& e) {
			REX::WARN("no gloss for {}: {}", a_light, e.what());
		}
		return result;
	}

	using ParseMaterial_t = std::uint64_t(void*, MaterialBuffer*, std::uint32_t);
	ParseMaterial_t* g_parseMaterial{ nullptr };

	std::uint64_t ParseMaterial(void* a_material, MaterialBuffer* a_buf, std::uint32_t a_flags)
	{
		if (!fo76::LooksLikeFo76Material(a_buf->data, a_buf->size)) {
			return g_parseMaterial(a_material, a_buf, a_flags);
		}
		fo76::Bytes in(a_buf->data, a_buf->data + a_buf->size), out;
		std::string why;
		if (fo76::TranslateMaterial(in, out, why, TextureExists, BuildSpecular) != fo76::Result::kTranslated) {
			REX::WARN("material not translated: {}", why);
			return g_parseMaterial(a_material, a_buf, a_flags);
		}
		// The engine frees a_buf->data afterwards, so the original values must return.
		const auto saved = *a_buf;
		a_buf->data = out.data();
		a_buf->size = static_cast<std::uint32_t>(out.size());
		a_buf->cursor = out.data();
		const auto result = g_parseMaterial(a_material, a_buf, a_flags);
		*a_buf = saved;
		++g_materials;
		REX::INFO("material #{} translated", g_materials.load());
		return result;
	}

	// ---- animations, skeletons, behaviours ----

	// The loaders below only see a stream. Their callers know the file name.
	thread_local const char* g_name = nullptr;

	template <int N>
	struct Named
	{
		using Load_t = bool (*)(void*, const char*, void**);
		static inline Load_t original{ nullptr };

		static bool Load(void* a_this, const char* a_name, void** a_stream)
		{
			const auto before = std::exchange(g_name, a_name);
			const bool ok = original(a_this, a_name, a_stream);
			g_name = before;
			return ok;
		}

		static void Hook(REL::ID a_vtable, REL::ID a_load)
		{
			const auto slot = REL::Relocation<std::uintptr_t>{ a_vtable }.address() + 2 * 8;
			const auto current = *reinterpret_cast<std::uintptr_t*>(slot);
			if (current != REL::Relocation<std::uintptr_t>{ a_load }.address()) {
				REX::WARN("name hook {} not installed, log lines will lack the file name", N);
				return;
			}
			original = reinterpret_cast<Load_t>(current);
			REL::WriteSafeData(slot, reinterpret_cast<std::uintptr_t>(&Load));
		}
	};

	const char* Name() { return g_name ? g_name : "(unknown file)"; }

	// hkStreamReader: 5 is read, 7 is peek. Both return the number of bytes.
	int StreamCall(void* a_stream, std::size_t a_slot, void* a_to, int a_n)
	{
		using Read_t = int (*)(void*, void*, int);
		return (*reinterpret_cast<Read_t**>(a_stream))[a_slot](a_stream, a_to, a_n);
	}

	using LoadHkx_t = void*(void*, void*, void*);
	LoadHkx_t* g_loadHkx{ nullptr };

	void* LoadHkx(void* a_stream, void* a_error, void* a_options)
	{
		std::uint8_t head[24];
		const int    got = a_stream ? StreamCall(a_stream, 7, head, sizeof(head)) : 0;
		if (got <= 0 || !fo76::LooksLikeFo76Hkx(head, static_cast<std::size_t>(got))) {
			return g_loadHkx(a_stream, a_error, a_options);
		}

		fo76::Bytes in, out;
		ReadRest(in, [&](void* a_to, std::size_t a_n) {
			return static_cast<std::size_t>(std::max(StreamCall(a_stream, 5, a_to, static_cast<int>(a_n)), 0));
		});
		// Behaviours read the animations they play, for the walk, jog and run blends.
		static const fo76::FileReader read{ ReadGameFile };
		std::string                   why;
		if (fo76::TranslateHkx(in, out, why, g_name ? g_name : "", read) != fo76::Result::kTranslated) {
			REX::WARN("havok file skipped ({}): {}", why, Name());
			return nullptr;
		}

		// The engine's own hkIstream over memory.
		using Open_t = void* (*)(void*, const void*, int);
		using Close_t = void (*)(void*);
		static REL::Relocation<Open_t>  open{ kOpenMemory };
		static REL::Relocation<Close_t> close{ kCloseMemory };

		struct
		{
			void* vtable;
			void* count;
			void* reader;
		} memory{};
		static_assert(sizeof(memory) == 0x18);
		open(&memory, out.data(), static_cast<int>(out.size()));
		const auto result = g_loadHkx(memory.reader, a_error, a_options);
		close(&memory);

		++g_hkx;
		REX::INFO("havok file #{} {}: {}", g_hkx.load(), result ? "loaded" : "REJECTED by engine", Name());
		if (!why.empty()) {
			REX::WARN("{}: not everything was carried over ({})", Name(), why);
		}
		return result;
	}

	// ---- Meshes\AnimTextData ----

	// Calls a_parse with the stream, or with a translated copy of what is in it.
	template <class Parse>
	bool ParseText(fo76::AnimText a_kind, RE::NiBinaryStream* a_stream, Parse a_parse)
	{
		fo76::Bytes in, out;
		ReadRest(in, [&](void* a_to, std::size_t a_n) { return a_stream->DoRead(a_to, a_n); });

		std::string why;
		const auto  result = fo76::TranslateAnimText(a_kind, in, out, why);
		if (result == fo76::Result::kUnsupported) {
			REX::WARN("animation data skipped ({}): {}", why, Name());
			return false;
		}
		if (result == fo76::Result::kTranslated) {
			REX::INFO("animation data translated: {}", g_name ? g_name : why.c_str());
		}
		MemoryStream mem(result == fo76::Result::kTranslated ? out : in);
		return a_parse(&mem);
	}

	using ParseOffsets_t = bool(void*, RE::NiBinaryStream*, void*, void*, bool, bool, bool);
	ParseOffsets_t* g_parseOffsets{ nullptr };

	bool ParseOffsets(void* a_this, RE::NiBinaryStream* a_stream, void* a_3, void* a_4, bool a_5, bool a_6, bool a_7)
	{
		return ParseText(fo76::AnimText::kOffsets, a_stream, [&](auto* a_s) { return g_parseOffsets(a_this, a_s, a_3, a_4, a_5, a_6, a_7); });
	}

	using ParseClips_t = bool(RE::NiBinaryStream*, void*, void*, void*);
	ParseClips_t* g_parseClips{ nullptr };

	bool ParseClips(RE::NiBinaryStream* a_stream, void* a_2, void* a_3, void* a_4)
	{
		return ParseText(fo76::AnimText::kClips, a_stream, [&](auto* a_s) { return g_parseClips(a_s, a_2, a_3, a_4); });
	}

	using ParseEvents_t = bool(RE::NiBinaryStream*, void*, void*);
	ParseEvents_t* g_parseEvents{ nullptr };

	bool ParseEvents(RE::NiBinaryStream* a_stream, void* a_2, void* a_3)
	{
		return ParseText(fo76::AnimText::kEvents, a_stream, [&](auto* a_s) { return g_parseEvents(a_s, a_2, a_3); });
	}

	using ParseSpeeds_t = bool(void*, RE::NiBinaryStream*);
	ParseSpeeds_t* g_parseSpeeds{ nullptr };

	bool ParseSpeeds(void* a_this, RE::NiBinaryStream* a_stream)
	{
		return ParseText(fo76::AnimText::kSpeeds, a_stream, [&](auto* a_s) { return g_parseSpeeds(a_this, a_s); });
	}

	// ---- installation ----

	void HookModels()
	{
		REL::Relocation<std::uintptr_t> vtable{ kBSStreamVtable };
		const auto                      slot = vtable.address() + kLoadStreamSlot * 8;
		const auto                      current = *reinterpret_cast<std::uintptr_t*>(slot);
		if (current != REL::Relocation<std::uintptr_t>{ kLoadStream }.address()) {
			REX::ERROR("model hook not installed: unexpected function in BSStream");
			return;
		}
		g_loadStream = reinterpret_cast<LoadStream_t>(current);
		REL::WriteSafeData(slot, reinterpret_cast<std::uintptr_t>(&LoadStream));
		REX::INFO("model hook installed");
	}

	void HookAnimations()
	{
		Named<0>::Hook(REL::ID(1003357), REL::ID(2256550));  // BShkbHkxDB::hkxDBData
		Named<1>::Hook(REL::ID(378244), REL::ID(2256562));   // BShkbHkxDB::ProjectDBData
		Named<2>::Hook(REL::ID(1315575), kOffsetsLoad);
		Named<3>::Hook(REL::ID(1345290), kSpeedsLoad);

		HookCall("havok", kHkLoaderLoad, 0x65, kSerializeLoad, g_loadHkx, &LoadHkx);
		HookCall("animation offsets", kOffsetsLoad, 0x186, kOffsetsParse, g_parseOffsets, &ParseOffsets);
		HookCall("clip data", kClipsFolder, 0x139, kClipsParse, g_parseClips, &ParseClips);
		HookCall("animation events", kEventsFolder, 0xF3, kEventsParse, g_parseEvents, &ParseEvents);
		HookCall("animation speeds", kSpeedsLoad, 0x41, kSpeedsParse, g_parseSpeeds, &ParseSpeeds);
	}
}

F4SE_PLUGIN_LOAD(const F4SE::LoadInterface* a_f4se)
{
	F4SE::Init(a_f4se, { .trampoline = true, .trampolineSize = 256 });

	if (a_f4se->RuntimeVersion() != kGame) {
		REX::ERROR("only Fallout 4 1.11.240 is supported, nothing installed");
		return true;
	}
	HookModels();
	HookCall("material", kReadMaterialFile, kParseCallOffset, kParseBinaryMaterial, g_parseMaterial, &ParseMaterial);
	HookAnimations();
	return true;
}
