#include "../src/kz/mode/bhop_ssj.h"

#include <cassert>
#include <cmath>

int main()
{
	using namespace KZ::bhop;
	assert(SsjLinkedTakeoff(2048.78125, 2048.78124998));
	assert(SsjLinkedTakeoff(2048.78125, 2048.86));
	assert(!SsjLinkedTakeoff(2048.78125, 2048.90));
	assert(!SsjLinkedTakeoff(2048.78125, 2048.76));
	assert(!SsjLinkedTakeoff(-1.0, 0.0));
	SsjSeries series;
	const auto first = series.Takeoff(260.9f, false);
	assert(first.jump == 1 && first.speed == 260);

	series.Coast(10); // A later segment in this same window may still apply its air budget.
	series.Sample(10, 250.0f, 15.0f, 0.0f, -250.0f);
	series.Sample(10, 250.0f, 0.0f, 0.0f, 250.0f); // An extra subtick cut.
	series.Sample(11, 250.0f, -15.0f, 0.0f, 0.0f);
	series.Sample(12, 250.0f, 32.0f, 0.0f, 250.0f);
	series.Coast(13);
	series.Coast(13);
	const auto second = series.Takeoff(384.5f, true);
	assert(second.jump == 2 && second.speed == 384 && second.strafes == 1);
	assert(std::abs(second.gain - 25.0f) < 0.001f && second.sync == 50.0f);

	const auto stationary = series.Takeoff(384.5f, true);
	assert(stationary.jump == 3 && stationary.gain == 0.0f && stationary.sync == 0.0f);
	assert(series.Takeoff(278.0f, false).jump == 1);
	series.Reset();
	assert(series.Last().jump == 0);
	assert(series.Takeoff(289.0f, true).jump == 1);
}
