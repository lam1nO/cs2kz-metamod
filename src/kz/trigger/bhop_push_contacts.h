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

	struct PushContact
	{
		uint32_t handle = 0;
		uint64_t gapTick = 0;
		uint64_t pulseTick = 0;
		bool native = false;

		bool IsWaiting() const { return this->gapTick && !this->pulseTick && !this->native; }

		bool IsCurrentGap(uint64_t tick) const { return tick >= this->gapTick && tick - this->gapTick <= 1; }

		bool NeedsEnd(uint64_t tick, bool overlaps) const
		{
			return this->pulseTick && !this->native && tick > this->gapTick && !overlaps;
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
			return true;
		}

		bool BeginSynthetic(uint32_t handle, uint64_t tick)
		{
			auto *contact = this->Find(handle);
			if (!contact || !contact->IsWaiting() || !contact->IsCurrentGap(tick))
			{
				return false;
			}
			contact->pulseTick = tick;
			return true;
		}

		bool NativeStart(uint32_t handle, bool overlaps)
		{
			auto *contact = this->Find(handle);
			if (contact && contact->pulseTick)
			{
				contact->native |= overlaps;
				return false;
			}
			this->AdoptNative(handle, contact);
			return true;
		}

		bool NativeTouch(uint32_t handle, uint64_t tick, bool overlaps)
		{
			auto *contact = this->Find(handle);
			if (contact && contact->pulseTick)
			{
				contact->native |= overlaps;
				return contact->pulseTick != tick && contact->native;
			}
			this->AdoptNative(handle, contact);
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
				if (contact.IsWaiting())
				{
					contact = {};
				}
			}
		}

	private:
		void AdoptNative(uint32_t handle, PushContact *contact)
		{
			if (!contact)
			{
				contact = this->Add(handle);
			}
			if (contact)
			{
				contact->native = true;
				contact->gapTick = 0;
			}
		}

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
