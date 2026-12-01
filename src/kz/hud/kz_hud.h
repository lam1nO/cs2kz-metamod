#pragma once
#include "kz/kz.h"
#include "kz/timer/kz_timer.h"
#include "kz/hud/layout/menu.h"
#include "kz/hud/native_hud_mask.h"
#include "kz/hud/hall_crosshair_geometry.h"
#include "entityhandle.h"
#include "sdk/entity/cparticlesystem.h"
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define KZ_HUD_TIMER_STOPPED_GRACE_TIME 3.0f
#define KZ_HUD_ON_GROUND_THRESHOLD      0.07f
class CCSCustomHudLayout;
class IEntityResourceManifest;
struct KZOptItem;
struct KZOptNode;

// Дефолтные цвета — общие для HTML- и panorama-путей худа (Task 5): ключи префов
// совпадают, поэтому настройки игрока переезжают между путями сами, без миграции.
// Определения (значения) — в kz_hud.cpp (задача 12 подняла их туда вместе с
// GetMHUDColorPref из удалённого particle-пути); значения не менялись ни на бит (иначе у
// игроков поехали бы цвета худа).
extern const Color MHUD_DEF_BASE_COLOR;
extern const Color MHUD_DEF_LEADPROGRESS_COLOR;
extern const Color MHUD_DEF_KEYS_COLOR;
extern const Color MHUD_DEF_SHOWPOS_COLOR;
extern const Color MHUD_DEF_PERF_COLOR;
extern const Color MHUD_DEF_JUMPBUG_COLOR;
extern const Color MHUD_DEF_CJ_COLOR;
extern const Color MHUD_DEF_JOF_COLOR;
extern const Color MHUD_DEF_TIMER_TP_COLOR;
extern const Color MHUD_DEF_TIMER_PRO_COLOR;
extern const Color MHUD_DEF_TIMER_PAUSED_COLOR;
extern const Color MHUD_DEF_TIMER_STOPPED_COLOR;
extern const Color MHUD_DEF_KEYS_OVERLAP_COLOR;
// Задача 5 (транш "клавиши"): дефолты те же, что в апстриме (значения не менялись).
extern const Color MHUD_DEF_KEYS_PRESSED_COLOR;
extern const Color MHUD_DEF_KEYS_OVERLAP_GLOW_COLOR;
extern const Color MHUD_DEF_DELTA_AHEAD_COLOR;
extern const Color MHUD_DEF_DELTA_BEHIND_COLOR;

// Время худа mm:ss.cc (сотые) — формат кибершоковского худа (kz_hud.cpp). Открыт наружу ради
// ячеек PB/WR panorama-худа (layout/mhud.cpp): без hudTimerDetail они показывают сотые.
void FormatTimeHud(f64 time, char *output, u32 length);

// Элементы panorama-худа (сущность custom_hud_layout, Task 4).
enum class LayoutElement
{
	Timer,
	Speed,
	Prespeed,
	Keys,
	Checkpoint,
	// «Прогресс» по маршруту `!lead` (kz/lead): панель mhud_progress на ОБЩЕЙ сущности худа —
	// подпись, процент и полоса (класс w-p--N на заливке), см. UpdateLeadProgressElement.
	// ДОБАВЛЯТЬ НОВЫЕ ТОЛЬКО ПЕРЕД Count: индексом адресуются оперативные массивы
	// (layoutElements/s_resettableNodes). Префы элементов хранятся по СТРОКОВЫМ ключам
	// (LayoutElementDef), не по индексу, — сохранённые настройки игроков от добавления
	// элемента не страдают.
	LeadProgress,
	// Поля редактора `!hud` (спека 2026-09-26-hud-editor-options, §3.1/§4.1): свои панели в
	// mhud.xml аддона GYMSTRIKE-KZ, пишутся в основную сущность худа (ownedLayout).
	PbWr,
	ShowPos,
	Course,
	RunType,
	// Бейджи прыжка (18.10): каждый — свой элемент со своим тумблером, цветом и местом. По
	// умолчанию прицеплены к престрейфу (полоса mhud_ind, см. MHUDLayoutPrefs::badgeAttach);
	// отцепленный бейдж — своя панель mhud_b_* со всеми полями элемента. Порядок — как
	// JUMP_IND_IDS (layout/mhud.cpp) и KZ_JUMP_BADGES: PERF, JB, CJ, JOF.
	BadgePerf,
	BadgeJb,
	BadgeCj,
	BadgeJof,
	Count
};

#define KZ_JUMP_BADGES 4
constexpr i32 KZ_BADGE_FIRST = (i32)LayoutElement::BadgePerf;

inline bool IsBadgeElement(i32 e)
{
	return e >= KZ_BADGE_FIRST && e < KZ_BADGE_FIRST + KZ_JUMP_BADGES;
}

// Ключ «рядом с престрейфом» бейджа (BadgePerf … BadgeJof по порядку).
extern const char *const BADGE_ATTACH_KEYS[KZ_JUMP_BADGES];
// Ключ цвета бейджа и прежний общий ключ (цвет перфа/джампбага престрейфа, CJ скорости), из
// которого цвет берётся, пока у игрока своего нет: до 18.10 бейдж красился им.
extern const char *const BADGE_COLOR_KEYS[KZ_JUMP_BADGES];
extern const char *const BADGE_LEGACY_COLOR_KEYS[KZ_JUMP_BADGES];
extern const Color *const BADGE_DEF_COLORS[KZ_JUMP_BADGES];

struct LayoutElementDef
{
	const char *panelId;    // id панели в mhud.vxml аддона
	// Панель, на которую идут X/Y/прозрачность и класс hidden. У таймера это строка
	// mhud_timer_row (таймер + дельта едут вместе), у остальных совпадает с panelId.
	// Шрифт/кегль/цвет/обводка/текст остаются на panelId.
	const char *posPanelId;
	const char *varName;    // имя dialog-переменной панели
	const char *enabledKey; // НАШ общий тумблер элемента (hudTimer и т.п.)
	const char *xKey;
	const char *yKey;
	const char *sizeKey;
	const char *fontKey;
	const char *outlineKey;
	const char *opacityKey;
	i32 xDefault;
	i32 yDefault;
	i32 sizeDefault;
	// Дефолт общего тумблера элемента. Поле, а не константа `true` в двух местах: элемент
	// у элементов свой дефолт (с 28.09 все включены), и один и тот же ответ обязаны давать
	// RefreshLayoutPrefs (layout/prefs.cpp) и пункт меню (hud/prefs/hud_prefs.cpp).
	bool enabledDefault;
	// Дефолтный шрифт элемента (слаг panorama_tables.cpp). Поэлементный: по дизайну showpos
	// моноширинный, курс и тип рана — Stratum2 Bold, остальные — LAYOUT_DEFAULT_FONT. Один
	// источник для RefreshLayoutPrefs, пункта меню, редактора и перезаписи оформления.
	const char *fontDefault;
};

extern const LayoutElementDef LAYOUT_ELEMENTS[(i32)LayoutElement::Count];

// Стиль одного текстового лейбла panorama-разметки для KZHUDService::ApplyLayoutLabel: элементы
// худа собирают его из префов игрока (UpdateLayoutElement), меню реплея (layout/rpmenu.cpp) —
// задаёт кодом (подсветка выбранной строки). x/y — проценты от центра, size — пиксели,
// fontClass — уже резолвленный css-класс (panorama::ResolveFontClass).
struct LayoutLabelStyle
{
	i32 x {};
	i32 y {};
	i32 size {};
	const char *fontClass {};
	const char *bgClass {}; // pal-bg-N (panorama::GetColorEntryBgClass) — подложка меню реплея; NULL — без фона
	i32 opacity {100};
	bool outline {};
	Color color {};
};

// Показания скорости — общий результат для ЛЮБОГО худа (Task 6/R3): HTML-путь и
// panorama-layout читают его из ОДНОГО метода (KZHUDService::GetSpeedInfo), а не считают
// каждый по-своему — иначе это лишняя расходящаяся ветка вдобавок к тем, которые уже
// обязаны совпадать (см. комментарий у GetDisplayVelocity).
struct SpeedInfo
{
	Vector velocity {};  // GetDisplayVelocity(src) — полная (2D берёт вызывающий сам)
	Vector prespeed {};  // takeoffVelocity; валиден, только если hasPrespeed
	bool hasPrespeed {}; // false — игрок давно на земле/на лестнице без прыжка (useTakeoff)
	bool perfing {};     // src->IsPerfing() && !possibleLadderHop && !takeoffFromLadder
	bool jumpbug {};     // fromDuckbug — красит преф в отдельный цвет
	bool crouchJump {};  // crouchJumping НА ВЗЛЁТЕ (см. hasPrespeed) — красит саму скорость
	// Ушёл с края, а не отпрыгнул (и не с лестницы) — апстримный walkedOff. Валиден только
	// вместе с hasPrespeed; читает его mhudPrespeedHideWalkOff (см. UpdatePrespeedElement).
	bool walkedOff {};
	// JOF — край площадки на отрыве, юниты (Jump::takeoffEdge); -1 — нет (с середины блока,
	// уход с края, лестница, реплей-бот без джампстатов).
	f32 jof {-1.0f};
	// Ключ взлёта для бейджей PERF/JB/CJ (UpdatePrespeedElement): perfing и jumpbug гаснут на
	// приземлении, а престрейф ещё висит KZ_HUD_ON_GROUND_THRESHOLD — флаги защёлкиваются на
	// взлёт, узнаваемый по takeoffTime, и обновляются только пока игрок в воздухе.
	f32 takeoffTime {};
	bool onGround {};
};

// Кэш префов layout-худа (реализация — Task 5, GetLayoutPrefs/RefreshLayoutPrefs);
// UpdateLayoutElement (Task 4) читает уже этот тип, объявление обязано быть раньше реализации.
struct MHUDLayoutPrefs
{
	struct Element
	{
		bool enabled {};
		i32 x {};
		i32 y {};
		i32 size {};
		const char *fontClass {};
		bool outline {};
		i32 opacity {};
	};

	Element elements[(i32)LayoutElement::Count] {};

	Color timerPro {};
	Color timerTp {};
	Color timerPaused {};
	Color timerStopped {};
	Color speed {};
	Color speedCj {};
	Color prespeed {};
	Color prespeedPerf {};
	Color prespeedJumpbug {};
	Color keys {};
	Color keysOverlap {};
	Color keysPressed {};
	Color keysOverlapGlow {};
	Color checkpoint {};
	// Цвета полей редактора !hud (свой преф у каждого, правится ep_color). У типа рана цвета нет:
	// бейдж красят классы rt-* (mhud.css), pal-fg их не перебьёт.
	Color pbwrColor {};
	Color showPosColor {};
	Color courseColor {};
	Color leadProgressColor {};
	// Бейджи прыжка (BadgePerf … BadgeJof): свой цвет и «рядом с престрейфом».
	Color badgeColor[KZ_JUMP_BADGES] {};
	bool badgeAttach[KZ_JUMP_BADGES] {};

	bool timerDetailed {};
	// Элемент PB/WR (редактор `!hud`): четыре независимых ячейки (hudPbNub/hudPbPro/hudWrNub/
	// hudWrPro). Все четыре выключены — элемент гаснет целиком, даже при включённом hudPbWr.
	bool pbNub {};
	bool pbPro {};
	bool wrNub {};
	bool wrPro {};
	// Дельта в строке таймера (hudTimerCompare): 0 выкл, 1 к PB, 2 к WR (путь `!lead wr`, не AWR).
	i32 timerCompare {};
	Color deltaAhead {};
	Color deltaBehind {};
	bool speedPrecise {};
	// Престрейф (порт с апстрима, origin/master:src/kz/hud/layout/preferences.cpp:46-48):
	// читаются в UpdatePrespeedElement — точность, скобки и скрытие при уходе с края.
	bool prespeedPrecise {};     // %.2f вместо %.0f
	bool prespeedBrackets {};    // «(784)» вместо «784»
	bool prespeedHideWalkOff {}; // не показывать, когда игрок ушёл с края, а не отпрыгнул
	bool keysOverlapEnabled {};
	// Клавиши (Task 5, транш "клавиши"): опции апстрима, ранее не заводившиеся — см. mhud.cpp.
	bool keysOverlapAxis {}; // красить только пару клавиш конфликтующей оси, не весь контейнер
	bool keysLetters {};     // буквы WASD вместо стрелок
	bool keysSquare {};      // квадратные кнопки вместо широких
	bool keysBorder {};      // рамка кнопки
	bool keysGlow {};        // свечение нажатой кнопки
	bool keysFill {};        // заливка нажатой кнопки
	i32 keysIdle {};         // 0 show, 1 hide, 2 underscore (см. MHUDKeysIdle апстрима)
	// Интервал между клавишами, px (mhudKeysGapPx, -30..24; отрицательный — плотнее, с наложением
	// ячеек). «Авто» с худа v2 нет — старое значение переводится в px при чтении (layout/prefs.cpp).
	i32 keysGap {0};

	// Показывать худ так, как его видит наблюдаемый игрок (порт с апстрима, mhudMimicSpec).
	// Читается ТОЛЬКО из своего набора — никогда из набора того, кого мимикрируем, иначе
	// мимикрия стала бы транзитивной. Разбор — GetLayoutPrefs (layout/prefs.cpp).
	bool mimicSpec {};

	// false — RefreshLayoutPrefs по этому игроку ещё не прошёл (префы из БД не загружены,
	// либо это бот): вся структура нулевая, т.е. элементы выключены и цвета чёрные. Своему
	// худу это безразлично (до загрузки он и не рисуется), но mimicSpec обязан такой набор
	// отвергать — иначе спектейт свежеподключившегося гасил бы худ наблюдателю целиком.
	// У апстрима флага нет: там префы ленивые (prefsDirty), GetOwnPrefs() досчитывает их
	// на первом чтении; у нас кэш наполняется событием OnPlayerPreferencesLoaded.
	bool loaded {};

	// Меню реплея спектатора (layout/rpmenu.cpp). Читаются ТОЛЬКО из своего набора
	// (GetOwnLayoutPrefs): мимикрировать чужое меню смысла нет. Оба поля — не числа, а выбор из
	// списка: страница применяет их классами, а произвольное значение сервер в CSS поставить не
	// может. Прежние поля (x/y/size/step/font/outline/background) удалены вместе со своими
	// префами 17.09.2026 — после переезда меню на свою страницу они ни на что не влияли
	// (см. layout.h).
	// Дефолты здесь ЛИТЕРАЛАМИ, а не RPMENU_DEF_*: layout.h включает этот файл, а не наоборот.
	// Значения обязаны совпадать с RPMENU_DEF_SCALE/RPMENU_DEF_ANCHOR (layout.h).
	struct ReplayMenu
	{
		i32 scale {75}; // проценты, ступени RPMENU_SCALE_STEPS
		i32 posX {-36};  // проценты от центра экрана, как у элементов худа
		i32 posY {0};
	};

	ReplayMenu replayMenu {};
};

class KZHUDService : public KZBaseService
{
	using KZBaseService::KZBaseService;

private:
	bool jumpedThisTick {};
	bool fromDuckbug {};
	bool crouchJumping {};
	bool showPanel {};
	uint32 nativeHudMask {};
	CHandle<CBasePlayerPawn> nativeHudPawn {};
	KZ::nativehud::AppliedMask nativeHudApplied {};
	struct HallCrosshair
	{
		KZ::hallcrosshair::Settings settings, pendingSettings;
		KZ::hallcrosshair::Drawing visible;
		CHandle<CBaseEntity> layout;
		std::array<i32, 24> cookies {};
		u32 received {};
		u32 failed {};
		double nextQuery {};
		double nextFrame {};
		double nextLayoutCheck {};
		double lastShot {};
		i32 shots {};
		bool querying {};
		bool ready {};
	};
	HallCrosshair hallCrosshair;
	void DestroyHallCrosshair();
	void ResetHallCrosshair();
	// Подавка viewpunch, ПОСЛЕДНЕЕ отправленное этому клиенту состояние. Кэш нужен, чтобы
	// персональные значения конваров уходили только на смене (не каждый тик) и чтобы
	// выключение kz_suppress_viewpunch на живом сервере вернуло клиенту ванильные значения.
	bool viewpunchSuppressed {};
	// На прошлом тике в канал нижней панели уходил её текст (нужен одноразовый клир,
	// когда слать стало нечего — см. ClearBottomPanel).
	bool bottomPanelActive {};
	// В какой канал ушла последняя отправка низа (kz_hud_bottom_channel): false — centre,
	// true — alert. Гасить обязаны ИМЕННО его: alert общий (racing, античит), и слепой клир
	// стирал бы чужое сообщение этому же игроку. Смена cvar'а на живом сервере гасит прежний
	// канал одноразово (см. UpdateBottomPanel).
	bool bottomOnAlert {};
	// Последняя отправка низа ушла не в канал движка, а строкой показаний внутрь панели меню
	// (cs2menus 005, SetSlotStatus). Приёмник, как и канал, — часть состояния: при его смене
	// прежний обязан быть погашен одноразово, иначе строка остаётся висеть в двух местах.
	bool bottomOnMenuStatus {};
	f64 timerStoppedTime {};
	f64 currentTimeWhenTimerStopped {};

	// Числовой слепок содержимого нижней панели (строка CP/TP) — ключ кэша отправки: пока
	// слепок не меняется, текст не пересобирается (PrepareMessageWithLang/tfm аллоцируют —
	// не для тактового пути) и не шлётся (centre-канал — надёжный usermessage, слать 64/с
	// расточительно). Сравнение пополево (memcmp нельзя — паддинг).
	struct BottomPanelState
	{
		bool showCpTp {};
		i32 cp {}, cpCount {}, tp {};
		// AWR-реплей: вместо числа ТП в строке стоит метка «AWR» (телепорты вырезаны).
		bool awr {};
		// Худ спектатора под открытым Html-меню (DrawPanels → UpdateBottomPanel с menuOpen):
		// время/скорость/клавиши наблюдаемого вместо CP/TP. Значения — в гранулярности
		// отображения (целые юниты, сотые секунды), иначе слепок менялся бы чаще текста.
		// menuOpen — часть слепка: закрытие меню обязано перерисовать низ, даже если остальные
		// поля совпали.
		bool menuOpen {};
		// Приёмник: true — строка показаний ВНУТРИ панели меню (cs2menus 005), false — старый
		// plain-text-канал поверх/под меню. Меняет и вёрстку (в панели всё умещается в ОДНУ
		// строку — каждая лишняя отнимает пункт у меню), поэтому это поле слепка, а не флаг
		// сбоку: смена приёмника обязана пересобрать текст, а не только переадресовать его.
		bool menuStatus {};
		// Тумблеры элементов ПОЛУЧАТЕЛЯ (hudSpeed/hudTimer/hudKeys) действуют и здесь: игрок с
		// выключенными клавишами не должен видеть их под меню. Часть слепка — это настройки,
		// их смена обязана перерисовать низ.
		bool showSpeed {}, showKeys {};
		i32 speed {}, prespeed {};
		bool showPrespeed {};
		u8 keyMask {}; // биты KeyParticleFlags (KPF_*), порядок строки A W S D C J
		// Раскладка клавиш получателя (преф hudKeysTwoRows): ВКЛ — два ряда «C W J» / «A S D»,
		// как в HTML-худе; ВЫКЛ — одна строка A W S D C J. Часть слепка — это настройка
		// ПОЛУЧАТЕЛЯ, и её смена обязана перерисовать низ.
		bool keysTwoRows {};
		// Сколько пустых строк подставить НАД содержимым. Наша HTML-панель и нижняя панель
		// позиционируются движком независимо и о высотах друг друга не знают — при высокой
		// панели она просто накрывает низ. Отступ — единственный доступный способ их развести;
		// входит в слепок, иначе изменение высоты панели не перерисовало бы низ. Считается
		// ПОСЛЕ содержимого и уступает ему: канал показывает ограниченное число строк, и отступ
		// не имеет права вытеснить сам худ (см. BottomPadLines/kz_hud_bottom_max_lines).
		// Под открытым Html-меню всегда 0: см. ComputeBottomState.
		u8 padLines {};
		bool hasTimer {}, timerRunning {}, timerPaused {};
		i32 timeCs {}; // время в сотых (гранулярность FormatTimeHudCs)
		// Язык получателя — ЧАСТЬ слепка: kz_language меняет язык НА МЕСТЕ, без реконнекта
		// (reconnect — только при смене языкового аддона, и есть явная ветка отказа от него
		// при чекпоинтах/таймере) — без языка в слепке heartbeat бессрочно гнал бы
		// сохранённый текст на старом языке.
		char lang[16] {};

		bool HasContent() const
		{
			// Под меню содержимое есть только если хоть один элемент включён (таймер — ещё и
			// показывается): иначе шлём клир, а не пустую строку.
			return showCpTp || (menuOpen && (showSpeed || hasTimer || showKeys));
		}

		bool operator==(const BottomPanelState &o) const
		{
			return showCpTp == o.showCpTp && cp == o.cp && cpCount == o.cpCount && tp == o.tp && awr == o.awr && menuOpen == o.menuOpen
				   && menuStatus == o.menuStatus && showSpeed == o.showSpeed && showKeys == o.showKeys && speed == o.speed && prespeed == o.prespeed
				   && showPrespeed == o.showPrespeed && keyMask == o.keyMask && keysTwoRows == o.keysTwoRows && padLines == o.padLines
				   && hasTimer == o.hasTimer && timerRunning == o.timerRunning && timerPaused == o.timerPaused && timeCs == o.timeCs
				   && V_strcmp(lang, o.lang) == 0;
		}
	};

	// Кэш отправки нижней панели (this = получатель): последний отправленный слепок/текст и
	// время отправки для heartbeat'а (канал сам гаснет за несколько секунд — редкая
	// переотправка того же текста держит его живым без пересборки).
	BottomPanelState lastBottomState {};
	bool bottomStateValid {};
	char lastBottomText[256] {};
	f64 lastBottomSendTime {};

	// Последний текст HTML-панели, РЕАЛЬНО ушедший этому получателю из DrawPanels, и время
	// отправки. Пишется только под kz_hud_panel_trace (деф. выкл) — на тактовом пути это
	// копия строки на каждого получателя, платить за неё постоянно незачем. Нужен потому, что
	// `kz_hud panel` пересобирает панель В МОМЕНТ КОМАНДЫ: без сохранённого отправленного
	// текста нельзя отличить «собрали чисто, клиент не нарисовал» от «на проводе было другое».
	std::string lastPanelSent {};
	f64 lastPanelSentTime {};

	// Источник ДАННЫХ для MHUD (скорость/клавиши/таймер/CP-TP); nullptr → сам игрок.
	// ПОСЛЕ cyb.36 particle-путь идёт ТОЛЬКО живому владельцу (player == target в
	// DrawPanels), спектатор — всегда HTML, так что фактически mhudSource всегда nullptr:
	// механика «чужой источник данных» сохранена как generic-задел (развязка data/settings),
	// вызывающей стороной не используется. НЕ включать её обратно для спектатора —
	// particle-оверлей позиционируется по взгляду владельца и у спектатора уезжает за
	// экран (регрессия cyb.34, см. комментарий в DrawPanels).
	// ВАЖНО: это ТОЛЬКО источник данных. Источник НАСТРОЕК (тумблеры/цвета/раскладка) —
	// всегда this->player, см. MHUDSettingsSource().
	KZPlayer *mhudSource {};

	// Игрок, чьи ДАННЫЕ читает MHUD (mhudSource, если задан; после cyb.36 — всегда сам игрок).
	KZPlayer *MHUDDataSource()
	{
		return mhudSource ? mhudSource : this->player;
	}

	// Игрок, чьи НАСТРОЙКИ (тумблеры/цвета/раскладка) читает MHUD — ВСЕГДА сам игрок.
	// Та же развязка data/settings живёт в HTML-пути (BuildVersionCHud):
	// там спектатор реально рисует чужие данные своей раскладкой.
	// ВАЖНО: это источник СЫРЫХ префов (GetPreference*), и мимикрия под наблюдаемого
	// (mhudMimicSpec) его НЕ подменяет — она живёт в GetLayoutPrefs(), т.е. на уровне уже
	// собранного набора. Подмена здесь сломала бы RefreshLayoutPrefs (он наполняет СВОЙ кэш
	// и читает mimicSpec из своего же набора).
	KZPlayer *MHUDSettingsSource()
	{
		return this->player;
	}

	// === Particle-MHUD: фолбэк при cl_draw_only_deathnotices 1 (hud/particles/particles.cpp) ===
	// Клиентский cvar прячет весь худ игры вместе с нашей panorama-сущностью, а частицы рисует
	// мир — их он не трогает. Частицы только живому владельцу: оверлей встаёт по взгляду
	// владельца и у спектатора уезжает за экран (регрессия cyb.34).
	CHandle<CParticleSystem> mhudSpeedParticles[2] {};
	CHandle<CParticleSystem> mhudPrespeedParticles[2] {};
	CHandle<CParticleSystem> mhudTimerDigitParticles[4] {};
	CHandle<CParticleSystem> mhudTimerDelimParticles[3] {};
	CHandle<CParticleSystem> mhudKeysParticle {};
	// Дельта к PB/WR справа от таймера: знак, разряды (минуты, секунды, сотые, тысячная), разделители.
	CHandle<CParticleSystem> mhudDeltaSignParticles[1] {};
	CHandle<CParticleSystem> mhudDeltaDigitParticles[4] {};
	CHandle<CParticleSystem> mhudDeltaDelimParticles[2] {};
	// Обводка, с которой создана группа (скорость, престрейф, цифры таймера, разделители, клавиши,
	// знак/цифры/разделители дельты); -1 — группы нет. Эффект частицы задаётся только при спавне,
	// смена обводки — пересоздание.
	i32 mhudParticleVariant[8] {-1, -1, -1, -1, -1, -1, -1, -1};
	// Хоть одна частица создана — дешёвый гейт для CheckTransmit и DestroyAllParticles.
	bool particlesActive {};

	// Последний ответ клиента на опрос cl_draw_only_deathnotices. Пока ответа нет — false,
	// то есть panorama (клиент, который не отвечает, худа не лишается).
	bool drawOnlyDeathnotices {};
	// Опрос в полёте и когда ушёл: не плодить запросы клиенту, который молчит.
	bool deathnoticesQueryPending {};
	f64 deathnoticesQueryTime {};
	// Сколько опросов подряд ушло без ответа: после первого молчания переспрашиваем реже, иначе
	// у клиента, который не отвечает вовсе, копились бы ожидающие колбэки cvarquery.
	i32 deathnoticesQueryTimeouts {};
	bool deathnoticesAnswered {};

	void UpdateMHUDSpeedParticles();
	void UpdateMHUDTimerParticles();
	void UpdateMHUDDeltaParticles(f32 timerRightEdge, f32 timerY, f32 timerSize, bool outline, bool show);
	void UpdateMHUDKeysParticle();

public:
	virtual void Reset() override;
	static void Init();
	void RefreshNativeHud();
	void UpdateNativeHud();
	void UpdateHallCrosshair();
	void ClearNativeHud();
	static void ClearAllNativeHuds();
	// Раунд-старт (в т.ч. первый на новой карте): сброс кэша нижней панели всем игрокам.
	// Критично для смены карты: curtime отсчитывается от её загрузки, переживший смену
	// lastBottomSendTime оказывается «в будущем» и глушил бы heartbeat (Reset() на
	// выделенном сервере при смене карты НЕ зовётся — только на дисконнекте).
	static void OnRoundStart();

	// Returns true when the panorama-layout HUD assets are available.
	// Requires MultiAddonManager to be available, unless kz_force_mhud is set.
	// ЛОЖНО также при kz_hud_layout_enabled=false (диагностический килл-свитч, kz_hud.cpp) —
	// он гасит доступность безусловно, поверх остальных условий.
	static bool IsMHUDAvailable();

	// Только для machine-readable reason в отказе открыть меню (menu.cpp/OpenLayoutMenu) —
	// отличить «выключено килл-свитчем» от прочих причин недоступности MHUD.
	static bool IsHudLayoutKillSwitchOff();

	// Тип худа (персистентный int-pref "hudType"). Цикл в меню: Standard → Panorama → Off.
	// Off — не рисуется НИЧЕГО (ни HTML-панель, ни panorama-layout), см. DrawPanels.
	enum
	{
		HUD_TYPE_STANDARD = 0, // классическая HTML-панель по центру
		// 1 — было HUD_TYPE_MHUD (particle-оверлей апстрима): удалён в задаче 12, апстрим
		// вычистил particles/* из воркшоп-аддона, путь больше не работал и не мог заработать.
		// Значение не переиспользуем — GetHudType() читает сохранённую 1 как HUD_TYPE_PANORAMA
		// и перезаписывает её, чтобы не оставить игрока с недействительным типом (пустой экран).
		HUD_TYPE_OFF      = 2, // ничего не рисуется
		HUD_TYPE_PANORAMA = 3, // custom_hud_layout: разметка mhud.vxml из нашего аддона (KZ_MHUD_LAYOUT)
	};
	int GetHudType();
	void SetHudType(int type);

	// Draw the panel from a player to a specific target.
	static void DrawPanels(KZPlayer *player, KZPlayer *target);

	// Нижняя панель (обычный centre-канал HUD_PRINTCENTER, не HTML): строка CP/TP (гейт
	// hudCpTp), только при kz_hud_cptp_in_panel 0 — по умолчанию CP/TP рисуется последней
	// строкой САМОЙ HTML-панели (BuildVersionCHud), а этот тракт остаётся за плайн-худом
	// спектатора под меню (menuOpen) и за откатом по cvar'у.
	// this — получатель (его настройки/язык), dataSource — наблюдаемый (его данные).
	// Слепок состояния считается каждый тик (дёшево, без аллокаций); текст пересобирается
	// и шлётся только на изменении слепка либо heartbeat'ом раз в KZ_HUD_BOTTOM_HEARTBEAT
	// (см. BottomPanelState выше). menuOpen — спектатор с открытым Html-меню: вместо CP/TP
	// шлём plain-text худ наблюдаемого («время | скорость» + клавиши) тем же каналом и дедупом.
	// МЁРТВЫЙ ТРАКТ с 09.09: единственный вызывающий с menuOpen=true (cs2menus-!rpmenu) удалён,
	// DrawPanels под Html-меню теперь просто гасит низ; параметр и ветка ComputeBottomState
	// оставлены до отдельной уборки, новых вызывающих не заводить.
	// linesAbove — высота НАШЕЙ HTML-панели В СТРОКАХ: движок позиционирует оверлеи
	// независимо, поэтому высокая панель накрывает низ, и из linesAbove считается отступ,
	// разводящий их (см. BottomPadLines). Под открытым Html-меню (menuOpen) отступа нет
	// вовсе — там он только мельчил кегль, — и значение не используется.
	void UpdateBottomPanel(KZPlayer *dataSource, bool menuOpen = false, int linesAbove = 0);

	// Одноразово стереть нижнюю панель (пустой токен в тот канал, куда писали, — bottomOnAlert):
	// сам по себе канал гасит последний текст лишь через несколько секунд, а остаток CP/TP
	// после смены типа худа/смерти без спектейта/открытия меню выглядит как зависший худ.
	void ClearBottomPanel();

	void ResetShowPanel();
	void TogglePanel();
	void ToggleCompactPanel();

	void OnPhysicsSimulate()
	{
		jumpedThisTick = false;
	}

	// Подавка тряски камеры (viewpunch) — та же точка жизненного цикла, где она жила до
	// удаления particle-худа (см. c4b5e5f^). Реализация — kz_hud.cpp.
	void OnProcessMovement();

	void OnProcessMovementPost();

	void OnJump(bool modern = false)
	{
		jumpedThisTick = modern ? this->player->IsButtonPressed(IN_JUMP) : true;
	}

	void OnStopTouchGround()
	{
		if (jumpedThisTick)
		{
			fromDuckbug = player->duckBugged;
			crouchJumping = player->GetPlayerPawn()->m_fFlags() & FL_DUCKING || player->GetMoveServices()->m_bDucking();
		}
		else
		{
			fromDuckbug = false;
			crouchJumping = false;
		}
	}

	bool IsShowingPanel()
	{
		return this->showPanel;
	}

	bool IsCompactPanel();

	void OnTimerStopped(f64 currentTimeWhenTimerStopped);

	bool ShouldShowTimerAfterStop()
	{
		return g_pKZUtils->GetServerGlobals()->curtime > KZ_HUD_TIMER_STOPPED_GRACE_TIME
			   && g_pKZUtils->GetServerGlobals()->curtime - timerStoppedTime < KZ_HUD_TIMER_STOPPED_GRACE_TIME;
	}

	// Per-element enable flags (also consulted for panel suppression).
	bool IsMHUDSpeedEnabled();
	bool IsMHUDTimerEnabled();
	bool IsMHUDKeysEnabled();
	bool IsMHUDCpTpEnabled();
	bool IsMHUDKeysOverlapEnabled();
	// Только для стандартного HTML-худа:
	// раскладка клавиш в 2 ряда (иначе одна строка A W S D C J) и показ строки PB/WR.
	bool IsMHUDKeysTwoRowsEnabled();
	bool IsMHUDPbWrEnabled();

	// `kz_hud panel` / `!hud panel` — что уходит сейчас в центральную HTML-панель этому
	// получателю: шапка (цель, cvar'ы панели, ВСЕ тумблеры состава) и ДВА дампа — SENT
	// (реально отправленное, под kz_hud_panel_trace) и BUILT (пересобранное сейчас). В каждом
	// перечень строк: номер, ПЕРВЫЙ и МАКСИМАЛЬНЫЙ font-класс, байты, видимая длина, баланс
	// тегов. Оба класса печатаются намеренно: разбор 10.08 показал, что случаи различает
	// именно первый, а печать одного максимума этот механизм скрывала.
	// Источник данных — как в DrawPanels: наблюдаемый при спектейте. Ёмкость панели клиент
	// задаёт в пикселях, серверу она недоступна, и хвост за рамкой движок молча не рисует —
	// сравнение с экраном отличает обрезку от непостроенной строки. В консоль, без перевода.
	void PrintPanelDiagnostics();

	// Константы геометрии клавиш-элемента (public: нужны из LayoutKeysState ниже).
	// Клавиши: W A S D J C.
	static constexpr i32 MHUD_KEY_COUNT = 6;

	// Единственный источник скорости для ЛЮБЫХ показаний худа: velocity + baseVelocity,
	// а у реплей-бота на паузе — скорость кадра записи (у замороженного бота velocity
	// принудительно обнулена, чтобы физика его не унесла, — см. replays/playback.cpp).
	// Веток показа скорости несколько (BuildVersionCHud, ComputeBottomState, panorama-layout
	// в layout/mhud.cpp), и считать её каждая обязана одинаково — иначе «0 на паузе» чинится
	// в одном стиле худа и остаётся в других.
	static Vector GetDisplayVelocity(KZPlayer *src);

	// === Layout-худ (custom_hud_layout, Task 4) ======================================

	// Сущность создаётся ПЕРСОНАЛЬНО на игрока (не общая на сервер): каждый слот держит свои
	// dialog-переменные и классы панелей, а транзит чужим гасится KZ::quiet (OwnsLayoutEntity).
	// created=true — только что заспавнена (вызывающий обязан форсировать полный релейаут,
	// см. force в UpdateLayoutElement, иначе первый кадр уедет с дефолтными классами схемы).
	CCSCustomHudLayout *EnsureOwnedLayout(bool &created);
	// Гасит сущность и обнуляет кэши классов элементов: кэш живёт ТОЛЬКО вместе с сущностью,
	// иначе следующий владелец слота (реконнект/новый игрок) унаследует чужие классы и
	// UpdateLayoutElement решит, что менять нечего.
	void DestroyOwnedLayout();
	// Выгрузка плагина (g_KZPlugin.unloading, cs2kz.cpp) — снести layout-сущности всех слотов.
	static void LayoutCleanup();

	void SetLayoutClass(CCSCustomHudLayout *layout, const char *panelId, const char *&cache, const char *className);
	void SetLayoutValueClass(CCSCustomHudLayout *layout, const char *panelId, i32 &cache, i32 value, const char *prefix, bool percent);
	// Дочерние панели элементов (ячейки PB/WR, вторая строка showpos, дельта таймера): их
	// классы/переменные не проходят через UpdateLayoutElement, и диф-кэш у них свой
	// (LayoutExtraState). cache у bool-класса: -1 — ещё не выставляли на ЭТОЙ сущности.
	void SetLayoutVar(CCSCustomHudLayout *layout, const char *panelId, const char *varName, std::string &cache, const char *value);
	void SetLayoutBoolClass(CCSCustomHudLayout *layout, const char *panelId, const char *className, i32 &cache, bool want);
	void UpdateLayoutElement(CCSCustomHudLayout *layout, LayoutElement element, bool show, const char *text, const Color &color, bool force);

	// CheckTransmit support (см. KZ::quiet::OnCheckTransmit) — свою сущность транслируем.
	bool OwnsLayoutEntity(CEntityHandle handle);

	// Кэш префов layout-худа: реализация — Task 5.
	// GetLayoutPrefs — ЭФФЕКТИВНЫЙ набор: свой, а при mhudMimicSpec — набор наблюдаемого
	// игрока (порт апстримной пары GetPrefs/GetOwnPrefs, origin/master:src/kz/hud/layout/
	// preferences.cpp:66-89). Всё, что РИСУЕТ худ, обязано звать GetLayoutPrefs.
	const MHUDLayoutPrefs &GetLayoutPrefs();
	// Свой набор без мимикрии: наполняется RefreshLayoutPrefs, читает его сама мимикрия
	// (у наблюдаемого) и всё, что остаётся выбором самого игрока даже во время мимикрии.
	const MHUDLayoutPrefs &GetOwnLayoutPrefs();
	void RefreshLayoutPrefs();
	bool IsLayoutElementEnabled(LayoutElement element);
	// Эффективное значение поэлементной обводки С УЧЁТОМ миграции с общего hudOutline
	// (реализация и разбор миграции — layout/prefs.cpp). Публичный, потому что тот же ответ
	// обязан показывать пункт меню (hud/prefs/hud_prefs.cpp): голое чтение mhud*Outline с
	// дефолтом true показывало игроку "Вкл" при фактически выключенной обводке.
	bool GetElementOutlinePref(LayoutElement element);

	// === Одноразовая перезапись настроек худа новыми дефолтами ========================
	// Ревизия набора дефолтов худа, применённая к префам игрока (преф HUD_DEFAULTS_REV_KEY).
	// Поднимать ТОЛЬКО когда снова решено перезаписать оформление худа всему флоту: каждый
	// подъём = один заход каждого игрока с потерей его персональных настроек худа.
	// Ревизии 2 (худ v2, 14.10) и 3 (дефолты владельца, 15.10) ВЫБОРОЧНЫЕ: меняют только то,
	// что игрок не трогал (см. defaults.cpp).
	static constexpr i32 HUD_DEFAULTS_REV = 5;
	static constexpr const char *HUD_DEFAULTS_REV_KEY = "hudDefaultsRev";
	// Выборочная ревизия 2 (худ v2) для игроков с ревизией 1 — layout/defaults.cpp.
	void ApplyHudDefaultsRev2(i32 &written);
	// Выборочная ревизия 3 для игроков с ревизией 2 (и сразу после ревизии 2) — layout/defaults.cpp.
	void ApplyHudDefaultsRev3(i32 &written);
	// Ревизия 4 (15.10): меню реплея 75 % ВСЕМ, прогресс к PB/WR тем, кто его не двигал — layout/defaults.cpp.
	void ApplyHudDefaultsRev4(i32 &written);
	// Ревизия 5 (18.10): свой цвет бейджей PERF/JB/CJ — из прежнего общего (перф/джампбаг престрейфа, CJ скорости).
	void ApplyHudDefaultsRev5(i32 &written);
	// Перезаписывает ключи ВИДА худа новыми дефолтами, если применённая ревизия старше
	// HUD_DEFAULTS_REV, и поднимает маркер (реализация и полный список ключей —
	// hud/layout/defaults.cpp). В набор НЕ входят mhudMimicSpec (поведение спектейта),
	// compactPanel/showPanel и hudKeysTwoRows — их выбор игрока не затираем.
	// Зовётся из OnPlayerPreferencesLoaded ДО RefreshLayoutPrefs; флаш в БД происходит
	// в setup_client.cpp сразу после открытия гейта записи (isSetUp).
	void ApplyHudDefaults();

	// Точка сборки panorama-худа (Task 6): true — сущность есть и худ обновлён (даже если
	// весь спрятан — это тоже валидное обновление); false — сущность создать не удалось,
	// вызывающий обязан уйти на HTML-путь. source — источник ДАННЫХ (наблюдаемый при
	// спектейте), настройки/язык/сама сущность — за this->player (см. MHUDSettingsSource).
	bool UpdateHudLayout(KZPlayer *source);

	// === Меню настроек panorama-худа (Task 11/2 реестра) ===================
	// Живёт на СВОЕЙ сущности custom_hud_layout (menu.vxml_c), отдельной от this->ownedLayout
	// (mhud.vxml_c): худ остаётся видимым и обновляется, пока меню открыто поверх него, а общий
	// кэш классов/переменных развёл бы состояния разных разметок по одним и тем же панелям.
	// Наши !zones/!rpmenu/!prac и т.п. остаются на cs2menus (!options переехал в panorama) —
	// это меню их не трогает
	// и не проверяет g_pMenus вовсе (отдельная система захвата, см. SetInputCaptureEnabled ниже).

	// Регистрирует состав меню (категории/пункты) в общем реестре (kz/option/menu/model.h) —
	// зовётся один раз из Init(), см. kz_hud.cpp. Реализация — hud/prefs/hud_prefs.cpp.
	static void InitMenuPrefs();

	// categoryKey=NULL — корень дерева (menuCategory=-1, список категорий без предвыбранной
	// панели пунктов, RenderMenuItems/GetMenuItem уже умеют этот индекс, см. layout/menu.cpp).
	// categoryKey задан — открыть СРАЗУ эту категорию (поиск по KZOptNode::phraseKey, не по
	// числовому индексу: он едет при первой же смене порядка Register(), см. cs2kz.cpp Task 15);
	// категория не найдена (ещё не зарегистрирована/опечатка) — тот же root, не тишина и не крэш.
	void OpenLayoutMenu(const char *categoryKey = NULL);

	// Прячет корневую панель и снимает курсорный захват. Дополнительно зовётся (НЕ только по
	// клику "Закрыть") из точек, где персистентный худ-стейт уже гасится по тем же причинам:
	// Reset() (дисконнект/новый игрок в слоте), OnRoundStart (смена карты — саму сущность
	// меню сносит движок при загрузке новой карты, но menuOpen-флаг на KZPlayer её переживает
	// и обязан сброситься сам), kz_player.cpp (мёртв и никого не наблюдает — тот же кадр, что
	// гасит ownedLayout) и LayoutCleanup (выгрузка плагина). Без этого игрок с открытым меню
	// застревает в режиме курсора НАВСЕГДА в любой из этих ситуаций. Уход в спектейт другого
	// игрока меню больше НЕ закрывает (спека 2026-09-09-hud-share §6) — там оно работает, а
	// страховкой от залипшего захвата служит CheckMenuCaptureInvariant().
	void CloseLayoutMenu(bool notifyEmbedded = true);

	bool IsLayoutMenuOpen() const
	{
		return this->menuOpen;
	}

	// Вкладка «Скины» окна !options (layout/menu_skins.cpp): сетку рисует cyber-menu (вкладка cyber-skins, как на
	// 35hp/dm), форк встраивает её в своё окно. Открыть окно сразу на «Скинах» / переключить открытое (!ws).
	void OpenLayoutMenuSkins();
	// cyb_ui_embed: операции встроенной страницы (формат cyb_ui_batch) — только при открытой вкладке «Скины».
	void ApplyMenuEmbedOps(const char *ops);
	// Вкладка доступна: на сервере cyber-menu со встраиванием (команда cyb_menu_embed).
	static bool IsMenuSkinsAvailable();

	// === Редактор `!hud` (спека 2026-09-26-hud-editor-options §4.5, layout/editor.cpp) ======
	// Редактор занимает ownedMenuLayout. При включённом аддоне MOVEMENT у редактора отдельная
	// разметка, иначе используется edit_root общего cyber/options.xml. Редактор и окно
	// настроек закрывают друг друга и при смене разметки пересоздают сущность. Захват ввода — тот же, пути снятия те же (CloseLayoutMenu/
	// DestroyOwnedMenuLayout гасят и редактор), инвариант CheckMenuCaptureInvariant считает
	// захват законным при menuOpen || editorOpen.
	void OpenHudEditor();
	void CloseHudEditor();

	bool IsHudEditorOpen() const
	{
		return this->editorOpen;
	}

	// Открыто окно !options ИЛИ редактор !hud — любое из двух держит курсорный захват.
	bool IsLayoutUiOpen() const
	{
		return this->menuOpen || this->editorOpen;
	}

	// Такт редактора из DrawPanels: живой плейсхолдер таймера и реальные showpos реплики.
	// Настоящий худ на время редактора снесён (DrawPanels), после закрытия пересоздаётся с force.
	void TickHudEditor();

	// Колбэк клика по кнопке меню — зовётся из Hook_ClientSvcUserMessage (utils/hooks.cpp,
	// свой тип сообщения KZ_UM_CUSTOM_HUD_CLICKED/CKZUsrMsg_CustomHudClicked, НЕ SDK-шный
	// CS_UM_CustomHudClicked — см. комментарий в hooks.cpp/protobuf/kz_customhud.proto)
	// уже с резолвленным по СЛОТУ хука hudService, поэтому здесь
	// достаточно сверить handle с СОБСТВЕННЫМ ownedMenuLayout: клик одного игрока физически
	// не может попасть на чужую сущность меню, даже если бы клиент прислал чужой handle.
	// packedHandle — CEntityHandle сущности МЕНЮ (CCSCustomHudLayout::FromClickHandle);
	// устаревший (сущность уже пересоздана) или чужой handle просто не совпадёт и будет
	// проигнорирован (см. layout/menu.cpp).
	void OnLayoutMenuClick(uint32 packedHandle, const char *panelId);

	// Снимает захват ввода ЯВНО (не полагаясь на удаление сущности), гасит саму сущность меню
	// и обнуляет её диф-кэш (та же ловушка, что у DestroyOwnedLayout — следующий владелец
	// слота иначе унаследует чужие классы/захват). Зовётся из Reset() (дисконнект) и
	// LayoutCleanup() (выгрузка плагина); CloseLayoutMenu() саму сущность НЕ уничтожает
	// (симметрично апстримному DropCapture — только capture/root), чтобы обычное закрытие
	// меню в течение карты не платило пересозданием сущности на следующее открытие.
	void DestroyOwnedMenuLayout();

	// Инвариант (спека 2026-09-09-hud-share §6): не бывает включённого захвата ввода при
	// закрытом меню. Зовётся каждый тик из KZPlayer::OnPhysicsSimulatePost (дросселируется
	// внутри, KZ_MENU_CAPTURE_CHECK_INTERVAL). Нарушение — warn с reason + принудительное
	// снятие захвата: класс отказа «игрок остался с курсором и не может играть до перезахода»
	// иначе не контролируется ничем. Реализация — layout/menu.cpp.
	void CheckMenuCaptureInvariant();

	// === Меню управления реплеем спектатора на panorama (layout/rpmenu.cpp) ===========
	// ОДНА персональная сущность custom_hud_layout с нашей страницей плеера (KZ_RPMENU_LAYOUT):
	// всю карточку — шапку, время, шкалу перемотки, шесть пунктов и подсказку — рисует сама
	// страница, сервер только подставляет тексты слотов (SetDialogVariableString) и переключает
	// классы (SetHasClass). Пункты и их семантика — KZ::replaysystem::menu (replays/menu.h:
	// ReplayMenuLine/ApplyReplayMenuInput), здесь только ввод и запись страницы. Ввод — W/S по
	// строкам, E выбор, A/D регулировка — читается с наблюдательской пешки без курсорного
	// захвата, поэтому мышиный режим спеки (наведение, клики, перетаскивание шкалы) не работает.
	// Меню ВСЕГДА открыто, пока игрок наблюдает реплей-бота с идущим плейбеком (решение
	// пользователя 09.09): открывает и закрывает его сам тик UpdateReplayMenu, команды
	// открытия/закрытия нет, старое cs2menus-!rpmenu удалено.
	// Почему меню недоступно: NULL — доступно; иначе машинный reason для лога
	// (unloading | no_addon | no_replay | not_spectating_bot).
	const char *ReplayMenuUnavailableReason();
	// Закрывает и сносит сущность; безопасно без сущности и без открытого меню. reason — в лог.
	void CloseReplayMenu(const char *reason);

	bool IsReplayMenuOpen() const
	{
		return this->replayMenuOpen;
	}

	// !rpmenu — тумблер «спрятать/показать» меню реплея (по умолчанию показано). Флаг сессии:
	// переживает смену бота и конец реплея, сбрасывается в Reset() (новый игрок в слоте).
	// Спрятанное меню закрывается тиком UpdateReplayMenu (reason=hidden) и не читает ввод.
	bool IsReplayMenuHidden() const
	{
		return this->replayMenuHidden;
	}

	// Возвращает новое состояние: true — меню теперь спрятано.
	bool ToggleReplayMenuHidden()
	{
		this->replayMenuHidden = !this->replayMenuHidden;
		return this->replayMenuHidden;
	}

	// Тик меню: зовётся из DrawPanels для ПОЛУЧАТЕЛЯ (this) с источником данных source
	// (наблюдаемый или сам игрок). Открывает меню, как только source — реплей-бот с идущим
	// плейбеком и есть аддон; закрывает, как только это перестало быть так; иначе читает ввод
	// и перерисовывает строки.
	void UpdateReplayMenu(KZPlayer *source);
	// Снести сущность меню реплея и сбросить её диф-кэш (та же ловушка, что у
	// DestroyOwnedLayout: кэш живёт только вместе с сущностью). Зовётся из Reset(),
	// LayoutCleanup() и CloseReplayMenu().
	void DestroyOwnedReplayLayout();
	// Клик по карточке реплея в режиме мыши : шкала sk0..sk100, строки row_*,
	// стрелки btn_*, rp_kbd — назад к клавишам. true — клик этой карточки.
	bool HandleReplayClick(uint32 packedHandle, const char *panelId);
	void YieldReplayMouse();

private:
	// Режим мыши карточки: захват курсора на ownedReplayLayout + класс mouse. Снимается явно на
	// закрытии (DestroyOwnedReplayLayout) — так же, как захват окна !options.
	void SetReplayMouse(bool on);
	void RefreshReplayTips();
	// Единственная точка расчёта SpeedInfo (Task 6/R3, см. комментарий у struct SpeedInfo):
	// HTML-путь (BuildVersionCHud) и panorama-layout (layout/mhud.cpp)
	// обязаны звать ИМЕННО его, копировать расчёт во вторую ветку запрещено. Данные — из
	// MHUDDataSource() (this->player, если mhudSource не задан) — та же развязка data/settings,
	// что у остального худа.
	SpeedInfo GetSpeedInfo();
	std::string GetCheckpointText(const char *language = KZ_DEFAULT_LANGUAGE);
	std::string GetTimerText(const char *language = KZ_DEFAULT_LANGUAGE);

	// Числовое ядро состояния таймера (данные — this->player): время/флаги БЕЗ строк и
	// аллокаций — источник для строки таймера кибершоковского худа (GetTimerParts).
	// outIdleZero — обычный игрок в простое: нулевой таймер, суффиксы стопа/паузы не
	// показываются. false — только реплей-бот, которому показывать нечего.
	bool GetTimerNumbers(f64 &outTime, bool &outRunning, bool &outPaused, bool &outIdleZero);

	// Разбор состояния таймера для кибершоковского худа: время в формате до сотых.
	// outRunning — идёт ли активный забег (пауза = идёт → true); по нему BuildVersionCHud
	// красит время (зелёное) или обнуляет в белый 00:00.00 (стоп/idle). Данные —
	// this->player. У обычного игрока в простое (idle) возвращает true с нулевым таймером;
	// false — только для реплей-бота без времени.
	bool GetTimerParts(std::string &outTime, bool &outRunning);

	// Слепок нижней панели: player — данные (наблюдаемый), target — настройки+язык
	// (получатель). Дёшево (интовые чтения), зовётся каждый тик из UpdateBottomPanel.
	// menuOpen — заполняет поля плайн-худа под меню (скорость/время/клавиши) вместо CP/TP.
	static void ComputeBottomState(KZPlayer *player, KZPlayer *target, BottomPanelState &out, bool menuOpen, int linesAbove);

	// Текст нижней панели — функция слепка (включая язык: текст и слепок обязаны совпадать
	// по построению). Зовётся только на изменении слепка — аллокации PrepareMessageWithLang
	// только на смене CP/TP/языка. Канал plain-text: разметки нет.
	void FormatBottomText(const BottomPanelState &state, char *buf, i32 size);

	// Сброс кэша отправки нижней панели БЕЗ *Active-флага (см. kz_hud.cpp): используется на
	// OnRoundStart, в т.ч. посреди карты (например, кик реплей-бота) — погасить флаг здесь
	// подавило бы следующий клир-кадр ClearBottomPanel.
	// Флаг гасится только в Reset() (дисконнект, слот реально освобождён).
	void ResetBottomPanelCache();

	// Единый HTML-center HUD в стиле кибершока: строка 1 — таймер (зелёный) + режим + стиль,
	// строка 2 — крупная скорость + престрейф, строка 3 — Stage (только многостейдж), строка 4 —
	// || PB | WR ||; плюс опциональные ряд клавиш и showpos по тумблерам, последней строкой —
	// CP/TP (гейт hudCpTp, при kz_hud_cptp_in_panel 0 уезжает обратно в centre-канал).
	// Компакт (по this->IsCompactPanel()) — только строки 1-2 (плюс CP/TP: у него свой
	// тумблер). Вызывается на hudService ПОЛУЧАТЕЛЯ (спектатора): настройки/язык — из
	// this->player, данные — из dataSource (наблюдаемый). suppress* — исторический параметр
	// (раньше гасил элементы, дублируемые particle-MHUD; с задачи 12 particle-путь удалён,
	// вызывающая сторона больше не передаёт true, но сигнатуру не меняем — используется
	// извне). masterMode — мастер-тумблер: показываем ТОЛЬКО включённые per-element тумблеры.
	std::string BuildVersionCHud(KZPlayer *dataSource, bool suppressSpeed, bool suppressTimer, bool suppressKeys, bool masterMode,
								 const char *language);

	// Маска клавиш (KPF_*) — общий формат для нижней панели (ComputeBottomState/
	// FormatBottomText) и HTML-худа.
	enum KeyParticleFlags : u8
	{
		KPF_Forward = 1 << 0,
		KPF_Left    = 1 << 1,
		KPF_Back    = 1 << 2,
		KPF_Right   = 1 << 3,
		KPF_Jump    = 1 << 4,
		KPF_Duck    = 1 << 5,
	};

	// Preference helpers.
	Color GetMHUDColorPref(const char *name, const Color &defaultColor);

public:
	// === Particle-MHUD (hud/particles/particles.cpp) ===================================
	static void PrecacheParticles(IEntityResourceManifest *pResourceManifest);
	// Раз в 0.1 с спросить у клиента cl_draw_only_deathnotices (зовёт DrawPanels).
	void PollDeathnoticesCvar();
	static void OnDeathnoticesCvarValue(CPlayerSlot slot, bool ok, const char *value);
	// Рисовать частицы вместо panorama: cvar у клиента 1 и пункт «Показывать MHUD при скрытии
	// худа» (mhudOnHiddenHud) включён.
	bool WantsParticleMHUD();
	void UpdateParticles();
	void DestroyAllParticles();

	bool HasOwnedParticles() const
	{
		return this->particlesActive;
	}

	bool OwnsParticle(const CEntityHandle &handle) const;

private:
	// === Layout-худ (custom_hud_layout, Task 4) ======================================

	struct LayoutElementState
	{
		std::string text {};
		const char *colorClass {};
		const char *fontClass {};
		const char *bgClass {};
		i32 fontSize {-1};
		// font-size--N на строке элемента (sizeRowId в ApplyLayoutElementTo), свой диф-кэш.
		i32 rowFontSize {INT_MIN};
		i32 x {INT_MIN};
		i32 y {INT_MIN};
		bool hidden {true};
		bool outline {false};
		i32 opacity {INT_MIN};
		// Поиск ближайшего цвета палитры — только при смене цвета, не каждый тик.
		const char *colorClassComputed {};
		u32 lastColorPacked {};
		bool colorComputed {};
		// Строке таймера/престрейфа уже поставлен v2 (см. UpdateLayoutElement).
		bool rowV2 {};
	};

	// Сущность худа ЭТОГО игрока; чужим не транслируется (KZ::quiet::OnCheckTransmit).
	CHandle<CBaseEntity> ownedLayout {};
	LayoutElementState layoutElements[(i32)LayoutElement::Count] {};

	// Слот эффективного источника mhudMimicSpec на МОМЕНТ последней проверки EnsureOwnedLayout:
	// -1 (невалидный CPlayerSlot) — мимикрия не активна, используются свои префы; иначе слот
	// наблюдаемого. Сравнение с текущим слотом (entity.cpp/EnsureOwnedLayout) решает, пересоздавать
	// ли ownedLayout — интерн-таблицы сущности (HUD_LAYOUT_MAX_INTERNED_STRINGS) растут за весь
	// сеанс наблюдателя и не освобождаются, а долгий спектейт-марафон с разными раскладками цели
	// исчерпал бы лимит (T5a-отчёт, раздел 5). Отдельно от layoutPrefs.mimicSpec: тот — сырой
	// СВОЙ переключатель, этот — какая цель фактически применена сейчас.
	CPlayerSlot layoutMimicSource {-1};

	// Единственная машинерия записи текстового лейбла (hidden/текст/позиция/кегль/цвет/
	// шрифт/прозрачность/обводка) с диф-кэшем state — см. entity.cpp. posPanelId — панель под
	// позицию/прозрачность/hidden (LayoutElementDef::posPanelId); NULL — та же, что panelId.
	void ApplyLayoutLabel(CCSCustomHudLayout *layout, const char *panelId, const char *varName, LayoutElementState &state,
						  const LayoutLabelStyle &style, bool show, const char *text, bool force, const char *posPanelId = NULL);

	// Кэш префов (Task 5 наполняет); объявление поля — здесь, чтобы UpdateLayoutElement (Task 4)
	// уже мог читать this->GetLayoutPrefs().
	MHUDLayoutPrefs layoutPrefs {};

	// Кэш классов клавиш (Task 6): апстрим адресует не одну панель, а 16 отдельных глифов
	// (KEY_GLYPHS в layout/mhud.cpp) поверх 6 кнопок (KEY_PANELS) — своё состояние, отдельное
	// от layoutElements[Keys] (тот кэширует общий контейнер: цвет/позицию/размер/шрифт-класс
	// панели целиком). Живёт ТОЛЬКО вместе с сущностью — обнулять вместе с layoutElements[]
	// в DestroyOwnedLayout, иначе следующий владелец слота унаследует чужие классы кнопок и
	// решит, что клавиши уже выставлены (та же ловушка, что и с layoutElements).
	// Транш "клавиши" (Task 5) довёл кэш до апстримного состава: idle-режим/рамка/свечение/
	// заливка/буквы/квадрат — тумблеры на весь контейнер (одно значение кэшируется как int/bool
	// и сравнивается по значению — тех же классов на панели несколько сразу, поэтому
	// SetLayoutClass с его one-slot заменой не подходит, см. UpdateKeysElement), а per-key
	// свечение (glow) и осевая тонировка при keysOverlapAxis — по каждой из 6 кнопок отдельно.
	struct LayoutKeysState
	{
		bool pressed[KZHUDService::MHUD_KEY_COUNT] {};
		i32 boxSize {INT_MIN};
		i32 fontSize {INT_MIN};
		const char *fontClass {};
		i32 idle {-1};      // прошлый MHUDLayoutPrefs::keysIdle, -1 — ещё не выставляли
		i32 noBorder {-1};
		i32 noGlow {-1};
		i32 noFill {-1};
		i32 letters {-1};
		i32 square {-1};
		// Прошлый MHUDLayoutPrefs::keysGap: INT_MIN — ещё не выставляли, -1 — «авто» (класса нет).
		i32 gap {INT_MIN};
		// Индекс палитры key-glow-N (keys.css) на кнопку; -1 — класс ещё не выставлен.
		i32 glow[KZHUDService::MHUD_KEY_COUNT] {-1, -1, -1, -1, -1, -1};
		// Класс тонировки конфликтующей оси (keysOverlapAxis) — резолвленный стабильный указатель
		// (panorama::ResolveColorClass), поэтому кэшируется через SetLayoutClass как обычно.
		const char *overlapClass[KZHUDService::MHUD_KEY_COUNT] {};
	};

	LayoutKeysState layoutKeys {};

	// Диф-кэш дочерних панелей элементов редактора `!hud` (ячейки PB/WR, угол showpos, класс
	// типа рана, дельта таймера). Та же ловушка, что у layoutElements[]/layoutKeys: живёт ТОЛЬКО
	// вместе с сущностью — обнулять в DestroyOwnedLayout и на force (свежая сущность), иначе
	// кэш решит, что всё уже выставлено, и ячейки останутся с дефолтами разметки.
	// Стиль одного дочернего лейбла (ячейка PB/WR, строка showpos): диф-кэш классов кегля/шрифта/цвета.
	struct LayoutChildStyleState
	{
		i32 fontSize {INT_MIN};
		const char *fontClass {};
		const char *colorClass {};
	};

	// Класс цвета палитры по Color с кэшем: поиск ближайшего цвета — только при смене цвета.
	// swatch — класс ФОНА (pal-bg-N/gbg-N) вместо текстового: для пустых панелей вроде заливки полосы.
	struct ColorClassCache
	{
		u32 packed {};
		bool valid {};
		const char *cls {};
		bool swatch {};
		const char *Get(const Color &c);
	};

	struct LayoutExtraState
	{
		std::string pbwrText[4] {};
		i32 pbwrCellHidden[4] {-1, -1, -1, -1};
		i32 pbwrRowHidden[2] {-1, -1};
		// Худ v2: тире вместо времени (pw2-none), выключенная ячейка (pw2-off), колонки NUB/PRO.
		i32 pw2None[4] {-1, -1, -1, -1};
		i32 pw2Off[4] {-1, -1, -1, -1};
		i32 pw2ColHidden[2] {-1, -1};
		std::string angText {};
		const char *runTypeClass {};
		const char *runStyleClass {};
		std::string runStyleText {};
		std::string deltaText {};
		i32 deltaHidden {-1};
		// Статус таймера слева от времени (mhud_timer_status).
		std::string statusText {};
		i32 statusHidden {-1};
		i32 statusOutline {-1};
		LayoutChildStyleState statusStyle {};
		const char *deltaStateClass {}; // d-ahead/d-behind — только при дефолтных цветах
		const char *deltaColorClass {}; // pal-fg-N/grad-N — только при своих цветах
		i32 deltaFontSize {INT_MIN};
		const char *deltaFontClass {}; // шрифт таймера — дельта в той же строке тем же начертанием
		// Ближайший цвет палитры ищется только при смене цвета (как в ApplyLayoutLabel).
		const char *deltaColorComputed {};
		u32 deltaColorPacked {};
		bool deltaColorValid {};
		// Стиль лейблов времени pw_t_* и подписей pw_c_* (кегль/шрифт/цвет — одни на элемент).
		LayoutChildStyleState pwTime[4] {};
		LayoutChildStyleState pwCap[4] {};
		// Кегль бейджей строк NUB/PRO (pw_b_nub/pw_b_pro) и подписей showpos (mhud_pos_cap/
		// mhud_ang_cap): тот же font-size--N, что у корня, иначе при масштабе они оставались мелкими.
		i32 pwBadgeSize[2] {INT_MIN, INT_MIN};
		LayoutChildStyleState posCap[2] {};
		ColorClassCache pwColor {};
		// Строки showpos mhud_pos/mhud_ang: текст первой (вторая — angText выше) и стиль обеих.
		std::string posText {};
		LayoutChildStyleState posLine[2] {};
		ColorClassCache posColor {};
		// «Прогресс»: подпись {s:progress_cap}, ширина заливки (w-p--N) и стиль процента.
		std::string progressCap {};
		i32 progressFill {INT_MIN};
		LayoutChildStyleState progressPct {};
		// Подпись «ПРОГРЕСС» — те же кегль/шрифт/цвет, что у процента: 11px из css в игре не читались.
		LayoutChildStyleState progressCapStyle {};
		ColorClassCache progressColor {};
		// Заливка полосы mhud_progress_fill — цветом элемента, но фоном (пустой Panel, color не рисует).
		ColorClassCache progressFillColor {0u, false, NULL, true};
		const char *progressFillClass {};
		const char *progressFillDefaultClass {};
		// Худ v2: кегль корня mhud_progress (от него mhud2.css считает подпись/трек) и финиш.
		i32 progressRootSize {INT_MIN};
		i32 progressFin {-1};
		// Худ v2: курс — три лейбла (имя/режим/стиль) + точка, черта цветом элемента (фон).
		std::string courseText[3] {};
		LayoutChildStyleState courseStyle[4] {};
		ColorClassCache courseColor {};
		ColorClassCache courseSepColor {0u, false, NULL, true};
		const char *courseSepClass {};
		// Худ v2: слово типа рана на своём лейбле rt2_text.
		std::string runTypeText {};
		const char *runTypeFont {};
		// Бейджи прыжка у престрейфа: полоса mhud_ind и ind_perf/ind_jb/ind_cj/ind_jof (hidden, кегль).
		i32 indStripHidden {-1};
		i32 indHidden[KZ_JUMP_BADGES] {-1, -1, -1, -1};
		i32 indSize[KZ_JUMP_BADGES] {INT_MIN, INT_MIN, INT_MIN, INT_MIN};
		// Цвет бейджа — свой преф (mhudBadge*Color): класс pal-fg-N.
		const char *indColorClass[KZ_JUMP_BADGES] {};
		const char *indFontClass[KZ_JUMP_BADGES] {};
		std::string indJofText {};
		// Защёлка флагов взлёта (см. SpeedInfo::takeoffTime): чей взлёт и какой.
		bool indLatchValid {};
		i32 indLatchSlot {-1};
		f32 indLatchTakeoff {};
		bool indLatch[KZ_JUMP_BADGES] {};
		f32 indLatchJof {-1.0f};
	};

	LayoutExtraState layoutExtra {};
	// Кегль контейнера/кнопок и шрифт глифов блока клавиш — общий для худа и меню реплея
	// (реализация в layout/mhud.cpp).
	void ApplyKeysSizing(CCSCustomHudLayout *layout, LayoutKeysState &state, i32 size, const char *fontClass, const char *prefix = "");
	// Худ v2: части курса и типа рана (худ и реплика редактора, layout/mhud.cpp).
	void ApplyCourseParts(CCSCustomHudLayout *layout, const char *prefix, LayoutExtraState &extra, const char *name, const char *mode,
						  const char *style, const MHUDLayoutPrefs::Element &el, const Color &color);
	void ApplyRunTypeParts(CCSCustomHudLayout *layout, const char *prefix, LayoutExtraState &extra, const char *text, const MHUDLayoutPrefs::Element &el);
	// Общие для настоящего худа (prefix "") и реплики редактора !hud (prefix "x_") записи дочерних
	// панелей элементов (layout/mhud.cpp): один код классов на обе сущности, кэши — свои.
	void ApplyKeysLook(CCSCustomHudLayout *layout, const char *prefix, LayoutKeysState &state, const MHUDLayoutPrefs &prefs,
					   const bool (&keys)[MHUD_KEY_COUNT], bool overlap, const bool (&overlapped)[MHUD_KEY_COUNT]);
	void ApplyTimerDelta(CCSCustomHudLayout *layout, const char *prefix, LayoutExtraState &extra, const MHUDLayoutPrefs &prefs, bool show, f64 delta);
	void ApplyChildLabelStyle(CCSCustomHudLayout *layout, const char *panelId, LayoutChildStyleState &state, i32 size, const char *fontClass,
							  const char *colorClass);
	void ApplyPbWrCells(CCSCustomHudLayout *layout, const char *prefix, LayoutExtraState &extra, const char *const (&texts)[4], const bool (&cells)[4],
						const MHUDLayoutPrefs::Element &style, const Color &color);
	void BuildPbWrTexts(KZPlayer *source, const KZCourseDescriptor *course, bool detailed, const char *const *placeholders, char (&buf)[4][32],
						const char *(&texts)[4]);
	void ApplyShowPosLines(CCSCustomHudLayout *layout, const char *prefix, LayoutExtraState &extra, const char *pos, const char *ang,
						   const MHUDLayoutPrefs::Element &style, const Color &color);
	// Бейджи PERF/JB/CJ престрейфа (lit: perf, jb, cj); show=false гасит полосу целиком.
	// lit — горит ли бейдж на этом взлёте (PERF/JB/CJ/JOF), jof — значение для текста JOF.
	void ApplyJumpIndicators(CCSCustomHudLayout *layout, const char *prefix, LayoutExtraState &extra, const MHUDLayoutPrefs &prefs, bool show,
							 const bool (&lit)[KZ_JUMP_BADGES], f32 jof);
	void ApplyLeadProgressParts(CCSCustomHudLayout *layout, const char *prefix, LayoutExtraState &extra, i32 percent,
								const MHUDLayoutPrefs::Element &style, const Color &color);
	// Запись элемента на ЛЮБЫЕ id и ЛЮБОЙ кэш (реплика редактора: e_*/x_* на сущности меню).
	// UpdateLayoutElement — её частный случай для настоящего худа (LAYOUT_ELEMENTS, layoutElements).
	// sizeRowId — строка элемента (mhud_timer_row/mhud_prespeed_row и x_-реплики), которой нужен
	// тот же font-size--N, что и лейблу: по нему аддон считает отступы строки. NULL — не нужна.
	void ApplyLayoutElementTo(CCSCustomHudLayout *layout, const MHUDLayoutPrefs::Element &cached, LayoutElementState &state, const char *panelId,
							  const char *varName, const char *posPanelId, bool show, const char *text, const Color &color, bool force,
							  const char *sizeRowId = NULL);

	// === Меню реплея (layout/rpmenu.cpp) — состояние ==================================
	// Сущность меню реплея ЭТОГО игрока (см. OpenReplayMenu); гасится вместе с остальными.
	CHandle<CBaseEntity> ownedReplayLayout {};
	bool replayMenuOpen {};
	// Спрятано игроком через !rpmenu (см. ToggleReplayMenuHidden).
	bool replayMenuHidden {};
	bool replayMouse {};          // включён захват курсора на карточке (R)
	bool replayMouseKeysSeen {};  // в этом сеансе мыши уже пришла клавиша меню (лог один раз, rpmenu.cpp)
	std::string replayTipsUuid {}; // запись, для которой выставлены подсказки времени sk*
	bool replayMenuFailLogged {}; // серия отказов создания сущности уже залогирована (см. rpmenu.cpp)
	i32 replayMenuRetryTick {};   // тик последнего отказа — повтор создания с бэкоффом
	i32 replayMenuRow {};        // выбранная строка — индекс в RPMENU_ROWS (порядок СТРАНИЦЫ, не
								 // ReplayMenuLine: на карточке строки идут в другом порядке)
	u64 replayMenuHeld {};       // маска удержанных кнопок прошлого тика — фронт нажатия свой,
								 // а не IsButtonNewlyPressed: тот живёт внутри обработки usercmd
	i32 replayMenuHoldTicks {};  // тики удержания A/D — автоповтор регулировки, как в cs2menus

	// Диф-кэш страницы: что на ЭТУ сущность уже отправлено. Живёт ТОЛЬКО вместе с сущностью
	// (та же ловушка, что у layoutElements[]): переживший сущность кэш решил бы, что посылать
	// нечего, и на новой странице навсегда остались бы плейсхолдеры разметки.
	struct ReplayMenuPageState
	{
		// Тексты слотов по индексу таблицы RPMENU_VARS (rpmenu.cpp); пусто — ещё ни одного
		// кадра, первый проход шлёт ВСЁ (dialog-переменной на странице до этого нет вовсе).
		std::vector<std::string> vars {};
		i32 selectedRow {-1}; // строка с классом selected
		i32 paused {-1};      // класс paused на state_pill и replay_card (-1 — ещё не выставляли)
		i32 speed1 {-1};      // класс speed1 на state_pill: ход на 1.00x, в пилюле только значок
		i32 speedMin {-1};    // класс disabled на btn_speed_dec (скорость на нижнем пресете)
		i32 speedMax {-1};    // класс disabled на btn_speed_inc (скорость на верхнем пресете)
		i32 badgeShown {-1};  // показан ли бейдж типа записи (класс hidden снят)
		i32 badgeClass {-1};   // индекс расцветки бейджа в RPMENU_BADGE_CLASSES
		i32 scale {-1};        // ступень масштаба карточки (класс .rp-scale--N на replay_card)
		// Позиция карточки (классы .x--/.y--Npct там же). INT_MIN — ещё не выставляли:
		// ноль здесь реальное значение, им «не выставлено» не закодировать.
		i32 posX {INT_MIN};
		i32 posY {INT_MIN};
		// Позиции отметок шкалы (шаг классов .x-p--N) и их тип; -1 — панель скрыта. Размер —
		// столько же панелей mark*, сколько их в разметке (RPMENU_MARK_PANELS).
		std::vector<i32> markStep {};
		std::vector<i32> markType {};
		// UUID реплея, для которого посчитаны отметки: плейбек один на сервер, но в нём может
		// смениться запись — тогда отметки пересчитываются.
		std::string markUuid {};
		i32 finalShown {-1};  // показан ли слот итогового времени (класс hidden снят)
		i32 progress {-1};    // шаг классов .w-p--N/.x-p--N шкалы (0..400), -1 — не выставляли
		// За этот рендер переключали класс, вид которого задан ПОТОМКАМИ панели (selected,
		// focused, paused). Движок такие изменения до детей не доносит (движковый баг, см.
		// ccscustomhudlayout.h), поэтому rpmenu.cpp по этому флагу один раз за рендер метит
		// слой на полный пересчёт. Безусловно метить нельзя: карточка рисуется каждый тик.
		bool classDirty {false};
	};

	ReplayMenuPageState replayPage {};

	CCSCustomHudLayout *EnsureReplayLayout(bool &created);
	// Открыть (создать сущность, сбросить выбор); false — сущность не создалась (reason в логе).
	bool OpenReplayMenu();
	void ReadReplayMenuInput();
	// force — сущность только что создана: кэш сброшен и страница переписывается целиком.
	void RenderReplayMenu(CCSCustomHudLayout *layout, bool force);
	// Текст одного слота страницы (var — индекс в RPMENU_VARS) с диф-кэшем.
	void SetReplayMenuVar(CCSCustomHudLayout *layout, i32 var, const char *text, bool force);

	// === Пять элементов panorama-худа (Task 6) — перенесены с апстрима, адаптации: наши
	// геттеры текста (GetTimerText/GetCheckpointText), this->GetLayoutPrefs() вместо GetPrefs(),
	// this->IsLayoutElementEnabled() вместо IsMHUDElementEnabled(). source — источник ДАННЫХ
	// (наблюдаемый при спектейте), this->player — настройки/язык/цвета (тот же контракт, что у
	// BuildVersionCHud/UpdateBottomPanel).
	void UpdateTimerElement(CCSCustomHudLayout *layout, KZPlayer *source, bool force);
	void UpdateSpeedElement(CCSCustomHudLayout *layout, const SpeedInfo &info, bool force);
	void UpdatePrespeedElement(CCSCustomHudLayout *layout, KZPlayer *source, const SpeedInfo &info, bool force);
	void UpdateKeysElement(CCSCustomHudLayout *layout, KZPlayer *source, bool force);
	void UpdateCheckpointElement(CCSCustomHudLayout *layout, KZPlayer *source, bool force);
	// Поля редактора `!hud` (спека 2026-09-26-hud-editor-options, §4.2), тот же контракт source.
	void UpdatePbWrElement(CCSCustomHudLayout *layout, KZPlayer *source, bool force);
	void UpdateShowPosElement(CCSCustomHudLayout *layout, KZPlayer *source, bool force);
	void UpdateCourseElement(CCSCustomHudLayout *layout, KZPlayer *source, bool force);
	void UpdateRunTypeElement(CCSCustomHudLayout *layout, KZPlayer *source, bool force);
	// «Прогресс» — панель mhud_progress на сущности худа, тот же контракт source.
	void UpdateLeadProgressElement(CCSCustomHudLayout *layout, KZPlayer *source, bool force);

	// === Окно !options и редактор !hud — состояние и рендер (layout/menu.cpp, layout/editor.cpp)

	// Сущность меню или редактора ЭТОГО игрока — своя, отдельная от this->ownedLayout
	// (см. комментарий у OpenLayoutMenu). Гасится вместе с ownedLayout везде, где гасится
	// персистентный худ-стейт. На ней же живёт редактор !hud (editorOpen).
	CHandle<CBaseEntity> ownedMenuLayout {};
	bool menuUsesMovementEditor = false;
	bool menuOpen {};
	// Дедлайн следующей проверки инварианта захвата (curtime), см. CheckMenuCaptureInvariant.
	f64 menuCaptureCheckTime {};
	// Активная вкладка и её подраздел — индексы в таблице раскладки окна (GetMenuLayout в
	// layout/menu.cpp, пустые вкладки/подразделы выброшены). Смена вкладки сбрасывает подраздел.
	i32 menuCategory {};
	i32 menuSub {};
	// Открыта вкладка «Скины» (встроенная страница cyber-menu, layout/menu_skins.cpp).
	bool menuSkins {};
	// Классы, включённые встроенной страницей на ks_* панелях ("панель\x1eкласс"): при новом входе на вкладку
	// cyber-menu рисует с чистого листа, а сущность окна та же — старые иконки плиток снимаем сами.
	std::unordered_set<std::string> menuEmbedOn;
	f64 menuEmbedClickStart {};
	i32 menuEmbedClicks {};

	enum class MenuPopup
	{
		None,
		Color,   // color_popup: пресеты cp{i} + сетка оттенок ch{i} × яркость cv{i}, color_ok применяет
		List,    // list_popup: Choice > 4 вариантов и шрифты (семейства lf{i}), строки li{i}
		Confirm, // confirm_popup: подтверждение действия (сейчас — «Сбросить всё»)
	};

	MenuPopup menuPopup {MenuPopup::None};
	i32 menuPopupPage {}; // страница строк попапа списка
	// Пункт реестра, который правит открытый попап (цвет/шрифт/список) или подтверждает
	// confirm_popup. Указатель, а не индекс строки: редактор !hud открывает те же попапы на
	// пунктах скрытых узлов элементов (hiddenFromMenu), у которых строки в окне нет. Узлы и их
	// items собираются один раз на Load и до выгрузки не меняются — указатель стабилен.
	const KZOptItem *menuPopupTarget {};
	const KZOptItem *menuConfirmTarget {};
	i32 menuColorPending {-1}; // выбранный, но ещё не применённый индекс палитры (color_ok применяет)
	i32 menuColorHue {-1};     // выбранный оттенок сетки ch{i}; -1 — не выбран
	i32 menuListFamily {};     // семейство шрифтов lf{i} в попапе списка шрифтов
	// Защита от двойного клика вложенных кнопок (tg{i} внутри row{i}, et{i} внутри el{i}):
	// ключ и тик последнего действия. Что движок шлёт на клик по вложенной кнопке — одну
	// или обе — вживую не проверено; второе действие по той же строке в тот же тик гасится.
	i32 menuToggleKey {-1};
	i32 menuToggleTick {-1};

	// === Редактор !hud (layout/editor.cpp) — состояние ===============================
	bool editorOpen {};
	i32 editorSelected {-1}; // LayoutElement или -1 — ничего не выбрано
	i32 editorStep {1};      // шаг стрелок позиции: 1 или 5 процентов
	f64 editorOpenedAt {};   // curtime открытия — живой плейсхолдер таймера
	// Док (список + свойства) и пристыкованные попапы слева: пересчёт при смене выбранного
	// (правило в editor.cpp), ⇄ ed_side — ручная инверсия; при переносе не меняется.
	bool editorDockLeft {false};
	// Диф-кэш реплики худа на сущности меню (e_*/x_* панели) — свой, отдельный от кэша настоящего
	// худа: это другая сущность. Живёт вместе с ownedMenuLayout (сброс в EnsureMenuLayout).
	// Начальное hidden{true} совпадает с разметкой: кнопки e_* в options.xml заводятся с классом
	// hidden, сервер снимает его только у включённых элементов (после x/y, см. ApplyLayoutLabel),
	// а выключенные так и остаются скрытыми — непозиционированной видимой рамки не бывает.
	LayoutElementState editorElements[(i32)LayoutElement::Count] {};
	LayoutKeysState editorKeys {};
	LayoutExtraState editorExtra {};

	// Диф-кэш применённых классов сущности меню — та же ловушка, что у layoutElements/layoutKeys:
	// живёт ТОЛЬКО вместе со своей сущностью, обнуляется в EnsureMenuLayout при
	// создании. Стартовые значения обязаны совпадать с классами разметки cyber/options.xml
	// (opt_root/edit_root/попапы/строки/вкладки — hidden, строки — t-none, ep_step1 — on).
	struct MenuAppliedState
	{
		bool optHidden {true};
		bool editHidden {true};
		bool editHud2 {false};
		bool colorPopupHidden {true};
		bool listPopupHidden {true};
		bool confirmPopupHidden {true};
		bool popDimHidden {true}; // pop_dim — затемнение под любым из трёх попапов
		// Попапы цвета/шрифта в режиме редактора: ed — на месте панели свойств, dock-l — зеркально.
		bool colorPopupEd {};
		bool listPopupEd {};
		bool popDimEd {};
		bool colorPopupDockL {};
		bool listPopupDockL {};
		bool editOpenHidden {true};
		bool optSkins {}; // класс skins на opt_root — открыта вкладка «Скины»
		bool trailEntryHidden {true};
		bool trailEntryVisible {};
		bool trailBackHidden {true};
		bool trailPage {};
		const char *trailDefault[KZ_MENU_ROWS] {};
		bool trailWidthMin[KZ_MENU_ROWS] {};
		bool trailWidthMax[KZ_MENU_ROWS] {};
		bool trailPalette {};
		bool trailColorResetDisabled {};
		bool trailBeamDefault {};
		const char *trailLeadDefault {};

		bool tabHidden[KZ_MENU_TABS] {};
		bool tabOn[KZ_MENU_TABS] {};
		bool stabHidden[KZ_MENU_SUBS] {};
		bool stabOn[KZ_MENU_SUBS] {};

		bool secHidden[KZ_MENU_ROWS] {};
		bool rowHidden[KZ_MENU_ROWS] {};
		const char *rowType[KZ_MENU_ROWS] {};
		bool rowGtop[KZ_MENU_ROWS] {};
		bool rowGbot[KZ_MENU_ROWS] {};
		bool rowDis[KZ_MENU_ROWS] {};
		bool rowRst[KZ_MENU_ROWS] {};
		bool rowNosub[KZ_MENU_ROWS] {};
		bool rowMulti[KZ_MENU_ROWS] {}; // множественный выбор (Стили): on на каждом включённом sg
		bool rowExt[KZ_MENU_ROWS] {};   // кнопка, отправляющая в чат (Поделиться худом)
		bool rowOpen[KZ_MENU_ROWS] {};  // для строки открыт list_popup
		bool tgOn[KZ_MENU_ROWS] {};
		bool segOn[KZ_MENU_ROWS][KZ_MENU_SEGS] {};
		bool segHidden[KZ_MENU_ROWS][KZ_MENU_SEGS] {};
		const char *clBg[KZ_MENU_ROWS] {};

		const char *cpBg[KZ_MENU_PRESETS] {};
		bool cpOn[KZ_MENU_PRESETS] {};
		const char *chBg[KZ_MENU_HUES] {};
		bool chOn[KZ_MENU_HUES] {};
		const char *cvBg[KZ_MENU_LUMS] {};
		bool cvOn[KZ_MENU_LUMS] {};
		const char *colorCur {};

		bool liHidden[KZ_MENU_LIST_ROWS] {};
		bool liOn[KZ_MENU_LIST_ROWS] {};
		const char *liFont[KZ_MENU_LIST_ROWS] {};
		bool lfHidden[KZ_MENU_FAMILIES] {};
		bool lfOn[KZ_MENU_FAMILIES] {};

		// Редактор: список элементов, выбор на реплике, панель свойств.
		bool elOn[KZ_EDITOR_LIST_ROWS] {};
		bool etOn[KZ_EDITOR_LIST_ROWS] {};
		bool elSel[KZ_EDITOR_LIST_ROWS] {};
		bool eSel[KZ_EDITOR_ITEMS] {};
		bool eQuickMenuHidden {true};
		bool elQuickMenuHidden {true};
		bool eQuickMenuSelected {};
		bool elQuickMenuSelected {};
		bool positionOnly {};
		i32 quickMenuX {INT_MIN};
		i32 quickMenuY {INT_MIN};
		// Строки el10..el13 (бейджи): разметка заводит el11..13 скрытыми — снимаем один раз.
		bool elHidden[KZ_EDITOR_LIST_ROWS] {true, true, true, true, true, true, true, true, true, true, true, true, true, true};
		// Строки «Позиция»/«Вид» панели свойств (ep_gt_pos, ep_prow_pos/step/size, ep_gt_look,
		// ep_prow_font/op/outline): у прицепленного к престрейфу бейджа их нет — место и вид у
		// него от престрейфа. Разметка заводит их видимыми.
		bool epFreeRowHidden[8] {};
		bool propsHidden {true};
		// Вариант B (контракт port2): has-sel/dock-l на edit_root, tag-dn на e_*, open на ep_font,
		// hidden на заголовках пустых групп и строке цвета без основного цвета.
		bool editHasSel {};
		bool editDockL {};
		bool eTagDn[KZ_EDITOR_ITEMS] {};
		bool epFontOpen {};
		bool epGtColHidden {};
		bool epGtBehHidden {};
		bool epProwColorHidden {};
		// exy ставится на выбранную e_*; кэш menuVars ключуется именем — при смене выбранного
		// значение надо переслать на новую панель, даже если координаты совпали.
		i32 exySel {-1};
		bool epOn {};
		bool epStep1 {true};
		bool epStep5 {};
		bool epOutline {};
		bool epColorHidden {};
		bool epDrowHidden {true};
		const char *epColor {};
		const char *epDAhead {};
		const char *epDBehind {};
		// Доп. строки цветов панели свойств (ep_xrow1..3): разметка заводит их скрытыми.
		bool epXrowHidden[3] {true, true, true};
		const char *epXc[3] {};
		// Строки вида клавиш (только у элемента Keys): тумблеры ep_trow1..8/ep_tg1..8, степпер
		// интервала ep_srow, сегменты «в покое» ep_grow/ep_sg0..2. Разметка заводит строки скрытыми.
		bool epTrowHidden[8] {true, true, true, true, true, true, true, true};
		bool epTrowDis[8] {};
		bool epTgOn[8] {};
		bool epSrowHidden {true};
		// Строки позиции/шага/кегля/шрифта/цвета/прозрачности/обводки (ep_prow_*): разметка
		// заводит их видимыми, прячет их только панель прицела.
		bool epGrowHidden {true};
		bool epSgOn[3] {};

		MenuAppliedState();
	};

	MenuAppliedState menuApplied {};
	// Последнее записанное значение каждой переменной — как у апстрима: SetDialogVariableString
	// метит сущность на пересылку, повторная запись того же значения того не стоит.
	std::unordered_map<std::string, std::string> menuVars;
	struct TrailMenuParent
	{
		CHandle<CBaseEntity> layout;
		MenuAppliedState applied;
		std::unordered_map<std::string, std::string> vars;
	};
	std::optional<TrailMenuParent> trailMenuParent;
	struct TrailPaletteSelection
	{
		i64 packed {};
		i32 preset {-1};
		i32 hue {-1};
		i32 tone {-1};
	};
	TrailPaletteSelection trailPaletteSelections[3] {};
	CCSCustomHudLayout *SpawnMenuLayout(bool trail, const char *path = nullptr);
	bool CanOpenTrailMenu() const;
	void OpenTrailMenu();
	void LeaveTrailMenu();
	bool RotateTrailMenuLayout();
	void RestoreTrailPalette(const KZOptItem &item);
	bool HandleTrailPaletteClick(const char *id);

	CCSCustomHudLayout *EnsureMenuLayout(bool &created, bool editor = false);
	// Пересоздать закрытую сущность меню, если её интерн-таблицы подошли к лимиту (см. menu.h).
	void RecycleMenuLayoutIfFull();
	// Перерисовать активный режим (окно или редактор) вместе с попапами.
	void RenderLayoutUi();
	void RenderMenu();
	void RenderMenuTabs(CCSCustomHudLayout *layout);
	void RenderMenuRows(CCSCustomHudLayout *layout);
	void RenderMenuPopups(CCSCustomHudLayout *layout);
	void RenderMenuColorPopup(CCSCustomHudLayout *layout);
	void RenderMenuListPopup(CCSCustomHudLayout *layout);
	void RenderMenuConfirmPopup(CCSCustomHudLayout *layout);

	void SelectMenuTab(i32 tab);
	void SelectMenuSub(i32 sub);
	// force — заново завести сессию cyber-menu (yield + embed), даже если вкладка уже открыта.
	void SelectMenuSkins(bool force = false);
	// Уйти с вкладки «Скины» (смена вкладки, закрытие окна, снос сущности): cyber-menu перестаёт рисовать.
	void LeaveMenuSkins(bool notifyEmbedded = true);
	void ForwardMenuEmbedClick(const char *id);
	void MenuRowAction(i32 row, i32 control, i32 arg);
	void OpenMenuPopup(MenuPopup kind, const KZOptItem *item);
	void CloseMenuPopup();
	void MenuPopupPageStep(i32 delta);
	void MenuListPick(i32 slot);
	void MenuColorApply();
	void OpenMenuConfirm(const KZOptItem *item);
	bool HandleMenuPopupClick(const char *panelId);
	bool HandleMenuWindowClick(const char *panelId);
	// true — действие по ключу key уже было в этом тике (второй отчёт о вложенной кнопке).
	// Только проверка: ключ регистрирует NoteMenuAction, и ТОЛЬКО после реально выполненного
	// действия — иначе пустой отчёт о родительской строке съедал бы сегмент/степпер того же тика.
	bool IsDuplicateMenuAction(i32 key) const;
	void NoteMenuAction(i32 key);

	// Редактор (layout/editor.cpp).
	void RenderEditor();
	void RenderEditorReplica(CCSCustomHudLayout *layout, bool tickOnly);
	bool HandleEditorClick(const char *panelId);
	// Записать прижатую к -50..50 позицию элемента, если сохранённая вне (см. editor.cpp).
	void EditorClampStoredPos(i32 element);
	void EditorSetPos(i32 element, i32 x, i32 y);
	void EditorNudge(i32 dx, i32 dy);
	void EditorStepSize(i32 delta);
	void EditorStepOpacity(i32 delta);
	void EditorToggleOutline();
	void EditorToggleElement(i32 element);
	void EditorResetSelected();
	// Общие строки панели свойств: тумблеры ep_trow*, степпер ep_srow, сегменты ep_grow.
	void EditorTogglePref(i32 row);
	void EditorStepPref(i32 dir);
	void EditorPickSeg(i32 k);

	void SetMenuClass(CCSCustomHudLayout *layout, const char *panelId, const char *className, bool on);
	void SetMenuBoolClass(CCSCustomHudLayout *layout, const char *panelId, const char *className, bool &cache, bool want);
	void SetMenuSwapClass(CCSCustomHudLayout *layout, const char *panelId, const char *&cache, const char *want);
	void SetMenuVar(CCSCustomHudLayout *layout, const char *panelId, const char *var, const char *value);

	// Симметрично GetMHUDColorPref — цвет хранится упакованным int (R2), своего
	// GetPreferenceColor/SetPreferenceColor в базе нет.
	void SetMHUDColorPref(const char *name, const Color &color);
};
