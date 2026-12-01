#include "kz_paint.h"
#include "../language/kz_language.h"
#include "../option/kz_option.h"
#include "utils/simplecmds.h"
#include "utils/utils.h"
#include "sdk/tracefilter.h"
#include "sdk/navphysicsinterface.h"
#include "sdk/cglobalsymbol.h"
#include "sdk/recipientfilters.h"
#include "utils/logging.h"
#include "bspflags.h"
#include "kz/hud/layout/quickmenu.h"

void KZPaintService::Reset()
{
	// ВАЖНО: префы (paintColor/paintSize/showAllPaint) здесь НЕ трогаем — Reset()
	// дёргается на смене карты/пересоздании игрока (KZPlayer::Reset) и запись
	// дефолтов затирала выбор игрока в prefs (уезжал в БД дефолтный красный).
	// Сбрасываем только сессионное состояние.
	this->autoPaintEnabled = false;
	this->hasLastAutoPaintPosition = false;
	this->nextAutoPaintTime = 0.0;
}

Color KZPaintService::GetColor() const
{
	u32 colorData = player->optionService->GetPreferenceInt("paintColor", 0xFF0000FF); // Default to red
	u8 r = (colorData >> 24) & 0xFF;
	u8 g = (colorData >> 16) & 0xFF;
	u8 b = (colorData >> 8) & 0xFF;
	u8 a = colorData & 0xFF;
	return Color(r, g, b, a);
}

f32 KZPaintService::GetSize() const
{
	return (f32)player->optionService->GetPreferenceFloat("paintSize", DEFAULT_PAINT_SIZE);
}

bool KZPaintService::SetColor(const char *colorName)
{
	if (!colorName)
	{
		return false;
	}

	Color color;
	if (!utils::ParseColorName(colorName, color))
	{
		return false;
	}

	u32 colorData = ((u32)color.r() << 24) | ((u32)color.g() << 16) | ((u32)color.b() << 8) | (u32)color.a();
	player->optionService->SetPreferenceInt("paintColor", colorData);
	return true;
}

bool KZPaintService::SetColorRGB(u8 r, u8 g, u8 b, u8 a)
{
	u32 colorData = ((u32)r << 24) | ((u32)g << 16) | ((u32)b << 8) | (u32)a;
	player->optionService->SetPreferenceInt("paintColor", colorData);
	return true;
}

bool KZPaintService::SetSize(f32 value)
{
	if (value <= 0.0f)
	{
		return false;
	}

	player->optionService->SetPreferenceFloat("paintSize", value);
	return true;
}

const char *KZPaintService::GetColorName() const
{
	Color color = GetColor();

	if (color.r() == 255 && color.g() == 0 && color.b() == 0)
	{
		return "Red";
	}
	if (color.r() == 255 && color.g() == 255 && color.b() == 255)
	{
		return "White";
	}
	if (color.r() == 0 && color.g() == 0 && color.b() == 0)
	{
		return "Black";
	}
	if (color.r() == 0 && color.g() == 0 && color.b() == 255)
	{
		return "Blue";
	}
	if (color.r() == 165 && color.g() == 42 && color.b() == 42)
	{
		return "Brown";
	}
	if (color.r() == 0 && color.g() == 128 && color.b() == 0)
	{
		return "Green";
	}
	if (color.r() == 255 && color.g() == 255 && color.b() == 0)
	{
		return "Yellow";
	}
	if (color.r() == 128 && color.g() == 0 && color.b() == 128)
	{
		return "Purple";
	}

	return "Custom";
}

bool KZPaintService::ShouldShowAllPaint() const
{
	return this->player->optionService->GetPreferenceBool("showAllPaint", false);
}

bool KZPaintService::IsAutoPaintEnabled() const
{
	return this->autoPaintEnabled;
}

void KZPaintService::OnGameFrame()
{
	for (i32 i = 1; i <= MAXPLAYERS; i++)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(i);
		if (!player || !player->paintService)
		{
			continue;
		}

		KZ::quickmenu::FlushPaint(player);
		player->paintService->TryAutoPaint();
	}
}

void KZPaintService::ToggleAutoPaint()
{
	this->autoPaintEnabled = !this->autoPaintEnabled;
	if (this->autoPaintEnabled)
	{
		this->hasLastAutoPaintPosition = false;
		this->nextAutoPaintTime = 0.0;
	}
}

void KZPaintService::ToggleShowAllPaint()
{
	bool newValue = !this->player->optionService->GetPreferenceBool("showAllPaint", false);
	this->player->optionService->SetPreferenceBool("showAllPaint", newValue);
}

// Commands

#define KZ_PAINT_TRACE_DISTANCE 32768.0f
#define KZ_PAINT_DIAG_INTERVAL  1.0

void KZPaintService::LogPaintTrace(const trace_t &tr, bool hit, const char *how)
{
	const f64 now = g_pKZUtils->GetGlobals()->curtime;
	this->pendingPaintDiag = false;
	if (now < this->nextPaintDiagTime && this->nextPaintDiagTime - now <= KZ_PAINT_DIAG_INTERVAL)
	{
		return;
	}
	this->nextPaintDiagTime = now + KZ_PAINT_DIAG_INTERVAL;
	this->pendingPaintDiag = hit;
	const char *cls = (hit && tr.m_pEnt) ? tr.m_pEnt->GetClassname() : "-";
	KZ_LOG_INFO(LogChannel::General,
				"[cyb] paint_trace steam_id=%llu how=%s first=0x%llx retraced=%d hit=%d frac=%.4f start_solid=%d ent=%s contents=0x%llx "
				"pos=%.1f/%.1f/%.1f normal=%.2f/%.2f/%.2f\n",
				this->player->GetSteamId64(), how, (unsigned long long)this->lastFirstContents, this->lastRetraced ? 1 : 0, hit ? 1 : 0, tr.m_flFraction, tr.m_bStartInSolid ? 1 : 0, cls ? cls : "?",
				(unsigned long long)tr.m_nContents, tr.m_vEndPos.x, tr.m_vEndPos.y, tr.m_vEndPos.z, tr.m_vHitNormal.x, tr.m_vHitNormal.y,
				tr.m_vHitNormal.z);
}

bool KZPaintService::TracePaint(trace_t &tr) const
{
	CCSPlayerPawnBase *pawn = static_cast<CCSPlayerPawnBase *>(this->player->GetCurrentPawn());
	if (!pawn)
	{
		return false;
	}

	Vector origin;
	this->player->GetEyeOrigin(&origin);
	QAngle angles = pawn->v_angle();

	Vector forward;
	AngleVectors(angles, &forward);
	Vector endPos = origin + forward * KZ_PAINT_TRACE_DISTANCE;

	CTraceFilterPlayerMovementCS filter(pawn);
	filter.EnableInteractsExcludeLayer(LAYER_INDEX_CONTENTS_PLAYER_CLIP);
	filter.EnableInteractsExcludeLayer(LAYER_INDEX_CONTENTS_PLAYER);
	INavPhysicsInterface::TraceLine(origin, endPos, &filter, &tr);
	this->lastFirstContents = tr.DidHit() ? tr.m_nContents : 0;
	this->lastRetraced = false;

	// Луч упёрся в невидимое (nodraw — невидимые стены и блоки KZ-карт) или в небо: декаль там
	// ложится, но не рисуется, и игрок видит «paint не работает» (жалоба 13.10.2026). Только в этом
	// случае — второй луч сквозь такие слои, чтобы метка легла на видимую поверхность за ними.
	// Первый проход обычный: если у видимой геометрии в физике окажется слой NODRAW, безусловное
	// исключение пропускало бы луч сквозь пол. Что задел первый проход — в paint_trace (first=).
	if (tr.DidHit() && (tr.m_nContents & (CONTENTS_NODRAW | CONTENTS_SKY)))
	{
		filter.EnableInteractsExcludeLayer(LAYER_INDEX_CONTENTS_NODRAW);
		filter.EnableInteractsExcludeLayer(LAYER_INDEX_CONTENTS_SKY);
		tr.Init();
		INavPhysicsInterface::TraceLine(origin, endPos, &filter, &tr);
		this->lastRetraced = true;
	}

	return tr.DidHit();
}

void KZPaintService::PlacePaint()
{
	trace_t tr;
	const bool hit = this->TracePaint(tr);
	this->LogPaintTrace(tr, hit, "manual");
	if (!hit)
	{
		return;
	}

	CGlobalSymbol paintDecal = MakeGlobalSymbol("paint");
	this->pendingPaint = true;
	g_pKZUtils->DecalTrace(&tr, &paintDecal, 0.0f);
	this->pendingPaint = false;
	if (this->pendingPaintDiag)
	{
		// Перехват PostEvent снимает флаг, увидев событие декаля; не снял — движок декаль не отправил.
		KZ_LOG_INFO(LogChannel::General, "[cyb] paint_decal steam_id=%llu delivered=0 reason=no_decal_event\n", this->player->GetSteamId64());
		this->pendingPaintDiag = false;
	}
}

void KZPaintService::TryAutoPaint()
{
	if (!this->autoPaintEnabled)
	{
		return;
	}

	f64 curTime = g_pKZUtils->GetGlobals()->curtime;
	if (curTime < this->nextAutoPaintTime)
	{
		return;
	}
	this->nextAutoPaintTime = curTime + 0.05;

	trace_t tr;
	const bool hit = this->TracePaint(tr);
	if (!hit)
	{
		this->LogPaintTrace(tr, hit, "auto");
		return;
	}

	if (this->hasLastAutoPaintPosition && (tr.m_vEndPos - this->lastAutoPaintPosition).LengthSqr() < 1.0f)
	{
		return;
	}

	this->LogPaintTrace(tr, hit, "auto");
	CGlobalSymbol paintDecal = MakeGlobalSymbol("paint");
	this->pendingPaint = true;
	g_pKZUtils->DecalTrace(&tr, &paintDecal, 0.0f);
	this->pendingPaint = false;
	if (this->pendingPaintDiag)
	{
		KZ_LOG_INFO(LogChannel::General, "[cyb] paint_decal steam_id=%llu delivered=0 reason=no_decal_event\n", this->player->GetSteamId64());
		this->pendingPaintDiag = false;
	}

	this->lastAutoPaintPosition = tr.m_vEndPos;
	this->hasLastAutoPaintPosition = true;
}

SCMD(kz_paint, SCFL_MISC | SCFL_NO_COOLDOWN)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	player->paintService->PlacePaint();
	return true;
}

SCMD(kz_paintcolor, SCFL_PREFERENCE | SCFL_MISC)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);

	if (args->ArgC() < 2)
	{
		player->languageService->PrintChat(true, false, "Paint Color Command Usage");
		player->languageService->PrintChat(true, false, "Current Paint Color", player->paintService->GetColorName(),
										   player->paintService->GetColor().r(), player->paintService->GetColor().g(),
										   player->paintService->GetColor().b());
		return true;
	}

	// Check for predefined colors
	if (player->paintService->SetColor(args->Arg(1)))
	{
		player->languageService->PrintChat(true, false, "Paint Color Set", player->paintService->GetColorName());
		return true;
	}

	// Try to parse as RGB values
	Color c;
	if (utils::ParseColorArgs(args, 1, c))
	{
		player->paintService->SetColorRGB(c.r(), c.g(), c.b(), c.a());
		player->languageService->PrintChat(true, false, "Paint Color RGB Set", c.r(), c.g(), c.b(), c.a());
		return true;
	}

	player->languageService->PrintChat(true, false, "Paint Color Command Usage");
	return true;
}

SCMD(kz_paintsize, SCFL_PREFERENCE | SCFL_MISC)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);

	if (args->ArgC() < 2 || !utils::IsNumeric(args->Arg(1)))
	{
		player->languageService->PrintChat(true, false, "Paint Size Command Usage");
		player->languageService->PrintChat(true, false, "Current Paint Size", player->paintService->GetSize());
		return true;
	}

	f32 value = (f32)atof(args->Arg(1));
	if (player->paintService->SetSize(value))
	{
		player->languageService->PrintChat(true, false, "Paint Size Set", player->paintService->GetSize());
		return true;
	}

	player->languageService->PrintChat(true, false, "Paint Size Command Usage");
	return true;
}

SCMD(kz_togglepaint, SCFL_MISC | SCFL_PREFERENCE)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	player->paintService->ToggleAutoPaint();

	player->languageService->PrintChat(true, false, player->paintService->IsAutoPaintEnabled() ? "Paint Toggle Enabled" : "Paint Toggle Disabled");
	return true;
}

SCMD(kz_showpaint, SCFL_MISC | SCFL_PREFERENCE)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	player->paintService->ToggleShowAllPaint();

	player->languageService->PrintChat(true, false, player->paintService->ShouldShowAllPaint() ? "Show Paint Enabled" : "Show Paint Disabled");
	return true;
}

void KZPaintService::ClearLocalDecals()
{
	IGameEvent *event = interfaces::pGameEventManager->CreateEvent("round_start");
	if (!event)
	{
		return;
	}
	event->SetInt("timelimit", 0);
	event->SetInt("fraglimit", 0);
	event->SetString("objective", "");
	IGameEventListener2 *listener = g_pKZUtils->GetLegacyGameEventListener(this->player->GetPlayerSlot());
	if (listener)
	{
		listener->FireGameEvent(event);
	}
	interfaces::pGameEventManager->FreeEvent(event);
}

SCMD(kz_cleardecals, SCFL_MISC)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	if (player)
	{
		player->paintService->ClearLocalDecals();
	}
	return true;
}
