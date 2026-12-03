#include "Textures.h"

#include "Binary.h"

#include <algorithm>
#include <array>
#include <fstream>

namespace fo76
{
	namespace
	{
		using u8 = std::uint8_t;
		using u16 = std::uint16_t;
		using u32 = std::uint32_t;
		using u64 = std::uint64_t;

		[[noreturn]] void Fail(const char* a_what) { throw std::runtime_error(std::string("texture: ") + a_what); }

		// -------------------------------------------------------------- deflate

		struct Bits
		{
			const u8*   p;
			const u8*   end;
			u32         hold{ 0 };
			u32         have{ 0 };

			u32 Get(u32 a_n)
			{
				while (have < a_n) {
					if (p == end) {
						Fail("compressed data ends early");
					}
					hold |= u32{ *p++ } << have;
					have += 8;
				}
				const u32 v = hold & ((1u << a_n) - 1);
				hold >>= a_n;
				have -= a_n;
				return v;
			}
		};

		// Canonical Huffman code, decoded bit by bit.
		struct Huffman
		{
			std::array<u16, 16>  count{};
			std::array<u16, 288> symbol{};

			void Build(const u8* a_len, u32 a_n)
			{
				count.fill(0);
				for (u32 i = 0; i < a_n; ++i) {
					++count[a_len[i]];
				}
				count[0] = 0;
				std::array<u32, 16> at{};
				for (u32 i = 1; i < 15; ++i) {
					at[i + 1] = at[i] + count[i];
				}
				for (u32 i = 0; i < a_n; ++i) {
					if (a_len[i]) {
						symbol[at[a_len[i]]++] = static_cast<u16>(i);
					}
				}
			}

			u32 Decode(Bits& b) const
			{
				int code = 0, first = 0, index = 0;
				for (u32 len = 1; len < 16; ++len) {
					code |= static_cast<int>(b.Get(1));
					const int n = count[len];
					if (code - n < first) {
						return symbol[index + (code - first)];
					}
					index += n;
					first = (first + n) << 1;
					code <<= 1;
				}
				Fail("bad Huffman code");
			}
		};

		constexpr u16 kLenBase[]{ 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
		constexpr u8  kLenBits[]{ 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
		constexpr u16 kDistBase[]{ 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
		constexpr u8  kDistBits[]{ 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

		// ------------------------------------------------------------ block data

		u32 BlockSize(u32 a_format)
		{
			switch (a_format) {
			case 70: case 71: case 72:  // BC1
			case 79: case 80:           // BC4
				return 8;
			case 76: case 77: case 78:  // BC3
			case 82: case 83:           // BC5
				return 16;
			default:
				return 0;
			}
		}

		u64 MipBytes(u32 a_format, u32 a_w, u32 a_h) { return u64{ (a_w + 3) / 4 } * ((a_h + 3) / 4) * BlockSize(a_format); }

		// Keeps only the wanted mip of a run of mips starting at a_first.
		struct MipPick
		{
			u32 level;
			u32 width;
			u32 height;
		};

		MipPick Pick(u32 a_w, u32 a_h, u32 a_mips, u32 a_max)
		{
			MipPick m{ 0, a_w, a_h };
			while (std::max(m.width, m.height) > a_max && m.level + 1 < a_mips) {
				++m.level;
				m.width = std::max(1u, m.width / 2);
				m.height = std::max(1u, m.height / 2);
			}
			if (m.width == 0 || m.height == 0 || std::max(m.width, m.height) > a_max) {
				Fail("unusable size");
			}
			return m;
		}

		// Red channel of BC4/BC5/BC3 alpha blocks
		void DecodeRamp(const u8* a_in, std::array<float, 16>& a_out)
		{
			const int a = a_in[0], b = a_in[1];
			float     v[8]{ a / 255.f, b / 255.f };
			for (int i = 1; i < 7; ++i) {
				if (a > b) {
					v[i + 1] = ((7 - i) * a + i * b) / (7 * 255.f);
				} else {
					v[i + 1] = i < 5 ? ((5 - i) * a + i * b) / (5 * 255.f) : (i == 5 ? 0.f : 1.f);
				}
			}
			u64 bits = 0;
			for (int i = 0; i < 6; ++i) {
				bits |= u64{ a_in[2 + i] } << (8 * i);
			}
			for (int i = 0; i < 16; ++i) {
				a_out[i] = v[bits >> (3 * i) & 7];
			}
		}

		// a_max: largest of r, g and b instead of red
		void DecodeColour(const u8* a_in, bool a_four, bool a_max, std::array<float, 16>& a_out)
		{
			const u32 c0 = a_in[0] | a_in[1] << 8, c1 = a_in[2] | a_in[3] << 8;
			float     c[4][3];
			for (int k = 0; k < 2; ++k) {
				const u32 q = k ? c1 : c0;
				c[k][0] = (q >> 11) / 31.f;
				c[k][1] = (q >> 5 & 63) / 63.f;
				c[k][2] = (q & 31) / 31.f;
			}
			for (int k = 0; k < 3; ++k) {
				const bool four = a_four || c0 > c1;
				c[2][k] = four ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2;
				c[3][k] = four ? (c[0][k] + 2 * c[1][k]) / 3 : 0;
			}
			for (int i = 0; i < 16; ++i) {
				const auto& q = c[a_in[4 + i / 4] >> (2 * (i % 4)) & 3];
				a_out[i] = a_max ? std::max({ q[0], q[1], q[2] }) : q[0];
			}
		}

		struct Plane
		{
			u32                w;
			u32                h;
			std::vector<float> v;

			float At(u32 a_x, u32 a_y) const { return v[std::size_t{ std::min(a_y, h - 1) } * w + std::min(a_x, w - 1)]; }
		};

		Plane Decode(const Image& a_img, bool a_max)
		{
			const auto size = BlockSize(a_img.format);
			if (size == 0) {
				Fail("format not supported yet");
			}
			if (a_img.width == 0 || a_img.height == 0 || a_img.width > 16384 || a_img.height > 16384 ||
				a_img.data.size() < MipBytes(a_img.format, a_img.width, a_img.height)) {
				Fail("bad image");
			}
			Plane       p{ a_img.width, a_img.height, std::vector<float>(std::size_t{ a_img.width } * a_img.height) };
			const auto* in = a_img.data.data();
			for (u32 y = 0; y < p.h; y += 4) {
				for (u32 x = 0; x < p.w; x += 4, in += size) {
					std::array<float, 16> t;
					if (a_img.format >= 79) {
						DecodeRamp(in, t);
					} else {
						DecodeColour(size == 16 ? in + 8 : in, size == 16, a_max, t);
					}
					for (u32 k = 0; k < 16; ++k) {
						if (x + k % 4 < p.w && y + k / 4 < p.h) {
							p.v[std::size_t{ y + k / 4 } * p.w + x + k % 4] = t[k];
						}
					}
				}
			}
			return p;
		}

		float Sample(const Plane& p, float a_u, float a_v)
		{
			const float x = std::max(0.f, a_u * static_cast<float>(p.w) - .5f), y = std::max(0.f, a_v * static_cast<float>(p.h) - .5f);
			const u32   xi = static_cast<u32>(x), yi = static_cast<u32>(y);
			const float fx = x - static_cast<float>(xi), fy = y - static_cast<float>(yi);
			return (p.At(xi, yi) * (1 - fx) + p.At(xi + 1, yi) * fx) * (1 - fy) + (p.At(xi, yi + 1) * (1 - fx) + p.At(xi + 1, yi + 1) * fx) * fy;
		}

		void EncodeRamp(const Plane& p, u32 a_x, u32 a_y, Writer& w)
		{
			int v[16], lo = 255, hi = 0;
			for (u32 k = 0; k < 16; ++k) {
				v[k] = static_cast<int>(std::clamp(p.At(a_x + k % 4, a_y + k / 4), 0.f, 1.f) * 255 + .5f);
				lo = std::min(lo, v[k]);
				hi = std::max(hi, v[k]);
			}
			u64 bits = 0;
			if (hi > lo) {
				for (u32 k = 0; k < 16; ++k) {
					const int step = ((hi - v[k]) * 14 + (hi - lo)) / (2 * (hi - lo));  // 0 = hi .. 7 = lo
					const u64 code = step == 0 ? 0 : step == 7 ? 1 : step + 1;
					bits |= code << (3 * k);
				}
			}
			w.Put(static_cast<u8>(hi));
			w.Put(static_cast<u8>(lo));
			for (int i = 0; i < 6; ++i) {
				w.Put(static_cast<u8>(bits >> (8 * i)));
			}
		}

		Plane Half(const Plane& p)
		{
			Plane q{ std::max(1u, p.w / 2), std::max(1u, p.h / 2), {} };
			q.v.resize(std::size_t{ q.w } * q.h);
			for (u32 y = 0; y < q.h; ++y) {
				for (u32 x = 0; x < q.w; ++x) {
					q.v[std::size_t{ y } * q.w + x] = (p.At(2 * x, 2 * y) + p.At(2 * x + 1, 2 * y) + p.At(2 * x, 2 * y + 1) + p.At(2 * x + 1, 2 * y + 1)) / 4;
				}
			}
			return q;
		}

		// ---------------------------------------------------------------- files

		// Bethesda's name hash: CRC-32 without the usual inversions
		u32 Hash(std::string_view a_s)
		{
			u32 h = 0;
			for (u8 c : a_s) {
				h ^= c;
				for (int i = 0; i < 8; ++i) {
					h = h >> 1 ^ (h & 1 ? 0xEDB88320u : 0);
				}
			}
			return h;
		}

		Bytes ReadAt(std::ifstream& a_file, u64 a_at, u64 a_n)
		{
			if (a_n > (u64{ 256 } << 20)) {
				Fail("too much data");
			}
			Bytes b(a_n);
			a_file.seekg(static_cast<std::streamoff>(a_at));
			a_file.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(a_n));
			if (static_cast<u64>(a_file.gcount()) != a_n) {
				Fail("file ends early");
			}
			return b;
		}
	}

	std::string NormalPath(const std::string& a_path)
	{
		auto p = Lower(a_path);
		return p.starts_with("textures\\") ? p.substr(9) : p;
	}

	Bytes Inflate(const u8* a_data, std::size_t a_n, std::size_t a_size)
	{
		if (a_n < 2 || (a_data[0] & 15) != 8 || (a_data[0] << 8 | a_data[1]) % 31 || a_data[1] & 32) {
			Fail("not a zlib stream");
		}
		Bits  b{ a_data + 2, a_data + a_n };
		Bytes out;
		out.reserve(a_size);
		for (bool last = false; !last;) {
			last = b.Get(1);
			const auto kind = b.Get(2);
			if (kind == 0) {
				b.hold = b.have = 0;
				if (b.end - b.p < 4) {
					Fail("compressed data ends early");
				}
				const u32 n = b.p[0] | b.p[1] << 8;
				b.p += 4;
				if (n > static_cast<std::size_t>(b.end - b.p) || n > a_size - out.size()) {
					Fail("bad stored block");
				}
				out.insert(out.end(), b.p, b.p + n);
				b.p += n;
				continue;
			}
			if (kind == 3) {
				Fail("bad block type");
			}
			std::array<u8, 320> len{};
			u32                 lits = 288, dists = 30;
			if (kind == 1) {
				for (u32 i = 0; i < 288; ++i) {
					len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
				}
				std::fill_n(len.begin() + 288, 30, u8{ 5 });
			} else {
				lits = b.Get(5) + 257;
				dists = b.Get(5) + 1;
				const u32 codes = b.Get(4) + 4;
				if (lits > 286 || dists > 30) {
					Fail("bad code counts");
				}
				static constexpr u8 order[]{ 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
				u8                  cl[19]{};
				for (u32 i = 0; i < codes; ++i) {
					cl[order[i]] = static_cast<u8>(b.Get(3));
				}
				Huffman h;
				h.Build(cl, 19);
				for (u32 i = 0; i < lits + dists;) {
					const auto s = h.Decode(b);
					if (s < 16) {
						len[i++] = static_cast<u8>(s);
						continue;
					}
					if (s == 16 && i == 0) {
						Fail("bad code lengths");
					}
					const u8  fill = s == 16 ? len[i - 1] : 0;
					const u32 n = s == 16 ? 3 + b.Get(2) : s == 17 ? 3 + b.Get(3) : 11 + b.Get(7);
					if (n > lits + dists - i) {
						Fail("bad code lengths");
					}
					std::fill_n(len.begin() + i, n, fill);
					i += n;
				}
			}
			Huffman lit, dist;
			lit.Build(len.data(), lits);
			dist.Build(len.data() + lits, dists);
			for (;;) {
				auto s = lit.Decode(b);
				if (s < 256) {
					if (out.size() == a_size) {
						Fail("more data than announced");
					}
					out.push_back(static_cast<u8>(s));
					continue;
				}
				if (s == 256) {
					break;
				}
				s -= 257;
				if (s >= 29) {
					Fail("bad length code");
				}
				const u32  n = kLenBase[s] + b.Get(kLenBits[s]);
				const auto d = dist.Decode(b);
				if (d >= 30) {
					Fail("bad distance code");
				}
				const std::size_t back = kDistBase[d] + b.Get(kDistBits[d]);
				if (back > out.size() || n > a_size - out.size()) {
					Fail("bad copy");
				}
				for (u32 i = 0; i < n; ++i) {
					out.push_back(out[out.size() - back]);
				}
			}
		}
		if (out.size() != a_size) {
			Fail("less data than announced");
		}
		return out;
	}

	void TextureSource::Scan()
	{
		std::error_code                    ec;
		std::vector<std::filesystem::path> files;
		for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
			if (Lower(it->path().extension().string()) == ".ba2") {
				files.push_back(it->path());
			}
		}
		std::sort(files.begin(), files.end());
		for (auto& path : files) {
			const auto before = entries.size();
			try {
				std::ifstream f(path, std::ios::binary);
				const auto    head = ReadAt(f, 0, 24);
				Reader        h(head.data(), head.size());
				const auto    magic = h.Str(4);
				const auto    version = h.Get<u32>();
				const auto    kind = h.Str(4);
				const auto    count = h.Get<u32>();
				if (magic != "BTDX" || kind != "DX10" || (version != 1 && version != 7 && version != 8)) {
					continue;
				}
				// The record table has no size field: read it in pieces until done.
				Bytes       buf;
				std::size_t at = 0;
				u64         next = 24;
				auto        need = [&](std::size_t a_n) {
                    while (buf.size() - at < a_n) {
                        buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(at));
                        at = 0;
                        const auto end = std::filesystem::file_size(path);
                        const auto n = std::min<u64>(1 << 20, end > next ? end - next : 0);
                        if (n == 0) {
                            Fail("archive ends early");
                        }
                        const auto more = ReadAt(f, next, n);
                        buf.insert(buf.end(), more.begin(), more.end());
                        next += n;
                    }
				};
				for (u32 i = 0; i < count; ++i) {
					need(24);
					Reader     r(buf.data() + at, 24);
					const auto where = next - (buf.size() - at);
					const auto file = r.Get<u32>();
					r.Take(4);
					const auto folder = r.Get<u32>();
					r.Take(1);
					const std::size_t size = 24 + std::size_t{ r.Get<u8>() } * 24;
					if (where > 0xFFFFFFFF) {
						Fail("record table too large");
					}
					need(size);
					at += size;
					entries.push_back({ u64{ folder } << 32 | file, static_cast<u32>(archives.size()), static_cast<u32>(where) });
				}
				archives.push_back(path);
			} catch (const std::exception&) {
				entries.resize(before);  // damaged archive: leave it out
			}
		}
		std::stable_sort(entries.begin(), entries.end());
	}

	std::size_t TextureSource::Archives()
	{
		std::call_once(once, [this] { Scan(); });
		return archives.size();
	}

	const TextureSource::Entry* TextureSource::Find(const std::string& a_path)
	{
		Archives();
		auto       path = "textures\\" + NormalPath(a_path);
		const auto slash = path.rfind('\\');
		if (!path.ends_with(".dds")) {
			return nullptr;
		}
		const Entry key{ u64{ Hash({ path.data(), slash }) } << 32 | Hash({ path.data() + slash + 1, path.size() - slash - 5 }), 0, 0 };
		const auto  it = std::upper_bound(entries.begin(), entries.end(), key);
		return it != entries.begin() && (it - 1)->hash == key.hash ? &*(it - 1) : nullptr;
	}

	std::filesystem::path TextureSource::Loose(const std::string& a_path) const
	{
		auto p = NormalPath(a_path);
		std::replace(p.begin(), p.end(), '\\', '/');
		if (p.find("..") != std::string::npos || p.find(':') != std::string::npos) {
			return {};
		}
		return root / "textures" / p;
	}

	bool TextureSource::Has(const std::string& a_path)
	{
		std::error_code ec;
		const auto      loose = Loose(a_path);
		return !loose.empty() && (std::filesystem::is_regular_file(loose, ec) || Find(a_path));
	}

	bool TextureSource::Load(const std::string& a_path, u32 a_maxSide, Image& a_out)
	{
		const auto      loose = Loose(a_path);
		std::error_code ec;
		if (loose.empty()) {
			return false;
		}
		if (std::filesystem::is_regular_file(loose, ec)) {
			std::ifstream f(loose, std::ios::binary);
			const auto    head = ReadAt(f, 0, 128);
			auto          word = [&](const Bytes& b, std::size_t a_at) {
                u32 v;
                std::memcpy(&v, b.data() + a_at, 4);
                return v;
			};
			if (word(head, 0) != 0x20534444) {
				Fail("not a DDS file");
			}
			u64 at = 128;
			switch (word(head, 84)) {
			case 0x31545844: a_out.format = 71; break;                  // DXT1
			case 0x35545844: a_out.format = 77; break;                  // DXT5
			case 0x31495441: case 0x55344342: a_out.format = 80; break;  // ATI1, BC4U
			case 0x32495441: case 0x55354342: a_out.format = 83; break;  // ATI2, BC5U
			case 0x30315844: a_out.format = word(ReadAt(f, 128, 20), 0); at = 148; break;
			default: Fail("format not supported yet");
			}
			const auto mips = std::clamp(word(head, 28), 1u, 16u);
			const auto m = Pick(word(head, 16), word(head, 12), mips, a_maxSide);
			for (u32 i = 0; i < m.level; ++i) {
				at += MipBytes(a_out.format, std::max(1u, word(head, 16) >> i), std::max(1u, word(head, 12) >> i));
			}
			a_out.width = m.width;
			a_out.height = m.height;
			a_out.data = ReadAt(f, at, MipBytes(a_out.format, m.width, m.height));
			return true;
		}
		const auto* e = Find(a_path);
		if (!e) {
			return false;
		}
		std::ifstream f(archives[e->archive], std::ios::binary);
		const auto    head = ReadAt(f, e->record, 24);
		Reader        h(head.data(), head.size());
		h.Take(13);
		const auto chunks = h.Get<u8>();
		h.Take(2);
		const u32 height = h.Get<u16>(), width = h.Get<u16>();
		const u32 mips = h.Get<u8>();
		a_out.format = h.Get<u8>();
		if (BlockSize(a_out.format) == 0) {
			Fail("format not supported yet");
		}
		const auto m = Pick(width, height, std::clamp(mips, 1u, 16u), a_maxSide);
		const auto table = ReadAt(f, u64{ e->record } + 24, std::size_t{ chunks } * 24);
		Reader     t(table.data(), table.size());
		for (u32 i = 0; i < chunks; ++i) {
			const auto at = t.Get<u64>();
			const auto packed = t.Get<u32>();
			const auto size = t.Get<u32>();
			const u32  first = t.Get<u16>(), last = t.Get<u16>();
			t.Take(4);
			if (m.level < first || m.level > last) {
				continue;
			}
			if (size > (256u << 20)) {
				Fail("too much data");
			}
			auto data = ReadAt(f, at, packed ? packed : size);
			if (packed) {
				data = Inflate(data.data(), data.size(), size);
			}
			u64 skip = 0;
			for (u32 k = first; k < m.level; ++k) {
				skip += MipBytes(a_out.format, std::max(1u, width >> k), std::max(1u, height >> k));
			}
			const auto n = MipBytes(a_out.format, m.width, m.height);
			if (skip > data.size() || n > data.size() - skip) {
				Fail("mip outside its chunk");
			}
			a_out.width = m.width;
			a_out.height = m.height;
			a_out.data.assign(data.begin() + static_cast<std::ptrdiff_t>(skip), data.begin() + static_cast<std::ptrdiff_t>(skip + n));
			return true;
		}
		Fail("mip not found");
	}

	// Learned from textures that exist in both games:
	//  - gloss (green) is the red channel of _l, on the same scale
	//  - specular strength (red) of non-metals is about 0.7 x gloss in Fallout 4; _r is
	//    a constant 0.04 there and says nothing. On metals _r carries the strength.
	Bytes MakeSpecular(const Image* a_reflect, const Image& a_light)
	{
		Plane gloss = Decode(a_light, false);
		Plane spec = gloss;
		if (a_reflect) {
			const auto r = Decode(*a_reflect, true);
			for (u32 y = 0; y < spec.h; ++y) {
				for (u32 x = 0; x < spec.w; ++x) {
					auto& s = spec.v[std::size_t{ y } * spec.w + x];
					s = std::max(.7f * s, Sample(r, (static_cast<float>(x) + .5f) / static_cast<float>(spec.w), (static_cast<float>(y) + .5f) / static_cast<float>(spec.h)));
				}
			}
		} else {
			for (auto& s : spec.v) {
				s *= .7f;
			}
		}
		u32 mips = 1;
		for (u32 n = std::max(gloss.w, gloss.h); n > 1; n /= 2) {
			++mips;
		}
		Writer w;
		w.Raw("DDS ", 4);
		for (u32 v : { 124u, 0xA1007u, gloss.h, gloss.w, static_cast<u32>(MipBytes(83, gloss.w, gloss.h)), 1u, mips }) {
			w.Put(v);
		}
		for (int i = 0; i < 11; ++i) {
			w.Put(u32{ 0 });
		}
		w.Put(u32{ 32 });
		w.Put(u32{ 4 });
		w.Raw("BC5U", 4);
		for (u32 v : { 0u, 0u, 0u, 0u, 0u, 0x401008u, 0u, 0u, 0u, 0u }) {
			w.Put(v);
		}
		for (u32 i = 0; i < mips; ++i) {
			for (u32 y = 0; y < gloss.h; y += 4) {
				for (u32 x = 0; x < gloss.w; x += 4) {
					EncodeRamp(spec, x, y, w);
					EncodeRamp(gloss, x, y, w);
				}
			}
			spec = Half(spec);
			gloss = Half(gloss);
		}
		return std::move(w.out);
	}
}
