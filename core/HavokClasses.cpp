#include "HavokFile.h"

namespace fo76::havok
{
	namespace
	{
#include "HavokClasses.inc"
	}

	const ClassInfo* FindClass(std::string_view a_name)
	{
		static const auto map = [] {
			std::map<std::string_view, const ClassInfo*> m;
			for (auto& c : kClassTable) {
				m.emplace(c.name, &c);
			}
			return m;
		}();
		const auto it = map.find(a_name);
		return it == map.end() ? nullptr : it->second;
	}

	const ClassInfo&   ClassAt(std::int16_t a_index) { return kClassTable[a_index]; }
	const ClassMember* MembersOf(const ClassInfo& a_class) { return kMembers + a_class.first; }
}
