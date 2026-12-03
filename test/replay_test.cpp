// Compares ReplayStream with a plain stream over the same bytes, using an original
// that refuses to seek backwards, like the engine's compressed archive streams.
#include "../core/ReplayStream.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
struct Stream
{
	struct BufferInfo { std::size_t pos; };
	virtual ~Stream() = default;
	virtual explicit operator bool() const = 0;
	virtual void Seek(std::ptrdiff_t) = 0;
	virtual std::size_t GetPosition() const = 0;
	virtual void GetBufferInfo(BufferInfo&) = 0;
	virtual std::size_t DoRead(void*, std::size_t) = 0;
	virtual std::size_t DoWrite(const void*, std::size_t) = 0;
	std::size_t absoluteCurrentPos{ 0 };
};
struct Forward final : Stream
{
	explicit Forward(const std::vector<std::uint8_t>& d) : d(d) {}
	explicit operator bool() const override { return true; }
	void Seek(std::ptrdiff_t n) override { if (n < 0) { ++refused; return; } p = std::min(p + n, d.size()); }
	std::size_t GetPosition() const override { return p; }
	void GetBufferInfo(BufferInfo& i) override { i.pos = p; }
	std::size_t DoRead(void* t, std::size_t n) override { n = std::min(n, d.size() - p); std::memcpy(t, d.data() + p, n); p += n; return n; }
	std::size_t DoWrite(const void*, std::size_t) override { return 0; }
	const std::vector<std::uint8_t>& d; std::size_t p{ 0 }; int refused{ 0 };
};
#define CHECK(x) if (!(x)) { std::printf("FAILED line %d: %s (round %d)\n", __LINE__, #x, round); return 1; }
int main()
{
	std::mt19937 rng(7);
	for (int round = 0; round < 20000; ++round) {
		std::vector<std::uint8_t> data(1 + rng() % 400);
		for (auto& b : data) b = static_cast<std::uint8_t>(rng());
		Forward plain(data), orig(data);
		std::uint8_t head[56];
		const auto got = orig.DoRead(head, sizeof(head));
		fo76::ReplayStream<Stream> replay(orig, head, got);
		for (int k = 0; k < 12; ++k) {
			if (rng() % 3) {
				std::uint8_t a[200]{}, b[200]{};
				const auto n = rng() % 200;
				const auto x = plain.DoRead(a, n), y = replay.DoRead(b, n);
				plain.absoluteCurrentPos += x; replay.absoluteCurrentPos += y;
				CHECK(x == y && std::memcmp(a, b, 200) == 0);
			} else {
				const auto n = static_cast<std::ptrdiff_t>(rng() % 90);
				plain.Seek(n); replay.Seek(n);
			}
			CHECK(plain.GetPosition() == replay.GetPosition());
			CHECK(plain.absoluteCurrentPos == replay.absoluteCurrentPos);
		}
		CHECK(orig.refused == 0);
	}
	std::puts("replay ok");
}
