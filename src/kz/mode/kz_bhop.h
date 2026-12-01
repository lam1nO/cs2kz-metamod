#pragma once

#include "bhop_rules.h"

#include <cstddef>

class KZPlayer;

namespace KZ::bhop
{
	bool Enabled();
	int DefaultTickrate();
	int PlayerTickrate(KZPlayer *player);
	void RegisterModes();
	void CleanupMenus();
	void SelectOptionsTickrate(KZPlayer *player, int rate);
	inline constexpr char SsjPreference[] = "bhopSsjOutput";
	bool SsjChatEnabled(KZPlayer *player);
	void SetSsjChatEnabled(KZPlayer *player, bool enabled);
	void NotifySsjStartZoneEnter(KZPlayer *player);
	void NotifySsjRunStart(KZPlayer *player);
	double SimulationTick(KZPlayer *player);
}
