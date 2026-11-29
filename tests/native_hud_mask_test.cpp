#include "kz/hud/native_hud_mask.h"

#include <cassert>

int main()
{
	using KZ::nativehud::AppliedMask;

	AppliedMask applied;
	assert(applied.Update(0x1000, 0x09) == 0x1009);
	assert(applied.Update(0x1009, 0x01) == 0x1001);
	assert(applied.Update(0x1001, 0) == 0x1000);

	// A pre-existing bit belongs to the engine, even when the player also hides it.
	assert(applied.Update(0x08, 0x09) == 0x09);
	assert(applied.Update(0x09, 0) == 0x08);

	// Reapply after the engine resets the pawn's mask.
	assert(applied.Update(0, 0x09) == 0x09);
	assert(applied.Update(0, 0x09) == 0x09);
	assert(applied.Update(0x09, 0) == 0);
}
