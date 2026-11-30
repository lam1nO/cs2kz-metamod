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
	bool GetSsjHud(KZPlayer *viewer, KZPlayer *source, char *text, std::size_t size);
	double SimulationTick(KZPlayer *player);
}
