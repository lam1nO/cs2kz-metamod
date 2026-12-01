#include "kz_bhop.h"

#include "bhop_prestrafe.h"
#include "bhop_rngfix_mode.h"
#include "bhop_ssj.h"

#include "kz_mode_vnl.h"
#include "kz/hud/kz_hud.h"
#include "kz/language/kz_language.h"
#include "kz/option/kz_option.h"
#include "kz/prac/kz_prac.h"
#include "kz/savedrun/kz_savedrun.h"
#include "kz/style/kz_style.h"
#include "kz/timer/kz_timer.h"
#include "kz/trigger/kz_trigger.h"
#include "sdk/usercmd.h"
#include "utils/simplecmds.h"
#include "utils/ctimer.h"
#include "utils/utils.h"

#include "vendor/mm-cs2menus/src/public/ics2menus.h"

#include <array>

extern ICS2Menus *g_pMenus;

namespace
{
	using namespace KZ::bhop;

	CConVarRef<f32> bhopStopSpeed("sv_stopspeed");

	// Initial Auto rules for activation on the BHop canary. Collisions, gravity
	// and ground movement still run in Source 2.
	class BhopMode final : public KZVanillaModeService
	{
	public:
		BhopMode(KZPlayer *player, int rate) : KZVanillaModeService(player), rate(rate), grid(rate), groundRules(GroundRulesForTickrate(rate)) {}

		const char *GetModeName() override { return this->GetModeShortName(); }
		const char *GetModeShortName() override { return ModeForTickrate(this->rate); }
		DistanceTier GetDistanceTier(JumpType, f32, f32) override { return DistanceTier_None; }

		const CVValue_t *GetModeConVarValues() override
		{
			static const auto makeValues = [](GroundRules ground) {
				return std::array<CVValue_t, MODECVAR_COUNT> {
					ground.accelerate, // sv_accelerate
					ground.useWeaponAcceleration, // sv_accelerate_use_weapon_speed
					1000.0f, // sv_airaccelerate
					AirWishspeedCap, // sv_air_max_wishspeed
					true, // sv_autobunnyhopping
					0.0f, // sv_bounce
					true, // sv_enablebunnyhopping
					ground.friction, // sv_friction
					800.0f, // sv_gravity
					301.993377411f, // sv_jump_impulse
					false, // sv_jump_precision_enable
					0.0f, // sv_jump_spam_penalty_time
					-0.707f, // sv_ladder_angle
					0.2f, // sv_ladder_dampen
					0.78f, // sv_ladder_scale_speed
					GroundRules::RunSpeed, // sv_maxspeed
					3500.0f, // sv_maxvelocity
					0.0f, // sv_staminajumpcost
					0.0f, // sv_staminalandcost
					0.0f, // sv_staminamax
					60.0f, // sv_staminarecoveryrate
					0.7f, // sv_standable_normal
					64.0f, // sv_step_move_vel_min
					0.4f, // sv_timebetweenducks
					0.7f, // sv_walkable_normal
					10.0f, // sv_wateraccelerate
					1.0f, // sv_waterfriction
					0.9f, // sv_water_slow_amount
					0, // mp_solid_teammates
					0, // mp_solid_enemies
					false, // sv_subtick_movement_view_angles
					true, // sv_legacy_jump
					0.0078125f // sv_bhop_time_window
				};
			};
			static const auto css = makeValues(GroundRulesForTickrate(100));
			static const auto go = makeValues(GroundRulesForTickrate(128));
			return (this->rate == 100 ? css : go).data();
		}

		void Init() override
		{
			KZVanillaModeService::Init();
			if (this->player->GetClient() && !this->player->IsFakeClient() && bhopStopSpeed.IsValidRef()
				&& bhopStopSpeed.IsConVarDataAvailable())
			{
				const CVValue_t value {this->groundRules.stopSpeed};
				utils::SendConVarValue(this->player->GetPlayerSlot(), bhopStopSpeed, &value);
			}
		}

		void OnPlayerMove() override
		{
			if (this->player->IsFakeClient() || !this->IsWalkingDry())
			{
				this->groundPrestrafe.Clear();
				KZVanillaModeService::OnPlayerMove();
				return;
			}

			this->UpdateGroundPrestrafe();
			// Set the ceiling before native gait modifiers. Air keeps the base
			// wishspeed and the existing per-window acceleration budget.
			auto *move = this->player->currentMoveData;
			if (move->m_flMaxSpeed > 0.0f)
			{
				move->m_flMaxSpeed = GroundRules::RunSpeed + (this->IsWalkingOnGround() ? this->groundPrestrafe.Gain() : 0.0f);
			}
		}

		void OnWalkMove() override
		{
			this->walkingForPrestrafe = !this->player->IsFakeClient() && this->IsWalkingOnGround()
				&& this->player->currentMoveData->m_vecVelocity.Length2D() <= GroundPrestrafe::Cap;
		}

		void OnWalkMovePost() override
		{
			if (!std::exchange(this->walkingForPrestrafe, false) || !this->IsWalkingOnGround())
			{
				return;
			}
			auto &velocity = this->player->currentMoveData->m_vecVelocity;
			const float speed = velocity.Length2D();
			if (speed > GroundPrestrafe::Cap)
			{
				const float scale = GroundPrestrafe::Cap / speed;
				velocity.x *= scale;
				velocity.y *= scale;
			}
		}

		void OnFriction() override
		{
			if (this->player->IsFakeClient() || !this->IsWalkingOnGround() || !bhopStopSpeed.IsValidRef()
				|| !bhopStopSpeed.IsConVarDataAvailable())
			{
				return;
			}

			// Other modes use the server value. Scope the override to this
			// native call without invoking callbacks or replicating to others.
			this->stopSpeedValue = bhopStopSpeed.GetConVarData()->Value(-1);
			this->savedStopSpeed = std::exchange(this->stopSpeedValue->m_fl32Value, this->groundRules.stopSpeed);
		}

		void OnFrictionPost() override
		{
			if (auto *value = std::exchange(this->stopSpeedValue, nullptr))
			{
				value->m_fl32Value = this->savedStopSpeed;
			}
		}

		// Preserve the native swept trigger path, including timer contacts between ticks.
		bool OnTriggerStartTouch(CBaseTrigger *) override { return true; }
		bool OnTriggerTouch(CBaseTrigger *) override { return true; }
		bool OnTriggerEndTouch(CBaseTrigger *) override { return true; }
		bool CanTouchTimerZone() override { return true; }

		void Cleanup() override
		{
			this->player->triggerService->FinishGapPushContacts(true);
			this->OnFrictionPost();
			if (this->player->GetClient() && !this->player->IsFakeClient() && bhopStopSpeed.IsValidRef()
				&& bhopStopSpeed.IsConVarDataAvailable())
			{
				const CVValue_t value {bhopStopSpeed.Get()};
				utils::SendConVarValue(this->player->GetPlayerSlot(), bhopStopSpeed, &value);
			}
			auto *movement = this->player->GetMoveServices();
			if (movement && !this->player->IsFakeClient())
			{
				for (size_t i = 0; i < this->slots.size(); ++i)
				{
					if (this->slots[i] != 0.0f && this->slots[i] == movement->m_arrForceSubtickMoveWhen[i])
					{
						movement->SetForcedSubtickMove(i, 0.0f);
					}
				}
			}
		}

		void OnPhysicsSimulate() override { this->Schedule(false); }
		void OnPhysicsSimulatePost() override
		{
			this->rngfix.RestoreTelehop(*this->player);
			this->Schedule(true);
		}

		void OnProcessMovement() override
		{
			this->rngfix.ClearMove();
			if (this->ssj.Last().jump && !this->HasSsjPawn())
			{
				this->ResetSsj();
			}
		}

		void OnProcessMovementPost() override
		{
			KZVanillaModeService::OnProcessMovementPost();
			this->rngfix.RestoreTelehop(*this->player);
		}

		void OnAirMove() override
		{
			// A grounded PlayerMove can take off and enter AirMove in the same segment.
			auto *move = this->player->currentMoveData;
			if (!this->player->IsFakeClient() && this->IsWalkingDry() && move->m_flMaxSpeed > GroundRules::RunSpeed)
			{
				move->m_flMaxSpeed = GroundRules::RunSpeed;
			}
			this->player->triggerService->ApplyMissedLandingPush();
			KZVanillaModeService::OnAirMove();
		}

		void OnAirMovePost() override
		{
			KZVanillaModeService::OnAirMovePost();
			if (this->ssj.Last().jump)
			{
				const auto segment = this->GetSegment();
				if (segment.valid)
				{
					const auto window = this->grid.Window(segment.tick, segment.start);
					// Count coasting only if this whole window lacks an air budget.
					this->ssj.Coast(window);
				}
			}
		}

		void OnTryPlayerMove(Vector *firstDest, trace_t *firstTrace, bool *surfing) override
		{
			if (this->airMoving)
			{
				this->rngfix.BeforeAirMove(*this->player, firstDest != nullptr, firstTrace != nullptr);
			}
			KZVanillaModeService::OnTryPlayerMove(firstDest, firstTrace, surfing);
		}

		void OnTryPlayerMovePost(Vector *firstDest, trace_t *firstTrace, bool *surfing) override
		{
			if (this->airMoving)
			{
				this->rngfix.AfterAirMove(*this->player);
			}
			this->ApplyAirTriggerPath(this->rngfix.Current(*this->player));
		}

		void Reset() override
		{
			KZVanillaModeService::Reset();
			this->rngfix.Reset();
			this->ResetSsj();
			this->groundPrestrafe.Clear();
			this->walkingForPrestrafe = false;
			this->landingGate.Clear();
			this->airYaw.Clear();
			this->withinWalkStep = false;
		}

		void OnSetupMove(PlayerCommand *command) override
		{
			auto *pawn = this->player->GetPlayerPawn();
			if (!pawn || this->player->IsFakeClient())
			{
				return;
			}

			if (this->yawPawn != pawn->GetRefEHandle())
			{
				this->yawPawn = pawn->GetRefEHandle();
				this->lastConsumedAngleChange = 0;
				this->airYaw.Clear();
			}

			const auto &base = command->base();
			const u32 consumed = base.consumed_server_angle_changes();
			bool serverAngleChange = consumed != this->lastConsumedAngleChange;
			this->lastConsumedAngleChange = consumed;
			CSchemaCollection<ViewAngleServerChange_t> changes = pawn->m_ServerViewAngleChanges();
			for (i32 i = 0; i < changes.Count() && !serverAngleChange; ++i)
			{
				auto *change = changes.Element(i);
				serverAngleChange = change && change->nIndex() > consumed;
			}

			const auto tick = static_cast<i64>(g_pKZUtils->GetServerGlobals()->tickcount) - 1;
			bool transition = false;
			const bool trace = this->commandTraceRemaining > 0;
			int yawSteps = 0, pitchSteps = 0, historyAngles = 0;
			constexpr u64 axes = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;
			for (const auto &step : base.subtick_moves())
			{
				transition |= (step.button() & axes) || step.analog_forward_delta() != 0.0f || step.analog_left_delta() != 0.0f;
				if (trace)
				{
					yawSteps += step.yaw_delta() != 0.0f;
					pitchSteps += step.pitch_delta() != 0.0f;
				}
			}
			if (trace)
			{
				--this->commandTraceRemaining;
				for (const auto &entry : command->input_history())
				{
					historyAngles += entry.has_view_angles();
				}
				this->player->PrintConsole(false, false,
					"[bhop] command tick=%lld cmd=%d yaw=%.4f move=(%.3f %.3f) change=%d forced=%d "
					"subtick_yaw=%d subtick_pitch=%d history=%d history_angles=%d\n",
					static_cast<long long>(tick), command->cmdNum, base.viewangles().y(), base.forwardmove(), base.leftmove(),
					transition, serverAngleChange, yawSteps, pitchSteps, command->input_history_size(), historyAngles);
				for (const auto &step : base.subtick_moves())
				{
					if (step.yaw_delta() != 0.0f || step.pitch_delta() != 0.0f)
					{
						this->player->PrintConsole(false, false, "[bhop] angle_step cmd=%d fraction=%.5f button=%llu yaw=%.4f pitch=%.4f\n",
							command->cmdNum, step.when(), static_cast<unsigned long long>(step.button()), step.yaw_delta(), step.pitch_delta());
					}
				}
				if (historyAngles > 0)
				{
					const auto &first = command->input_history(0);
					const auto &last = command->input_history(command->input_history_size() - 1);
					this->player->PrintConsole(false, false,
						"[bhop] history cmd=%d player=(%d %.5f %.4f .. %d %.5f %.4f) attacks=(%d %d)\n", command->cmdNum,
						first.player_tick_count(), first.player_tick_fraction(), first.view_angles().y(), last.player_tick_count(),
						last.player_tick_fraction(), last.view_angles().y(), command->attack1_start_history_index(),
						command->attack2_start_history_index());
				}
			}
			if (serverAngleChange || !base.has_viewangles())
			{
				this->airYaw.Clear();
				return;
			}
			this->airYaw.Observe({command->cmdNum, tick, base.viewangles().y(), base.forwardmove(), base.leftmove(), transition});
		}

		void OnFullWalkMove(bool &) override
		{
			const auto segment = this->GetSegment();
			this->rngfix.BeginMove(*this->player, segment);
			this->withinWalkStep = segment.valid;
			if (segment.valid)
			{
				this->groundBeforeStep = this->player->GetPlayerPawn()->m_fFlags() & FL_ONGROUND;
				++this->segments;
				this->alignedStarts += this->grid.IsBoundary(segment.tick, segment.start);
				this->crossedBoundaries += this->grid.BoundariesInside(segment.tick, segment.start, segment.end);
				this->observedTime += segment.dt;
			}
			else if (!this->player->IsFakeClient())
			{
				++this->invalidSegments;
			}
		}

		void OnAirAccelerate(Vector &wishdir, f32 &wishspeed, f32 &acceleration) override
		{
			const auto segment = this->GetSegment();
			if (!segment.valid)
			{
				return;
			}
			const auto window = this->grid.Window(segment.tick, segment.start);
			if (window <= this->lastAirWindow)
			{
				// Input and mandatory world cuts can subdivide a physics window.
				// Only its first air call owns the acceleration budget.
				acceleration = 0.0f;
				++this->skippedAirCalls;
				return;
			}
			if (this->lastAirWindow >= 0 && window > this->lastAirWindow + 1)
			{
				++this->airGaps;
			}
			this->lastAirWindow = window;
			acceleration *= (1.0f / this->rate) / segment.dt;
			++this->airBudgets;
			const auto *move = this->player->currentMoveData;
			const f32 yaw = move->m_vecViewAngles.y;
			const f32 correction = this->airYaw.Correction(this->grid, window, segment.tick, yaw);
			if (correction != 0.0f)
			{
				const f32 radians = DEG2RAD(correction);
				const f32 cosine = cosf(radians);
				const f32 sine = sinf(radians);
				const f32 x = wishdir.x;
				wishdir.x = x * cosine - wishdir.y * sine;
				wishdir.y = x * sine + wishdir.y * cosine;
			}
			if (this->ssj.Last().jump)
			{
				const float projection = move->m_vecVelocity.x * wishdir.x + move->m_vecVelocity.y * wishdir.y;
				const float speed = std::hypot(move->m_vecVelocity.x, move->m_vecVelocity.y);
				this->ssj.Sample(window, wishspeed, projection, move->m_flForwardMove, move->m_flSideMove,
					speed, yaw + correction);
			}
			if (this->traceRemaining > 0)
			{
				this->player->PrintConsole(false, false,
					"[bhop] air tick=%lld window=%lld yaw=%.4f correction=%.4f wish=(%.4f %.4f)\n",
					static_cast<long long>(segment.tick), static_cast<long long>(window), yaw, correction, wishdir.x, wishdir.y);
			}
		}

		void OnCheckJumpButtonLegacy() override
		{
			const auto segment = this->GetSegment();
			auto *pawn = this->player->GetPlayerPawn();
			const bool landingGround = segment.valid && pawn && this->landingPawn == pawn->GetRefEHandle() && this->IsWalkingOnGround();
			const bool jumpHeld = landingGround && this->player->IsButtonPressed(IN_JUMP, true);
			const auto check = this->landingGate.Check(this->grid, segment, landingGround, jumpHeld);
			if (check != JumpCheck::Suppress)
			{
				this->offGridLandingChecks += check == JumpCheck::FreshLanding && !this->grid.IsBoundary(segment.tick, segment.start);
				return;
			}
			auto &buttons = this->player->GetMoveServices()->m_nButtons();
			for (size_t i = 0; i < this->jumpButtons.size(); ++i)
			{
				this->jumpButtons[i] = buttons.m_pButtonStates[i] & IN_JUMP;
				buttons.m_pButtonStates[i] &= ~IN_JUMP;
			}
			this->restoreJump = true;
			++this->gatedJumpCalls;
		}

		void OnCheckJumpButtonLegacyPost() override
		{
			if (!this->restoreJump)
			{
				return;
			}
			auto &buttons = this->player->GetMoveServices()->m_nButtons();
			for (size_t i = 0; i < this->jumpButtons.size(); ++i)
			{
				buttons.m_pButtonStates[i] = (buttons.m_pButtonStates[i] & ~IN_JUMP) | this->jumpButtons[i];
			}
			this->restoreJump = false;
		}

		void OnFullWalkMovePost(bool) override
		{
			this->withinWalkStep = false;
			if (this->traceRemaining <= 0)
			{
				return;
			}
			const auto segment = this->GetSegment();
			const auto *move = this->player->currentMoveData;
			if (!segment.valid || !move)
			{
				return;
			}
			--this->traceRemaining;
			const auto &pos = move->m_vecAbsOrigin;
			const auto &vel = move->m_vecVelocity;
			this->player->PrintConsole(false, false,
				"[bhop] tick=%lld move_tick=%d start=%.5f end=%.5f dt=%.6f ground_pre=%d ground_post=%d "
				"pos=(%.3f %.3f %.3f) vel=(%.3f %.3f %.3f) max_speed=%.3f move=(%.3f %.3f)\n",
				static_cast<long long>(segment.tick), move->m_nTickCount, segment.start, segment.end, segment.dt, this->groundBeforeStep,
				!!(this->player->GetPlayerPawn()->m_fFlags() & FL_ONGROUND), pos.x, pos.y, pos.z, vel.x, vel.y, vel.z, move->m_flMaxSpeed, move->m_flForwardMove, move->m_flSideMove);
		}

		void OnStartTouchGround() override
		{
			this->DiscardSsjStartZoneTakeoff();
			// CategorizePosition confirmed contact inside this walk step. Suppressing
			// the held input at its seam would run ground movement before the next grid mark.
			if (this->withinWalkStep && this->IsWalkingOnGround() && !this->player->processingDuck)
			{
				const auto segment = this->GetSegment();
				this->landingGate.RecordLanding(segment, this->player->IsButtonPressed(IN_JUMP, true));
				this->landingPawn = this->player->GetPlayerPawn()->GetRefEHandle();
				if (segment.valid && this->ssj.Last().jump)
				{
					this->ssjLanding = Grid::ObservedTime(segment.tick, segment.end);
				}
			}
			if (!this->rngfix.Land(*this->player))
			{
				KZVanillaModeService::OnStartTouchGround();
			}
		}

		void OnStopTouchGround() override
		{
			this->landingGate.Clear();
			if (!this->player->IsFakeClient() && this->player->jumped)
			{
				++this->takeoffs;
				const auto segment = this->GetSegment();
				if (segment.valid && this->IsWalkingDry() && !this->player->takeoffFromLadder)
				{
					this->RecordSsjTakeoff(segment);
				}
				else
				{
					this->ResetSsj();
				}
				if (segment.valid && this->traceRemaining > 0)
				{
					this->player->PrintConsole(false, false,
						"[bhop] takeoff tick=%lld start=%.5f held=%d native_perf=%d speed=%.3f\n",
						static_cast<long long>(segment.tick), segment.start, this->player->IsButtonPressed(IN_JUMP, true),
						this->player->IsPerfing(true), this->player->takeoffVelocity.Length2D());
				}
			}
			else
			{
				this->ResetSsj();
			}
		}

		void OnTeleport(const Vector *position, const QAngle *angles, const Vector *velocity) override
		{
			this->rngfix.Teleport(*this->player, position, velocity);
			if (position || angles || velocity)
			{
				this->airYaw.Clear();
			}
			if (position || velocity)
			{
				this->ResetSsj();
				this->groundPrestrafe.Clear();
				this->walkingForPrestrafe = false;
			}
			if (position)
			{
				this->landingGate.Clear();
				this->withinWalkStep = false;
			}
			KZVanillaModeService::OnTeleport(position, angles, velocity);
		}

		void OnChangeMoveType(MoveType_t) override
		{
			this->rngfix.Reset();
			this->ResetSsj();
			this->groundPrestrafe.Clear();
			this->walkingForPrestrafe = false;
			this->landingGate.Clear();
			this->airYaw.Clear();
			this->withinWalkStep = false;
		}

		void ResetSsj()
		{
			this->ssj.Reset();
			this->ssjLanding = -1.0;
			this->DiscardSsjStartZoneTakeoff();
		}

		void DiscardSsjStartZoneTakeoff()
		{
			this->ssjStartZoneTakeoff = -1.0;
		}

		void OnSsjRunStart()
		{
			const auto takeoffTick = std::exchange(this->ssjStartZoneTakeoff, -1.0);
			if (takeoffTick >= 0.0 && this->HasSsjPawn() && SsjChatEnabled(this->player))
			{
				this->PrintSsjFirstJumpTick(this->player->timerService->GetBhopStartTick(), takeoffTick);
			}
		}

		void PrintDiagnostics(bool trace)
		{
			if (trace)
			{
				this->traceRemaining = this->commandTraceRemaining = 128;
			}
			this->player->PrintConsole(false, false,
				"[bhop] profile=%d world_hz=64 segments=%llu grid_starts=%llu crossed_boundaries=%llu "
				"bad_segments=%llu scheduled=%llu full_slots=%llu simulated_s=%.6f air_budgets=%llu "
				"extra_air_calls=%llu air_gaps=%llu gated_jump_calls=%llu off_grid_landing_checks=%llu takeoffs=%llu\n",
				this->rate, this->segments, this->alignedStarts, this->crossedBoundaries, this->invalidSegments,
				this->scheduled, this->slotsFull, this->observedTime, this->airBudgets, this->skippedAirCalls,
				this->airGaps, this->gatedJumpCalls, this->offGridLandingChecks, this->takeoffs);
			this->rngfix.Print(*this->player);
		}

	private:
		bool HasSsjPawn()
		{
			auto *pawn = this->player->GetPlayerPawn();
			return pawn && this->player->IsAlive() && this->ssjPawn == pawn->GetRefEHandle();
		}

		void RecordSsjTakeoff(const MovementSegment &segment)
		{
			const float speed = this->player->takeoffVelocity.Length2D();
			if (!SsjChatEnabled(this->player) || !std::isfinite(speed))
			{
				this->ResetSsj();
				return;
			}
			this->ssjPawn = this->player->GetPlayerPawn()->GetRefEHandle();
			const double landing = std::exchange(this->ssjLanding, -1.0);
			const double takeoffTick = segment.tick + segment.start;
			const bool chained = SsjLinkedTakeoff(landing, Grid::ObservedTime(segment.tick, segment.start));
			const auto &jump = this->ssj.Takeoff(speed, chained);
			auto *timer = this->player->timerService;
			const double startTick = timer->GetBhopStartTick();
			if (jump.jump == 1)
			{
				this->PrintSsj("BHOP - SSJ Prespeed", jump.speed);
			}
			const bool running = timer->GetTimerRunning() && startTick >= 0.0;
			if (!running)
			{
				this->ssjStartZoneTakeoff = takeoffTick;
			}
			else if (startTick != this->ssjFirstJumpRun)
			{
				this->PrintSsjFirstJumpTick(startTick, takeoffTick);
			}
			if (jump.jump >= 2)
			{
				const double elapsed = running ? std::max(0.0, ElapsedSeconds(startTick, takeoffTick)) : 0.0;
				const auto time = utils::FormatTime(elapsed);
				this->PrintSsj("BHOP - SSJ Jump", jump.jump, jump.speed, SsjGainColor(jump.gain), jump.gain, jump.sync,
					jump.strafes, SsjScoreColor(jump.strafeScore), jump.strafeScore, time.Get());
			}
		}

		void PrintSsjFirstJumpTick(double startTick, double takeoffTick)
		{
			this->ssjFirstJumpRun = startTick;
			this->PrintSsj("BHOP - SSJ First Jump Tick", SsjFirstJumpTick(ElapsedSeconds(startTick, takeoffTick), this->rate));
		}

		template<typename... Args>
		void PrintSsj(const char *phrase, Args &&...args)
		{
			const auto text = this->player->languageService->PrepareMessage(phrase, args...);
			this->player->PrintChat(false, false, " %s", text.c_str());
		}

		MovementSegment GetSegment() const
		{
			const auto *move = this->player->currentMoveData;
			if (!move || this->player->IsFakeClient() || !this->player->processingMovement)
			{
				return {};
			}
			const auto *globals = g_pKZUtils->GetGlobals();
			const auto tick = static_cast<i64>(g_pKZUtils->GetServerGlobals()->tickcount) - 1;
			const auto start = move->m_flSubtickStartFraction;
			const auto end = move->m_flSubtickEndFraction;
			const auto dt = globals->frametime;
			const bool valid = tick >= 0 && dt > 0.0f && start >= 0.0f && end <= 1.0001f && end > start
				&& fabs((end - start) * ENGINE_FIXED_TICK_INTERVAL - dt) < 0.0001f;
			return {tick, start, end, dt, valid};
		}

		void UpdateGroundPrestrafe()
		{
			if (KZ::style::HasNopre(this->player))
			{
				this->groundPrestrafe.Clear();
				return;
			}
			const auto segment = this->GetSegment();
			if (!segment.valid)
			{
				return;
			}
			const auto *move = this->player->currentMoveData;
			const float speed = move->m_vecVelocity.Length2D();
			float angle = 0.0f;
			if (speed > 0.0f && (move->m_flForwardMove != 0.0f || move->m_flSideMove != 0.0f))
			{
				const auto &velocity = move->m_vecVelocity;
				constexpr float radiansToDegrees = 57.29577951308232f;
				const float wishYaw = move->m_vecViewAngles.y + radiansToDegrees * std::atan2(move->m_flSideMove, move->m_flForwardMove);
				const float velocityYaw = radiansToDegrees * std::atan2(velocity.y, velocity.x);
				angle = std::remainder(wishYaw - velocityYaw, 360.0f);
			}
			const bool outsideLandingGrace = this->player->landingTime + 0.25f < g_pKZUtils->GetGlobals()->curtime;
			this->groundPrestrafe.Update(Grid::ObservedTime(segment.tick, segment.start), segment.dt, angle, speed,
				this->IsWalkingOnGround(), outsideLandingGrace);
		}

		bool IsWalkingDry()
		{
			return this->player->IsAlive() && this->player->GetMoveType() == MOVETYPE_WALK
				&& this->player->GetPlayerPawn()->m_flWaterLevel() <= 0.5f;
		}

		bool IsWalkingOnGround()
		{
			return this->IsWalkingDry() && (this->player->GetPlayerPawn()->m_fFlags() & FL_ONGROUND);
		}

		void Schedule(bool network)
		{
			auto *movement = this->player->GetMoveServices();
			if (!movement || this->player->IsFakeClient() || !this->player->IsAlive())
			{
				return;
			}
			const auto tick = static_cast<i64>(g_pKZUtils->GetServerGlobals()->tickcount);
			const auto firstTick = network ? tick : tick - 1;
			const auto expired = firstTick * ENGINE_FIXED_TICK_INTERVAL;
			const auto upper = (firstTick + (network ? 8 : 1)) * UnitsPerWorldTick;
			for (auto mark = this->grid.NextAfter(firstTick * UnitsPerWorldTick); mark < upper; mark += this->grid.step)
			{
				if (mark % UnitsPerWorldTick == 0)
				{
					continue; // the engine already ends a step here
				}
				const auto when = Grid::Deadline(mark);
				int freeSlot = -1;
				bool exists = false;
				for (size_t i = 0; i < this->slots.size(); ++i)
				{
					const f32 existing = movement->m_arrForceSubtickMoveWhen[i];
					exists |= fabs(existing - when) < 0.0001f;
					if (existing <= expired && freeSlot < 0)
					{
						freeSlot = i;
					}
				}
				if (exists)
				{
					continue;
				}
				if (freeSlot < 0)
				{
					if (!network)
					{
						++this->slotsFull;
					}
					break;
				}
				movement->SetForcedSubtickMove(freeSlot, when, network);
				this->slots[freeSlot] = when;
				++this->scheduled;
			}
		}

		const int rate;
		const Grid grid;
		const GroundRules groundRules;
		CVValue_t *stopSpeedValue = nullptr;
		f32 savedStopSpeed = 0.0f;
		LandingJumpGate landingGate;
		GroundPrestrafe groundPrestrafe;
		bool walkingForPrestrafe = false;
		BhopRngFix rngfix;
		AirYawSamples airYaw;
		SsjSeries ssj;
		CEntityHandle ssjPawn {};
		double ssjLanding = -1.0;
		double ssjFirstJumpRun = -1.0;
		double ssjStartZoneTakeoff = -1.0;
		CEntityHandle yawPawn {};
		u32 lastConsumedAngleChange = 0;
		CEntityHandle landingPawn {};
		bool withinWalkStep = false;
		bool groundBeforeStep = false;
		std::array<f32, 4> slots {};
		std::array<u64, 3> jumpButtons {};
		bool restoreJump = false;
		i64 lastAirWindow = -1;
		u64 segments = 0, alignedStarts = 0, crossedBoundaries = 0, invalidSegments = 0, scheduled = 0, slotsFull = 0;
		u64 airBudgets = 0, skippedAirCalls = 0, airGaps = 0, gatedJumpCalls = 0, offGridLandingChecks = 0, takeoffs = 0;
		f64 observedTime = 0.0;
		int traceRemaining = 0, commandTraceRemaining = 0;
	};
}

bool KZ::bhop::Enabled()
{
	return KZOptionService::GetOptionInt("bhopEnabled", 0) == 1;
}

int KZ::bhop::DefaultTickrate()
{
	return KZOptionService::GetOptionInt("bhopDefaultTickrate", 128) == 100 ? 100 : 128;
}

int KZ::bhop::PlayerTickrate(KZPlayer *player)
{
	return player && player->modeService ? TickrateForMode(player->modeService->GetModeShortName()) : 0;
}

double KZ::bhop::SimulationTick(KZPlayer *player)
{
	const auto *world = g_pKZUtils->GetServerGlobals();
	const auto *movement = g_pKZUtils->GetGlobals();
	if (player->processingMovement && player->currentMoveData)
	{
		const f32 end = player->currentMoveData->m_flSubtickEndFraction;
		if (end > 0.0f && end <= 1.0f && movement->frametime > 0.0f)
		{
			return static_cast<double>(world->tickcount) - 1.0 + end;
		}
	}
	return world->tickcount;
}

void KZ::bhop::RegisterModes()
{
	if (!Enabled())
	{
		return;
	}
	g_pKZModeManager->RegisterMode(g_PLID, Mode100, Mode100, [](KZPlayer *p) -> KZModeService * { return new BhopMode(p, 100); });
	g_pKZModeManager->RegisterMode(g_PLID, Mode128, Mode128, [](KZPlayer *p) -> KZModeService * { return new BhopMode(p, 128); });
	KZ_LOG_INFO(LogChannel::Mode, "[bhop] enabled default=%d world_hz=64 validation=canary\n", DefaultTickrate());
}

namespace
{
	struct TickrateMenu
	{
		MenuHandle handle {};
		CPlayerUserId user {-1};
		TickrateConfirmation confirmation;
	};

	TickrateMenu g_tickrateMenus[MAXPLAYERS + 1];

	TickrateMenu &MenuState(KZPlayer *player)
	{
		auto &state = g_tickrateMenus[player->GetPlayerSlot().Get()];
		const auto user = player->GetClient()->GetUserID();
		if (state.user != user)
		{
			state.user = user;
			state.confirmation.Clear();
		}
		return state;
	}

	void RefreshTickrateMenu(KZPlayer *player, const TickrateMenu &state);

	f64 RefreshExpiredTickrateMenu(int slot, MenuHandle handle)
	{
		const auto &state = g_tickrateMenus[slot];
		if (state.handle == handle)
		{
			auto *player = g_pKZPlayerManager->ToPlayer(CPlayerSlot(slot));
			if (player && player->GetClient() && player->GetClient()->GetUserID() == state.user)
			{
				RefreshTickrateMenu(player, state);
			}
		}
		return 0.0;
	}

	void ChangeTickrate(KZPlayer *player, int rate)
	{
		auto &state = MenuState(player);
		if (PlayerTickrate(player) == rate)
		{
			state.confirmation.Clear();
			return;
		}
		if (player->pracService->IsInPrac())
		{
			player->languageService->PrintChat(true, false, "BHOP - Leave Practice");
			return;
		}
		const auto *course = player->timerService->GetCourse();
		const bool running = player->timerService->GetTimerRunning();
		if (running)
		{
			if (!course || !course->hasStartPosition)
			{
				player->languageService->PrintChat(true, false, "BHOP - Start Unavailable");
				return;
			}
			const auto *globals = g_pKZUtils->GetServerGlobals();
			const auto start = player->timerService->GetBhopStartTick();
			const bool armed = state.confirmation.Pending(rate, start, globals->realtime);
			if (!state.confirmation.Select(rate, start, globals->realtime, globals->tickcount))
			{
				if (!armed)
				{
					StartTimer<int, MenuHandle>(RefreshExpiredTickrateMenu, player->GetPlayerSlot().Get(), state.handle,
						TickrateConfirmation::Timeout, false, true);
				}
				return;
			}
			player->savedRunService->InvalidateCurrent("bhop_tickrate");
		}

		state.confirmation.Clear();
		if (g_pKZModeManager->SwitchToMode(player, ModeForTickrate(rate), true, false, false))
		{
			player->optionService->SetPreferenceInt("bhopTickrate", rate);
			if (running)
			{
				KZ::misc::TeleportToCourse(player, course, false);
			}
			player->languageService->PrintChat(true, false, "BHOP - Tickrate Selected", rate);
		}
	}

	void RefreshTickrateMenu(KZPlayer *player, const TickrateMenu &state)
	{
		if (!g_pMenus || state.handle == kInvalidMenuHandle || g_pMenus->GetActiveMenu(player->GetPlayerSlot().Get()) != state.handle)
		{
			return;
		}
		const int current = PlayerTickrate(player);
		const char *lang = player->languageService->GetLanguage();
		const auto now = g_pKZUtils->GetServerGlobals()->realtime;
		const bool awaiting = player->timerService->GetTimerRunning()
			&& state.confirmation.Pending(state.confirmation.rate, player->timerService->GetBhopStartTick(), now);
		const auto title = awaiting ? KZLanguageService::PrepareMessageWithLang(lang, "BHOP - Confirm Tickrate")
			: KZLanguageService::PrepareMessageWithLang(lang, "BHOP - Tickrate Menu", current);
		g_pMenus->SetTitle(state.handle, title.c_str());
		for (int item = 0; item < 2; ++item)
		{
			const int rate = item == 0 ? 100 : 128;
			const bool confirming = awaiting && state.confirmation.rate == rate;
			const auto text = confirming ? KZLanguageService::PrepareMessageWithLang(lang, "BHOP - Stop and Switch", rate) : std::to_string(rate);
			g_pMenus->SetItemText(state.handle, item, text.c_str());
			g_pMenus->SetItemDisabled(state.handle, item, rate == current);
		}
	}

	void OnTickrateSelected(MenuHandle handle, int slot, int item)
	{
		if (!g_pMenus || slot < 0 || slot > MAXPLAYERS || g_pMenus->GetActiveMenu(slot) != handle)
		{
			return;
		}
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(CPlayerSlot(slot));
		const auto &state = g_tickrateMenus[slot];
		if (!player || !player->GetClient() || state.handle != handle || state.user != player->GetClient()->GetUserID())
		{
			return;
		}
		const char *info = g_pMenus->GetItemInfo(handle, item);
		if (const int rate = info ? ParseTickrate(info) : 0)
		{
			ChangeTickrate(player, rate);
			RefreshTickrateMenu(player, state);
		}
	}
}

void KZ::bhop::CleanupMenus()
{
	if (!g_pMenus)
	{
		return;
	}
	for (auto &state : g_tickrateMenus)
	{
		if (state.handle != kInvalidMenuHandle)
		{
			g_pMenus->DestroyMenu(state.handle);
			state.handle = kInvalidMenuHandle;
		}
	}
}

namespace
{
	void OpenTickrateMenu(KZPlayer *player)
	{
		const int current = PlayerTickrate(player);
		if (!current || !player->GetClient())
		{
			return;
		}
		if (!g_pMenus)
		{
			player->languageService->PrintChat(true, false, "BHOP - Tickrate Unavailable");
			return;
		}
		auto &state = MenuState(player);
		if (state.handle != kInvalidMenuHandle)
		{
			g_pMenus->DestroyMenu(state.handle);
		}
		const char *lang = player->languageService->GetLanguage();
		const auto title = KZLanguageService::PrepareMessageWithLang(lang, "BHOP - Tickrate Menu", current);
		state.handle = g_pMenus->CreateMenu(MenuType::Html, title.c_str(), &OnTickrateSelected);
		if (state.handle == kInvalidMenuHandle)
		{
			player->languageService->PrintChat(true, false, "BHOP - Tickrate Unavailable");
			return;
		}
		g_pMenus->AddItem(state.handle, "100", "100", current == 100);
		g_pMenus->AddItem(state.handle, "128", "128", current == 128);
		state.confirmation.Clear();
		g_pMenus->SetCloseOnSelect(state.handle, false);
		g_pMenus->SetMenuKey(state.handle, MenuNavAction::Select, MenuButton::Use);
		g_pMenus->SetMenuEndCallback(state.handle, [](MenuHandle handle, int slot, MenuEndReason) {
			if (slot >= 0 && slot <= MAXPLAYERS && g_tickrateMenus[slot].handle == handle)
			{
				g_tickrateMenus[slot].confirmation.Clear();
			}
		});
		g_pMenus->DisplayMenu(state.handle, player->GetPlayerSlot().Get(), 0);
		RefreshTickrateMenu(player, state);
	}
}

void KZ::bhop::SelectOptionsTickrate(KZPlayer *player, int rate)
{
	if (!Enabled() || !player || !player->GetClient() || (rate != 100 && rate != 128) || PlayerTickrate(player) == rate)
	{
		return;
	}
	if (!player->timerService->GetTimerRunning() || player->pracService->IsInPrac())
	{
		ChangeTickrate(player, rate);
		return;
	}
	// The tickrate picker binds both confirmation presses to the same run and menu session.
	if (g_pMenus)
	{
		player->hudService->CloseLayoutMenu();
	}
	OpenTickrateMenu(player);
}

SCMD(kz_tickrate, SCFL_MODESTYLE)
{
	OpenTickrateMenu(g_pKZPlayerManager->ToPlayer(controller));
	return true;
}

SCMD(kz_bhopdiag, SCFL_MODESTYLE)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	if (PlayerTickrate(player))
	{
		static_cast<BhopMode *>(player->modeService)->PrintDiagnostics(KZ_STREQI(args->Arg(1), "trace"));
	}
	return true;
}

bool KZ::bhop::SsjChatEnabled(KZPlayer *player)
{
	return SsjChatPreferenceEnabled(player->optionService->GetPreferenceInt(SsjPreference));
}

void KZ::bhop::SetSsjChatEnabled(KZPlayer *player, bool enabled)
{
	if (!PlayerTickrate(player))
	{
		return;
	}
	const bool previous = SsjChatEnabled(player);
	player->optionService->SetPreferenceInt(SsjPreference, enabled ? 1 : 0);
	if (previous != enabled)
	{
		static_cast<BhopMode *>(player->modeService)->ResetSsj();
	}
}


void KZ::bhop::NotifySsjStartZoneEnter(KZPlayer *player)
{
	if (PlayerTickrate(player))
	{
		static_cast<BhopMode *>(player->modeService)->DiscardSsjStartZoneTakeoff();
	}
}

void KZ::bhop::NotifySsjRunStart(KZPlayer *player)
{
	if (PlayerTickrate(player))
	{
		static_cast<BhopMode *>(player->modeService)->OnSsjRunStart();
	}
}
