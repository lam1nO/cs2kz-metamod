#include "kz/mode/bhop_prestrafe.h"
#include <cassert>
#include <cmath>

using KZ::bhop::GroundPrestrafe;

static float RunOnFlatGround(int rate, float accelerate, float friction, float angle)
{
	GroundPrestrafe pre;
	float speed = 0.0f;
	const float dt = 1.0f / rate;
	const float radians = angle * 0.01745329252f;
	for (int step = 0; step < 3 * rate; ++step)
	{
		pre.Update(step * dt, dt, speed > 0.0f ? angle : 0.0f, speed, true, true);
		speed = std::max(0.0f, speed - std::max(speed, 80.0f) * friction * dt);
		const float maxSpeed = 260.0f + pre.Gain();
		const float added = std::clamp(maxSpeed - speed * std::cos(radians), 0.0f, accelerate * maxSpeed * dt);
		speed = std::min(GroundPrestrafe::Cap, std::hypot(speed + added * std::cos(radians), added * std::sin(radians)));
	}
	return speed;
}

int main()
{
	for (int rate : {64, 100, 128})
	{
		const auto accelerate = rate == 100 ? 5.0f : 5.5f;
		const auto friction = rate == 100 ? 4.0f : 5.2f;
		assert(std::abs(RunOnFlatGround(rate, accelerate, friction, 0.0f) - 260.0f) < 0.001f);
		assert(RunOnFlatGround(rate, accelerate, friction, 15.5f) == 289.0f);
		assert(RunOnFlatGround(rate, accelerate, friction, -15.5f) == 289.0f);
	}
	GroundPrestrafe pre;
	for (int i = 0; i < 80; ++i)
		pre.Update(i * 0.01, 0.01f, 15.5f, 260.0f, true, true);
	assert(pre.Gain() == 29.0f);
	for (int i = 80; i < 82; ++i)
		pre.Update(i * 0.01, 0.01f, 0.0f, 700.0f, false, false);
	assert(pre.Gain() == 29.0f);
	for (int i = 82; i < 101; ++i)
		pre.Update(i * 0.01, 0.01f, 0.0f, 260.0f, true, true);
	assert(pre.Gain() < 5.0f);
	pre.Clear();
	assert(pre.Gain() == 0.0f);
}
