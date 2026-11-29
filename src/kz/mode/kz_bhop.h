#pragma once

#include "bhop_rules.h"

class KZPlayer;

namespace KZ::bhop
{
	bool Enabled();
	int DefaultTickrate();
	int PlayerTickrate(KZPlayer *player);
	void RegisterModes();
	void CleanupMenus();
	double SimulationTick(KZPlayer *player);
}
