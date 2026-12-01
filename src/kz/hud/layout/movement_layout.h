#pragma once

namespace KZ::hud
{
	enum class MovementLayout
	{
		Hud,
		Editor,
	};

	template<typename FileExists>
	const char *SelectMovementLayout(bool enabled, MovementLayout kind, FileExists fileExists)
	{
		if (!enabled)
		{
			return nullptr;
		}
		if (kind == MovementLayout::Hud)
		{
			constexpr const char *path = "panorama/layout/custom_game/gymstrike_movement/v1/hud.vxml_c";
			return fileExists(path) ? path : nullptr;
		}
		constexpr const char *path = "panorama/layout/custom_game/gymstrike_movement/v1/editor.vxml_c";
		constexpr const char *tabStyle = "panorama/styles/custom_game/gymstrike_movement/v1/cyber/quickmenu-tab.vcss_c";
		return fileExists(path) && fileExists(tabStyle) ? path : nullptr;
	}

	const char *MountedMovementLayout(MovementLayout kind);
} // namespace KZ::hud
