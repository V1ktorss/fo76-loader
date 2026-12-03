#pragma once
#include "Translate.h"

#include <cstring>
#include <stdexcept>

namespace fo76
{
	// Bounds-checked: a damaged file throws instead of reading past the end.
	class Reader
	{
	public:
		Reader(const std::uint8_t* a_data, std::size_t a_size) : data(a_data), size(a_size) {}

		template <class T>
		T Get()
		{
			T v;
			std::memcpy(&v, Take(sizeof(T)), sizeof(T));
			return v;
		}

		const std::uint8_t* Take(std::size_t a_n)
		{
			if (a_n > size - pos) {
				throw std::runtime_error("unexpected end of file");
			}
			auto p = data + pos;
			pos += a_n;
			return p;
		}

		std::string Str(std::size_t a_n)
		{
			auto p = Take(a_n);
			return { reinterpret_cast<const char*>(p), a_n };
		}

		std::string Str32() { return Str(Get<std::uint32_t>()); }
		std::size_t Left() const { return size - pos; }

		const std::uint8_t* data;
		std::size_t         size;
		std::size_t         pos{ 0 };
	};

	class Writer
	{
	public:
		template <class T>
		void Put(T a_v)
		{
			auto p = reinterpret_cast<const std::uint8_t*>(&a_v);
			out.insert(out.end(), p, p + sizeof(T));
		}

		void Raw(const void* a_p, std::size_t a_n)
		{
			auto p = static_cast<const std::uint8_t*>(a_p);
			out.insert(out.end(), p, p + a_n);
		}

		void Str32(const std::string& a_s)
		{
			Put(static_cast<std::uint32_t>(a_s.size()));
			Raw(a_s.data(), a_s.size());
		}

		Bytes out;
	};

	inline std::string Lower(std::string a_s)
	{
		for (auto& c : a_s) {
			if (c >= 'A' && c <= 'Z') {
				c += 32;
			} else if (c == '/') {
				c = '\\';
			}
		}
		return a_s;
	}
}
