#pragma once

class KZPlayer;
struct KZOptNode;

namespace KZ::nativehud
{
	inline constexpr char MenuTitle[] = "HUD CS2 - Page";
	inline constexpr char HideAllLabel[] = "HUD CS2 - Hide All";
	inline constexpr char HideCrosshairLabel[] = "HUD CS2 - Hide Crosshair";
	inline constexpr char HideStatusLabel[] = "HUD CS2 - Hide Status";
	inline constexpr char HideFeedLabel[] = "HUD CS2 - Hide Feed";
	inline constexpr char HideVoiceLabel[] = "HUD CS2 - Hide Voice";

	void RegisterMenu(KZOptNode *hud);
	bool ReadOrToggleSetting(KZPlayer *player, unsigned index, bool toggle, int &value);
} // namespace KZ::nativehud
