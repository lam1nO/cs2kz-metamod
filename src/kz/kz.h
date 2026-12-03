#pragma once

#include "common.h"
#include "movement/movement.h"
#include "sdk/datatypes.h"
#include "mappingapi/kz_mappingapi.h"
#include "circularbuffer.h"

enum KzModeCvars : int; // defined in mode/kz_mode.h
// TODO: If we want to enable player collision, we need to unhardcode this.
#define KZ_COLLISION_GROUP_STANDARD  COLLISION_GROUP_DEBRIS
#define KZ_COLLISION_GROUP_NOTRIGGER LAST_SHARED_COLLISION_GROUP

#define KZ_SND_SET_CP    "UIPanorama.round_report_odds_none"
#define KZ_SND_DO_TP     "UIPanorama.round_report_odds_none"
#define KZ_SND_RESET_CPS "UIPanorama.round_report_odds_dn"

// Свой воркшоп-айтем GYMSTRIKE-KZ вместо чужого 3469155349 (KZGlobalTeam): 08.09.2026
// апстрим молча вычистил из своего айтема particles и погасил MHUD на три дня, а тем же
// айтемом к нам едет panorama-разметка худа, меню и крестика.
// Это ФОЛБЭК: рабочее значение берётся из translations/menu-addons.txt (ключ "default"),
// менять надо ОБА — GetBaseAddon() читает файл, а не эту константу.
#define KZ_WORKSHOP_ADDON_ID            "3802626932"
#define KZ_WORKSHOP_ADDON_SNDEVENT_FILE "soundevents/soundevents_cs2kz.vsndevts"

// Бренд «Качалка»/GYMSTRIKE. Циана в чате CS2 не существует: ConvertColorStringToByte
// (utils_print.cpp) — закрытая таблица из 16 цветов, {blue} в ней ближайший к голубому.
// Реально сервер читает опцию chatPrefix из cs2kz-server-config.txt; это значение —
// фолбэк на случай потери конфига, и оно обязано совпадать с профилем.
#define KZ_DEFAULT_CHAT_PREFIX  "{blue}GYMSTRIKE {grey}|{default}"
#define KZ_DEFAULT_TIP_INTERVAL 75.0
// KZ_DEFAULT_LANGUAGE — ЯЗЫК-ФОЛБЭК ФРАЗ (en есть у каждой фразы), а не язык игрока: им
// подменяется перевод, которого нет в языке игрока. Язык игрока по умолчанию — опция
// defaultLanguage из cs2kz-server-config.txt, а без неё KZ_DEFAULT_PLAYER_LANGUAGE (сервера
// русскоязычные, решение владельца 15.10).
#define KZ_DEFAULT_LANGUAGE     "en"
#define KZ_DEFAULT_PLAYER_LANGUAGE "ru"
#define KZ_DEFAULT_STYLE        "Normal"
#define KZ_DEFAULT_MODE         "Classic"
#define KZ_BASE_ADDON_KEY       "default"

#define KZ_RECENT_TELEPORT_THRESHOLD 0.05f

class KZPlayer;
class KZAnticheatService;
class KZBeamService;
class KZCheckpointService;
class KZDatabaseService;
class KZGlobalService;
class KZGlobalService;
class KZHUDService;
class KZInvisibleService;
class KZJumpstatsService;
class KZLanguageService;
class KZLeadService;
class KZMapService;
class KZMeasureService;
class KZZonesService;
class KZModeService;
class KZNoclipService;
class KZOptionService;
class KZPracService;
class KZPaintService;
class KZQuietService;
class KZRacingService;
class KZSavedRunService;
class KZSavelocService;
class KZSpecService;
class KZGotoService;
class KZProfileService;
class KZStyleService;
class KZTelemetryService;
class KZTimerService;
class KZTipService;
class KZTriggerService;
class KZWeaponService;
class KZPistolService;
class KZRecordingService;
class KZFOVService;
class KZZtopwatchService;

class KZPlayer : public MovementPlayer
{
public:
	KZPlayer(i32 i) : MovementPlayer(i)
	{
		this->Init();
	}

	// General events
	virtual void Init() override;
	virtual void Reset() override;
	virtual void OnPlayerConnect(u64 steamID64) override;
	virtual void OnPlayerActive() override;
	virtual void OnPlayerFullyConnect() override;
	virtual void OnAuthorized() override;

	bool HasVerifiedPrime()
	{
		return this->hasPrime && this->IsAuthenticated();
	}
	// Eligibility can still be checked during disconnect after Steam auth is cleared.
	bool HasRecordAccess();
	bool CanRegisterRecords();
	bool MayRegisterRecordsBeforeRunEnd();
	bool CanUseReplays();
	bool RequireReplayAccess();

	virtual void OnPhysicsSimulate() override;
	virtual void OnPhysicsSimulatePost() override;
	virtual void OnProcessUsercmds(PlayerCommand *, int) override;
	virtual void OnProcessUsercmdsPost(PlayerCommand *, int) override;
	virtual void OnSetupMove(PlayerCommand *) override;
	virtual void OnSetupMovePost(PlayerCommand *) override;
	virtual void OnProcessMovement() override;
	virtual void OnProcessMovementPost() override;
	virtual void OnPlayerMove() override;
	virtual void OnPlayerMovePost() override;
	virtual void OnCheckParameters() override;
	virtual void OnCheckParametersPost() override;
	virtual void OnCanMove() override;
	virtual void OnCanMovePost() override;
	virtual void OnFullWalkMove(bool &) override;
	virtual void OnFullWalkMovePost(bool) override;
	virtual void OnMoveInit() override;
	virtual void OnMoveInitPost() override;
	virtual void OnCheckWater() override;
	virtual void OnCheckWaterPost() override;
	virtual void OnWaterMove() override;
	virtual void OnWaterMovePost() override;
	virtual void OnCheckVelocity(const char *) override;
	virtual void OnCheckVelocityPost(const char *) override;
	virtual void OnDuck() override;
	virtual void OnDuckPost() override;
	virtual void OnCanUnduck() override;
	// Make an exception for this as it is the only time where we need to change the return value.
	virtual void OnCanUnduckPost(bool &) override;
	virtual void OnLadderMove() override;
	virtual void OnLadderMovePost() override;
	virtual void OnCheckJumpButtonLegacy() override;
	virtual void OnCheckJumpButtonLegacyPost() override;
	virtual void OnCheckJumpButtonModern() override;
	virtual void OnCheckJumpButtonModernPost() override;
	virtual void OnJumpLegacy() override;
	virtual void OnJumpLegacyPost() override;
	virtual void OnJumpModern() override;
	virtual void OnJumpModernPost() override;
	virtual void OnAirMove() override;
	virtual void OnAirMovePost() override;
	virtual void OnAirAccelerate(Vector &wishdir, f32 &wishspeed, f32 &accel) override;
	virtual void OnAirAcceleratePost(Vector wishdir, f32 wishspeed, f32 accel) override;
	virtual void OnFriction() override;
	virtual void OnFrictionPost() override;
	virtual void OnWalkMove() override;
	virtual void OnWalkMovePost() override;
	virtual void OnTryPlayerMove(Vector *, trace_t *, bool *) override;
	virtual void OnTryPlayerMovePost(Vector *, trace_t *, bool *) override;
	virtual void OnCategorizePosition(bool) override;
	virtual void OnCategorizePositionPost(bool) override;
	virtual void OnFinishGravity() override;
	virtual void OnFinishGravityPost() override;
	virtual void OnCheckFalling() override;
	virtual void OnCheckFallingPost() override;
	virtual void OnPostPlayerMove() override;
	virtual void OnPostPlayerMovePost() override;
	virtual void OnPostThink() override;
	virtual void OnPostThinkPost() override;

	// Movement events
	virtual void OnStartTouchGround() override;
	virtual void OnStopTouchGround() override;
	virtual void OnChangeMoveType(MoveType_t oldMoveType) override;

	// Other events
	virtual void OnChangeTeamPost(i32 team) override;
	virtual void OnTeleport(const Vector *origin, const QAngle *angles, const Vector *velocity) override;

	void PlayErrorSound();

	// Гравитация, выставленная админом из админки (kz_admin_gravity). 1 — не трогали.
	// Не 1 — забег невалиден: таймер гасится каждый тик (KZTriggerService::UpdateTriggerTouchList).
	f32 adminGravityScale = 1.0f;

private:
	f64 lastTeleportTime {};
	f32 lastValidYaw {};
	bool oldUsingTurnbinds {};

public:
	KZAnticheatService *anticheatService {};
	KZBeamService *beamService {};
	KZCheckpointService *checkpointService {};
	KZDatabaseService *databaseService {};
	KZGlobalService *globalService {};
	KZHUDService *hudService {};
	KZInvisibleService *invisibleService {};
	KZJumpstatsService *jumpstatsService {};
	KZLanguageService *languageService {};
	KZLeadService *leadService {};
	KZMeasureService *measureService {};
	KZZonesService *zonesService {};
	KZModeService *modeService {};
	KZNoclipService *noclipService {};
	KZOptionService *optionService {};
	KZPaintService *paintService {};
	KZPracService *pracService {};
	KZQuietService *quietService {};
	KZRacingService *racingService {};
	KZSavedRunService *savedRunService {};
	KZSavelocService *savelocService {};
	KZSpecService *specService {};
	KZGotoService *gotoService {};
	KZProfileService *profileService {};
	CUtlVector<KZStyleService *> styleServices {};
	KZTelemetryService *telemetryService {};
	KZTimerService *timerService {};
	KZTipService *tipService {};
	KZTriggerService *triggerService {};
	KZPistolService *pistolService {};
	KZWeaponService *weaponService {};
	KZRecordingService *recordingService {};
	KZFOVService *fovService {};
	KZZtopwatchService *ztopwatchService {};

	// Timestamp (curtime) of the last accepted scmd command, used for the per-command cooldown.
	f32 lastCommandTime {};

	void DisableTurnbinds();
	void EnableGodMode();

	// Leg stuff
	void ToggleHideLegs();

	void UpdatePlayerModelAlpha();
	// Teleport checking, used for multiple services
	virtual bool JustTeleported(f32 threshold = KZ_RECENT_TELEPORT_THRESHOLD);
	// Triggerfix stuff

	// Hit all triggers from start to end with the specified bounds,
	// and call Touch/StartTouch on triggers that the player is touching.
	virtual void TouchTriggersAlongPath(const Vector &start, const Vector &end, const bbox_t &bounds);

	// Update the list of triggers that the player is touching, and call StartTouch/EndTouch appropriately.
	virtual void UpdateTriggerTouchList();

	// Print helpers
	virtual void PrintConsole(bool addPrefix, bool includeSpectators, const char *format, ...);
	virtual void PrintChat(bool addPrefix, bool includeSpectators, const char *format, ...); // Already supports colors.
	virtual void PrintCentre(bool addPrefix, bool includeSpectators, const char *format, ...);
	virtual void PrintAlert(bool addPrefix, bool includeSpectators, const char *format, ...);
	virtual void PrintHTMLCentre(bool addPrefix, bool includeSpectators, const char *format, ...);

	const CVValue_t *GetCvarValueFromModeStyles(KzModeCvars cvar);
};

class KZBaseService
{
public:
	KZPlayer *player;

	KZBaseService(KZPlayer *player)
	{
		this->player = player;
	}

	// To be implemented by each service class
	virtual void Reset() {}
};

class KZPlayerManager : public MovementPlayerManager
{
public:
	KZPlayerManager()
	{
		for (int i = 0; i < MAXPLAYERS + 1; i++)
		{
			delete players[i];
			players[i] = new KZPlayer(i);
		}
	}

public:
	KZPlayer *ToPlayer(CPlayerPawnComponent *component);
	KZPlayer *ToPlayer(CBasePlayerController *controller);
	KZPlayer *ToPlayer(CBasePlayerPawn *pawn);
	KZPlayer *ToPlayer(CPlayerSlot slot);
	KZPlayer *ToPlayer(CEntityIndex entIndex);
	KZPlayer *ToPlayer(CPlayerUserId userID);
	KZPlayer *ToPlayer(u32 index);
	KZPlayer *SteamIdToPlayer(u64 steamID, bool validated = true);

	KZPlayer *ToKZPlayer(MovementPlayer *player)
	{
		return static_cast<KZPlayer *>(player);
	}

	KZPlayer *ToKZPlayer(Player *player)
	{
		return static_cast<KZPlayer *>(player);
	}
};

extern KZPlayerManager *g_pKZPlayerManager;

namespace KZ
{
	namespace misc
	{
		void Init();
		void OnActivateServer();
		// savePos=false — не перезаписывать сохранённую точку возврата текущей позицией
		// игрока. Нужно возврату невидимки в наблюдатели: его туда выдернул не он сам, и
		// точка форс-спавна затёрла бы место, откуда он реально уходил наблюдать.
		void JoinTeam(KZPlayer *player, int newTeam, bool restorePos = true, bool savePos = true);
		// Закрыть клиенту меню выбора команды (спуф entity_killed); без пешки — повтор до 3 с.
		// delay > 0 — первая попытка через delay секунд.
		void CloseTeamMenu(KZPlayer *player, f32 delay = 0.0f);
		bool ShouldOverridePlayerChat();
		void ProcessConCommand(ConCommandRef cmd, const CCommandContext &ctx, const CCommand &args);
		bool CheckBlockedRadioCommands(const char *cmd);
		void OnRoundStart();
		void InitTimeLimit();
		void EnforceTimeLimit();
		void CheckTimeLimitOverride();
		void UnrestrictTimeLimit();
		void OnPhysicsGameSystemFrameBoundary(void *pThis);
		void HandleTeleportToCourse(KZPlayer *player, const CCommand *args);
		// Телепорт на старт курса (сейфгард + снятие паузы). course == nullptr — поведение !r без аргумента.
		// confirmReset=true — путь «бинд-подобный» (безаргументный !r): именно он и защищается
		// подтверждением сброса при выключенном !sg. Пути с ЯВНОЙ целью (пункт меню !courses,
		// !course <имя>, !main, !bN) передают false: случайно их не выполнить, а подтверждение
		// повтором в пределах секунды для них физически недостижимо — перевыбрать пункт меню или
		// перепечатать команду за секунду нельзя, и рестарт стал бы неисполнимым (найдено ревью).
		// Блок при ВКЛЮЧЁННОМ !sg от этого флага не зависит — он одинаков для всех путей.
		void TeleportToCourse(KZPlayer *player, const KZCourseDescriptor *course, bool confirmReset);
	} // namespace misc
}; // namespace KZ
