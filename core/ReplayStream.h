#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fo76
{
	// Stands in for a stream whose first bytes were already read to identify the file.
	// It hands those bytes out again and then passes everything to the original.
	// Streams from compressed archives cannot seek backwards (the engine returns
	// "unsupported"), so the original is never rewound.
	//
	// Base is RE::NiBinaryStream in the plugin and a stand-in in the tests.
	template <class Base>
	class ReplayStream final : public Base
	{
	public:
		using BufferInfo = typename Base::BufferInfo;

		ReplayStream(Base& a_original, const std::uint8_t* a_head, std::size_t a_size) :
			original(a_original), head(a_head), size(a_size)
		{}
		~ReplayStream() override = default;

		explicit operator bool() const override { return static_cast<bool>(original); }

		void Seek(std::ptrdiff_t a_n) override
		{
			if (pos < size) {
				const auto to = static_cast<std::ptrdiff_t>(pos) + a_n;
				if (to < static_cast<std::ptrdiff_t>(size)) {
					pos = to < 0 ? 0 : static_cast<std::size_t>(to);
					return;
				}
				a_n = to - static_cast<std::ptrdiff_t>(size);
				pos = size;
				if (a_n == 0) {
					return;
				}
			}
			Pass([&] { original.Seek(a_n); });
		}

		std::size_t GetPosition() const override
		{
			if (pos < size) {
				return pos;
			}
			original.absoluteCurrentPos = this->absoluteCurrentPos;
			return original.GetPosition();
		}

		void GetBufferInfo(BufferInfo& a_info) override
		{
			Pass([&] { original.GetBufferInfo(a_info); });
		}

		std::size_t DoRead(void* a_to, std::size_t a_n) override
		{
			const auto own = std::min(a_n, size - pos);
			std::memcpy(a_to, head + pos, own);
			pos += own;
			if (own == a_n) {
				return own;
			}
			std::size_t rest = 0;
			Pass([&] { rest = original.DoRead(static_cast<std::uint8_t*>(a_to) + own, a_n - own); });
			return own + rest;
		}

		std::size_t DoWrite(const void*, std::size_t) override { return 0; }

	private:
		// Callers advance absoluteCurrentPos on the object they hold, which is this one.
		template <class F>
		void Pass(F&& a_call)
		{
			original.absoluteCurrentPos = this->absoluteCurrentPos;
			a_call();
			this->absoluteCurrentPos = original.absoluteCurrentPos;
		}

		Base&               original;
		const std::uint8_t* head;
		std::size_t         size;
		std::size_t         pos{ 0 };
	};
}
