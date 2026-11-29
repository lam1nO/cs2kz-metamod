#pragma once

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <utility>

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

		// The engine stores forced deadlines as float seconds. Compare an observed
		// segment with that same representation, including its rounding on long maps.
		static float Deadline(std::int64_t units)
		{
			return static_cast<float>(units / 3200.0);
		}

		static double ObservedTime(std::int64_t tick, double fraction)
		{
			return (tick + fraction) * WorldTickInterval;
		}

		std::int64_t Window(std::int64_t tick, double fraction) const
		{
			const auto time = ObservedTime(tick, fraction);
			auto window = static_cast<std::int64_t>(std::floor(time * 3200 / step));
			if (time + 1e-8 >= Deadline((window + 1) * step))
				return window + 1;
			if (time + 1e-8 < Deadline(window * step))
				return window - 1;
			return window;
		}

		bool IsBoundary(std::int64_t tick, double fraction) const
		{
			const auto time = ObservedTime(tick, fraction);
			const auto nearest = std::llround(time * 3200 / step);
			return std::abs(time - Deadline(nearest * step)) <= 1e-8;
		}

		int BoundariesInside(std::int64_t tick, double start, double end) const
		{
			const auto count = Window(tick, end) - Window(tick, start) - int(IsBoundary(tick, end));
			return count > 0 ? static_cast<int>(count) : 0;
		}
	};

	struct MovementSegment
	{
		std::int64_t tick {};
		float start {}, end {}, dt {};
		bool valid {};
	};

	enum class JumpCheck
	{
		Native,
		Suppress,
		FreshLanding,
	};

	class LandingJumpGate
	{
	public:
		void RecordLanding(const MovementSegment &segment, bool jumpHeld)
		{
			this->landingEnd = segment.valid && jumpHeld ? Grid::ObservedTime(segment.tick, segment.end) : -1.0;
		}

		void Clear() { this->landingEnd = -1.0; }

		JumpCheck Check(const Grid &grid, const MovementSegment &segment, bool onGround, bool jumpHeld)
		{
			if (!segment.valid)
			{
				return JumpCheck::Native;
			}
			const auto landing = std::exchange(this->landingEnd, -1.0);
			if (onGround && jumpHeld && std::abs(Grid::ObservedTime(segment.tick, segment.start) - landing) <= 1e-8)
			{
				return JumpCheck::FreshLanding;
			}
			return grid.IsBoundary(segment.tick, segment.start) ? JumpCheck::Native : JumpCheck::Suppress;
		}

	private:
		double landingEnd = -1.0;
	};

	constexpr double ElapsedSeconds(double startTick, double endTick)
	{
		return (endTick - startTick) * WorldTickInterval;
	}
}
