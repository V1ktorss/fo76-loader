// fuzz_havok <fo76.nif>...: damages the collision data; must never crash (build with sanitizers).
#include "../core/Translate.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <string_view>
int main(int c, char** v)
{
	std::mt19937 rng(1);
	int ok = 0, dropped = 0, refused = 0;
	for (int i = 1; i < c; ++i) {
		std::ifstream f(v[i], std::ios::binary);
		const fo76::Bytes in(std::istreambuf_iterator<char>(f), {});
		const auto at = std::string_view(reinterpret_cast<const char*>(in.data()), in.size()).find("TAG0");
		if (at == std::string_view::npos) continue;
		const std::size_t n = std::min<std::size_t>(in.size() - at, 40000);
		for (int k = 0; k < 60; ++k) {
			auto b = in;
			for (int m = 1 + rng() % 6; m; --m) b[at + rng() % n] = rng() % 3 ? rng() : (rng() % 2 ? 0xFF : 0);
			fo76::Bytes out; std::string why;
			auto r = fo76::TranslateNif(b, out, why);
			++(r != fo76::Result::kTranslated ? refused : why.empty() ? ok : dropped);
		}
	}
	std::cout << "translated " << ok << ", collision dropped " << dropped << ", refused " << refused << "\n";
}
