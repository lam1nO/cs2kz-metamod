#pragma once

#include <cstdio>
#include <string>
#include <string_view>

inline bool IsHudClickEpoch(std::string_view epoch)
{
	return epoch.size() == 32 && epoch.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

// The caller passes a validated button ID and the epoch bound to its entity.
inline void FormatExternalHudClick(char (&cmd)[128], int slot, const char *id, const std::string &epoch)
{
	if (epoch.empty())
	{
		std::snprintf(cmd, sizeof(cmd), "css_ui_click %d %s\n", slot, id);
	}
	else
	{
		std::snprintf(cmd, sizeof(cmd), "css_ui_click %d %s %s\n", slot, id, epoch.c_str());
	}
}
