#include "kz_mode.h"
#include "kz/hud/layout/gsmenu.h"
#include "kz/style/kz_style.h"
#include "kz_mode_vnl.h"
#include "kz_bhop.h"

#include "filesystem.h"

#include "utils/utils.h"
#include "interfaces/interfaces.h"

#include "../timer/kz_timer.h"
#include "../language/kz_language.h"
#include "../db/kz_db.h"
#include "../option/kz_option.h"
#include "../telemetry/kz_telemetry.h"
#include "../profile/kz_profile.h"

#include "utils/simplecmds.h"
#include "utils/plat.h"

static_function SCMD_CALLBACK(Command_KzModeShort);

static_global KZModeManager modeManager;
KZModeManager *g_pKZModeManager = &modeManager;

// Older servers can load Times without filtering StyleIDFlags. A storage-only
// ID keeps NOPRE records out of their Classic PB/WR caches.
static constexpr char nopreRecordModeName[] = "CKZ NOPRE Records";
static constexpr char nopreRecordModeShortName[] = "CKZ_NOPRE";
static i32 nopreRecordModeID = -1;

CUtlVector<KZModeManager::ModePluginInfo> modeInfos;

static_global class KZDatabaseServiceEventListener_Modes : public KZDatabaseServiceEventListener
{
public:
	virtual void OnDatabaseSetup() override;
} databaseEventListener;

static_global class KZOptionServiceEventListener_Modes : public KZOptionServiceEventListener
{
	virtual void OnPlayerPreferencesLoaded(KZPlayer *player) override;
} optionEventListener;

bool KZ::mode::CheckModeCvars()
{
	for (u32 i = 0; i < MODECVAR_COUNT; i++)
	{
		if (!modeCvarRefs[i]->IsValidRef())
		{
			KZ_LOG_WARN(LogChannel::Mode, "Failed to find %s reference!\n", KZ::mode::modeCvarNames[i]);
			return false;
		}
		if (!modeCvarRefs[i]->IsConVarDataAvailable())
		{
			KZ_LOG_WARN(LogChannel::Mode, "Failed to find %s cvarData!\n", KZ::mode::modeCvarNames[i]);
		}
	}
	return true;
}

void KZ::mode::InitModeManager()
{
	static_persist bool initialized = false;
	if (initialized)
	{
		return;
	}
	ModeServiceFactory vnlFactory = [](KZPlayer *player) -> KZModeService * { return new KZVanillaModeService(player); };
	modeManager.RegisterMode(g_PLID, "VNL", "Vanilla", vnlFactory);
	KZ::bhop::RegisterModes();
	KZDatabaseService::RegisterEventListener(&databaseEventListener);
	KZOptionService::RegisterEventListener(&optionEventListener);
	initialized = true;
}

void KZ::mode::LoadModePlugins()
{
	char buffer[1024];
	g_SMAPI->PathFormat(buffer, sizeof(buffer), "addons/cs2kz/modes/*%s", MODULE_EXT);
	FileFindHandle_t findHandle = {};
	const char *output = g_pFullFileSystem->FindFirstEx(buffer, "GAME", &findHandle);
	if (output)
	{
		int ret;
		ISmmPluginManager *pluginManager = (ISmmPluginManager *)g_SMAPI->MetaFactory(MMIFACE_PLMANAGER, &ret, 0);
		if (ret == META_IFACE_FAILED)
		{
			return;
		}
		char error[256];
		char fullPath[1024];
		do
		{
			g_SMAPI->PathFormat(fullPath, sizeof(fullPath), "%s/addons/cs2kz/modes/%s", g_SMAPI->GetBaseDir(), output);
			bool already = false;
			pluginManager->Load(fullPath, g_PLID, already, error, sizeof(error));
			output = g_pFullFileSystem->FindNext(findHandle);
		} while (output);

		g_pFullFileSystem->FindClose(findHandle);
	}
}

void KZ::mode::UpdateModeDatabaseID(CUtlString name, i32 id, CUtlString shortName)
{
	if (name.IsEqual_FastCaseInsensitive(nopreRecordModeName))
	{
		nopreRecordModeID = id;
		return;
	}
	// Check if the mode already exists in the list, if yes, we update it.
	FOR_EACH_VEC(modeInfos, i)
	{
		if (!V_stricmp(modeInfos[i].longModeName, name))
		{
			modeInfos[i].databaseID = id;
			if (!shortName.IsEmpty())
			{
				modeInfos[i].shortModeName = shortName;
			}
			return;
		}
	}
	// If the code reaches here, that means the mode is not in the list yet.
	modeInfos.AddToTail({-1, name.Get(), shortName.Get()});
}

void KZ::mode::InitModeService(KZPlayer *player)
{
	delete player->modeService;
	player->modeService = new KZVanillaModeService(player);
}

void KZ::mode::DisableReplicatedModeCvars()
{
	for (u32 i = 0; i < MODECVAR_COUNT; i++)
	{
		assert(modeCvarRefs[i]->IsValidRef() && modeCvarRefs[i]->IsConVarDataAvailable());
		modeCvarRefs[i]->GetConVarData()->RemoveFlags(FCVAR_REPLICATED);
	}
}

void KZ::mode::EnableReplicatedModeCvars()
{
	for (u32 i = 0; i < MODECVAR_COUNT; i++)
	{
		assert(modeCvarRefs[i]->IsValidRef() && modeCvarRefs[i]->IsConVarDataAvailable());
		modeCvarRefs[i]->GetConVarData()->AddFlags(FCVAR_REPLICATED);
	}
}

void KZ::mode::ApplyModeSettings(KZPlayer *player)
{
	for (u32 i = 0; i < MODECVAR_COUNT; i++)
	{
		auto &value = player->modeService->GetModeConVarValues()[i];
		auto original = modeCvarRefs[i]->GetConVarData()->Value(-1);
		auto traits = modeCvarRefs[i]->TypeTraits();
		traits->Copy(original, value);
	}
	player->enableWaterFix = player->modeService->EnableWaterFix();
}

bool KZModeManager::RegisterMode(PluginId id, const char *shortModeName, const char *longModeName, ModeServiceFactory factory)
{
	// clang-format off
	if (!shortModeName || V_strlen(shortModeName) == 0 || V_strlen(shortModeName) > 64
	 || !longModeName || V_strlen(longModeName) == 0 || V_strlen(longModeName) > 64)
	// clang-format on
	{
		return false;
	}
	// Update the info list if already exists
	ModePluginInfo *info = nullptr;
	FOR_EACH_VEC(modeInfos, i)
	{
		if (!V_stricmp(modeInfos[i].shortModeName, shortModeName) || !V_stricmp(modeInfos[i].longModeName, longModeName))
		{
			if (modeInfos[i].id > 0)
			{
				return false;
			}
			info = &modeInfos[i];
			break;
		}
	}

	char shortModeCmd[64];
	char shortModeDescription[64];
	V_snprintf(shortModeCmd, 64, "kz_%s", shortModeName);
	V_snprintf(shortModeDescription, 64, "Command Description - kz_%s", shortModeName);
	// SCFL_HELP — короткая команда режима (!vnl / !ckz / !kzt) видна в чат-версии !help.
	bool shortCmdRegistered =
		scmd::RegisterCmd(V_strlower(shortModeCmd), Command_KzModeShort, shortModeDescription, SCFL_MODESTYLE | SCFL_HELP);

	// Add to the list otherwise, and update the database for ID.
	if (!info)
	{
		info = modeInfos.AddToTailGetPtr();
		// If there is already information about this mode while the ID is -1, that means it has to come from the database, so no need to update it.
		KZDatabaseService::InsertAndUpdateModeIDs(longModeName, shortModeName);
	}
	*info = {id, shortModeName, longModeName, factory, shortCmdRegistered};
	if (id)
	{
		ISmmPluginManager *pluginManager = (ISmmPluginManager *)g_SMAPI->MetaFactory(MMIFACE_PLMANAGER, nullptr, nullptr);
		const char *path;
		pluginManager->Query(id, &path, nullptr, nullptr);
		g_pKZUtils->GetFileMD5(path, info->md5, sizeof(info->md5));
	}
	return true;
}

void KZModeManager::UnregisterMode(PluginId id)
{
	// Cannot unregister VNL.
	if (id = g_PLID)
	{
		return;
	}

	FOR_EACH_VEC(modeInfos, i)
	{
		if (id == modeInfos[i].id)
		{
			for (u32 i = 0; i < MAXPLAYERS + 1; i++)
			{
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(i);
				if (!player->IsInGame())
				{
					continue;
				}
				if (!V_strcmp(player->modeService->GetModeName(), modeInfos[i].longModeName)
					|| !V_strcmp(player->modeService->GetModeShortName(), modeInfos[i].shortModeName))
				{
					this->SwitchToMode(player, "VNL");
				}
			}

			char shortModeCmd[64];
			V_snprintf(shortModeCmd, 64, "kz_%s", modeInfos[i].shortModeName.Get());
			scmd::UnregisterCmd(shortModeCmd);

			modeInfos[i].id = -1;
			modeInfos[i].md5[0] = 0;
			modeInfos[i].factory = nullptr;
			modeInfos[i].shortCmdRegistered = false;

			break;
		}
	}
}

bool KZModeManager::SwitchToMode(KZPlayer *player, const char *modeName, bool silent, bool force, bool updatePreference)
{
	if (KZ::bhop::Enabled() && !player->IsFakeClient())
	{
		const bool bhopMode = modeName && KZ::bhop::TickrateForMode(modeName) != 0;
		if (!bhopMode || updatePreference)
		{
			if (!silent)
			{
				player->languageService->PrintChat(true, false, "BHOP - Tickrate Usage");
			}
			return false;
		}
	}
	// Don't change mode if it doesn't exist. Instead, print a list of modes to the client.
	if (!modeName || !V_stricmp("", modeName))
	{
		player->languageService->PrintChat(true, false, "Mode Command Usage");
		player->languageService->PrintConsole(false, false, "Possible & Current Modes", player->modeService->GetModeName());
		FOR_EACH_VEC(modeInfos, i)
		{
			if (modeInfos[i].id < 0)
			{
				continue;
			}
			// clang-format off
			player->PrintConsole(false, false,
				"%s (kz_mode %s / kz_mode %s)",
				modeInfos[i].longModeName.Get(),
				modeInfos[i].longModeName.Get(),
				modeInfos[i].shortModeName.Get()
			);
			// clang-format on
		}
		return false;
	}

	// If it's the same style, do nothing, unless it's forced.
	if (!force && (V_stricmp(player->modeService->GetModeName(), modeName) == 0 || V_stricmp(player->modeService->GetModeShortName(), modeName) == 0))
	{
		return false;
	}

	ModeServiceFactory factory = nullptr;

	FOR_EACH_VEC(modeInfos, i)
	{
		if (V_stricmp(modeInfos[i].shortModeName, modeName) == 0 || V_stricmp(modeInfos[i].longModeName, modeName) == 0)
		{
			factory = modeInfos[i].factory;
			break;
		}
	}
	if (!factory)
	{
		if (!silent)
		{
			player->languageService->PrintChat(true, false, "Mode Not Available", modeName);
		}
		return false;
	}
	player->modeService->Cleanup();
	delete player->modeService;
	player->modeService = factory(player);
	player->timerService->TimerStop(true, "mode_change");
	player->modeService->Init();
	FOR_EACH_VEC_BACK(player->styleServices, i)
	{
		const char *style = player->styleServices[i]->GetStyleShortName();
		if (!KZ::style::CanUseStyleInMode(style, player->modeService->GetModeShortName()))
		{
			g_pKZStyleManager->RemoveStyle(player, style, true, updatePreference);
		}
	}

	if (!silent)
	{
		player->languageService->PrintChat(true, false, "Switched Mode", player->modeService->GetModeName());
	}

	// Keep the client in sync with style overrides that survive the mode switch.
	CVValue_t effectiveValues[MODECVAR_COUNT];
	for (u32 i = 0; i < MODECVAR_COUNT; ++i)
	{
		auto *ref = KZ::mode::modeCvarRefs[i];
		if (ref->IsValidRef())
		{
			const auto *value = player->GetCvarValueFromModeStyles(static_cast<KzModeCvars>(i));
			ref->TypeTraits()->Copy(&effectiveValues[i], *value);
		}
	}
	utils::SendMultipleConVarValues(player->GetPlayerSlot(), KZ::mode::modeCvarRefs, effectiveValues, MODECVAR_COUNT);

	player->SetVelocity({0, 0, 0});
	player->jumpstatsService->InvalidateJumpstats("Externally modified");

	// Сводка привязана к режиму. Сбрасываем звание и запрос предыдущего режима.
	player->profileService->ResetRating();
	player->profileService->UpdateClantag();
	// HTTP-запрос очков и эмит моста — только живому в сессии игроку: SwitchToMode
	// зовётся и из KZPlayer::Reset() — с дисконнекта (движковый клиент там ещё
	// SIGNONSTATE_FULL, IsInGame не спасает), с переиспользования слота и с
	// ResetPlayers при late load. Оттуда это был бы мусорный GET на каждый выход
	// (ответ гарантированно выброшен SteamIdToPlayer) и мёртвая запись в приёмнике GG1.
	if (player->IsConnected() && player->GetController() && player->GetController()->m_iConnected() == PlayerConnectedState::PlayerConnected)
	{
		player->profileService->RequestRating();
		player->profileService->EmitGG1Bridge();
		// Открытая сетка GG1 — PB/WR плиток в новом режиме (gsmenu_fill.cpp).
		KZ::gsmenu::FillRefresh(player);
	}
	if (updatePreference)
	{
		player->optionService->SetPreferenceStr("preferredMode", modeName);
	}
	return true;
}

void KZModeManager::Cleanup()
{
	int ret;
	ISmmPluginManager *pluginManager = (ISmmPluginManager *)g_SMAPI->MetaFactory(MMIFACE_PLMANAGER, &ret, 0);
	if (ret == META_IFACE_FAILED)
	{
		return;
	}
	char error[256];
	FOR_EACH_VEC(modeInfos, i)
	{
		if (modeInfos[i].id == g_PLID)
		{
			continue;
		}
		pluginManager->Unload(modeInfos[i].id, true, error, sizeof(error));
	}
	// Restore cvars to normal values.
	for (u32 i = 0; i < MODECVAR_COUNT; i++)
	{
		CBufferStringN<32> defaultValue;
		KZ::mode::modeCvarRefs[i]->GetDefaultAsString(defaultValue);
		KZ::mode::modeCvarRefs[i]->SetString(defaultValue);
	}
}

SCMD(kz_mode, SCFL_MODESTYLE)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	modeManager.SwitchToMode(player, args->Arg(1));
	return true;
}

static_function SCMD_CALLBACK(Command_KzModeShort)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	// Strip kz_ prefix if exist.
	size_t len = 0;
	bool stripped = false;
	if (!stripped)
	{
		len = strlen("kz_");
		stripped = strncmp(args->Arg(0), "kz_", len) == 0;
	}
	if (!stripped)
	{
		len = 1;
		stripped = args->Arg(0)[0] == SCMD_CHAT_TRIGGER || args->Arg(0)[0] == SCMD_CHAT_SILENT_TRIGGER;
	}

	if (stripped)
	{
		const char *mode = args->Arg(0) + len;
		modeManager.SwitchToMode(player, mode);
	}
	return true;
}

KZModeManager::ModePluginInfo KZ::mode::GetModeInfo(KZModeService *mode)
{
	KZModeManager::ModePluginInfo emptyInfo;
	if (!mode)
	{
		KZ_LOG_WARN(LogChannel::Mode, "Warning: Getting mode info from a nullptr!\n");
		return emptyInfo;
	}
	FOR_EACH_VEC(modeInfos, i)
	{
		if (!V_stricmp(mode->GetModeName(), modeInfos[i].longModeName))
		{
			return modeInfos[i];
		}
	}
	return emptyInfo;
}

KZModeManager::ModePluginInfo KZ::mode::GetModeInfo(KZ::api::Mode mode)
{
	switch (mode)
	{
		case KZ::api::Mode::Vanilla:
		{
			return KZ::mode::GetModeInfo("vanilla");
		}
		case KZ::api::Mode::Classic:
		{
			return KZ::mode::GetModeInfo("classic");
		}
	}
	return KZModeManager::ModePluginInfo();
}

KZModeManager::ModePluginInfo KZ::mode::GetModeInfo(CUtlString modeName)
{
	KZModeManager::ModePluginInfo emptyInfo;
	if (modeName.IsEmpty())
	{
		KZ_LOG_WARN(LogChannel::Mode, "Warning: Getting mode info from an empty string!\n");
		return emptyInfo;
	}
	FOR_EACH_VEC(modeInfos, i)
	{
		if (modeName.IsEqual_FastCaseInsensitive(modeInfos[i].shortModeName) || modeName.IsEqual_FastCaseInsensitive(modeInfos[i].longModeName))
		{
			return modeInfos[i];
		}
	}
	return emptyInfo;
}

KZModeManager::ModePluginInfo KZ::mode::GetModeInfoFromDatabaseID(i32 id)
{
	FOR_EACH_VEC(modeInfos, i)
	{
		if (modeInfos[i].databaseID == id)
		{
			return modeInfos[i];
		}
	}
	return KZModeManager::ModePluginInfo();
}

KZModeManager::ModePluginInfo KZ::mode::GetRecordModeInfoFromDatabaseID(i32 id)
{
	return id > 0 && id == nopreRecordModeID ? GetModeInfo("CKZ") : GetModeInfoFromDatabaseID(id);
}

i32 KZ::mode::GetNopreRecordModeID(i32 regularModeID)
{
	return regularModeID > 0 && regularModeID == GetModeInfo("CKZ").databaseID ? nopreRecordModeID : regularModeID;
}

i32 KZ::mode::GetRecordModeID(i32 regularModeID, u64 styleMask)
{
	if (styleMask)
	{
		const auto style = KZ::style::GetStyleInfo(KZ::style::NopreName);
		if (style.databaseID >= 0 && style.databaseID < 32 && (styleMask & (1ull << style.databaseID)))
		{
			return GetNopreRecordModeID(regularModeID);
		}
	}
	return regularModeID;
}

void KZDatabaseServiceEventListener_Modes::OnDatabaseSetup()
{
	nopreRecordModeID = -1;
	KZDatabaseService::InsertAndUpdateModeIDs(nopreRecordModeName, nopreRecordModeShortName);
	FOR_EACH_VEC(modeInfos, i)
	{
		if (modeInfos[i].databaseID == -1)
		{
			KZDatabaseService::InsertAndUpdateModeIDs(modeInfos[i].longModeName, modeInfos[i].shortModeName);
		}
	}
	KZDatabaseService::UpdateModeIDs();
}

void KZOptionServiceEventListener_Modes::OnPlayerPreferencesLoaded(KZPlayer *player)
{
	const char *mode = KZ::bhop::Enabled()
		? KZ::bhop::ModeForTickrate(player->optionService->GetPreferenceInt("bhopTickrate", KZ::bhop::DefaultTickrate()))
		: player->optionService->GetPreferenceStr("preferredMode", KZOptionService::GetOptionStr("defaultMode", KZ_DEFAULT_MODE));
	// Give up changing modes if the player is already in the server for a while.
	if (player->telemetryService->GetTimeInServer() < 30.0f && !player->timerService->GetTimerRunning())
	{
		// updatePreference=false: это листенер факта загрузки, а не выбора игрока.
		// С дефолтным true SetPreferenceStr помечал бы preferredMode как user-set —
		// последующий OnPlayerPreferencesLoaded с GLOBAL уже не смог бы применить
		// значение с платформы (MergePreferences исключает user-set ключи).
		modeManager.SwitchToMode(player, mode, false, false, false);
	}
}
