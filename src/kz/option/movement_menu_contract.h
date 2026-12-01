#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace KZ::movementmenu
{
	enum Key
	{
		HideAll = 1,
		HideCrosshair = 2,
		HideBottom = 3,
		HideFeed = 4,
		HideVoice = 5,
		CheckpointSound = 10,
		TeleportSound = 11,
		TimerStopSound = 12,
		RecordVolume = 13,
		LegacyOptions = 100,
		OpenEditor = 101,
	};

	enum Operation
	{
		Read = 0,
		Toggle = 1,
		Set = 2,
		Action = 3,
	};

	inline const char *const OptionsCommand = "cyb_movement_options";
	inline const char *const SettingsLayout = "panorama/layout/custom_game/gymstrike/menu_settings.vxml_c";

	inline bool IsStockHudKey(int key)
	{
		return key >= HideAll && key <= HideVoice;
	}

	inline bool AllowsOperation(int key, int op)
	{
		if (IsStockHudKey(key) || key == CheckpointSound || key == TeleportSound || key == TimerStopSound)
		{
			return op == Read || op == Toggle;
		}
		if (key == RecordVolume)
		{
			return op == Read || op == Set;
		}
		return (key == LegacyOptions || key == OpenEditor) && op == Action;
	}

	inline bool ValidVolume(int percent)
	{
		return percent >= 0 && percent <= 200;
	}

	inline int VolumePercent(double volume)
	{
		if (!std::isfinite(volume))
		{
			return 100;
		}
		if (volume <= 0.0)
		{
			return 0;
		}
		if (volume >= 2.0)
		{
			return 200;
		}
		return static_cast<int>(volume * 100.0 + 0.5);
	}

	inline bool FormatOptionsCommand(char (&cmd)[96], int slot, std::uint64_t steamId, std::uint32_t controllerHandle)
	{
		const int len = std::snprintf(cmd, sizeof(cmd), "%s %d %llu %u\n", OptionsCommand, slot,
			static_cast<unsigned long long>(steamId), static_cast<unsigned int>(controllerHandle));
		return len > 0 && static_cast<unsigned int>(len) < sizeof(cmd);
	}
} // namespace KZ::movementmenu
