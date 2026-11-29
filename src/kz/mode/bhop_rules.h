#pragma once

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string_view>

namespace KZ::bhop
{
	inline constexpr char Mode100[] = "BHOP100";
	inline constexpr char Mode128[] = "BHOP128";
	inline constexpr std::int64_t UnitsPerWorldTick = 50;
	inline constexpr double WorldTickInterval = 1.0 / 64.0;

	constexpr int TickrateForMode(std::string_view name)
	{
		return name == Mode100 ? 100 : name == Mode128 ? 128 : 0;
	}

	constexpr int ParseTickrate(std::string_view text)
	{
		return text == "100" ? 100 : text == "128" ? 128 : 0;
	}

	constexpr const char *ModeForTickrate(int rate)
	{
		return rate == 100 ? Mode100 : Mode128;
	}

	struct Grid
	{
		explicit constexpr Grid(int rate) : step(3200 / rate) {}

		const std::int64_t step;

		constexpr std::int64_t NextAfter(std::int64_t units) const
		{
			return (units / step + 1) * step;
		}

		std::int64_t Window(std::int64_t tick, double fraction) const
		{
			return (tick * UnitsPerWorldTick + static_cast<std::int64_t>(std::floor(fraction * UnitsPerWorldTick + 0.005))) / step;
		}

		bool IsBoundary(std::int64_t tick, double fraction) const
		{
			const double units = fraction * UnitsPerWorldTick;
			const auto rounded = std::llround(units);
			return std::abs(rounded - units) <= 0.005 && (tick * UnitsPerWorldTick + rounded) % step == 0;
		}

		int BoundariesInside(std::int64_t tick, double start, double end) const
		{
			const auto base = tick * UnitsPerWorldTick;
			const auto first = Window(tick, start) + 1;
			const auto last = static_cast<std::int64_t>(std::ceil((base + end * UnitsPerWorldTick - 0.005) / step)) - 1;
			return last >= first ? static_cast<int>(last - first + 1) : 0;
		}
	};

	constexpr double ElapsedSeconds(double startTick, double endTick)
	{
		return (endTick - startTick) * WorldTickInterval;
	}
}
