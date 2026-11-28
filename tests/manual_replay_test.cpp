#include "kz/recording/manual_replay.h"

#include <cassert>
#include <cmath>
#include <limits>
#include <initializer_list>

using namespace KZ::recording;

int main()
{
	assert(ParseManualReplayDuration("10", 64) == 10);
	assert(ParseManualReplayDuration("0.25", 64) == 0.25);
	assert(ParseManualReplayDuration("0.015625", 64) == 0.015625);
	for (const char *input : {"", "nick", "10oops", "0", "-4", "nan", "inf", "1e999", "0.001"})
	{
		assert(!ParseManualReplayDuration(input, 64));
	}

	assert(CountReplayTicks(640, 2000, 64) == 2000);
	assert(CountReplayTicks(10, 2000, 64) == 640);
	assert(CountReplayTicks(10, 0, 64) == 0);
	assert(CountReplayTicks(0, 640, 64) == 0);
	assert(CountReplayTicks(-1, 640, 64) == 0);
	assert(CountReplayTicks(std::numeric_limits<double>::quiet_NaN(), 640, 64) == 0);
	assert(CountReplayTicks(std::numeric_limits<double>::infinity(), 640, 64) == 0);
	assert(CountReplayTicks(1e300, 640, 64) == 640);
}
