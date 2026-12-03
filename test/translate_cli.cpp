// translate_cli [--data <dir>] <in> <out> [<in> <out> ...]: runs the translation core outside the game.
// With --data, <dir> stands for the game's Data folder (file names in lower case): behaviours
// below it can read the animations they play, as in the game.
#include "../core/Translate.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
int main(int c, char** v)
{
	std::filesystem::path data;
	int                   first = 1;
	if (c > 2 && std::string(v[1]) == "--data") {
		data = std::filesystem::absolute(v[2]).lexically_normal();
		first = 3;
	}
	if ((c - first) % 2 != 0 || c - first < 2) return 2;
	fo76::FileReader read;
	if (!data.empty()) {
		read = [&](const std::string& a_path, fo76::Bytes& a_out) {
			std::string p = a_path;
			std::ranges::replace(p, '\\', '/');
			std::ranges::transform(p, p.begin(), [](unsigned char x) { return static_cast<char>(std::tolower(x)); });
			std::ifstream f(data / p, std::ios::binary);
			if (!f) return false;
			a_out.assign(std::istreambuf_iterator<char>(f), {});
			return true;
		};
	}
	int bad = 0;
	for (int i = first; i < c; i += 2) {
		std::ifstream f(v[i], std::ios::binary);
		fo76::Bytes   in(std::istreambuf_iterator<char>(f), {}), out;
		std::string   why, path;
		if (!data.empty()) {
			const auto rel = std::filesystem::absolute(v[i]).lexically_normal().lexically_relative(data);
			if (!rel.empty() && *rel.begin() != "..") path = rel.string();
		}
		auto r = fo76::TranslateNif(in, out, why);
		if (r == fo76::Result::kNotFo76) r = fo76::TranslateHkx(in, out, why, path, read);
		if (r == fo76::Result::kNotFo76) r = fo76::TranslateMaterial(in, out, why, [](auto&) { return true; });
		if (r == fo76::Result::kTranslated && !why.empty()) std::cout << "note " << why << "\t" << v[i] << "\n";
		if (r == fo76::Result::kTranslated)
			std::ofstream(v[i + 1], std::ios::binary).write(reinterpret_cast<char*>(out.data()), out.size());
		else { ++bad; std::cout << (r == fo76::Result::kNotFo76 ? "not fo76" : why) << "\t" << v[i] << "\n"; }
	}
	return bad != 0;
}
