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
	inline constexpr char SsjPreference[] = "bhopSsjOutput";
	int GetSsjOutput(KZPlayer *player);
	void SetSsjOutput(KZPlayer *player, int output);
	bool GetSsjHudPreview(KZPlayer *player, char *text, std::size_t size);
	bool GetSsjHud(KZPlayer *viewer, KZPlayer *source, char *text, std::size_t size);
	double SimulationTick(KZPlayer *player);
}
