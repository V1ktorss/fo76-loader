#include "Binary.h"
#include "Havok.h"

#include <algorithm>
#include <set>

// Differences between Fallout 76 (stream 155) and Fallout 4 (stream 130), as seen
// in original files of both games:
//  - header: one extra uint after the author, no "process script" string
//  - BSTriShape: an extra 24-byte bounding box after the bounding sphere
//  - BSLightingShaderProperty with a material file: 12 bytes instead of 140
//  - BSShaderTextureSet: 13 slots instead of 10
//  - collision: Havok 2015 tagfile instead of a Havok 2014.1 packfile, see Havok.cpp.
//    What cannot be translated is dropped; the model then loads without collision.
//  - skinned shapes: BSSkin::Instance, BSSkin::BoneData and the body part segments have
//    the same layout in both games. Fallout 4 also wants the "skinned" shader flag, set in
//    all of its own skinned models. Cloth simulation (Havok 2015) is dropped.
namespace fo76
{
	namespace
	{
		constexpr std::uint32_t kFo4 = 130;
		constexpr std::uint32_t kFo76 = 155;

		struct Block
		{
			std::string         type;
			const std::uint8_t* data;
			std::uint32_t       size;
		};

		bool IsNode(const std::string& t) { return t == "NiNode" || t == "BSFadeNode" || t == "BSLeafAnimNode"; }

		const std::set<std::string> kCopied{ "NiAlphaProperty", "BSXFlags", "NiStringExtraData", "BSConnectPoint::Parents",
			"BSConnectPoint::Children", "BSBound", "BSBoneLODExtraData", "BSEyeCenterExtraData", "NiTransformData",
			"NiExtraData", "NiBinaryExtraData", "NiStringsExtraData", "BSBehaviorGraphExtraData",
			"NiTransformController", "NiTransformInterpolator" };

		// Extra data Fallout 4 cannot use; the rest of the model works without it.
		const std::set<std::string> kSkipped{ "BSClothExtraData", "BSPositionData" };

		bool IsPhysics(const std::string& t) { return t == "bhkPhysicsSystem" || t == "bhkRagdollSystem"; }

		bool IsShape(const std::string& t) { return t == "BSTriShape" || t == "BSSubIndexTriShape"; }

		bool IsNodeOrShape(const std::string& t) { return IsNode(t) || IsShape(t); }

		// The bytes NiNode and BSTriShape share, with block references renumbered.
		template <class F>
		void CopyAVObject(Reader& r, Writer& w, const F& a_map)
		{
			w.Put(r.Get<std::uint32_t>());  // name
			std::vector<std::int32_t> extra;  // without the dropped ones
			for (auto n = r.Get<std::uint32_t>(); n != 0; --n) {
				if (auto x = a_map(r.Get<std::int32_t>()); x >= 0) {
					extra.push_back(x);
				}
			}
			w.Put(static_cast<std::uint32_t>(extra.size()));
			for (auto x : extra) {
				w.Put(x);
			}
			w.Put(a_map(r.Get<std::int32_t>()));  // controller
			w.Raw(r.Take(4 + 12 + 36 + 4), 56);   // flags, translation, rotation, scale
			w.Put(a_map(r.Get<std::int32_t>()));  // collision
		}

		// Triangle ranges per body part, used for dismemberment and for hiding parts
		// under other armour. Same layout in both games.
		void CopySegments(Reader& r, Writer& w, std::uint32_t a_tris)
		{
			auto u32 = [&] {
				const auto v = r.Get<std::uint32_t>();
				w.Put(v);
				return v;
			};
			auto range = [&] {
				const std::uint64_t start = u32(), n = u32();
				if (start + n * 3 > std::uint64_t{ a_tris } * 3) {
					throw std::runtime_error("body part segment outside the mesh");
				}
			};
			if (u32() > a_tris) {  // less is fine, some Fallout 4 models do that
				throw std::runtime_error("body part segments do not match the mesh");
			}
			const auto    segments = u32();
			const auto    total = u32();
			std::uint64_t found = segments;
			for (std::uint32_t i = 0; i < segments; ++i) {
				range();
				u32();  // parent
				const auto subs = u32();
				found += subs;
				for (std::uint32_t k = 0; k < subs; ++k) {
					range();
					u32();  // parent
					u32();  // unused
				}
			}
			if (found != total) {
				throw std::runtime_error("bad body part segment count");
			}
			if (segments >= total) {
				return;
			}
			if (u32() != segments || u32() != total) {
				throw std::runtime_error("bad body part segment data");
			}
			for (std::uint32_t i = 0; i < segments; ++i) {
				if (u32() >= total) {
					throw std::runtime_error("bad body part segment data");
				}
			}
			for (std::uint32_t i = 0; i < total; ++i) {
				u32();  // biped slot or body part
				u32();  // bone name hash
				const auto cuts = u32();
				if (cuts > 8) {
					throw std::runtime_error("bad body part segment data");
				}
				w.Raw(r.Take(cuts * 4), cuts * 4);
			}
			const auto n = r.Get<std::uint16_t>();  // .ssf file
			w.Put(n);
			w.Raw(r.Take(n), n);
		}

		std::string TexturePath(std::string a_path)
		{
			if (a_path.empty()) {
				return a_path;
			}
			auto low = Lower(a_path);
			return low.starts_with("textures\\") ? low : "textures\\" + low;
		}
	}

	bool LooksLikeFo76Nif(const std::uint8_t* a_data, std::size_t a_size)
	{
		static constexpr char magic[] = "Gamebryo File Format, Version 20.2.0.7\n";
		constexpr auto        len = sizeof(magic) - 1;
		// version 4, endian 1, user version 4, block count 4, then the stream number
		if (a_size < len + 17 || std::memcmp(a_data, magic, len) != 0) {
			return false;
		}
		std::uint32_t stream;
		std::memcpy(&stream, a_data + len + 13, 4);
		return stream == kFo76;
	}

	static void TranslateNifImpl(const Bytes& a_in, Bytes& a_out, std::string& a_note)
	{
		Reader r(a_in.data(), a_in.size());
		Writer w;

		// ---- header ----
		w.Raw(r.Take(39 + 9), 48);  // text line, version, endian, user version
		const auto count = r.Get<std::uint32_t>();
		r.Get<std::uint32_t>();  // stream 155
		const auto author = r.Str(r.Get<std::uint8_t>());
		r.Get<std::uint32_t>();
		const auto exportScript = r.Str(r.Get<std::uint8_t>());
		const auto maxPath = r.Str(r.Get<std::uint8_t>());

		std::vector<std::string> types(r.Get<std::uint16_t>());
		for (auto& t : types) {
			t = r.Str32();
		}
		if (count > r.Left() / 6) {
			throw std::runtime_error("bad block count");
		}
		std::vector<Block> blocks(count);
		for (auto& b : blocks) {
			auto i = r.Get<std::uint16_t>() & 0x7FFF;
			if (static_cast<std::size_t>(i) >= types.size()) {
				throw std::runtime_error("bad block type index");
			}
			b.type = types[i];
		}
		for (auto& b : blocks) {
			b.size = r.Get<std::uint32_t>();
		}
		const auto numStrings = r.Get<std::uint32_t>();
		r.Get<std::uint32_t>();  // longest string
		if (numStrings > r.Left() / 4) {
			throw std::runtime_error("bad string count");
		}
		std::vector<std::string> strings(numStrings);
		for (auto& s : strings) {
			s = r.Str32();
		}
		std::vector<std::uint32_t> groups(0);
		const auto                 numGroups = r.Get<std::uint32_t>();
		for (std::uint32_t i = 0; i < numGroups; ++i) {
			groups.push_back(r.Get<std::uint32_t>());
		}
		for (auto& b : blocks) {
			b.data = r.Take(b.size);
		}
		const auto numRoots = r.Get<std::uint32_t>();
		if (numRoots > r.Left() / 4) {
			throw std::runtime_error("bad root count");
		}
		std::vector<std::int32_t> roots(numRoots);
		for (auto& x : roots) {
			x = r.Get<std::int32_t>();
		}

		// ---- decide what stays ----
		std::vector<Bytes> physics(count);  // translated Havok data, empty = drop
		for (std::uint32_t i = 0; i < count; ++i) {
			if (!IsPhysics(blocks[i].type)) {
				continue;
			}
			try {
				Reader     s(blocks[i].data, blocks[i].size);
				const auto n = s.Get<std::uint32_t>();
				const auto p = s.Take(n);
				if (s.Left() != 0) {
					throw std::runtime_error("collision: leftover bytes");
				}
				physics[i] = TranslateHavok(p, n);
			} catch (const std::exception& e) {
				if (blocks[i].type == "bhkRagdollSystem") {  // an actor cannot do without
					throw std::runtime_error(std::string("ragdoll: ") + e.what());
				}
				a_note = e.what();
			}
		}
		// bhkNPCollisionObject: node, flags (16 bit), physics system, body index
		auto systemOf = [&](const Block& a_block) -> std::int32_t {
			Reader s(a_block.data, a_block.size);
			s.Take(6);
			const auto ref = s.Get<std::int32_t>();
			if (ref < 0 || static_cast<std::uint32_t>(ref) >= count || !IsPhysics(blocks[ref].type)) {
				return -1;
			}
			return ref;
		};

		std::vector<std::int32_t> remap(count, -1);
		std::int32_t              next = 0;
		for (std::uint32_t i = 0; i < count; ++i) {
			auto& t = blocks[i].type;
			if (t == "bhkNPCollisionObject" || IsPhysics(t)) {
				const auto system = IsPhysics(t) ? static_cast<std::int32_t>(i) : systemOf(blocks[i]);
				if (system < 0 || physics[system].empty()) {
					continue;
				}
			} else if (!IsNode(t) && !kCopied.contains(t) && !IsShape(t) && t != "BSLightingShaderProperty" && t != "BSShaderTextureSet" &&
			           t != "BSSkin::Instance" && t != "BSSkin::BoneData") {
				if (kSkipped.contains(t)) {
					if (t == "BSClothExtraData") {
						a_note += (a_note.empty() ? "" : "; ") + std::string("cloth simulation dropped");
					}
					continue;
				}
				throw std::runtime_error("block type not supported yet: " + t);
			}
			remap[i] = next++;
		}
		const bool collision = std::any_of(physics.begin(), physics.end(), [](auto& p) { return !p.empty(); });
		bool       dropped = false;
		for (std::uint32_t i = 0; i < count; ++i) {
			dropped |= !collision && remap[i] < 0 && blocks[i].type.starts_with("bhk");
		}
		auto       map = [&](std::int32_t a_ref) -> std::int32_t {
            if (a_ref < 0) {
                return -1;
            }
            if (static_cast<std::uint32_t>(a_ref) >= count) {
                throw std::runtime_error("bad block reference");
            }
            return remap[a_ref];
		};

		// Vertex colours and skinning are shader flags in the NIF, not in the material file.
		std::set<std::int32_t> vertexColoured, skinned;

		// The bones of a skin instance. Throws if the skin would make the engine read garbage.
		auto bonesOf = [&](std::int32_t a_skin) {
			if (static_cast<std::uint32_t>(a_skin) >= count || blocks[a_skin].type != "BSSkin::Instance") {
				throw std::runtime_error("bad skin reference");
			}
			Reader     s(blocks[a_skin].data, blocks[a_skin].size);
			const auto root = s.Get<std::int32_t>();
			const auto data = s.Get<std::int32_t>();
			const auto n = s.Get<std::uint32_t>();
			if (root < 0 || static_cast<std::uint32_t>(root) >= count || !IsNode(blocks[root].type) ||
				data < 0 || static_cast<std::uint32_t>(data) >= count || blocks[data].type != "BSSkin::BoneData" ||
				n > s.Left() / 4 || Reader(blocks[data].data, blocks[data].size).Get<std::uint32_t>() != n) {
				throw std::runtime_error("bad skin data");
			}
			std::vector<std::int32_t> bones(n);
			for (auto& b : bones) {
				b = s.Get<std::int32_t>();
				if (b < 0 || static_cast<std::uint32_t>(b) >= count || !IsNode(blocks[b].type)) {
					throw std::runtime_error("skin without a bone node");
				}
			}
			return bones;
		};

		// ---- blocks ----
		// Shapes first, so vertexColoured is complete before shaders are written.
		std::vector<Bytes> body(count);
		for (std::uint32_t i = 0; i < count; ++i) {
			auto&  b = blocks[i];
			Reader s(b.data, b.size);
			Writer o;
			if (remap[i] < 0) {
				continue;
			}
			if (IsNode(b.type)) {
				CopyAVObject(s, o, map);
				auto n = s.Get<std::uint32_t>();
				o.Put(n);
				for (std::uint32_t k = 0; k < n; ++k) {
					o.Put(map(s.Get<std::int32_t>()));
				}
			} else if (IsShape(b.type)) {
				CopyAVObject(s, o, map);
				o.Raw(s.Take(16), 16);  // bounding sphere
				s.Take(24);             // bounding box, Fallout 76 only
				const auto skin = s.Get<std::int32_t>();
				std::vector<std::int32_t> bones;
				if (skin >= 0) {
					bones = bonesOf(skin);
				}
				const auto shader = s.Get<std::int32_t>();
				const auto alpha = s.Get<std::int32_t>();
				const auto desc = s.Get<std::uint64_t>();
				o.Put(map(skin));
				o.Put(map(shader));
				o.Put(map(alpha));
				o.Put(desc);
				const auto tris = s.Get<std::uint32_t>();
				const auto verts = s.Get<std::uint16_t>();
				const auto bytes = s.Get<std::uint32_t>();
				const auto expect = (desc & 0xF) * 4 * verts + std::uint64_t{ tris } * 6;
				if (bytes != 0 && bytes != expect) {
					throw std::runtime_error("unexpected vertex layout");
				}
				o.Put(tris);
				o.Put(verts);
				o.Put(bytes);
				if ((desc >> 44) & 0x20) {
					vertexColoured.insert(shader);
				}
				const auto vertices = s.Take(bytes);
				o.Raw(vertices, bytes);
				if (skin >= 0) {
					skinned.insert(shader);
					const auto flags = desc >> 44;
					const auto size = (desc & 0xF) * 4;
					const auto at = ((desc >> 28) & 0xF) * 4;  // four half float weights, four bone indices
					if (bytes != 0 && (!(flags & 0x40) || at + 12 > size)) {
						throw std::runtime_error("skinned mesh without bone weights");
					}
					for (std::size_t v = 0; bytes != 0 && v < verts; ++v) {
						for (std::size_t k = 0; k < 4; ++k) {
							if (vertices[v * size + at + 8 + k] >= bones.size()) {
								throw std::runtime_error("bone index outside the skin");
							}
						}
					}
				}
				if (b.type == "BSSubIndexTriShape" && bytes != 0) {
					CopySegments(s, o, tris);
				}
			} else if (b.type == "BSSkin::Instance") {
				const auto bones = bonesOf(static_cast<std::int32_t>(i));
				o.Put(map(s.Get<std::int32_t>()));  // skeleton root
				o.Put(map(s.Get<std::int32_t>()));  // bone data
				o.Put(s.Get<std::uint32_t>());
				for (auto bone : bones) {
					s.Get<std::int32_t>();
					o.Put(map(bone));
				}
				const auto scales = s.Get<std::uint32_t>();
				if (scales > s.Left() / 12) {
					throw std::runtime_error("bad skin data");
				}
				o.Put(scales);
				o.Raw(s.Take(scales * 12), scales * 12);
			} else if (b.type == "BSSkin::BoneData") {
				const auto n = s.Get<std::uint32_t>();
				if (s.Left() != std::uint64_t{ n } * 68) {
					throw std::runtime_error("bad bone data");
				}
				o.Put(n);
				o.Raw(s.Take(s.Left()), b.size - 4);
			} else if (b.type == "BSShaderTextureSet") {
				const auto numTex = s.Get<std::uint32_t>();
				if (numTex > 64) {
					throw std::runtime_error("bad texture count");
				}
				std::vector<std::string> tex(numTex);
				for (auto& t : tex) {
					t = s.Str32();
				}
				tex.resize(10);  // slots 8+ hold _r/_l maps that Fallout 4 has no use for
				o.Put(std::uint32_t{ 10 });
				for (std::size_t k = 0; k < tex.size(); ++k) {
					o.Str32(k < 8 ? TexturePath(tex[k]) : "");
				}
			} else if (IsPhysics(b.type)) {
				o.Put(static_cast<std::uint32_t>(physics[i].size()));
				o.Raw(physics[i].data(), physics[i].size());
				s.pos = s.size;
			} else if (b.type == "bhkNPCollisionObject") {
				o.Put(map(s.Get<std::int32_t>()));
				o.Put(s.Get<std::uint16_t>());
				o.Put(map(s.Get<std::int32_t>()));
				o.Put(s.Get<std::uint32_t>());
			} else if (b.type == "NiTransformController") {
				const auto next_ = s.Get<std::int32_t>();
				o.Put(map(next_));
				o.Raw(s.Take(18), 18);  // flags, frequency, phase, start, stop
				const auto target = s.Get<std::int32_t>();
				const auto inter = s.Get<std::int32_t>();
				auto       is = [&](std::int32_t a_ref, auto&& a_test) {
                    return a_ref < 0 || (static_cast<std::uint32_t>(a_ref) < count && a_test(blocks[a_ref].type));
				};
				if (!is(next_, [](auto& t) { return t == "NiTransformController"; }) || !is(target, IsNodeOrShape) ||
					!is(inter, [](auto& t) { return t == "NiTransformInterpolator"; })) {
					throw std::runtime_error("bad animation controller");
				}
				o.Put(map(target));
				o.Put(map(inter));
			} else if (b.type == "NiTransformInterpolator") {
				o.Raw(s.Take(32), 32);  // translation, rotation, scale
				const auto data = s.Get<std::int32_t>();
				if (data >= 0 && (static_cast<std::uint32_t>(data) >= count || blocks[data].type != "NiTransformData")) {
					throw std::runtime_error("bad animation data");
				}
				o.Put(map(data));
			} else if (b.type == "BSXFlags") {
				o.Put(s.Get<std::uint32_t>());
				auto flags = s.Get<std::uint32_t>();
				o.Put(dropped ? flags & ~2u : flags);  // bit 1: has Havok data
			} else if (b.type != "BSLightingShaderProperty") {
				if (b.type == "NiAlphaProperty") {
					o.Put(s.Get<std::uint32_t>());
					auto n = s.Get<std::uint32_t>();
					o.Put(n);
					for (std::uint32_t k = 0; k < n; ++k) {
						o.Put(map(s.Get<std::int32_t>()));
					}
					o.Put(map(s.Get<std::int32_t>()));
				}
				o.Raw(s.data + s.pos, s.Left());
				s.pos = s.size;
			} else {
				continue;
			}
			if (s.Left() != 0) {
				throw std::runtime_error("leftover bytes in " + b.type);
			}
			body[i] = std::move(o.out);
		}

		for (std::uint32_t i = 0; i < count; ++i) {
			auto& b = blocks[i];
			if (b.type != "BSLightingShaderProperty") {
				continue;
			}
			Reader     s(b.data, b.size);
			Writer     o;
			const auto name = s.Get<std::int32_t>();
			if (name < 0 || static_cast<std::uint32_t>(name) >= strings.size() || strings[name].empty()) {
				throw std::runtime_error("shader without a material file is not supported yet");
			}
			// Some files carry the artist's absolute path.
			auto& path = strings[name];
			if (auto at = Lower(path).rfind("\\materials\\"); at != std::string::npos) {
				path = path.substr(at + 1);
			}
			o.Put(std::uint32_t{ 0 });  // shader type: default
			o.Put(name);
			const auto n = s.Get<std::uint32_t>();
			o.Put(n);
			for (std::uint32_t k = 0; k < n; ++k) {
				o.Put(map(s.Get<std::int32_t>()));
			}
			o.Put(map(s.Get<std::int32_t>()));
			if (s.Left() != 0) {
				throw std::runtime_error("leftover bytes in BSLightingShaderProperty");
			}
			// Fallout 76 leaves the texture set unreferenced. Take the next one in the file
			// (shared sets can sit further back), else the last one before. Fallout 4 only
			// needs a valid set here: the material file's textures replace it.
			std::int32_t set = -1;
			for (std::uint32_t k = 0; k < count; ++k) {
				if (blocks[k].type == "BSShaderTextureSet") {
					set = remap[k];
					if (k > i) {
						break;
					}
				}
			}
			if (set < 0) {
				throw std::runtime_error("no texture set");
			}
			o.Put(std::uint32_t{ 0x80400201u | (skinned.contains(static_cast<std::int32_t>(i)) ? 2u : 0u) });  // Fallout 4 defaults; the material overrides most
			o.Put(std::uint32_t{ vertexColoured.contains(static_cast<std::int32_t>(i)) ? 0x21u : 0x1u });
			for (float f : { 0.f, 0.f, 1.f, 1.f }) {  // UV offset, scale
				o.Put(f);
			}
			o.Put(set);
			for (float f : { 0.f, 0.f, 0.f, 1.f }) {  // emissive colour, multiple
				o.Put(f);
			}
			o.Put(std::int32_t{ -1 });   // root material
			o.Put(std::uint32_t{ 3 });   // wrap both axes
			// alpha, refraction, smoothness, specular rgb, specular strength, subsurface
			for (float f : { 1.f, 0.f, 1.f, 1.f, 1.f, 1.f, 1.f, 0.f }) {
				o.Put(f);
			}
			o.Put(std::uint32_t{ 0x7F7FFFFF });    // rimlight power: FLT_MAX
			for (float f : { 0.f, 1.f, 5.f }) {  // backlight, greyscale scale, fresnel
				o.Put(f);
			}
			for (int k = 0; k < 6; ++k) {  // wetness: use defaults
				o.Put(-1.f);
			}
			body[i] = std::move(o.out);
		}

		// ---- write ----
		w.Put(static_cast<std::uint32_t>(next));
		w.Put(kFo4);
		auto shortStr = [&](const std::string& a_s) {
			w.Put(static_cast<std::uint8_t>(a_s.size()));
			w.Raw(a_s.data(), a_s.size());
		};
		shortStr(author);
		shortStr(std::string(1, '\0'));  // process script
		shortStr(exportScript);
		shortStr(maxPath);

		std::vector<std::string>   outTypes;
		std::vector<std::uint16_t> outIndex;
		for (std::uint32_t i = 0; i < count; ++i) {
			if (remap[i] < 0) {
				continue;
			}
			std::size_t k = 0;
			while (k < outTypes.size() && outTypes[k] != blocks[i].type) {
				++k;
			}
			if (k == outTypes.size()) {
				outTypes.push_back(blocks[i].type);
			}
			outIndex.push_back(static_cast<std::uint16_t>(k));
		}
		w.Put(static_cast<std::uint16_t>(outTypes.size()));
		for (auto& t : outTypes) {
			w.Str32(t);
		}
		for (auto k : outIndex) {
			w.Put(k);
		}
		for (std::uint32_t i = 0; i < count; ++i) {
			if (remap[i] >= 0) {
				w.Put(static_cast<std::uint32_t>(body[i].size()));
			}
		}
		std::size_t longest = 0;
		for (auto& s : strings) {
			longest = std::max(longest, s.size());
		}
		w.Put(static_cast<std::uint32_t>(strings.size()));
		w.Put(static_cast<std::uint32_t>(longest));
		for (auto& s : strings) {
			w.Str32(s);
		}
		w.Put(numGroups);
		for (auto g : groups) {
			w.Put(g);
		}
		for (auto& b : body) {
			w.Raw(b.data(), b.size());
		}
		w.Put(numRoots);
		for (auto x : roots) {
			w.Put(map(x));
		}
		a_out = std::move(w.out);
	}

	Result TranslateNif(const Bytes& a_in, Bytes& a_out, std::string& a_why)
	{
		if (!LooksLikeFo76Nif(a_in.data(), a_in.size())) {
			return Result::kNotFo76;
		}
		try {
			TranslateNifImpl(a_in, a_out, a_why);
			return Result::kTranslated;
		} catch (const std::exception& e) {
			a_why = e.what();
			return Result::kUnsupported;
		}
	}
}
