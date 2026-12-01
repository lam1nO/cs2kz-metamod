#include "kz/hud/hall_crosshair_geometry.h"

#include <cassert>

using namespace KZ::hallcrosshair;

int main()
{
	assert(!ShouldDraw(false, false, true));
	assert(!ShouldDraw(true, true, true));
	assert(!ShouldDraw(true, false, false));
	assert(ShouldDraw(true, false, true));
	assert(QuantizeColor(15, 233, 213) == 0x1ed);

	Settings settings;
	settings.length = 9;
	settings.thickness = 3;
	settings.gap = 5;
	settings.dot = true;
	settings.style = 4;
	settings.outline = 0;
	auto cross = Build(settings, {});
	assert(cross.count == 5 && cross.parts[0].x == -14 && cross.parts[0].width == 9);
	settings.tStyle = true;
	assert(Build(settings, {}).count == 4);
	settings.style = 3;
	assert(Build(settings, {}).parts[0].border > 0);
	settings.style = 6;
	assert(Build(settings, {}).count == 1);
	settings.style = 8;
	assert(Build(settings, {}).count == 5);
	settings.style = 9;
	assert(Build(settings, {}).count == 5);
	settings.style = 7;
	settings.tStyle = false;
	const auto quad = Build(settings, {3, 0});
	assert(quad.count == 6 && quad.parts[4].border > 0);
	settings.style = 2;
	settings.tStyle = false;
	settings.splitRatio = 0.3f;
	settings.innerAlpha = 1;
	assert(Build(settings, {12, 0}).count == 9);
	settings.style = 0;
	settings.outline = 1;
	auto outlined = Build(settings, {});
	assert(outlined.count == 10);
	assert(outlined.parts[0].width == outlined.parts[1].width + 2);
	settings.style = 6;
	settings.outline = 2;
	auto half = Build(settings, {});
	assert(half.parts[0].width == half.parts[1].width + 1);
	settings.clientVisible = false;
	assert(Build(settings, {}).count == 0);
}
