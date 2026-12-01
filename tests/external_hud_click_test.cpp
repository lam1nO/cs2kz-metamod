#include "../src/kz/hud/layout/external_hud_click.h"

#include <cassert>
#include <cstring>
#include <string>

int main()
{
	const std::string first = "0123456789abcdef0123456789abcdef";
	const std::string second = "fedcba9876543210fedcba9876543210";
	assert(IsHudClickEpoch(first));
	assert(IsHudClickEpoch(second));
	assert(!IsHudClickEpoch(""));
	assert(!IsHudClickEpoch(first.substr(1)));
	assert(!IsHudClickEpoch(first + "0"));
	assert(!IsHudClickEpoch("0123456789Abcdef0123456789abcdef"));
	assert(!IsHudClickEpoch("0123456789;bcdef0123456789abcdef"));

	char cmd[128];
	FormatExternalHudClick(cmd, 5, "gg_close", "");
	assert(std::strcmp(cmd, "css_ui_click 5 gg_close\n") == 0);
	FormatExternalHudClick(cmd, 5, "gsm_close", first);
	const std::string queued = cmd;
	FormatExternalHudClick(cmd, 5, "gsm_close", second);
	assert(queued == "css_ui_click 5 gsm_close " + first + "\n");
	assert(cmd == "css_ui_click 5 gsm_close " + second + "\n");

	const std::string longestId(48, 'x');
	FormatExternalHudClick(cmd, 63, longestId.c_str(), second);
	assert(cmd == "css_ui_click 63 " + longestId + " " + second + "\n");
}
