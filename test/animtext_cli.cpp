// animtext_cli <kind 0-3> <in> <out>...: runs the AnimTextData translation outside the game.
#include "../core/Translate.h"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
int main(int c, char** v)
{
	int bad = 0;
	for (int i = 1; i + 2 < c; i += 3) {
		std::ifstream f(v[i + 1], std::ios::binary);
		fo76::Bytes   in(std::istreambuf_iterator<char>(f), {}), out;
		std::string   why;
		const auto    r = fo76::TranslateAnimText(static_cast<fo76::AnimText>(std::atoi(v[i])), in, out, why);
		if (r == fo76::Result::kNotFo76) std::cout << "same\t" << v[i + 1] << "\n";
		else if (r == fo76::Result::kTranslated)
			std::ofstream(v[i + 2], std::ios::binary).write(reinterpret_cast<char*>(out.data()), out.size());
		else { ++bad; std::cout << "BAD " << why << "\t" << v[i + 1] << "\n"; }
	}
	return bad != 0;
}
