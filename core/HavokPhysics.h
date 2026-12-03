#pragma once
#include "HavokFile.h"

#include <functional>
#include <memory>

namespace fo76::havok
{
	// Collision systems, ragdolls, shapes and constraints. Their layouts differ too much
	// between the games for the general translation in Hkx.cpp.
	class Physics
	{
	public:
		using Done = std::map<std::size_t, std::size_t>;  // tagfile offset -> packfile offset
		using SkeletonMaker = std::function<std::size_t(const View&)>;

		virtual ~Physics() = default;
		virtual std::size_t Object(const View& a_object) = 0;

		static std::unique_ptr<Physics> Make(const Tagfile& a_in, Packfile& a_out, Done& a_done, SkeletonMaker a_skeleton);
	};
}
