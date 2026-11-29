#include "kz_trigger.h"
#include "utils/hooks.h"
#include "kz/checkpoint/kz_checkpoint.h"
#include "kz/jumpstats/kz_jumpstats.h"
#include "kz/language/kz_language.h"
#include "kz/mode/kz_mode.h"
#include "kz/mode/bhop_rngfix_mode.h"
#include "kz/mode/kz_bhop.h"
#include "kz/style/kz_style.h"
#include "kz/timer/kz_timer.h"
#include "kz/noclip/kz_noclip.h"
#include "utils/utils.h"
#include "sdk/navphysicsinterface.h"

#include <utility>

void KZTriggerService::Reset()
{
	this->triggerTrackers.RemoveAll();
	this->pushContacts.Clear();
	this->pushContactPawn = {};
	this->rngEndedContacts.RemoveAll();
	this->rngEndedPawn = {};
	this->rngDiscontinuity = 0;
	this->missedLandingPushes = 0;
	this->modifiers = {};
	this->lastModifiers = {};
	this->antiBhopActive = {};
	this->lastAntiBhopActive = {};
	this->lastTouchedSingleBhop = {};
	this->bhopTouchCount = {};
	this->lastTouchedSequentialBhops = {};
	this->pushEvents.RemoveAll();
}

void KZTriggerService::OnPhysicsSimulate()
{
	FOR_EACH_VEC(this->triggerTrackers, i)
	{
		CEntityHandle handle = this->triggerTrackers[i].triggerHandle;
		CBaseTrigger *trigger = dynamic_cast<CBaseTrigger *>(GameEntitySystem()->GetEntityInstance(handle));
		// The trigger mysteriously disappeared...
		if (!trigger)
		{
			const KzTrigger *kzTrigger = this->triggerTrackers[i].kzTrigger;
			if (kzTrigger)
			{
				this->OnMappingApiTriggerEndTouchPost(this->triggerTrackers[i]);
			}

			this->triggerTrackers.Remove(i);
			i--;
			continue;
		}
		this->triggerTrackers[i].touchedThisTick = false;
	}
}

void KZTriggerService::OnPhysicsSimulatePost()
{
	this->player->UpdateTriggerTouchList();
	this->TouchAll();
	this->FinishGapPushContacts();
	/*
		NOTE:
		1. To prevent multiplayer bugs, make sure that all of these cvars are part of the mode convars.
		2. The apply part is here mostly just to replicate the values to the client, with the exception of push triggers.
	*/

	if (this->modifiers.enableSlideCount > 0)
	{
		this->ApplySlide(!this->lastModifiers.enableSlideCount);
	}
	else if (this->lastModifiers.enableSlideCount > 0)
	{
		this->CancelSlide(true);
	}

	if (this->antiBhopActive)
	{
		this->modifiers.jumpFactor = 0.0f;
		this->ApplyAntiBhop(!this->lastAntiBhopActive);
	}
	else if (this->lastAntiBhopActive)
	{
		this->CancelAntiBhop(true);
	}

	this->ApplyJumpFactor(this->modifiers.jumpFactor != this->lastModifiers.jumpFactor);
	// Try to apply pushes one last time on this tick, to catch all the buttons that were not set during movement processing (attack+attack2).
	this->ApplyPushes();
	this->CleanupPushEvents();

	this->lastModifiers = this->modifiers;
	this->lastAntiBhopActive = this->antiBhopActive;
}

void KZTriggerService::OnCheckJumpButton()
{
	this->ApplyJumpFactor(false);
}

void KZTriggerService::OnProcessMovement()
{
	this->UpdateModifiersInternal();
}

void KZTriggerService::OnProcessMovementPost()
{
	// if the player isn't touching any bhop triggers on ground/a ladder, then
	// reset the singlebhop and sequential bhop state.
	if ((this->player->GetPlayerPawn()->m_fFlags & FL_ONGROUND || this->player->GetMoveType() == MOVETYPE_LADDER) && this->bhopTouchCount == 0)
	{
		this->ResetBhopState();
	}

	this->antiBhopActive = false;
	this->modifiers.jumpFactor = 1.0f;
	this->ApplyPushes();
	this->CleanupPushEvents();
}

void KZTriggerService::OnStopTouchGround()
{
	FOR_EACH_VEC(this->triggerTrackers, i)
	{
		TriggerTouchTracker tracker = this->triggerTrackers[i];
		CBaseTrigger *trigger = dynamic_cast<CBaseTrigger *>(GameEntitySystem()->GetEntityInstance(tracker.triggerHandle));
		if (!tracker.kzTrigger || !trigger)
		{
			continue;
		}
		if (!trigger->PassesTriggerFilters(this->player->GetPlayerPawn()))
		{
			continue;
		}
		if (KZ::mapapi::IsBhopTrigger(tracker.kzTrigger->type))
		{
			// set last touched triggers for single and sequential bhop.
			if (tracker.kzTrigger->type == KZTRIGGER_SEQUENTIAL_BHOP)
			{
				CEntityHandle handle = tracker.kzTrigger->entity;
				this->lastTouchedSequentialBhops.Write(handle);
			}

			// NOTE: For singlebhops, we don't care which type of bhop we last touched, because
			//  otherwise jumping back and forth between a multibhop and a singlebhop wouldn't work.
			// We only care about the most recently touched trigger!
			this->lastTouchedSingleBhop = tracker.kzTrigger->entity;
		}
		if (this->player->jumped && KZ::mapapi::IsPushTrigger(tracker.kzTrigger->type)
			&& tracker.kzTrigger->push.pushConditions & KzMapPush::KZ_PUSH_JUMP_EVENT)
		{
			this->AddPushEvent(tracker.kzTrigger);
		}
	}
}

void KZTriggerService::OnTeleport(bool positionChanged, bool velocityChanged)
{
	if (positionChanged || velocityChanged)
	{
		++this->rngDiscontinuity;
		if (this->pushContactPawn.IsValid())
		{
			for (const auto &contact : this->pushContacts.entries)
			{
				if (contact.missedPushPending)
				{
					this->TraceLandingPush("cancel-teleport", contact.handle, positionChanged ? 1 : 0);
				}
			}
			this->pushContacts.CancelMissedPushes();
		}
	}
	if (positionChanged && this->rngEndedPawn.IsValid())
	{
		this->rngEndedContacts.RemoveAll();
		this->rngEndedPawn = {};
	}
	FOR_EACH_VEC_BACK(this->pushEvents, i)
	{
		if (this->pushEvents[i].source->push.cancelOnTeleport)
		{
			this->pushEvents.Remove(i);
		}
	}
}

namespace
{
	class RngTriggerClipFilter final : public CTraceFilterHitAllTriggers
	{
	public:
		explicit RngTriggerClipFilter(CBaseTrigger *trigger) : trigger(trigger)
		{
			this->m_bHitSolid = true;
			this->m_bHitSolidRequiresGenerateContacts = false;
		}

		bool ShouldHitEntity(CEntityInstance *other) override { return other == this->trigger; }

	private:
		CBaseTrigger *trigger;
	};
}

bool KZTriggerService::ClipsRngTrigger(CBaseTrigger *trigger, const Vector &start, const Vector &end, const bbox_t &bounds)
{
	// Clip the individual shape after the broad-phase candidate enumeration.
	// This follows pinned RNGFix's ClipRayToEntity strategy, including brushes.
	RngTriggerClipFilter filter(trigger);
	trace_t trace;
	INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), start, end, &filter, &trace);
	return trace.m_pEnt == trigger && (trace.m_bStartInSolid || trace.m_flFraction < 1.0f);
}

bool KZTriggerService::HasRngGroundGap(CBaseTrigger *trigger, CCSPlayerPawn *pawn, const Vector &origin, const bbox_t &bounds) const
{
	Vector ground;
	return pawn && (pawn->m_fFlags() & FL_ONGROUND) && !trigger->m_bDisabled() && trigger->PassesTriggerFilters(pawn)
		&& KZ::bhop::BhopRngFix::GroundContactBelow(pawn, origin, bounds, ground)
		&& ground != origin && ClipsRngTrigger(trigger, origin, ground, bounds);
}

bool KZTriggerService::ForwardRngTrigger(CBaseEntity *toucher, CBaseEntity *touched, NativeContact phase)
{
	if (!toucher || !touched)
	{
		return true;
	}
	const bool pawnSide = KZ_STREQI(toucher->GetClassname(), "player");
	auto *entity = pawnSide ? touched : toucher;
	auto *other = pawnSide ? toucher : touched;
	if (!(KZ_STREQI(entity->GetClassname(), "trigger_multiple") || KZ_STREQI(entity->GetClassname(), "trigger_teleport"))
		|| !KZ_STREQI(other->GetClassname(), "player"))
	{
		return true;
	}
	auto *pawn = static_cast<CCSPlayerPawn *>(other);
	auto *player = g_pKZPlayerManager->ToPlayer(pawn);
	if (!player || player->GetPlayerPawn() != pawn || !KZ::bhop::PlayerTickrate(player) || !KZ::bhop::BhopRngFix::Eligible(*player)
		|| player->GetCollisionGroup() != KZ_COLLISION_GROUP_STANDARD)
	{
		return true;
	}
	auto *trigger = static_cast<CBaseTrigger *>(entity);
	auto *service = player->triggerService;
	auto *tracker = service->GetTriggerTracker(trigger);
	const auto handle = trigger->GetRefEHandle();
	if (KZ::mapapi::GetKzTrigger(trigger))
	{
		return true; // Mapping API and timer dispatch keep their original ownership.
	}
	if (phase != NativeContact::Start && !tracker)
	{
		return !service->WasRngContactEnded(handle, pawn->GetRefEHandle());
	}
	if (!pawnSide)
	{
		switch (phase)
		{
			case NativeContact::Start:
				service->StartTouch(trigger, false, true);
				if (GameEntitySystem()->GetEntityInstance(handle) == trigger && (tracker = service->GetTriggerTracker(trigger)))
				{
					tracker->rngOwned = true;
				}
				break;
			case NativeContact::Touch:
				if (!tracker || !tracker->startedTouch)
				{
					break;
				}
				if (tracker->rngOwned || tracker->rngSwept)
				{
					Vector origin;
					bbox_t bounds;
					player->GetOrigin(&origin);
					player->GetBBoxBounds(&bounds);
					if (!ClipsRngTrigger(trigger, origin, origin, bounds))
					{
						return false;
					}
					tracker->rngReachedOverlap = true;
				}
				service->Touch(trigger);
				break;
			case NativeContact::End:
				if (!tracker || !tracker->startedTouch)
				{
					break;
				}
				if (tracker->rngOwned || tracker->rngSwept)
				{
					Vector origin;
					bbox_t bounds;
					player->GetOrigin(&origin);
					player->GetBBoxBounds(&bounds);
					if (service->HasRngGroundGap(trigger, pawn, origin, bounds))
					{
						return false;
					}
				}
				service->EndTouch(trigger);
				break;
		}
	}
	return false;
}

bool KZTriggerService::WasRngContactEnded(CEntityHandle trigger, CEntityHandle pawn) const
{
	return this->rngEndedPawn == pawn && this->rngEndedTick == g_pKZUtils->GetServerGlobals()->tickcount
		&& this->rngEndedContacts.HasElement(trigger);
}

void KZTriggerService::RememberRngContactEnd(CEntityHandle trigger, CEntityHandle pawn)
{
	const int tick = g_pKZUtils->GetServerGlobals()->tickcount;
	if (this->rngEndedPawn != pawn || this->rngEndedTick != tick)
	{
		this->rngEndedContacts.RemoveAll();
		this->rngEndedPawn = pawn;
		this->rngEndedTick = tick;
	}
	if (!this->rngEndedContacts.HasElement(trigger))
	{
		this->rngEndedContacts.AddToTail(trigger);
	}
}

KZTriggerService::SweptTouches KZTriggerService::TouchTriggersAlongPath(const Vector &start, const Vector &end, const bbox_t &bounds,
	bool stopOnDiscontinuity, bool deferSweptEnd)
{
	if (!this->player->IsAlive() || this->player->GetCollisionGroup() != KZ_COLLISION_GROUP_STANDARD)
	{
		return {};
	}
	CTraceFilterHitAllTriggers filter;
	trace_t tr;
	Ray_t ray(bounds.mins, bounds.maxs);
	INavPhysicsInterface::TraceShape(ray, start, end, &filter, &tr);
	SweptTouches result;
	FOR_EACH_VEC(filter.hitTriggerHandles, i)
	{
		CEntityHandle handle = filter.hitTriggerHandles[i];
		CBaseTrigger *trigger = dynamic_cast<CBaseTrigger *>(GameEntitySystem()->GetEntityInstance(handle));
		if (!trigger || !KZTriggerService::IsValidTrigger(trigger) || this->GetTriggerTracker(trigger))
		{
			continue;
		}
		if (!stopOnDiscontinuity)
		{
			this->StartTouch(trigger);
			continue;
		}

		// A landing sweep belongs to this pawn and this path only. Map outputs
		// can move the pawn or set a speed before the next trigger is visited.
		auto *pawn = this->player->GetPlayerPawn();
		if (!pawn || this->WasRngContactEnded(handle, pawn->GetRefEHandle())
			|| !ClipsRngTrigger(trigger, start, end, bounds) || !trigger->PassesTriggerFilters(pawn))
		{
			continue;
		}
		const auto owner = pawn->GetRefEHandle();
		const Vector pawnVelocity = pawn->m_vecAbsVelocity();
		const Vector baseVelocity = pawn->m_vecBaseVelocity();
		const auto discontinuity = this->rngDiscontinuity;
		Vector origin, velocity;
		this->player->GetOrigin(&origin);
		this->player->GetVelocity(&velocity);
		this->StartTouch(trigger, true);
		pawn = this->player->GetPlayerPawn();
		Vector newOrigin, newVelocity;
		this->player->GetOrigin(&newOrigin);
		this->player->GetVelocity(&newVelocity);
		result.interrupted = !pawn || pawn->GetRefEHandle() != owner || !this->player->IsAlive() || newOrigin != origin
			|| newVelocity != velocity || pawn->m_vecAbsVelocity() != pawnVelocity || pawn->m_vecBaseVelocity() != baseVelocity
			|| this->rngDiscontinuity != discontinuity;
		if (GameEntitySystem()->GetEntityInstance(handle) == trigger)
		{
			if (auto *tracker = this->GetTriggerTracker(trigger))
			{
				++result.started;
				tracker->deferSweptEnd = deferSweptEnd && !result.interrupted;
			}
		}
		if (result.interrupted)
		{
			break;
		}
	}
	return result;
}

void KZTriggerService::UpdateTriggerTouchList()
{
	// reset gravity before all the Touch() calls
	if (this->player->timerService->GetPaused())
	{
		// No gravity while paused.
		this->player->GetPlayerPawn()->SetGravityScale(0);
	}
	else
	{
		// Гравитация от админа (kz_admin_gravity) вместо 1; триггеры карты ниже её перекрывают.
		// Таймер не трогаем (20.11 владелец): ран с гравитацией от админа — обычный ран.
		this->player->GetPlayerPawn()->SetGravityScale(this->player->adminGravityScale);
	}

	if (!this->player->IsAlive() || this->player->noclipService->IsNoclipping())
	{
		this->EndTouchAll();
		return;
	}
	Vector origin;
	this->player->GetOrigin(&origin);
	bbox_t bounds;
	this->player->GetBBoxBounds(&bounds);
	CTraceFilterHitAllTriggers filter;
	trace_t tr;
	INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), origin, origin, &filter, &tr);

	FOR_EACH_VEC_BACK(this->triggerTrackers, i)
	{
		CEntityHandle handle = this->triggerTrackers[i].triggerHandle;
		CBaseTrigger *trigger = dynamic_cast<CBaseTrigger *>(GameEntitySystem()->GetEntityInstance(handle));
		// The trigger mysteriously disappeared...
		if (!trigger)
		{
			const KzTrigger *kzTrigger = this->triggerTrackers[i].kzTrigger;
			if (kzTrigger)
			{
				this->OnMappingApiTriggerEndTouchPost(this->triggerTrackers[i]);
			}

			this->triggerTrackers.Remove(i);
			continue;
		}
		// The airborne sweep can already touch a thin trigger that the
		// next CategorizePosition will also reach through the landing gap.
		auto &tracker = this->triggerTrackers[i];
		bool overlaps = filter.hitTriggerHandles.HasElement(handle);
		if (tracker.rngSwept || tracker.rngOwned)
		{
			overlaps = overlaps && !trigger->m_bDisabled() && ClipsRngTrigger(trigger, origin, origin, bounds);
			tracker.rngReachedOverlap |= overlaps;
		}
		const bool supportedGap = !overlaps && (tracker.rngOwned || tracker.rngSwept)
			&& this->HasRngGroundGap(trigger, this->player->GetPlayerPawn(), origin, bounds);
		if (tracker.ShouldEndMissingSweep(overlaps, supportedGap))
		{
			this->EndTouch(trigger);
		}
	}

	// Reset antibhop state, we will re-evaluate it again inside touch events.
	this->antiBhopActive = false;

	FOR_EACH_VEC(filter.hitTriggerHandles, i)
	{
		CEntityHandle handle = filter.hitTriggerHandles[i];
		CBaseTrigger *trigger = dynamic_cast<CBaseTrigger *>(GameEntitySystem()->GetEntityInstance(handle));
		if (!trigger || !KZTriggerService::IsValidTrigger(trigger))
		{
			continue;
		}
		auto tracker = this->GetTriggerTracker(trigger);
		if (!tracker)
		{
			const bool rngOwned = KZ::bhop::PlayerTickrate(this->player) && KZ::bhop::BhopRngFix::Eligible(*this->player)
				&& !KZ::mapapi::GetKzTrigger(trigger)
				&& (KZ_STREQI(trigger->GetClassname(), "trigger_multiple") || KZ_STREQI(trigger->GetClassname(), "trigger_teleport"));
			if (!rngOwned || (!trigger->m_bDisabled() && ClipsRngTrigger(trigger, origin, origin, bounds)))
			{
				this->StartTouch(trigger, false, rngOwned);
			}
		}
		else if (KZTriggerService::HighFrequencyTouchAllowed(*tracker))
		{
			this->Touch(trigger);
		}
	}

	this->UpdateModifiersInternal();
}

void KZTriggerService::EndTouchAll()
{
	FOR_EACH_VEC(this->triggerTrackers, i)
	{
		CEntityHandle handle = this->triggerTrackers[i].triggerHandle;
		CBaseTrigger *trigger = dynamic_cast<CBaseTrigger *>(GameEntitySystem()->GetEntityInstance(handle));
		// The trigger mysteriously disappeared...
		if (!trigger)
		{
			const KzTrigger *kzTrigger = this->triggerTrackers[i].kzTrigger;
			if (kzTrigger)
			{
				this->OnMappingApiTriggerEndTouchPost(this->triggerTrackers[i]);
			}

			this->triggerTrackers.Remove(i);
			i--;
			continue;
		}
		this->EndTouch(trigger);
	}
}

bool KZTriggerService::IsValidTrigger(CBaseEntity *entity)
{
	// All trigger_ entities are valid except trigger_push.
	if (entity && V_strstr(entity->GetClassname(), "trigger_") && !KZ_STREQI(entity->GetClassname(), "trigger_push"))
	{
		return true;
	}
	return false;
}

bool KZTriggerService::IsPossibleLegacyBhopTrigger(CTriggerMultiple *trigger)
{
	if (!trigger)
	{
		return false;
	}
	if (trigger->m_iFilterName().String()[0] == 0 && !trigger->m_hFilter().IsValid())
	{
		return false;
	}
	EntityIOConnection_t *connection = trigger->m_OnTrigger().m_pConnections;
	while (connection)
	{
		if (!V_stricmp(connection->m_targetInput.ToCStr(), "TeleportEntity"))
		{
			return true;
		}
		connection = connection->m_pNext;
	}
	return false;
}

void KZTriggerService::TouchAll()
{
	FOR_EACH_VEC(this->triggerTrackers, i)
	{
		CEntityHandle handle = this->triggerTrackers[i].triggerHandle;
		CBaseTrigger *trigger = dynamic_cast<CBaseTrigger *>(GameEntitySystem()->GetEntityInstance(handle));
		// The trigger mysteriously disappeared...
		if (!trigger)
		{
			const KzTrigger *kzTrigger = this->triggerTrackers[i].kzTrigger;
			if (kzTrigger)
			{
				this->OnMappingApiTriggerEndTouchPost(this->triggerTrackers[i]);
			}

			this->triggerTrackers.Remove(i);
			i--;
			continue;
		}
		const auto &tracker = this->triggerTrackers[i];
		if (!tracker.rngSwept || tracker.rngReachedOverlap)
		{
			this->Touch(trigger);
		}
	}
}

bool KZTriggerService::IsManagedByTriggerService(CBaseEntity *toucher, CBaseEntity *touched)
{
	KZPlayer *player = NULL;
	CBaseTrigger *trigger = NULL;
	if (!toucher || !touched)
	{
		return false;
	}
	if (V_stricmp(toucher->GetClassname(), "player") == 0 && KZTriggerService::IsValidTrigger(touched))
	{
		player = g_pKZPlayerManager->ToPlayer(static_cast<CCSPlayerPawn *>(toucher));
		trigger = static_cast<CBaseTrigger *>(touched);
	}
	if (V_stricmp(touched->GetClassname(), "player") == 0 && KZTriggerService::IsValidTrigger(toucher))
	{
		player = g_pKZPlayerManager->ToPlayer(static_cast<CCSPlayerPawn *>(touched));
		trigger = static_cast<CBaseTrigger *>(toucher);
	}
	if (player && player->IsAlive())
	{
		return true;
	}
	return false;
}

bool KZTriggerService::HighFrequencyTouchAllowed(TriggerTouchTracker tracker)
{
	return tracker.kzTrigger;
}

KZTriggerService::TriggerTouchTracker *KZTriggerService::GetTriggerTracker(CBaseTrigger *trigger)
{
	if (!trigger)
	{
		return nullptr;
	}
	CEntityHandle handle = trigger->GetRefEHandle();
	FOR_EACH_VEC(triggerTrackers, i)
	{
		TriggerTouchTracker &tracker = triggerTrackers[i];
		if (tracker.triggerHandle == handle)
		{
			return &tracker;
		}
	}
	return nullptr;
}

namespace
{
	class TeleportTouchScope
	{
	public:
		TeleportTouchScope(bool &active, CBaseTrigger *trigger)
			: active(active), previous(std::exchange(active, V_stricmp(trigger->GetClassname(), "trigger_teleport") == 0))
		{
		}
		~TeleportTouchScope() { this->active = this->previous; }

	private:
		bool &active;
		bool previous;
	};
}

void KZTriggerService::StartTouch(CBaseTrigger *trigger, bool rngSwept, bool rngOwned)
{
	// Can't touch nothing.
	if (!trigger)
	{
		return;
	}
	CCSPlayerPawn *pawn = this->player->GetPlayerPawn();
	// Can't touch anything if there is no pawn.
	if (!pawn)
	{
		return;
	}

	TriggerTouchTracker *tracker = this->GetTriggerTracker(trigger);
	bool shouldStartTouch = (!tracker || tracker->CanStartTouch()) && this->OnTriggerStartTouchPre(trigger);

	if (!shouldStartTouch)
	{
		return;
	}

	// New interaction!
	if (!tracker)
	{
		tracker = triggerTrackers.AddToTailGetPtr();
		tracker->triggerHandle = trigger->GetRefEHandle();
		tracker->startTouchTime = g_pKZUtils->GetServerGlobals()->curtime;
		tracker->isPossibleLegacyBhopTrigger = V_stricmp(trigger->GetClassname(), "trigger_multiple") == 0
												   ? KZTriggerService::IsPossibleLegacyBhopTrigger((CTriggerMultiple *)trigger)
												   : false;
		tracker->kzTrigger = KZ::mapapi::GetKzTrigger(trigger);
		tracker->rngSwept = rngSwept && !tracker->kzTrigger;
		tracker->rngOwned = rngOwned;
	}

	// Handle changes in origin and velocity due to this event.
	this->UpdatePreTouchData();
	{
		TeleportTouchScope teleportTouch(this->executingTeleportTouch, trigger);
		hooks::CallOriginalStartTouch(trigger, pawn);
		hooks::CallOriginalStartTouch(pawn, pawn);
	}
	tracker->startedTouch = true;
	this->OnTriggerStartTouchPost(trigger, *tracker);
	// Call UpdatePlayerPostTouch here because UpdatePlayerStartTouch will be run inside Touch later anyway.
	this->UpdatePlayerPostTouch();

	if (KZTriggerService::ShouldTouchOnStartTouch(*tracker))
	{
		this->Touch(trigger, !tracker->rngSwept && !tracker->rngOwned);
	}
}

void KZTriggerService::Touch(CBaseTrigger *trigger, bool silent)
{
	// Can't touch nothing.
	if (!trigger)
	{
		return;
	}
	CCSPlayerPawn *pawn = this->player->GetPlayerPawn();
	// Can't touch anything if there is no pawn.
	if (!pawn)
	{
		return;
	}

	TriggerTouchTracker *tracker = this->GetTriggerTracker(trigger);
	if (!tracker)
	{
		return;
	}
	bool shouldTouch = tracker->CanTouch() && this->OnTriggerTouchPre(trigger, *tracker);

	if (shouldTouch)
	{
		this->UpdatePreTouchData();
		{
			TeleportTouchScope teleportTouch(this->executingTeleportTouch, trigger);
			hooks::CallOriginalTouch(trigger, pawn);
			hooks::CallOriginalTouch(pawn, trigger);
		}
		if (!silent)
		{
			tracker->touchedThisTick = true;
		}

		this->OnTriggerTouchPost(trigger, *tracker);
		this->UpdatePlayerPostTouch();
	}
}

void KZTriggerService::EndTouch(CBaseTrigger *trigger)
{
	// Can't touch nothing.
	if (!trigger)
	{
		return;
	}
	CCSPlayerPawn *pawn = this->player->GetPlayerPawn();
	// Can't touch anything if there is no pawn.
	if (!pawn)
	{
		return;
	}

	TriggerTouchTracker *tracker = this->GetTriggerTracker(trigger);
	if (!tracker)
	{
		return;
	}

	bool shouldEndTouch = tracker->CanEndTouch() && this->OnTriggerEndTouchPre(trigger, *tracker);
	if (shouldEndTouch)
	{
		if (KZ::bhop::PlayerTickrate(this->player) && KZ::bhop::BhopRngFix::Eligible(*this->player))
		{
			// An ordinary overlap can end before CategorizePosition revisits the same thin trigger.
			this->RememberRngContactEnd(tracker->triggerHandle, pawn->GetRefEHandle());
		}
		if (KZTriggerService::ShouldTouchBeforeEndTouch(*tracker) && (!tracker->rngSwept || tracker->rngReachedOverlap))
		{
			this->Touch(trigger);
		}
		this->UpdatePreTouchData();
		hooks::CallOriginalEndTouch(trigger, pawn);
		hooks::CallOriginalEndTouch(pawn, trigger);
		this->UpdatePlayerPostTouch();
		this->OnTriggerEndTouchPost(trigger, *tracker);
		this->triggerTrackers.FindAndRemove(*tracker);
	}
}

void KZTriggerService::UpdatePreTouchData()
{
	CCSPlayerPawn *pawn = this->player->GetPlayerPawn();
	if (!pawn)
	{
		return;
	}
	this->preTouchVelocity = pawn->m_vecAbsVelocity();
	this->preTouchOrigin = pawn->m_CBodyComponent()->m_pSceneNode()->m_vecAbsOrigin();
}

void KZTriggerService::UpdatePlayerPostTouch()
{
	CCSPlayerPawn *pawn = this->player->GetPlayerPawn();
	if (!pawn)
	{
		return;
	}
	// Player has a modified velocity through trigger touching, take this into account.
	Vector pawnAbsVel = pawn->m_vecAbsVelocity();
	bool modifiedVelocity = this->preTouchVelocity != pawnAbsVel;
	if (player->processingMovement && modifiedVelocity)
	{
		this->player->jumpstatsService->InvalidateJumpstats("Externally modified");
	}

	bool modifiedOrigin = this->preTouchOrigin != pawn->m_CBodyComponent()->m_pSceneNode()->m_vecAbsOrigin();
	if (player->processingMovement && modifiedOrigin)
	{
		player->SetOrigin(pawn->m_CBodyComponent()->m_pSceneNode()->m_vecAbsOrigin());
		this->player->jumpstatsService->InvalidateJumpstats("Externally modified");
	}
}

// Гравитация игроку из админки (cyber-presence cyber_admin gravity). Только консоль/RCON.
// Сброс — `kz_admin_gravity <steamid64> 1` или выход игрока.
CON_COMMAND_F(kz_admin_gravity, "kz_admin_gravity <steamid64> <scale>: гравитация игроку от админа", FCVAR_NONE)
{
	if (utils::GetController(context.GetPlayerSlot()))
	{
		return;
	}
	if (args.ArgC() < 3)
	{
		META_CONPRINTF("Usage: kz_admin_gravity <steamid64> <scale>\n");
		return;
	}
	u64 steamID64 = strtoull(args.Arg(1), nullptr, 10);
	f32 scale = (f32)atof(args.Arg(2));
	if (steamID64 == 0 || !(scale >= 0.05f && scale <= 10.0f))
	{
		META_CONPRINTF("kz_admin_gravity: bad_args\n");
		return;
	}
	for (i32 i = 1; i < MAXPLAYERS + 1; i++)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer((u32)i);
		if (!player || !player->IsInGame() || player->GetSteamId64(false) != steamID64)
		{
			continue;
		}
		player->adminGravityScale = scale;
		KZ_LOG_INFO(LogChannel::General, "[cyb] admin_gravity steam_id=%llu scale=%.2f\n", steamID64, scale);
		META_CONPRINTF("kz_admin_gravity: ok\n");
		return;
	}
	META_CONPRINTF("kz_admin_gravity: not_on_server\n");
}
