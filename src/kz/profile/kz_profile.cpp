#include "kz_profile.h"
#include "utils/utils.h" // utils::IsChatColorName — сверка токена цвета чата, пришедшего с платформы
#include "utils/http.h"
#include "utils/json.h"
#include "utils/simplecmds.h"
#include "kz/anticheat/kz_anticheat.h"
#include "kz/language/kz_language.h"
#include "kz/mode/kz_mode.h"
#include "kz/style/kz_style.h"
#include "kz/option/kz_option.h"
#include "kz/replays/cyb_replay_common.h" // MapMode — общий маппинг шорт-нейма режима в api ("kzt"/"ckz"/"vnl")

#include "sdk/recipientfilters.h"
#include "public/networksystem/inetworkmessages.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>

// Имена нужны для подсказки о следующей ступени. Текущее звание приходит из сводки сайта.
static constexpr auto KZ_RANK_COUNT = CybRankSummary::RankCount;

// clang-format off
static_global const char *rankNames[KZ_RANK_COUNT] = {
	"New",      "Beginner-", "Beginner", "Beginner+",
	"Amateur-", "Amateur",   "Amateur+",
	"Casual-",  "Casual",    "Casual+",
	"Regular-", "Regular",   "Regular+",
	"Skilled-", "Skilled",   "Skilled+",
	"Expert-",  "Expert",    "Expert+",
	"Semipro",  "Pro",       "Master",   "Legend",
};

// {lime} — ближайший чат-токен к lightgreen из брифа (такого токена в utils_print нет).
static_global const char *rankColors[KZ_RANK_COUNT] = {
	"{grey}",     "{default}",  "{default}", "{default}",
	"{blue}",     "{blue}",     "{blue}",
	"{lime}",     "{lime}",     "{lime}",
	"{green}",    "{green}",    "{green}",
	"{purple}",   "{purple}",   "{purple}",
	"{orchid}",   "{orchid}",   "{orchid}",
	"{lightred}", "{lightred}", "{red}",     "{gold}",
};

// clang-format on

#define RATING_REFRESH_PERIOD 120.0f // seconds
// Грейс после финиша рана: платформа должна успеть принять и посчитать ран.
#define RATING_RUN_FINISH_DELAY 5.0f // seconds
// Сводка сайта кэшируется на 30 секунд. Повтор после окна кэша нужен, если
// быстрый запрос после финиша получил сводку, сохранённую до пересчёта очков.
#define RATING_RUN_FINISH_CACHE_DELAY 35.0f // seconds
// Ретрай после раннего выхода «не сейчас» (нет аутентификации/режима/стили):
// без сдвига таймера OnPhysicsSimulatePost долбил бы RequestRating каждый тик
// (реплей-боты не аутентифицированы никогда).
#define RATING_RETRY_PERIOD 5.0f // seconds

CConVar<bool> kz_profile_rating_badge_enabled("kz_profile_rating_badge_enabled", FCVAR_NONE, "Whether to show competitive rank in scoreboard.", true);
// Мост режима для GG1 (map chooser): до его релиза команды-приёмника нет,
// эмит тогда молча пропускается по FindConCommand (см. EmitGG1Bridge).
CConVar<bool> kz_gg1_bridge("kz_gg1_bridge", FCVAR_NONE, "Whether to broadcast player mode to GG1 via cyb_gg1_mode server command.", true);

// Персональная приписка у ника («KZ Boss» вместо рангового «[KZT Pro]»). До 21.08.2026 здесь
// лежала таблица steam_id64 → строка, продублированная в контрактах платформы: правка требовала
// релиза форка И редеплоя сайта. Теперь источник истины один — таблица `player_tags` платформы,
// выдаёт приписку владелец из админки, форк её ЧИТАЕТ на аутентификации игрока.
// Дефолт цвета в чате = {yellow}: единственный токен, не занятый ни одним званием
// (в отличие от {gold} — им подсвечен Legend), и именно с ним приписка жила с cyb.115.
#define KZ_PERSONAL_TAG_DEFAULT_CHAT_COLOR "yellow"
// Предел байтов текста приписки. 24 — предел платформы (PLAYER_TAG_MAX_BYTES в контрактах), но
// проверяем СВОЙ буфер: clanTag[32] минус нуль = 31 байт (скобок в формате больше нет,
// см. UpdateClantag). Берём меньшее из двух, чтобы расширение лимита на платформе не начало
// молча резать тег в snprintf.
#define KZ_PERSONAL_TAG_MAX_BYTES 24
// Пауза перед единственным повтором после транзиентного отказа. Пять секунд — чтобы повтор не
// лёг в ту же секунду, что и сбойнувший запрос (сетевой блип на коннекте, перезапуск api), но
// игрок ещё не успел прочитать скорборд.
#define KZ_PERSONAL_TAG_RETRY_DELAY 5.0f

// Тело ручки приписки: {"tag": {...}|null}. `color` (hex для сайта) форку не нужен и не читается.
struct CybPersonalTagPayload
{
	std::string tag;
	std::string chatColor;

	bool FromJson(const Json &json)
	{
		if (!json.Get("tag", this->tag))
		{
			return false;
		}
		// Цвет по контракту обязателен (z.enum + CHECK в БД), так что путь недостижим, но из-за
		// цвета приписку не выкидываем — пустая строка ниже превратится в дефолтный токен.
		// Тишины тут не обещаем: Get на отсутствующем ключе сам пишет варнинг «[JSON] Key
		// `chatColor` does not exist», и это ровно та диагностика, которая нужна.
		if (!json.Get("chatColor", this->chatColor))
		{
			this->chatColor.clear();
		}
		return true;
	}
};

// Санитайз приписки, пришедшей от платформы. Дубль валидации api сознательный: приписка уезжает
// в чат через utils::SayChat, а тот разбирает {токены} УЖЕ ПОСЛЕ подстановки %s — «{red}» в
// приписке перекрасил бы остаток чужого сообщения. Форк не имеет права зависеть от того, что
// валидация api никогда не изменится.
// Возвращает пустую строку = приписку показывать нельзя. Не режем, а отвергаем: срез по байтам
// разрубил бы UTF-8 посередине (кириллица — 2 байта на знак) и отправил бы клиенту битую строку.
static_function std::string CybSanitizePersonalTag(const std::string &raw)
{
	if (raw.empty() || raw.size() > KZ_PERSONAL_TAG_MAX_BYTES)
	{
		return std::string();
	}
	for (char ch : raw)
	{
		unsigned char c = (unsigned char)ch;
		if (c < 0x20 || c == 0x7F || c == '{' || c == '}')
		{
			return std::string();
		}
	}
	// Пробелы по краям невидимы в скорборде и в чате — приписка «  x» выглядела бы съехавшей.
	if (raw.front() == ' ' || raw.back() == ' ')
	{
		return std::string();
	}
	return raw;
}

// Транзиентный отказ ручки приписки: вернуть право на ОДНУ повторную попытку. Терминальные
// ответы (приписки нет, 401/403/404, негодный текст) сюда не приходят — повтор их не изменит.
static_function void CybScheduleTagRetry(u64 steamID64)
{
	KZPlayer *player = g_pKZPlayerManager->SteamIdToPlayer(steamID64);
	if (!player)
	{
		return; // игрок вышел; на реконнекте Reset вернёт полное право на попытку
	}
	KZProfileService *profile = player->profileService;
	if (profile->personalTagRetryUsed)
	{
		return;
	}
	profile->personalTagRetryUsed = true;
	profile->personalTagRequested = false;
	profile->personalTagRetryTime = g_pKZUtils->GetServerGlobals()->realtime + KZ_PERSONAL_TAG_RETRY_DELAY;
}

// Общая рассылка нужна после изменения ранга или пересоздания HUD на старте раунда.
static_global bool s_rankRevealPending = false;
// Время движка сбрасывается при смене карты.
static_global std::chrono::steady_clock::time_point s_nextRankRevealTime = std::chrono::steady_clock::time_point::min();

// Ограничиваем частоту общей рассылки рангов в TAB, чтобы уменьшить мигание.
static constexpr auto RANK_REVEAL_COALESCE_PERIOD = std::chrono::seconds(10);

// «Раскрыть ранги в скорборде». Флаг живёт на клиенте, у сервера его не спросить, поэтому
// шлём по событиям, когда скорборд клиента создаётся или когда цифра в нём поменялась.
static_function void PostRankReveal(IRecipientFilter &filter)
{
	INetworkMessageInternal *netmsg = g_pNetworkMessages->FindNetworkMessagePartial("CCSUsrMsg_ServerRankRevealAll");
	if (!netmsg)
	{
		return;
	}
	CNetMessage *msg = netmsg->AllocateMessage();
	interfaces::pGameEventSystem->PostEventAbstract(0, false, &filter, netmsg, msg, 0);
	delete msg;
}

void KZProfileService::OnGameFrame()
{
	// Рассылаем только при ожидающем обновлении и включённых рангах в TAB.
	if (!s_rankRevealPending || !kz_profile_rating_badge_enabled.Get())
	{
		return;
	}
	const auto now = std::chrono::steady_clock::now();
	if (now < s_nextRankRevealTime)
	{
		return;
	}
	s_rankRevealPending = false;
	s_nextRankRevealTime = now + RANK_REVEAL_COALESCE_PERIOD;
	CBroadcastRecipientFilter filter;
	PostRankReveal(filter);
}

void KZProfileService::OnPlayerActive()
{
	// Первый момент, когда у клиента есть скорборд: заход на сервер И каждая смена карты
	// (ClientActive приходит заново). Адресно ему одному — остальным раскрывать нечего.
	// Страховка на случай, если клиент не готов принять флаг ровно в эту секунду: его
	// собственная запись m_iCompetitiveRankType на первом же CheckTransmit взведёт
	// s_rankRevealPending, и следующая общая рассылка подстрахует адресную.
	// Приписка — страховочный путь. Обычно запрос уходит из OnAuthorized (его при late-load
	// плагина прогоняет по уже аутентифицированным сам PlayerManager::OnLateLoad). Остаётся
	// ранняя ветка того же OnLateLoad — выход по отсутствию g_pNetworkServerService, когда
	// колбэки авторизации не регистрируются вовсе: тогда приписка догонит игрока здесь, на
	// следующей смене карты. Лишние вызовы гасит personalTagRequested.
	if (!this->player->IsFakeClient())
	{
		this->RequestPersonalTag();
	}
	if (!kz_profile_rating_badge_enabled.Get() || this->player->IsFakeClient())
	{
		return;
	}
	CSingleRecipientFilter filter(this->player->GetPlayerSlot());
	PostRankReveal(filter);
}

void KZProfileService::OnRoundStart()
{
	// Рестарт раунда пересобирает клиентский HUD. Ставим раскрытие в общую очередь.
	if (kz_profile_rating_badge_enabled.Get())
	{
		s_rankRevealPending = true;
	}
}

void KZProfileService::OnCheckTransmit()
{
	if (!kz_profile_rating_badge_enabled.Get())
	{
		return;
	}
	for (i32 i = 0; i < MAXPLAYERS + 1; i++)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(i);
		if (player && player->IsInGame())
		{
			player->profileService->UpdateCompetitiveRank();
		}
	}
}

// Сайт и игра получают звание из одной сводки режима.
void KZProfileService::RequestRating()
{
	// Бэкофф ставится ДО ранних выходов: любой выход «не сейчас» = ретрай через
	// RATING_RETRY_PERIOD, успешный путь ниже перепишет на полный период.
	// GetName() в этих ветках не использовать — он аллоцирует (CUtlString+Trim).
	this->timeToNextRatingRefresh = g_pKZUtils->GetServerGlobals()->realtime + RATING_RETRY_PERIOD;
	if (!this->player->IsAuthenticated() || !this->player->IsConnected())
	{
		KZ_LOG_DEBUG(LogChannel::Profile, "Slot %d not authenticated or not connected, cannot request rating.\n",
					 this->player->GetPlayerSlot().Get());
		return;
	}
	const char *apiMode = CybReplayCommon::MapMode(this->player->modeService->GetModeShortName());
	if (apiMode[0] == '\0')
	{
		KZ_LOG_DEBUG(LogChannel::Profile, "Slot %d has non-platform mode '%s', cannot request rating.\n", this->player->GetPlayerSlot().Get(),
					 this->player->modeService->GetModeShortName());
		return;
	}
	u64 steamID64 = this->player->GetSteamId64();
	if (steamID64 == 0)
	{
		KZ_LOG_DEBUG(LogChannel::Profile, "Slot %d has invalid SteamID, cannot request rating.\n", this->player->GetPlayerSlot().Get());
		return;
	}
	if (this->player->styleServices.Count() > 0)
	{
		KZ_LOG_DEBUG(LogChannel::Profile, "Slot %d has styles enabled, skipping rating request.\n", this->player->GetPlayerSlot().Get());
		return;
	}
	this->timeToNextRatingRefresh = g_pKZUtils->GetServerGlobals()->realtime + RATING_REFRESH_PERIOD + RandomFloat(-30.0f, 30.0f);
	std::string apiURL = std::string(KZOptionService::GetOptionStr("cybEmitUrl", ""));
	if (apiURL.empty())
	{
		return; // платформа не сконфигурирована — играем без званий, не отказ
	}
	// Removing trailing slash if present to avoid double slashes in the URL.
	if (apiURL.back() == '/')
	{
		apiURL.pop_back();
	}
	// Один идентификатор на запрос, включая повторный заход и переключение KZT → CKZ → KZT.
	static u64 nextRatingRequestId = 0;
	const u64 requestId = this->ratingRequestId = ++nextRatingRequestId;
	std::string url = apiURL + "/v1/players/" + std::to_string(steamID64) + "/kz/summary";
	HTTP::Request request(HTTP::Method::GET, url);
	request.SetQuery("mode", apiMode);
	std::string modeStr = apiMode;
	KZ_LOG_DEBUG(LogChannel::Profile, "Requesting rating for player %s (%llu) in mode %s.\n", this->player->GetName(), steamID64, apiMode);
	auto onResponse = [steamID64, requestId, modeStr](HTTP::Response response)
	{
		KZPlayer *player = g_pKZPlayerManager->SteamIdToPlayer(steamID64);
		if (!player || player->profileService->ratingRequestId != requestId)
		{
			return;
		}
		if (response.status < 200 || response.status >= 300)
		{
			KZ_LOG_WARN(LogChannel::Profile, "[cyb] rank_fetch_fail steam_id=%llu reason=http_%u\n", steamID64, (unsigned)response.status);
			return;
		}
		auto rating = CybRankSummary::Parse(response.Body().value_or(""));
		if (!rating)
		{
			KZ_LOG_WARN(LogChannel::Profile, "[cyb] rank_fetch_fail steam_id=%llu reason=bad_body\n", steamID64);
			return;
		}
		auto &current = player->profileService->rating;
		if (current && current->index != rating->index)
		{
			KZ_LOG_INFO(LogChannel::Profile, "[cyb] rank_change steam_id=%llu mode=%s rank=%s points=%d\n", steamID64, modeStr.c_str(),
						rating->name.c_str(), rating->points);
		}
		current = std::move(rating);
		player->profileService->UpdateCompetitiveRank();
		player->profileService->UpdateClantag();
	};
	auto onError = [steamID64]() { KZ_LOG_WARN(LogChannel::Profile, "[cyb] rank_fetch_fail steam_id=%llu reason=network\n", steamID64); };
	request.Send(onResponse, onError);
}

void KZProfileService::RefreshRecordPlaytime()
{
	const f32 now = g_pKZUtils->GetServerGlobals()->realtime;
	if (this->recordPlaytimeConfirmed || this->recordPlaytimeRequestId || now < this->nextRecordPlaytimeRefresh
		|| !this->player->IsAuthenticated() || this->player->hasPrime)
	{
		return;
	}

	// Ответ API кэшируется на 60 секунд. Повторяем проверку и в текущей сессии.
	this->nextRecordPlaytimeRefresh = now + 60.0f + RandomFloat(0.0f, 5.0f);
	const u64 steamID = this->player->GetSteamId64();
	std::string url = KZOptionService::GetOptionStr("cybEmitUrl", "");
	if (steamID == 0 || url.empty())
	{
		return;
	}
	if (url.back() == '/')
	{
		url.pop_back();
	}
	url += "/v1/players/" + std::to_string(steamID) + "/playtime";

	static u64 nextRequestId = 0;
	const u64 requestId = this->recordPlaytimeRequestId = ++nextRequestId;
	const CPlayerSlot slot = this->player->GetPlayerSlot();
	auto finish = [slot, steamID, requestId](bool qualifies)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(slot);
		if (!player || player->profileService->recordPlaytimeRequestId != requestId)
		{
			return;
		}
		player->profileService->recordPlaytimeRequestId = 0;
		player->profileService->recordPlaytimeConfirmed =
			qualifies && player->IsAuthenticated() && player->GetSteamId64() == steamID;
	};
	HTTP::Request request(HTTP::Method::GET, url);
	request.Send(
		[finish](HTTP::Response response)
		{
			constexpr u64 requiredSeconds = 50 * 60 * 60;
			u64 totalSeconds = 0;
			finish(response.status == 200 && Json(response.Body().value_or("")).Get("totalSec", totalSeconds)
				   && totalSeconds >= requiredSeconds);
		},
		[finish]() { finish(false); });
}

// The entitlement API serializes endsAt as UTC YYYY-MM-DDTHH:mm:ss.sssZ.
static std::chrono::milliseconds ParseRecordSubscriptionExpiry(const std::string &value)
{
	if (value.size() != 24 || value[19] != '.' || value[23] != 'Z' || value.find_first_not_of("0123456789", 20) != 23)
	{
		return {};
	}
	std::tm utc {};
	if (std::sscanf(value.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &utc.tm_year, &utc.tm_mon, &utc.tm_mday, &utc.tm_hour, &utc.tm_min,
					&utc.tm_sec) != 6)
	{
		return {};
	}
	utc.tm_year -= 1900;
	utc.tm_mon -= 1;
#ifdef _WIN32
	const auto seconds = _mkgmtime(&utc);
#else
	const auto seconds = timegm(&utc);
#endif
	char canonical[20] {};
	if (seconds < 0 || !std::strftime(canonical, sizeof(canonical), "%Y-%m-%dT%H:%M:%S", &utc) || value.compare(0, 19, canonical) != 0)
	{
		return {};
	}
	return std::chrono::seconds(seconds) + std::chrono::milliseconds(std::stoi(value.substr(20, 3)));
}

bool KZProfileService::HasActiveRecordSubscription() const
{
	return this->recordSubscriptionExpiresAt.count() > 0 && std::chrono::steady_clock::now() < this->recordSubscriptionFreshUntil
		&& this->recordSubscriptionExpiresAt
			   > std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch());
}

void KZProfileService::RefreshRecordSubscription()
{
	const auto now = std::chrono::steady_clock::now();
	if (now < this->nextRecordSubscriptionRefresh || !this->player->IsAuthenticated() || this->player->hasPrime)
	{
		return;
	}
	this->nextRecordSubscriptionRefresh = now + std::chrono::seconds(60 + static_cast<int>(RandomFloat(0.0f, 5.0f)));

	const u64 steamID = this->player->GetSteamId64();
	std::string url = KZOptionService::GetOptionStr("cybEmitUrl", "");
	const char *token = KZOptionService::GetOptionStr("cybEmitToken", "");
	if (steamID == 0 || url.empty() || !token || !*token)
	{
		return;
	}
	if (url.back() == '/')
	{
		url.pop_back();
	}
	url += "/ingest/v1/entitlements/" + std::to_string(steamID);

	static u64 nextRequestId = 0;
	const u64 requestId = this->recordSubscriptionRequestId = ++nextRequestId;
	const CPlayerSlot slot = this->player->GetPlayerSlot();
	// Even a stalled request must not keep granting access beyond the refresh window.
	const auto freshUntil = now + std::chrono::seconds(75);
	auto finish = [slot, steamID, requestId, freshUntil](std::chrono::milliseconds expiresAt)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(slot);
		if (!player || player->profileService->recordSubscriptionRequestId != requestId)
		{
			return;
		}
		player->profileService->recordSubscriptionRequestId = 0;
		player->profileService->recordSubscriptionExpiresAt =
			player->IsAuthenticated() && player->GetSteamId64() == steamID ? expiresAt : std::chrono::milliseconds {};
		player->profileService->recordSubscriptionFreshUntil = freshUntil;
	};
	HTTP::Request request(HTTP::Method::GET, url);
	request.SetSensitive();
	request.SetHeader("Authorization", std::string("Bearer ") + token);
	request.Send(
		[finish](HTTP::Response response)
		{
			Json keys;
			std::string expiresAt;
			// no_ads comes from both subscription tiers and is independent of the skinchanger flag.
			if (response.status == 200 && Json(response.Body().value_or("")).Get("keys", keys) && keys.HasValue("no_ads")
				&& keys.Get("no_ads", expiresAt))
			{
				finish(ParseRecordSubscriptionExpiry(expiresAt));
				return;
			}
			finish({});
		},
		[finish]() { finish({}); });
}

void KZProfileService::ReportRecordAccess(bool onConnect)
{
	if (!this->player->IsAuthenticated())
	{
		return;
	}

	const auto now = std::chrono::steady_clock::now();
	const bool allowed = this->player->CanRegisterRecords();
	if (!onConnect && this->lastReportedRecordAccess == allowed && now < this->nextRecordAccessReport)
	{
		return;
	}

	const u64 steamID = this->player->GetSteamId64();
	const char *token = std::getenv("CS2_RECORD_ACCESS_TOKEN");
	if (!token || !*token)
	{
		token = KZOptionService::GetOptionStr("cybEmitToken", "");
	}
	std::string url = KZOptionService::GetOptionStr("cybEmitUrl", "");
	this->lastReportedRecordAccess = allowed;
	this->nextRecordAccessReport = now + std::chrono::seconds(60 + static_cast<int>(RandomFloat(0.0f, 5.0f)));
	if (!steamID || url.empty() || !token || !*token)
	{
		return;
	}
	if (url.back() == '/')
	{
		url.pop_back();
	}
	url += "/ingest/v1/players/" + std::to_string(steamID) + "/record-access-observation";

	static u64 nextReportId = 0;
	const u64 reportId = this->recordAccessReportId = ++nextReportId;
	const auto slot = this->player->GetPlayerSlot();
	const auto observedAt =
		std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	HTTP::Request request(HTTP::Method::POST, url);
	request.SetSensitive();
	request.SetHeader("Authorization", std::string("Bearer ") + token);
	request.SetHeader("Content-Type", "application/json");
	if (const char *serverId = std::getenv("CS2_INSTANCE_ID"); serverId && *serverId)
	{
		request.SetHeader("X-Server-Id", serverId);
	}
	request.SetBody(nlohmann::json{{"allowed", allowed}, {"observedAt", observedAt}}.dump());
	auto retry = [slot, reportId]()
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(slot);
		if (player && player->profileService->recordAccessReportId == reportId)
		{
			player->profileService->nextRecordAccessReport = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		}
	};
	request.Send(
		[retry](HTTP::Response response)
		{
			if (response.status == 0 || response.status == 429 || response.status >= 500)
			{
				retry();
			}
		},
		retry);
}

void KZProfileService::RequestPersonalTag()
{
	// Кэш на сессию: приписку меняет админка, а не игра, и «применится по следующему заходу» —
	// согласованное поведение. Флаг взводится ТОЛЬКО перед реальной отправкой (ниже), поэтому
	// ранний вызов без steamID/без cybEmitUrl попытку не сжигает.
	if (this->personalTagRequested)
	{
		return;
	}
	u64 steamID64 = this->player->GetSteamId64();
	if (steamID64 == 0)
	{
		return; // ещё не аутентифицирован (или бот) — придём из OnPlayerActive/позднего auth
	}
	std::string apiURL = std::string(KZOptionService::GetOptionStr("cybEmitUrl", ""));
	if (apiURL.empty())
	{
		return; // платформа не сконфигурирована — играем без приписок, это не отказ
	}
	if (apiURL.back() == '/')
	{
		apiURL.pop_back();
	}
	this->personalTagRequested = true;

	// Гард ручки — ServerTokenGuard, как у отчёта курсов и рекордов: актора-админа тут нет,
	// приписку за игрока спрашивает сервер.
	std::string url = apiURL + "/ingest/v1/players/" + std::to_string(steamID64) + "/tag";
	HTTP::Request request(HTTP::Method::GET, url);
	const char *token = KZOptionService::GetOptionStr("cybEmitToken", "");
	if (token && token[0] != '\0')
	{
		request.SetHeader("Authorization", std::string("Bearer ") + token);
	}

	auto onResponse = [steamID64](HTTP::Response response)
	{
		if (response.status < 200 || response.status >= 300)
		{
			KZ_LOG_WARN(LogChannel::Profile, "[cyb] player_tag_fetch_fail steam_id=%llu reason=http_%u\n", steamID64, (unsigned)response.status);
			// 5xx и 429 — api живой, но сейчас не может: даём один повтор. 401/403/404 и прочие
			// 4xx терминальны — это конфиг сервера или отсутствие записи, повтор их не изменит.
			if (response.status >= 500 || response.status == 429)
			{
				CybScheduleTagRetry(steamID64);
			}
			return;
		}
		// Адресуем по steamID, а не по слоту: игрок мог выйти, пока летел запрос, а слот —
		// достаться другому (тот же гард, что у запроса очков).
		KZPlayer *player = g_pKZPlayerManager->SteamIdToPlayer(steamID64);
		if (player == nullptr)
		{
			return;
		}
		// Битое/пустое тело при 2xx — почти всегда обрыв или прокси на пути, а не наш контракт:
		// поэтому bad_body тоже транзиентный и получает тот же один повтор.
		std::string body = response.Body().value_or("");
		if (body.empty())
		{
			KZ_LOG_WARN(LogChannel::Profile, "[cyb] player_tag_fetch_fail steam_id=%llu reason=bad_body\n", steamID64);
			CybScheduleTagRetry(steamID64);
			return;
		}
		Json json(body);
		Json tagJson;
		if (!json.IsValid() || !json.Get("tag", tagJson))
		{
			KZ_LOG_WARN(LogChannel::Profile, "[cyb] player_tag_fetch_fail steam_id=%llu reason=bad_body\n", steamID64);
			CybScheduleTagRetry(steamID64);
			return;
		}
		// tag: object|null. Decode(std::optional) — единственный путь разобрать null без варнинга
		// в лог на КАЖДОГО игрока: приписки нет почти ни у кого, это штатный ответ.
		std::optional<CybPersonalTagPayload> payload;
		if (!tagJson.Decode(payload))
		{
			KZ_LOG_WARN(LogChannel::Profile, "[cyb] player_tag_fetch_fail steam_id=%llu reason=bad_body\n", steamID64);
			CybScheduleTagRetry(steamID64);
			return;
		}
		if (!payload.has_value())
		{
			return; // приписки у игрока нет — рисуем ранговый тег, как раньше
		}
		std::string tag = CybSanitizePersonalTag(payload->tag);
		if (tag.empty())
		{
			// Терминально: ответ пришёл целым, приписка в нём негодна — повтор вернёт то же самое.
			KZ_LOG_WARN(LogChannel::Profile, "[cyb] player_tag_fetch_fail steam_id=%llu reason=bad_tag_text\n", steamID64);
			return;
		}
		// Токен цвета — только из закрытого списка движка; чужое имя молча заменяем дефолтом,
		// иначе «{fuchsia}» уехало бы в чат как видимый текст.
		const char *chatColor = utils::IsChatColorName(payload->chatColor.c_str()) ? payload->chatColor.c_str() : KZ_PERSONAL_TAG_DEFAULT_CHAT_COLOR;
		V_strncpy(player->profileService->personalTag, tag.c_str(), sizeof(player->profileService->personalTag));
		V_strncpy(player->profileService->personalTagChatColor, chatColor, sizeof(player->profileService->personalTagChatColor));
		KZ_LOG_DEBUG(LogChannel::Profile, "[cyb] player_tag steam_id=%llu tag=%s color=%s\n", steamID64, tag.c_str(), chatColor);
		player->profileService->UpdateClantag();
	};
	auto onError = [steamID64]()
	{
		KZ_LOG_WARN(LogChannel::Profile, "[cyb] player_tag_fetch_fail steam_id=%llu reason=network\n", steamID64);
		CybScheduleTagRetry(steamID64);
	};
	request.Send(onResponse, onError);
}

bool KZProfileService::CanDisplayRank()
{
	// Haven't obtained the rating yet.
	if (!this->rating)
	{
		return false;
	}
	// No rank if styles are enabled.
	if (this->player->styleServices.Count() > 0)
	{
		return false;
	}
	// No rank if player is banned.
	if (this->player->anticheatService->isBanned)
	{
		return false;
	}
	return CybReplayCommon::MapMode(this->player->modeService->GetModeShortName())[0] != '\0';
}

i32 KZProfileService::GetCurrentRankIndex()
{
	return this->CanDisplayRank() ? this->rating->index : -1;
}

void KZProfileService::OnRunFinished()
{
	const f32 now = g_pKZUtils->GetServerGlobals()->realtime;
	const f32 refreshAt = now + RATING_RUN_FINISH_DELAY;
	if (this->timeToNextRatingRefresh > refreshAt)
	{
		this->timeToNextRatingRefresh = refreshAt;
	}
	this->postFinishRatingRefresh = now + RATING_RUN_FINISH_CACHE_DELAY;
}

void KZProfileService::EmitGG1Bridge()
{
	if (!kz_gg1_bridge.Get())
	{
		return;
	}
	// Живой в сессии игрок. IsInGame (signon == FULL) отсекает ранний OnAuthorized —
	// Steam обычно подтверждает тикет, пока клиент ещё качает карту; такой эмит GG1
	// не нужен, мост уйдёт из OnPlayerActive. Но дисконнект IsInGame НЕ ловит (клиент
	// остаётся в SIGNONSTATE_FULL до конца) — его отсекает состояние контроллера,
	// тот же паттерн, что в UpdateClantag.
	if (!this->player->IsInGame() || !this->player->GetController()
		|| this->player->GetController()->m_iConnected() != PlayerConnectedState::PlayerConnected)
	{
		return;
	}
	u64 steamID64 = this->player->GetSteamId64();
	if (steamID64 == 0)
	{
		return;
	}
	const char *apiMode = CybReplayCommon::MapMode(this->player->modeService->GetModeShortName());
	if (apiMode[0] == '\0')
	{
		return;
	}
	// Приёмник — GG1 (CSSharp), появится отдельным релизом (задача D1). Пока команда
	// не зарегистрирована, эмит пропускаем: слепой ServerCommand печатал бы
	// "Unknown command" в консоль на каждый заход/смену режима.
	if (!g_pCVar || !g_pCVar->FindConCommand("cyb_gg1_mode").IsValidRef())
	{
		KZ_LOG_DEBUG(LogChannel::Profile, "cyb_gg1_mode is not registered, skipping GG1 bridge emit.\n");
		return;
	}
	char cmd[64];
	V_snprintf(cmd, sizeof(cmd), "cyb_gg1_mode %llu %s", steamID64, apiMode);
	interfaces::pEngine->ServerCommand(cmd);
}

void KZProfileService::PrintRank()
{
	const char *apiMode = CybReplayCommon::MapMode(this->player->modeService->GetModeShortName());
	if (apiMode[0] == '\0')
	{
		this->player->languageService->PrintChat(true, false, "Rank - Not Available (Mode)");
		return;
	}
	if (this->player->styleServices.Count() > 0)
	{
		this->player->languageService->PrintChat(true, false, "Rank - Disabled (Styles)");
		return;
	}
	i32 rank = this->GetCurrentRankIndex();
	if (rank < 0)
	{
		this->player->languageService->PrintChat(true, false, "Rank - Not Loaded");
		return;
	}
	if (rank >= KZ_RANK_COUNT - 1)
	{
		this->player->languageService->PrintChat(true, false, "Rank - Info (Max)", rankColors[rank], this->rating->name.c_str(), this->rating->points);
		return;
	}
	if (!this->rating->nextPoints)
	{
		this->player->languageService->PrintChat(true, false, "Rank - Not Loaded");
		return;
	}
	this->player->languageService->PrintChat(true, false, "Rank - Info", rankColors[rank], this->rating->name.c_str(), this->rating->points,
											 *this->rating->nextPoints - this->rating->points, rankColors[rank + 1], rankNames[rank + 1]);
}

void KZProfileService::UpdateClantag()
{
	if (!this->player->IsConnected()
		|| (this->player->GetController() && this->player->GetController()->m_iConnected() != PlayerConnectedState::PlayerConnected))
	{
		if (this->player->GetController() && V_strlen(this->player->GetController()->m_szClan().String()) > 0)
		{
			this->SetClantag("");
		}
		return;
	}
	// Персональная приписка перекрывает ранговый тег: она не зависит ни от очков, ни от режима,
	// ни от стилей — то есть переживает все три события, по которым тег перерисовывается.
	// Проверка стоит ДО GetCurrentRankIndex: иначе очередной ответ платформы об очках затирал бы
	// приписку.
	//
	// СКОБКИ НЕ СТАВИМ (24.09.2026): апдейт CS2 25470087 добавил показ клан-тегов «в штатном
	// режиме», и клиент теперь оборачивает тег в скобки сам. Наши поверх давали «[[KZ Boss]]»
	// в таблице — ровно это и было видно 23.09. Апстрим пришёл к тому же в cab9b5e.
	// В ЧАТЕ скобки остаются: их ставит GetPrefix своей строкой, clanTag там не участвует.
	// Цвет в скорборде не применяем — движок цвет клан-тега (m_szClan) не передаёт вовсе.
	if (this->personalTag[0] != '\0')
	{
		V_snprintf(this->clanTag, sizeof(this->clanTag), "%s", this->personalTag);
		this->SetClantag(this->clanTag);
		return;
	}
	i32 rank = this->GetCurrentRankIndex();
	if (rank >= 0)
	{
		V_snprintf(this->clanTag, sizeof(this->clanTag), "%s %s", this->player->modeService->GetModeShortName(), this->rating->name.c_str());
	}
	else
	{
		V_snprintf(this->clanTag, sizeof(this->clanTag), "%s%s", this->player->modeService->GetModeShortName(),
				   this->player->styleServices.Count() > 0 ? "*" : "");
	}

	if (this->clanTag[0] == '\0')
	{
		return;
	}
	this->SetClantag(this->clanTag);
}

void KZProfileService::OnPhysicsSimulatePost()
{
	this->RefreshRecordPlaytime();
	this->RefreshRecordSubscription();
	this->ReportRecordAccess();
	// Персональная приписка не ждёт очков: ставим, как только контроллер игрока готов её принять
	// (UpdateClantag сам отсеет ещё не подключённого — тогда пробуем на следующем тике).
	// Проверка — сравнение байта, без аллокаций и без сети: она крутится на каждом тике.
	if (!this->clantagOverrideApplied && this->personalTag[0] != '\0')
	{
		this->UpdateClantag();
		this->clantagOverrideApplied = this->clanTag[0] != '\0';
	}
	// Отложенный повтор после транзиентного отказа. Такт — этот же, в котором уже живёт
	// RequestRating: своего таймера сущность не заводит, а проверка — сравнение float, без
	// аллокаций. timeToNextRatingRefresh переиспользовать нельзя: его сдвигают смена режима и
	// финиш рана, а приписке нужен ровно один отложенный выстрел, не привязанный к очкам.
	if (this->personalTagRetryTime > 0.0f && g_pKZUtils->GetServerGlobals()->realtime >= this->personalTagRetryTime)
	{
		this->personalTagRetryTime = 0.0f;
		this->RequestPersonalTag();
	}
	const f32 now = g_pKZUtils->GetServerGlobals()->realtime;
	const bool finishRefreshDue = this->postFinishRatingRefresh > 0.0f && now >= this->postFinishRatingRefresh;
	if (finishRefreshDue)
	{
		this->postFinishRatingRefresh = 0.0f;
	}
	if (finishRefreshDue || now >= this->timeToNextRatingRefresh)
	{
		this->RequestRating();
	}

	// Движок ЗАТИРАЕТ m_szClan стим-тегом игрока, как только доедут данные персоны от GC
	// (причина от апстрима, cab9b5e). Поэтому одной записи мало: у кого стим-тега нет, поле
	// становится пустым, и в таблице не видно ничего — ровно это и наблюдалось 23.09 у игрока
	// без персональной приписки при живом ранге (в чате префикс был, в скорборде пусто).
	// Сравниваем и переставляем; расхождения нет — не трогаем, чтобы не дёргать сеть впустую.
	CCSPlayerController *controller = this->player->GetController();
	if (this->clanTag[0] != '\0' && controller && controller->m_iConnected() == PlayerConnectedState::PlayerConnected
		&& !KZ_STREQ(controller->m_szClan().String(), this->clanTag))
	{
		this->player->SetClan(this->clanTag);
	}
}

void KZProfileService::UpdateCompetitiveRank()
{
	if (!this->player->IsInGame() || !kz_profile_rating_badge_enabled.GetBool() || !this->player->GetController())
	{
		return;
	}
	// Цифра в скорборде = платформенные NUB-очки режима.
	i32 rating = this->CanDisplayRank() ? this->rating->points : 0;
	CCSPlayerController *controller = this->player->GetController();
	// Пишем ТОЛЬКО по разнице (идиома kz_fov.cpp): SCHEMA-сеттер безусловно зовёт
	// NetworkStateChanged, а метод крутится на КАЖДОМ CheckTransmit — апстрим помечал
	// контроллеры всех игроков грязными 128 раз в секунду одним и тем же значением.
	if (controller->m_iCompetitiveRankType() != 11)
	{
		controller->m_iCompetitiveRankType(11);
		s_rankRevealPending = true;
	}
	if (controller->m_iCompetitiveRanking() != rating)
	{
		controller->m_iCompetitiveRanking(rating);
		s_rankRevealPending = true;
	}
}

std::string KZProfileService::GetPrefix(bool colors)
{
	if (this->clanTag[0] == '\0')
	{
		this->UpdateClantag();
	}
	// Персональная приписка и в чате персональная, не ранговая — единственный вызыватель
	// (say-хук в kz_misc.cpp) собирает именно чат-строку; !rank/PrintRank в GetPrefix не ходят,
	// им ранговые цвета/имя нужны напрямую, так что раскраска рангов там не затронута.
	// ЗДЕСЬ и применяется chatColor с платформы: это единственная поверхность приписки, которую
	// движок красит. Токен уже сверен со списком движка при разборе ответа, а сама приписка
	// прошла санитайз — фигурных скобок в ней нет, чужое сообщение перекрасить нечем.
	if (this->personalTag[0] != '\0')
	{
		const char *chatColor = this->personalTagChatColor[0] != '\0' ? this->personalTagChatColor : KZ_PERSONAL_TAG_DEFAULT_CHAT_COLOR;
		if (!colors)
		{
			return std::string("[") + this->personalTag + "]";
		}
		return std::string("{") + chatColor + "}[" + this->personalTag + "]{default}";
	}
	i32 rank = this->GetCurrentRankIndex();
	if (rank >= 0)
	{
		return std::string(colors ? rankColors[rank] : "") + "[" + this->player->modeService->GetModeShortName() + " " + this->rating->name
			   + (colors ? "]{default}" : "]");
	}
	else
	{
		return std::string(colors ? "{default}[" : "[") + this->player->modeService->GetModeShortName()
			   + (this->player->styleServices.Count() > 0 ? "*" : "") + (colors ? "]{default}" : "]");
	}
}

SCMD(kz_rank, SCFL_PLAYER | SCFL_HELP)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	player->profileService->PrintRank();
	return true;
}
