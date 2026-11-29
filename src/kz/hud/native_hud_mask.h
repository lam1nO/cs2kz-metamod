#pragma once

#include <cstdint>

namespace KZ::nativehud
{
	// Remove only bits we set ourselves. An already-hidden panel can be owned by the game.
	class AppliedMask
	{
		uint32_t owned {};

	public:
		uint32_t Update(uint32_t current, uint32_t wanted)
		{
			const uint32_t next = (current & ~(owned & ~wanted)) | wanted;
			owned = wanted & (owned | ~current);
			return next;
		}
	};
} // namespace KZ::nativehud
