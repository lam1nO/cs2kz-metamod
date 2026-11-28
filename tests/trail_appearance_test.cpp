#include "../src/kz/beam/trail_appearance.h"

#include <cassert>
#include <limits>

int main()
{
	using namespace trailappearance;

	assert(!HasPersonalColor(0));
	assert(HasPersonalColor(0x000000ff));
	assert(HasPersonalColor(0xb02ad7ff));
	assert(!HasPersonalColor(0x11223380));
	assert(!HasPersonalColor(-1));
	assert(!HasPersonalColor(0x1000000ffLL));

	assert(WidthScale(50) == .5f);
	assert(WidthScale(75) == 1.f);
	assert(WidthScale(125) == 1.f);
	assert(WidthScale(150) == 2.f);
	assert(WidthScale(175) == 2.f);
	assert(WidthScale(200) == 2.f);
	assert(WidthScale(49) == 1.f);
	assert(WidthScale(201) == 1.f);
	assert(WidthScale(std::numeric_limits<double>::quiet_NaN()) == 1.f);

	assert(WidthPreset(50) == 0 && WidthPreset(100) == 1 && WidthPreset(200) == 2);
	assert(WidthDiameter(0, true) == .65f && WidthDiameter(1, true) == 1.3f && WidthDiameter(2, true) == 2.6f);
	assert(WidthDiameter(0, false) == .5f && WidthDiameter(1, false) == 1.f && WidthDiameter(2, false) == 2.f);
	assert(ResolveLeadColor(MissingColor, 0x112233ff) == 0x112233ff);
	assert(ResolveLeadColor(0, 0x112233ff) == 0);
	assert(ResolveLeadColor(0xff0011ff, 0x112233ff) == 0xff0011ff);

	assert(ScaledRadiusOffset(1.f, -.5f, 1.f, .3f, 9.f) == -.5f);
	assert(ScaledRadiusOffset(1.f, -.5f, 2.f, .3f, 9.f) == 0.f);
	assert(ScaledRadiusOffset(.5f, 0.f, .5f, .15f, 8.5f) == -.25f);
	assert(ScaledRadiusOffset(1.f, 8.f, 2.f, .3f, 9.f) == 8.f);
}
