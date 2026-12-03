#pragma once
#include "Translate.h"

namespace fo76
{
	// Fallout 76 collision (Havok 2015.1 tagfile) -> Fallout 4 collision (Havok
	// 2014.1.0 packfile). Throws std::runtime_error if something cannot be carried over.
	Bytes TranslateHavok(const std::uint8_t* a_data, std::size_t a_size);
}
