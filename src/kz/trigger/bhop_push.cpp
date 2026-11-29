// SPDX-License-Identifier: GPL-3.0-or-later
// Native trigger_push landing-gap integration. See bhop_push_contacts.h for RNGFix attribution.
#include "kz_trigger.h"

#include "kz/jumpstats/kz_jumpstats.h"
#include "kz/mode/bhop_rngfix_mode.h"
#include "kz/mode/kz_bhop.h"
#include "sdk/navphysicsinterface.h"
#include "sdk/ccollisionproperty.h"
#include "utils/hooks.h"
#include "utils/utils.h"

namespace
{
	CConVar<int> pushTrace("kz_bhop_rngfix_push_trace", FCVAR_NONE, "Trace BHop push stages to server console (0 off, -1 all, positive entity index)", 0);

	bool PushTraceMatches(uint32_t handle)
	{
		const int selected = pushTrace.Get();
		return selected && (selected < 0 || selected == CEntityHandle(handle).GetEntryIndex());
	}

	bool EnabledForPush(KZPlayer &player)
	{
		return KZ::bhop::PlayerTickrate(&player) && KZ::bhop::BhopRngFix::Eligible(player);
	}
}

void KZTriggerService::TraceLandingPush(const char *stage, uint32_t handle, int result, bool overlaps)
{
	if (!PushTraceMatches(handle))
	{
		return;
	}
	const auto *contact = this->pushContacts.Find(handle);
	auto *pawn = this->player->GetPlayerPawn();
	auto *move = this->player->processingMovement ? this->player->currentMoveData : nullptr;
	Vector origin {}, velocity {};
	if (move || (pawn && pawn->m_CBodyComponent() && pawn->m_CBodyComponent()->m_pSceneNode()))
	{
		this->player->GetOrigin(&origin);
		this->player->GetVelocity(&velocity);
	}
	const Vector base = pawn ? pawn->m_vecBaseVelocity() : vec3_origin;
	const Vector deferred = move ? move->m_vecFrameVelocityDelta : vec3_origin;
	META_CONPRINTF("[bhop-push] stage=%s tick=%d rate=%d trigger=%d/%u pawn=%u move=%d onground=%d result=%d overlaps=%d "
		"gap_tick=%llu pending=%d native=%d pulse_tick=%llu "
		"pos=%.3f,%.3f,%.3f vel=%.3f,%.3f,%.3f base=%.3f,%.3f,%.3f deferred=%.3f,%.3f,%.3f\n",
		stage, g_pKZUtils->GetServerGlobals()->tickcount, KZ::bhop::PlayerTickrate(this->player), CEntityHandle(handle).GetEntryIndex(), handle,
		pawn ? pawn->GetRefEHandle().ToInt() : 0u, !!move, pawn && (pawn->m_fFlags() & FL_ONGROUND), result, overlaps,
		static_cast<unsigned long long>(contact ? contact->gapTick : 0), contact && contact->missedPushPending, contact && contact->native,
		static_cast<unsigned long long>(contact ? contact->pulseTick : 0), origin.x, origin.y, origin.z, velocity.x, velocity.y, velocity.z,
		base.x, base.y, base.z, deferred.x, deferred.y, deferred.z);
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
	bool tracedOverlap = false;
	const auto *contact = service->pushContacts.Find(handle);
	const bool clipForContact = phase != NativeContact::End && contact && contact->gapTick && (!contact->native || contact->missedPushPending);
	if (clipForContact || PushTraceMatches(handle))
	{
		Vector origin;
		bbox_t bounds;
		player->GetOrigin(&origin);
		player->GetBBoxBounds(&bounds);
		tracedOverlap = ClipsRngTrigger(static_cast<CBaseTrigger *>(trigger), origin, origin, bounds);
		overlaps = clipForContact && tracedOverlap;
	}
	switch (phase)
	{
		case NativeContact::Start:
		{
			service->TraceLandingPush("native-start-in", handle, -1, tracedOverlap);
			const bool forward = service->pushContacts.NativeStart(handle, overlaps);
			service->TraceLandingPush("native-start-out", handle, forward, tracedOverlap);
			return forward;
		}
		case NativeContact::Touch:
		{
			service->TraceLandingPush("native-touch-in", handle, -1, tracedOverlap);
			const bool forward = service->pushContacts.NativeTouch(handle, g_pKZUtils->GetServerGlobals()->tickcount, overlaps);
			service->TraceLandingPush("native-touch-out", handle, forward, tracedOverlap);
			return forward;
		}
		case NativeContact::End:
			service->TraceLandingPush("native-end", handle, -1, tracedOverlap);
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
	auto *move = this->player->currentMoveData;
	if (!move)
	{
		return 0;
	}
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
		this->TraceLandingPush("landing-candidate", handle.ToInt());
		if (trigger->m_bDisabled() || this->WasRngContactEnded(handle, owner) || this->pushContacts.Find(handle.ToInt())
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
		this->pushContacts.Find(handle.ToInt())->landingVelocity = {before.x, before.y};
		const Vector beforePawn = pawn->m_vecAbsVelocity();
		const Vector beforeCarry = pawn->m_vecBaseVelocity();
		const Vector beforeDelta = move->m_vecFrameVelocityDelta;
		const auto discontinuity = this->rngDiscontinuity;
		this->TraceLandingPush("gap-start-in", handle.ToInt());
		hooks::CallOriginalStartTouch(trigger, pawn);
		this->TraceLandingPush("gap-start-out", handle.ToInt());
		++repaired;

		pawn = this->player->GetPlayerPawn();
		if (!pawn || pawn->GetRefEHandle() != owner || this->player->currentMoveData != move || !EnabledForPush(*this->player))
		{
			break;
		}
		Vector nextOrigin, nextVelocity;
		this->player->GetOrigin(&nextOrigin);
		this->player->GetVelocity(&nextVelocity);
		if (origin != nextOrigin || before != nextVelocity || beforePawn != pawn->m_vecAbsVelocity()
			|| this->rngDiscontinuity != discontinuity)
		{
			break; // Respect map I/O before applying any push to the old path.
		}
		if (GameEntitySystem()->GetEntityInstance(handle) != trigger)
		{
			this->pushContacts.Erase(handle.ToInt());
			continue;
		}
		auto *active = this->pushContacts.Find(handle.ToInt());
		if (!active)
		{
			continue;
		}
		if (trigger->m_bDisabled() || !trigger->PassesTriggerFilters(pawn))
		{
			active->missedPushPending = false;
			continue;
		}
		if (beforeCarry == pawn->m_vecBaseVelocity() && beforeDelta == move->m_vecFrameVelocityDelta)
		{
			this->player->jumpstatsService->InvalidateJumpstats("Base velocity detected");
			this->TraceLandingPush("gap-touch-in", handle.ToInt());
			hooks::CallOriginalTouch(trigger, pawn);
			this->TraceLandingPush("gap-touch-out", handle.ToInt());
		}

		pawn = this->player->GetPlayerPawn();
		if (!pawn || pawn->GetRefEHandle() != owner || this->player->currentMoveData != move || !EnabledForPush(*this->player))
		{
			break;
		}
		this->player->GetOrigin(&nextOrigin);
		this->player->GetVelocity(&nextVelocity);
		if (auto *contact = this->pushContacts.Find(handle.ToInt()); contact
			&& (nextVelocity != before || pawn->m_vecAbsVelocity() != beforePawn || pawn->m_vecBaseVelocity() != beforeCarry
				|| move->m_vecFrameVelocityDelta != beforeDelta))
		{
			contact->missedPushPending = false;
			contact->pulseTick = tick;
			this->TraceLandingPush("gap-native-effect", handle.ToInt());
		}
		if (nextOrigin != origin || nextVelocity != before || pawn->m_vecAbsVelocity() != beforePawn
			|| this->rngDiscontinuity != discontinuity)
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

void KZTriggerService::ApplyMissedLandingPush()
{
	auto *pawn = this->player->GetPlayerPawn();
	auto *move = this->player->currentMoveData;
	if (pushTrace.Get())
	{
		for (const auto &contact : this->pushContacts.entries)
		{
			if (contact.handle)
			{
				this->TraceLandingPush("air-enter", contact.handle);
			}
		}
	}
	if (!this->pushContactPawn.IsValid() || !pawn || this->pushContactPawn != pawn->GetRefEHandle() || !move
		|| (pawn->m_fFlags() & FL_ONGROUND) || !EnabledForPush(*this->player))
	{
		return;
	}

	constexpr unsigned pushOnce = 0x80;
	const auto tick = static_cast<uint64_t>(g_pKZUtils->GetServerGlobals()->tickcount);
	auto *collision = pawn->m_pCollision();
	if (!collision || !IsSolid(collision->m_nSolidType(), collision->m_usSolidFlags()))
	{
		return;
	}

	const Vector origin = move->m_vecAbsOrigin;
	bbox_t bounds;
	this->player->GetBBoxBounds(&bounds);
	for (auto &contact : this->pushContacts.entries)
	{
		if (!contact.missedPushPending)
		{
			continue;
		}
		auto *entity = static_cast<CBaseEntity *>(GameEntitySystem()->GetEntityInstance(CEntityHandle(contact.handle)));
		if (tick < contact.gapTick || tick - contact.gapTick > 1 || !IsNativePush(entity))
		{
			this->TraceLandingPush("air-expired-or-removed", contact.handle);
			contact.missedPushPending = false;
			continue;
		}
		auto *trigger = static_cast<CTriggerPush *>(entity);
		auto *body = trigger->m_CBodyComponent();
		auto *scene = body ? body->m_pSceneNode() : nullptr;
		if (!scene || trigger->m_bDisabled() || (trigger->m_spawnflags() & pushOnce) || trigger->m_bTriggerOnStartTouch()
			|| !trigger->PassesTriggerFilters(pawn))
		{
			this->TraceLandingPush("air-disabled-once-or-filtered", contact.handle);
			contact.missedPushPending = false;
			continue;
		}
		const Vector dirInEntity = trigger->m_vecPushDirEntitySpace();
		Vector push;
		VectorRotate(dirInEntity * trigger->m_flSpeed(), scene->m_angAbsRotation(), push);
		if (!push.IsValid() || push.IsZero())
		{
			contact.missedPushPending = false;
			continue;
		}
		const float speed = push.Length();
		const float speedXY = push.Length2D();
		const float movedX = move->m_vecVelocity.x - contact.landingVelocity[0];
		const float movedY = move->m_vecVelocity.y - contact.landingVelocity[1];
		const bool engineCarry = pawn->m_vecBaseVelocity() != vec3_origin
			|| KZ::bhop::HasNativePushProjection(speed, DotProduct(move->m_vecFrameVelocityDelta, push) / speed)
			|| (speedXY > 0.0f && KZ::bhop::HasNativePushProjection(speedXY, (movedX * push.x + movedY * push.y) / speedXY));
		const bool overlaps = ClipsRngTrigger(trigger, origin, origin, bounds);
		this->TraceLandingPush("air-decision", contact.handle, engineCarry, overlaps);
		if (!contact.ConsumeMissedPush(overlaps, engineCarry))
		{
			continue;
		}
		// The hull has already taken off above the brush. Apply the map's
		// direction and speed to the move the server is about to process.
		const Vector velocity = move->m_vecVelocity + push;
		if (velocity.IsValid())
		{
			move->m_vecVelocity = velocity;
			contact.pulseTick = tick;
			++this->missedLandingPushes;
			this->TraceLandingPush("air-applied", contact.handle);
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
		this->TraceLandingPush("finish-end", contact.handle);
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
