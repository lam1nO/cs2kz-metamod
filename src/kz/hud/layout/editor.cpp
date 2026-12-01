#include "kz/hud/layout/quickmenu.h"
// Редактор худа `!hud` (спека 2026-09-26-hud-editor-options §3.2/§4.5). Живёт на сущности окна
// !options (ownedMenuLayout, cyber/options.xml, корень edit_root): одна сущность, один режим в
// момент времени, тот же курсорный захват и те же пять путей его снятия (шапка layout/menu.cpp).
//
// Экран редактора:
//   - edit_hud — реплика худа: каждый элемент — кнопка e_<name> (позиция/прозрачность/показ,
//     класс sel у выбранного), внутри те же панели, что в mhud.xml, с префиксом x_ (текст, кегль,
//     шрифт, цвет, обводка). Классы ставит ТОТ ЖЕ код, что у настоящего худа
//     (ApplyLayoutElementTo/ApplyTimerDelta/ApplyKeysLook/ApplyPbWrCells/ApplyShowPosLines), со
//     своими кэшами editorElements/editorKeys/editorExtra. Тексты — плейсхолдеры (таймер идёт),
//     PB/WR, showpos и курс — настоящие, если есть.
//   - edit_grid — 64×36 кнопок g{c}_{r}: клик ставит ВЫБРАННЫЙ элемент центром в ячейку. Классов и
//     переменных на ячейки сервер не ставит никогда (бюджет интернирования, menu.cpp).
//   - edit_list — строки элементов el{i} (клик выбирает) с тумблерами et{i}, «Сбросить всё» (через confirm_popup), «Готово»;
//     в шапке ⇄ ed_side (док на другую сторону) и × ed_close.
//   - edit_props — свойства выбранного: стрелки с шагом 1/5, кегль, шрифт (list_popup), цвет
//     (color_popup), цвета дельты (только таймер), прозрачность, обводка, сброс элемента и общие
//     строки поведения: тумблеры ep_trow*, степпер ep_srow, сегменты ep_grow (у кого что —
//     таблицы GetEditorToggles/GetEditorSegments/HasEditorStepper ниже).
//
// Позиции элементов хранятся в процентах ОТ ЦЕНТРА экрана (.element — центр + x/y классы
// positions.css, layout/prefs.cpp): видимая область — -50..50. Сетка отдаёт проценты от
// левого-верхнего угла (KZ::hudfmt::GridCellToPercent, 0..100) — перевод здесь, в EditorSetPos.
//
// Настоящий худ на время редактора снесён (DrawPanels гасит ownedLayout, пока editorOpen) и
// пересоздаётся с force на первом такте после закрытия — отдельный флаг «принудительно
// перерисовать» не нужен: свежая сущность и так пересылает всё.
#include "kz/hud/layout/layout.h"
#include "kz/hud/layout/menu.h"
#include "kz/hud/layout/panorama_tables.h"
#include "kz/hud/hud_format.h"
#include "kz/hud/share/hud_share.h"
#include "kz/option/kz_option.h"
#include "kz/hud/layout/gsmenu.h"
#include "kz/option/menu/model.h"
#include "kz/language/kz_language.h"
#include "kz/mode/kz_mode.h"
#include "kz/mode/kz_bhop.h"
#include "kz/style/kz_style.h"
#include "sdk/entity/ccscustomhudlayout.h"
#include "utils/utils.h"
#include "utils/logging.h"
#include "cs2kz.h"

#include "tier0/memdbgon.h"

// Реплика элемента в cyber/options.xml. Порядок = LayoutElement (Timer, Speed, Prespeed, Keys,
// Checkpoint, LeadProgress, PbWr, ShowPos, Course, RunType, бейджи PERF/JB/CJ/JOF) — он же
// порядок el{i}/et{i}. Реплика бейджа e_b_* — только отцепленного: прицепленный виден в полосе
// x_mhud_ind внутри e_prespeed.
struct EditorReplicaDef
{
	const char *buttonId; // e_<name>: позиция, прозрачность, hidden, sel
	const char *labelId;  // x_<панель mhud.xml>: текст/кегль/шрифт/цвет/обводка
	const char *varName;
	const char *tagVar;  // {s:tag_*} — ярлык над рамкой
	const char *nameKey; // фраза имени элемента (ярлык, список, заголовок панели свойств)
};

// clang-format off
static_global const EditorReplicaDef EDITOR_REPLICA[(i32)LayoutElement::Count] =
{
	{"e_timer",        "x_mhud_timer",        "timer",        "tag_timer",        "HUD Editor - Element Timer"},
	{"e_speed",        "x_mhud_speed",        "speed",        "tag_speed",        "HUD Editor - Element Speed"},
	{"e_prespeed",     "x_mhud_prespeed",     "prespeed",     "tag_prespeed",     "HUD Editor - Element Prespeed"},
	{"e_keys",         "x_mhud_keys",         "keys",         "tag_keys",         "HUD Editor - Element Keys"},
	{"e_checkpoint",   "x_mhud_checkpoint",   "checkpoint",   "tag_checkpoint",   "HUD Editor - Element Checkpoint"},
	{"e_leadprogress", "x2_mhud_progress_pct", "progress",     "tag_leadprogress", "HUD Editor - Element LeadProgress"},
	{"e_pbwr",         "x2_mhud_pbwr",        "pbwr",         "tag_pbwr",         "HUD Editor - Element PbWr"},
	{"e_showpos",      "x_mhud_showpos",      "pos",          "tag_showpos",      "HUD Editor - Element ShowPos"},
	{"e_course",       "x2_mhud_course",      "course",       "tag_course",       "HUD Editor - Element Course"},
	{"e_runtype",      "x2_mhud_runtype",     "runtype",      "tag_runtype",      "HUD Editor - Element RunType"},
	{"e_b_perf",       "x2_mhud_b_perf",      "b_perf",       "tag_b_perf",       "HUD Editor - Element BadgePerf"},
	{"e_b_jb",         "x2_mhud_b_jb",        "b_jb",         "tag_b_jb",         "HUD Editor - Element BadgeJb"},
	{"e_b_cj",         "x2_mhud_b_cj",        "b_cj",         "tag_b_cj",         "HUD Editor - Element BadgeCj"},
	{"e_b_jof",        "x2_mhud_b_jof",       "b_jof",        "tag_b_jof",        "HUD Editor - Element BadgeJof"},
};
// clang-format on

static constexpr i32 EDITOR_QUICKMENU = (i32)LayoutElement::Count;

static_assert(KZ_ARRAYSIZE(EDITOR_REPLICA) == KZ_EDITOR_ITEMS, "el{i}/et{i} разметки — по одному на LayoutElement");

// Доп. цвета элемента в панели свойств: строки ep_xrow1..3 (подпись {s:px1..3}, свотч ep_xc1..3).
// Это состояния элемента, у которых свой цвет помимо основного (ep_color): таймер с ТП/на
// паузе/остановлен, скорость на кроуч-джампе, престрейф perf/jumpbug, клавиши при перекрытии и
// нажатые. До редактора их правила страница элемента в окне; после ужатия раздела пункты
// остались только в скрытых узлах — без этих строк у игрока не было способа их поменять.
// Клик открывает тот же попап цвета, что ep_color/ep_dcol_* (цель — пункт реестра по ключу).
struct EditorExtraColorDef
{
	const char *prefKey;
	const char *phraseKey;
	const Color *def;
};

static_global const char *const EDITOR_XROW_IDS[3] = {"ep_xrow1", "ep_xrow2", "ep_xrow3"};
static_global const char *const EDITOR_XROW_VARS[3] = {"px1", "px2", "px3"};
static_global const char *const EDITOR_XC_IDS[3] = {"ep_xc1", "ep_xc2", "ep_xc3"};

// clang-format off
static_global const EditorExtraColorDef EDITOR_EXTRA_COLORS[(i32)LayoutElement::Count][3] =
{
	/* Timer */      {{"mhudTimerTpColor", "HUD - Menu Label TpColor", &MHUD_DEF_TIMER_TP_COLOR},
	                  {"mhudTimerPausedColor", "HUD - Menu Label PausedColor", &MHUD_DEF_TIMER_PAUSED_COLOR},
	                  {"mhudTimerStoppedColor", "HUD - Menu Label StoppedColor", &MHUD_DEF_TIMER_STOPPED_COLOR}},
	/* Speed */      {{"mhudSpeedCjColor", "HUD - Menu Label CjColor", &MHUD_DEF_CJ_COLOR}},
	/* Prespeed */   {{"mhudPrespeedPerfColor", "HUD - Menu Label PerfColor", &MHUD_DEF_PERF_COLOR},
	                  {"mhudPrespeedJumpbugColor", "HUD - Menu Label JumpbugColor", &MHUD_DEF_JUMPBUG_COLOR}},
	/* Keys */       {{"mhudKeysOverlapColor", "HUD - Menu Label OverlapColor", &MHUD_DEF_KEYS_OVERLAP_COLOR},
	                  {"mhudKeysPressedColor", "HUD - Menu Label PressedColor", &MHUD_DEF_KEYS_PRESSED_COLOR},
	                  {"mhudKeysOverlapGlowColor", "HUD - Menu Label OverlapGlowColor", &MHUD_DEF_KEYS_OVERLAP_GLOW_COLOR}},
	/* Checkpoint, LeadProgress, PbWr, ShowPos, Course, RunType — доп. цветов нет */
};
// clang-format on

static_function const char *EditorElementName(i32 index)
{
	return KZ::bhop::Enabled() && index == (i32)LayoutElement::Checkpoint ? "BHOP - HUD Tickrate" : EDITOR_REPLICA[index].nameKey;
}

// Тумблеры панели свойств: строки ep_trow1..8 по порядку таблицы, лишние строки скрыты. Вид
// клавиш переехал сюда 26.09, поведение остальных элементов (доли, скобки, ячейки PB/WR,
// точность таймера) — 27.09 (решение владельца «всё, что можно вынести — вынести»): изменение
// сразу видно на реплике. gate — тумблер, без которого строка серая и клик мимо (как enabledBy
// пункта реестра). Ключи и дефолты — те же, что у пунктов в узле элемента (hud_prefs.cpp) и у
// RefreshLayoutPrefs.
struct EditorToggleDef
{
	const char *prefKey;
	const char *phraseKey;
	bool def;
	const char *gate;
};

#define KZ_EDITOR_TROWS 8
static_global const char *const EDITOR_TROW_IDS[KZ_EDITOR_TROWS] = {"ep_trow1", "ep_trow2", "ep_trow3", "ep_trow4",
																	 "ep_trow5", "ep_trow6", "ep_trow7", "ep_trow8"};
static_global const char *const EDITOR_TG_IDS[KZ_EDITOR_TROWS] = {"ep_tg1", "ep_tg2", "ep_tg3", "ep_tg4", "ep_tg5", "ep_tg6", "ep_tg7", "ep_tg8"};
static_global const char *const EDITOR_TROW_VARS[KZ_EDITOR_TROWS] = {"pt1", "pt2", "pt3", "pt4", "pt5", "pt6", "pt7", "pt8"};
static_global const char *const EDITOR_SG_IDS[3] = {"ep_sg0", "ep_sg1", "ep_sg2"};
static_global const char *const EDITOR_SG_VARS[3] = {"pg0", "pg1", "pg2"};

// clang-format off
static_global const EditorToggleDef EDITOR_TIMER_TOGGLES[] =
{
	{"hudTimerDetail", "HUD - Menu Label TimerDetail", true, NULL},
};
static_global const EditorToggleDef EDITOR_SPEED_TOGGLES[] =
{
	{"mhudSpeedPrecise", "HUD Editor - Prop Decimals", false, NULL},
};
// Бейджи PERF/JB/CJ — решение владельца 26.09, остальные три — со страницы «Скорость и престрейф».
static_global const EditorToggleDef EDITOR_PRESPEED_TOGGLES[] =
{
	{"mhudPrespeedPrecise",     "HUD Editor - Prop Decimals",    false, NULL},
	{"mhudPrespeedBrackets",    "HUD Editor - Prop Brackets",    false, NULL},
	{"mhudPrespeedHideWalkOff", "HUD Editor - Prop HideWalkOff", false, NULL},
};
static_global const EditorToggleDef EDITOR_KEYS_TOGGLES[] =
{
	{"mhudKeysLetters",     "HUD - Menu Label Letters",       true,  NULL},
	{"mhudKeysSquare",      "HUD Editor - Prop KeysSquare",   true,  NULL},
	{"mhudKeysBorder",      "HUD - Menu Label Border",        false, NULL},
	{"mhudKeysGlow",        "HUD - Menu Label Glow",          false, NULL},
	{"mhudKeysFill",        "HUD - Menu Label Fill",          false, NULL},
	{"hudKeysOverlap",      "HUD - Menu Label Overlap",       true,  NULL},
	{"mhudKeysOverlapAxis", "HUD Editor - Prop KeysAxisOnly", false, "hudKeysOverlap"},
};
// Ячейки PB/WR: все четыре выключены — элемент скрыт целиком (UpdatePbWrElement).
static_global const EditorToggleDef EDITOR_PBWR_TOGGLES[] =
{
	{"hudPbNub", "HUD - Menu Label PbNub", true, NULL},
	{"hudPbPro", "HUD - Menu Label PbPro", true, NULL},
	{"hudWrNub", "HUD - Menu Label WrNub", true, NULL},
	{"hudWrPro", "HUD - Menu Label WrPro", true, NULL},
};
static_global const EditorToggleDef EDITOR_BHOP_PBWR_TOGGLES[] =
{
	{"hudPbNub", "BHOP - HUD PB", true, NULL},
	{"hudWrNub", "BHOP - HUD WR", true, NULL},
};
// Прицепленный бейдж рисуется в полосе у числа престрейфа.
static_global const EditorToggleDef EDITOR_BADGE_PERF_TOGGLES[] = {{"mhudBadgePerfAttach", "HUD Editor - Prop BadgeAttach", true, NULL}};
static_global const EditorToggleDef EDITOR_BADGE_JB_TOGGLES[] = {{"mhudBadgeJbAttach", "HUD Editor - Prop BadgeAttach", true, NULL}};
static_global const EditorToggleDef EDITOR_BADGE_CJ_TOGGLES[] = {{"mhudBadgeCjAttach", "HUD Editor - Prop BadgeAttach", true, NULL}};
static_global const EditorToggleDef EDITOR_BADGE_JOF_TOGGLES[] = {{"mhudBadgeJofAttach", "HUD Editor - Prop BadgeAttach", true, NULL}};
// clang-format on
static_assert(KZ_ARRAYSIZE(EDITOR_KEYS_TOGGLES) <= KZ_EDITOR_TROWS, "строк ep_trow в разметке восемь");
static_assert(KZ_ARRAYSIZE(EDITOR_PRESPEED_TOGGLES) <= KZ_EDITOR_TROWS, "строк ep_trow в разметке восемь");

static_function bool IsEditorElement(i32 sel)
{
	return sel >= 0 && sel < (i32)LayoutElement::Count && IsLayoutElementAvailable((LayoutElement)sel);
}

// Тумблеры панели свойств выбранного элемента; у прочих строк ep_trow нет.
static_function const EditorToggleDef *GetEditorToggles(i32 element, i32 &count)
{
#define KZ_EDITOR_TOGGLES_CASE(e, table) \
	case LayoutElement::e: \
		count = (i32)KZ_ARRAYSIZE(table); \
		return table;
	if (element == (i32)LayoutElement::PbWr && KZ::bhop::Enabled())
	{
		count = KZ_ARRAYSIZE(EDITOR_BHOP_PBWR_TOGGLES);
		return EDITOR_BHOP_PBWR_TOGGLES;
	}
	switch ((LayoutElement)element)
	{
		KZ_EDITOR_TOGGLES_CASE(Timer, EDITOR_TIMER_TOGGLES)
		KZ_EDITOR_TOGGLES_CASE(Speed, EDITOR_SPEED_TOGGLES)
		KZ_EDITOR_TOGGLES_CASE(Prespeed, EDITOR_PRESPEED_TOGGLES)
		KZ_EDITOR_TOGGLES_CASE(Keys, EDITOR_KEYS_TOGGLES)
		KZ_EDITOR_TOGGLES_CASE(PbWr, EDITOR_PBWR_TOGGLES)
		KZ_EDITOR_TOGGLES_CASE(BadgePerf, EDITOR_BADGE_PERF_TOGGLES)
		KZ_EDITOR_TOGGLES_CASE(BadgeJb, EDITOR_BADGE_JB_TOGGLES)
		KZ_EDITOR_TOGGLES_CASE(BadgeCj, EDITOR_BADGE_CJ_TOGGLES)
		KZ_EDITOR_TOGGLES_CASE(BadgeJof, EDITOR_BADGE_JOF_TOGGLES)
		default:
			count = 0;
			return NULL;
	}
#undef KZ_EDITOR_TOGGLES_CASE
}

// Сегменты ep_grow (три кнопки ep_sg0..2): у клавиш — «в покое», у таймера — сравнение. values —
// значение префа за сегментом k: порядок сегментов у сравнения PB/WR/Выкл (как в спеке §4.4),
// а преф — 1/2/0, поэтому индекс сегмента и значение не совпадают.
struct EditorSegDef
{
	const char *prefKey;
	const char *labelKey;
	const char *phrases[3];
	i32 values[3];
};

// clang-format off
static_global const EditorSegDef EDITOR_KEYS_IDLE_SEG =
	{"mhudKeysIdle", "HUD - Menu Label Idle",
	 {"HUD Editor - Prop KeysIdleShow", "HUD Editor - Prop KeysIdleHide", "HUD Editor - Prop KeysIdleUnderscore"}, {0, 1, 2}};
static_global const EditorSegDef EDITOR_TIMER_COMPARE_SEG =
	{"hudTimerCompare", "HUD Editor - Prop Compare",
	 {"HUD Editor - Prop ComparePB", "HUD Editor - Prop CompareWR", "HUD - Menu Label TimerCompare Off"}, {1, 2, 0}};
// clang-format on

static_function const EditorSegDef *GetEditorSegments(i32 sel)
{
	switch (sel)
	{
		case (i32)LayoutElement::Keys:
			return &EDITOR_KEYS_IDLE_SEG;
		case (i32)LayoutElement::Timer:
			return &EDITOR_TIMER_COMPARE_SEG;
		default:
			return NULL;
	}
}

// Текущее значение сегментов — из кэша префов, уже ограниченное читателем (RefreshLayoutPrefs).
static_function i32 GetEditorSegCurrent(i32 sel, const MHUDLayoutPrefs &prefs)
{
	return sel == (i32)LayoutElement::Timer ? prefs.timerCompare : prefs.keysIdle;
}

// Степпер ep_srow — только у клавиш (интервал).
static_function bool HasEditorStepper(i32 sel)
{
	return sel == (i32)LayoutElement::Keys;
}

// Видимая область экрана в процентах от центра (см. шапку).
#define KZ_EDITOR_POS_MIN (-50)
#define KZ_EDITOR_POS_MAX 50
// Плейсхолдер таймера стартует с 01:23.456 и идёт по серверному времени (§4.5).
#define KZ_EDITOR_TIMER_START 83.456
#define KZ_EDITOR_DELTA_PLACEHOLDER 0.312
#define KZ_EDITOR_PROGRESS_PLACEHOLDER 38
#define KZ_EDITOR_PROGRESS_TEXT "38%"
#define KZ_EDITOR_JOF_PLACEHOLDER 1.4f
// Док (список + свойства) уходит влево (dock-l), если выбранный элемент правее 15% от центра и
// ниже верха дока: верх 96 px из 1080 = (96 - 540) / 10.8 ≈ -41 (контракт port2 §4).
#define KZ_EDITOR_DOCK_LEFT_X 15
#define KZ_EDITOR_DOCK_LEFT_Y (-41)
// Ярлык элемента у верхней кромки экрана уходит под рамку (tag-dn).
#define KZ_EDITOR_TAG_DOWN_Y (-44)

#define SLOT_ID(fn, fmt) \
	static_function const char *fn(i32 i) \
	{ \
		static_persist char buf[16]; \
		V_snprintf(buf, sizeof(buf), fmt, i); \
		return buf; \
	}

SLOT_ID(ElPanel, "el%i")
SLOT_ID(EtPanel, "et%i")
SLOT_ID(EnVar, "en%i")
#undef SLOT_ID

// Сторона дока для выбранного элемента — считается только при СМЕНЕ выбранного: перенос элемента
// её не пересчитывает, иначе панели прыгали бы под мышью.
static_function bool EditorDockLeftFor(const MHUDLayoutPrefs &prefs, i32 sel)
{
	if (!IsEditorElement(sel))
	{
		return false;
	}
	const MHUDLayoutPrefs::Element &el = prefs.elements[sel];
	return KZ::hudfmt::ClampEditorPos(el.x) > KZ_EDITOR_DOCK_LEFT_X && KZ::hudfmt::ClampEditorPos(el.y) > KZ_EDITOR_DOCK_LEFT_Y;
}

// === Открытие / закрытие ======================================================================

void KZHUDService::OpenHudEditor()
{
	KZ::quickmenu::Close(this->player);
	if (this->editorOpen)
	{
		return;
	}
	// Сначала снимаем захват настроек, затем редактор может выбрать свою разметку.
	if (this->menuOpen)
	{
		this->CloseLayoutMenu();
	}
	this->RecycleMenuLayoutIfFull();
	bool created = false;
	CCSCustomHudLayout *layout = this->EnsureMenuLayout(created, true);
	if (!layout)
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb] hud_editor_open_denied reason=%s slot=%i\n",
					KZHUDService::IsHudLayoutKillSwitchOff() ? "hud_layout_disabled" : "mhud_unavailable", this->player->GetPlayerSlot().Get());
		this->player->languageService->PrintChat(true, false, "MHUD - Unavailable");
		return;
	}
	if (!layout->GetPlayerLayoutState(this->player->GetPlayerSlot()))
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb] hud_editor_open_denied reason=no_player_layout_state slot=%i\n", this->player->GetPlayerSlot().Get());
		this->player->languageService->PrintChat(true, false, "MHUD - Unavailable");
		return;
	}
	KZ::gsmenu::YieldScopedCapture(this->player);
	this->editorOpen = true;
	this->editorSelected = -1;
	this->editorDockLeft = false;
	this->editorStep = 1;
	this->editorOpenedAt = g_pKZUtils->GetServerGlobals()->curtime;
	this->menuPopup = MenuPopup::None;
	this->menuPopupTarget = NULL;
	this->menuConfirmTarget = NULL;
	// Настоящий худ под редактором не нужен (реплика стоит на его месте) — сносим сразу, DrawPanels
	// держит его снесённым, пока редактор открыт.
	this->DestroyOwnedLayout();
	// Переводит игрока в режим курсора — снятие на всех путях закрытия (шапка layout/menu.cpp).
	layout->SetInputCaptureEnabled(this->player->GetPlayerSlot(), true);
	this->RenderEditor();
}

void KZHUDService::CloseHudEditor()
{
	if (!this->editorOpen)
	{
		return;
	}
	const KZOptItem *it = this->menuPopupTarget;
	if (this->menuPopup != MenuPopup::None && this->menuPopup != MenuPopup::Confirm && it && it->onEdit)
	{
		it->onEdit(this->player, it->tag, false);
	}
	this->editorOpen = false;
	this->editorSelected = -1;
	this->menuPopup = MenuPopup::None;
	this->menuPopupTarget = NULL;
	this->menuConfirmTarget = NULL;
	if (CBaseEntity *ent = this->ownedMenuLayout.Get())
	{
		CCSCustomHudLayout *layout = (CCSCustomHudLayout *)ent;
		this->SetMenuBoolClass(layout, "edit_root", "hidden", this->menuApplied.editHidden, true);
		this->SetMenuBoolClass(layout, "color_popup", "hidden", this->menuApplied.colorPopupHidden, true);
		this->SetMenuBoolClass(layout, "list_popup", "hidden", this->menuApplied.listPopupHidden, true);
		this->SetMenuBoolClass(layout, "confirm_popup", "hidden", this->menuApplied.confirmPopupHidden, true);
		this->SetMenuBoolClass(layout, "pop_dim", "hidden", this->menuApplied.popDimHidden, true);
		// Классы режима редактора: окно !options на той же сущности их видеть не должно.
		this->SetMenuBoolClass(layout, "edit_root", "has-sel", this->menuApplied.editHasSel, false);
		this->SetMenuBoolClass(layout, "edit_root", "dock-l", this->menuApplied.editDockL, false);
		this->SetMenuBoolClass(layout, "color_popup", "ed", this->menuApplied.colorPopupEd, false);
		this->SetMenuBoolClass(layout, "list_popup", "ed", this->menuApplied.listPopupEd, false);
		this->SetMenuBoolClass(layout, "pop_dim", "ed", this->menuApplied.popDimEd, false);
		this->SetMenuBoolClass(layout, "color_popup", "dock-l", this->menuApplied.colorPopupDockL, false);
		this->SetMenuBoolClass(layout, "list_popup", "dock-l", this->menuApplied.listPopupDockL, false);
		this->SetMenuBoolClass(layout, "ep_font", "open", this->menuApplied.epFontOpen, false);
		// Без этой строки игрок остаётся в курсоре навсегда (см. CloseLayoutMenu).
		layout->SetInputCaptureEnabled(this->player->GetPlayerSlot(), false);
	}
	// Настоящий худ пересоздаётся на следующем такте DrawPanels (created → force) уже по свежим префам.
	this->RefreshLayoutPrefs();
}

// === Рендер ===================================================================================

void KZHUDService::RenderEditor()
{
	if (!this->editorOpen)
	{
		return;
	}
	bool created = false;
	CCSCustomHudLayout *layout = this->EnsureMenuLayout(created, true);
	if (!layout)
	{
		return;
	}
	if (!this->menuUsesMovementEditor)
	{
		this->SetMenuBoolClass(layout, "opt_root", "hidden", this->menuApplied.optHidden, true);
	}
	this->SetMenuBoolClass(layout, "edit_root", "hidden", this->menuApplied.editHidden, false);
	// Худ v2: реплика нового оформления (x2_*) включается классом корня редактора — старые версии
	// KZ его не ставят и видят прежнюю реплику (x_*) в исходной разметке.
	this->SetMenuBoolClass(layout, "edit_root", "hud2", this->menuApplied.editHud2, true);

	const char *lang = this->player->languageService->GetLanguage();
	auto phrase = [lang](const char *key) { return KZLanguageService::PrepareMessageWithLang(lang, key); };
	const MHUDLayoutPrefs &prefs = this->GetOwnLayoutPrefs();

	// Статичные подписи (диф-кэш SetMenuVar шлёт их один раз на сущность).
	this->SetMenuVar(layout, "edit_list", "ed_title", phrase("HUD Editor - Title").c_str());
	this->SetMenuVar(layout, "ed_reset_all", "ed_reset", phrase("HUD Editor - Reset").c_str());
	this->SetMenuVar(layout, "ed_done", "ed_done", phrase("HUD Editor - Done").c_str());
	static const char *const propLabels[][2] = {
		{"p_pos", "HUD Editor - Prop Position"}, {"p_step", "HUD Editor - Prop Step"},       {"p_size", "HUD Editor - Prop Size"},
		{"p_font", "HUD Editor - Prop Font"},    {"p_color", "HUD Editor - Prop Color"},     {"p_delta", "HUD Editor - Prop Delta"},
		{"p_opacity", "HUD Editor - Prop Opacity"}, {"p_outline", "HUD Editor - Prop Outline"}, {"p_reset", "HUD Editor - Prop Reset"},
		{"p_hint", "HUD Editor - Prop Hint"},
		// Навбар футера свойств и заголовки групп (вариант B).
		{"ed_key", "HUD Editor - Key"},          {"ed_move", "HUD Editor - Move"},
		{"pg_pos", "HUD Editor - Group Position"}, {"pg_look", "HUD Editor - Group Look"},
		{"pg_col", "HUD Editor - Group Color"},  {"pg_beh", "HUD Editor - Group Behavior"},
	};
	for (const auto &pl : propLabels)
	{
		this->SetMenuVar(layout, "edit_props", pl[0], phrase(pl[1]).c_str());
	}

	this->RenderEditorReplica(layout, false);

	// has-sel — клик по сетке что-то сделает (подсветка ячейки, линия, подпись); dock-l — сторона дока.
	const i32 sel = this->editorSelected;
	const bool bhop = KZ::bhop::Enabled();
	const bool showQuickMenu = KZ::quickmenu::CanEditTab();
	const bool quickMenuSelected = showQuickMenu && sel == EDITOR_QUICKMENU;
	const bool isElement = IsEditorElement(sel);
	this->SetMenuBoolClass(layout, "edit_root", "has-sel", this->menuApplied.editHasSel, isElement || quickMenuSelected);
	this->SetMenuBoolClass(layout, "e_quickmenu", "hidden", this->menuApplied.eQuickMenuHidden, !showQuickMenu);
	this->SetMenuBoolClass(layout, "el_quickmenu", "hidden", this->menuApplied.elQuickMenuHidden, !showQuickMenu);
	this->SetMenuBoolClass(layout, "e_quickmenu", "sel", this->menuApplied.eQuickMenuSelected, quickMenuSelected);
	this->SetMenuBoolClass(layout, "el_quickmenu", "sel", this->menuApplied.elQuickMenuSelected, quickMenuSelected);
	this->SetMenuBoolClass(layout, "edit_props", "position-only", this->menuApplied.positionOnly, quickMenuSelected);
	if (showQuickMenu)
	{
		const auto pos = KZ::quickmenu::GetTabPosition(this->player);
		const auto name = phrase("Quick - Editor Name");
		this->SetMenuVar(layout, "el_quickmenu", "en_quickmenu", name.c_str());
		this->SetLayoutValueClass(layout, "e_quickmenu_pos", this->menuApplied.quickMenuX, pos.x, "x", true);
		this->SetLayoutValueClass(layout, "e_quickmenu_pos", this->menuApplied.quickMenuY, pos.y, "y", true);
		if (quickMenuSelected)
		{
			char buf[48];
			V_snprintf(buf, sizeof(buf), "%i \xC2\xB7 %s%i", 50 + pos.x, pos.y < 0 ? "\xE2\x88\x92" : "", abs(pos.y));
			this->SetMenuVar(layout, "edit_props", "pn", name.c_str());
			this->SetMenuVar(layout, "edit_props", "xy", buf);
		}
	}
	this->SetMenuBoolClass(layout, "edit_root", "dock-l", this->menuApplied.editDockL, this->editorDockLeft);

	// Список элементов: on = элемент включён (и у строки, и у её тумблера).
	for (i32 i = 0; i < KZ_EDITOR_ITEMS; i++)
	{
		const EditorReplicaDef &r = EDITOR_REPLICA[i];
		const bool enabled = prefs.elements[i].enabled;
		this->SetMenuVar(layout, ElPanel(i), EnVar(i), phrase(EditorElementName(i)).c_str());
		this->SetMenuVar(layout, r.buttonId, r.tagVar, phrase(EditorElementName(i)).c_str());
		this->SetMenuBoolClass(layout, ElPanel(i), "on", this->menuApplied.elOn[i], enabled);
		this->SetMenuBoolClass(layout, EtPanel(i), "on", this->menuApplied.etOn[i], enabled);
		this->SetMenuBoolClass(layout, r.buttonId, "sel", this->menuApplied.eSel[i], i == this->editorSelected);
		this->SetMenuBoolClass(layout, r.buttonId, "tag-dn", this->menuApplied.eTagDn[i],
							   KZ::hudfmt::ClampEditorPos(prefs.elements[i].y) <= KZ_EDITOR_TAG_DOWN_Y);
	}
	// sel — строка выбранного элемента, on — по-прежнему «включён»: это разные
	// состояния, у выключенного элемента выбранной строка быть может. Видимость строки
	// задаёт сервер при первом рендере для каждой версии клиентской разметки.
	for (i32 i = 0; i < KZ_EDITOR_LIST_ROWS; i++)
	{
		this->SetLayoutBoolClass(layout, ElPanel(i), "hidden", this->menuApplied.elHidden[i], !IsEditorElement(i));
		this->SetMenuBoolClass(layout, ElPanel(i), "sel", this->menuApplied.elSel[i], i == this->editorSelected);
	}

	// Панель свойств — только при выбранном элементе.
	if (isElement || quickMenuSelected)
	{
		this->SetMenuBoolClass(layout, "ep_step1", "on", this->menuApplied.epStep1, this->editorStep == 1);
		this->SetMenuBoolClass(layout, "ep_step5", "on", this->menuApplied.epStep5, this->editorStep == 5);
		static const char *const freeRows[] = {"ep_gt_pos", "ep_prow_pos", "ep_prow_step", "ep_prow_size",
											  "ep_gt_look", "ep_prow_font", "ep_prow_op", "ep_prow_outline"};
		const bool attached = IsBadgeElement(sel) && prefs.badgeAttach[sel - KZ_BADGE_FIRST];
		for (i32 k = 0; k < (i32)KZ_ARRAYSIZE(freeRows); k++)
		{
			this->SetMenuBoolClass(layout, freeRows[k], "hidden", this->menuApplied.epFreeRowHidden[k], attached);
		}
	}
	if (isElement)
	{
		char buf[48];
		this->SetMenuVar(layout, "edit_props", "pn", phrase(EditorElementName(sel)).c_str());
		this->SetMenuBoolClass(layout, "ep_on", "on", this->menuApplied.epOn, prefs.elements[sel].enabled);
		Color colorDef;
		const char *colorKey = GetElementColorKey((LayoutElement)sel, colorDef);
		{
			const LayoutElementDef &def = GetLayoutElementDef((LayoutElement)sel);
			const MHUDLayoutPrefs::Element &el = prefs.elements[sel];
			// Позиция — проценты от центра, как её видят !hud share и БД, но прижатая к видимой
			// области: так же стоит и реплика (EditorClampStoredPos).
			// Минус типографский (U+2212), как в макете: дефис в «−42 · −5» читается как тире.
			{
				const i32 ex = KZ::hudfmt::ClampEditorPos(el.x), ey = KZ::hudfmt::ClampEditorPos(el.y);
				V_snprintf(buf, sizeof(buf), "%s%i \xC2\xB7 %s%i", ex < 0 ? "\xE2\x88\x92" : "", ex < 0 ? -ex : ex, ey < 0 ? "\xE2\x88\x92" : "",
						   ey < 0 ? -ey : ey);
			}
			this->SetMenuVar(layout, "edit_props", "xy", buf);
			// Тот же текст — в ярлык выбранной рамки. Кэш menuVars ключуется именем: при смене
			// выбранного забываем прошлое значение, иначе новая панель его не получит.
			if (this->menuApplied.exySel != sel)
			{
				this->menuVars.erase("exy");
				this->menuApplied.exySel = sel;
			}
			this->SetMenuVar(layout, EDITOR_REPLICA[sel].buttonId, "exy", buf);
			V_snprintf(buf, sizeof(buf), "%i px", el.size);
			this->SetMenuVar(layout, "edit_props", "sz", buf);
			const char *slug = this->player->optionService->GetPreferenceStr(def.fontKey, def.fontDefault);
			this->SetMenuVar(layout, "ep_font", "font", panorama::GetFontDisplayName(slug, def.fontDefault));
			const char *swatch = colorKey ? panorama::ResolveSwatchClass(this->GetMHUDColorPref(colorKey, colorDef)) : NULL;
			this->SetMenuSwapClass(layout, "ep_color", this->menuApplied.epColor, swatch);
			this->SetMenuBoolClass(layout, "ep_color", "hidden", this->menuApplied.epColorHidden, colorKey == NULL);
			this->SetMenuBoolClass(layout, "ep_prow_color", "hidden", this->menuApplied.epProwColorHidden, colorKey == NULL);
			if (sel == (i32)LayoutElement::Timer)
			{
				this->SetMenuSwapClass(layout, "ep_dcol_ahead", this->menuApplied.epDAhead, panorama::ResolveSwatchClass(prefs.deltaAhead));
				this->SetMenuSwapClass(layout, "ep_dcol_behind", this->menuApplied.epDBehind, panorama::ResolveSwatchClass(prefs.deltaBehind));
			}
			V_snprintf(buf, sizeof(buf), "%i%%", el.opacity);
			this->SetMenuVar(layout, "edit_props", "op", buf);
			this->SetMenuBoolClass(layout, "ep_outline", "on", this->menuApplied.epOutline, el.outline);
		}
		this->SetMenuBoolClass(layout, "ep_drow", "hidden", this->menuApplied.epDrowHidden, sel != (i32)LayoutElement::Timer);
		const bool extraColors = isElement && !(bhop && (sel == (i32)LayoutElement::Speed || sel == (i32)LayoutElement::Prespeed));
		for (i32 k = 0; k < 3; k++)
		{
			const EditorExtraColorDef *xc = extraColors && EDITOR_EXTRA_COLORS[sel][k].prefKey ? &EDITOR_EXTRA_COLORS[sel][k] : NULL;
			if (xc)
			{
				this->SetMenuVar(layout, "edit_props", EDITOR_XROW_VARS[k], phrase(xc->phraseKey).c_str());
				this->SetMenuSwapClass(layout, EDITOR_XC_IDS[k], this->menuApplied.epXc[k],
									   panorama::ResolveSwatchClass(this->GetMHUDColorPref(xc->prefKey, *xc->def)));
			}
			this->SetMenuBoolClass(layout, EDITOR_XROW_IDS[k], "hidden", this->menuApplied.epXrowHidden[k], xc == NULL);
		}
		i32 toggleCount = 0;
		const EditorToggleDef *toggles = GetEditorToggles(sel, toggleCount);
		for (i32 k = 0; k < KZ_EDITOR_TROWS; k++)
		{
			const EditorToggleDef *t = k < toggleCount ? &toggles[k] : NULL;
			if (t)
			{
				this->SetMenuVar(layout, "edit_props", EDITOR_TROW_VARS[k], phrase(t->phraseKey).c_str());
				this->SetMenuBoolClass(layout, EDITOR_TG_IDS[k], "on", this->menuApplied.epTgOn[k],
									   this->player->optionService->GetPreferenceBool(t->prefKey, t->def));
				// Гейт-тумблер с дефолтом true — как IsMenuItemEnabled окна.
				const bool dis = t->gate && !this->player->optionService->GetPreferenceBool(t->gate, true);
				this->SetMenuBoolClass(layout, EDITOR_TROW_IDS[k], "dis", this->menuApplied.epTrowDis[k], dis);
			}
			this->SetMenuBoolClass(layout, EDITOR_TROW_IDS[k], "hidden", this->menuApplied.epTrowHidden[k], t == NULL);
		}
		if (sel == (i32)LayoutElement::Keys)
		{
			this->SetMenuVar(layout, "edit_props", "psl", phrase("HUD Editor - Prop KeysGap").c_str());
			V_snprintf(buf, sizeof(buf), "%i px", prefs.keysGap);
			this->SetMenuVar(layout, "edit_props", "ps", buf);
		}
		const EditorSegDef *seg = GetEditorSegments(sel);
		if (seg)
		{
			const i32 current = GetEditorSegCurrent(sel, prefs);
			this->SetMenuVar(layout, "edit_props", "pgl", phrase(seg->labelKey).c_str());
			for (i32 k = 0; k < 3; k++)
			{
				this->SetMenuVar(layout, "edit_props", EDITOR_SG_VARS[k], phrase(seg->phrases[k]).c_str());
				this->SetMenuBoolClass(layout, EDITOR_SG_IDS[k], "on", this->menuApplied.epSgOn[k], current == seg->values[k]);
			}
		}
		this->SetMenuBoolClass(layout, "ep_srow", "hidden", this->menuApplied.epSrowHidden, !HasEditorStepper(sel));
		this->SetMenuBoolClass(layout, "ep_grow", "hidden", this->menuApplied.epGrowHidden, seg == NULL);
		// Заголовки пустых групп: «Цвет» — ни основного, ни дельты, ни доп. цветов (Тип рана);
		// «Поведение» — ни тумблеров, ни сегментов, ни степпера.
		const bool noColors = colorKey == NULL && sel != (i32)LayoutElement::Timer && !EDITOR_EXTRA_COLORS[sel][0].prefKey;
		this->SetMenuBoolClass(layout, "ep_gt_col", "hidden", this->menuApplied.epGtColHidden, noColors);
		this->SetMenuBoolClass(layout, "ep_gt_beh", "hidden", this->menuApplied.epGtBehHidden,
							   toggleCount == 0 && seg == NULL && !HasEditorStepper(sel));
	}
	// Цвет/шрифт встают на место панели свойств и короче её — без прятанья из-под попапа торчал бы
	// хвост свойств (спека редактора §7: попап закрывает панель целиком).
	const bool dockPopup = this->menuPopup == MenuPopup::Color || this->menuPopup == MenuPopup::List;
	this->SetMenuBoolClass(layout, "edit_props", "hidden", this->menuApplied.propsHidden, (!isElement && !quickMenuSelected) || dockPopup);

	this->RenderMenuPopups(layout);
	// Смена класса панели не доезжает до стилей детей без полного пересчёта (см. RenderMenu).
	layout->GetGlobalLayoutState()->MarkFullChanged();
}

// Текст таймера-плейсхолдера: идёт от 01:23.456, точность — как у настоящего таймера.
static_function void FormatEditorTimer(f64 time, bool detailed, char *out, u32 len)
{
	utils::FormatTime(time, out, len);
	if (!detailed)
	{
		// Как UpdateTimerElement: без hudTimerDetail дробная часть отбрасывается целиком.
		if (char *dot = strchr(out, '.'))
		{
			*dot = '\0';
		}
	}
}

// tickOnly — такт из DrawPanels: только то, что меняется само (таймер, showpos).
void KZHUDService::RenderEditorReplica(CCSCustomHudLayout *layout, bool tickOnly)
{
	const MHUDLayoutPrefs &prefs = this->GetOwnLayoutPrefs();
	auto apply = [&](LayoutElement e, bool show, const char *text, const Color &color)
	{
		const EditorReplicaDef &r = EDITOR_REPLICA[(i32)e];
		// Строки реплики, которым нужен кегль элемента, — как у худа (UpdateLayoutElement).
		const char *sizeRow = e == LayoutElement::Timer ? "x_mhud_timer_row" : (e == LayoutElement::Prespeed ? "x_mhud_prespeed_row" : NULL);
		// Позиция вне -50..50 (старое окно, ±100) увела бы рамку за край экрана — на реплике
		// прижимаем; сохранённое перепишет первая правка элемента (EditorClampStoredPos).
		MHUDLayoutPrefs::Element view = prefs.elements[(i32)e];
		view.x = KZ::hudfmt::ClampEditorPos(view.x);
		view.y = KZ::hudfmt::ClampEditorPos(view.y);
		this->ApplyLayoutElementTo(layout, view, this->editorElements[(i32)e], r.labelId, r.varName, r.buttonId, show && IsLayoutElementAvailable(e) && view.enabled, text, color,
								   false, sizeRow);
	};

	char timer[64];
	const f64 elapsed = MAX(0.0, g_pKZUtils->GetServerGlobals()->curtime - this->editorOpenedAt);
	FormatEditorTimer(KZ_EDITOR_TIMER_START + elapsed, prefs.timerDetailed, timer, sizeof(timer));
	apply(LayoutElement::Timer, true, timer, prefs.timerPro);

	const bool showPos = IsLayoutElementAvailable(LayoutElement::ShowPos) && prefs.elements[(i32)LayoutElement::ShowPos].enabled;
	if (showPos)
	{
		char pos[64];
		char ang[48];
		// Без пешки (смерть/спектейт под редактором) строки держат прошлое значение.
		if (FormatShowPos(this->player, pos, sizeof(pos), ang, sizeof(ang)))
		{
			this->ApplyShowPosLines(layout, "x_", this->editorExtra, pos, ang, prefs.elements[(i32)LayoutElement::ShowPos], prefs.showPosColor);
		}
	}
	apply(LayoutElement::ShowPos, true, NULL, prefs.showPosColor);
	if (tickOnly)
	{
		return;
	}

	// Дельта: «позади» (+0.312, d-behind) — видна, когда в префах выбрано сравнение.
	this->ApplyTimerDelta(layout, "x_", this->editorExtra, prefs, prefs.elements[(i32)LayoutElement::Timer].enabled && prefs.timerCompare != 0,
						  KZ_EDITOR_DELTA_PLACEHOLDER);

	apply(LayoutElement::Speed, true, prefs.speedPrecise ? "327.00" : "327", prefs.speed);
	const char *prespeed = prefs.prespeedBrackets ? (prefs.prespeedPrecise ? "(291.00)" : "(291)") : (prefs.prespeedPrecise ? "291.00" : "291");
	apply(LayoutElement::Prespeed, true, prespeed, prefs.prespeed);
	// Плейсхолдер бейджей: горят PERF, CJ и JOF 1.4 — перф/джамбаг, присед и край видны сразу. JB
	// с PERF одновременно не горит, но выбранный JB показываем вместо PERF — иначе его не видно.
	{
		const bool jbSel = this->editorSelected == (i32)LayoutElement::BadgeJb;
		const bool kz = !KZ::bhop::Enabled();
		const bool indLit[KZ_JUMP_BADGES] = {kz && !jbSel, kz && jbSel, kz, kz};
		this->ApplyJumpIndicators(layout, "x_", this->editorExtra, prefs, prefs.elements[(i32)LayoutElement::Prespeed].enabled, indLit,
								  KZ_EDITOR_JOF_PLACEHOLDER);
		for (i32 b = 0; b < KZ_JUMP_BADGES; b++)
		{
			char badgeText[24];
			FormatJumpBadgeText(b, KZ_EDITOR_JOF_PLACEHOLDER, badgeText, sizeof(badgeText));
			apply((LayoutElement)(KZ_BADGE_FIRST + b), indLit[b] && !prefs.badgeAttach[b], badgeText, prefs.badgeColor[b]);
		}
	}

	// Клавиши: нажаты W, A, J (порядок C W J A S D, как KEY_PANELS в mhud.cpp).
	apply(LayoutElement::Keys, true, NULL, prefs.keys);
	if (prefs.elements[(i32)LayoutElement::Keys].enabled)
	{
		const bool keys[MHUD_KEY_COUNT] = {false, true, true, true, false, false};
		const bool none[MHUD_KEY_COUNT] = {};
		this->ApplyKeysLook(layout, "x_", this->editorKeys, prefs, keys, false, none);
	}

	char cp[48];
	if (const int rate = KZ::bhop::PlayerTickrate(this->player))
	{
		V_snprintf(cp, sizeof(cp), "Tickrate: %d", rate);
	}
	else
	{
		KZ::hudfmt::FormatCheckpointLine(3, 2, cp, sizeof(cp));
	}
	apply(LayoutElement::Checkpoint, true, cp, prefs.checkpoint);
	// «Прогресс»: 38% — плейсхолдер дизайна (подпись, процент и полоса та же запись, что у худа).
	if (prefs.elements[(i32)LayoutElement::LeadProgress].enabled)
	{
		this->ApplyLeadProgressParts(layout, "x2_", this->editorExtra, KZ_EDITOR_PROGRESS_PLACEHOLDER,
									 prefs.elements[(i32)LayoutElement::LeadProgress], prefs.leadProgressColor);
	}
	apply(LayoutElement::LeadProgress, true, KZ_EDITOR_PROGRESS_TEXT, prefs.leadProgressColor);

	// PB/WR — настоящие по курсу игрока, если есть; иначе плейсхолдеры дизайна.
	const bool bhop = KZ::bhop::Enabled();
	const bool cells[4] = {prefs.pbNub, !bhop && prefs.pbPro, prefs.wrNub, !bhop && prefs.wrPro};
	const bool anyCell = cells[0] || cells[1] || cells[2] || cells[3];
	if (anyCell && prefs.elements[(i32)LayoutElement::PbWr].enabled)
	{
		static const char *const detailedPh[4] = {"1:21.900", "1:08.102", "1:25.310", "1:12.744"};
		static const char *const shortPh[4] = {"1:21.90", "1:08.10", "1:25.31", "1:12.74"};
		char buf[4][32];
		const char *texts[4];
		this->BuildPbWrTexts(this->player, GetHudDisplayCourse(this->player), prefs.timerDetailed, prefs.timerDetailed ? detailedPh : shortPh, buf,
							 texts);
		this->ApplyPbWrCells(layout, "x2_", this->editorExtra, texts, cells, prefs.elements[(i32)LayoutElement::PbWr], prefs.pbwrColor);
	}
	apply(LayoutElement::PbWr, anyCell, NULL, prefs.pbwrColor);

	// Курс — настоящий (курс · режим · стили игрока), до первого курса карты — плейсхолдер.
	const KZCourseDescriptor *course = GetHudDisplayCourse(this->player);
	const char *styles[8];
	i32 styleCount = 0;
	for (i32 i = 0; i < this->player->styleServices.Count() && styleCount < (i32)KZ_ARRAYSIZE(styles); i++)
	{
		styles[styleCount++] = this->player->styleServices[i]->GetStyleName();
	}
	char style[96];
	KZ::hudfmt::FormatCourseStyles(styles, styleCount, style, sizeof(style));
	this->ApplyCourseParts(layout, "x2_", this->editorExtra, course ? course->name : "Main",
						   bhop ? "" : (this->player->modeService ? this->player->modeService->GetModeShortName() : "CKZ"), style,
						   prefs.elements[(i32)LayoutElement::Course], prefs.courseColor);
	apply(LayoutElement::Course, true, NULL, prefs.courseColor);
	// Тип рана: PRO (класс rt-pro стоит в разметке реплики статически).
	this->ApplyRunTypeParts(layout, "x2_", this->editorExtra, "PRO", prefs.elements[(i32)LayoutElement::RunType]);
	apply(LayoutElement::RunType, true, NULL, MHUD_DEF_BASE_COLOR);
}

void KZHUDService::TickHudEditor()
{
	if (!this->editorOpen)
	{
		return;
	}
	if (CBaseEntity *ent = this->ownedMenuLayout.Get())
	{
		const bool showQuickMenu = KZ::quickmenu::CanEditTab();
		const auto pos = showQuickMenu ? KZ::quickmenu::GetTabPosition(this->player) : KZ::quickmenu::TabPosition {};
		if (showQuickMenu == this->menuApplied.eQuickMenuHidden
			|| (showQuickMenu && (pos.x != this->menuApplied.quickMenuX || pos.y != this->menuApplied.quickMenuY)))
		{
			this->RenderEditor();
		}
		this->RenderEditorReplica((CCSCustomHudLayout *)ent, true);
	}
}

// === Правки выбранного элемента ================================================================

// Позиция за видимой областью (старое окно позволяло ±100) редактор показывает прижатой к краю
// (RenderEditor/RenderEditorReplica). Сохранённое значение переписываем прижатым на первой же
// правке этого элемента, а не на открытии: просто посмотреть в редактор — не повод менять
// настройки игрока, а после правки показанное и сохранённое обязаны совпасть.
void KZHUDService::EditorClampStoredPos(i32 element)
{
	if (!IsEditorElement(element))
	{
		return;
	}
	const MHUDLayoutPrefs::Element &el = this->GetOwnLayoutPrefs().elements[element];
	const i32 x = KZ::hudfmt::ClampEditorPos(el.x);
	const i32 y = KZ::hudfmt::ClampEditorPos(el.y);
	if (x == el.x && y == el.y)
	{
		return;
	}
	const LayoutElementDef &def = GetLayoutElementDef((LayoutElement)element);
	// Float — тот же тип, что читает RefreshLayoutPrefs (layout/prefs.cpp).
	this->player->optionService->SetPreferenceFloat(def.xKey, (f64)x);
	this->player->optionService->SetPreferenceFloat(def.yKey, (f64)y);
	this->RefreshLayoutPrefs();
}

void KZHUDService::EditorSetPos(i32 element, i32 x, i32 y)
{
	if (element < 0 || element >= (i32)LayoutElement::Count)
	{
		return;
	}
	const LayoutElementDef &def = GetLayoutElementDef((LayoutElement)element);
	// Float — тот же тип, что читает RefreshLayoutPrefs (layout/prefs.cpp).
	x = panorama::SnapToStep(Clamp(x, KZ_EDITOR_POS_MIN, KZ_EDITOR_POS_MAX), -100, 100);
	y = panorama::SnapToStep(Clamp(y, KZ_EDITOR_POS_MIN, KZ_EDITOR_POS_MAX), -100, 100);
	this->player->optionService->SetPreferenceFloat(def.xKey, (f64)x);
	this->player->optionService->SetPreferenceFloat(def.yKey, (f64)y);
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

void KZHUDService::EditorNudge(i32 dx, i32 dy)
{
	if (this->editorSelected == EDITOR_QUICKMENU)
	{
		KZ::quickmenu::NudgeTabPosition(this->player, dx, dy);
		this->RenderEditor();
		return;
	}
	if (!IsEditorElement(this->editorSelected))
	{
		return;
	}
	// От видимой (ограниченной) позиции: из сохранённой -51 шаг вправо ведёт в -49, а не в -50.
	const MHUDLayoutPrefs::Element &el = this->GetOwnLayoutPrefs().elements[this->editorSelected];
	this->EditorSetPos(this->editorSelected, KZ::hudfmt::ClampEditorPos(el.x) + dx, KZ::hudfmt::ClampEditorPos(el.y) + dy);
}

void KZHUDService::EditorStepSize(i32 delta)
{
	if (!IsEditorElement(this->editorSelected))
	{
		return;
	}
	this->EditorClampStoredPos(this->editorSelected);
	const LayoutElementDef &def = GetLayoutElementDef((LayoutElement)this->editorSelected);
	const i32 size = this->GetOwnLayoutPrefs().elements[this->editorSelected].size;
	this->player->optionService->SetPreferenceFloat(def.sizeKey, (f64)panorama::SnapToStep(size + delta, LAYOUT_SIZE_MIN, LAYOUT_SIZE_MAX));
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

void KZHUDService::EditorStepOpacity(i32 delta)
{
	if (!IsEditorElement(this->editorSelected))
	{
		return;
	}
	this->EditorClampStoredPos(this->editorSelected);
	const LayoutElementDef &def = GetLayoutElementDef((LayoutElement)this->editorSelected);
	const i32 opacity = this->GetOwnLayoutPrefs().elements[this->editorSelected].opacity;
	// Int — тот же тип, что читает RefreshLayoutPrefs.
	this->player->optionService->SetPreferenceInt(def.opacityKey, Clamp(opacity + delta, 0, 100));
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

void KZHUDService::EditorToggleOutline()
{
	if (!IsEditorElement(this->editorSelected))
	{
		return;
	}
	this->EditorClampStoredPos(this->editorSelected);
	const LayoutElement e = (LayoutElement)this->editorSelected;
	// Как OutlineOnActivate (hud_prefs.cpp): читает с миграцией старого общего hudOutline.
	this->player->optionService->SetPreferenceBool(GetLayoutElementDef((LayoutElement)this->editorSelected).outlineKey, !this->GetElementOutlinePref(e));
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

void KZHUDService::EditorToggleElement(i32 element)
{
	if (!IsEditorElement(element))
	{
		return;
	}
	this->EditorClampStoredPos(element);
	const LayoutElementDef &def = GetLayoutElementDef((LayoutElement)element);
	this->player->optionService->SetPreferenceBool(def.enabledKey, !this->GetOwnLayoutPrefs().elements[element].enabled);
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

void KZHUDService::EditorResetSelected()
{
	const bool quickMenu = this->editorSelected == EDITOR_QUICKMENU && KZ::quickmenu::CanEditTab();
	if (!quickMenu && !IsEditorElement(this->editorSelected))
	{
		return;
	}
	// Узел элемента в скрытой категории — тот, где лежит его пункт позиции (xKey нигде больше
	// не регистрируется). ResetNode пишет дефолты всех пунктов узла (вкл., позиция, кегль,
	// шрифт, обводка, прозрачность, цвета) — ровно прежняя кнопка «Сброс» страницы элемента.
	KZOptNode *node = KZMenuFindNodeByPref(quickMenu ? KZ::quickmenu::TabXKey : GetLayoutElementDef((LayoutElement)this->editorSelected).xKey);
	if (!node)
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb] hud_editor_reset_denied reason=node_not_found element=%i slot=%i\n", this->editorSelected,
					this->player->GetPlayerSlot().Get());
		return;
	}
	// Откат через обмен худом — как у кнопок сброса страниц (hud_prefs.cpp, SaveUndoBeforeReset).
	if (KZ::hudshare::SaveUndo(this->player))
	{
		this->player->languageService->PrintChat(true, false, "HUD Share - Undo Hint");
	}
	KZ::menu::ResetNode(this->player, node);
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

// Тумблеры панели свойств (строки ep_trow*): преф пишется сразу, реплика перерисовывается тем
// же RenderEditor. Строки нет у выбранного элемента — клик по устаревшему кадру игнорируем.
void KZHUDService::EditorTogglePref(i32 row)
{
	i32 toggleCount = 0;
	const EditorToggleDef *toggles = GetEditorToggles(this->editorSelected, toggleCount);
	if (!toggles || row < 0 || row >= toggleCount)
	{
		return;
	}
	const EditorToggleDef &t = toggles[row];
	if (t.gate && !this->player->optionService->GetPreferenceBool(t.gate, true))
	{
		return;
	}
	this->EditorClampStoredPos(this->editorSelected);
	this->player->optionService->SetPreferenceBool(t.prefKey, !this->player->optionService->GetPreferenceBool(t.prefKey, t.def));
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

// Степпер ep_srow. Клавиши — интервал в px шагом 2, от MHUD_KEYS_GAP_MIN (плотнее, с наложением
// ячеек) до MHUD_KEYS_GAP_MAX; с нечётного (выведенного из старого «авто») — на ближайшее чётное.
void KZHUDService::EditorStepPref(i32 dir)
{
	const MHUDLayoutPrefs &prefs = this->GetOwnLayoutPrefs();
	if (this->editorSelected != (i32)LayoutElement::Keys)
	{
		return;
	}
	this->EditorClampStoredPos(this->editorSelected);
	const i32 gap = prefs.keysGap;
	i32 next = gap;
	if (dir > 0)
	{
		next = MIN(gap + 2 - (gap & 1), MHUD_KEYS_GAP_MAX);
	}
	else
	{
		next = MAX(gap - 2 + (gap & 1), MHUD_KEYS_GAP_MIN);
	}
	if (next == gap)
	{
		return;
	}
	this->player->optionService->SetPreferenceInt(MHUD_KEYS_GAP_KEY, next);
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

// Сегмент ep_sg{k}: пишет значение, стоящее за сегментом (EditorSegDef::values), не индекс.
void KZHUDService::EditorPickSeg(i32 k)
{
	const EditorSegDef *seg = GetEditorSegments(this->editorSelected);
	if (!seg || k < 0 || k > 2)
	{
		return;
	}
	this->EditorClampStoredPos(this->editorSelected);
	this->player->optionService->SetPreferenceInt(seg->prefKey, seg->values[k]);
	this->RefreshLayoutPrefs();
	this->RenderEditor();
}

// === Клики ====================================================================================

bool KZHUDService::HandleEditorClick(const char *id)
{
	if (!this->editorOpen)
	{
		return false;
	}
	i32 x = 0;
	i32 y = 0;
	if (KZ::hudfmt::GridCellToPercent(id, KZ_EDITOR_GRID_COLS, KZ_EDITOR_GRID_ROWS, x, y))
	{
		// Review Focus 4: без выбранного элемента клик по сетке молча ничего не делает. Прицел
		// элементом сетки не бывает — места на экране у него нет.
		if (IsEditorElement(this->editorSelected))
		{
			// Прицепленный бейдж места не имеет: клик по сетке его отцепляет и ставит туда.
			const i32 sel = this->editorSelected;
			if (IsBadgeElement(sel) && this->GetOwnLayoutPrefs().badgeAttach[sel - KZ_BADGE_FIRST])
			{
				this->player->optionService->SetPreferenceBool(BADGE_ATTACH_KEYS[sel - KZ_BADGE_FIRST], false);
			}
			// Сетка — проценты от левого-верхнего угла, преф — от центра (см. шапку).
			this->EditorSetPos(sel, x - 50, y - 50);
		}
		else if (this->editorSelected == EDITOR_QUICKMENU)
		{
			KZ::quickmenu::SetTabPosition(this->player, x - 100, y - 50);
			this->RenderEditor();
		}
		return true;
	}
	if (!V_strcmp(id, "e_quickmenu") || !V_strcmp(id, "el_quickmenu"))
	{
		if (KZ::quickmenu::CanEditTab() && this->editorSelected != EDITOR_QUICKMENU)
		{
			this->editorSelected = EDITOR_QUICKMENU;
			this->editorDockLeft = KZ::quickmenu::GetTabPosition(this->player).x > -35;
			this->RenderEditor();
		}
		return true;
	}
	for (i32 e = 0; e < (i32)LayoutElement::Count; e++)
	{
		if (IsEditorElement(e) && !V_strcmp(id, EDITOR_REPLICA[e].buttonId))
		{
			if (this->editorSelected != e)
			{
				this->editorSelected = e;
				this->editorDockLeft = EditorDockLeftFor(this->GetOwnLayoutPrefs(), e);
			}
			this->RenderEditor();
			return true;
		}
	}
	// el{i} — выбор строки элемента, et{i} — её тумблер. et вложен в
	// el: что движок шлёт на клик по вложенной кнопке — одну или обе — вживую не проверено. Выбор
	// идемпотентен, а повтор тумблера того же элемента в тот же тик гасится.
	if ((id[0] == 'e' && (id[1] == 'l' || id[1] == 't')) && V_isdigit(id[2]))
	{
		char *end = NULL;
		const i32 i = (i32)strtol(id + 2, &end, 10);
		if (*end == '\0' && i < KZ_EDITOR_LIST_ROWS && IsEditorElement(i))
		{
			if (id[1] == 'l')
			{
				if (this->editorSelected != i)
				{
					this->editorSelected = i;
					this->editorDockLeft = EditorDockLeftFor(this->GetOwnLayoutPrefs(), i);
					this->RenderEditor();
				}
			}
			else if (!this->IsDuplicateMenuAction(2000 + i))
			{
				this->NoteMenuAction(2000 + i);
				this->EditorToggleElement(i);
			}
			return true;
		}
	}
	const i32 step = this->editorStep;
	if (!V_strcmp(id, "ep_l"))
	{
		this->EditorNudge(-step, 0);
	}
	else if (!V_strcmp(id, "ep_r"))
	{
		this->EditorNudge(step, 0);
	}
	else if (!V_strcmp(id, "ep_u"))
	{
		this->EditorNudge(0, -step);
	}
	else if (!V_strcmp(id, "ep_d"))
	{
		this->EditorNudge(0, step);
	}
	else if (!V_strcmp(id, "ep_step1") || !V_strcmp(id, "ep_step5"))
	{
		this->editorStep = id[7] == '5' ? 5 : 1;
		this->RenderEditor();
	}
	else if (!V_strcmp(id, "ep_sz_dec") || !V_strcmp(id, "ep_sz_inc"))
	{
		this->EditorStepSize(id[6] == 'i' ? 1 : -1);
	}
	else if (!V_strcmp(id, "ep_op_dec") || !V_strcmp(id, "ep_op_inc"))
	{
		this->EditorStepOpacity(id[6] == 'i' ? 5 : -5);
	}
	else if (!V_strcmp(id, "ep_outline"))
	{
		this->EditorToggleOutline();
	}
	else if (!V_strcmp(id, "ep_on"))
	{
		this->EditorToggleElement(this->editorSelected);
	}
	else if (!V_strcmp(id, "ep_font"))
	{
		if (IsEditorElement(this->editorSelected))
		{
			this->EditorClampStoredPos(this->editorSelected);
			this->OpenMenuPopup(MenuPopup::List, KZMenuFindItemByPref(GetLayoutElementDef((LayoutElement)this->editorSelected).fontKey));
		}
	}
	else if (!V_strcmp(id, "ep_color"))
	{
		Color def;
		const char *key = IsEditorElement(this->editorSelected) ? GetElementColorKey((LayoutElement)this->editorSelected, def) : NULL;
		if (key)
		{
			this->EditorClampStoredPos(this->editorSelected);
			this->OpenMenuPopup(MenuPopup::Color, KZMenuFindItemByPref(key));
		}
	}
	else if (!V_strcmp(id, "ep_dcol_ahead") || !V_strcmp(id, "ep_dcol_behind"))
	{
		if (this->editorSelected == (i32)LayoutElement::Timer)
		{
			this->EditorClampStoredPos(this->editorSelected);
			this->OpenMenuPopup(MenuPopup::Color, KZMenuFindItemByPref(id[8] == 'a' ? "mhudDeltaAheadColor" : "mhudDeltaBehindColor"));
		}
	}
	else if (!V_strncmp(id, "ep_xc", 5) && id[5] >= '1' && id[5] <= '3' && id[6] == '\0')
	{
		const i32 k = id[5] - '1';
		const char *key = IsEditorElement(this->editorSelected) ? EDITOR_EXTRA_COLORS[this->editorSelected][k].prefKey : NULL;
		if (key)
		{
			this->EditorClampStoredPos(this->editorSelected);
			this->OpenMenuPopup(MenuPopup::Color, KZMenuFindItemByPref(key));
		}
	}
	else if (!V_strncmp(id, "ep_tg", 5) && id[5] >= '1' && id[5] <= '8' && id[6] == '\0')
	{
		this->EditorTogglePref(id[5] - '1');
	}
	else if (!V_strcmp(id, "ep_s_dec") || !V_strcmp(id, "ep_s_inc"))
	{
		this->EditorStepPref(id[5] == 'i' ? 1 : -1);
	}
	else if (!V_strncmp(id, "ep_sg", 5) && id[5] >= '0' && id[5] <= '2' && id[6] == '\0')
	{
		this->EditorPickSeg(id[5] - '0');
	}
	else if (!V_strcmp(id, "ep_reset"))
	{
		this->EditorResetSelected();
	}
	else if (!V_strcmp(id, "ed_reset_all"))
	{
		this->OpenMenuConfirm(KZMenuFindItemByPhrase(KZ_MENU_RESET_ALL_PHRASE));
	}
	else if (!V_strcmp(id, "ed_side"))
	{
		// ⇄ — ручной перенос дока; держится до следующей смены выбранного.
		this->editorDockLeft = !this->editorDockLeft;
		this->RenderEditor();
	}
	else if (!V_strcmp(id, "ep_back"))
	{
		// ‹ шапки свойств (видна на 4:3, где док не вмещает и список, и свойства) — назад к списку.
		this->editorSelected = -1;
		this->RenderEditor();
	}
	else if (!V_strcmp(id, "ed_done") || !V_strcmp(id, "ed_close") || !V_strcmp(id, "m_close"))
	{
		this->CloseHudEditor();
	}
	else
	{
		return false;
	}
	return true;
}
