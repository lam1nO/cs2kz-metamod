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
		void BeforeAirMove(KZPlayer &player, bool hasEngineTrace);
		void AfterAirMove(KZPlayer &player);
		bool Land(KZPlayer &player);
		void Teleport(KZPlayer &player, const Vector *position, const Vector *velocity);
		void RestoreTelehop(KZPlayer &player);
		void Print(KZPlayer &player) const;
		bool Current(KZPlayer &player) const;

	private:
		bool Eligible(KZPlayer &player) const;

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
		uint64_t uphillFixes = 0, edgeFixes = 0, downhillFixes = 0, triggerContacts = 0, telehopFixes = 0;
	};
}
