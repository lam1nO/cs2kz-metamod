#include "../src/kz/option/movement_menu_contract.h"

#include <cassert>
#include <cstring>
#include <initializer_list>
#include <limits>

int main()
{
	using namespace KZ::movementmenu;
	for (int key : {HideAll, HideCrosshair, HideBottom, HideFeed, HideVoice, CheckpointSound, TeleportSound, TimerStopSound})
	{
		assert(AllowsOperation(key, Read));
		assert(AllowsOperation(key, Toggle));
		assert(!AllowsOperation(key, Set));
		assert(!AllowsOperation(key, Action));
	}
	assert(AllowsOperation(RecordVolume, Read));
	assert(AllowsOperation(RecordVolume, Set));
	assert(!AllowsOperation(RecordVolume, Toggle));
	assert(!AllowsOperation(RecordVolume, Action));
	for (int key : {LegacyOptions, OpenEditor})
	{
		assert(AllowsOperation(key, Action));
		assert(!AllowsOperation(key, Read));
		assert(!AllowsOperation(key, Toggle));
		assert(!AllowsOperation(key, Set));
	}
	for (int key : {-1, 0, 6, 9, 14, 99, 102, 12345})
	{
		for (int op = Read; op <= Action; ++op)
			assert(!AllowsOperation(key, op));
	}
	assert(!AllowsOperation(RecordVolume, -1));
	assert(!AllowsOperation(RecordVolume, 4));

	assert(!ValidVolume(-1));
	assert(ValidVolume(0));
	assert(ValidVolume(200));
	assert(!ValidVolume(201));
	assert(VolumePercent(1.0) == 100);
	assert(VolumePercent(0.876) == 88);
	assert(VolumePercent(-10.0) == 0);
	assert(VolumePercent(1e300) == 200);
	assert(VolumePercent(std::numeric_limits<double>::quiet_NaN()) == 100);

	char cmd[96];
	assert(FormatOptionsCommand(cmd, 63, 76561198991234567ULL, 4026531840U));
	assert(std::strcmp(cmd, "cyb_movement_options 63 76561198991234567 4026531840\n") == 0);
}
