// fuzz_textures <dir with DDS files> <zlib file> <unpacked size>: damaged input must never crash.
#include "../core/Textures.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
int main(int, char** v)
{
	std::mt19937 rng(3); int ok = 0, bad = 0;
	std::ifstream f(v[2], std::ios::binary);
	const fo76::Bytes z(std::istreambuf_iterator<char>(f), {});
	std::cout << "inflate " << fo76::Inflate(z.data(), z.size(), std::stoul(v[3])).size() << "\n";
	for (int i = 0; i < 3000; ++i) {
		auto b = z; for (int k = 1 + rng() % 4; k; --k) b[rng() % b.size()] = rng();
		if (rng() % 3 == 0) b.resize(rng() % b.size());
		try { fo76::Inflate(b.data(), b.size(), std::stoul(v[3])); ++ok; } catch (const std::exception&) { ++bad; }
	}
	for (int i = 0; i < 1500; ++i) {
		fo76::Image r{ rng() % 70, rng() % 70, 70 + rng() % 15, {} }, l{ 1 + rng() % 70, 1 + rng() % 70, 71, {} };
		r.data.resize(rng() % 6000); l.data.resize(rng() % 6000);
		for (auto& x : r.data) x = rng();
		for (auto& x : l.data) x = rng();
		try { fo76::MakeSpecular(rng() % 2 ? &r : nullptr, l); ++ok; } catch (const std::exception&) { ++bad; }
	}
	// damaged archive and loose files
	namespace fs = std::filesystem; const fs::path d = fs::path(v[1]) / "fuzz"; fs::create_directories(d / "textures");
	std::ifstream a(fs::path(v[1]) / "x.ba2", std::ios::binary); const fo76::Bytes ba(std::istreambuf_iterator<char>(a), {});
	for (int i = 0; i < 1500; ++i) {
		auto b = ba; for (int k = rng() % 8; k; --k) b[rng() % (rng() % 2 ? 120 : b.size())] = rng();
		if (rng() % 4 == 0) b.resize(1 + rng() % b.size());
		std::ofstream(d / "x.ba2", std::ios::binary).write(reinterpret_cast<char*>(b.data()), b.size());
		fo76::TextureSource s(d); fo76::Image m;
		try { ++(s.Load("a\\b_l.dds", 64, m) ? ok : bad); } catch (const std::exception&) { ++bad; }
	}
	std::cout << "ok " << ok << " rejected " << bad << "\n";
}
