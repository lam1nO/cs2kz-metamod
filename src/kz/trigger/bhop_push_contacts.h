// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from the GYMSTRIKE HNS port of RNGFix by rio/jason-e (9831d25e).
#pragma once

#include <array>
#include <cstdint>

namespace KZ::bhop
{
	template <typename Velocity>
	bool ReconcileNativePushVelocity(const Velocity &moveBefore, const Velocity &moveAfter, const Velocity &pawnBefore,
		const Velocity &pawnAfter, bool otherAuthoritativeChange, Velocity &reconciled)
	{
		if (otherAuthoritativeChange || moveAfter != moveBefore || !(pawnAfter != pawnBefore))
		{
			return false;
		}
		// The pawn still has its pre-landing velocity. Transfer only the
		// delta written by the native callback, including any vertical push.
		const Velocity velocity = moveAfter + (pawnAfter - pawnBefore);
		if (!velocity.IsValid())
		{
			return false;
		}
		reconciled = velocity;
		return true;
	}

	inline bool HasNativePushProjection(float speed, float projected)
	{
		// Air input can supply up to 30 units in a target window. A partial
		// movement change along the push axis does not establish native carry.
		return projected > 30.0f && projected >= speed * 0.75f;
	}

	struct PushContact
	{
		uint32_t handle = 0;
		uint64_t gapTick = 0;
		bool native = false;
		bool missedPushPending = false;
		std::array<float, 2> landingVelocity {};
		uint64_t pulseTick = 0;

		bool ConsumeMissedPush(bool waitingForOverlap, bool authoritativeEffect)
		{
			if (authoritativeEffect)
			{
				this->missedPushPending = false;
			}
			if (!this->missedPushPending || waitingForOverlap)
			{
				return false;
			}
			this->missedPushPending = false;
			return true;
		}

		bool NeedsEnd(uint64_t tick, bool overlaps) const
		{
			return this->gapTick && !this->native && tick > this->gapTick && !overlaps;
		}
	};

	struct PushContacts
	{
		std::array<PushContact, 128> entries {};

		PushContact *Find(uint32_t handle)
		{
			for (auto &contact : this->entries)
			{
				if (handle && contact.handle == handle)
				{
					return &contact;
				}
			}
			return nullptr;
		}

		bool BeginGap(uint32_t handle, uint64_t tick)
		{
			if (!tick || this->Find(handle))
				return false;
			auto *contact = this->Add(handle);
			if (!contact)
				return false;
			contact->gapTick = tick;
			contact->missedPushPending = true;
			return true;
		}

		bool NativeStart(uint32_t handle, bool overlaps = true)
		{
			auto *contact = this->Find(handle);
			if (!contact)
				contact = this->Add(handle);
			if (!contact)
				return true;
			const bool needsStart = !contact->gapTick;
			contact->native |= !contact->gapTick || overlaps;
			if (overlaps)
			{
				contact->missedPushPending = false;
			}
			return needsStart;
		}

		bool NativeTouch(uint32_t handle, uint64_t tick, bool overlaps = false)
		{
			auto *contact = this->Find(handle);
			if (!contact)
				contact = this->Add(handle);
			if (!contact)
				return true;
			if ((contact->pulseTick && contact->pulseTick == tick) || (contact->gapTick && !contact->native && !overlaps))
			{
				return false;
			}
			contact->native = true;
			if (overlaps)
			{
				contact->missedPushPending = false;
			}
			return true;
		}

		bool NativeEnd(uint32_t handle)
		{
			this->Erase(handle);
			return true;
		}

		void Erase(uint32_t handle)
		{
			if (auto *contact = this->Find(handle))
				*contact = {};
		}

		void Clear() { this->entries = {}; }

		void CancelMissedPushes()
		{
			for (auto &contact : this->entries)
			{
				contact.missedPushPending = false;
			}
		}

	private:
		PushContact *Add(uint32_t handle)
		{
			if (!handle || handle == UINT32_MAX)
				return nullptr;
			for (auto &contact : this->entries)
			{
				if (!contact.handle)
				{
					contact = {handle};
					return &contact;
				}
			}
			return nullptr;
		}
	};
}
