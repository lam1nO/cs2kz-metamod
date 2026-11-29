// SPDX-License-Identifier: GPL-3.0-or-later
// Native trigger_push landing-gap integration. See bhop_push_contacts.h for RNGFix attribution.
#include "kz_trigger.h"

#include "kz/jumpstats/kz_jumpstats.h"
#include "kz/mode/bhop_rngfix_mode.h"
#include "kz/mode/kz_bhop.h"
#include "sdk/navphysicsinterface.h"
#include "utils/hooks.h"
#include "utils/utils.h"

namespace
{
	bool EnabledForPush(KZPlayer &player)
	{
		return KZ::bhop::PlayerTickrate(&player) && KZ::bhop::BhopRngFix::Eligible(player);
	}
}

bool KZTriggerService::IsNativePush(CBaseEntity *entity)
{
	return entity && KZ_STREQI(entity->GetClassname(), "trigger_push");
}

void KZTriggerService::BindPushContacts(CCSPlayerPawn *pawn)
{
	const auto handle = pawn->GetRefEHandle();
	if (this->pushContactPawn != handle)
	{
		this->pushContacts.Clear();
		this->pushContactPawn = handle;
	}
}

bool KZTriggerService::ForwardNativePush(CBaseEntity *trigger, CBaseEntity *pawn, NativeContact phase)
{
	if (!IsNativePush(trigger) || !KZ::bhop::Enabled() || !pawn || !KZ_STREQI(pawn->GetClassname(), "player"))
	{
		return true;
	}
	auto *player = g_pKZPlayerManager->ToPlayer(static_cast<CCSPlayerPawn *>(pawn));
	if (!player || player->GetPlayerPawn() != pawn || !EnabledForPush(*player))
	{
		return true;
	}
	auto *service = player->triggerService;
	service->BindPushContacts(static_cast<CCSPlayerPawn *>(pawn));
	const auto handle = trigger->GetRefEHandle().ToInt();
	bool overlaps = false;
	if (const auto *contact = service->pushContacts.Find(handle);
		phase != NativeContact::End && contact && contact->pulseTick && !contact->native)
	{
		Vector origin;
		bbox_t bounds;
		player->GetOrigin(&origin);
		player->GetBBoxBounds(&bounds);
		overlaps = ClipsRngTrigger(static_cast<CBaseTrigger *>(trigger), origin, origin, bounds);
	}
	switch (phase)
	{
		case NativeContact::Start: return service->pushContacts.NativeStart(handle, overlaps);
		case NativeContact::Touch:
			return service->pushContacts.NativeTouch(handle, g_pKZUtils->GetServerGlobals()->tickcount, overlaps);
		case NativeContact::End:
			service->RememberRngContactEnd(trigger->GetRefEHandle(), pawn->GetRefEHandle());
			return service->pushContacts.NativeEnd(handle);
	}
	return true;
}

void KZTriggerService::TrackLandingPushes(const Vector &origin, const Vector &ground, const bbox_t &bounds)
{
	auto *pawn = this->player->GetPlayerPawn();
	if (!pawn || !EnabledForPush(*this->player) || this->player->GetCollisionGroup() != KZ_COLLISION_GROUP_STANDARD)
	{
		return;
	}
	this->BindPushContacts(pawn);
	const auto owner = pawn->GetRefEHandle();
	const auto tick = g_pKZUtils->GetServerGlobals()->tickcount;
	CTraceFilterHitAllTriggers filter;
	trace_t trace;
	INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), origin, ground, &filter, &trace);
	FOR_EACH_VEC(filter.hitTriggerHandles, i)
	{
		const auto handle = filter.hitTriggerHandles[i];
		auto *entity = static_cast<CBaseEntity *>(GameEntitySystem()->GetEntityInstance(handle));
		if (!IsNativePush(entity))
		{
			continue;
		}
		auto *trigger = static_cast<CBaseTrigger *>(entity);
		if (!trigger->m_bDisabled() && !this->WasRngContactEnded(handle, owner) && !this->pushContacts.Find(handle.ToInt())
			&& ClipsRngTrigger(trigger, origin, ground, bounds) && !ClipsRngTrigger(trigger, origin, origin, bounds)
			&& trigger->PassesTriggerFilters(pawn))
		{
			// The normal ground snap may still overlap the trigger. Wait to see
			// whether the native jump actually skips that contact.
			this->pushContacts.BeginGap(handle.ToInt(), tick);
		}
	}
}

void KZTriggerService::ApplyMissedLandingPush()
{
	auto *pawn = this->player->GetPlayerPawn();
	auto *move = this->player->currentMoveData;
	if (!this->pushContactPawn.IsValid() || !pawn || this->pushContactPawn != pawn->GetRefEHandle() || !move || !this->player->jumped
		|| (pawn->m_fFlags() & FL_ONGROUND) || !EnabledForPush(*this->player)
		|| this->player->GetCollisionGroup() != KZ_COLLISION_GROUP_STANDARD)
	{
		return;
	}

	const auto owner = pawn->GetRefEHandle();
	const auto tick = static_cast<uint64_t>(g_pKZUtils->GetServerGlobals()->tickcount);
	const Vector origin = move->m_vecAbsOrigin;
	bbox_t bounds;
	this->player->GetBBoxBounds(&bounds);
	for (const auto candidate : this->pushContacts.entries)
	{
		if (!candidate.IsWaiting() || !candidate.IsCurrentGap(tick))
		{
			continue;
		}
		const CEntityHandle handle(candidate.handle);
		auto *entity = static_cast<CBaseEntity *>(GameEntitySystem()->GetEntityInstance(handle));
		if (!IsNativePush(entity))
		{
			this->pushContacts.Erase(candidate.handle);
			continue;
		}
		auto *trigger = static_cast<CTriggerPush *>(entity);
		if (trigger->m_bDisabled() || !trigger->PassesTriggerFilters(pawn) || ClipsRngTrigger(trigger, origin, origin, bounds))
		{
			continue;
		}
		Vector ground;
		if (!KZ::bhop::BhopRngFix::GroundContactBelow(pawn, origin, bounds, ground))
		{
			continue;
		}
		ground.z -= 0.03125f;
		if (!ClipsRngTrigger(trigger, origin, ground, bounds) || !this->pushContacts.BeginSynthetic(candidate.handle, tick))
		{
			continue;
		}

		hooks::AddEntityHooks(trigger);
		const bool startOnly = trigger->m_bTriggerOnStartTouch();
		const Vector before = move->m_vecVelocity;
		const Vector beforePawn = pawn->m_vecAbsVelocity();
		const Vector beforeCarry = pawn->m_vecBaseVelocity();
		const Vector beforeDelta = move->m_vecFrameVelocityDelta;
		const auto discontinuity = this->rngDiscontinuity;
		hooks::CallOriginalStartTouch(trigger, pawn);
		++this->missedLandingPushes;

		pawn = this->player->GetPlayerPawn();
		if (!pawn || pawn->GetRefEHandle() != owner || this->player->currentMoveData != move || !EnabledForPush(*this->player))
		{
			break;
		}
		const bool startChangedMovement = move->m_vecAbsOrigin != origin || move->m_vecVelocity != before
			|| pawn->m_vecAbsVelocity() != beforePawn || pawn->m_vecBaseVelocity() != beforeCarry
			|| move->m_vecFrameVelocityDelta != beforeDelta || this->rngDiscontinuity != discontinuity;
		if (!startOnly && !startChangedMovement && GameEntitySystem()->GetEntityInstance(handle) == trigger
			&& !trigger->m_bDisabled() && trigger->PassesTriggerFilters(pawn))
		{
			this->player->jumpstatsService->InvalidateJumpstats("Base velocity detected");
			hooks::CallOriginalTouch(trigger, pawn);
		}

		pawn = this->player->GetPlayerPawn();
		if (!pawn || pawn->GetRefEHandle() != owner || this->player->currentMoveData != move || !EnabledForPush(*this->player))
		{
			break;
		}
		const Vector afterPawn = pawn->m_vecAbsVelocity();
		const bool mapChanged = move->m_vecAbsOrigin != origin || this->rngDiscontinuity != discontinuity;
		const bool carryChanged = pawn->m_vecBaseVelocity() != beforeCarry || move->m_vecFrameVelocityDelta != beforeDelta;
		Vector reconciled;
		if (KZ::bhop::ReconcileNativePushVelocity(before, move->m_vecVelocity, beforePawn, afterPawn, mapChanged || carryChanged, reconciled))
		{
			move->m_vecVelocity = reconciled;
			++this->syncedLandingPushes;
		}
		if (GameEntitySystem()->GetEntityInstance(handle) != trigger)
		{
			this->pushContacts.Erase(candidate.handle);
		}
		if (mapChanged || move->m_vecVelocity != before || afterPawn != beforePawn || carryChanged)
		{
			break;
		}
	}
}

void KZTriggerService::FinishGapPushContacts(bool all)
{
	if (all)
	{
		this->rngEndedContacts.RemoveAll();
		this->rngEndedPawn = {};
	}
	if (!this->pushContactPawn.IsValid())
	{
		return;
	}
	auto *pawn = this->player->GetPlayerPawn();
	const auto owner = this->pushContactPawn;
	if (!pawn || pawn->GetRefEHandle() != owner || !this->player->IsAlive())
	{
		this->pushContacts.Clear();
		this->pushContactPawn = {};
		return;
	}
	all = all || !EnabledForPush(*this->player);
	const auto tick = g_pKZUtils->GetServerGlobals()->tickcount;
	for (const auto contact : this->pushContacts.entries)
	{
		if (!contact.handle)
		{
			continue;
		}
		auto *entity = static_cast<CBaseEntity *>(GameEntitySystem()->GetEntityInstance(CEntityHandle(contact.handle)));
		if (!IsNativePush(entity))
		{
			this->pushContacts.Erase(contact.handle);
			continue;
		}
		auto *trigger = static_cast<CBaseTrigger *>(entity);
		if (contact.IsWaiting())
		{
			if (all || !contact.IsCurrentGap(tick))
			{
				this->pushContacts.Erase(contact.handle);
			}
			continue;
		}
		if (!contact.pulseTick || contact.native || (!all && tick <= contact.gapTick))
		{
			continue;
		}
		if (!all)
		{
			Vector origin;
			bbox_t bounds;
			this->player->GetOrigin(&origin);
			this->player->GetBBoxBounds(&bounds);
			if (!contact.NeedsEnd(tick, ClipsRngTrigger(trigger, origin, origin, bounds)))
			{
				continue; // The native path can adopt this contact.
			}
		}
		this->pushContacts.Erase(contact.handle);
		hooks::CallOriginalEndTouch(trigger, pawn);
		pawn = this->player->GetPlayerPawn();
		if (!pawn || pawn->GetRefEHandle() != owner)
		{
			this->pushContacts.Clear();
			this->pushContactPawn = {};
			return;
		}
	}
	if (all)
	{
		this->pushContacts.Clear();
		this->pushContactPawn = {};
	}
}
