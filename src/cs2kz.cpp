#include "kz/analytics/kz_analytics.h"
#include "cs2kz.h"
#include "kz/anticheat/wheel_input_v1.h"

#include "entity2/entitysystem.h"
#include "steam/steam_gameserver.h"

#include "sdk/cgameresourceserviceserver.h"
#include "utils/utils.h"
#include "utils/hooks.h"
#include "utils/gameconfig.h"
#include "utils/async_file_io.h"

#include "movement/movement.h"
#include "kz/kz.h"
#include "kz/anticheat/kz_anticheat.h"
#include "kz/jumpstats/jumptop.h"
#include "kz/db/kz_db.h"
#include "kz/hud/kz_hud.h"
#include "kz/mode/kz_mode.h"
#include "kz/mode/kz_bhop.h"
#include "kz/spec/kz_spec.h"
#include "kz/goto/kz_goto.h"
#include "kz/style/kz_style.h"
#include "kz/quiet/kz_quiet.h"
#include "kz/invisible/kz_invisible.h"
#include "kz/ztopwatch/kz_ztopwatch.h"
#include "kz/tip/kz_tip.h"
#include "kz/option/kz_option.h"
#include "kz/option/menu/model.h"    // KZ::menu::Cleanup — снос реестра настроек на выгрузке
#include "kz/option/pref_registry.h" // KZ::prefs::Cleanup — кэш реестра держит указатели на его узлы
#include "kz/hud/share/hud_share.h"  // KZ::hudshare::Cleanup — то же для белого списка обмена
#include "kz/outbox/kz_outbox.h"
#include "kz/language/kz_language.h"
#include "kz/mappingapi/kz_mappingapi.h"
#include "kz/global/kz_global.h"
#include "kz/beam/kz_beam.h"
#include "kz/lead/kz_lead.h"
#include "kz/pistol/kz_pistol.h"
#include "kz/weapon/kz_weapon.h"
#include "kz/prac/kz_prac.h"
#include "kz/recording/kz_recording.h"
#include "kz/replays/kz_replaysystem.h"
#include "kz/replays/cyb_awr_backfill.h"
#include "kz/db/cyb_alias_sync.h"
#include "kz/racing/kz_racing.h"
#include "kz/misc/kz_customchangemap.h"
#include "kz/zones/kz_zones.h"

#include <vendor/MultiAddonManager/public/imultiaddonmanager.h>
#include <vendor/ClientCvarValue/public/iclientcvarvalue.h>
#include <vendor/ixwebsocket/ixwebsocket/IXNetSystem.h>
#include <vendor/mm-cs2menus/src/public/ics2menus.h>
#include "kz/hud/layout/gsmenu.h"

#include "tier0/memdbgon.h"
KZPlugin g_KZPlugin;

IMultiAddonManager *g_pMultiAddonManager;
IClientCvarValue *g_pClientCvarValue;
ICS2Menus *g_pMenus;
// Умеет ли рядом стоящий cs2menus строку показаний под меню (SetSlotStatus, интерфейс 005)
// и E-захват adjustable-строк (SetAdjustCapture, интерфейс 006). Флаги по СЕКЦИЯМ, а не
// «g_pMenus != nullptr»: со старой сборкой cs2menus свежий интерфейс не находится, и
// запрашивать только его нельзя — g_pMenus стал бы null и форк остался бы вообще без меню
// (!maps/!rpmenu/!zones — !options с cs2menus снят). Поэтому откатываемся по цепочке
// 006 → 005 → 004 и просто не зовём
// методы, которых у полученного указателя нет в vtable.
bool g_menusHasSlotStatus;
bool g_menusHasAdjustCapture;
CSteamGameServerAPIContext g_steamAPI;

// Получить интерфейс меню: сначала актуальная ревизия, при неудаче — по цепочке вниз.
static void AcquireMenusInterface()
{
	g_pMenus = (ICS2Menus *)g_SMAPI->MetaFactory(CS2MENUS_INTERFACE, nullptr, nullptr);
	g_menusHasAdjustCapture = g_pMenus != nullptr;
	if (!g_pMenus)
	{
		g_pMenus = (ICS2Menus *)g_SMAPI->MetaFactory(CS2MENUS_INTERFACE_005, nullptr, nullptr);
	}
	g_menusHasSlotStatus = g_pMenus != nullptr;
	if (!g_pMenus)
	{
		g_pMenus = (ICS2Menus *)g_SMAPI->MetaFactory(CS2MENUS_INTERFACE_004, nullptr, nullptr);
	}
	// Прослойка panorama-меню (hud/layout/gsmenu_shim.cpp): меню форка ведёт сама,
	// без панорамы пропускает всё в cs2menus. Флаги версий выше считаются по НАСТОЯЩЕМУ интерфейсу.
	g_pMenus = KZ::gsmenu::WrapMenus(g_pMenus);
}

PLUGIN_EXPOSE(KZPlugin, g_KZPlugin);

// Свернуть детуры, конвары и netsystem ПЕРЕД отказом из Load(). MM:S на Load() == false не
// зовёт Unload(), а .so закрывает: оставленный трамплин увёл бы первый же тик физики в
// выгруженную память, а запись в таблице конваров движка осталась бы висячей — по ней
// пройдёт UnlockConVars следующего плагина. SourceHook-хуки (hooks::Initialize) сюда не
// входят: их MM:S снимает по plugin id сама. Вызывать можно повторно.
// Снять слушателя логов, зарегистрированного InitKZLogging: это глобальный объект нашего
// .so в таблице логгера движка, и после dlclose первая же строка лога движка ушла бы по
// vtable в выгруженную память. Зеркально Unload(). Зовётся ПОСЛЕ печати причины отказа.
static void AbortLoggingCleanup()
{
	LoggingSystem_UnregisterLoggingListener(&g_KZLoggingListener);
	kz_log_to_file.Set(false);
	g_KZLoggingListener.CheckFile();
}

bool KZPlugin::Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late)
{
	setlocale(LC_ALL, "en_US.utf8");
	PLUGIN_SAVEVARS();
	// Строки стадий загрузки — в КОНСОЛЬ (Msg), а не в наш лог-файл: при падении плагина
	// файл в overlay инстанса пересоздаётся откатом профиля, а консоль агент сохраняет в
	// persist/crash. 23.09.2026 их отсутствие стоило двух кругов сборки: дамп обрывался на
	// libv8system, и точку падения пришлось доставать из ядра.
	Msg("[CS2KZ] load: enter\n");
	modules::Initialize();
	if (!interfaces::Initialize(ismm, error, maxlen))
	{
		return false;
	}

	Msg("[CS2KZ] load: interfaces ok\n");
	KZOptionService::InitOptions();
	InitKZLogging();
	kz_log_to_file.Set((bool)KZOptionService::GetOptionInt("logToFile", true));

	Msg("[CS2KZ] load: logging ok\n");
	if (!utils::Initialize(ismm, error, maxlen))
	{
		// Поднят только логгер — снимаем его, больше сворачивать нечего.
		AbortLoggingCleanup();
		return false;
	}

	Msg("[CS2KZ] load: utils ok\n");
	ConVar_Register();
	// Проверка ДО детуров и до единого Init(): она read-only (обходит CConVarRef на
	// ДВИЖКОВЫЕ конвары, валидные с utils::Initialize) и ни от чего в Load() не зависит,
	// а её отказ ниже по функции оставлял бы после себя и трамплины, и рабочий поток
	// AsyncFileIO в закрываемом .so. Здесь же сворачивать нечего, кроме конваров.
	if (!KZ::mode::CheckModeCvars())
	{
		ConVar_Unregister();
		AbortLoggingCleanup();
		return false;
	}

	Msg("[CS2KZ] load: cvars ok\n");
	// KHook (Metamod API 18): hooks::Initialize резолвит ВСЕ сигнатуры до первого хука
	// (апстрим 2a81023) — отказ здесь ничего в игре не пропатчил, поэтому сворачиваем только
	// конвары и логирование. Прежние две фазы CREATE/ENABLE_DETOUR и FlushAllDetours ушли вместе
	// с funchook.
	if (!hooks::Initialize(error, maxlen))
	{
		ConVar_Unregister();
		AbortLoggingCleanup();
		return false;
	}
	ix::initNetSystem();
	Msg("[CS2KZ] load: hooks ok\n");
	KZCheckpointService::Init();
	KZPracService::Init();
	KZTimerService::Init();
	KZSpecService::Init();
	KZGotoService::Init();
	KZHUDService::Init();
	KZ::option::InitOptionsMenu();
	// Включение реестра настроек целиком (Task 15): до этого в дереве жила только ветка HUD
	// (InitMenuPrefs() внутри KZHUDService::Init() выше) — три остальных Register() существовали
	// кодом, но их никто не звал. Порядок здесь = порядок категорий в меню, выбран по частоте
	// использования: HUD (уже первый, самая частая настройка) → Misc (режим/стиль/язык/подсказки —
	// общее, трогают почти все) → локальные ветки (чекпоинты/видимость/звук/сообщения/paint —
	// per-run настройки, тоже частые) → Jumpstats (нишевая фича, не у каждого игрока). Регистрация
	// однократна (сама функция один раз пушит категории в KZ::menu::GetTree()), повторный вызов
	// сюда не добавлен и не предполагается.
	KZMiscMenu_Register();
	KZLocalOptionsMenu_Register();
	if (!KZ::bhop::Enabled())
	{
		KZJumpstatsMenu_Register();
	}
	// Оформление самого меню — последней категорией: трогают реже всего остального.
	KZMenuChromeMenu_Register();
	KZLanguageService::Init();
	KZBeamService::Init();
	KZLeadService::Init();
	KZPistolService::Init();
	KZWeaponService::Init();
	KZ::misc::Init();
	KZ::misc::customchangemap::Init(late);
	KZQuietService::Init();
	KZInvisibleService::Init();
	KZZtopwatchService::Init();
	AsyncFileIO::Init();
	// Дисковый outbox завершённых ранов: каталоги + таймер ретраера — при загрузке,
	// чтобы после краша/рестарта дослать write-ahead файлы, оставшиеся с прошлой жизни.
	KZOutboxService::Init();
	KZ::analytics::InitEvidenceDelivery();
	// Воркер бэклога AWR: таймер поднимается только при cybAwrBackfillIntervalSec > 0,
	// команда kz_awr_backfill работает и с выключенным автоподбором.
	CybAwrBackfill::Init();
	// Синк актуальных ников платформы в Players.Alias (!maptop, реплей-бот).
	CybAliasSync::Init();
	KZRecordingService::Init();

	Msg("[CS2KZ] load: хуки встали\n");
	ismm->AddListener(this, this);
	KZ::mapapi::Init();
	KZ::mode::InitModeManager();
	KZ::style::InitStyleManager();

	KZ::mode::DisableReplicatedModeCvars();

	KZTipService::Init();
	KZAnticheatService::Init();
	if (!KZ::bhop::Enabled())
	{
		KZ::jumptop::Init();
	}
	if (late)
	{
		g_steamAPI.Init();
		KZ::misc::customchangemap::OnSteamAPIActivated();
		g_pKZPlayerManager->OnLateLoad();
		// We need to reset the map for mapping api to properly load in.
		utils::ResetMap();
		KZ::replaysystem::Init();
	}

	// We don't need command filtering for KZ maps.
	CommandLine()->AppendParm("-disable_workshop_command_filtering", "");
	KZ_LOG_DEBUG(LogChannel::General, "Plugin loaded successfully. (late load: %s)", late ? "true" : "false");
	KZ::replaysystem::InitWatcher();
	return true;
}

#ifndef _WIN32
extern "C" __attribute__((visibility("default"))) int
cyb_wheel_input_configure_v1(std::uint64_t slots, cyb_wheel_input::Callback callback)
{
	cyb_wheel_input::Set(g_KZPlugin.unloading ? 0 : slots, callback);
	return g_KZPlugin.unloading ? 0 : 1;
}
#endif

bool KZPlugin::Unload(char *error, size_t maxlen)
{
	cyb_wheel_input::Set(0, nullptr);
	// Resolve deferred alert bodies on the main thread before writer/DB/outbox teardown.
	KZ::analytics::FlushPendingEvidence();
	this->unloading = true;
	// Меню редактора зон — до всего остального: их колбэки держат указатели в наш DLL,
	// и живой хэндл в cs2menus после выгрузки — вызов в выгруженный код.
	KZ::zones::DestroyEditorMenus();
	KZ::bhop::CleanupMenus();
	KZ::misc::UnrestrictTimeLimit();
	KZRecordingService::Shutdown();
	// Воркер бэклога AWR: до 8 потоков разбора держат указатели в наш .so — Shutdown
	// джойнит каждый, иначе выгрузка ушла бы из-под живого потока.
	CybAwrBackfill::Shutdown();
	AsyncFileIO::Cleanup();
	KZ::misc::customchangemap::Cleanup();
	KZRacingService::Cleanup();
	ix::uninitNetSystem();
	hooks::Cleanup();
	KZ::mode::EnableReplicatedModeCvars();
	utils::Cleanup();
	g_pKZModeManager->Cleanup();
	g_pKZStyleManager->Cleanup();
	// Layout-худ (custom_hud_layout) не гасится сам по себе, в отличие от particle-сущностей —
	// снести явно, иначе висит в мире после выгрузки плагина.
	KZHUDService::LayoutCleanup();
	// Камеры !hideweapon — тоже сущности мира: без сноса пешка осталась бы без вьюмодели.
	KZQuietService::Cleanup();
	g_pPlayerManager->Cleanup();
	KZDatabaseService::Cleanup();
	KZGlobalService::Cleanup();
	KZLanguageService::Cleanup();
	KZOptionService::Cleanup();
	// Кэши, которые держат указатели на узлы реестра, — ДО самого реестра: после
	// KZ::menu::Cleanup() эти указатели висячие.
	KZ::hudshare::Cleanup();
	KZ::prefs::Cleanup();
	// Реестр настроек (KZ::menu, узлы под new на Load) — парное удаление, см. model.h.
	KZ::menu::Cleanup();
	KZ::replaysystem::Cleanup();
	KZAnticheatService::CleanupSvCheatsWatcher();
	ConVar_Unregister();
	LoggingSystem_UnregisterLoggingListener(&g_KZLoggingListener);
	kz_log_to_file.Set(false);
	g_KZLoggingListener.CheckFile();
	return true;
}

void KZPlugin::AllPluginsLoaded()
{
	KZDatabaseService::Init();
	KZ::mode::LoadModePlugins();
	KZ::style::LoadStylePlugins();
	g_pKZPlayerManager->ResetPlayers();
	// ResetPlayers обнулил флаги невидимок, выставленные нашим Init() → повторное
	// применение списка (late load на живом сервере не должен молча снимать невидимость).
	KZInvisibleService::OnAllPluginsLoaded();
	this->UpdateSelfMD5();
	g_pMultiAddonManager = (IMultiAddonManager *)g_SMAPI->MetaFactory(MULTIADDONMANAGER_INTERFACE, nullptr, nullptr);
	g_pClientCvarValue = (IClientCvarValue *)g_SMAPI->MetaFactory(CLIENTCVARVALUE_INTERFACE, nullptr, nullptr);
	AcquireMenusInterface();
}

void KZPlugin::OnPluginLoad(PluginId id)
{
	g_pMultiAddonManager = (IMultiAddonManager *)g_SMAPI->MetaFactory(MULTIADDONMANAGER_INTERFACE, nullptr, nullptr);
	g_pClientCvarValue = (IClientCvarValue *)g_SMAPI->MetaFactory(CLIENTCVARVALUE_INTERFACE, nullptr, nullptr);
	AcquireMenusInterface();
}

void KZPlugin::OnPluginUnload(PluginId id)
{
	g_pMultiAddonManager = (IMultiAddonManager *)g_SMAPI->MetaFactory(MULTIADDONMANAGER_INTERFACE, nullptr, nullptr);
	g_pClientCvarValue = (IClientCvarValue *)g_SMAPI->MetaFactory(CLIENTCVARVALUE_INTERFACE, nullptr, nullptr);
	AcquireMenusInterface();
}

void KZPlugin::AddonInit()
{
	static_persist bool addonLoaded;
	if (g_pMultiAddonManager != nullptr && !addonLoaded)
	{
		addonLoaded = g_pMultiAddonManager->AddAddon(KZLanguageService::GetBaseAddon(), true);
		CConVarRef<bool> mm_cache_clients_with_addons("mm_cache_clients_with_addons");
		CConVarRef<float> mm_cache_clients_duration("mm_cache_clients_duration");
		mm_cache_clients_with_addons.Set(true);
		mm_cache_clients_duration.Set(30.0f);
	}
}

bool KZPlugin::IsAddonMounted()
{
	if (g_pMultiAddonManager != nullptr)
	{
		return g_pMultiAddonManager->IsAddonMounted(KZLanguageService::GetBaseAddon(), true);
	}
	return false;
}

void KZPlugin::EnsureClientAsset(u64 steamID64)
{
	// Гарантируем, что контент-ассет (particles/sounds/HUD) доедет клиенту даже на тяжёлых
	// картах. MAM v1.5 формирует клиенту очередь докачки в жёстком порядке [воркшоп-карта,
	// серверные mm_extra_addons (сюда входит ассет), ...] — ассет ВСЕГДА после карты, и
	// переставить его перед картой через API нельзя. На combobreaker (~65 МБ, холодный кэш)
	// клиент может не дойти до ассета: движок дропает его на воркшоп-попапе карты.
	// Метод вызывается из OnPlayerActive — то есть карта у клиента УЖЕ скачана (он active).
	// AddClientAddon(..., bRefresh=true) сам решает, нужен ли реконнект: он вычитает уже
	// скачанные клиентом аддоны (downloadedAddons, сохраняются т.к. mm_cache_clients_with_addons=true);
	// если ассет уже скачан — очередь пуста и реконнекта не будет (no-op). Если не скачан —
	// один изолированный реконнект догрузит ТОЛЬКО ассет (карта уже в downloadedAddons).
	// Remove перед Add сбрасывает per-client запись, чтобы фикс срабатывал и после смены карты
	// (иначе повторный AddClientAddon упёрся бы в дедуп и не переслал ассет).
	if (g_pMultiAddonManager == nullptr || !steamID64)
	{
		return;
	}
	const char *asset = KZLanguageService::GetBaseAddon();
	g_pMultiAddonManager->RemoveClientAddon(asset, steamID64);
	g_pMultiAddonManager->AddClientAddon(asset, steamID64, true);
}

bool KZPlugin::Pause(char *error, size_t maxlen)
{
	return true;
}

bool KZPlugin::Unpause(char *error, size_t maxlen)
{
	return true;
}

void *KZPlugin::OnMetamodQuery(const char *iface, int *ret)
{
	if (strcmp(iface, KZ_MODE_MANAGER_INTERFACE) == 0)
	{
		*ret = META_IFACE_OK;
		return g_pKZModeManager;
	}
	else if (strcmp(iface, KZ_STYLE_MANAGER_INTERFACE) == 0)
	{
		*ret = META_IFACE_OK;
		return g_pKZStyleManager;
	}
	else if (strcmp(iface, KZ_UTILS_INTERFACE) == 0)
	{
		*ret = META_IFACE_OK;
		return g_pKZUtils;
	}
	else if (strcmp(iface, KZ_MAPPING_INTERFACE) == 0)
	{
		*ret = META_IFACE_OK;
		return g_pMappingApi;
	}
	*ret = META_IFACE_FAILED;

	return NULL;
}

void KZPlugin::UpdateSelfMD5()
{
	ISmmPluginManager *pluginManager = (ISmmPluginManager *)g_SMAPI->MetaFactory(MMIFACE_PLMANAGER, nullptr, nullptr);
	const char *path;
	pluginManager->Query(g_PLID, &path, nullptr, nullptr);
	g_pKZUtils->GetFileMD5(path, this->md5, sizeof(this->md5));
}

CGameEntitySystem *GameEntitySystem()
{
	return interfaces::pGameResourceServiceServer->GetGameEntitySystem();
}
