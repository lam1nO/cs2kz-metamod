#include "kz/hud/native_hud.h"
#include "kz/hud/kz_hud.h"
#include "kz/option/kz_option.h"
#include "kz/option/menu/model.h"
#include "sdk/entity/cbaseplayerpawn.h"
#include "utils/simplecmds.h"

#include "tier0/memdbgon.h"

namespace
{
	struct HudSetting
	{
		const char *label;
		const char *hint;
		const char *preference;
		const char *command;
		uint32 mask;
		scmd::Callback_t *callback;
	};

	void ToggleSetting(KZPlayer *player, i64 index);

	template<i64 Index>
	bool ToggleCommand(CCSPlayerController *controller, const CCommand *)
	{
		if (KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller))
		{
			ToggleSetting(player, Index);
		}
		return true;
	}

	using namespace KZ::nativehud;

	// These are the engine's HIDEHUD_* flags. ALL is its own flag so switching it off
	// restores the player's individual choices without writing their preferences again.
	constexpr HudSetting settings[] = {
		{HideAllLabel, "HUD CS2 - Bind All", "nativeHudHideAll", "kz_hall", 1u << 2, &ToggleCommand<0>},
		{HideCrosshairLabel, "HUD CS2 - Bind Crosshair", "nativeHudHideCrosshair", "kz_hcross", 1u << 8, &ToggleCommand<1>},
		{HideStatusLabel, "HUD CS2 - Bind Status", "nativeHudHideStatus", "kz_hhp", (1u << 0) | (1u << 3), &ToggleCommand<2>},
		{HideFeedLabel, "HUD CS2 - Bind Feed", "nativeHudHideFeed", "kz_hfeed", 1u << 6, &ToggleCommand<3>},
		{HideVoiceLabel, "HUD CS2 - Bind Voice", "nativeHudHideVoice", "kz_hvoice", 1u << 7, &ToggleCommand<4>},
	};

	i64 IsHidden(KZPlayer *player, i64 index)
	{
		return player->optionService->GetPreferenceBool(settings[index].preference);
	}

	void ToggleSetting(KZPlayer *player, i64 index)
	{
		player->optionService->SetPreferenceBool(settings[index].preference, !IsHidden(player, index));
		player->hudService->RefreshNativeHud();
	}

	void ApplyMask(CBasePlayerPawn *pawn, AppliedMask &applied, uint32 wanted)
	{
		static const SchemaKey field = schema::GetOffset("CBasePlayerPawn", hash_32_fnv1a_const("CBasePlayerPawn"),
													   "m_iHideHUD", hash_32_fnv1a_const("m_iHideHUD"));
		if (!field.offset || !field.networked)
		{
			return;
		}
		const uint32 current = pawn->m_iHideHUD();
		const uint32 next = applied.Update(current, wanted);
		if (next != current)
		{
			pawn->m_iHideHUD(next);
		}
	}
} // namespace

void KZ::nativehud::RegisterMenu(KZOptNode *hud)
{
	KZOptNode *page = KZ::menu::AddSub(hud, MenuTitle);
	for (i64 index = 0; index < static_cast<i64>(KZ_ARRAYSIZE(settings)); ++index)
	{
		const auto &setting = settings[index];
		// Personal CS2 visibility is outside the transferable KZ layout.
		KZ::menu::AddActionToggle(page, setting.label, &IsHidden, &ToggleSetting, index);
		KZ::menu::SetItemSubtext(page, setting.hint);
		scmd::RegisterCmd(setting.command, setting.callback, setting.label, SCFL_HUD | SCFL_PREFERENCE);
	}
}

bool KZ::nativehud::ReadOrToggleSetting(KZPlayer *player, unsigned index, bool toggle, int &value)
{
	if (index >= KZ_ARRAYSIZE(settings))
	{
		return false;
	}
	if (toggle)
	{
		ToggleSetting(player, index);
	}
	value = IsHidden(player, index) != 0;
	return true;
}

void KZHUDService::RefreshNativeHud()
{
	this->nativeHudMask = 0;
	for (const auto &setting : settings)
	{
		if (this->player->optionService->GetPreferenceBool(setting.preference))
		{
			this->nativeHudMask |= setting.mask;
		}
	}
	this->UpdateNativeHud();
	this->UpdateHallCrosshair();
	if (this->menuOpen)
	{
		this->RenderMenu();
	}
}

void KZHUDService::UpdateNativeHud()
{
	if ((!this->nativeHudMask && !this->nativeHudPawn.IsValid()) || !GameEntitySystem() || this->player->IsFakeClient())
	{
		return;
	}
	CBasePlayerPawn *pawn = this->player->GetCurrentPawn();
	if (!pawn || !this->nativeHudMask || !this->nativeHudPawn.IsValid() || this->nativeHudPawn.Get() != pawn)
	{
		this->ClearNativeHud();
	}
	if (pawn && this->nativeHudMask)
	{
		this->nativeHudPawn = pawn;
		ApplyMask(pawn, this->nativeHudApplied, this->nativeHudMask);
	}
}

void KZHUDService::ClearNativeHud()
{
	if (GameEntitySystem() && this->nativeHudPawn.IsValid())
	{
		if (CBasePlayerPawn *pawn = this->nativeHudPawn.Get())
		{
			ApplyMask(pawn, this->nativeHudApplied, 0);
		}
	}
	this->nativeHudPawn = CHandle<CBasePlayerPawn>();
	this->nativeHudApplied = {};
}

void KZHUDService::ClearAllNativeHuds()
{
	for (i32 slot = 0; slot < MAXPLAYERS; ++slot)
	{
		if (KZPlayer *player = g_pKZPlayerManager->ToPlayer(CPlayerSlot(slot)))
		{
			player->hudService->ClearNativeHud();
		}
	}
}
