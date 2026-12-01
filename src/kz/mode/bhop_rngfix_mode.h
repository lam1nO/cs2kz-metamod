#pragma once

#include "kz/kz.h"
#include "bhop_rngfix.h"
#include "bhop_rules.h"

namespace KZ::bhop
{
	// Mode-local state. CS2KZ still owns every engine movement and trigger call.
	class BhopRngFix
	{
	public:
		void Reset();
		void ClearMove();
		void BeginMove(KZPlayer &player, const MovementSegment &segment);
		void BeforeAirMove(KZPlayer &player, bool hasFirstDest, bool hasFirstTrace);
		void AfterAirMove(KZPlayer &player);
		bool Land(KZPlayer &player);
		void Teleport(KZPlayer &player, const Vector *position, const Vector *velocity);
		void RestoreTelehop(KZPlayer &player);
		void Print(KZPlayer &player) const;
		bool Current(KZPlayer &player) const;
		static bool Eligible(KZPlayer &player);
		static bool GroundContactBelow(CCSPlayerPawn *pawn, const Vector &origin, const bbox_t &hull, Vector &end);

	private:

		struct AirMove
		{
			Vector world, base, deferred;
			float gravity = 0.0f;
			bool valid = false, predicted = false, collided = false, landed = false;
		};

		CEntityHandle pawn {};
		MovementSegment segment {};
		AirMove air {};
		RngTeleportHistory teleports;
		RngTelehopCandidate<Vector> pending;
		uint64_t process = 0;
		uint64_t flatSeamFixes = 0;
		uint64_t uphillFixes = 0, edgeFixes = 0, downhillFixes = 0, triggerContacts = 0, telehopFixes = 0;
		uint64_t predictedContacts = 0, suppliedDestinations = 0, suppliedTraces = 0, plainTeleports = 0;
	};
}
