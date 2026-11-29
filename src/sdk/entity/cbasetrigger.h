#pragma once
#include "cbaseentity.h"
#include "utlsymbollarge.h"

class CBaseTrigger : public CBaseEntity
{
public:
	DECLARE_SCHEMA_CLASS_ENTITY(CBaseTrigger)

	SCHEMA_FIELD(CUtlSymbolLarge, m_iFilterName)
	SCHEMA_FIELD(CHandle<CBaseEntity>, m_hFilter)
	SCHEMA_FIELD(bool, m_bDisabled)

	bool PassesTriggerFilters(CBaseEntity *pOther)
	{
		return CALL_VIRTUAL(bool, g_pGameConfig->GetOffset("PassesTriggerFilters"), this, pOther);
	}
};

// Schema matching the fields used by CS2Fixes (Source2ZE, 2219d747).
class CTriggerPush : public CBaseTrigger
{
public:
	DECLARE_SCHEMA_CLASS_ENTITY(CTriggerPush)

	SCHEMA_FIELD(Vector, m_vecPushDirEntitySpace)
	SCHEMA_FIELD(bool, m_bTriggerOnStartTouch)
	SCHEMA_FIELD(float, m_flSpeed)
};
