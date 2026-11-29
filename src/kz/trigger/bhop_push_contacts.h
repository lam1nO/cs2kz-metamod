// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from the GYMSTRIKE HNS port of RNGFix by rio/jason-e (9831d25e).
#pragma once

#include <array>
#include <cstdint>

namespace KZ::bhop
{
	struct PushContact
	{
		uint32_t handle = 0;
		uint64_t gapTick = 0;
		bool native = false;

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
			return true;
		}

		bool NativeStart(uint32_t handle)
		{
			auto *contact = this->Find(handle);
			if (!contact)
				contact = this->Add(handle);
			if (!contact)
				return true;
			const bool needsStart = !contact->gapTick;
			contact->native = true;
			return needsStart;
		}

		bool NativeTouch(uint32_t handle, uint64_t tick)
		{
			auto *contact = this->Find(handle);
			if (!contact)
				contact = this->Add(handle);
			if (!contact)
				return true;
			// Same-tick Touch can occur while the synthetic Start is still
			// running. It is neither a new impulse nor a native promotion.
			if (contact->gapTick && tick == contact->gapTick)
				return false;
			contact->native = true;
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
