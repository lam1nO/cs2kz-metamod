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

bool KZTriggerService::ForwardNativePush(CBaseEntity *trigger, CBaseEntity *pawn, NativePush phase)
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
	switch (phase)
	{
		case NativePush::Start: return service->pushContacts.NativeStart(handle);
		case NativePush::Touch: return service->pushContacts.NativeTouch(handle, g_pKZUtils->GetServerGlobals()->tickcount);
		case NativePush::End:
			service->RememberRngContactEnd(trigger->GetRefEHandle(), pawn->GetRefEHandle());
			return service->pushContacts.NativeEnd(handle);
	}
	return true;
}

int KZTriggerService::TouchLandingPushes(const Vector &origin, const Vector &ground, const bbox_t &bounds)
{
	auto *pawn = this->player->GetPlayerPawn();
	if (!pawn || !EnabledForPush(*this->player) || this->player->GetCollisionGroup() != KZ_COLLISION_GROUP_STANDARD)
	{
		return 0;
	}
	this->BindPushContacts(pawn);
	const auto owner = pawn->GetRefEHandle();
	const auto tick = g_pKZUtils->GetServerGlobals()->tickcount;
	CTraceFilterHitAllTriggers filter;
	trace_t trace;
	INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), origin, ground, &filter, &trace);
	int repaired = 0;
	FOR_EACH_VEC(filter.hitTriggerHandles, i)
	{
		const auto handle = filter.hitTriggerHandles[i];
		auto *entity = static_cast<CBaseEntity *>(GameEntitySystem()->GetEntityInstance(handle));
		if (!IsNativePush(entity))
		{
			continue;
		}
		auto *trigger = static_cast<CBaseTrigger *>(entity);
		if (this->WasRngContactEnded(handle, owner) || this->pushContacts.Find(handle.ToInt())
			|| !ClipsRngTrigger(trigger, origin, ground, bounds)
			|| ClipsRngTrigger(trigger, origin, origin, bounds) || !trigger->PassesTriggerFilters(pawn)
			|| !this->pushContacts.BeginGap(handle.ToInt(), tick))
		{
			continue;
		}

		// A valid BHop profile can become available after the entity was spawned.
		hooks::AddEntityHooks(trigger);
		Vector before;
		this->player->GetVelocity(&before);
		const Vector beforePawn = pawn->m_vecAbsVelocity();
		const Vector beforeCarry = pawn->m_vecBaseVelocity();
		const auto teleport = this->player->GetLastTeleportTime();
		hooks::CallOriginalStartTouch(trigger, pawn);
		++repaired;

		pawn = this->player->GetPlayerPawn();
		if (!pawn || pawn->GetRefEHandle() != owner || !EnabledForPush(*this->player))
		{
			break;
		}
		Vector nextOrigin, nextVelocity;
		this->player->GetOrigin(&nextOrigin);
		this->player->GetVelocity(&nextVelocity);
		if (origin != nextOrigin || before != nextVelocity || beforePawn != pawn->m_vecAbsVelocity()
			|| this->player->GetLastTeleportTime() != teleport)
		{
			break; // Respect map I/O before applying any push to the old path.
		}
		if (GameEntitySystem()->GetEntityInstance(handle) != trigger)
		{
			this->pushContacts.Erase(handle.ToInt());
			continue;
		}
		if (beforeCarry == pawn->m_vecBaseVelocity())
		{
			this->player->jumpstatsService->InvalidateJumpstats("Base velocity detected");
			hooks::CallOriginalTouch(trigger, pawn);
		}

		pawn = this->player->GetPlayerPawn();
		if (!pawn || pawn->GetRefEHandle() != owner || !EnabledForPush(*this->player))
		{
			break;
		}
		this->player->GetOrigin(&nextOrigin);
		this->player->GetVelocity(&nextVelocity);
		if (nextOrigin != origin || nextVelocity != before || pawn->m_vecAbsVelocity() != beforePawn
			|| this->player->GetLastTeleportTime() != teleport)
		{
			break;
		}
		if (GameEntitySystem()->GetEntityInstance(handle) != trigger)
		{
			this->pushContacts.Erase(handle.ToInt());
		}
	}
	return repaired;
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
		if (!contact.gapTick || contact.native || (!all && tick <= contact.gapTick))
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
