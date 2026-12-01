// SPDX-License-Identifier: GPL-3.0-or-later
// Source2 integration of rio/jason-e RNGFix at 9831d25e (see bhop_rngfix.h).
#include "bhop_rngfix_mode.h"
#include "kz_bhop.h"
#include "bhop_flat_landing_seam.h"

#include "kz/mode/kz_mode.h"
#include "kz/noclip/kz_noclip.h"
#include "kz/trigger/kz_trigger.h"
#include "kz/timer/kz_timer.h"
#include "sdk/navphysicsinterface.h"
#include "sdk/tracefilter.h"
#include "utils/utils.h"

namespace KZ::bhop
{
	namespace
	{
		CConVar<bool> rngEnabled("kz_bhop_rngfix", FCVAR_NONE, "Enable RNGFix for BHop Auto", true);

		enum class GroundProbe
		{
			Clear,
			Walkable,
			Unknown,
		};

		bool ValidTrace(const trace_t &trace)
		{
			return !trace.m_bStartInSolid && std::isfinite(trace.m_flFraction) && trace.m_flFraction >= 0.0f
				&& trace.m_flFraction <= 1.0f;
		}

		bool PlayerHit(const trace_t &trace)
		{
			return trace.m_pEnt && V_stricmp(trace.m_pEnt->GetClassname(), "player") == 0;
		}

		GroundProbe ProbeGround(CCSPlayerPawn *pawn, const Vector &origin, const bbox_t &bounds, trace_t &trace)
		{
			CTraceFilterPlayerMovementCS filter(pawn);
			Vector below = origin;
			below.z -= 2.0f;
			INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), origin, below, &filter, &trace);
			if (!ValidTrace(trace) || PlayerHit(trace))
			{
				return GroundProbe::Unknown;
			}
			if (trace.m_flFraction == 1.0f)
			{
				return GroundProbe::Clear;
			}
			if (RngWalkableNormal(trace.m_vHitNormal))
			{
				return GroundProbe::Walkable;
			}

			// Equivalent to Source1 TracePlayerBBoxForGround: test sub-hulls
			// only when the full hull found a wall or a steep slope.
			for (int quadrant = 0; quadrant < 4; ++quadrant)
			{
				bbox_t part = bounds;
				if (quadrant & 1)
					part.mins.x = 0.0f;
				else
					part.maxs.x = 0.0f;
				if (quadrant & 2)
					part.mins.y = 0.0f;
				else
					part.maxs.y = 0.0f;
				INavPhysicsInterface::TraceShape(Ray_t(part.mins, part.maxs), origin, below, &filter, &trace);
				if (!ValidTrace(trace) || PlayerHit(trace))
				{
					return GroundProbe::Unknown;
				}
				if (trace.m_flFraction < 1.0f && RngWalkableNormal(trace.m_vHitNormal))
				{
					return GroundProbe::Walkable;
				}
			}
			return GroundProbe::Clear;
		}
	}

	void BhopRngFix::Reset()
	{
		this->pawn = {};
		this->segment = {};
		this->teleports = {};
		this->ClearMove();
	}

	void BhopRngFix::ClearMove()
	{
		this->segment.valid = false;
		this->air = {};
		this->pending.Clear();
	}

	bool BhopRngFix::Eligible(KZPlayer &player)
	{
		auto *pawn = player.GetPlayerPawn();
		if (!rngEnabled.Get() || !pawn || player.IsFakeClient() || !player.IsAlive() || player.GetMoveType() != MOVETYPE_WALK
			|| player.noclipService->IsNoclipping() || player.timerService->GetPaused() || pawn->m_flWaterLevel() > 0.5f)
		{
			return false;
		}
		auto *body = pawn->m_CBodyComponent();
		auto *scene = body ? body->m_pSceneNode() : nullptr;
		return scene && !scene->m_pParent();
	}

	bool BhopRngFix::GroundContactBelow(CCSPlayerPawn *pawn, const Vector &origin, const bbox_t &hull, Vector &end)
	{
		trace_t ground;
		if (ProbeGround(pawn, origin, hull, ground) != GroundProbe::Walkable || !RngFinite3(ground.m_vEndPos))
		{
			return false;
		}
		end = ground.m_vEndPos;
		return true;
	}

	bool BhopRngFix::Current(KZPlayer &player) const
	{
		return this->segment.valid && this->Eligible(player) && this->pawn == player.GetPlayerPawn()->GetRefEHandle()
			&& this->segment.tick == static_cast<i64>(g_pKZUtils->GetServerGlobals()->tickcount) - 1;
	}

	void BhopRngFix::BeginMove(KZPlayer &player, const MovementSegment &segment)
	{
		if (!this->Eligible(player))
		{
			this->Reset();
			return;
		}
		const auto handle = player.GetPlayerPawn()->GetRefEHandle();
		if (handle != this->pawn || (segment.valid && segment.tick < this->segment.tick))
		{
			this->Reset();
		}
		this->pawn = handle;
		this->segment = segment;
		this->air = {};
		this->pending.Clear();
		++this->process;
	}

	void BhopRngFix::BeforeAirMove(KZPlayer &player, bool hasFirstDest, bool hasFirstTrace)
	{
		if (!this->Current(player) || this->air.valid)
		{
			return;
		}
		auto *pawn = player.GetPlayerPawn();
		auto *move = player.currentMoveData;
		if (!move || (pawn->m_fFlags() & FL_ONGROUND) || !RngDt(this->segment.dt) || !RngFinite3(move->m_vecVelocity)
			|| !RngFinite3(move->m_vecAbsOrigin) || !RngFinite3(move->m_vecFrameVelocityDelta))
		{
			return;
		}
		const Vector base = pawn->m_vecBaseVelocity();
		if (!RngFinite3(base) || base.z != 0.0f)
		{
			return;
		}
		this->air.valid = true;
		this->air.world = move->m_vecVelocity; // Native AirMove has already added initial air input, gravity and base.
		this->air.base = base;
		this->air.deferred = move->m_vecFrameVelocityDelta;
		this->air.gravity = KZ::mode::modeCvarRefs[MODECVAR_SV_GRAVITY]->GetFloat() * pawn->m_flActualGravityScale();

		const Vector origin = move->m_vecAbsOrigin;
		const Vector end = origin + this->air.world * this->segment.dt;
		if (!RngFinite3(end))
		{
			this->air.valid = false;
			return;
		}
		bbox_t bounds;
		player.GetBBoxBounds(&bounds);
		CTraceFilterPlayerMovementCS filter(pawn);
		trace_t collision;
		INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), origin, end, &filter, &collision);
		if (!ValidTrace(collision) || PlayerHit(collision))
		{
			this->air.valid = false;
			return;
		}
		this->air.predicted = collision.m_flFraction < 1.0f;
		this->predictedContacts += this->air.predicted;
		this->suppliedDestinations += this->air.predicted && hasFirstDest;
		this->suppliedTraces += this->air.predicted && hasFirstTrace;
		if (!this->air.predicted || hasFirstDest || hasFirstTrace)
		{
			return;
		}

		if (collision.m_pEnt && collision.m_pEnt->GetEntityIndex().Get() == 0 && base == vec3_origin
			&& FlatLandingSeam(origin, end, collision, [&](const Vector &from, const Vector &to, trace_t &tr) {
				INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), from, to, &filter, &tr);
			}))
		{
			move->m_vecAbsOrigin.z -= FlatSeamNudge;
			++this->flatSeamFixes;
			return;
		}

		const auto &normal = collision.m_vHitNormal;
		Vector rewind;
		const bool uphill = RngUphillRewind(this->air.world, collision.m_vEndPos, normal, this->segment.dt, rewind);
		if (!uphill)
		{
			Vector endpoint;
			trace_t ground;
			if (!RngEdgeEndpoint(collision.m_vEndPos, this->air.world, normal, this->segment.dt, collision.m_flFraction, endpoint)
				|| ProbeGround(pawn, endpoint, bounds, ground) != GroundProbe::Clear
				|| !RngRewind(collision.m_vEndPos, this->air.world, this->segment.dt, rewind))
			{
				return;
			}
		}
		trace_t stuck;
		INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), rewind, rewind, &filter, &stuck);
		if (!ValidTrace(stuck))
		{
			return;
		}

		if (!uphill)
		{
			// The compensated path must really reach a place where native
			// CategorizePosition can offer the held jump on the next segment.
			const Vector correctedEnd = rewind + this->air.world * this->segment.dt;
			trace_t repairedPath, ground;
			INavPhysicsInterface::TraceShape(Ray_t(bounds.mins, bounds.maxs), rewind, correctedEnd, &filter, &repairedPath);
			if (!ValidTrace(repairedPath) || repairedPath.m_flFraction < 1.0f
				|| ProbeGround(pawn, correctedEnd, bounds, ground) != GroundProbe::Walkable)
			{
				return;
			}
		}

		// Keep the real movement step, collision solver and ground categorization.
		move->m_vecAbsOrigin = rewind;
		this->air.predicted = false;
		if (uphill)
			++this->uphillFixes;
		else
			++this->edgeFixes;
	}

	void BhopRngFix::AfterAirMove(KZPlayer &player)
	{
		if (this->air.valid && this->Current(player))
		{
			const auto *move = player.currentMoveData;
			this->air.collided |= move->m_TouchList.Count() > 0 || move->m_vecVelocity != this->air.world;
		}
	}

	bool BhopRngFix::Land(KZPlayer &player)
	{
		if (!this->Current(player) || !player.processingMovement || player.processingDuck)
		{
			return false;
		}
		auto *pawn = player.GetPlayerPawn();
		auto *move = player.currentMoveData;
		if (!(pawn->m_fFlags() & FL_ONGROUND) || !move)
		{
			return false;
		}
		this->air.landed = true;

		bbox_t hull;
		player.GetBBoxBounds(&hull);
		const Vector origin = move->m_vecAbsOrigin;
		trace_t ground;
		if (ProbeGround(pawn, origin, hull, ground) != GroundProbe::Walkable || !RngFinite3(ground.m_vEndPos))
		{
			return false;
		}

		const Vector current = move->m_vecVelocity;
		const Vector pawnVelocity = pawn->m_vecAbsVelocity();
		const Vector base = pawn->m_vecBaseVelocity();
		const auto teleport = player.GetLastTeleportTime();
		Vector groundEnd = ground.m_vEndPos;
		groundEnd.z -= 0.03125f; // Keep the existing VNL contact clearance at a zero-gap landing.
		const auto touches = player.triggerService->TouchTriggersAlongPath(origin, groundEnd, hull, true);
		if (ground.m_flFraction > 0.0f)
		{
			this->triggerContacts += touches.started;
			if (!touches.interrupted)
			{
				player.triggerService->TrackLandingPushes(origin, groundEnd, hull);
			}
		}

		// Trigger effects run before gain. Map velocity, origin and carry win.
		if (!this->Current(player) || !this->air.valid || move->m_vecAbsOrigin != origin || move->m_vecVelocity != current
			|| pawn->m_vecAbsVelocity() != pawnVelocity || pawn->m_vecBaseVelocity() != base || player.GetLastTeleportTime() != teleport)
		{
			return true;
		}
		const bool collided = this->air.predicted || this->air.collided || move->m_TouchList.Count() > 0;
		Vector repaired;
		if (RngDownhillVelocity(this->air.world + this->air.deferred - this->air.base, this->air.base, current, base, ground.m_vHitNormal,
				collided, false, repaired))
		{
			move->m_vecVelocity = repaired;
			++this->downhillFixes;
		}
		return true;
	}

	void BhopRngFix::Teleport(KZPlayer &player, const Vector *position, const Vector *velocity)
	{
		if (!position && !velocity)
		{
			return;
		}
		this->pending.Clear();
		if (position && this->Current(player) && player.triggerService->IsExecutingTeleportTouch())
		{
			this->plainTeleports += velocity == nullptr;
			const bool sequential = this->teleports.Register(static_cast<uint64_t>(this->segment.tick) + 1);
			if (!velocity && this->air.valid && this->air.gravity > 0.0f)
			{
				Vector current;
				player.GetVelocity(&current);
				const Vector carry = player.GetPlayerPawn()->m_vecBaseVelocity();
				if (carry == this->air.base && this->pending.Begin(this->pawn.ToInt(), this->process, this->air.world + this->air.deferred, carry,
						this->air.gravity, this->segment.dt, this->air.collided, this->air.landed, sequential))
				{
					this->pending.Observe(*position, current, carry);
				}
			}
		}
		this->air = {};
	}

	void BhopRngFix::RestoreTelehop(KZPlayer &player)
	{
		if (!this->pending.valid)
		{
			return;
		}
		if (!this->Current(player))
		{
			this->pending.Clear();
			return;
		}
		auto *pawn = player.GetPlayerPawn();
		Vector origin, velocity, repaired;
		player.GetOrigin(&origin);
		player.GetVelocity(&velocity);
		if (this->pending.Restore(this->pawn.ToInt(), this->process, origin, velocity, pawn->m_vecBaseVelocity(), repaired))
		{
			if (player.processingMovement)
				player.SetVelocity(repaired);
			else
				pawn->m_vecAbsVelocity(repaired);
			++this->telehopFixes;
		}
	}

	void BhopRngFix::Print(KZPlayer &player) const
	{
		const bool eligible = this->Eligible(player);
		constexpr auto format = "[bhop] rngfix eligible=%d downhill=%llu uphill=%llu edge=%llu triggerjump=%llu telehop=%llu rate=%d\n";
		const auto downhill = static_cast<unsigned long long>(this->downhillFixes);
		const auto uphill = static_cast<unsigned long long>(this->uphillFixes);
		const auto edge = static_cast<unsigned long long>(this->edgeFixes);
		const auto trigger = static_cast<unsigned long long>(this->triggerContacts);
		const auto telehop = static_cast<unsigned long long>(this->telehopFixes);
		const int tickrate = PlayerTickrate(&player);
		player.PrintConsole(false, false, format, eligible, downhill, uphill, edge, trigger, telehop, tickrate);
		META_CONPRINTF(format, eligible, downhill, uphill, edge, trigger, telehop, tickrate);
		constexpr auto predictions = "[bhop] rngfix predicted=%llu first_dest=%llu first_trace=%llu plain_teleports=%llu missed_push=%llu native_push_sync=%llu flat_seam=%llu\n";
		const auto predicted = static_cast<unsigned long long>(this->predictedContacts);
		const auto firstDest = static_cast<unsigned long long>(this->suppliedDestinations);
		const auto firstTrace = static_cast<unsigned long long>(this->suppliedTraces);
		const auto plain = static_cast<unsigned long long>(this->plainTeleports);
		const auto missedPush = static_cast<unsigned long long>(player.triggerService->GetMissedLandingPushes());
		const auto nativePushSync = static_cast<unsigned long long>(player.triggerService->GetSyncedLandingPushes());
		player.PrintConsole(false, false, predictions, predicted, firstDest, firstTrace, plain, missedPush, nativePushSync, static_cast<unsigned long long>(this->flatSeamFixes));
		META_CONPRINTF(predictions, predicted, firstDest, firstTrace, plain, missedPush, nativePushSync, static_cast<unsigned long long>(this->flatSeamFixes));
	}
}
