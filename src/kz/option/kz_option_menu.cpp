// Команда `!options`/`!o` и общий страж cs2menus-меню на старте забега.
//
// Старое построение !options на cs2menus (корень с подменю чекпоинты/видимость/звуки/
// сообщения/paint, таблицы пунктов и их apply-функции) удалено: команда переехала на
// panorama-реестр настроек ещё в задаче 10, а с ним построение стало недостижимым.
// Настройки худа и локальные ветки живут в реестре (kz/option/menu, kz/option/prefs).
// Меню !zones/!rpmenu/!prac/!goto/джампстатов/реплеев остаются на cs2menus.
//
// InitOptionsMenu()/её таймер-слушатель РАБОЧИЕ: слушатель гасит ЛЮБОЕ открытое
// cs2menus-меню на старте забега (!zones/!rpmenu/!prac/!goto/джампстаты/реплеи) —
// снимать его нельзя.
#include "kz/option/kz_option.h"
#include "kz/option/movement_menu_contract.h"
#include "cs2kz.h"
#include "kz/timer/kz_timer.h"
#include "kz/hud/kz_hud.h"
#include "kz/hud/native_hud.h"
#include "utils/utils.h"
#include "utils/simplecmds.h"

#include <vendor/mm-cs2menus/src/public/ics2menus.h>

#include "tier0/memdbgon.h"

// Меню-движок cs2menus (определён в cs2kz.cpp); может быть nullptr, если плагин не загружен.
extern ICS2Menus *g_pMenus;

// Старт забега закрывает любое открытое cs2menus-меню игрока: NavSelect на серверах —
// E (см. gameops core.cfg), и оставленное открытым незакрывающееся меню превращало
// каждый E (кнопки/двери карты) в тычок по пункту меню посреди рана.
static_global class KZTimerServiceEventListener_OptionsMenu : public KZTimerServiceEventListener
{
	virtual void OnTimerStartPost(KZPlayer *player, u32 courseGUID) override
	{
		if (g_pMenus == nullptr || !player)
		{
			return;
		}
		int slot = player->GetPlayerSlot().Get();
		if (slot >= 0 && slot <= MAXPLAYERS && g_pMenus->HasMenu(slot))
		{
			g_pMenus->CancelMenu(slot);
		}
	}
} s_optionsMenuTimerListener;

void KZ::option::InitOptionsMenu()
{
	KZTimerService::RegisterEventListener(&s_optionsMenuTimerListener);
}

namespace
{
	using namespace KZ::movementmenu;

	CConVar<bool> kz_unified_movement_menu("kz_unified_movement_menu", FCVAR_NONE,
		"Route the default options command to the shared movement menu", false);

	bool NativeMenuReady()
	{
		return !g_KZPlugin.unloading && interfaces::pEngine && g_pKZUtils && g_pKZPlayerManager
			&& utils::IsMapLoaded() && GameEntitySystem() && KZHUDService::IsMHUDAvailable();
	}

	bool UnifiedMenuAvailable()
	{
		return NativeMenuReady() && g_pFullFileSystem && g_pFullFileSystem->FileExists(SettingsLayout, "GAME");
	}

	KZPlayer *FindMovementMenuPlayer(int slot, std::uint64_t steamId)
	{
		if (slot < 0 || slot >= MAXPLAYERS || steamId == 0)
		{
			return nullptr;
		}
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(CPlayerSlot(slot));
		if (!player || !player->IsInGame() || player->GetSteamId64() != steamId || !player->GetController())
		{
			return nullptr;
		}
		return player;
	}

	bool ToggleNativeOptions(KZPlayer *player)
	{
		if (player->hudService->IsLayoutMenuOpen())
		{
			player->hudService->CloseLayoutMenu();
			return true;
		}
		player->hudService->OpenLayoutMenu();
		return player->hudService->IsLayoutMenuOpen();
	}

	bool TryRouteOptions(KZPlayer *player)
	{
		if (!KZ::option::UsesUnifiedMovementMenu() || !g_pCVar || !g_pCVar->FindConCommand(OptionsCommand).IsValidRef()
			|| !UnifiedMenuAvailable() || !player->optionService->IsLoaded())
		{
			return false;
		}
		const int slot = player->GetPlayerSlot().Get();
		const std::uint64_t steamId = player->GetSteamId64();
		if (!FindMovementMenuPlayer(slot, steamId))
		{
			return false;
		}
		const CEntityHandle handle = player->GetController()->GetRefEHandle();
		char cmd[96];
		if (!handle.IsValid() || !FormatOptionsCommand(cmd, slot, steamId, static_cast<std::uint32_t>(handle.ToInt())))
		{
			return false;
		}
		interfaces::pEngine->ServerCommand(cmd);
		return true;
	}
} // namespace

bool KZ::option::UsesUnifiedMovementMenu()
{
	return kz_unified_movement_menu.Get();
}

#if defined(_WIN32)
#define MOVEMENT_MENU_EXPORT __declspec(dllexport)
#else
#define MOVEMENT_MENU_EXPORT __attribute__((visibility("default")))
#endif

extern "C" MOVEMENT_MENU_EXPORT int cyb_movement_menu_available_v1()
{
	return UnifiedMenuAvailable();
}

extern "C" MOVEMENT_MENU_EXPORT int cyb_movement_preference_v1(int slot, std::uint64_t steamId, int key, int op, int *value)
{
	using namespace KZ::movementmenu;
	if (!AllowsOperation(key, op) || (op != Action && !value) || (op == Set && !ValidVolume(*value)) || !NativeMenuReady())
	{
		return 1;
	}
	KZPlayer *player = FindMovementMenuPlayer(slot, steamId);
	if (!player)
	{
		return 1;
	}
	if (key == LegacyOptions)
	{
		return ToggleNativeOptions(player) ? 0 : 1;
	}
	if (key == OpenEditor)
	{
		player->hudService->OpenHudEditor();
		return player->hudService->IsHudEditorOpen() ? 0 : 1;
	}
	KZOptionService *options = player->optionService;
	if (!options->IsLoaded())
	{
		return 1;
	}
	if (IsStockHudKey(key))
	{
		return KZ::nativehud::ReadOrToggleSetting(player, key - HideAll, op == Toggle, *value) ? 0 : 1;
	}
	if (key == RecordVolume)
	{
		if (op == Set)
		{
			options->SetPreferenceFloat("recordVolume", *value / 100.0);
		}
		*value = VolumePercent(options->GetPreferenceFloat("recordVolume", 1.0));
		return 0;
	}
	if (key == TimerStopSound)
	{
		if (op == Toggle)
		{
			player->timerService->ToggleTimerStopSound();
		}
		*value = options->GetPreferenceBool("timerStopSound", true);
		return 0;
	}
	const char *pref = key == CheckpointSound ? "checkpointSound" : "teleportSound";
	bool enabled = options->GetPreferenceBool(pref, true);
	if (op == Toggle)
	{
		enabled = !enabled;
		options->SetPreferenceBool(pref, enabled);
	}
	*value = enabled;
	return 0;
}

#undef MOVEMENT_MENU_EXPORT

SCMD(kz_options, SCFL_PLAYER | SCFL_PREFERENCE | SCFL_HELP)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	if (!player)
	{
		return true;
	}
	// «/options skins» — старый путь !ws и прямого бинда к встроенной вкладке.
	if (args && args->ArgC() >= 2 && !V_stricmp(args->Arg(1), "skins"))
	{
		player->hudService->OpenLayoutMenuSkins();
		return true;
	}
	if ((args && args->ArgC() >= 2) || !TryRouteOptions(player))
	{
		ToggleNativeOptions(player);
	}
	return true;
}

// Короткий алиас !o. Без SCFL_HELP: в чат-списке !help остаётся одна строка !options
// (алиас упомянут в её описании), иначе список дублируется.
SCMD_LINK(kz_o, kz_options);
