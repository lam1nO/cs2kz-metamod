// Регистрация категории Misc в реестре настроек (kz/option/menu/model.h). Все восемь префов
// из брифа (mode/styles/pistol/beam/beamOffset/preferredLanguage/showTips/fov) читаются кодом,
// но ни в старом cs2menus-меню !options, ни в panorama-меню пункта для них не было — см.
// docs/design/2026-09-08-hud-options-diff.md §2 ("Misc целиком").
//
// Отклонения от буквального текста брифа (см. task-7-brief.md), обе — по прямому требованию
// родительской задачи "регистрируй правильным типом по смыслу, не тумблером ради простоты":
//  - beam НЕ тумблер: desiredBeamType — трёхзначный преф (None/Ground/Feet, BeamType),
//    регистрируем Choice, как и апстримный аналог desiredBeamType.
//  - beamOffset НЕ Size: это Vector-преф (x,y,z одним значением), регистрируем AddVector.
//
// safeguard: старый единый int-преф "safeguard" (Disabled/Nub/Pro) БОЛЬШЕ НЕ ПИШЕТСЯ ни одной
// командой — !sg/!pro разошлись на два независимых булевых префа sgReset/sgTeleport (см.
// комментарий над KZTimerService::GetSafeguardTeleport, kz_timer.cpp), "safeguard" читается
// только как фолбэк для игроков, ни разу не трогавших новые команды. Регистрировать "safeguard"
// как единый Choice — значит завести пункт, который в лучшем случае no-op (у игрока уже есть
// sgReset/sgTeleport) и в худшем вводит в заблуждение (не покрывает независимость двух
// защит). Регистрируем два реальных живых префа: sgReset и sgTeleport.
//
// preferredCompareType, showTips и preferredLanguage пунктов меню НЕ имеют: все три снято по
// решению пользователя. Сами префы и команды (!comparelevel, !kz_tips, !language) остаются
// рабочими, подсказки в чат выключены безусловно в KZTipService::ShouldPrintTip (kz_tip.cpp).
//
// Вызов регистрации (KZMiscMenu_Register) — в общем Init-порядке (cs2kz.cpp::Load, Task 15),
// сразу после HUD и перед Jumpstats: категория часто используется (режим/стиль/пистолет/луч),
// но реже, чем HUD.
#include "kz/option/kz_option.h"
#include "kz/option/menu/model.h"
#include "kz/language/kz_language.h"
#include "kz/mode/kz_bhop.h"
#include "kz/mode/kz_mode.h"
#include "kz/style/kz_style.h"
#include "kz/pistol/kz_pistol.h"
#include "kz/beam/kz_beam.h"
#include "kz/fov/kz_fov.h"
#include "kz/timer/kz_timer.h"
#include "kz/checkpoint/kz_checkpoint.h"

#include "tier0/memdbgon.h"

// modeInfos определён без static в kz_mode_manager.cpp (внешняя линковка, в отличие от
// styleInfos там же — тот static_global, поэтому под styles заведён KZStyleManager::GetStyleInfos,
// см. kz_style.h/kz_style_manager.cpp). Раз символ уже внешний, отдельного геттера не заводим.
extern CUtlVector<KZModeManager::ModePluginInfo> modeInfos;

namespace
{
	// ---------------------------------------------------------------- Mode (Choice) ----
	// Текущий режим — тот, что реально включён (его же показывает худ), а не preferredMode: преф пишется
	// именем, с которым режим включили, и после !ckz там «CKZ», а в списке — длинное «Classic».
	const char *CurrentModeName(KZPlayer *player)
	{
		if (player->modeService)
		{
			return player->modeService->GetModeName();
		}
		return player->optionService->GetPreferenceStr("preferredMode", KZOptionService::GetOptionStr("defaultMode", KZ_DEFAULT_MODE));
	}

	bool IsModeInfo(const KZModeManager::ModePluginInfo &info, const char *name)
	{
		return !V_stricmp(info.longModeName, name) || !V_stricmp(info.shortModeName, name);
	}

	void ModeGetChoices(KZPlayer *player, i64 tag, std::vector<KZChoice> &out)
	{
		if (KZ::bhop::Enabled())
		{
			const int current = KZ::bhop::PlayerTickrate(player);
			for (const int rate : {100, 128})
			{
				out.push_back({KZ::bhop::ModeForTickrate(rate), rate, nullptr, current == rate});
			}
			return;
		}
		const char *current = CurrentModeName(player);
		i64 id = 0;
		FOR_EACH_VEC(modeInfos, i)
		{
			if (modeInfos[i].id < 0)
			{
				continue; // числится в БД, но плагин не загружен — выбрать нельзя
			}
			out.push_back({std::string(modeInfos[i].longModeName.Get()), id, nullptr, IsModeInfo(modeInfos[i], current)});
			id++;
		}
	}

	i64 ModeGetCurrent(KZPlayer *player, i64 tag)
	{
		if (KZ::bhop::Enabled())
		{
			return KZ::bhop::PlayerTickrate(player);
		}
		const char *current = CurrentModeName(player);
		i64 id = 0;
		FOR_EACH_VEC(modeInfos, i)
		{
			if (modeInfos[i].id < 0)
			{
				continue;
			}
			if (IsModeInfo(modeInfos[i], current))
			{
				return id;
			}
			id++;
		}
		return -1;
	}

	void ModeOnPick(KZPlayer *player, i64 tag, i64 id)
	{
		if (KZ::bhop::Enabled())
		{
			if (id == 100 || id == 128)
			{
				KZ::bhop::SelectOptionsTickrate(player, static_cast<int>(id));
			}
			return;
		}
		i64 idx = 0;
		FOR_EACH_VEC(modeInfos, i)
		{
			if (modeInfos[i].id < 0)
			{
				continue;
			}
			if (idx == id)
			{
				g_pKZModeManager->SwitchToMode(player, modeInfos[i].longModeName.Get());
				return;
			}
			idx++;
		}
	}

	// -------------------------------------------------------------- Styles (Choice) ----
	// Многовыборный список (KZChoice::selected на каждую строку) — стили складываются в стек,
	// а не выбираются по одному, поэтому getCurrent здесь не имеет смысла (getChoices сам
	// метит selected) и SetItemPref не зовём: экспортировать/импортировать одно значение
	// стека через тот же механизм, что и одиночный преф, некорректно.
	void StylesGetChoices(KZPlayer *player, i64 tag, std::vector<KZChoice> &out)
	{
		i64 id = 0;
		const char *mode = player->modeService ? player->modeService->GetModeShortName() : "";
		const auto &infos = g_pKZStyleManager->GetStyleInfos();
		FOR_EACH_VEC(infos, i)
		{
			if (infos[i].id < 0)
			{
				continue;
			}
			const i64 choice = id++;
			if (!infos[i].shortName || !KZ::style::CanUseStyleInMode(infos[i].shortName, mode))
			{
				continue;
			}
			bool active = false;
			FOR_EACH_VEC(player->styleServices, s)
			{
				if (!V_stricmp(player->styleServices[s]->GetStyleName(), infos[i].longName))
				{
					active = true;
					break;
				}
			}
			out.push_back({std::string(infos[i].longName), choice, nullptr, active});
		}
	}

	i64 StylesGetCurrent(KZPlayer *player, i64 tag)
	{
		return -1; // нет одного «текущего» значения — см. комментарий у StylesGetChoices
	}

	void StylesOnPick(KZPlayer *player, i64 tag, i64 id)
	{
		i64 idx = 0;
		const auto &infos = g_pKZStyleManager->GetStyleInfos();
		FOR_EACH_VEC(infos, i)
		{
			if (infos[i].id < 0)
			{
				continue;
			}
			if (idx == id)
			{
				g_pKZStyleManager->ToggleStyle(player, infos[i].longName);
				return;
			}
			idx++;
		}
	}

	// -------------------------------------------------------------- Pistol (Choice) ----
	void PistolGetChoices(KZPlayer *player, i64 tag, std::vector<KZChoice> &out)
	{
		// ResolvePreference, а не GetPistolIndexByName: пустая/неопознанная настройка — это
		// дефолт КОМАНДЫ (USP-S за CT, Glock-18 за T), а не нулевая строка таблицы «Knife».
		// Иначе меню показывало бы галочку на «нож» игроку, который просто ничего не выбирал.
		i16 current = KZPistolService::ResolvePreference(player->optionService->GetPreferenceStr("preferredPistol", ""),
														player->pistolService->GetTeam());
		for (i16 i = 0; i < (i16)KZPistolService::pistols.size(); i++)
		{
			out.push_back({std::string(KZPistolService::pistols[i].name), i, nullptr, i == current});
		}
	}

	i64 PistolGetCurrent(KZPlayer *player, i64 tag)
	{
		return KZPistolService::ResolvePreference(player->optionService->GetPreferenceStr("preferredPistol", ""), player->pistolService->GetTeam());
	}

	void PistolOnPick(KZPlayer *player, i64 tag, i64 id)
	{
		if (id < 0 || id >= (i64)KZPistolService::pistols.size())
		{
			return;
		}
		player->pistolService->preferredPistol = (i16)id;
		player->pistolService->UpdatePistol();
		player->optionService->SetPreferenceStr("preferredPistol", KZPistolService::pistols[id].className);
	}

	// ---------------------------------------------------------------- Beam (Choice) -----
	const char *kBeamTypeKeys[KZBeamService::BEAM_COUNT] = {"Misc - Beam Type None", "Misc - Beam Type Ground", "Misc - Beam Type Feet"};

	void BeamGetChoices(KZPlayer *player, i64 tag, std::vector<KZChoice> &out)
	{
		u8 current = player->beamService->desiredBeamType;
		const char *lang = player->languageService->GetLanguage();
		for (u8 t = 0; t < KZBeamService::BEAM_COUNT; t++)
		{
			out.push_back({KZLanguageService::PrepareMessageWithLang(lang, kBeamTypeKeys[t]), t, nullptr, t == current});
		}
	}

	i64 BeamGetCurrent(KZPlayer *player, i64 tag)
	{
		return player->beamService->desiredBeamType;
	}

	void BeamOnPick(KZPlayer *player, i64 tag, i64 id)
	{
		player->beamService->SetBeamType((u8)id);
		player->optionService->SetPreferenceInt("desiredBeamType", player->beamService->desiredBeamType);
	}

	// beamOffset рисуется из кэша KZBeamService::playerBeamOffset (kz_beam.h), который иначе
	// обновляется только в OnPlayerPreferencesLoaded (kz_beam.cpp:22-23) — на коннекте. Generic
	// Vector-пункт пишет прямо в преф через prefKey/storage, кэш не трогая: без досинка правка
	// в меню осела бы в БД, но луч не сдвинулся бы до реконнекта — тот же класс бага, что решён
	// в Task 8 для HidePlayers/HideWeapon/TimerStopSound через колбэк на запись. У Vector нет
	// AddActionToggle-аналога, но есть onEdit (открытие/закрытие попапа) — используем его как тот
	// же по смыслу колбэк: на закрытии (begin=false) перечитываем свежезаписанный преф в кэш.
	void BeamOffsetOnEdit(KZPlayer *player, i64 tag, bool begin)
	{
		if (begin)
		{
			return;
		}
		player->beamService->playerBeamOffset = player->optionService->GetPreferenceVector("beamOffset", KZBeamService::defaultOffset);
	}

	// --------------------------------------------------------- Safeguard (toggles) ------
	i64 SgResetGetCurrent(KZPlayer *player, i64 tag)
	{
		return player->timerService->GetSafeguardReset() ? 1 : 0;
	}

	void SgResetOnActivate(KZPlayer *player, i64 tag)
	{
		player->timerService->ToggleSafeguard();
	}

	i64 SgTeleportGetCurrent(KZPlayer *player, i64 tag)
	{
		return player->timerService->GetSafeguardTeleport() ? 1 : 0;
	}

	void SgTeleportOnActivate(KZPlayer *player, i64 tag)
	{
		player->timerService->ToggleProSafeguard();
	}

} // namespace

// Регистрирует категорию Misc. Вызов — cs2kz.cpp::Load (Task 15).
void KZMiscMenu_Register()
{
	KZOptNode *cat = KZ::menu::AddCategory("Options - Menu Cat Misc");

	KZ::menu::AddChoice(cat, "Options - Menu Label Mode", &ModeGetChoices, &ModeGetCurrent, &ModeOnPick);
	KZ::menu::SetItemPref(cat, "preferredMode", KZOptStorage::Str, 0, KZ_DEFAULT_MODE);

	KZ::menu::AddChoice(cat, "Options - Menu Label Styles", &StylesGetChoices, &StylesGetCurrent, &StylesOnPick);

	KZ::menu::AddChoice(cat, "Options - Menu Label Pistol", &PistolGetChoices, &PistolGetCurrent, &PistolOnPick);
	KZ::menu::SetItemPref(cat, "preferredPistol", KZOptStorage::Str, 0, "weapon_usp_silencer");

	KZ::menu::AddChoice(cat, "Options - Menu Label Beam", &BeamGetChoices, &BeamGetCurrent, &BeamOnPick);
	KZ::menu::SetItemPref(cat, "desiredBeamType", KZOptStorage::Int, KZBeamService::BEAM_NONE);

	// Границы — наши (код не проверяет offset вообще, см. kz_beamoffset); диапазон с запасом
	// вокруг дефолта (0, 0, 1.75). onEdit — досинк кэша луча на закрытии попапа, см. выше.
	KZ::menu::AddVector(cat, "Options - Menu Label BeamOffset", "beamOffset", KZBeamService::defaultOffset, -64, 64, 0, &BeamOffsetOnEdit);

	// Пункта «Язык» нет (решение владельца 18.09): сервера русскоязычные, а смена языка из
	// меню тянет реконнект либо ручное переоткрытие меню — цена, которой пункт не стоит.
	// Команда !language и преф preferredLanguage остаются рабочими (kz_language.cpp).

	// Пункта «Показывать подсказки» нет: подсказки всегда выключены (см. KZTipService::
	// ShouldPrintTip, kz_tip.cpp) — включать нечего, пункт был бы no-op.

	KZ::menu::AddSize(cat, "Options - Menu Label FOV", "fov", (i32)KZFOVService::GetDefaultFOV(), (i32)KZFOVService::GetMinFOV(),
					  (i32)KZFOVService::GetMaxFOV());
	KZ::menu::SetItemUnit(cat, "");
	// AddSize по умолчанию заводит Float, а реальный потребитель читает и пишет fov через
	// GetPreferenceInt/SetPreferenceInt (kz_fov.h) — та же доктрина, что у Opacity/Scale в
	// hud_prefs.cpp: тип хранения пункта обязан совпадать с типом читателя.
	KZ::menu::SetItemPref(cat, "fov", KZOptStorage::Int, (i32)KZFOVService::GetDefaultFOV());

	// safeguard: два независимых префа, не единый Choice — см. комментарий в шапке файла.
	KZ::menu::AddActionToggle(cat, "Options - Menu Label SafeguardReset", &SgResetGetCurrent, &SgResetOnActivate);
	KZ::menu::SetItemPref(cat, "sgReset", KZOptStorage::Int, 0);
	KZ::menu::AddActionToggle(cat, "Options - Menu Label SafeguardTeleport", &SgTeleportGetCurrent, &SgTeleportOnActivate);
	KZ::menu::SetItemPref(cat, "sgTeleport", KZOptStorage::Int, 0);

	// Пункта "Сравнивать с" нет: команда !comparelevel (kz_timer.cpp, SetCompareTarget) и сам
	// преф preferredCompareType остаются рабочими без изменений.
}
