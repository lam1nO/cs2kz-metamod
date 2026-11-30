#include "cs2kz.h"
#include "kz_recording.h"
#include "kz/timer/submission.h"
#include "kz/timer/kz_timer.h"
#include "kz/checkpoint/kz_checkpoint.h"
#include "kz/replays/kz_replaysystem.h"
#include "kz/global/kz_global.h"
#include "kz/option/kz_option.h"
#include "kz/prac/kz_prac.h"

extern CConVar<i32> kz_replay_recording_min_jump_tier;

// Timer event listener implementation
class TimerEventListener : public KZTimerServiceEventListener
{
public:
	virtual void OnTimerStartPost(KZPlayer *player, u32 courseGUID) override
	{
		player->recordingService->OnTimerStart();
	}

	virtual void OnTimerEndPost(KZPlayer *player, u32 courseGUID, f32 time, u32 teleportsUsed) override
	{
		player->recordingService->OnTimerEnd();
	}

	virtual void OnTimerStopped(KZPlayer *player, u32 courseGUID) override
	{
		player->recordingService->OnTimerStop();
	}

	virtual void OnTimerInvalidated(KZPlayer *player) override
	{
		// player->PrintChat(false, false, "timerinvalidated");
	}

	virtual void OnPausePost(KZPlayer *player) override
	{
		player->recordingService->OnPause();
	}

	virtual void OnResumePost(KZPlayer *player) override
	{
		player->recordingService->OnResume();
	}

	virtual void OnSplitZoneTouchPost(KZPlayer *player, u32 splitZone) override
	{
		player->recordingService->OnSplit(splitZone);
	}

	virtual void OnCheckpointZoneTouchPost(KZPlayer *player, u32 checkpoint) override
	{
		player->recordingService->OnCPZ(checkpoint);
	}

	virtual void OnStageZoneTouchPost(KZPlayer *player, u32 stageZone) override
	{
		player->recordingService->OnStage(stageZone);
	}
} timerEventListener;

void KZRecordingService::Init()
{
	KZTimerService::RegisterEventListener(&timerEventListener);
	fileWriter = new ReplayFileWriter();
}

void KZRecordingService::Shutdown()
{
	KZTimerService::UnregisterEventListener(&timerEventListener);
	fileWriter->Stop();
	delete fileWriter;
	fileWriter = nullptr;
}

void KZRecordingService::OnActivateServer()
{
	for (i32 i = 0; i < MAXPLAYERS + 1; i++)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(i);
		if (player && player->recordingService)
		{
			player->recordingService->Reset();
		}
	}
}

void KZRecordingService::ProcessFileWriteCompletion()
{
	if (KZRecordingService::fileWriter)
	{
		KZRecordingService::fileWriter->RunFrame();
	}
}

void KZRecordingService::OnProcessUsercmds(PlayerCommand *cmds, i32 numCmds)
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	if (numCmds <= 0)
	{
		return;
	}

	// record data for replay playback
	if (this->player->IsFakeClient())
	{
		return;
	}

	this->RecordCommand(cmds, numCmds);
}

void KZRecordingService::OnTimerStart()
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	// Пока Steam или global ещё могут подтвердить Prime, сохраняем начало рана в рекордере.
	if (!this->player->HasVerifiedPrime() && this->player->authAuthorized && !KZGlobalService::MayBecomeAvailable())
	{
		return;
	}

	// Skip recording run replays only when the API has confirmed the map is not global.
	// If the API response is still pending, we record anyway to avoid missing replays on global maps.
	if (!KZOptionService::GetOptionInt("recordNonGlobalRuns", true) && KZGlobalService::IsCurrentMapConfirmedNotGlobal())
	{
		KZ_LOG_DEBUG(LogChannel::Recording, "Skipping run recorder: map is not global and kz_replay_record_nonglobal_runs is false\n");
		this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_START, this->player->timerService->GetTime(),
							   this->player->timerService->GetCourse()->id);
		// Assign a random UUID for local database saving.
		this->AssignLocalRunUUID("nonglobal_map");
		return;
	}

	// Новый ран поверх восстановленного, чей кусок из бэкапа ещё не вставлен
	// (kz/savedrun/kz_partial_replay.cpp): восстановленный ран кончился, его рекордер — тоже.
	for (auto it = this->runRecorders.begin(); it != this->runRecorders.end();)
	{
		if (it->desiredStopTime < 0.0f && it->splicePending)
		{
			it = this->runRecorders.erase(it);
		}
		else
		{
			++it;
		}
	}
	this->runRecorders.push_back(RunRecorder(this->player));
	KZ_LOG_DEBUG(LogChannel::Recording, "Timer start\n");
	this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_START, this->player->timerService->GetTime(),
						   this->player->timerService->GetCourse()->id);
	// Reset currentRunUUID to invalid state at timer start
	this->currentRunUUID = UUID_t(false);
}

void KZRecordingService::AssignLocalRunUUID(const char *reason)
{
	// UUID_t() = init по умолчанию, то есть настоящий UUIDv7 (utils/uuid.h). Единственное место,
	// где UUID рана рождается вне рекордера, — см. контракт в kz_recording.h.
	this->currentRunUUID = UUID_t();
	KZ_LOG_DEBUG(LogChannel::Recording, "Assigned local run UUID %s (reason: %s)\n", this->currentRunUUID.ToString().c_str(), reason);
}

bool KZRecordingService::EnsureRunUUIDAfterRestore(const char *reason)
{
	// Живой рекордер = без desiredStopTime (то же условие, по которому OnTimerEnd выдаёт UUID).
	// Рекордер в «брезере» (уже закрытый, ждёт записи на диск) принадлежит ПРЕДЫДУЩЕМУ рану и
	// восстановленному ничего не даёт, поэтому он выдачу не блокирует.
	for (const auto &recorder : this->runRecorders)
	{
		if (recorder.desiredStopTime < 0.0f)
		{
			return false;
		}
	}
	// Безусловно, а не «только если UUID нулевой»: у восстановленного рана своя локальная
	// идентичность, а старое значение currentRunUUID может быть уже ЗАПИСАННЫМ в Times ID
	// предыдущего рана — переиспользовать его значило бы ту же коллизию PRIMARY KEY.
	this->AssignLocalRunUUID(reason);
	return true;
}

void KZRecordingService::OnTimerStop()
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	// Вход в !prac останавливает таймер, но ран НЕ кончился: он лежит снапшотом в KZPracService
	// и вернётся по второму !prac (kz_prac.cpp). Здесь нельзя ни того, ни другого:
	//  - убить рекордер рана: UUID рана рождается в OnTimerEnd из живого рекордера, без него
	//    currentRunUUID остаётся UUID_t(false) (16 нулей) и локальный INSERT в Times валит
	//    PRIMARY KEY со второго prac-рана на сервере — ран игрока исчезает молча;
	//  - писать TIMER_STOP: на воспроизведении он гасит таймер и курс до конца записи
	//    (replays/events.cpp) и рвёт паузный отрезок prac (replays/playback.cpp).
	// Обратный случай (ран в prac потерян и рекордер надо всё-таки закрыть) закрывает
	// KZPracService::DropFrozenRun явным вызовом уже со снятым inPrac.
	if (this->player->pracService && this->player->pracService->IsInPrac())
	{
		KZ_LOG_DEBUG(LogChannel::Recording, "Timer stop suppressed: player is in prac\n");
		return;
	}
	KZ_LOG_DEBUG(LogChannel::Recording, "Timer stop\n");
	this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_STOP, this->player->timerService->GetTime());

	// Remove all active run recorders, which are the ones without desired stop time set.
	auto it = this->runRecorders.begin();
	while (it != this->runRecorders.end())
	{
		if (it->desiredStopTime < 0.0f)
		{
			it = this->runRecorders.erase(it);
		}
		else
		{
			++it;
		}
	}
}

void KZRecordingService::OnTimerEnd()
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	if (!this->player->HasVerifiedPrime())
	{
		this->OnTimerStop();
		return;
	}
	KZ_LOG_DEBUG(LogChannel::Recording, "Timer end\n");
	this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_END, this->player->timerService->GetTime(),
						   this->player->timerService->GetCourse()->id);

	// Рекордер восстановленного рана, в который кусок из бэкапа ещё не вставлен (финиш за секунды
	// после восстановления, кусок ещё едет — kz/savedrun/kz_partial_replay.cpp): в нём нет старта
	// рана, и файлом PB он стать не имеет права. Ран остаётся без реплея — как до склейки.
	for (auto it = this->runRecorders.begin(); it != this->runRecorders.end();)
	{
		if (it->desiredStopTime < 0.0f && it->splicePending)
		{
			KZ_LOG_WARN(LogChannel::Recording, "[cyb] partial_replay_splice_failed steam_id=%llu reason=finished_before_splice\n",
						this->player->GetSteamId64(false));
			it = this->runRecorders.erase(it);
		}
		else
		{
			++it;
		}
	}

	for (auto &recorder : this->runRecorders)
	{
		if (recorder.desiredStopTime < 0.0f)
		{
			recorder.End(this->player->timerService->GetTime(), this->player->checkpointService->GetTeleportCount());
			// Generate UUID now (at timer end) so it's available for RecordAnnounce
			// File will be written later after breather time
			recorder.uuid = UUID_t(true);
			this->currentRunUUID = recorder.uuid;
		}
	}
}

void KZRecordingService::OnPause()
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	KZ_LOG_DEBUG(LogChannel::Recording, "Timer pause\n");
	this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_PAUSE,
						   this->player->timerService->GetTimerRunning() ? this->player->timerService->GetTime() : 0.0f);
}

void KZRecordingService::OnResume()
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	KZ_LOG_DEBUG(LogChannel::Recording, "Timer resume\n");
	this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_RESUME,
						   this->player->timerService->GetTimerRunning() ? this->player->timerService->GetTime() : 0.0f);
}

void KZRecordingService::OnSplit(i32 split)
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	KZ_LOG_DEBUG(LogChannel::Recording, "Timer split %d\n", split);
	this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_SPLIT, this->player->timerService->GetTime(), split);
}

void KZRecordingService::OnCPZ(i32 cpz)
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	KZ_LOG_DEBUG(LogChannel::Recording, "Checkpoint %d\n", cpz);
	this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_CPZ, this->player->timerService->GetTime(), cpz);
}

void KZRecordingService::OnStage(i32 stage)
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	KZ_LOG_DEBUG(LogChannel::Recording, "Stage %d\n", stage);
	this->InsertTimerEvent(RpEvent::RpEventData::TimerEvent::TIMER_STAGE, this->player->timerService->GetTime(), stage);
}

void KZRecordingService::OnTeleport(const Vector *origin, const QAngle *angles, const Vector *velocity)
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	// Рекордер рана переживает prac, поэтому !practp иначе протекал бы в реплей рана событиями
	// телепорта на тиках, которых в записи нет (тики prac не пишутся, см. RecordTickData_*).
	// Возвратный телепорт самого ExitPrac под гард не попадает: там inPrac уже снят.
	if (this->player->pracService && this->player->pracService->IsInPrac())
	{
		return;
	}
	KZ_LOG_DEBUG(LogChannel::Recording, "Teleport\n");
	this->InsertTeleportEvent(origin, angles, velocity);
}

void KZRecordingService::OnJumpFinish(Jump *jump)
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	// #7: в реплей идут ВСЕ прыжки — failstat'ы, невалидные, с отрицательным оффсетом, короткие,
	// со стилями. Живой игрок и наблюдатель бота должны видеть одно и то же, а отбор по вкусу
	// (jsAlways/jsFailstats/jsReporting) делает смотрящий в RpJumpStats::PrintJump.
	// JumpType_FullInvalid сюда не доходит: KZJumpstatsService::EndJump отсекает его раньше.
	KZ_LOG_DEBUG(LogChannel::Recording, "Jump finish\n");
	this->EnsureCircularRecorderInitialized();
	RpJumpStats rpJump = {};
	RpJumpStats::FromJump(rpJump, jump);
	this->circularRecording->jumps.push_back(rpJump);

	// Add to all active run and jump recorders. Порог тира и слим-формат — внутри
	// Recorder::PushData: у каждого рекордера свои, зафиксированные при его создании.
	// У jump-рекордеров порог DistanceTier_None и полный формат, то есть для них ничего
	// не изменилось.
	this->PushToRecorders(rpJump, RecorderType::Both);
	// Кольцевой буфер нужен для доказательств античита, пользовательский реплей требует Prime.
	if (!this->player->HasVerifiedPrime())
	{
		return;
	}
	this->lastJumpUUID = UUID_t(true);

	// Create a new jump recorder if the jump is good enough. Отбор здесь остался прежним (условия
	// перечислены явно, раньше часть их стояла ранними return выше): отдельный файл-реплей на
	// прыжок заводим только для честного зачётного прыжка, иначе на каждый мусорный прыжок
	// улетал бы файл в S3.
	bool worthOwnReplay = !jump->IsFailstat() && jump->IsValid() && jump->GetOffset() >= -JS_EPSILON && jump->airtime >= 0.5f
						  && this->player->styleServices.Count() == 0;
	if (worthOwnReplay
		&& jump->GetJumpPlayer()->modeService->GetDistanceTier(jump->jumpType, jump->GetDistance(), jump->GetTakeoffSpeed())
			   >= kz_replay_recording_min_jump_tier.Get())
	{
		this->jumpRecorders.push_back(JumpRecorder(jump));
		this->jumpRecorders.back().uuid = this->lastJumpUUID;
	}
}

void KZRecordingService::MarkJumpForJumptop(const UUID_t &uuid, Jump *jump, std::function<void(std::vector<char> &&)> store)
{
	JumpRecorder *target = nullptr;
	for (auto &recorder : this->jumpRecorders)
	{
		if (recorder.uuid == uuid)
		{
			target = &recorder;
			break;
		}
	}
	if (!target)
	{
		this->EnsureCircularRecorderInitialized();
		this->jumpRecorders.push_back(JumpRecorder(jump));
		target = &this->jumpRecorders.back();
		target->uuid = uuid;
	}
	target->storeJumptopReplay = std::move(store);
	// Блок в заголовке реплея (апстрим всегда пишет -1).
	if (jump->GetBlock() > 0.0f)
	{
		target->replayHeader.mutable_jump()->set_block_distance((i32)jump->GetBlock());
	}
}

void KZRecordingService::RecordMovementEvidence(Jump *jump, std::function<void(const UUID_t &, const std::vector<char> &)> success,
												std::function<void()> failure)
{
	if (!fileWriter || jump->GetJumpType() == JumpType_FullInvalid || this->player->pracService->IsInPrac())
	{
		failure();
		return;
	}
	this->EnsureCircularRecorderInitialized();
	if (!this->circularRecording->tickData->GetReadAvailable())
	{
		failure();
		return;
	}
	// Dedicated UUID: PB uploads and their retention remain independent.
	this->jumpRecorders.emplace_back(jump);
	this->jumpRecorders.back().evidenceSuccess = std::move(success);
	this->jumpRecorders.back().evidenceFailure = std::move(failure);
}

void KZRecordingService::QueueJumpRecorderWrite(JumpRecorder &&recorder)
{
	if (!fileWriter)
	{
		if (recorder.evidenceFailure)
		{
			recorder.evidenceFailure();
		}
		return;
	}
	if (recorder.evidenceSuccess)
	{
		auto success = std::move(recorder.evidenceSuccess);
		auto failure = std::move(recorder.evidenceFailure);
		auto ptr = std::make_unique<JumpRecorder>(std::move(recorder));
		this->CopyWeaponsToRecorder(ptr.get());
		fileWriter->QueueWrite(
			std::move(ptr), [success](const UUID_t &uuid, f32, std::vector<char> &&buffer) { success(uuid, buffer); },
			[failure](const char *) { failure(); });
		return;
	}
	auto storeJumptopReplay = std::move(recorder.storeJumptopReplay);
	auto recorderPtr = std::make_unique<JumpRecorder>(std::move(recorder));
	this->CopyWeaponsToRecorder(recorderPtr.get());
	if (!storeJumptopReplay)
	{
		fileWriter->QueueWriteToFile(std::move(recorderPtr));
		return;
	}
	// clang-format off
	fileWriter->QueueWrite(std::move(recorderPtr),
		[store = std::move(storeJumptopReplay)](const UUID_t &, f32, std::vector<char> &&buffer) { store(std::move(buffer)); },
		[](const char *error) { KZ_LOG_WARN(LogChannel::Recording, "[cyb] jumptop_replay_serialize_failed error=%s\n", error); });
	// clang-format on
}

void KZRecordingService::OnClientDisconnect()
{
	for (auto &recorder : this->runRecorders)
	{
		if (recorder.desiredStopTime > 0.0f && fileWriter)
		{
			// Законченный ран (его RunSubmission ещё жив): буфер — в сабмишен, иначе выход в
			// «передышку» после финиша терял центральный аплоад. Рекорд засчитывался, а реплея
			// на платформе не было — `!replay wr` отвечал «нет реплея» (kz_tense KZT, 18.10).
			if (RunSubmission::GetByUUID(recorder.uuid))
			{
				KZ_LOG_INFO(LogChannel::Recording, "[cyb] run_replay_flush_on_disconnect run=%s\n", recorder.uuid.ToString().c_str());
				this->QueueRunRecorderWrite(std::move(recorder));
				continue;
			}
			auto recorderPtr = std::make_unique<RunRecorder>(std::move(recorder));
			this->CopyWeaponsToRecorder(recorderPtr.get());
			fileWriter->QueueWriteToFile(std::move(recorderPtr));
		}
	}
	this->runRecorders.clear();
	for (auto &recorder : this->jumpRecorders)
	{
		this->QueueJumpRecorderWrite(std::move(recorder));
	}
	this->jumpRecorders.clear();

	// Clean up circular recorder when player disconnects
	delete this->circularRecording;
	this->circularRecording = nullptr;
}

void KZRecordingService::OnPhysicsSimulate()
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}

	// record data for replay playback
	if (!this->player->IsAlive() || this->player->IsFakeClient())
	{
		return;
	}

	this->RecordTickData_PhysicsSimulate();
}

void KZRecordingService::OnSetupMove(PlayerCommand *pc)
{
	if (KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}
	if (!this->player->IsAlive() || this->player->IsFakeClient())
	{
		return;
	}
	this->RecordTickData_SetupMove(pc);
}

void KZRecordingService::OnPhysicsSimulatePost()
{
	if (this->player->IsFakeClient() || KZ::replaysystem::IsReplayBot(this->player))
	{
		return;
	}

	this->CheckRecorders();

	// record data for replay playback
	if (!this->player->IsAlive())
	{
		return;
	}
	this->CheckWeapons();
	this->CheckCheckpoints();
	this->RecordTickData_PhysicsSimulatePost();
	this->CheckModeStyles();

	// Remove old events from circular buffer (keep 2 minutes)
	u32 currentTick = g_pKZUtils->GetServerGlobals()->tickcount;
	if (this->circularRecording)
	{
		this->circularRecording->TrimOldData(currentTick);
	}
}
