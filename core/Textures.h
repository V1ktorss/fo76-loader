#pragma once
#include "Translate.h"

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace fo76
{
	// zlib stream -> exactly a_size bytes; throws if the data is damaged.
	Bytes Inflate(const std::uint8_t* a_data, std::size_t a_n, std::size_t a_size);

	// One mip level, still block compressed.
	struct Image
	{
		std::uint32_t width{ 0 };
		std::uint32_t height{ 0 };
		std::uint32_t format{ 0 };  // DXGI number
		Bytes         data;
	};

	// Finds textures in a Data folder: loose files first, then texture archives (BA2 DX10).
	class TextureSource
	{
	public:
		explicit TextureSource(std::filesystem::path a_data) : root(std::move(a_data)) {}

		// Paths are relative to "textures". Reading starts at the first mip that is
		// no larger than a_maxSide.
		bool Has(const std::string& a_path);
		bool Load(const std::string& a_path, std::uint32_t a_maxSide, Image& a_out);

		std::size_t Archives();

	private:
		struct Entry
		{
			std::uint64_t hash;  // folder << 32 | file
			std::uint32_t archive;
			std::uint32_t record;  // offset of the file's record; records are near the start
			bool          operator<(const Entry& a_o) const { return hash < a_o.hash; }
		};

		void                  Scan();
		const Entry*          Find(const std::string& a_path);
		std::filesystem::path Loose(const std::string& a_path) const;

		std::filesystem::path              root;
		std::once_flag                     once;
		std::vector<std::filesystem::path> archives;
		std::vector<Entry>                 entries;
	};

	// Lower case, backslashes, without a leading "textures\\"
	std::string NormalPath(const std::string& a_path);

	// Fallout 76 _r (may be null) and _l -> Fallout 4 _s as a DDS file (BC5 with mips).
	Bytes MakeSpecular(const Image* a_reflect, const Image& a_light);
}
