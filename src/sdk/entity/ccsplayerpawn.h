#pragma once

#include "cbaseplayerpawn.h"
#include "sdk/econ/ceconitemview.h"

class CCSPlayerPawnBase : public CBasePlayerPawn
{
public:
	DECLARE_SCHEMA_CLASS_ENTITY(CCSPlayerPawnBase);
};

class CCSPlayer_AimPunchServices : public CPlayerPawnComponent
{
public:
	virtual ~CCSPlayer_AimPunchServices() = 0;
	DECLARE_SCHEMA_CLASS_ENTITY(CCSPlayer_AimPunchServices)
	SCHEMA_FIELD(QAngle, m_predictableBaseAngle)
};

class CCSPlayerPawn : public CCSPlayerPawnBase
{
public:
	DECLARE_SCHEMA_CLASS_ENTITY(CCSPlayerPawn);
	SCHEMA_FIELD(float, m_ignoreLadderJumpTime)
	SCHEMA_FIELD(float, m_flVelocityModifier)
	SCHEMA_FIELD(i32, m_iShotsFired)
	SCHEMA_FIELD(bool, m_bIsScoped)
	SCHEMA_FIELD(CCSPlayer_AimPunchServices *, m_pAimPunchServices)

	SCHEMA_FIELD(QAngle, m_angEyeAngles)
	SCHEMA_FIELD(bool, m_bLeftHanded)

	SCHEMA_FIELD(CEconItemView, m_EconGloves);
	SCHEMA_FIELD(uint8, m_nEconGlovesChanged);

	SCHEMA_FIELD(float, m_flViewmodelOffsetX);
	SCHEMA_FIELD(float, m_flViewmodelOffsetY);
	SCHEMA_FIELD(float, m_flViewmodelOffsetZ);
	SCHEMA_FIELD(float, m_flViewmodelFOV);

	void Respawn()
	{
		CALL_VIRTUAL(void, g_pGameConfig->GetOffset("Respawn"), this);
	}
};
