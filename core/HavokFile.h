#pragma once
// The two Havok containers: Fallout 76's tagfile (with its own type descriptions) and
// Fallout 4's packfile (bare memory images with pointer fixups).
#include "Binary.h"

#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <string_view>

namespace fo76::havok
{
	using u8 = std::uint8_t;
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;

	[[noreturn]] inline void Fail(const std::string& a_what) { throw std::runtime_error("Havok: " + a_what); }

	// ---------------------------------------------------------------- Fallout 4's classes

	struct ClassMember
	{
		const char* name;
		u8          type;
		u8          sub;
		u16         length;  // of a fixed array, 0 if it is none
		u16         offset;
		std::int16_t cls;
	};

	struct ClassInfo
	{
		const char*  name;
		u32          signature;
		std::int16_t parent;
		u16          size;
		u16          first;
		u16          members;
	};

	const ClassInfo*   FindClass(std::string_view a_name);
	const ClassInfo&   ClassAt(std::int16_t a_index);
	const ClassMember* MembersOf(const ClassInfo& a_class);

	// ---------------------------------------------------------------- tagfile

	struct Member
	{
		std::string name;
		u32         offset;
		u32         type;
	};

	struct Type
	{
		std::string         name;
		u32                 parent{ 0 };
		u32                 size{ 0 };
		u32                 format{ 0 };
		u32                 sub{ 0 };
		std::vector<Member> members;
	};

	struct Item
	{
		u32 type;
		u32 offset;
		u32 count;
	};

	class Tagfile
	{
	public:
		Tagfile(const u8* a_data, std::size_t a_size)
		{
			Walk(a_data, a_size, 0);
			for (auto k : { "DATA", "TSTR", "FSTR", "TNAM", "TBOD", "ITEM" }) {
				if (!sections.contains(k)) {
					Fail(std::string("section missing: ") + k);
				}
			}
			if (Section("SDKV") != "20150100") {
				Fail("unknown Havok version");
			}
			ReadTypes();
			Reader r = Open("ITEM");
			while (r.Left() >= 12) {
				auto t = r.Get<u32>() & 0xFFFFFF;
				auto o = r.Get<u32>();
				auto n = r.Get<u32>();
				if (t >= types.size()) {
					Fail("bad item type");
				}
				items.push_back({ t, o, n });
			}
			auto& d = sections.at("DATA");
			data = d.first;
			size = d.second;
		}

		u32 Items() const { return static_cast<u32>(items.size()); }

		const Item& At(u32 a_index) const
		{
			if (a_index == 0 || a_index >= items.size()) {
				Fail("bad item reference");
			}
			return items[a_index];
		}

		template <class T>
		T Get(std::size_t a_offset) const
		{
			T v;
			std::memcpy(&v, Ptr(a_offset, sizeof(T)), sizeof(T));
			return v;
		}

		const u8* Ptr(std::size_t a_offset, std::size_t a_n) const
		{
			if (a_offset > size || a_n > size - a_offset) {
				Fail("data out of range");
			}
			return data + a_offset;
		}

		u32 SizeOf(u32 a_type) const
		{
			for (int i = 0; a_type && i < 64; ++i) {
				if (types[a_type].size) {
					return types[a_type].size;
				}
				a_type = types[a_type].parent;
			}
			return 0;
		}

		// Kind (low five bits) and details of a type; 0 if unknown. Inherited like the size.
		u32 Format(u32 a_type) const { return Inherited(a_type, &Type::format); }
		u32 Sub(u32 a_type) const { return Inherited(a_type, &Type::sub); }

		const Member* Search(u32 a_type, std::string_view a_name) const
		{
			for (int i = 0; a_type && i < 64; ++i) {
				for (auto& m : types[a_type].members) {
					if (m.name == a_name) {
						return &m;
					}
				}
				a_type = types[a_type].parent;
			}
			return nullptr;
		}

		const Member& Find(u32 a_type, std::string_view a_name) const
		{
			if (auto* m = Search(a_type, a_name)) {
				return *m;
			}
			Fail("member missing: " + std::string(a_name));
		}

		const Member& First(u32 a_type) const
		{
			if (types[a_type].members.empty()) {
				Fail("structure without members: " + types[a_type].name);
			}
			return types[a_type].members.front();
		}

		const std::string& Name(u32 a_type) const { return types[a_type].name; }

	private:
		u32 Inherited(u32 a_type, u32 Type::* a_what) const
		{
			for (int i = 0; a_type && i < 64; ++i) {
				if (types[a_type].*a_what) {
					return types[a_type].*a_what;
				}
				a_type = types[a_type].parent;
			}
			return 0;
		}

		void Walk(const u8* a_data, std::size_t a_size, int a_depth)
		{
			std::size_t at = 0;
			while (a_size - at >= 8) {
				u32 head = 0;
				for (int i = 0; i < 4; ++i) {
					head = head << 8 | a_data[at + i];
				}
				const std::size_t n = head & 0x3FFFFFFF;
				if (n < 8 || n > a_size - at) {
					Fail("bad section size");
				}
				std::string tag(reinterpret_cast<const char*>(a_data + at + 4), 4);
				if (a_depth < 3 && (tag == "TAG0" || tag == "TYPE" || tag == "INDX")) {
					Walk(a_data + at + 8, n - 8, a_depth + 1);
				} else {
					sections[tag] = { a_data + at + 8, n - 8 };
				}
				at += n;
			}
		}

		Reader Open(const char* a_tag) const
		{
			auto& s = sections.at(a_tag);
			return { s.first, s.second };
		}

		std::string Section(const char* a_tag) const
		{
			auto it = sections.find(a_tag);
			return it == sections.end() ? "" : std::string(reinterpret_cast<const char*>(it->second.first), it->second.second);
		}

		// Havok's variable length integer
		static u32 Int(Reader& r)
		{
			u32 b = r.Get<u8>();
			int more = b < 0x80 ? 0 : b < 0xC0 ? 1 :
			                      b < 0xE0     ? 2 :
			                      b < 0xE8     ? 3 :
			                      b < 0xF0     ? 4 :
			                                     -1;
			if (more < 0) {
				Fail("bad integer");
			}
			static constexpr u32 mask[]{ 0x7F, 0x3F, 0x1F, 7, 7 };
			u64 v = b & mask[more];
			for (; more; --more) {
				v = v << 8 | r.Get<u8>();
			}
			return static_cast<u32>(v);
		}

		std::vector<std::string> Strings(const char* a_tag) const
		{
			std::vector<std::string> out(1);
			for (char c : Section(a_tag)) {
				if (c) {
					out.back() += c;
				} else {
					out.emplace_back();
				}
			}
			return out;
		}

		void ReadTypes()
		{
			const auto names = Strings("TSTR");
			const auto fields = Strings("FSTR");
			auto       pick = [](const std::vector<std::string>& a_list, u32 a_i) -> const std::string& {
                    if (a_i >= a_list.size()) {
                        Fail("bad string index");
                    }
                    return a_list[a_i];
			};
			Reader     r = Open("TNAM");
			const auto n = Int(r);
			if (n == 0 || n > r.size) {
				Fail("bad type count");
			}
			types.resize(n);
			for (u32 i = 1; i < n; ++i) {
				types[i].name = pick(names, Int(r));
				for (auto k = Int(r); k; --k) {
					Int(r);
					Int(r);
				}
			}
			Reader b = Open("TBOD");
			while (b.Left()) {
				const auto i = Int(b);
				if (i == 0) {
					continue;  // padding
				}
				if (i >= n) {
					Fail("bad type index");
				}
				auto& t = types[i];
				t.parent = Int(b);
				const auto opt = Int(b);
				if (t.parent >= n || opt & ~0x7Fu) {
					Fail("bad type body");
				}
				if (opt & 1) {
					t.format = Int(b);
				}
				if (opt & 2) {
					t.sub = Int(b);
					if (t.sub >= n) {
						Fail("bad subtype");
					}
				}
				if (opt & 4) {
					Int(b);  // version
				}
				if (opt & 8) {
					t.size = Int(b);
					Int(b);  // alignment
				}
				if (opt & 16) {
					Int(b);  // flags
				}
				if (opt & 32) {
					for (auto k = Int(b); k; --k) {
						Member m;
						m.name = pick(fields, Int(b));
						Int(b);  // flags
						m.offset = Int(b);
						m.type = Int(b);
						if (m.type >= n) {
							Fail("bad member type");
						}
						t.members.push_back(std::move(m));
					}
				}
				if (opt & 64) {
					for (auto k = Int(b); k; --k) {
						Int(b);
						Int(b);
					}
				}
			}
		}

		std::map<std::string, std::pair<const u8*, std::size_t>> sections;
		std::vector<Type>                                        types;
		std::vector<Item>                                        items;
		const u8*                                                data{ nullptr };
		std::size_t                                              size{ 0 };
	};

	// One object inside the tagfile: members are looked up by name.
	struct View
	{
		const Tagfile* file;
		u32            type;
		std::size_t    offset;

		View operator[](std::string_view a_name) const
		{
			auto& m = file->Find(type, a_name);
			return { file, m.type, offset + m.offset };
		}

		template <class T>
		T As() const
		{
			if (file->SizeOf(type) < sizeof(T)) {
				Fail("member smaller than expected: " + file->Name(type));
			}
			return file->Get<T>(offset);
		}

		template <class T>
		T Get(std::string_view a_name) const
		{
			return (*this)[a_name].As<T>();
		}

		const u8* Raw(std::size_t a_n) const { return file->Ptr(offset, a_n); }
		const std::string& Name() const { return file->Name(type); }
		bool IsNull() const { return file->Get<u32>(offset) == 0; }

		// Pointers and arrays both hold an item index.
		View Deref() const
		{
			auto& i = file->At(file->Get<u32>(offset));
			return { file, i.type, i.offset };
		}
	};

	struct Array
	{
		explicit Array(const View& a_v) : file(a_v.file)
		{
			if (a_v.IsNull()) {
				return;
			}
			auto& i = file->At(file->Get<u32>(a_v.offset));
			type = i.type;
			offset = i.offset;
			count = i.count;
			stride = file->SizeOf(type);
			if (count && stride == 0) {
				Fail("array element without a size");
			}
			file->Ptr(offset, std::size_t{ count } * stride);
		}

		View operator[](u32 a_i) const
		{
			if (a_i >= count) {
				Fail("array index out of range");
			}
			return { file, type, offset + std::size_t{ a_i } * stride };
		}

		const u8* Plain(u32 a_stride) const
		{
			if (count && stride != a_stride) {
				Fail("unexpected element size: " + file->Name(type));
			}
			return file->Ptr(offset, std::size_t{ count } * stride);
		}

		const Tagfile* file;
		u32            type{ 0 };
		std::size_t    offset{ 0 };
		u32            count{ 0 };
		u32            stride{ 0 };
	};

	// ---------------------------------------------------------------- packfile

	class Packfile
	{
	public:
		std::size_t Alloc(std::size_t a_n)
		{
			auto at = data.size();
			if (a_n > kLimit - at) {
				Fail("result too large");
			}
			data.resize((at + a_n + 15) & ~std::size_t{ 15 });
			return at;
		}

		std::size_t Object(const std::string& a_class, std::size_t a_n)
		{
			auto at = Alloc(a_n);
			objects.emplace_back(static_cast<u32>(at), a_class);
			return at;
		}

		template <class T>
		void Set(std::size_t a_at, T a_v)
		{
			std::memcpy(&data.at(a_at + sizeof(T) - 1) - (sizeof(T) - 1), &a_v, sizeof(T));
		}

		void Copy(std::size_t a_at, const u8* a_p, std::size_t a_n)
		{
			if (a_n) {
				std::memcpy(&data.at(a_at + a_n - 1) - (a_n - 1), a_p, a_n);
			}
		}

		// Writes an hkArray header and returns where its elements go.
		std::size_t ArrayAt(std::size_t a_at, u32 a_count, u32 a_stride)
		{
			Set<u32>(a_at + 8, a_count);
			Set<u32>(a_at + 12, a_count | 0x80000000);
			if (a_count == 0) {
				return 0;
			}
			auto to = Alloc(std::size_t{ a_count } * a_stride);
			local.emplace_back(static_cast<u32>(a_at), static_cast<u32>(to));
			return to;
		}

		void PlainArray(std::size_t a_at, const Array& a_from, u32 a_stride)
		{
			auto to = ArrayAt(a_at, a_from.count, a_stride);
			Copy(to, a_from.Plain(a_stride), std::size_t{ a_from.count } * a_stride);
		}

		void Local(std::size_t a_at, std::size_t a_to) { local.emplace_back(static_cast<u32>(a_at), static_cast<u32>(a_to)); }

		void Pointer(std::size_t a_at, std::size_t a_to) { global.emplace_back(static_cast<u32>(a_at), static_cast<u32>(a_to)); }

		Bytes Finish(const std::string& a_root)
		{
			std::map<std::string, u32> nameAt;
			Writer                     names;
			auto                       name = [&](const std::string& a_class) {
                    if (nameAt.contains(a_class)) {
                        return;
                    }
                    const auto* c = FindClass(a_class);
                    if (!c || !c->signature) {
                        Fail("Fallout 4 does not know " + a_class);
                    }
                    names.Put(c->signature);
                    names.Put<u8>(9);
                    nameAt[a_class] = static_cast<u32>(names.out.size());
                    names.Raw(a_class.data(), a_class.size() + 1);
			};
			for (auto c : { "hkClass", "hkClassMember", "hkClassEnum", "hkClassEnumItem" }) {
				name(c);
			}
			for (auto& o : objects) {
				name(o.second);
			}
			Pad(names, 0xFF);

			std::sort(local.begin(), local.end());
			std::sort(global.begin(), global.end());
			std::sort(objects.begin(), objects.end());
			Writer body;
			body.Raw(data.data(), data.size());
			const auto localAt = static_cast<u32>(body.out.size());
			for (auto [a, b] : local) {
				body.Put(a);
				body.Put(b);
			}
			Pad(body, 0xFF);
			const auto globalAt = static_cast<u32>(body.out.size());
			for (auto [a, b] : global) {
				body.Put(a);
				body.Put(u32{ 2 });
				body.Put(b);
			}
			Pad(body, 0xFF);
			const auto virtualAt = static_cast<u32>(body.out.size());
			for (auto& [a, c] : objects) {
				body.Put(a);
				body.Put(u32{ 0 });
				body.Put(nameAt.at(c));
			}
			Pad(body, 0xFF);
			const auto end = static_cast<u32>(body.out.size());

			Writer w;
			for (u32 v : { 0x57E0E057u, 0x10C0C010u, 0u, 11u, 0x01000108u, 3u, 2u, 0u, 0u, nameAt.at(a_root) }) {
				w.Put(v);
			}
			w.Raw("hk_2014.1.0-r1\0\xFF", 16);
			w.Put(u32{ 0 });
			w.Put(u32{ 21 });
			const auto namesSize = static_cast<u32>(names.out.size());
			Header(w, "__classnames__", 0x100, { namesSize, namesSize, namesSize, namesSize });
			Header(w, "__types__", 0x100 + namesSize, { 0, 0, 0, 0 });
			Header(w, "__data__", 0x100 + namesSize, { localAt, globalAt, virtualAt, end });
			w.Raw(names.out.data(), names.out.size());
			w.Raw(body.out.data(), body.out.size());
			return std::move(w.out);
		}

	private:
		static void Pad(Writer& w, u8 a_with)
		{
			while (w.out.size() % 16) {
				w.Put(a_with);
			}
		}

		static void Header(Writer& w, const char* a_name, u32 a_at, std::array<u32, 4> a_parts)
		{
			char name[20]{};
			std::strcpy(name, a_name);
			name[19] = '\xFF';
			w.Raw(name, 20);
			w.Put(a_at);
			for (auto v : a_parts) {
				w.Put(v);
			}
			w.Put(a_parts[3]);
			w.Put(a_parts[3]);
			for (int i = 0; i < 4; ++i) {
				w.Put(u32{ 0xFFFFFFFF });
			}
		}

		static constexpr std::size_t kLimit = std::size_t{ 256 } << 20;

		Bytes                                        data;
		std::vector<std::pair<u32, u32>>             local;
		std::vector<std::pair<u32, u32>>             global;
		std::vector<std::pair<u32, std::string>>     objects;
	};
}
