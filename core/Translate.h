#pragma once
// Fallout 76 -> Fallout 4 file translation. Plain C++, no game dependency, so it
// can be tested outside the game. Never touches the input buffer.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fo76
{
	using Bytes = std::vector<std::uint8_t>;

	enum class Result
	{
		kNotFo76,      // not a Fallout 76 file: use the original unchanged
		kTranslated,   // a_out holds the Fallout 4 version
		kUnsupported,  // Fallout 76 file this version cannot translate (see a_why)
	};

	// Answers whether a texture (path below "textures\") is available to the game.
	using TextureExists = std::function<bool(const std::string&)>;

	// Builds a Fallout 4 _s map from the _r (may be empty) and _l texture and returns
	// its path below "textures\", or an empty string if that is not possible.
	using SpecularMaker = std::function<std::string(const std::string& a_reflect, const std::string& a_light)>;

	// True if the first bytes look like a Fallout 76 file. The NIF check needs 56 bytes.
	bool LooksLikeFo76Nif(const std::uint8_t* a_data, std::size_t a_size);
	bool LooksLikeFo76Material(const std::uint8_t* a_data, std::size_t a_size);

	// kTranslated with a non-empty a_why: usable, but collision was (partly) left out.
	Result TranslateNif(const Bytes& a_in, Bytes& a_out, std::string& a_why);
	// Reads a game file, path relative to Data ("meshes\\actors\\...\\x.hkx"). False if it is not there.
	using FileReader = std::function<bool(const std::string&, Bytes&)>;

	// Havok files: animations, skeletons, behaviours, characters, projects. a_path is the
	// file's own path relative to Data; with a_read, behaviours can look at the animations
	// they play (direction and speed of movement clips).
	bool   LooksLikeFo76Hkx(const std::uint8_t* a_data, std::size_t a_size);
	Result TranslateHkx(const Bytes& a_in, Bytes& a_out, std::string& a_why, const std::string& a_path = {}, const FileReader& a_read = {});

	// Files below Meshes\AnimTextData. kNotFo76 also means "readable as it is".
	enum class AnimText
	{
		kOffsets,  // AnimationOffsets
		kClips,    // ClipGeneratorData
		kEvents,   // AnimEventInfo
		kSpeeds,   // AnimationSpeedInfo
	};
	Result TranslateAnimText(AnimText a_kind, const Bytes& a_in, Bytes& a_out, std::string& a_why);

	Result TranslateMaterial(const Bytes& a_in, Bytes& a_out, std::string& a_why, const TextureExists& a_exists, const SpecularMaker& a_make = {});
}
