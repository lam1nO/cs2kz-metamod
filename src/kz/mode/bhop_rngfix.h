// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from the GYMSTRIKE HNS port of RNGFix by rio/jason-e.
// https://github.com/jason-e/rngfix/tree/9831d25e9f6747566a6adc72d75ae3fc671a656c
#pragma once

#include <cmath>
#include <cstdint>

namespace KZ::bhop
{
	template<class V>
	bool RngFinite3(const V &v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	inline bool RngDt(float dt)
	{
		return std::isfinite(dt) && dt > 0.0f && dt <= 0.1f;
	}

	template<class V>
	double RngSpeedSquared(const V &v)
	{
		return double(v.x) * v.x + double(v.y) * v.y;
	}

	template<class V>
	bool RngWalkableNormal(const V &n)
	{
		const double length = RngSpeedSquared(n) + double(n.z) * n.z;
		return RngFinite3(n) && n.z >= 0.7f && n.z <= 1.0f && std::abs(length - 1.0) < 0.01;
	}

	template<class V>
	V RngClip(const V &v, const V &n)
	{
		const float projection = v.x * n.x + v.y * n.y + v.z * n.z;
		return V {v.x - projection * n.x, v.y - projection * n.y, v.z - projection * n.z};
	}

	template<class V>
	bool RngRewind(const V &collision, const V &world, float dt, V &out)
	{
		if (!RngFinite3(collision) || !RngFinite3(world) || !RngDt(dt))
		{
			return false;
		}
		const V value {collision.x - world.x * dt, collision.y - world.y * dt, collision.z - world.z * dt + 0.1f};
		if (!RngFinite3(value))
		{
			return false;
		}
		out = value;
		return true;
	}

	template<class V>
	bool RngUphillRewind(const V &world, const V &collision, const V &normal, float dt, V &out)
	{
		if (!RngFinite3(world) || !RngWalkableNormal(normal) || normal.z == 1.0f || world.z > 140.0f
			|| world.x * normal.x + world.y * normal.y >= 0.0f || RngSpeedSquared(RngClip(world, normal)) > RngSpeedSquared(world))
		{
			return false;
		}
		return RngRewind(collision, world, dt, out);
	}

	template<class V>
	bool RngEdgeEndpoint(const V &collision, const V &world, const V &normal, float dt, float fraction, V &out)
	{
		if (!RngFinite3(collision) || !RngFinite3(world) || !RngWalkableNormal(normal) || !RngDt(dt)
			|| !std::isfinite(fraction) || fraction < 0.0f || fraction > 1.0f || world.z > 140.0f)
		{
			return false;
		}
		const V clipped = normal.z == 1.0f ? V {world.x, world.y, 0.0f} : RngClip(world, normal);
		if (clipped.z > 140.0f)
		{
			return false;
		}
		const float remaining = dt * (1.0f - fraction);
		const V value {collision.x + clipped.x * remaining, collision.y + clipped.y * remaining, collision.z + clipped.z * remaining};
		if (!RngFinite3(value))
		{
			return false;
		}
		out = value;
		return true;
	}

	template<class V>
	bool RngDownhillVelocity(const V &localBefore, const V &baseBefore, const V &currentLocal, const V &currentBase,
		const V &normal, bool collided, bool parented, V &outLocal)
	{
		if (collided || parented || !RngFinite3(localBefore) || !RngFinite3(baseBefore) || !RngFinite3(currentLocal)
			|| !RngFinite3(currentBase) || !RngWalkableNormal(normal) || normal.z >= 1.0f || localBefore.z > 0.0f
			|| baseBefore.z != 0.0f || currentBase.z != 0.0f || baseBefore.x != currentBase.x || baseBefore.y != currentBase.y)
		{
			return false;
		}
		const double norm = RngSpeedSquared(normal) + double(normal.z) * normal.z;
		if (std::abs(norm - 1.0) > 0.001)
		{
			return false;
		}
		const double x = double(localBefore.x) + baseBefore.x, y = double(localBefore.y) + baseBefore.y;
		const double intoPlane = x * normal.x + y * normal.y + double(localBefore.z) * normal.z;
		if (!std::isfinite(intoPlane) || intoPlane >= 0.0)
		{
			return false;
		}
		V result = currentLocal;
		result.x = x - normal.x * intoPlane - baseBefore.x;
		result.y = y - normal.y * intoPlane - baseBefore.y;
		const double resultX = double(result.x) + baseBefore.x, resultY = double(result.y) + baseBefore.y;
		const double currentX = double(currentLocal.x) + currentBase.x, currentY = double(currentLocal.y) + currentBase.y;
		const double resultSpeed = resultX * resultX + resultY * resultY;
		// Compare the representable result so a repeated sample cannot apply the same gain twice.
		if (!RngFinite3(result) || resultSpeed <= x * x + y * y || resultSpeed <= currentX * currentX + currentY * currentY)
		{
			return false;
		}
		outLocal = result;
		return true;
	}

	struct RngTeleportHistory
	{
		uint64_t previous = 0;

		bool Register(uint64_t tick)
		{
			const bool consecutive = this->previous && tick >= this->previous && tick - this->previous <= 1;
			this->previous = tick;
			return consecutive;
		}
	};

	template<class V>
	struct RngTelehopCandidate
	{
		bool valid = false, observed = false;
		unsigned pawn = 0;
		uint64_t process = 0;
		float dt = 0.0f, gravity = 0.0f;
		V world, base, destination, expectedVelocity, expectedBase;

		void Clear()
		{
			this->valid = this->observed = false;
		}

		bool Begin(unsigned owner, uint64_t command, const V &incoming, const V &carry, float g, float frameTime,
			bool collision, bool landed, bool sequential)
		{
			this->Clear();
			if (!owner || owner == UINT32_MAX || !command || (!collision && !landed) || sequential || !RngFinite3(incoming)
				|| !RngFinite3(carry) || carry.z != 0.0f || !RngDt(frameTime) || !std::isfinite(g) || g < 0.0f)
			{
				return false;
			}
			this->pawn = owner;
			this->process = command;
			this->world = incoming;
			this->base = carry;
			this->gravity = g;
			this->dt = frameTime;
			return this->valid = true;
		}

		void Observe(const V &position, const V &velocity, const V &carry)
		{
			if (!this->valid || !RngFinite3(position) || !RngFinite3(velocity) || !RngFinite3(carry) || carry.z != 0.0f)
			{
				this->Clear();
				return;
			}
			this->destination = position;
			this->expectedVelocity = velocity;
			this->expectedBase = carry;
			this->observed = true;
		}

		bool Restore(unsigned owner, uint64_t command, const V &position, const V &velocity, const V &carry, V &out)
		{
			const bool ready = this->valid && this->observed;
			this->Clear();
			if (!ready || owner != this->pawn || command != this->process || !RngFinite3(position) || !RngFinite3(velocity)
				|| !RngFinite3(carry) || position.x != this->destination.x || position.y != this->destination.y
				|| position.z != this->destination.z || velocity.x != this->expectedVelocity.x || velocity.y != this->expectedVelocity.y
				|| carry.x != this->expectedBase.x || carry.y != this->expectedBase.y || carry.z != this->expectedBase.z)
			{
				return false;
			}
			const float drop = this->gravity * 0.5f * this->dt;
			const float deltaZ = this->expectedVelocity.z - velocity.z;
			if (std::abs(deltaZ) > 0.001f && std::abs(deltaZ - drop) > 0.001f)
			{
				return false;
			}
			const V value {this->world.x - this->base.x, this->world.y - this->base.y, this->world.z - drop};
			if (!RngFinite3(value))
			{
				return false;
			}
			out = value;
			return true;
		}
	};
}
