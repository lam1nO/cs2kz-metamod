#pragma once

#include <charconv>
#include <string_view>

namespace KZ::bhop
{
	enum class NamedZone { None, Start, End, Checkpoint };

	struct MapZone
	{
		NamedZone type = NamedZone::None;
		int number = 0;
	};

	inline MapZone ParseNamedZone(std::string_view name, int maxCheckpoints)
	{
		if (name.substr(0, 5) == "[PR#]")
			name.remove_prefix(5);
		if (name == "map_start")
			return {NamedZone::Start};
		if (name == "map_end")
			return {NamedZone::End};
		if (name.substr(0, 6) != "map_cp")
			return {};
		name.remove_prefix(6);
		if (!name.empty() && name.front() == '_')
			name.remove_prefix(1);
		if (name.empty() || name.front() < '1' || name.front() > '9')
			return {};
		int number = 0;
		const auto end = name.data() + name.size();
		const auto parsed = std::from_chars(name.data(), end, number);
		if (parsed.ec != std::errc{} || parsed.ptr != end || number > maxCheckpoints)
			return {};
		return {NamedZone::Checkpoint, number};
	}
}
