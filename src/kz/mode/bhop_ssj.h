#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace KZ::bhop
{
	inline constexpr float AirWishspeedCap = 30.0f;
	inline constexpr double SsjMaxGroundTime = 0.10;

	constexpr bool SsjLinkedTakeoff(double landed, double takeoff)
	{
		const double elapsed = takeoff - landed;
		return landed >= 0.0 && elapsed >= -1e-6 && elapsed <= SsjMaxGroundTime;
	}

	struct SsjJump
	{
		int jump {}, speed {}, strafes {};
		float gain {}, sync {};
	};

	class SsjSeries
	{
	public:
		void Reset() { *this = {}; }
		const SsjJump &Last() const { return this->last; }

		void Coast(std::int64_t window)
		{
			if (this->last.jump && window > this->lastWindow && window > this->coastWindow)
			{
				this->FinishCoasting();
				this->coastWindow = window;
			}
		}

		void Sample(std::int64_t window, float wishspeed, float projection, float forward, float side)
		{
			if (!this->last.jump || window <= this->lastWindow)
			{
				return;
			}
			// A cut without AirAccelerate is provisional until the window closes.
			if (this->coastWindow < window)
				this->FinishCoasting();
			else if (this->coastWindow == window)
				this->coastWindow = -1;

			this->lastWindow = window;
			++this->samples;

			if (forward * this->lastForward < 0.0f || side * this->lastSide < 0.0f)
			{
				++this->strafes;
			}
			if (forward != 0.0f)
				this->lastForward = forward;
			if (side != 0.0f)
				this->lastSide = side;

			// SSJ scores the projection before AirAccelerate. The speed added
			// by slopes, pushes or teleports is not an air acceleration sample.
			const float capped = std::min(wishspeed, AirWishspeedCap);
			if (capped > 0.01f && projection < AirWishspeedCap)
			{
				++this->synced;
				this->gain += (capped - std::abs(projection)) / capped;
			}
		}

		const SsjJump &Takeoff(float speed, bool chained)
		{
			if (!chained)
			{
				this->Reset();
			}
			this->FinishCoasting();
			const float scale = this->samples ? 100.0f / this->samples : 0.0f;
			this->last = {this->last.jump + 1, static_cast<int>(speed), this->strafes, this->gain * scale, this->synced * scale};
			this->samples = this->synced = this->strafes = 0;
			this->gain = this->lastForward = this->lastSide = 0.0f;
			// Keep lastWindow so two jumps cannot both count the same air budget.
			return this->last;
		}

	private:
		void FinishCoasting()
		{
			if (this->coastWindow > this->lastWindow)
			{
				this->lastWindow = this->coastWindow;
				++this->samples;
			}
			this->coastWindow = -1;
		}

		SsjJump last;
		std::int64_t lastWindow = -1, coastWindow = -1;
		int samples {}, synced {}, strafes {};
		float gain {}, lastForward {}, lastSide {};
	};
}
