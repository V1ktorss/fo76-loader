// fuzz_hkx [--data <dir>] <rounds> <file>...: damages Havok files and AnimTextData and translates them.
// Build with -fsanitize=address,undefined. Passes if nothing is reported. Names ending
// in .txt are taken as AnimTextData, of the kind given by the first digit of the name.
// With --data (Data in lower case, holding the files), behaviours read their animations
// from there, damaged as well.
#include "../core/Translate.h"
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
std::mt19937 rng(7);
void Damage(fo76::Bytes& in, int r)
{
	if (in.empty()) return;
	switch (r % 4) {
	case 0: in.resize(rng() % (in.size() + 1)); break;
	case 1: for (int k = 0; k < 3; ++k) in[rng() % in.size()] = static_cast<std::uint8_t>(rng()); break;
	case 2: for (int k = 0; k < 40; ++k) in[rng() % in.size()] ^= static_cast<std::uint8_t>(1u << rng() % 8); break;
	default:
		if (in.size() > 8) {
			const auto at = (rng() % (in.size() - 4)) & ~std::size_t{ 3 };
			const std::uint32_t x = rng() % 2 ? 0xFFFFFFFFu : rng() % 4096;
			for (int k = 0; k < 4; ++k) in[at + k] = static_cast<std::uint8_t>(x >> 8 * k);
		}
	}
}
int main(int c, char** v)
{
	std::filesystem::path data;
	int                   first = 1;
	if (c > 2 && std::string(v[1]) == "--data") {
		data = std::filesystem::absolute(v[2]).lexically_normal();
		first = 3;
	}
	std::size_t      ok = 0, no = 0, reads = 0;
	const int        rounds = std::atoi(v[first]);
	fo76::FileReader read;
	if (!data.empty()) {
		read = [&](const std::string& a_path, fo76::Bytes& a_out) {
			std::string p = a_path;
			for (auto& ch : p) ch = ch == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			std::ifstream f(data / p, std::ios::binary);
			if (!f) return false;
			a_out.assign(std::istreambuf_iterator<char>(f), {});
			Damage(a_out, static_cast<int>(reads++));
			return true;
		};
	}
	for (int i = first + 1; i < c; ++i) {
		const std::filesystem::path path(v[i]);
		std::ifstream               f(path, std::ios::binary);
		const fo76::Bytes           good(std::istreambuf_iterator<char>(f), {});
		const bool                  text = path.extension() == ".txt";
		std::string                 graph;
		if (!data.empty()) {
			const auto rel = std::filesystem::absolute(path).lexically_normal().lexically_relative(data);
			if (!rel.empty() && *rel.begin() != "..") graph = rel.string();
		}
		for (int r = 0; r < rounds; ++r) {
			fo76::Bytes in = good, out;
			std::string why;
			Damage(in, r);
			const auto res = text ? fo76::TranslateAnimText(static_cast<fo76::AnimText>(path.filename().string()[0] - '0'), in, out, why) : fo76::TranslateHkx(in, out, why, graph, read);
			++(res == fo76::Result::kTranslated ? ok : no);
		}
	}
	std::cout << ok << " translated, " << no << " refused, " << reads << " animations read\n";
}
