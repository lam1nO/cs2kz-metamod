#pragma once

#include "bhop_rules.h"

#include <algorithm>
#include <cmath>
#include <deque>

namespace KZ::bhop
{
	// CKZ's directional prestrafe curve, scaled for BHop's 260 base.
	class GroundPrestrafe
	{
	public:
		static constexpr float Cap = 289.0f;
		static constexpr float BaseSpeed = GroundRules::RunSpeed;
		static constexpr float MaxGain = Cap - BaseSpeed;

		void Clear()
		{
			this->history.clear();
			this->left = this->right = this->bonusSpeed = 0.0f;
			this->lastSample = -1.0;
		}

		float Gain() const
		{
			return MaxGain * std::sqrt(std::max(this->left, this->right));
		}

		void Update(double time, float duration, float angle, float speed, bool grounded, bool outsideLandingGrace)
		{
			if (time <= this->lastSample)
			{
				return;
			}
			this->lastSample = time;
			while (!this->history.empty() && this->history.front().time + 0.02 < time)
			{
				this->history.pop_front();
			}
			if (!grounded)
			{
				auto &lower = this->left < this->right ? this->left : this->right;
				lower = std::min(lower + 2.0f * duration, std::max(this->left, this->right));
				return;
			}
			this->history.push_back({time, duration, angle});
			float sum = 0.0f, elapsed = 0.0f;
			for (const auto &sample : this->history)
			{
				sum += sample.angle * sample.duration;
				elapsed += sample.duration;
			}
			const float average = sum / elapsed;
			const float reward = 2.0f * duration * std::min(std::abs(average) / 15.5f, 1.0f);
			const float decay = outsideLandingGrace ? 6.0f * duration : 0.0f;
			const float previousRatio = speed > 0.0f ? this->bonusSpeed * BaseSpeed / (MaxGain * speed) : 0.0f;
			const float limit = previousRatio * previousRatio;
			this->left = std::clamp(std::min(this->left, limit) + (average > 2.0f ? reward : -decay), 0.0f, 1.0f);
			this->right = std::clamp(std::min(this->right, limit) + (average < -2.0f ? reward : -decay), 0.0f, 1.0f);
			this->bonusSpeed = this->Gain() * speed / BaseSpeed;
		}

	private:
		struct Sample { double time; float duration, angle; };
		std::deque<Sample> history;
		double lastSample = -1.0;
		float left = 0.0f, right = 0.0f, bonusSpeed = 0.0f;
	};
}
