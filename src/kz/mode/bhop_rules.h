#pragma once

#include <algorithm>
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

	struct TickrateConfirmation
	{
		static constexpr double Timeout = 10.0;
		int rate {};
		double runStart {}, expires {};
		std::int64_t armedTick = -1;

		bool Pending(int requested, double start, double now) const
		{
			return requested != 0 && this->rate == requested && this->runStart == start && now < this->expires;
		}

		bool Select(int requested, double start, double now, std::int64_t tick)
		{
			if (this->Pending(requested, start, now))
			{
				return tick > this->armedTick;
			}
			*this = {requested, start, now + Timeout, tick};
			return false;
		}

		void Clear() { *this = {}; }
	};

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

	struct GroundRules
	{
		float accelerate, friction, stopSpeed;
		bool useWeaponAcceleration;
		static constexpr float RunSpeed = 260.0f;
	};

	constexpr GroundRules GroundRulesForTickrate(int rate)
	{
		return rate == 100 ? GroundRules {5.0f, 4.0f, 75.0f, false} : GroundRules {5.5f, 5.2f, 80.0f, true};
	}

	struct AirYawCommand
	{
		int number = -1;
		std::int64_t tick = -1;
		float yaw {}, forward {}, side {};
		bool transition {};
	};

	class AirYawSamples
	{
	public:
		void Observe(const AirYawCommand &sample)
		{
			const AirYawCommand last = std::exchange(this->current, sample);
			const auto previousDelta = std::exchange(this->delta, 0.0f);
			this->smooth = false;
			if (last.tick < 0 || sample.tick != last.tick + 1 || std::int64_t(sample.number) != std::int64_t(last.number) + 1
				|| sample.transition || !std::isfinite(sample.yaw) || !std::isfinite(last.yaw)
				|| sample.forward != last.forward || sample.side != last.side)
			{
				return;
			}

			this->delta = std::remainder(sample.yaw - last.yaw, 360.0f);
			// Require two consecutive comparable turns before estimating a missing yaw.
			// Stop on reversals and sharp changes of angular speed.
			const float magnitude = std::abs(this->delta);
			const float previousMagnitude = std::abs(previousDelta);
			this->smooth = this->delta * previousDelta > 0.0f && magnitude <= 45.0f && previousMagnitude <= 45.0f
				&& magnitude >= 0.5f * previousMagnitude && previousMagnitude >= 0.5f * magnitude;
		}

		void Clear() { *this = {}; }

		float Correction(const Grid &grid, std::int64_t window, std::int64_t tick, float engineYaw) const
		{
			if (!this->smooth || tick != this->current.tick || !std::isfinite(engineYaw)
				|| std::abs(std::remainder(engineYaw - this->current.yaw, 360.0f)) > 0.01f)
			{
				return 0.0f;
			}

			// CSS samples the 100 Hz opening boundaries, which drift through
			// successive world ticks. GO samples the two half-tick endpoints.
			const auto sampleWindow = grid.step * 2 == UnitsPerWorldTick ? window + 1 : window;
			const auto units = sampleWindow * grid.step - tick * UnitsPerWorldTick;
			const auto fraction = std::clamp(units, std::int64_t {0}, UnitsPerWorldTick) / static_cast<float>(UnitsPerWorldTick);
			return (fraction - 1.0f) * this->delta;
		}

	private:
		AirYawCommand current;
		float delta {};
		bool smooth {};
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
