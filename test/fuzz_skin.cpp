// fuzz_skin <rounds> <in...>: random damage to skinned models must never crash the translation core.
#include "../core/Translate.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
int main(int c, char** v)
{
	if (c < 3) return 2;
	std::mt19937 g(76);
	const int rounds = std::atoi(v[1]);
	long ok = 0, no = 0;
	for (int i = 2; i < c; ++i) {
		std::ifstream f(v[i], std::ios::binary);
		const fo76::Bytes in(std::istreambuf_iterator<char>(f), {});
		if (in.size() < 64) continue;
		for (int r = 0; r < rounds; ++r) {
			auto b = in;
			if (r % 8 == 0) b.resize(g() % b.size());
			else for (unsigned k = 1 + g() % 4; k--;) {
				// the interesting parts are at the ends, the middle is vertex data
				const auto n = std::min<std::size_t>(b.size(), 4000);
				const auto p = g() % 3 == 0 ? g() % b.size() : g() % 2 ? g() % n : b.size() - 1 - g() % n;
				b[p] = static_cast<fo76::Bytes::value_type>(g() % 3 ? g() : 255);
			}
			fo76::Bytes out; std::string why;
			(fo76::TranslateNif(b, out, why) == fo76::Result::kTranslated ? ok : no)++;
		}
	}
	std::cout << "translated " << ok << " refused " << no << "\n";
}
