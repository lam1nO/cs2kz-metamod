#include "../src/kz/hud/layout/movement_layout.h"

#include <cassert>
#include <string_view>

int main()
{
	using namespace KZ::hud;
	int lookups = 0;
	const auto allMounted = [&](const char *) { ++lookups; return true; };
	assert(!SelectMovementLayout(false, MovementLayout::Hud, allMounted));
	assert(!SelectMovementLayout(false, MovementLayout::Editor, allMounted));
	assert(lookups == 0);
	assert(std::string_view(SelectMovementLayout(true, MovementLayout::Hud, allMounted))
		== "panorama/layout/custom_game/gymstrike_movement/v1/hud.vxml_c");
	assert(lookups == 1);
	assert(std::string_view(SelectMovementLayout(true, MovementLayout::Editor, allMounted))
		== "panorama/layout/custom_game/gymstrike_movement/v1/editor.vxml_c");

	auto nothingMounted = [](const char *) { return false; };
	assert(!SelectMovementLayout(true, MovementLayout::Hud, nothingMounted));
	assert(!SelectMovementLayout(true, MovementLayout::Editor, nothingMounted));
	auto xmlOnly = [](std::string_view path) { return path.find(".vxml_c") != path.npos; };
	assert(SelectMovementLayout(true, MovementLayout::Hud, xmlOnly));
	assert(!SelectMovementLayout(true, MovementLayout::Editor, xmlOnly));
	auto editorMounted = [](std::string_view path) {
		return path == "panorama/layout/custom_game/gymstrike_movement/v1/editor.vxml_c"
			|| path == "panorama/styles/custom_game/gymstrike_movement/v1/cyber/quickmenu-tab.vcss_c";
	};
	assert(SelectMovementLayout(true, MovementLayout::Editor, editorMounted));
	assert(!SelectMovementLayout(true, MovementLayout::Hud, editorMounted));
}
