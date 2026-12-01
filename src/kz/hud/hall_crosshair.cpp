#include "kz/hud/kz_hud.h"
#include "kz/hud/layout/layout.h"
#include "sdk/entity/ccscustomhudlayout.h"
#include "sdk/entity/ccsplayerpawn.h"
#include "sdk/services.h"
#include "utils/cvarquery.h"
#include "utils/logging.h"

#include <cstdlib>
#include <type_traits>
#include "entitykeyvalues.h"
#include "filesystem.h"

#include "tier0/memdbgon.h"

namespace
{
	using namespace KZ::hallcrosshair;
	constexpr char LayoutPath[] = "panorama/layout/custom_game/cs2kz/hall_crosshair.vxml_c";
	constexpr double QueryInterval = 2.0;
	constexpr double FrameInterval = 1.0 / 32.0;
	constexpr int ClassBudget = HUD_LAYOUT_MAX_INTERNED_STRINGS * 3 / 4;
	constexpr u32 HideAll = 1u << 2;
	constexpr u32 HideCrosshair = 1u << 8;

	template<auto Field>
	void Assign(Settings &settings, float value)
	{
		using T = std::remove_reference_t<decltype(settings.*Field)>;
		settings.*Field = static_cast<T>(value);
	}

	struct Setting
	{
		const char *name;
		void (*assign)(Settings &, float);
		bool optional {};
	};

	constexpr Setting Convars[] = {
		{"cl_crosshairstyle", Assign<&Settings::style>},
		{"cl_crosshair_length", Assign<&Settings::length>},
		{"cl_crosshair_thickness", Assign<&Settings::thickness>},
		{"cl_crosshair_gap", Assign<&Settings::gap>},
		{"cl_crosshair_drawoutline", Assign<&Settings::outline>},
		{"cl_crosshaircolor_r", Assign<&Settings::red>},
		{"cl_crosshaircolor_g", Assign<&Settings::green>},
		{"cl_crosshaircolor_b", Assign<&Settings::blue>},
		{"cl_crosshaircolor_a", Assign<&Settings::alpha>},
		{"cl_crosshairoutline_r", Assign<&Settings::outlineRed>},
		{"cl_crosshairoutline_g", Assign<&Settings::outlineGreen>},
		{"cl_crosshairoutline_b", Assign<&Settings::outlineBlue>},
		{"cl_crosshairoutline_a", Assign<&Settings::outlineAlpha>},
		{"cl_crosshair_dynamic_spread_limit", Assign<&Settings::dynamicLimit>},
		{"cl_crosshair_dynamic_splitdist", Assign<&Settings::splitDistance>},
		{"cl_crosshair_dynamic_maxdist_splitratio", Assign<&Settings::splitRatio>},
		{"cl_crosshair_dynamic_splitalpha_innermod", Assign<&Settings::innerAlpha>},
		{"cl_crosshair_dynamic_splitalpha_outermod", Assign<&Settings::outerAlpha>},
		{"cl_crosshairdot", Assign<&Settings::dot>},
		{"cl_crosshair_t", Assign<&Settings::tStyle>},
		{"cl_crosshair_recoil", Assign<&Settings::recoil>},
		{"crosshair", Assign<&Settings::clientVisible>, true},
		{"cl_crosshair_screen_height", [](Settings &settings, float value) {
			 settings.viewportScale = 1080.0f / Clamp(value, 240.0f, 2160.0f);
		 }, true}
	};

	bool ParseValue(const char *text, float &value)
	{
		if (!text)
		{
			return false;
		}
		if (V_stricmp(text, "true") == 0 || V_stricmp(text, "false") == 0)
		{
			value = V_stricmp(text, "true") == 0 ? 1.0f : 0.0f;
			return true;
		}
		char *end = nullptr;
		value = std::strtof(text, &end);
		return end != text && *end == '\0' && std::isfinite(value) && std::abs(value) <= 16384.0f;
	}

	bool SetClass(CCSCustomHudLayout *layout, const char *panel, const char *name, bool enabled)
	{
		return layout->SetHasClass(panel, name, enabled ? k_eHudPanelClassStatus_HasClass : k_eHudPanelClassStatus_DoesNotHaveClass);
	}

	bool ReplaceClass(CCSCustomHudLayout *layout, const char *panel, const char *family, int before, int after, bool hadValue)
	{
		if (hadValue && before == after)
		{
			return true;
		}
		char value[40];
		if (hadValue)
		{
			V_snprintf(value, sizeof(value), "xh-%s-%d", family, before);
			if (!SetClass(layout, panel, value, false))
			{
				return false;
			}
		}
		V_snprintf(value, sizeof(value), "xh-%s-%d", family, after);
		return SetClass(layout, panel, value, true);
	}

	bool ApplyDrawing(CCSCustomHudLayout *layout, Drawing &before, const Drawing &after)
	{
		for (int index = 0; index < std::max(before.count, after.count); ++index)
		{
			char panel[24], ring[24];
			V_snprintf(panel, sizeof(panel), "xh_part_%d", index);
			V_snprintf(ring, sizeof(ring), "xh_ring_%d", index);
			const bool wasVisible = index < before.count;
			if (index >= after.count)
			{
				if (!SetClass(layout, panel, "hidden", true))
				{
					return false;
				}
				continue;
			}
			Part &old = before.parts[index];
			const Part &next = after.parts[index];
			const bool hadValue = old.width > 0;
			if (wasVisible && old == next)
			{
				continue;
			}
			const bool stroke = next.border > 0;
			const bool changedShape = (old.border > 0) != stroke;
			if (!ReplaceClass(layout, panel, "x", old.x, next.x, hadValue)
				|| !ReplaceClass(layout, panel, "y", old.y, next.y, hadValue)
				|| !ReplaceClass(layout, panel, "w", old.width, next.width, hadValue)
				|| !ReplaceClass(layout, panel, "h", old.height, next.height, hadValue)
				|| !ReplaceClass(layout, panel, "a", old.alpha, next.alpha, hadValue)
				|| !ReplaceClass(layout, ring, "a", old.alpha, next.alpha, hadValue)
				|| !ReplaceClass(layout, panel, "color", old.color, next.color, hadValue)
				|| !ReplaceClass(layout, ring, "color", old.color, next.color, hadValue)
				|| !ReplaceClass(layout, ring, "border", std::max(1, old.border), std::max(1, next.border), hadValue))
			{
				return false;
			}
			if ((!hadValue || changedShape)
				&& (!SetClass(layout, panel, "xh-rect", !stroke) || !SetClass(layout, ring, "hidden", !stroke)))
			{
				return false;
			}
			if ((!hadValue || old.rounded != next.rounded) && !SetClass(layout, ring, "xh-rounded", next.rounded))
			{
				return false;
			}
			if ((!hadValue || old.halfOutline != next.halfOutline)
				&& !SetClass(layout, ring, "xh-half-outline", next.halfOutline))
			{
				return false;
			}
			if (!wasVisible && !SetClass(layout, panel, "hidden", false))
			{
				return false;
			}
			old = next;
		}
		before.count = after.count;
		return true;
	}
}

void KZHUDService::DestroyHallCrosshair()
{
	auto &state = this->hallCrosshair;
	if (state.layout.IsValid() && GameEntitySystem())
	{
		if (auto *entity = state.layout.Get())
		{
			g_pKZUtils->RemoveEntity(entity);
		}
	}
	state.layout = nullptr;
	state.visible = {};
}

void KZHUDService::ResetHallCrosshair()
{
	this->DestroyHallCrosshair();
	for (const i32 cookie : this->hallCrosshair.cookies)
	{
		if (cookie)
		{
			cvarquery::Cancel(this->player->GetPlayerSlot(), cookie);
		}
	}
	this->hallCrosshair = {};
}

void KZHUDService::UpdateHallCrosshair()
{
	auto &state = this->hallCrosshair;
	if (!KZ::hallcrosshair::ShouldDraw(this->nativeHudMask & HideAll, this->nativeHudMask & HideCrosshair,
									  (this->nativeHudMask & HideAll) && this->player->IsAlive())
		|| this->player->IsFakeClient() || !this->player->IsInGame() || !IsMHUDAvailable())
	{
		if (state.layout.IsValid() || state.ready || state.querying)
		{
			this->ResetHallCrosshair();
		}
		return;
	}

	auto *pawn = this->player->GetPlayerPawn();
	if (!pawn)
	{
		this->ResetHallCrosshair();
		return;
	}

	const auto *globals = g_pKZUtils->GetServerGlobals();
	const double now = globals->realtime;
	if (now >= state.nextQuery)
	{
		constexpr size_t count = std::size(Convars);
		static_assert(count < 32);
		for (size_t index = 0; index < count; ++index)
		{
			if (state.cookies[index])
			{
				cvarquery::Cancel(this->player->GetPlayerSlot(), state.cookies[index]);
				state.cookies[index] = 0;
			}
		}
		state.pendingSettings = {};
		state.received = state.failed = 0;
		state.querying = true;
		state.nextQuery = now + QueryInterval;
		for (size_t index = 0; index < count; ++index)
		{
			const bool sent = cvarquery::Query(this->player->GetPlayerSlot(), Convars[index].name,
				[index](CPlayerSlot slot, cvarquery::Status status, const char *name, const char *text) {
					KZPlayer *player = g_pKZPlayerManager->ToPlayer(slot);
					if (!player || !player->hudService->hallCrosshair.querying)
					{
						return;
					}
					auto &crosshair = player->hudService->hallCrosshair;
					crosshair.cookies[index] = 0;
					const Setting &setting = Convars[index];
					float value;
					if (status == cvarquery::Status::ValueIntact && name && V_strcmp(name, setting.name) == 0 && ParseValue(text, value))
					{
						setting.assign(crosshair.pendingSettings, value);
					}
					else if (!setting.optional)
					{
						crosshair.failed |= 1u << index;
					}
					crosshair.received |= 1u << index;
				}, &state.cookies[index]);
			if (!sent)
			{
				state.received |= 1u << index;
				if (!Convars[index].optional)
				{
					state.failed |= 1u << index;
				}
			}
		}
	}
	constexpr u32 replies = (1u << std::size(Convars)) - 1;
	if (state.querying && state.received == replies)
	{
		state.querying = false;
		if (state.failed == 0)
		{
			state.settings = state.pendingSettings;
			state.ready = true;
			state.nextFrame = now;
		}
	}
	if (!state.ready || !state.settings.clientVisible || pawn->m_bIsScoped())
	{
		this->DestroyHallCrosshair();
		return;
	}

	const int shots = pawn->m_iShotsFired();
	if (shots > state.shots)
	{
		state.lastShot = now;
	}
	state.shots = shots;
	if (now < state.nextFrame)
	{
		return;
	}
	state.nextFrame = now + FrameInterval;
	const float speed = pawn->m_vecAbsVelocity().Length2D();
	const float motion = std::min(speed, 300.0f) / 18.0f + ((pawn->m_fFlags() & FL_ONGROUND) ? 0.0f : 10.0f);
	const float shot = state.lastShot > 0 ? Clamp(8.0f - static_cast<float>(now - state.lastShot) * 28.0f, 0.0f, 8.0f) : 0.0f;
	Drawing drawing = Build(state.settings, {motion + shot, shot});
	float horizontal = 0, vertical = 0;
	// Server aim punch is the closest independent state to the client's prediction. It does
	// not include client interpolation or the exact camera projection at the client frame.
	if (auto *punch = state.settings.recoil ? pawn->m_pAimPunchServices() : nullptr)
	{
		const QAngle angle = punch->m_predictableBaseAngle();
		if (std::isfinite(angle.x) && std::isfinite(angle.y))
		{
			constexpr float radians = 0.017453293f;
			horizontal = -480.0f * std::tan(Clamp(angle.y, -40.0f, 40.0f) * radians);
			vertical = 480.0f * std::tan(Clamp(angle.x, -40.0f, 40.0f) * radians);
		}
	}
	const float scale = state.settings.viewportScale;
	const auto pixels = [scale](float value) { return static_cast<int>(std::lround(value * scale)); };
	for (int index = 0; index < drawing.count; ++index)
	{
		auto &part = drawing.parts[index];
		part.x = Clamp(pixels(part.x + horizontal), -MaxLayoutDimension, MaxLayoutDimension);
		part.y = Clamp(pixels(part.y + vertical), -MaxLayoutDimension, MaxLayoutDimension);
		part.width = Clamp(pixels(part.width), 1, MaxLayoutDimension);
		part.height = Clamp(pixels(part.height), 1, MaxLayoutDimension);
		part.border = part.border == 0 ? 0 : Clamp(pixels(part.border), 1, 144);
	}

	if (drawing.count == 0)
	{
		this->DestroyHallCrosshair();
		return;
	}
	auto *layout = static_cast<CCSCustomHudLayout *>(state.layout.Get());
	auto *layoutState = layout ? layout->GetGlobalLayoutState() : nullptr;
	if (layout && (layout->m_vecClassNames().Count() >= ClassBudget
				   || (layoutState && layoutState->m_vecHasClasses().Count() >= ClassBudget)))
	{
		this->DestroyHallCrosshair();
		layout = nullptr;
	}
	if (!layout)
	{
		if (now < state.nextLayoutCheck)
		{
			return;
		}
		if (!g_pFullFileSystem || !g_pFullFileSystem->FileExists(LayoutPath, "GAME"))
		{
			state.nextLayoutCheck = now + QueryInterval;
			return;
		}
		layout = KZ::hud::CreatePrivateLayout();
		if (!layout)
		{
			state.nextLayoutCheck = now + QueryInterval;
			return;
		}
		auto *keys = new CEntityKeyValues;
		keys->SetString("layout", LayoutPath);
		layout->DispatchSpawn(keys);
		state.layout = layout;
		state.visible = {};
	}
	if (!ApplyDrawing(layout, state.visible, drawing))
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb] hall_crosshair_update_failed reason=layout_class_limit slot=%i\n", this->player->GetPlayerSlot().Get());
		this->DestroyHallCrosshair();
		return;
	}
}
