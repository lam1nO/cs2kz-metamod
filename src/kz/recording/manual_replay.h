#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <optional>

namespace KZ::recording
{
	inline std::size_t CountReplayTicks(double duration, std::size_t available, int tickRate)
	{
		if (!std::isfinite(duration) || duration <= 0)
		{
			return 0;
		}
		return static_cast<std::size_t>(std::min(duration * tickRate, static_cast<double>(available)));
	}

	inline std::optional<double> ParseManualReplayDuration(const char *text, int tickRate)
	{
		char *end = nullptr;
		const double duration = std::strtod(text, &end);
		if (end == text || *end || CountReplayTicks(duration, 1, tickRate) == 0)
		{
			return std::nullopt;
		}
		return duration;
	}
}
