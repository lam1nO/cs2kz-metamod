#include "../src/kz/mode/bhop_ssj.h"

#include <cassert>
#include <cmath>
#include <string_view>

int main()
{
	using namespace KZ::bhop;
	using std::string_view;
	assert(string_view(SsjGainColor(64.9f)) == "{red}");
	assert(string_view(SsjGainColor(65.0f)) == "{green}");
	assert(string_view(SsjScoreColor(39.0f)) == "{red}");
	assert(string_view(SsjScoreColor(61.0f)) == "{gold}");
	assert(string_view(SsjScoreColor(80.0f)) == "{green}");
	assert(SsjFirstJumpTick(-0.03, 100) == -3);
	assert(SsjFirstJumpTick(-0.03, 128) == -4);
	assert(!SsjChatPreferenceEnabled(0));
	assert(SsjChatPreferenceEnabled(1));
	assert(!SsjChatPreferenceEnabled(2));
	assert(SsjChatPreferenceEnabled(3));
	assert(!SsjChatPreferenceEnabled(5));
	assert(SsjFirstJumpTick(0.0, 100) == 0);
	assert(SsjFirstJumpTick(0.014, 100) == 1);
	assert(SsjFirstJumpTick(0.014, 128) == 2);
	assert(SsjLinkedTakeoff(2048.78125, 2048.78124998));
	assert(SsjLinkedTakeoff(2048.78125, 2048.86));
	assert(!SsjLinkedTakeoff(2048.78125, 2048.90));
	assert(!SsjLinkedTakeoff(2048.78125, 2048.76));
	assert(!SsjLinkedTakeoff(-1.0, 0.0));
	SsjSeries series;
	const auto first = series.Takeoff(260.9f, false);
	assert(first.jump == 1 && first.speed == 260);

	series.Coast(10); // A later segment in this same window may still apply its air budget.
	series.Sample(10, 250.0f, 15.0f, 0.0f, -250.0f, 275.0f, 0.0f);
	series.Sample(10, 250.0f, 0.0f, 0.0f, 250.0f, 275.0f, 0.0f); // An extra subtick cut.
	series.Sample(11, 250.0f, -15.0f, 0.0f, 0.0f, 280.0f, 0.0f);
	series.Sample(12, 250.0f, 32.0f, 0.0f, 250.0f, 285.0f, 0.0f);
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

	series.Reset();
	series.Takeoff(300.0f, false);
	series.Sample(20, 250.0f, 15.0f, 0.0f, 250.0f, 300.0f, 178.0f);
	const float ideal = static_cast<float>(std::atan(0.1) * 180.0 / std::acos(-1.0));
	series.Sample(21, 250.0f, 15.0f, 0.0f, 250.0f, 300.0f, 178.0f + ideal - 360.0f);
	series.Coast(22);
	series.Sample(23, 250.0f, 15.0f, 0.0f, 250.0f, 300.0f, -150.0f);
	const auto turned = series.Takeoff(395.0f, true);
	assert(std::abs(turned.strafeScore - 25.0f) < 0.001f);
	assert(turned.sync == 75.0f);
}
