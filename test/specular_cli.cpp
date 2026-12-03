// specular_cli <Data folder> <out folder> <texture base>...   (foo\bar -> bar_s.dds from foo\bar_r / _l)
#include "../core/Textures.h"
#include <chrono>
#include <fstream>
#include <iostream>
int main(int c, char** v)
{
	using Clock = std::chrono::steady_clock;
	auto ms = [](auto a) { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - a).count(); };
	auto t = Clock::now();
	fo76::TextureSource s(v[1]);
	std::cout << s.Archives() << " archives, " << ms(t) << " ms\n";
	for (int i = 3; i < c; ++i) {
		t = Clock::now();
		try {
			const std::string b = v[i];
			fo76::Image r, l;
			const bool hr = s.Load(b + "_r.dds", 1024, r), hl = s.Load(b + "_l.dds", 1024, l);
			if (!hl) { std::cout << "missing\t" << b << "\n"; continue; }
			auto out = fo76::MakeSpecular(hr ? &r : nullptr, l);
			std::ofstream(std::string(v[2]) + "/" + std::to_string(i - 3) + ".dds", std::ios::binary).write(reinterpret_cast<char*>(out.data()), out.size());
			std::cout << "ok\t" << b << "\t" << l.width << "x" << l.height << "\t" << ms(t) << " ms\n";
		} catch (const std::exception& e) { std::cout << e.what() << "\t" << v[i] << "\n"; }
	}
}
