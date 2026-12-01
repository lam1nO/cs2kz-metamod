#include "kz/hud/layout/quickmenu.h"
// Окно настроек !options на своей разметке cyber/options.xml (спека 2026-09-26-hud-editor-options
// §3.2/§4.4, навигация — контракт options v4). Реестр (KZOptNode/KZOptItem, KZ::menu::Add*,
// kz/option/menu/model.h) регистрируют hud/prefs/hud_prefs.cpp и локальные ветки; на нём держатся
// обмен худом, сброс и экспорт, этот файл его не меняет. Раскладка окна — своя таблица ниже:
//   - Главные вкладки tab0..tab5 → подразделы stab0..stab5 → группы → пункты по phraseKey.
//   - Строки текущего подраздела — слоты row{i} (sec{i} — заголовок группы над её первой строкой),
//     классы gtop/gbot/dis/rst/nosub/ext/multi/open; тело листает клиент, страниц у сервера нет (отзыв 27.09).
//   - Каждая строка row{i} — универсальная, вид контрола задаёт класс типа t-toggle|t-seg|t-step|
//     t-btn|t-color|t-font (Choice с <= 4 вариантами — сегменты, длиннее — список-попап).
//   - Position/Vector в окне больше не показываются: расположение элементов худа правит
//     редактор !hud (layout/editor.cpp), он живёт на ЭТОЙ ЖЕ сущности (второй корень edit_root).
//   - Попапы общие для окна и редактора: цвет (пресеты + сетка оттенок×яркость, color_ok
//     применяет), список (шрифты по трём семействам Stratum2/Noto/Arial, по 8 строк),
//     подтверждение (confirm_popup). Цель попапа — указатель на пункт реестра (menuPopupTarget),
//     поэтому редактор открывает те же попапы на пунктах скрытых узлов элементов.
//   - GetPreferenceColor/SetPreferenceColor в базе нет (R2): цвет читается GetMHUDColorPref и
//     пишется симметричным SetMHUDColorPref (ниже) — преф хранит упакованный int.
//   - Позиция/размер элемента читаются через Float, прозрачность — через Int
//     (KZOptItem::storage выбирает аксессор, см. GetIntPref ниже).
//
// ВАЖНО про захват ввода: SetInputCaptureEnabled(slot, true) в OpenLayoutMenu()/OpenHudEditor()
// переводит игрока в режим курсора. Симметричное false — ЯВНО, ПЕРЕД удалением сущности, во всех
// путях закрытия: CloseLayoutMenu() (закрывает и редактор — CloseHudEditor первым), CloseHudEditor()
// и DestroyOwnedMenuLayout() (дисконнект/выгрузка плагина). Не полагаемся на то, что удаление
// сущности само снимает захват (ревью: ничем не подтверждённое предположение, цена ошибки —
// игрок навсегда застрял в курсоре и сам этого не заметит).
// Путей снятия захвата ПЯТЬ: клик по m_close/ed_done/повторная команда (!options/!hud/!hm),
// смерть без цели наблюдения (kz_player.cpp), смена карты (OnRoundStart), дисконнект (Reset),
// выгрузка плагина/килл-свитч (LayoutCleanup); шестым, сеткой безопасности, идёт инвариант
// CheckMenuCaptureInvariant() ниже (захват законен только при menuOpen || editorOpen). Уход в
// спектейт другого игрока путём закрытия НЕ является (спека 2026-09-09-hud-share §6): окно в
// спектейте работает, захват держится осознанно, пока оно открыто.
//
// Проводка клика от движка: Hook_ClientSvcUserMessage на своём KZ_UM_CUSTOM_HUD_CLICKED
// (utils/hooks.cpp) резолвит игрока по СЛОТУ хука и зовёт player->hudService->OnLayoutMenuClick —
// тот сверяет присланный handle с ownedMenuLayout ИМЕННО этого hudService, так что клик одного
// игрока физически не может применить настройку другому.
//
// Бюджет интернирования (HUD_LAYOUT_MAX_INTERNED_STRINGS = 1024 на каждую таблицу сущности):
// классы/переменные на ячейки сетки g{c}_{r} НЕ ставятся никогда (2304 кнопки кликаются только
// по id), подсчёт литералов — scripts/count_interned.py; сущность с разросшимися таблицами
// пересоздаётся на следующем открытии (RecycleMenuLayoutIfFull).
#include "kz/hud/layout/layout.h"
#include "kz/hud/layout/movement_layout.h"
#include "kz/hud/layout/menu.h"
#include "kz/hud/native_hud.h"
#include "kz/hud/layout/gsmenu.h"
#include "kz/hud/layout/panorama_tables.h"
#include "kz/beam/player_trail_appearance.h"
#include "kz/option/kz_option.h"
#include "kz/option/menu/model.h"
#include "kz/language/kz_language.h"
#include "kz/mode/kz_mode.h"
#include "kz/spec/kz_spec.h" // GetSpectatedPlayer — цель мимикрии (подпись в окне) и reason инварианта
#include "sdk/entity/ccscustomhudlayout.h"
#include "entitykeyvalues.h"
#include "utils/utils.h"
#include "utils/simplecmds.h"
#include "utils/logging.h"
#include "cs2kz.h"

#include <cstdlib>
#include <utility>
#include <vector>

#include "tier0/memdbgon.h"

const char *const KZ_MENU_ROW_TYPE_NONE = "t-none";

// Вкладка, на которой окно показывает карточку редактора edit_open (§3.2).
#define KZ_MENU_HUD_CATEGORY "HUD - Menu Cat Hud"

KZHUDService::MenuAppliedState::MenuAppliedState()
{
	for (i32 i = 0; i < KZ_MENU_TABS; i++)
	{
		tabHidden[i] = true;
	}
	for (i32 i = 0; i < KZ_MENU_SUBS; i++)
	{
		stabHidden[i] = true;
	}
	for (i32 i = 0; i < KZ_MENU_ROWS; i++)
	{
		secHidden[i] = true;
		rowHidden[i] = true;
		rowType[i] = KZ_MENU_ROW_TYPE_NONE;
	}
}

// === Поиск по реестру =========================================================================

template<typename Fn>
static_function bool WalkMenuNodes(const std::vector<KZOptNode *> &nodes, Fn &&fn)
{
	for (KZOptNode *node : nodes)
	{
		if (fn(node) || WalkMenuNodes(node->subs, fn))
		{
			return true;
		}
	}
	return false;
}

KZOptNode *KZMenuFindNodeByPref(const char *prefKey)
{
	KZOptNode *found = NULL;
	if (!prefKey)
	{
		return NULL;
	}
	WalkMenuNodes(KZ::menu::GetTree(),
				  [&](KZOptNode *node)
				  {
					  for (const KZOptItem &it : node->items)
					  {
						  if (it.prefKey && V_strcmp(it.prefKey, prefKey) == 0)
						  {
							  found = node;
							  return true;
						  }
					  }
					  return false;
				  });
	return found;
}

const KZOptItem *KZMenuFindItemByPref(const char *prefKey)
{
	KZOptNode *node = KZMenuFindNodeByPref(prefKey);
	if (!node)
	{
		return NULL;
	}
	for (const KZOptItem &it : node->items)
	{
		if (it.prefKey && V_strcmp(it.prefKey, prefKey) == 0)
		{
			return &it;
		}
	}
	return NULL;
}

const KZOptItem *KZMenuFindItemByPhrase(const char *phraseKey)
{
	const KZOptItem *found = NULL;
	WalkMenuNodes(KZ::menu::GetTree(),
				  [&](KZOptNode *node)
				  {
					  for (const KZOptItem &it : node->items)
					  {
						  if (it.phraseKey && V_strcmp(it.phraseKey, phraseKey) == 0)
						  {
							  found = &it;
							  return true;
						  }
					  }
					  return false;
				  });
	return found;
}

// === Раскладка окна: вкладки → подразделы → группы → пункты ===================================
// Статическая таблица (контракт options v4): пункты ищутся в реестре по phraseKey, сам реестр
// (обмен худом, сброс, экспорт) не меняется. Видимый пункт реестра вне таблицы уходит в «Прочее»
// последней вкладки, пункт таблицы без реестра пропускается.

#define KZ_MENU_GROUP_ITEMS 6
#define KZ_MENU_SUB_GROUPS  2

#define KZ_MENU_HUD_GENERAL_SUB "Options - Sub HudGeneral"
#define KZ_MENU_OTHER_SUB       "Options - Sub Other"
#define KZ_MENU_TRAIL_TITLE     "Options - Trail Appearance"
#define KZ_MENU_VISIBILITY_SUB  "Options - Menu Cat Visibility"

static constexpr const char *TRAIL_PREFERENCE_KEYS[] = {
	trailappearance::BeamColor, trailappearance::BeamWidth, trailappearance::LeadGroundColor,
	trailappearance::LeadAirColor, trailappearance::LeadWidth
};

struct MenuLayoutGroup
{
	const char *titleKey; // NULL — группа без заголовка
	const char *items[KZ_MENU_GROUP_ITEMS];
};

struct MenuLayoutSub
{
	const char *phraseKey;
	MenuLayoutGroup groups[KZ_MENU_SUB_GROUPS];
};

struct MenuLayoutTab
{
	const char *phraseKey;
	MenuLayoutSub subs[KZ_MENU_SUBS];
};

// clang-format off
static const MenuLayoutTab s_menuLayout[] = {
	{"Options - Tab Gameplay", {
		{"Options - Sub Mode", {{NULL, {"Options - Menu Label Mode", "Options - Menu Label Styles", "Options - Menu Label Pistol", "Options - Menu Label FOV"}}}},
		{"Options - Sub Start", {
			{"Options - Group StartPos", {"Options - Menu Label SetStartPos", "Options - Menu Label ClearStartPos"}},
			{"Options - Group Safeguard", {"Options - Menu Label SafeguardReset", "Options - Menu Label SafeguardTeleport"}}}},
		{KZ_MENU_VISIBILITY_SUB, {{NULL, {"Options - Menu Label HidePlayers", "Options - Menu Label HideWeapon", "Options - Menu Label HideLegs", "Options - Menu Label Beam"}}}},
		{"Options - Menu Cat Paint", {{NULL, {"Options - Menu Label ShowAllPaint", "Options - Menu Label PaintColor", "Options - Menu Label PaintSize", "Options - Menu Label ClearPaint"}}}},
	}},
	{KZ_MENU_HUD_CATEGORY, {
		{KZ_MENU_HUD_GENERAL_SUB, {
			{NULL, {"HUD - Menu Label HudType", "HUD - Menu Label CompactPanel", "HUD - Menu Label MhudOnHiddenHud"}},
			{NULL, {KZ_MENU_RESET_ALL_PHRASE}}}},
		{KZ::nativehud::MenuTitle, {{NULL, {KZ::nativehud::HideAllLabel, KZ::nativehud::HideCrosshairLabel, KZ::nativehud::HideStatusLabel, KZ::nativehud::HideFeedLabel, KZ::nativehud::HideVoiceLabel}}}},
		{"Options - Sub Spectate", {{NULL, {"HUD - Menu Label MimicSpec", "HUD Share - Menu Label Take"}}}},
		{"HUD - Menu Cat ReplayMenu", {{NULL, {"HUD - Menu Label ReplayMenuScale", "HUD - Menu Label ReplayMenuPosX", "HUD - Menu Label ReplayMenuPosY"}}}},
		{"HUD Share - Menu Cat Share", {{NULL, {"HUD Share - Menu Label ShareCode"}}}},
	}},
	{"Options - Tab SoundChat", {
		{"Options - Menu Cat Sound", {{NULL, {"Options - Menu Label CheckpointSound", "Options - Menu Label TeleportSound", "Options - Menu Label TimerStopSound", "Options - Menu Label RecordVolume"}}}},
		{"Options - Menu Cat Messages", {{NULL, {"Options - Menu Label CheckpointMessage", "Options - Menu Label MissedTime"}}}},
	}},
	{"Options - Menu Cat Jumpstats", {
		{"Options - Sub JsChat", {{NULL, {"Jumpstats - Menu Label Reporting", "Jumpstats - Menu Label Always", "Jumpstats - Menu Label MinTier", "Jumpstats - Menu Label Failstats", "Jumpstats - Menu Label ExtendedChatStats"}}}},
		{"Options - Sub JsConsole", {{NULL, {"Jumpstats - Menu Label MinTierConsole", "Jumpstats - Menu Label FailstatsConsole"}}}},
		{"Options - Sub JsSound", {{NULL, {"Jumpstats - Menu Label SoundMinTier", "Jumpstats - Menu Label Volume"}}}},
		{"Options - Sub JsOthers", {{NULL, {"Jumpstats - Menu Label BroadcastMinTier", "Jumpstats - Menu Label BroadcastMinTierConsole", "Jumpstats - Menu Label BroadcastSoundTier", "Jumpstats - Menu Label BroadcastPB"}}}},
	}},
};
// clang-format on
static_assert(sizeof(s_menuLayout) / sizeof(s_menuLayout[0]) <= KZ_MENU_TABS, "tab0..tab5");

// Одна строка экрана — пункт; заголовок группы sec{i} стоит над первой строкой группы.
struct MenuRowBinding
{
	const KZOptItem *item {};
	const char *groupKey {}; // заголовок группы, NULL — без заголовка
	bool groupTop {};
	bool groupBottom {};
};

struct MenuSubRows
{
	const char *phraseKey {};
	std::vector<MenuRowBinding> rows;
};

struct MenuTabRows
{
	const char *phraseKey {};
	std::vector<MenuSubRows> subs;
};

// Пункт виден в окне, если его тип окно умеет рисовать: Position/Vector ушли в редактор (§3.2).
static_function bool IsMenuRowItem(const KZOptItem &it)
{
	return it.type != KZOptItemType::Position && it.type != KZOptItemType::Vector;
}

// Обход видимой части реестра: узлы hiddenFromMenu пропускаются вместе с поддеревом.
template<typename Fn>
static_function void WalkVisibleMenuItems(const std::vector<KZOptNode *> &nodes, Fn &&fn)
{
	for (const KZOptNode *node : nodes)
	{
		if (node->hiddenFromMenu)
		{
			continue;
		}
		for (const KZOptItem &it : node->items)
		{
			if (IsMenuRowItem(it))
			{
				fn(node, it);
			}
		}
		WalkVisibleMenuItems(node->subs, fn);
	}
}

static_function const KZOptItem *FindVisibleMenuItem(const char *phraseKey)
{
	const KZOptItem *found = NULL;
	WalkVisibleMenuItems(KZ::menu::GetTree(),
						 [&](const KZOptNode *, const KZOptItem &it)
						 {
							 if (!found && it.phraseKey && V_strcmp(it.phraseKey, phraseKey) == 0)
							 {
								 found = &it;
							 }
						 });
	return found;
}

static_function bool IsPhraseInMenuLayout(const char *phraseKey)
{
	for (const MenuLayoutTab &tab : s_menuLayout)
	{
		for (const MenuLayoutSub &sub : tab.subs)
		{
			for (const MenuLayoutGroup &group : sub.groups)
			{
				for (const char *key : group.items)
				{
					if (key && V_strcmp(key, phraseKey) == 0)
					{
						return true;
					}
				}
			}
		}
	}
	return false;
}

static_function void PushMenuGroup(std::vector<MenuRowBinding> &rows, const char *titleKey, const std::vector<const KZOptItem *> &items)
{
	for (size_t k = 0; k < items.size(); k++)
	{
		rows.push_back({items[k], titleKey, k == 0, k + 1 == items.size()});
	}
}

static_function void TruncateMenuSub(MenuSubRows &sub, const char *tabKey)
{
	if ((i32)sub.rows.size() <= KZ_MENU_ROWS)
	{
		return;
	}
	KZ_LOG_WARN(LogChannel::General, "[cyb] panorama_menu_rows_truncated reason=slot_limit tab=%s sub=%s rows=%i limit=%i\n", tabKey, sub.phraseKey,
				(i32)sub.rows.size(), KZ_MENU_ROWS);
	sub.rows.resize(KZ_MENU_ROWS);
	sub.rows.back().groupBottom = true;
}

// Раскладка собирается один раз на первом обращении: состав реестра фиксируется на Load, а
// указатели на KZOptItem стабильны до выгрузки. Поэтому и предупреждения — по разу.
static_function const std::vector<MenuTabRows> &GetMenuLayout()
{
	static_persist std::vector<MenuTabRows> tabs;
	static_persist bool built = false;
	if (built)
	{
		return tabs;
	}
	built = true;
	for (const MenuLayoutTab &tabDef : s_menuLayout)
	{
		MenuTabRows tab;
		tab.phraseKey = tabDef.phraseKey;
		for (const MenuLayoutSub &subDef : tabDef.subs)
		{
			if (!subDef.phraseKey)
			{
				continue;
			}
			MenuSubRows sub;
			sub.phraseKey = subDef.phraseKey;
			for (const MenuLayoutGroup &groupDef : subDef.groups)
			{
				std::vector<const KZOptItem *> items;
				for (const char *key : groupDef.items)
				{
					if (!key)
					{
						continue;
					}
					if (const KZOptItem *it = FindVisibleMenuItem(key))
					{
						items.push_back(it);
					}
					else
					{
						KZ_LOG_WARN(LogChannel::General, "[cyb] panorama_menu_item_skipped reason=not_in_registry item=%s\n", key);
					}
				}
				PushMenuGroup(sub.rows, groupDef.titleKey, items);
			}
			if (!sub.rows.empty())
			{
				TruncateMenuSub(sub, tab.phraseKey);
				tab.subs.push_back(std::move(sub));
			}
		}
		if (!tab.subs.empty())
		{
			tabs.push_back(std::move(tab));
		}
	}

	// Видимые пункты реестра, которых нет в таблице (дубль phraseKey считается покрытым).
	std::vector<const KZOptItem *> other;
	WalkVisibleMenuItems(KZ::menu::GetTree(),
						 [&](const KZOptNode *node, const KZOptItem &it)
						 {
							 if (it.phraseKey && IsPhraseInMenuLayout(it.phraseKey))
							 {
								 return;
							 }
							 KZ_LOG_WARN(LogChannel::General, "[cyb] panorama_menu_item_unplaced reason=not_in_layout item=%s node=%s\n",
										 it.phraseKey ? it.phraseKey : "?", node->phraseKey ? node->phraseKey : "?");
							 other.push_back(&it);
						 });
	if (!other.empty() && !tabs.empty())
	{
		MenuTabRows &last = tabs.back();
		if ((i32)last.subs.size() < KZ_MENU_SUBS)
		{
			MenuSubRows sub;
			sub.phraseKey = KZ_MENU_OTHER_SUB;
			PushMenuGroup(sub.rows, NULL, other);
			TruncateMenuSub(sub, last.phraseKey);
			last.subs.push_back(std::move(sub));
		}
		else
		{
			KZ_LOG_WARN(LogChannel::General, "[cyb] panorama_menu_other_dropped reason=slot_limit tab=%s items=%i limit=%i\n", last.phraseKey,
						(i32)other.size(), KZ_MENU_SUBS);
		}
	}
	return tabs;
}

static_function const MenuTabRows *GetMenuTab(i32 tab)
{
	const std::vector<MenuTabRows> &tabs = GetMenuLayout();
	return (tab >= 0 && tab < (i32)tabs.size()) ? &tabs[tab] : NULL;
}

// Вкладка «Скины» (layout/menu_skins.cpp) — сразу за вкладками таблицы; -1 — места в шапке нет или вкладка недоступна.
i32 KZMenuSkinsTab()
{
	const i32 idx = (i32)GetMenuLayout().size();
	return (idx < KZ_MENU_TABS && KZHUDService::IsMenuSkinsAvailable()) ? idx : -1;
}

static_function const MenuSubRows *GetMenuSub(i32 tab, i32 sub)
{
	const MenuTabRows *t = GetMenuTab(tab);
	return (t && sub >= 0 && sub < (i32)t->subs.size()) ? &t->subs[sub] : NULL;
}

// Строки (вкладка, подраздел) — один расчёт для рендера и клика: индекс row{i} = индекс здесь.
static_function const std::vector<MenuRowBinding> &GetMenuSubRows(i32 tab, i32 sub)
{
	static_persist const std::vector<MenuRowBinding> empty;
	const MenuSubRows *s = GetMenuSub(tab, sub);
	return s ? s->rows : empty;
}

static_function const std::vector<MenuRowBinding> &GetTrailMenuRows()
{
	static const std::vector<MenuRowBinding> rows = []
	{
		std::vector<MenuRowBinding> result;
		for (const char *key : TRAIL_PREFERENCE_KEYS)
		{
			if (const KZOptItem *item = KZMenuFindItemByPref(key))
			{
				result.push_back({item});
			}
		}
		return result;
	}();
	return rows;
}

// Карточка редактора edit_open — только на «Худ» → «Общее».
static_function bool IsHudGeneralSub(i32 tab, i32 sub)
{
	const MenuTabRows *t = GetMenuTab(tab);
	const MenuSubRows *s = GetMenuSub(tab, sub);
	return t && s && V_strcmp(t->phraseKey, KZ_MENU_HUD_CATEGORY) == 0 && V_strcmp(s->phraseKey, KZ_MENU_HUD_GENERAL_SUB) == 0;
}

static_function bool IsMenuPhrase(const KZOptItem &it, const char *phraseKey)
{
	return it.phraseKey && V_strcmp(it.phraseKey, phraseKey) == 0;
}

// Кнопки-сбросы — аддон красит их классом rst.
static_function bool IsResetMenuItem(const KZOptItem &it)
{
	return IsMenuPhrase(it, KZ_MENU_RESET_ALL_PHRASE) || IsMenuPhrase(it, "Options - Menu Label ClearStartPos");
}

// Кнопка, которая отправляет что-то в чат, — класс ext (иконка «ссылка»).
static_function bool IsExternalMenuItem(const KZOptItem &it)
{
	return IsMenuPhrase(it, "HUD Share - Menu Label ShareCode");
}

// Множественный выбор: getChoices метит selected у КАЖДОГО включённого варианта, клик по
// сегменту переключает только его (StylesOnPick → ToggleStyle). Аддон рисует чипы (класс multi).
static_function bool IsMultiChoiceMenuItem(const KZOptItem &it)
{
	return it.type == KZOptItemType::Choice && IsMenuPhrase(it, "Options - Menu Label Styles");
}

// Подпись кнопки t-btn — глаголом по пункту (спека gs2 §1.3: «Задать», «Сбросить», «Забрать»,
// «Поделиться»); неизвестная кнопка — общее «Выполнить».
static_function const char *GetMenuButtonPhrase(const KZOptItem &it)
{
	if (IsResetMenuItem(it))
	{
		return "Options - Button Reset";
	}
	if (IsMenuPhrase(it, "Options - Menu Label SetStartPos"))
	{
		return "Options - Button Set";
	}
	if (IsMenuPhrase(it, "HUD Share - Menu Label Take"))
	{
		return "Options - Button Take";
	}
	if (IsMenuPhrase(it, "HUD Share - Menu Label ShareCode"))
	{
		return "Options - Button Share";
	}
	if (IsMenuPhrase(it, "Options - Menu Label ClearPaint"))
	{
		return "Options - Button Clear";
	}
	return "Options - Button Go";
}

// Разбор id вида <prefix><a>[_<b>][suffix]: "tab3", "sg2_1", "st4_dec" (suffix "_dec"). Остаток
// после разбора обязан совпасть целиком — "list_close" не станет строкой li по префиксу "li".
static_function bool ParseIndexed(const char *id, const char *prefix, i32 &a, i32 &b, const char *suffix = NULL)
{
	const size_t n = V_strlen(prefix);
	if (V_strncmp(id, prefix, n) != 0 || !V_isdigit(id[n]))
	{
		return false;
	}
	char *end = NULL;
	a = (i32)strtol(id + n, &end, 10);
	b = -1;
	if (suffix)
	{
		return V_strcmp(end, suffix) == 0;
	}
	if (*end == '_' && V_isdigit(end[1]))
	{
		b = (i32)strtol(end + 1, &end, 10);
	}
	return *end == '\0';
}

// === Шрифты: три семейства попапа (Stratum2 / Noto / Arial) ===================================
// Спека §3.3: в игре работают только Stratum2, Noto и Arial — остальные семейства таблицы
// (Lato*, Quicksand*, Trebuchet*) молча падают в Arial и в попапе не предлагаются. Сохранённый
// слаг такого семейства по-прежнему показывается в строке пункта своим именем.
static_function i32 FontGroupOf(i32 fontIndex)
{
	const char *family = panorama::GetFontFamilyAt(fontIndex);
	if (V_strncmp(family, "Stratum2", 8) == 0 || V_strncmp(family, "ForceStratum2", 13) == 0)
	{
		return 0;
	}
	if (V_strncmp(family, "Noto", 4) == 0)
	{
		return 1;
	}
	if (V_strncmp(family, "Arial", 5) == 0)
	{
		return 2;
	}
	return -1;
}

static_function const char *FontItemFallback(const KZOptItem &it)
{
	return it.sdef ? it.sdef : LAYOUT_DEFAULT_FONT;
}

// Строки попапа списка. Font — начертания выбранного семейства (id = индекс в таблице шрифтов),
// Choice — getChoices. Один источник для рендера, листания и клика.
static_function void BuildListChoices(KZPlayer *player, const KZOptItem &it, i32 family, std::vector<KZChoice> &choices, i64 &current)
{
	choices.clear();
	current = -1;
	if (it.type == KZOptItemType::Font)
	{
		const char *fallback = FontItemFallback(it);
		const char *slug = panorama::ResolveFontSlug(player->optionService->GetPreferenceStr(it.prefKey, fallback), fallback);
		for (i32 i = 0; i < panorama::GetFontCount(); i++)
		{
			if (V_strcmp(slug, panorama::GetFontSlugAt(i)) == 0)
			{
				current = i;
			}
			if (FontGroupOf(i) == family)
			{
				choices.push_back({panorama::GetFontDisplayName(panorama::GetFontSlugAt(i), fallback), (i64)i});
			}
		}
		return;
	}
	if (it.getChoices)
	{
		it.getChoices(player, it.tag, choices);
	}
	current = it.getCurrent ? it.getCurrent(player, it.tag) : (choices.empty() ? 0 : choices[0].id);
}

// Значение Choice-пункта: текущий id ищем в списке getChoices(); промах — отмеченные строки
// (мультивыбор «Стили»: getCurrent всегда -1), ничего не отмечено — пусто.
static_function std::string GetChoiceValueLabel(KZPlayer *player, const KZOptItem &it)
{
	std::vector<KZChoice> choices;
	if (it.getChoices)
	{
		it.getChoices(player, it.tag, choices);
	}
	if (it.getCurrent)
	{
		const i64 current = it.getCurrent(player, it.tag);
		for (const KZChoice &c : choices)
		{
			if (c.id == current)
			{
				return c.label;
			}
		}
	}
	std::string value;
	for (const KZChoice &c : choices)
	{
		if (c.selected)
		{
			value += value.empty() ? c.label : ", " + c.label;
		}
	}
	return value;
}

// === Float/Int-развязка хранения (R2/prefs.cpp) ===============================================

static_function i32 GetIntPref(KZPlayer *player, const char *key, i32 def, bool isFloat)
{
	return isFloat ? (i32)player->optionService->GetPreferenceFloat(key, (f64)def) : (i32)player->optionService->GetPreferenceInt(key, def);
}

static_function void SetIntPref(KZPlayer *player, const char *key, i32 value, bool isFloat)
{
	if (isFloat)
	{
		player->optionService->SetPreferenceFloat(key, (f64)value);
	}
	else
	{
		player->optionService->SetPreferenceInt(key, value);
	}
}

// scale (model.h): "the preference stores value / scale" — на экране Size всегда целое, а преф
// при scale>1 хранит дробь этого целого (recordVolume/jsVolume).
static_function i32 GetScaledDisplay(KZPlayer *player, const char *key, i32 displayDefault, i32 scale, bool isFloat)
{
	if (scale <= 1)
	{
		return GetIntPref(player, key, displayDefault, isFloat);
	}
	const f64 stored = player->optionService->GetPreferenceFloat(key, (f64)displayDefault / (f64)scale);
	return (i32)(stored * (f64)scale + 0.5);
}

static_function void SetScaledDisplay(KZPlayer *player, const char *key, i32 displayValue, i32 scale, bool isFloat)
{
	if (scale <= 1)
	{
		SetIntPref(player, key, displayValue, isFloat);
		return;
	}
	player->optionService->SetPreferenceFloat(key, (f64)displayValue / (f64)scale);
}

// panorama::SnapToStep снапит к кратным 5 вне ±100 — шаг ±1 там стал бы no-op, подменяем на ±5.
static_function i32 StepDelta(i32 current, i32 delta)
{
	if ((current > 100 || current < -100) && (delta == 1 || delta == -1))
	{
		return delta > 0 ? 5 : -5;
	}
	return delta;
}

// enabledBy и isEnabled: клики игнорируются, пока хотя бы один из гейт-префов выключен. Дефолт отсутствующего
// гейт-префа — true (гейтующие тумблеры заведены с дефолтом true).
static_function bool IsMenuItemEnabled(KZPlayer *player, const KZOptItem &it)
{
	for (const char *key : it.enabledBy)
	{
		if (key && !player->optionService->GetPreferenceBool(key, true))
		{
			return false;
		}
	}
	return !it.isEnabled || it.isEnabled(player, it.tag);
}

static_function bool GetToggleValue(KZPlayer *player, const KZOptItem &it)
{
	// getCurrent обязателен для AddActionToggle: состояние такого пункта держит сервис, prefKey
	// у части из них вообще NULL.
	return it.getCurrent ? it.getCurrent(player, it.tag) != 0 : player->optionService->GetPreferenceBool(it.prefKey, it.idef != 0);
}

// Симметрично GetMHUDColorPref (kz_hud.cpp) — тот же формат упаковки (R2).
static_function i64 PackColorForPref(const Color &c)
{
	return ((i64)c.r() << 24) | ((i64)c.g() << 16) | ((i64)c.b() << 8) | (i64)c.a();
}

void KZHUDService::SetMHUDColorPref(const char *name, const Color &color)
{
	this->player->optionService->SetPreferenceInt(name, PackColorForPref(color));
}

// Индекс палитры текущего цвета пункта; -1 (битый градиент) → запись дефолта пункта.
static_function i32 GetItemColorEntry(const Color &current, const KZOptItem &it)
{
	const i32 entry = panorama::FindColorEntry(current);
	return entry >= 0 ? entry : MAX(0, panorama::FindColorEntry(it.cdef));
}

static_function i32 TrailColorEntry(i64 packed)
{
	if (packed < -0x80000000LL || packed > 0xffffffffLL || (packed & 0xff) != 255)
	{
		return -1;
	}
	const u32 rgba = static_cast<u32>(packed);
	return panorama::FindColorEntry(Color((rgba >> 24) & 0xff, (rgba >> 16) & 0xff, (rgba >> 8) & 0xff, 255));
}

static_function i64 TrailMenuColor(KZOptionService &options, const KZOptItem &item)
{
	return item.tag == 0 ? options.GetPreferenceInt(item.prefKey) : ReadLeadTrailColor(options, item.prefKey);
}

// === Id панелей (своя static-буфер функция на каждый паттерн, как у апстрима) ================

#define SLOT_ID(fn, fmt) \
	static_function const char *fn(i32 i) \
	{ \
		static_persist char buf[24]; \
		V_snprintf(buf, sizeof(buf), fmt, i); \
		return buf; \
	}

SLOT_ID(TabPanel, "tab%i")
SLOT_ID(TabVar, "t%i")
SLOT_ID(StabPanel, "stab%i")
SLOT_ID(StabVar, "u%i")
SLOT_ID(SecPanel, "sec%i")
SLOT_ID(SecVar, "s%i")
SLOT_ID(RowPanel, "row%i")
SLOT_ID(LblPanel, "lbl%i")
SLOT_ID(LblVar, "l%i")
SLOT_ID(SubPanel, "sub%i")
SLOT_ID(SubVar, "d%i")
SLOT_ID(TgPanel, "tg%i")
SLOT_ID(StValPanel, "st%i_val")
SLOT_ID(StDecPanel, "st%i_dec")
SLOT_ID(StIncPanel, "st%i_inc")
SLOT_ID(StValVar, "v%i")
SLOT_ID(BtPanel, "bt%i")
SLOT_ID(BtVar, "b%i")
SLOT_ID(ClPanel, "cl%i")
SLOT_ID(FnPanel, "fn%i")
SLOT_ID(FnVar, "f%i")
SLOT_ID(CpPanel, "cp%i")
SLOT_ID(ChPanel, "ch%i")
SLOT_ID(CvPanel, "cv%i")
SLOT_ID(LiPanel, "li%i")
SLOT_ID(LiVar, "li%i")
SLOT_ID(LfPanel, "lf%i")
#undef SLOT_ID

static_function const char *SegPanel(i32 row, i32 k)
{
	static_persist char buf[24];
	V_snprintf(buf, sizeof(buf), "sg%i_%i", row, k);
	return buf;
}

static_function const char *SegVar(i32 row, i32 k)
{
	static_persist char buf[24];
	V_snprintf(buf, sizeof(buf), "g%i_%i", row, k);
	return buf;
}

// === Сущность меню (своя, отдельная от this->ownedLayout) ====================================

CCSCustomHudLayout *KZHUDService::SpawnMenuLayout(bool trail, const char *path)
{
	if (g_KZPlugin.unloading || !KZHUDService::IsMHUDAvailable())
	{
		return nullptr;
	}
	CCSCustomHudLayout *layout = KZ::hud::CreatePrivateLayout();
	if (!layout)
	{
		return NULL;
	}
	CEntityKeyValues *pKeyValues = new CEntityKeyValues();
	pKeyValues->SetString("layout", path ? path : KZ_MENU_LAYOUT);
	char name[32];
	V_snprintf(name, sizeof(name), trail ? "kztrails%i" : "kzmenu%i", this->player->GetPlayerSlot().Get());
	pKeyValues->SetString("targetname", name);
	layout->DispatchSpawn(pKeyValues);
	return layout;
}

CCSCustomHudLayout *KZHUDService::EnsureMenuLayout(bool &created, bool editor)
{
	created = false;
	if (g_KZPlugin.unloading || !KZHUDService::IsMHUDAvailable())
	{
		return NULL;
	}
	CBaseEntity *cached = this->ownedMenuLayout.Get();
	// Пока редактор захватил ввод, перерисовываем только его текущую разметку.
	if (cached && editor && this->editorOpen)
	{
		return (CCSCustomHudLayout *)cached;
	}
	const char *editorPath = editor ? KZ::hud::MountedMovementLayout(KZ::hud::MovementLayout::Editor) : nullptr;
	const bool useMovementEditor = editorPath != nullptr;
	if (cached)
	{
		if (useMovementEditor == this->menuUsesMovementEditor)
		{
			return (CCSCustomHudLayout *)cached;
		}
		if (this->menuOpen || this->editorOpen)
		{
			return nullptr;
		}
		this->DestroyOwnedMenuLayout(); // Снимает захват и сбрасывает кэши до смены разметки.
	}
	CCSCustomHudLayout *layout = this->SpawnMenuLayout(false, editorPath);
	if (!layout)
	{
		return nullptr;
	}
	this->ownedMenuLayout = layout;
	this->menuUsesMovementEditor = useMovementEditor;
	created = true;
	// Диф-кэши — состояние ПРЕДЫДУЩЕЙ сущности (смена карты её не переживает): без сброса в
	// момент реального создания первое открытие после смены карты решило бы, что всё уже
	// выставлено, и не отправило бы ничего — пустая рамка до реконнекта.
	this->menuApplied = MenuAppliedState();
	this->menuVars.clear();
	this->menuEmbedOn.clear();
	for (i32 i = 0; i < (i32)LayoutElement::Count; i++)
	{
		this->editorElements[i] = LayoutElementState();
	}
	this->editorKeys = LayoutKeysState();
	this->editorExtra = LayoutExtraState();
	return layout;
}

void KZHUDService::RecycleMenuLayoutIfFull()
{
	if (this->menuOpen || this->editorOpen)
	{
		return;
	}
	CBaseEntity *ent = this->ownedMenuLayout.Get();
	if (!ent)
	{
		return;
	}
	CCSCustomHudLayout *layout = (CCSCustomHudLayout *)ent;
	const i32 panels = layout->m_vecPanelIds().Count();
	const i32 classes = layout->m_vecClassNames().Count();
	const i32 vars = layout->m_vecDialogVariableNames().Count();
	if (panels < KZ_MENU_INTERN_RECYCLE && classes < KZ_MENU_INTERN_RECYCLE && vars < KZ_MENU_INTERN_RECYCLE)
	{
		return;
	}
	KZ_LOG_INFO(LogChannel::General, "[cyb] panorama_menu_recycled reason=intern_near_limit panels=%i classes=%i vars=%i slot=%i\n", panels, classes,
				vars, this->player->GetPlayerSlot().Get());
	this->DestroyOwnedMenuLayout();
}

void KZHUDService::DestroyOwnedMenuLayout()
{
	this->LeaveTrailMenu();
	for (auto &selection : this->trailPaletteSelections)
	{
		selection = {};
	}
	this->LeaveMenuSkins();
	this->menuEmbedOn.clear();
	if (CBaseEntity *ent = this->ownedMenuLayout.Get())
	{
		// Снимаем захват ЯВНО, до удаления сущности — не полагаемся на побочный эффект
		// RemoveEntity (см. шапку файла).
		((CCSCustomHudLayout *)ent)->SetInputCaptureEnabled(this->player->GetPlayerSlot(), false);
		g_pKZUtils->RemoveEntity(ent);
	}
	this->ownedMenuLayout = nullptr;
	this->menuUsesMovementEditor = false;
	// Флаги режимов живут на KZPlayer дольше сущности и обязаны сброситься явно, иначе следующая
	// команда решит, что окно/редактор открыты, и попробует их «закрыть» вместо открытия.
	// onEdit попапа здесь сознательно не зовём — досинкивать кэш уходящему игроку некому.
	this->menuOpen = false;
	this->editorOpen = false;
	this->editorSelected = -1;
	this->menuPopup = MenuPopup::None;
	this->menuPopupTarget = NULL;
	this->menuConfirmTarget = NULL;
	this->menuApplied = MenuAppliedState();
	this->menuVars.clear();
	for (i32 i = 0; i < (i32)LayoutElement::Count; i++)
	{
		this->editorElements[i] = LayoutElementState();
	}
	this->editorKeys = LayoutKeysState();
	this->editorExtra = LayoutExtraState();
}

bool KZHUDService::CanOpenTrailMenu() const
{
	const MenuSubRows *sub = GetMenuSub(this->menuCategory, this->menuSub);
	return !this->trailMenuParent && !this->menuSkins && sub && KZ_STREQ(sub->phraseKey, KZ_MENU_VISIBILITY_SUB);
}

void KZHUDService::OpenTrailMenu()
{
	auto *parent = static_cast<CCSCustomHudLayout *>(this->ownedMenuLayout.Get());
	if (!parent || !this->CanOpenTrailMenu())
	{
		return;
	}
	if (!this->RotateTrailMenuLayout())
	{
		return;
	}
	this->RenderMenu();
}

void KZHUDService::LeaveTrailMenu()
{
	if (!this->trailMenuParent)
	{
		return;
	}
	if (auto *trail = static_cast<CCSCustomHudLayout *>(this->ownedMenuLayout.Get()))
	{
		trail->SetInputCaptureEnabled(this->player->GetPlayerSlot(), false);
		g_pKZUtils->RemoveEntity(trail);
	}
	this->ownedMenuLayout = this->trailMenuParent->layout;
	this->menuApplied = this->trailMenuParent->applied;
	this->menuVars = std::move(this->trailMenuParent->vars);
	this->trailMenuParent.reset();
}

bool KZHUDService::RotateTrailMenuLayout()
{
	CCSCustomHudLayout *next = this->SpawnMenuLayout(true);
	const CPlayerSlot slot = this->player->GetPlayerSlot();
	if (!next || !next->GetPlayerLayoutState(slot))
	{
		if (next)
		{
			g_pKZUtils->RemoveEntity(next);
		}
		return false;
	}

	// The packed handle is part of each click. Replace it when row/colour identities change;
	// an old packet cannot pick a different colour even after closing and reopening its popup.
	auto *previous = static_cast<CCSCustomHudLayout *>(this->ownedMenuLayout.Get());
	if (previous)
	{
		previous->SetInputCaptureEnabled(slot, false);
		if (this->trailMenuParent)
		{
			g_pKZUtils->RemoveEntity(previous);
		}
		else
		{
			this->SetMenuBoolClass(previous, "opt_root", "hidden", this->menuApplied.optHidden, true);
			previous->GetGlobalLayoutState()->MarkFullChanged();
			this->trailMenuParent.emplace(TrailMenuParent {this->ownedMenuLayout, this->menuApplied, std::move(this->menuVars)});
		}
	}

	this->ownedMenuLayout = next;
	this->menuApplied = MenuAppliedState();
	this->menuVars.clear();
	next->SetInputCaptureEnabled(slot, true);
	return true;
}

// === Запись классов/переменных — диф-кэш =======================================================

void KZHUDService::SetMenuClass(CCSCustomHudLayout *layout, const char *panelId, const char *className, bool on)
{
	// SetHasClass возвращает false, когда сущность упёрлась в HUD_LAYOUT_MAX_INTERNED_STRINGS —
	// дальше окно молча перестаёт обновляться. Отказ обязан быть видимым.
	if (!layout->SetHasClass(panelId, className, on ? k_eHudPanelClassStatus_HasClass : k_eHudPanelClassStatus_DoesNotHaveClass))
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb] panorama_menu_class_dropped reason=intern_limit panel=%s class=%s slot=%i\n", panelId, className,
					this->player->GetPlayerSlot().Get());
	}
}

void KZHUDService::SetMenuBoolClass(CCSCustomHudLayout *layout, const char *panelId, const char *className, bool &cache, bool want)
{
	if (cache != want)
	{
		cache = want;
		this->SetMenuClass(layout, panelId, className, want);
	}
}

void KZHUDService::SetMenuSwapClass(CCSCustomHudLayout *layout, const char *panelId, const char *&cache, const char *want)
{
	if (cache == want)
	{
		return;
	}
	if (cache)
	{
		this->SetMenuClass(layout, panelId, cache, false);
	}
	if (want)
	{
		this->SetMenuClass(layout, panelId, want, true);
	}
	cache = want;
}

void KZHUDService::SetMenuVar(CCSCustomHudLayout *layout, const char *panelId, const char *var, const char *value)
{
	std::string &cached = this->menuVars[var];
	if (cached == value)
	{
		return;
	}
	cached = value;
	if (!layout->SetDialogVariableString(panelId, var, value))
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb] panorama_menu_var_dropped reason=intern_limit panel=%s var=%s slot=%i\n", panelId, var,
					this->player->GetPlayerSlot().Get());
	}
}

// Мимикрия РЕАЛЬНО действует: на экране худ наблюдаемого, а окно читает и пишет только свои
// настройки — правка не даёт видимого эффекта, и об этом надо сказать.
static_function bool IsMenuMimicActive(KZPlayer *player)
{
	if (!player->hudService->GetOwnLayoutPrefs().mimicSpec)
	{
		return false;
	}
	KZPlayer *target = player->specService->GetSpectatedPlayer();
	if (!target || target == player || target->IsFakeClient())
	{
		return false;
	}
	return target->hudService->GetOwnLayoutPrefs().loaded;
}

bool KZHUDService::IsDuplicateMenuAction(i32 key) const
{
	return this->menuToggleKey == key && this->menuToggleTick == g_pKZUtils->GetServerGlobals()->tickcount;
}

void KZHUDService::NoteMenuAction(i32 key)
{
	this->menuToggleKey = key;
	this->menuToggleTick = g_pKZUtils->GetServerGlobals()->tickcount;
}

// === Рендер ===================================================================================

void KZHUDService::RenderLayoutUi()
{
	if (this->editorOpen)
	{
		this->RenderEditor();
	}
	else if (this->menuOpen)
	{
		this->RenderMenu();
	}
}

void KZHUDService::RenderMenu()
{
	bool created = false;
	CCSCustomHudLayout *layout = this->EnsureMenuLayout(created);
	if (!layout)
	{
		return;
	}
	this->SetMenuBoolClass(layout, "opt_root", "hidden", this->menuApplied.optHidden, !this->menuOpen);
	if (!this->menuOpen)
	{
		return;
	}
	this->SetMenuBoolClass(layout, "edit_root", "hidden", this->menuApplied.editHidden, true);

	const char *lang = this->player->languageService->GetLanguage();
	// Шапка (спека gs2 §1.1): заголовок слева, «Игрок <ник>» справа. Подзаголовок, бренд и режим
	// окно больше не рисует (sub/brand_sub/mode не ставим); про мимикрию игрок узнаёт из чата при
	// открытии (OpenLayoutMenu).
	const bool trailPage = this->trailMenuParent.has_value();
	this->SetMenuBoolClass(layout, "opt_root", "trail-page", this->menuApplied.trailPage, trailPage);
	this->SetMenuBoolClass(layout, "m_back", "hidden", this->menuApplied.trailBackHidden, !trailPage);
	const bool trailEntry = this->CanOpenTrailMenu();
	this->SetMenuBoolClass(layout, "m_trails", "hidden", this->menuApplied.trailEntryHidden, !trailEntry);
	this->SetMenuBoolClass(layout, "opt_root", "trail-entry-visible", this->menuApplied.trailEntryVisible, trailEntry);
	if (trailEntry)
	{
		this->SetMenuVar(layout, "opt_root", "trail_title", KZLanguageService::PrepareMessageWithLang(lang, KZ_MENU_TRAIL_TITLE).c_str());
	}
	if (trailPage)
	{
		this->SetMenuVar(layout, "opt_root", "trail_default", KZLanguageService::PrepareMessageWithLang(lang, "Options - Color Reset").c_str());
	}
	this->SetMenuVar(layout, "opt_root", "title",
					 KZLanguageService::PrepareMessageWithLang(lang, trailPage ? KZ_MENU_TRAIL_TITLE : "Options - Title").c_str());
	this->SetMenuVar(layout, "opt_root", "who_cap", KZLanguageService::PrepareMessageWithLang(lang, "Options - Who Caption").c_str());
	this->SetMenuVar(layout, "opt_root", "who", this->player->GetName());
	// Подписи переключателя — одни на все строки tg{i} (показ — классом on).
	this->SetMenuVar(layout, "opt_root", "on_t", KZLanguageService::PrepareMessageWithLang(lang, "Options - On").c_str());
	this->SetMenuVar(layout, "opt_root", "off_t", KZLanguageService::PrepareMessageWithLang(lang, "Options - Off").c_str());
	// Футер §1.5: действие мыши и инфо, без подсказки закрытия (есть крестик).
	this->SetMenuVar(layout, "opt_root", "f_key", KZLanguageService::PrepareMessageWithLang(lang, "Options - Footer Key").c_str());
	this->SetMenuVar(layout, "opt_root", "f_act", KZLanguageService::PrepareMessageWithLang(lang, "Options - Footer Select").c_str());
	this->SetMenuVar(layout, "opt_root", "hint",
					 KZLanguageService::PrepareMessageWithLang(lang, this->menuSkins ? "Options - Skins Hint" : "Options - Hint").c_str());
	// Вкладка «Скины»: класс прячет подвкладки и строки и показывает ks_pane (сетку рисует cyber-menu).
	this->SetMenuBoolClass(layout, "opt_root", "skins", this->menuApplied.optSkins, this->menuSkins);

	// Карточка редактора — только на «Худ» → «Общее», над строками подраздела.
	const bool heroShown = !this->menuSkins && IsHudGeneralSub(this->menuCategory, this->menuSub);
	if (heroShown)
	{
		this->SetMenuVar(layout, "edit_open", "hero_t", KZLanguageService::PrepareMessageWithLang(lang, "Options - Hero Title").c_str());
		this->SetMenuVar(layout, "edit_open", "hero_s", KZLanguageService::PrepareMessageWithLang(lang, "Options - Hero Sub").c_str());
		this->SetMenuVar(layout, "edit_open", "hero_b", KZLanguageService::PrepareMessageWithLang(lang, "Options - Hero Button").c_str());
	}
	this->SetMenuBoolClass(layout, "edit_open", "hidden", this->menuApplied.editOpenHidden, !heroShown);

	if (!trailPage)
	{
		this->RenderMenuTabs(layout);
	}
	this->RenderMenuRows(layout);
	this->RenderMenuPopups(layout);

	// Движковый баг (sdk/entity/ccscustomhudlayout.h, BUGS п.2): смена класса панели не доезжает
	// до стилей её ДЕТЕЙ (.row.t-toggle .tg, .tg.on .tg-knob, .el.sel .tag …) без полного
	// пересчёта слоя. Пометка не заводит ни строку, ни класс — лимита интернирования не касается.
	layout->GetGlobalLayoutState()->MarkFullChanged();
}

void KZHUDService::RenderMenuTabs(CCSCustomHudLayout *layout)
{
	const std::vector<MenuTabRows> &tabs = GetMenuLayout();
	const char *lang = this->player->languageService->GetLanguage();
	const i32 skinsTab = KZMenuSkinsTab();
	for (i32 i = 0; i < KZ_MENU_TABS; i++)
	{
		const bool skins = i == skinsTab;
		const bool used = i < (i32)tabs.size() || skins;
		if (used)
		{
			const std::string label = KZLanguageService::PrepareMessageWithLang(lang, skins ? "Options - Tab Skins" : tabs[i].phraseKey);
			this->SetMenuVar(layout, TabPanel(i), TabVar(i), label.c_str());
			this->SetMenuBoolClass(layout, TabPanel(i), "on", this->menuApplied.tabOn[i], this->menuSkins ? skins : i == this->menuCategory);
		}
		this->SetMenuBoolClass(layout, TabPanel(i), "hidden", this->menuApplied.tabHidden[i], !used);
	}
	// На «Скинах» подвкладок нет (разделы — полоса самой сетки).
	const MenuTabRows *tab = this->menuSkins ? NULL : GetMenuTab(this->menuCategory);
	for (i32 i = 0; i < KZ_MENU_SUBS; i++)
	{
		const bool used = tab && i < (i32)tab->subs.size();
		if (used)
		{
			const std::string label = KZLanguageService::PrepareMessageWithLang(lang, tab->subs[i].phraseKey);
			this->SetMenuVar(layout, StabPanel(i), StabVar(i), label.c_str());
			this->SetMenuBoolClass(layout, StabPanel(i), "on", this->menuApplied.stabOn[i], i == this->menuSub);
		}
		this->SetMenuBoolClass(layout, StabPanel(i), "hidden", this->menuApplied.stabHidden[i], !used);
	}
}

// Тип строки по пункту: Choice — сегменты при <= KZ_MENU_SEGS вариантах, иначе строка-значение
// со списком-попапом (тот же вид, что у шрифта).
static_function const char *GetRowTypeClass(const KZOptItem &it, i32 choiceCount)
{
	switch (it.type)
	{
		case KZOptItemType::Toggle:
			return "t-toggle";
		case KZOptItemType::Choice:
			return choiceCount <= KZ_MENU_SEGS ? "t-seg" : "t-font";
		case KZOptItemType::Size:
			return "t-step";
		case KZOptItemType::Button:
			return "t-btn";
		case KZOptItemType::Color:
			return "t-color";
		case KZOptItemType::Font:
			return "t-font";
		default:
			return KZ_MENU_ROW_TYPE_NONE;
	}
}

void KZHUDService::RenderMenuRows(CCSCustomHudLayout *layout)
{
	const bool trailPage = this->trailMenuParent.has_value();
	const std::vector<MenuRowBinding> &rows = trailPage ? GetTrailMenuRows() : GetMenuSubRows(this->menuCategory, this->menuSub);
	const char *lang = this->player->languageService->GetLanguage();

	for (i32 i = 0; i < KZ_MENU_ROWS; i++)
	{
		const MenuRowBinding *row = i < (i32)rows.size() ? &rows[i] : NULL;
		const bool isItem = row != NULL;
		// Заголовок группы — над её первой строкой.
		const bool isSection = row && row->groupTop && row->groupKey;
		bool multi = false;
		if (isSection)
		{
			const std::string label = KZLanguageService::PrepareMessageWithLang(lang, row->groupKey);
			this->SetMenuVar(layout, SecPanel(i), SecVar(i), label.c_str());
		}
		if (isItem)
		{
			const KZOptItem &it = *row->item;
			this->SetMenuVar(layout, LblPanel(i), LblVar(i), KZLanguageService::PrepareMessageWithLang(lang, it.phraseKey).c_str());
			const std::string subText = it.subKey ? KZLanguageService::PrepareMessageWithLang(lang, it.subKey) : "";
			this->SetMenuVar(layout, SubPanel(i), SubVar(i), subText.c_str());

			std::vector<KZChoice> choices;
			i64 current = -1;
			if (it.type == KZOptItemType::Choice)
			{
				BuildListChoices(this->player, it, 0, choices, current);
			}
			const char *rowType = GetRowTypeClass(it, (i32)choices.size());
			const char *swatch = NULL;
			const char *trailDefault = nullptr;
			bool on = false;
			switch (it.type)
			{
				case KZOptItemType::Toggle:
					on = GetToggleValue(this->player, it);
					break;
				case KZOptItemType::Choice:
					if ((i32)choices.size() <= KZ_MENU_SEGS)
					{
						for (i32 k = 0; k < KZ_MENU_SEGS; k++)
						{
							const bool used = k < (i32)choices.size();
							if (used)
							{
								this->SetMenuVar(layout, SegPanel(i, k), SegVar(i, k), choices[k].label.c_str());
								this->SetMenuBoolClass(layout, SegPanel(i, k), "on", this->menuApplied.segOn[i][k],
													   choices[k].selected || choices[k].id == current);
							}
							this->SetMenuBoolClass(layout, SegPanel(i, k), "hidden", this->menuApplied.segHidden[i][k], !used);
						}
					}
					else
					{
						this->SetMenuVar(layout, FnPanel(i), FnVar(i), GetChoiceValueLabel(this->player, it).c_str());
					}
					break;
				case KZOptItemType::Font:
				{
					const char *slug = this->player->optionService->GetPreferenceStr(it.prefKey, FontItemFallback(it));
					this->SetMenuVar(layout, FnPanel(i), FnVar(i), panorama::GetFontDisplayName(slug, FontItemFallback(it)));
					break;
				}
				case KZOptItemType::Size:
				{
					char buf[24];
					if (trailPage)
					{
						const i32 preset = trailappearance::WidthPreset(this->player->optionService->GetPreferenceFloat(it.prefKey, it.idef));
						const bool beam = KZ_STREQ(it.prefKey, trailappearance::BeamWidth);
						V_snprintf(buf, sizeof(buf), "%.3g", trailappearance::WidthDiameter(preset, beam));
						this->SetMenuBoolClass(layout, StDecPanel(i), "trail-limit", this->menuApplied.trailWidthMin[i], preset == 0);
						this->SetMenuBoolClass(layout, StIncPanel(i), "trail-limit", this->menuApplied.trailWidthMax[i],
											   preset == trailappearance::LastWidthPreset);
					}
					else
					{
						const i32 value = GetScaledDisplay(this->player, it.prefKey, it.idef, it.scale, it.storage == KZOptStorage::Float);
						V_snprintf(buf, sizeof(buf), "%i%s", value, it.unit ? it.unit : "");
					}
					this->SetMenuVar(layout, StValPanel(i), StValVar(i), buf);
					break;
				}
				case KZOptItemType::Button:
					this->SetMenuVar(layout, BtPanel(i), BtVar(i), KZLanguageService::PrepareMessageWithLang(lang, GetMenuButtonPhrase(it)).c_str());
					break;
				case KZOptItemType::Color:
					if (trailPage)
					{
						const i32 entry = TrailColorEntry(TrailMenuColor(*this->player->optionService, it));
						if (entry < 0)
						{
							static constexpr const char *defaults[] = {"trail-default-beam", "trail-default-lead-ground", "trail-default-lead-air"};
							trailDefault = defaults[it.tag];
							if (it.tag != 0)
							{
								swatch = panorama::GetColorEntryBgClass(panorama::FindColorEntry(DefaultLeadTrailColor(it.tag == 1)));
							}
						}
						else
						{
							swatch = panorama::GetColorEntryBgClass(entry);
						}
					}
					else
					{
						swatch = panorama::GetColorEntryBgClass(GetItemColorEntry(this->GetMHUDColorPref(it.prefKey, it.cdef), it));
					}
					break;
				default:
					break;
			}
			// Чипы — только пока пункт рисуется сегментами: при > KZ_MENU_SEGS вариантах это строка-
			// значение со списком-попапом, где отметки ставит сам список.
			multi = IsMultiChoiceMenuItem(it) && (i32)choices.size() <= KZ_MENU_SEGS;
			this->SetMenuSwapClass(layout, RowPanel(i), this->menuApplied.rowType[i], rowType);
			if (trailPage)
			{
				this->SetMenuSwapClass(layout, RowPanel(i), this->menuApplied.trailDefault[i], trailDefault);
			}
			this->SetMenuBoolClass(layout, TgPanel(i), "on", this->menuApplied.tgOn[i], on);
			this->SetMenuSwapClass(layout, ClPanel(i), this->menuApplied.clBg[i], swatch);
		}
		this->SetMenuBoolClass(layout, RowPanel(i), "gtop", this->menuApplied.rowGtop[i], isItem && row->groupTop);
		this->SetMenuBoolClass(layout, RowPanel(i), "gbot", this->menuApplied.rowGbot[i], isItem && row->groupBottom);
		this->SetMenuBoolClass(layout, RowPanel(i), "dis", this->menuApplied.rowDis[i], isItem && !IsMenuItemEnabled(this->player, *row->item));
		this->SetMenuBoolClass(layout, RowPanel(i), "rst", this->menuApplied.rowRst[i], isItem && IsResetMenuItem(*row->item));
		this->SetMenuBoolClass(layout, RowPanel(i), "ext", this->menuApplied.rowExt[i], isItem && IsExternalMenuItem(*row->item));
		this->SetMenuBoolClass(layout, RowPanel(i), "multi", this->menuApplied.rowMulti[i], multi);
		// Значение «раскрыто», пока для этой строки открыт список.
		this->SetMenuBoolClass(layout, RowPanel(i), "open", this->menuApplied.rowOpen[i],
							   isItem && this->menuPopup == MenuPopup::List && this->menuPopupTarget == row->item);
		// Без второй строки аддон прячет пустую подпись — иначе однострочный пункт съезжает вверх.
		this->SetMenuBoolClass(layout, RowPanel(i), "nosub", this->menuApplied.rowNosub[i], isItem && !row->item->subKey);
		this->SetMenuBoolClass(layout, SecPanel(i), "hidden", this->menuApplied.secHidden[i], !isSection);
		this->SetMenuBoolClass(layout, RowPanel(i), "hidden", this->menuApplied.rowHidden[i], !isItem);
	}
}

void KZHUDService::RenderMenuPopups(CCSCustomHudLayout *layout)
{
	this->SetMenuBoolClass(layout, "color_popup", "hidden", this->menuApplied.colorPopupHidden, this->menuPopup != MenuPopup::Color);
	this->SetMenuBoolClass(layout, "list_popup", "hidden", this->menuApplied.listPopupHidden, this->menuPopup != MenuPopup::List);
	this->SetMenuBoolClass(layout, "confirm_popup", "hidden", this->menuApplied.confirmPopupHidden, this->menuPopup != MenuPopup::Confirm);
	// Затемнение под попапом (спека gs2 §1.6): hittest, клик мимо попапа не уходит в окно.
	this->SetMenuBoolClass(layout, "pop_dim", "hidden", this->menuApplied.popDimHidden, this->menuPopup == MenuPopup::None);
	// Редактор (вариант B, контракт port2 §6): цвет/шрифт встают на место панели свойств, pop_dim
	// прозрачный, но ловит клики; dock-l — зеркально, если док слева. confirm_popup — по центру, без ed.
	const bool ed = this->editorOpen;
	const bool dockL = ed && this->editorDockLeft;
	this->SetMenuBoolClass(layout, "color_popup", "ed", this->menuApplied.colorPopupEd, ed);
	this->SetMenuBoolClass(layout, "list_popup", "ed", this->menuApplied.listPopupEd, ed);
	// Подтверждение и в редакторе — по центру с обычным затемнением (спека редактора §7).
	this->SetMenuBoolClass(layout, "pop_dim", "ed", this->menuApplied.popDimEd, ed && this->menuPopup != MenuPopup::Confirm);
	this->SetMenuBoolClass(layout, "color_popup", "dock-l", this->menuApplied.colorPopupDockL, dockL);
	this->SetMenuBoolClass(layout, "list_popup", "dock-l", this->menuApplied.listPopupDockL, dockL);
	// Значение шрифта «раскрыто», пока его список открыт из редактора (в окне — open на row{i}).
	this->SetMenuBoolClass(layout, "ep_font", "open", this->menuApplied.epFontOpen, ed && this->menuPopup == MenuPopup::List);
	switch (this->menuPopup)
	{
		case MenuPopup::Color:
			this->RenderMenuColorPopup(layout);
			break;
		case MenuPopup::List:
			this->RenderMenuListPopup(layout);
			break;
		case MenuPopup::Confirm:
			this->RenderMenuConfirmPopup(layout);
			break;
		default:
			break;
	}
}

void KZHUDService::RenderMenuColorPopup(CCSCustomHudLayout *layout)
{
	const KZOptItem *it = this->menuPopupTarget;
	if (!it || it->type != KZOptItemType::Color)
	{
		return;
	}
	const char *lang = this->player->languageService->GetLanguage();
	this->SetMenuVar(layout, "color_popup", "cp_title", KZLanguageService::PrepareMessageWithLang(lang, it->phraseKey).c_str());
	this->SetMenuVar(layout, "color_popup", "cp_reset", KZLanguageService::PrepareMessageWithLang(lang, "Options - Color Reset").c_str());
	// Кнопка color_ok общая для окна и редактора: без переменной она пустая.
	this->SetMenuVar(layout, "color_popup", "cp_ok", KZLanguageService::PrepareMessageWithLang(lang, "HUD Editor - Apply").c_str());

	const bool trail = this->trailMenuParent.has_value();
	const TrailPaletteSelection *selection = trail ? &this->trailPaletteSelections[it->tag] : nullptr;
	const i32 pending = trail ? TrailColorEntry(TrailMenuColor(*this->player->optionService, *it))
							  : (this->menuColorPending >= 0 ? this->menuColorPending
															: GetItemColorEntry(this->GetMHUDColorPref(it->prefKey, it->cdef), *it));
	const bool defaultTrail = trail && pending < 0;
	this->SetMenuBoolClass(layout, "color_popup", "trail-palette", this->menuApplied.trailPalette, trail);
	this->SetMenuBoolClass(layout, "trail_color_reset", "trail-limit", this->menuApplied.trailColorResetDisabled, defaultTrail);
	this->SetMenuBoolClass(layout, "color_cur", "trail-no-rgb", this->menuApplied.trailBeamDefault, defaultTrail && it->tag == 0);
	const char *leadDefault = defaultTrail && it->tag != 0 ? (it->tag == 1 ? "trail-lead-ground-color" : "trail-lead-air-color") : nullptr;
	this->SetMenuSwapClass(layout, "color_cur", this->menuApplied.trailLeadDefault, leadDefault);
	for (i32 i = 0; i < KZ_MENU_PRESETS; i++)
	{
		const i32 entry = panorama::GetPresetEntry(i);
		this->SetMenuSwapClass(layout, CpPanel(i), this->menuApplied.cpBg[i], panorama::GetColorEntryBgClass(entry));
		this->SetMenuBoolClass(layout, CpPanel(i), "on", this->menuApplied.cpOn[i], selection ? selection->preset == i : entry == pending);
	}
	// Оттенок — средняя яркость строки сетки (cv3); яркости — по выбранному оттенку (или первому).
	const i32 selectedHue = selection ? selection->hue : this->menuColorHue;
	const i32 hue = Clamp(selectedHue, 0, KZ_MENU_HUES - 1);
	for (i32 h = 0; h < KZ_MENU_HUES; h++)
	{
		this->SetMenuSwapClass(layout, ChPanel(h), this->menuApplied.chBg[h], panorama::GetColorEntryBgClass(panorama::GetHueLumEntry(h, 3)));
		this->SetMenuBoolClass(layout, ChPanel(h), "on", this->menuApplied.chOn[h], h == selectedHue);
	}
	for (i32 l = 0; l < KZ_MENU_LUMS; l++)
	{
		const i32 entry = panorama::GetHueLumEntry(hue, l);
		this->SetMenuSwapClass(layout, CvPanel(l), this->menuApplied.cvBg[l], panorama::GetColorEntryBgClass(entry));
		this->SetMenuBoolClass(layout, CvPanel(l), "on", this->menuApplied.cvOn[l], selection ? selection->tone == l : selectedHue >= 0 && entry == pending);
	}
	const i32 swatchEntry = leadDefault ? panorama::FindColorEntry(DefaultLeadTrailColor(it->tag == 1)) : pending;
	this->SetMenuSwapClass(layout, "color_cur", this->menuApplied.colorCur, swatchEntry < 0 ? nullptr : panorama::GetColorEntryBgClass(swatchEntry));
	char hex[24] {};
	if (defaultTrail)
	{
		this->SetMenuVar(layout, "color_popup", "chex", "");
		return;
	}
	if (pending < panorama::GetSolidColorCount())
	{
		const Color c = panorama::GetColorEntryValue(pending);
		V_snprintf(hex, sizeof(hex), "#%02X%02X%02X", c.r(), c.g(), c.b());
	}
	else
	{
		V_snprintf(hex, sizeof(hex), "GRAD %i", pending - panorama::GetSolidColorCount());
	}
	this->SetMenuVar(layout, "color_popup", "chex", hex);
}

// Срез страницы попапа списка — ОДИН расчёт для рендера, листания и клика.
static_function void GetListPopupSlice(i32 total, i32 &page, i32 &first, i32 &count, i32 &pages)
{
	pages = MAX(1, (total + KZ_MENU_LIST_ROWS - 1) / KZ_MENU_LIST_ROWS);
	page = Clamp(page, 0, pages - 1);
	first = page * KZ_MENU_LIST_ROWS;
	count = Clamp(total - first, 0, KZ_MENU_LIST_ROWS);
}

void KZHUDService::RenderMenuListPopup(CCSCustomHudLayout *layout)
{
	const KZOptItem *it = this->menuPopupTarget;
	if (!it)
	{
		return;
	}
	const bool isFont = it->type == KZOptItemType::Font;
	std::vector<KZChoice> choices;
	i64 current = -1;
	BuildListChoices(this->player, *it, this->menuListFamily, choices, current);
	i32 first = 0;
	i32 count = 0;
	i32 pages = 1;
	GetListPopupSlice((i32)choices.size(), this->menuPopupPage, first, count, pages);
	for (i32 i = 0; i < KZ_MENU_LIST_ROWS; i++)
	{
		const bool used = i < count;
		if (used)
		{
			const KZChoice &c = choices[first + i];
			this->SetMenuVar(layout, LiPanel(i), LiVar(i), c.label.c_str());
			this->SetMenuBoolClass(layout, LiPanel(i), "on", this->menuApplied.liOn[i], c.selected || c.id == current);
			// Строка шрифта нарисована СВОИМ начертанием: выбирать шрифт по одному названию — гадание.
			this->SetMenuSwapClass(layout, LiPanel(i), this->menuApplied.liFont[i], isFont ? panorama::GetFontClassAt((i32)c.id) : NULL);
		}
		this->SetMenuBoolClass(layout, LiPanel(i), "hidden", this->menuApplied.liHidden[i], !used);
	}
	for (i32 f = 0; f < KZ_MENU_FAMILIES; f++)
	{
		this->SetMenuBoolClass(layout, LfPanel(f), "hidden", this->menuApplied.lfHidden[f], !isFont);
		this->SetMenuBoolClass(layout, LfPanel(f), "on", this->menuApplied.lfOn[f], isFont && f == this->menuListFamily);
	}
	const char *lang = this->player->languageService->GetLanguage();
	this->SetMenuVar(layout, "list_popup", "lp_title", KZLanguageService::PrepareMessageWithLang(lang, it->phraseKey).c_str());
	char page[16];
	V_snprintf(page, sizeof(page), "%i / %i", this->menuPopupPage + 1, pages);
	this->SetMenuVar(layout, "list_popup", "lpg", page);
}

void KZHUDService::RenderMenuConfirmPopup(CCSCustomHudLayout *layout)
{
	const char *lang = this->player->languageService->GetLanguage();
	this->SetMenuVar(layout, "confirm_popup", "ct", KZLanguageService::PrepareMessageWithLang(lang, "Confirm - ResetAll Title").c_str());
	this->SetMenuVar(layout, "confirm_popup", "cb", KZLanguageService::PrepareMessageWithLang(lang, "Confirm - ResetAll Body").c_str());
	this->SetMenuVar(layout, "confirm_popup", "c_no", KZLanguageService::PrepareMessageWithLang(lang, "Confirm - ResetAll No").c_str());
	this->SetMenuVar(layout, "confirm_popup", "c_yes", KZLanguageService::PrepareMessageWithLang(lang, "Confirm - ResetAll Yes").c_str());
}

// === Взаимодействие ============================================================================

void KZHUDService::SelectMenuTab(i32 tab)
{
	if (!GetMenuTab(tab))
	{
		return;
	}
	this->LeaveMenuSkins();
	if (this->menuPopup != MenuPopup::None)
	{
		this->CloseMenuPopup();
	}
	if (tab != this->menuCategory)
	{
		this->menuCategory = tab;
		this->menuSub = 0;
	}
	this->RenderMenu();
}

void KZHUDService::SelectMenuSub(i32 sub)
{
	if (!GetMenuSub(this->menuCategory, sub))
	{
		return;
	}
	this->LeaveMenuSkins();
	if (this->menuPopup != MenuPopup::None)
	{
		this->CloseMenuPopup();
	}
	this->menuSub = sub;
	this->RenderMenu();
}

// control: 0 — сама строка/тумблер/кнопка/свотч/значение (главное действие по типу),
// 1 — сегмент arg, 2 — степпер на arg (±1).
void KZHUDService::MenuRowAction(i32 rowIndex, i32 control, i32 arg)
{
	const bool trailPage = this->trailMenuParent.has_value();
	const std::vector<MenuRowBinding> &rows = trailPage ? GetTrailMenuRows() : GetMenuSubRows(this->menuCategory, this->menuSub);
	const MenuRowBinding *row = rowIndex >= 0 && rowIndex < (i32)rows.size() ? &rows[rowIndex] : NULL;
	if (!row)
	{
		return;
	}
	const KZOptItem &it = *row->item;
	// enabledBy/isEnabled: клик мимо (клиент мог прислать клик по устаревшему кадру разметки).
	if (!IsMenuItemEnabled(this->player, it))
	{
		return;
	}
	// Вложенные кнопки (tg{i} внутри row{i}) могли прийти обе — второе действие по строке в том же
	// тике гасим, иначе тумблер щёлкнул бы дважды и остался на месте. Ключ ставится ниже, только
	// когда действие реально выполнено: движок может сначала прислать клик по родительской строке
	// (control 0), который у сегментов/степперов ничего не делает, — он не должен съесть следующий
	// за ним в том же тике клик по сегменту sg{i}_{k} или степперу.
	const i32 dupKey = 1000 + rowIndex;
	if (this->IsDuplicateMenuAction(dupKey))
	{
		return;
	}
	if (this->menuPopup != MenuPopup::None)
	{
		this->CloseMenuPopup();
	}
	auto *opts = this->player->optionService;
	switch (it.type)
	{
		case KZOptItemType::Toggle:
			if (control != 0)
			{
				return;
			}
			this->NoteMenuAction(dupKey);
			// AddActionToggle: щёлкает сервис, сырая запись префа запрещена (prefKey может быть NULL).
			if (it.onActivate)
			{
				it.onActivate(this->player, it.tag);
			}
			else
			{
				opts->SetPreferenceBool(it.prefKey, !opts->GetPreferenceBool(it.prefKey, it.idef != 0));
			}
			break;
		case KZOptItemType::Choice:
		{
			std::vector<KZChoice> choices;
			i64 current = -1;
			BuildListChoices(this->player, it, 0, choices, current);
			if ((i32)choices.size() > KZ_MENU_SEGS)
			{
				if (control == 0)
				{
					this->NoteMenuAction(dupKey);
					this->OpenMenuPopup(MenuPopup::List, &it);
				}
				return;
			}
			if (control != 1 || arg < 0 || arg >= (i32)choices.size() || !it.onPick)
			{
				return;
			}
			this->NoteMenuAction(dupKey);
			it.onPick(this->player, it.tag, choices[arg].id);
			break;
		}
		case KZOptItemType::Font:
			if (control == 0)
			{
				this->NoteMenuAction(dupKey);
				this->OpenMenuPopup(MenuPopup::List, &it);
			}
			return;
		case KZOptItemType::Color:
			if (control == 0)
			{
				this->NoteMenuAction(dupKey);
				this->OpenMenuPopup(MenuPopup::Color, &it);
			}
			return;
		case KZOptItemType::Size:
		{
			if (control != 2)
			{
				return;
			}
			if (trailPage)
			{
				const i32 current = trailappearance::WidthPreset(opts->GetPreferenceFloat(it.prefKey, it.idef));
				const i32 next = Clamp(current + arg, 0, trailappearance::LastWidthPreset);
				if (next != current)
				{
					this->NoteMenuAction(dupKey);
					opts->SetPreferenceFloat(it.prefKey, trailappearance::WidthPresets[next]);
					this->RenderMenu();
				}
				return;
			}
			this->NoteMenuAction(dupKey);
			const bool isFloat = it.storage == KZOptStorage::Float;
			const i32 cur = GetScaledDisplay(this->player, it.prefKey, it.idef, it.scale, isFloat);
			SetScaledDisplay(this->player, it.prefKey, panorama::SnapToStep(cur + StepDelta(cur, arg), it.lo, it.hi), it.scale, isFloat);
			break;
		}
		case KZOptItemType::Button:
			if (control != 0)
			{
				return;
			}
			this->NoteMenuAction(dupKey);
			if (it.phraseKey && V_strcmp(it.phraseKey, KZ_MENU_RESET_ALL_PHRASE) == 0)
			{
				this->OpenMenuConfirm(&it);
				return;
			}
			if (it.onActivate)
			{
				it.onActivate(this->player, it.tag);
			}
			break;
		default:
			return;
	}
	// Любая запись префа видна в panorama только после RefreshLayoutPrefs (кэш префов худа).
	this->RefreshLayoutPrefs();
	this->RenderLayoutUi();
}

void KZHUDService::OpenMenuPopup(MenuPopup kind, const KZOptItem *item)
{
	if (!item)
	{
		return;
	}
	if (this->menuPopup != MenuPopup::None)
	{
		this->CloseMenuPopup();
	}
	this->menuPopup = kind;
	this->menuPopupTarget = item;
	this->menuPopupPage = 0;
	this->menuColorPending = -1;
	this->menuColorHue = -1;
	if (kind == MenuPopup::Color && this->trailMenuParent)
	{
		this->RestoreTrailPalette(*item);
	}
	if (kind == MenuPopup::List && item->type == KZOptItemType::Font)
	{
		// Список шрифтов открывается на семействе и странице ТЕКУЩЕГО значения.
		std::vector<KZChoice> all;
		i64 current = -1;
		BuildListChoices(this->player, *item, 0, all, current);
		const i32 group = current >= 0 ? FontGroupOf((i32)current) : -1;
		this->menuListFamily = group >= 0 ? group : 0;
		std::vector<KZChoice> rows;
		BuildListChoices(this->player, *item, this->menuListFamily, rows, current);
		for (i32 i = 0; i < (i32)rows.size(); i++)
		{
			if (rows[i].id == current)
			{
				this->menuPopupPage = i / KZ_MENU_LIST_ROWS;
			}
		}
	}
	else if (kind == MenuPopup::List)
	{
		std::vector<KZChoice> rows;
		i64 current = -1;
		BuildListChoices(this->player, *item, 0, rows, current);
		for (i32 i = 0; i < (i32)rows.size(); i++)
		{
			if (rows[i].id == current || rows[i].selected)
			{
				this->menuPopupPage = i / KZ_MENU_LIST_ROWS;
				break;
			}
		}
	}
	// onEdit(begin=true/false) — контракт модели: пункт узнаёт, что его правят.
	if (item->onEdit)
	{
		item->onEdit(this->player, item->tag, true);
	}
	this->RenderLayoutUi();
}

// Все явные пути закрытия попапа (кнопка *_close, клик по другой строке, смена вкладки, закрытие
// окна/редактора) идут сюда; DestroyOwnedMenuLayout колбэк сознательно не зовёт.
void KZHUDService::CloseMenuPopup()
{
	const KZOptItem *it = this->menuPopupTarget;
	const bool hadPopup = this->menuPopup != MenuPopup::None && this->menuPopup != MenuPopup::Confirm;
	this->menuPopup = MenuPopup::None;
	this->menuPopupTarget = NULL;
	this->menuConfirmTarget = NULL;
	this->menuColorPending = -1;
	this->menuColorHue = -1;
	if (hadPopup && it && it->onEdit)
	{
		it->onEdit(this->player, it->tag, false);
	}
	this->RenderLayoutUi();
}

void KZHUDService::MenuPopupPageStep(i32 delta)
{
	if (this->menuPopup != MenuPopup::List || !this->menuPopupTarget)
	{
		return;
	}
	std::vector<KZChoice> choices;
	i64 current = -1;
	BuildListChoices(this->player, *this->menuPopupTarget, this->menuListFamily, choices, current);
	i32 first = 0;
	i32 count = 0;
	i32 pages = 1;
	i32 page = this->menuPopupPage + delta;
	GetListPopupSlice((i32)choices.size(), page, first, count, pages);
	this->menuPopupPage = page;
	this->RenderLayoutUi();
}

void KZHUDService::MenuListPick(i32 slot)
{
	const KZOptItem *it = this->menuPopupTarget;
	if (this->menuPopup != MenuPopup::List || !it || (it->type != KZOptItemType::Choice && it->type != KZOptItemType::Font))
	{
		return;
	}
	std::vector<KZChoice> choices;
	i64 current = -1;
	BuildListChoices(this->player, *it, this->menuListFamily, choices, current);
	i32 first = 0;
	i32 count = 0;
	i32 pages = 1;
	GetListPopupSlice((i32)choices.size(), this->menuPopupPage, first, count, pages);
	if (slot < 0 || slot >= count)
	{
		return;
	}
	const KZChoice &c = choices[first + slot];
	if (it->type == KZOptItemType::Font)
	{
		// id = индекс в таблице шрифтов (BuildListChoices); пишем слаг напрямую — у Font-пункта нет onPick.
		this->player->optionService->SetPreferenceStr(it->prefKey, panorama::GetFontSlugAt((i32)c.id));
	}
	else if (it->onPick)
	{
		it->onPick(this->player, it->tag, c.id);
	}
	this->RefreshLayoutPrefs();
	this->RenderLayoutUi();
}

void KZHUDService::MenuColorApply()
{
	const KZOptItem *it = this->menuPopupTarget;
	if (this->menuPopup != MenuPopup::Color || !it || it->type != KZOptItemType::Color)
	{
		return;
	}
	if (this->menuColorPending >= 0)
	{
		this->SetMHUDColorPref(it->prefKey, panorama::GetColorEntryValue(this->menuColorPending));
		this->RefreshLayoutPrefs();
	}
	this->CloseMenuPopup();
}

void KZHUDService::OpenMenuConfirm(const KZOptItem *item)
{
	if (!item)
	{
		return;
	}
	if (this->menuPopup != MenuPopup::None)
	{
		this->CloseMenuPopup();
	}
	this->menuPopup = MenuPopup::Confirm;
	this->menuConfirmTarget = item;
	this->RenderLayoutUi();
}

void KZHUDService::RestoreTrailPalette(const KZOptItem &item)
{
	auto &selection = this->trailPaletteSelections[item.tag];
	const i64 packed = TrailMenuColor(*this->player->optionService, item);
	if (selection.packed == packed)
	{
		return;
	}
	selection = {packed};
	const i32 entry = TrailColorEntry(packed);
	if (entry < 0)
	{
		return;
	}
	for (i32 i = 0; i < KZ_MENU_PRESETS; i++)
	{
		if (panorama::GetPresetEntry(i) == entry)
		{
			selection.preset = i;
			return;
		}
	}
	for (i32 hue = 0; hue < KZ_MENU_HUES; hue++)
	{
		for (i32 tone = 0; tone < KZ_MENU_LUMS; tone++)
		{
			if (panorama::GetHueLumEntry(hue, tone) == entry)
			{
				selection.hue = hue;
				selection.tone = tone;
				return;
			}
		}
	}
}

bool KZHUDService::HandleTrailPaletteClick(const char *id)
{
	const KZOptItem *item = this->menuPopupTarget;
	if (this->menuPopup != MenuPopup::Color || !item)
	{
		return false;
	}
	if (KZ_STREQ(id, "color_close") || KZ_STREQ(id, "pop_dim"))
	{
		if (this->RotateTrailMenuLayout())
		{
			this->CloseMenuPopup();
		}
		else
		{
			this->CloseLayoutMenu();
		}
		return true;
	}

	auto *options = this->player->optionService;
	auto &selection = this->trailPaletteSelections[item->tag];
	TrailPaletteSelection next;
	i32 first = -1;
	i32 second = -1;
	i32 entry = -1;
	if (ParseIndexed(id, "cp", first, second) && second < 0 && first >= 0 && first < KZ_MENU_PRESETS)
	{
		next.preset = first;
		entry = panorama::GetPresetEntry(first);
	}
	else if (ParseIndexed(id, "ch", first, second) && second < 0 && first >= 0 && first < KZ_MENU_HUES)
	{
		next.hue = first;
		next.tone = 3;
		entry = panorama::GetHueLumEntry(next.hue, next.tone);
	}
	else if (ParseIndexed(id, "cv", first, second) && second < 0 && first >= 0 && first < KZ_MENU_LUMS)
	{
		next.hue = MAX(selection.hue, 0);
		next.tone = first;
		entry = panorama::GetHueLumEntry(next.hue, next.tone);
	}
	else if (!KZ_STREQ(id, "trail_color_reset"))
	{
		return false;
	}

	if (entry >= 0)
	{
		if (entry >= panorama::GetSolidColorCount())
		{
			return false;
		}
		next.packed = PackColorForPref(panorama::GetColorEntryValue(entry));
	}

	// The shade buttons only change identity when the effective hue changes.
	if (MAX(next.hue, 0) != MAX(selection.hue, 0) && !this->RotateTrailMenuLayout())
	{
		return false;
	}
	selection = next;
	const i64 missing = item->tag == 0 ? 0 : trailappearance::MissingColor;
	if (options->GetPreferenceInt(item->prefKey, missing) != next.packed)
	{
		options->SetPreferenceInt(item->prefKey, next.packed);
	}
	this->RenderMenu();
	return true;
}

// Клики попапов — общие для окна и редактора. true — клик принадлежал попапу.
bool KZHUDService::HandleMenuPopupClick(const char *id)
{
	i32 a = -1;
	i32 b = -1;
	// pop_dim — клик мимо попапа: закрыть без применения (у confirm — как «Отмена»), и в окне, и в
	// редакторе (HandleEditorClick его не перехватывает).
	if (!V_strcmp(id, "color_close") || !V_strcmp(id, "list_close") || !V_strcmp(id, "confirm_no") || !V_strcmp(id, "pop_dim"))
	{
		this->CloseMenuPopup();
		return true;
	}
	if (!V_strcmp(id, "confirm_yes"))
	{
		const KZOptItem *it = this->menuConfirmTarget;
		if (this->menuPopup == MenuPopup::Confirm && it && it->onActivate)
		{
			it->onActivate(this->player, it->tag);
			this->RefreshLayoutPrefs();
		}
		this->CloseMenuPopup();
		return true;
	}
	if (!V_strcmp(id, "color_ok"))
	{
		this->MenuColorApply();
		return true;
	}
	if (!V_strcmp(id, "color_reset"))
	{
		// Сброс ставит дефолт пункта в «выбранный» — применяет, как и любой выбор, color_ok.
		if (this->menuPopup == MenuPopup::Color && this->menuPopupTarget)
		{
			this->menuColorPending = MAX(0, panorama::FindColorEntry(this->menuPopupTarget->cdef));
			this->RenderLayoutUi();
		}
		return true;
	}
	if (!V_strcmp(id, "lp_prev") || !V_strcmp(id, "lp_next"))
	{
		this->MenuPopupPageStep(id[3] == 'p' ? -1 : 1);
		return true;
	}
	if (this->menuPopup == MenuPopup::Color)
	{
		if (ParseIndexed(id, "cp", a, b) && b < 0 && a < KZ_MENU_PRESETS)
		{
			this->menuColorPending = panorama::GetPresetEntry(a);
			this->menuColorHue = -1;
			this->RenderLayoutUi();
			return true;
		}
		if (ParseIndexed(id, "ch", a, b) && b < 0 && a < KZ_MENU_HUES)
		{
			this->menuColorHue = a;
			this->menuColorPending = panorama::GetHueLumEntry(a, 3);
			this->RenderLayoutUi();
			return true;
		}
		if (ParseIndexed(id, "cv", a, b) && b < 0 && a < KZ_MENU_LUMS)
		{
			this->menuColorHue = MAX(this->menuColorHue, 0);
			this->menuColorPending = panorama::GetHueLumEntry(this->menuColorHue, a);
			this->RenderLayoutUi();
			return true;
		}
	}
	if (this->menuPopup == MenuPopup::List)
	{
		if (ParseIndexed(id, "li", a, b) && b < 0)
		{
			this->MenuListPick(a);
			return true;
		}
		if (ParseIndexed(id, "lf", a, b) && b < 0 && a < KZ_MENU_FAMILIES)
		{
			if (this->menuPopupTarget && this->menuPopupTarget->type == KZOptItemType::Font)
			{
				this->menuListFamily = a;
				this->menuPopupPage = 0;
				this->RenderLayoutUi();
			}
			return true;
		}
	}
	return false;
}

bool KZHUDService::HandleMenuWindowClick(const char *id)
{
	i32 a = -1;
	i32 b = -1;
	if (!V_strcmp(id, "m_close"))
	{
		this->CloseLayoutMenu();
		return true;
	}
	if (this->trailMenuParent)
	{
		if (KZ_STREQ(id, "m_back"))
		{
			this->LeaveTrailMenu();
			this->RenderMenu();
			if (auto *parent = static_cast<CCSCustomHudLayout *>(this->ownedMenuLayout.Get()))
			{
				parent->SetInputCaptureEnabled(this->player->GetPlayerSlot(), true);
			}
			return true;
		}
		if ((ParseIndexed(id, "row", a, b) || ParseIndexed(id, "cl", a, b)) && b < 0)
		{
			this->MenuRowAction(a, 0, 0);
		}
		else if (ParseIndexed(id, "st", a, b, "_dec") && b < 0)
		{
			this->MenuRowAction(a, 2, -1);
		}
		else if (ParseIndexed(id, "st", a, b, "_inc") && b < 0)
		{
			this->MenuRowAction(a, 2, 1);
		}
		return true;
	}
	if (KZ_STREQ(id, "m_trails"))
	{
		if (this->menuPopup == MenuPopup::None)
		{
			this->OpenTrailMenu();
		}
		return true;
	}
	if (!V_strcmp(id, "edit_open"))
	{
		this->OpenHudEditor();
		return true;
	}
	// Встроенная страница «Скины»: кнопки ks_* — клики cyber-menu (без префикса, как у моста).
	if (this->menuSkins && !V_strncmp(id, "ks_", 3))
	{
		this->ForwardMenuEmbedClick(id + 3);
		return true;
	}
	if (ParseIndexed(id, "tab", a, b) && b < 0)
	{
		if (a >= 0 && a == KZMenuSkinsTab())
		{
			// Повторный клик по открытой вкладке переподключает сетку (на случай пропавшей сессии cyber-menu).
			this->SelectMenuSkins(this->menuSkins);
		}
		else
		{
			this->SelectMenuTab(a);
		}
		return true;
	}
	if (ParseIndexed(id, "stab", a, b) && b < 0)
	{
		this->SelectMenuSub(a);
		return true;
	}
	if (ParseIndexed(id, "st", a, b, "_dec"))
	{
		this->MenuRowAction(a, 2, -1);
		return true;
	}
	if (ParseIndexed(id, "st", a, b, "_inc"))
	{
		this->MenuRowAction(a, 2, 1);
		return true;
	}
	if (ParseIndexed(id, "sg", a, b) && b >= 0)
	{
		this->MenuRowAction(a, 1, b);
		return true;
	}
	if ((ParseIndexed(id, "row", a, b) || ParseIndexed(id, "tg", a, b) || ParseIndexed(id, "bt", a, b) || ParseIndexed(id, "cl", a, b)
		 || ParseIndexed(id, "fn", a, b))
		&& b < 0)
	{
		this->MenuRowAction(a, 0, 0);
		return true;
	}
	return false;
}

// === Клик и захват ввода =======================================================================

void KZHUDService::OnLayoutMenuClick(uint32 packedHandle, const char *panelId)
{
	if (KZ::quickmenu::OnClick(this->player, packedHandle, panelId)) return;
	// Общее окно (layout/gsmenu.cpp) — своя сущность; сверка хэндла внутри.
	if (KZ::gsmenu::OnClick(this->player, packedHandle, panelId))
	{
		return;
	}
	// Карточка реплея в режиме мыши (layout/rpmenu.cpp) — своя сущность, сверка хэндла внутри.
	if (this->HandleReplayClick(packedHandle, panelId))
	{
		return;
	}
	if (!this->menuOpen && !this->editorOpen)
	{
		return;
	}
	CCSCustomHudLayout *layout = CCSCustomHudLayout::FromClickHandle(packedHandle);
	// Сверка с this->ownedMenuLayout — не чужая/устаревшая сущность (пересоздание сменило бы
	// хэндл, а клиент мог прислать клик уже в пути).
	if (!layout || (CBaseEntity *)layout != this->ownedMenuLayout.Get() || !panelId)
	{
		return;
	}
	if (this->editorOpen)
	{
		// Редактор первым (у него свой m_close/ed_done), попапы — общие.
		if (!this->HandleEditorClick(panelId))
		{
			this->HandleMenuPopupClick(panelId);
		}
		return;
	}
	if (this->trailMenuParent && this->menuPopup != MenuPopup::None)
	{
		this->HandleTrailPaletteClick(panelId);
		return;
	}
	if (!this->HandleMenuPopupClick(panelId))
	{
		this->HandleMenuWindowClick(panelId);
	}
}

// Вкладка и подраздел по ключу категории/подкатегории реестра: там, где лежит первый видимый
// пункт этого узла. Ключ не найден/NULL — первая вкладка, первый подраздел.
static_function void FindMenuTab(const char *categoryKey, i32 &tab, i32 &sub)
{
	tab = 0;
	sub = 0;
	if (!categoryKey)
	{
		return;
	}
	// Ключ главной вкладки (KZ_MENU_HUD_CATEGORY у !hud) — сразу её первый подраздел.
	for (i32 t = 0; t < (i32)(sizeof(s_menuLayout) / sizeof(s_menuLayout[0])); t++)
	{
		if (s_menuLayout[t].phraseKey && V_strcmp(s_menuLayout[t].phraseKey, categoryKey) == 0)
		{
			tab = t;
			return;
		}
	}
	const KZOptItem *first = NULL;
	WalkMenuNodes(KZ::menu::GetTree(),
				  [&](KZOptNode *node)
				  {
					  if (node->hiddenFromMenu || !node->phraseKey || V_strcmp(node->phraseKey, categoryKey) != 0)
					  {
						  return false;
					  }
					  WalkVisibleMenuItems(std::vector<KZOptNode *> {node},
										   [&](const KZOptNode *, const KZOptItem &it)
										   {
											   if (!first)
											   {
												   first = &it;
											   }
										   });
					  return first != NULL;
				  });
	if (!first)
	{
		return;
	}
	const std::vector<MenuTabRows> &tabs = GetMenuLayout();
	for (i32 t = 0; t < (i32)tabs.size(); t++)
	{
		for (i32 u = 0; u < (i32)tabs[t].subs.size(); u++)
		{
			for (const MenuRowBinding &row : tabs[t].subs[u].rows)
			{
				// Сравнение по phraseKey: дубль пункта (один преф в двух узлах) лежит в таблице один раз.
				if (row.item == first || (row.item->phraseKey && first->phraseKey && V_strcmp(row.item->phraseKey, first->phraseKey) == 0))
				{
					tab = t;
					sub = u;
					return;
				}
			}
		}
	}
}

void KZHUDService::OpenLayoutMenu(const char *categoryKey)
{
	KZ::quickmenu::Close(this->player);
	if (this->menuOpen)
	{
		this->CloseLayoutMenu();
		return;
	}
	// Одна сущность — один режим: открытое окно закрывает редактор (§4.5).
	if (this->editorOpen)
	{
		this->CloseHudEditor();
	}
	this->RecycleMenuLayoutIfFull();
	bool created = false;
	CCSCustomHudLayout *layout = this->EnsureMenuLayout(created);
	if (!layout)
	{
		// Отказ игроку — фразой, reason различает килл-свитч и прочую недоступность MHUD.
		KZ_LOG_WARN(LogChannel::General, "[cyb] hud_menu_open_denied reason=%s slot=%i\n",
					KZHUDService::IsHudLayoutKillSwitchOff() ? "hud_layout_disabled" : "mhud_unavailable", this->player->GetPlayerSlot().Get());
		this->player->languageService->PrintChat(true, false, "MHUD - Unavailable");
		return;
	}
	// Без per-player состояния SetInputCaptureEnabled тихо ничего не делает — игрок получил бы
	// нарисованное, но некликабельное окно. Отказ обязан быть виден.
	if (!layout->GetPlayerLayoutState(this->player->GetPlayerSlot()))
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb] hud_menu_open_denied reason=no_player_layout_state slot=%i\n", this->player->GetPlayerSlot().Get());
		this->player->languageService->PrintChat(true, false, "MHUD - Unavailable");
		return;
	}
	KZ::gsmenu::YieldScopedCapture(this->player);
	this->menuOpen = true;
	FindMenuTab(categoryKey, this->menuCategory, this->menuSub);
	this->menuPopup = MenuPopup::None;
	this->menuPopupTarget = NULL;
	this->menuConfirmTarget = NULL;
	// Переводит игрока в режим курсора — симметричное false обязано случиться на КАЖДОМ пути
	// закрытия (см. шапку файла).
	layout->SetInputCaptureEnabled(this->player->GetPlayerSlot(), true);
	if (IsMenuMimicActive(this->player))
	{
		this->player->languageService->PrintChat(true, false, "HUD - Menu Mimic Note");
	}
	this->RenderMenu();
}

void KZHUDService::CloseLayoutMenu(bool notifyEmbedded)
{
	// Редактор живёт на той же сущности и под тем же захватом — все пути закрытия окна (смерть,
	// смена карты, команда) обязаны гасить и его.
	if (this->editorOpen)
	{
		this->CloseHudEditor();
	}
	if (!this->menuOpen)
	{
		return;
	}
	this->LeaveTrailMenu();
	this->LeaveMenuSkins(notifyEmbedded);
	// onEdit закрытия обязан прийти и на этом пути (правка Vector-пункта осела бы только в БД).
	const KZOptItem *it = this->menuPopupTarget;
	if (this->menuPopup != MenuPopup::None && this->menuPopup != MenuPopup::Confirm && it && it->onEdit)
	{
		it->onEdit(this->player, it->tag, false);
	}
	this->menuOpen = false;
	this->menuPopup = MenuPopup::None;
	this->menuPopupTarget = NULL;
	this->menuConfirmTarget = NULL;
	// Сущность могла быть уже погашена ДО закрытия (DestroyOwnedMenuLayout/смена карты) — тогда
	// снимать нечего, это не отказ.
	if (CBaseEntity *ent = this->ownedMenuLayout.Get())
	{
		CCSCustomHudLayout *layout = (CCSCustomHudLayout *)ent;
		this->SetMenuBoolClass(layout, "opt_root", "hidden", this->menuApplied.optHidden, true);
		this->SetMenuBoolClass(layout, "color_popup", "hidden", this->menuApplied.colorPopupHidden, true);
		this->SetMenuBoolClass(layout, "list_popup", "hidden", this->menuApplied.listPopupHidden, true);
		this->SetMenuBoolClass(layout, "confirm_popup", "hidden", this->menuApplied.confirmPopupHidden, true);
		this->SetMenuBoolClass(layout, "pop_dim", "hidden", this->menuApplied.popDimHidden, true);
		// Самая важная строка файла: без неё игрок остаётся в режиме курсора навсегда — движок
		// возвращает управление только когда ВСЕ layout-сущности с capture его сняли.
		layout->SetInputCaptureEnabled(this->player->GetPlayerSlot(), false);
	}
}

// Инвариант (спека 2026-09-09-hud-share §6): НЕ БЫВАЕТ включённого захвата ввода, когда ни окно,
// ни редактор не открыты. Нарушение — error с машинно-читаемым reason и принудительное снятие.
void KZHUDService::CheckMenuCaptureInvariant()
{
	if (this->menuOpen || this->editorOpen)
	{
		return;
	}
	const f64 now = g_pKZUtils->GetServerGlobals()->curtime;
	// curtime отсчитывается от загрузки карты: переживший смену карты дедлайн окажется «в
	// будущем» — дедлайн дальше одного окна считаем просроченным.
	if (now < this->menuCaptureCheckTime && this->menuCaptureCheckTime - now <= KZ_MENU_CAPTURE_CHECK_INTERVAL)
	{
		return;
	}
	this->menuCaptureCheckTime = now + KZ_MENU_CAPTURE_CHECK_INTERVAL;
	CBaseEntity *ent = this->ownedMenuLayout.Get();
	if (!ent)
	{
		return;
	}
	CCSCustomHudLayout *layout = (CCSCustomHudLayout *)ent;
	const CPlayerSlot slot = this->player->GetPlayerSlot();
	if (!layout->IsInputCaptureEnabled(slot))
	{
		return;
	}
	KZ_LOG_ERROR(LogChannel::General, "[cyb] hud_menu_capture_leak reason=capture_without_open_menu slot=%i alive=%s spectating=%s\n", slot.Get(),
				 this->player->IsAlive() ? "true" : "false", this->player->specService->GetSpectatedPlayer() ? "true" : "false");
	layout->SetInputCaptureEnabled(slot, false);
}

// !hudmenu/!hm — с 26.09 открывает редактор худа (§4.5): настройки вида элементов уехали туда.
SCMD(kz_hudmenu, SCFL_HUD | SCFL_PREFERENCE)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	if (!player)
	{
		return true;
	}
	if (player->hudService->IsHudEditorOpen())
	{
		player->hudService->CloseHudEditor();
	}
	else
	{
		player->hudService->OpenHudEditor();
	}
	return true;
}

SCMD_LINK(kz_hm, kz_hudmenu);

// === Оформление самого меню: регистрация пунктов ==============================================
// Четыре ключа (menuFont/menuColor/menuSounds/menuPopupShift) остаются в реестре — их переносит
// обмен худом и белый список префов, — но у окна на cyber/options.xml своё оформление по дизайну,
// и ни один из них на него не действует. Показывать в окне пункты без эффекта хуже, чем не
// показывать, поэтому категория скрыта (hiddenFromMenu).
void KZMenuChromeMenu_Register()
{
	KZOptNode *cat = KZ::menu::AddCategory("HUD - Menu Cat MenuChrome");
	cat->hiddenFromMenu = true;
	KZ::menu::AddFont(cat, "HUD - Menu Label MenuFont", "menuFont", "stratum2-medium-tf");
	KZ::menu::AddColor(cat, "HUD - Menu Label MenuColor", "menuColor", Color(255, 255, 255, 255));
	KZ::menu::AddToggle(cat, "HUD - Menu Label MenuSounds", "menuSounds", true);
	KZ::menu::AddToggle(cat, "HUD - Menu Label MenuPopupShift", "menuPopupShift", true);
	KZ::menu::SetItemSubtext(cat, "HUD - Menu Label MenuPopupShift Sub");

	KZOptNode *trails = KZ::menu::AddCategory(KZ_MENU_TRAIL_TITLE);
	trails->hiddenFromMenu = true; // Доступ только через дочернюю страницу «Видимость».
	KZ::menu::AddColor(trails, "Options - Beam Trail Color", TRAIL_PREFERENCE_KEYS[0], Color(0, 0, 0, 0), 0);
	KZ::menu::SetItemSolidOnly(trails);
	KZ::menu::AddSize(trails, "Options - Beam Trail Width", TRAIL_PREFERENCE_KEYS[1], 100, 50, 200);
	KZ::menu::AddColor(trails, "Options - Lead Trail Ground Color", TRAIL_PREFERENCE_KEYS[2], Color(0, 0, 0, 0), 1);
	KZ::menu::SetItemSolidOnly(trails);
	KZ::menu::AddColor(trails, "Options - Lead Trail Air Color", TRAIL_PREFERENCE_KEYS[3], Color(0, 0, 0, 0), 2);
	KZ::menu::SetItemSolidOnly(trails);
	KZ::menu::AddSize(trails, "Options - Lead Trail Width", TRAIL_PREFERENCE_KEYS[4], 100, 50, 200);
}
