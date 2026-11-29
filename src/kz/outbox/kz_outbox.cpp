#include "kz/style/style_key.h"
#include "kz_outbox.h"

#include "utils/utils.h"
#include "utils/http.h"
#include "utils/ctimer.h"
#include "utils/async_file_io.h"
#include "utils/json.h"
#include "utils/uuid.h"
#include "kz/option/kz_option.h"
#include "kz/db/kz_db.h"
#include "kz/db/queries/times.h"
#include "kz/timer/submission.h"
#include "kz/replays/kz_replay.h"
#include "kz/lead/kz_lead.h" // OnReplayUploaded — путь дельты к PB/AWR устарел после аплоада
#include "kz/analytics/source_identity.h"

#include "vendor/sql_mm/src/public/sql_mm.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <memory>
#include <unordered_set>

#define KZ_OUTBOX_DIR(suffix) (KZ::bhop::Enabled() ? "addons/cs2kz/data/bhop-outbox" suffix : "cyb_outbox" suffix)

// Ретраер не трогает файлы моложе 30 с — их ещё пытается доставить онлайн-путь.
static_global constexpr f64 KZ_OUTBOX_TICK_INTERVAL = 60.0;
static_global constexpr i64 KZ_OUTBOX_MIN_AGE_SECONDS = 30;
// За тик обрабатываем не больше стольких файлов — не душим кадр отправками.
static_global constexpr u32 KZ_OUTBOX_MAX_PER_TICK = 20;
// ...и просматриваем не больше стольких записей каталога: сам скан (directory_iterator +
// last_write_time на файл) тоже идёт в игровом потоке, а после недельного обрыва в
// очереди могут лежать тысячи файлов — обрываем итерацию, хвост дойдёт следующими тиками.
static_global constexpr u32 KZ_OUTBOX_MAX_SCAN_PER_TICK = 200;

// Имена файлов, по которым отправка уже идёт (HTTP в полёте / транзакция БД /
// чтение реплея). Ретраер такие пропускает — защита от двойной отправки между тиками.
static_global std::unordered_set<std::string> g_outboxInFlight;

// ---------------------------------------------------------------------------
// Пути и файлы очереди
// ---------------------------------------------------------------------------

// Путь файла очереди относительно csgo/ (такой ждут utils::*File-хелперы).
static_function std::string QueueRelPath(const std::string &name)
{
	return std::string(KZ_OUTBOX_DIR("/")) + name;
}

static_function void QueueAbsPath(char *buf, int bufLen, const char *relDir)
{
	V_snprintf(buf, bufLen, "%s/csgo/%s", Plat_GetGameDirectory(), relDir);
}

static_function bool QueueFileExists(const std::string &name)
{
	char absPath[1024];
	QueueAbsPath(absPath, sizeof(absPath), QueueRelPath(name).c_str());
	std::error_code ec;
	return std::filesystem::exists(absPath, ec);
}

static_function bool WriteQueueFile(const std::string &name, const std::string &content)
{
	std::vector<char> buffer(content.begin(), content.end());
	// WriteBufferToFile пишет атомарно (tmp + rename) и сам создаёт каталог.
	if (!utils::WriteBufferToFile(QueueRelPath(name).c_str(), buffer))
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] enqueue failed file=%s reason=write_failed\n", name.c_str());
		return false;
	}
	return true;
}

// Сток подтверждён или признан ненужным — снимаем write-ahead файл.
// verb: "flush" (доставлено) либо "drop" (доставка не нужна/невозможна).
static_function void FinishQueueFile(const char *verb, const char *kind, const std::string &runUuid, const std::string &name, const char *reason)
{
	if (!QueueFileExists(name))
	{
		return;
	}
	utils::RemoveFile(QueueRelPath(name).c_str());
	KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] %s kind=%s run=%s reason=%s\n", verb, kind, runUuid.c_str(), reason);
}

// Ответ api 4xx — платформа отвергла навсегда, ретраи бессмысленны: в dead/ на разбор руками.
static_function void MoveToDead(const char *kind, const std::string &runUuid, const std::string &name, const char *reason, u32 status)
{
	if (!utils::RenameFile(QueueRelPath(name).c_str(), (std::string(KZ_OUTBOX_DIR("/dead/")) + name).c_str()))
	{
		// Каталог dead/ кто-то снёс на живом сервере — файл остаётся в очереди, увидим по логу.
		KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] dead-move failed file=%s\n", name.c_str());
		return;
	}
	KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] drop kind=%s run=%s reason=%s status=%u dest=dead\n", kind, runUuid.c_str(), reason, status);
}

static_function bool HasSuffix(const std::string &s, const char *suffix)
{
	size_t sufLen = strlen(suffix);
	return s.size() >= sufLen && s.compare(s.size() - sufLen, sufLen, suffix) == 0;
}

// ---------------------------------------------------------------------------
// Общие HTTP-мелочи (тот же конфиг, что у cyb_emitter/cyb_records)
// ---------------------------------------------------------------------------

// Полный URL эндпоинта api; пустая строка = платформа не сконфигурирована.
static_function std::string ApiUrl(const char *path)
{
	const char *url = KZOptionService::GetOptionStr("cybEmitUrl", "");
	if (!url || url[0] == '\0')
	{
		return "";
	}
	std::string fullUrl = url;
	if (!fullUrl.empty() && fullUrl.back() == '/')
	{
		fullUrl.pop_back();
	}
	fullUrl += path;
	return fullUrl;
}

static_function void SetAuthHeader(HTTP::Request &req)
{
	const char *token = KZOptionService::GetOptionStr("cybEmitToken", "");
	if (token && token[0] != '\0')
	{
		req.SetHeader("Authorization", std::string("Bearer ") + token);
	}
}

// ---------------------------------------------------------------------------
// Сериализация .replay.meta
// ---------------------------------------------------------------------------

static_function std::string SerializeReplayMeta(const KZOutboxService::ReplayMeta &meta)
{
	Json json;
	json.Set("runUuid", meta.runUuid);
	json.Set("replayUuid", meta.replayUuid);
	json.Set("steamId64", meta.steamId64);
	json.Set("map", meta.map);
	json.Set("course", (u64)meta.course);
	json.Set("mode", meta.mode);
	json.Set("type", std::string("pb"));
	json.Set("style", meta.style);
	json.Set("isServerRecord", meta.isServerRecord);
	json.Set("uploadPb", meta.uploadPb);
	json.Set("uploadPro", meta.uploadPro);
	json.Set("unconfirmed_pb", meta.unconfirmedPb);
	json.Set("timeMs", meta.timeMs);
	json.Set("replayPath", meta.replayPath);
	return json.ToString();
}

static_function bool ParseReplayMeta(const std::string &content, KZOutboxService::ReplayMeta &out)
{
	Json json(content);
	if (!json.IsValid())
	{
		return false;
	}
	u64 course = 0;
	// clang-format off
	bool ok = json.Get("runUuid", out.runUuid)
		&& json.Get("replayUuid", out.replayUuid)
		&& json.Get("steamId64", out.steamId64)
		&& json.Get("map", out.map)
		&& json.Get("course", course)
		&& json.Get("mode", out.mode)
		&& json.Get("isServerRecord", out.isServerRecord)
		&& json.Get("unconfirmed_pb", out.unconfirmedPb)
		&& json.Get("timeMs", out.timeMs)
		&& json.Get("replayPath", out.replayPath);
	// clang-format on
	out.course = (i32)course;
	// Необязательные (меты сборок до pbpro их не пишут): отсутствие оставляет дефолты структуры.
	json.Get("style", out.style);
	json.Get("uploadPb", out.uploadPb);
	json.Get("uploadPro", out.uploadPro);
	return ok;
}

static_function std::string SerializePartialMeta(const KZOutboxService::PartialMeta &meta)
{
	Json json;
	json.Set("op", meta.op);
	json.Set("partialId", meta.partialId);
	json.Set("steamId64", meta.steamId64);
	json.Set("map", meta.map);
	json.Set("course", (u64)meta.course);
	json.Set("mode", meta.mode);
	json.Set("styles", meta.styles);
	json.Set("path", meta.path);
	return json.ToString();
}

static_function bool ParsePartialMeta(const std::string &content, KZOutboxService::PartialMeta &out)
{
	Json json(content);
	if (!json.IsValid())
	{
		return false;
	}
	u64 course = 0;
	// clang-format off
	bool ok = json.Get("op", out.op)
		&& json.Get("partialId", out.partialId)
		&& json.Get("steamId64", out.steamId64)
		&& json.Get("map", out.map)
		&& json.Get("course", course)
		&& json.Get("mode", out.mode)
		&& json.Get("styles", out.styles)
		&& json.Get("path", out.path);
	// clang-format on
	out.course = (i32)course;
	return ok && (out.op == "put" || out.op == "delete");
}

// Лежит ли в файле намерения ВСЁ ЕЩЁ то, что мы отправляли. Пока летел запрос, намерение могли
// перезаписать (put → delete после финиша, put → новый put после повторного выхода) — ответ на
// старый запрос его не касается: ни квитанция, ни перенос в dead/.
static_function bool PartialIntentIsCurrent(const std::string &stem, const KZOutboxService::PartialMeta &sent)
{
	std::string name = stem + ".partial.meta";
	std::vector<char> buffer;
	if (!QueueFileExists(name) || !utils::ReadBufferFromFile(QueueRelPath(name).c_str(), buffer))
	{
		return false;
	}
	KZOutboxService::PartialMeta current;
	if (ParsePartialMeta(std::string(buffer.begin(), buffer.end()), current) && (current.op != sent.op || current.partialId != sent.partialId))
	{
		KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] partial ack skipped key=%s op=%s partial=%s reason=superseded\n", stem.c_str(),
					sent.op.c_str(), sent.partialId.c_str());
		return false;
	}
	return true;
}

// Квитанция куска: снимаем файл намерения, только если в нём всё ещё ТО ЖЕ намерение.
static_function void FinishPartialIfSame(const std::string &stem, const KZOutboxService::PartialMeta &sent, const char *verb, const char *reason)
{
	if (!PartialIntentIsCurrent(stem, sent))
	{
		return;
	}
	utils::RemoveFile(QueueRelPath(stem + ".partial.meta").c_str());
	KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] %s kind=partial key=%s op=%s partial=%s reason=%s\n", verb, stem.c_str(), sent.op.c_str(),
				sent.partialId.c_str(), reason);
}

// Одна запись из GET /ingest/v1/kz/records (тот же контракт, что читает cyb_records в kz_timer.cpp).
struct PlatformRecordJson
{
	f64 course {};
	std::string mode;
	std::optional<f64> pbTimeMs;
	std::optional<f64> wrTimeMs;

	bool FromJson(const Json &json)
	{
		// pb/wr опциональны: у записи может быть только одно из двух.
		return json.Get("course", this->course) && json.Get("mode", this->mode) && json.Get("pbTimeMs", this->pbTimeMs)
			   && json.Get("wrTimeMs", this->wrTimeMs);
	}
};

// ---------------------------------------------------------------------------
// Init
// ---------------------------------------------------------------------------

void KZOutboxService::Init()
{
	char absPath[1024];
	QueueAbsPath(absPath, sizeof(absPath), KZ_OUTBOX_DIR("/dead"));
	std::error_code ec;
	// Создаёт и родительский cyb_outbox/.
	std::filesystem::create_directories(absPath, ec);
	if (ec)
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] init failed reason=create_dir path=%s error=%s\n", absPath, ec.message().c_str());
	}
	StartTimer(KZOutboxService::Tick, KZ_OUTBOX_TICK_INTERVAL, true, true);
}

// ---------------------------------------------------------------------------
// Write-ahead
// ---------------------------------------------------------------------------

void KZOutboxService::EnqueueEvent(const std::string &runUuid, const std::string &body)
{
	if (WriteQueueFile(runUuid + ".event.json", body))
	{
		KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] enqueue kind=event run=%s\n", runUuid.c_str());
	}
}

void KZOutboxService::EnqueueTimeInsert(const std::string &ackUuid, const std::string &insertUuid, u64 steamID64, u32 courseID, i32 modeID, f64 time,
										u64 teleports, u64 styleIDs, const std::string &metadata)
{
	// Тот же рендер, что в save_time.cpp: единый шаблон sql_times_insert (queries/times.h).
	char query[2048];
	V_snprintf(query, sizeof(query), sql_times_insert, insertUuid.c_str(), steamID64, courseID, modeID, styleIDs, time, teleports, metadata.c_str());

	// IGNORE-семантика: Times.ID — PRIMARY KEY, повторная вставка при ретрае
	// (или после ретрая, догнанного онлайн-путём) должна быть безвредной.
	std::string q = query;
	size_t pos = q.find("INSERT INTO");
	if (pos == std::string::npos)
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] enqueue failed kind=sql run=%s reason=render_failed\n", ackUuid.c_str());
		return;
	}
	bool mysql = KZDatabaseService::GetDatabaseType() == KZ::Database::DatabaseType::MySQL;
	q.replace(pos, strlen("INSERT INTO"), mysql ? "INSERT IGNORE INTO" : "INSERT OR IGNORE INTO");

	if (WriteQueueFile(ackUuid + ".sql", q))
	{
		KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] enqueue kind=sql run=%s insert_uuid=%s\n", ackUuid.c_str(), insertUuid.c_str());
	}
}

void KZOutboxService::RewriteTimeInsert(const std::string &ackUuid, const std::string &insertUuid, u64 steamID64, u32 courseID, i32 modeID, f64 time,
										u64 teleports, u64 styleIDs, const std::string &metadata)
{
	std::string name = ackUuid + ".sql";
	if (!QueueFileExists(name))
	{
		return; // вставка уже прошла и квитирована — её UUID переименует UpdateRunUUID
	}
	if (g_outboxInFlight.count(name))
	{
		// Ретраер прямо сейчас исполняет старый вариант — перезапись под гонку только
		// запутает. Успех: файл удалит квитанция, а строку localUUID переименует
		// UpdateRunUUID (он поставлен в очередь соединения ПОЗЖЕ этой вставки и
		// исполнится после неё). Отказ: файл со старым UUID останется до следующего
		// тика — остаточный кейс «строка под localUUID» (ран не теряется), виден по логу.
		KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] rewrite skipped kind=sql run=%s reason=in_flight insert_uuid=%s\n", ackUuid.c_str(),
					insertUuid.c_str());
		return;
	}
	EnqueueTimeInsert(ackUuid, insertUuid, steamID64, courseID, modeID, time, teleports, styleIDs, metadata);
	KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] update kind=sql run=%s insert_uuid=%s reason=late_api_uuid\n", ackUuid.c_str(),
				insertUuid.c_str());
}

void KZOutboxService::EnqueueReplayMeta(const ReplayMeta &meta)
{
	if (WriteQueueFile(meta.runUuid + ".replay.meta", SerializeReplayMeta(meta)))
	{
		KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] enqueue kind=replay run=%s unconfirmed_pb=%d server_record=%d\n", meta.runUuid.c_str(),
					(int)meta.unconfirmedPb, (int)meta.isServerRecord);
	}
}

void KZOutboxService::EnqueuePartial(const std::string &stem, const PartialMeta &meta)
{
	if (WriteQueueFile(stem + ".partial.meta", SerializePartialMeta(meta)))
	{
		KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] enqueue kind=partial key=%s op=%s partial=%s\n", stem.c_str(), meta.op.c_str(),
					meta.partialId.c_str());
	}
}

// ---------------------------------------------------------------------------
// Подтверждения
// ---------------------------------------------------------------------------

void KZOutboxService::AckEvent(const std::string &runUuid, const char *reason)
{
	FinishQueueFile("flush", "event", runUuid, runUuid + ".event.json", reason);
}

void KZOutboxService::AckSql(const std::string &runUuid, const char *reason)
{
	FinishQueueFile("flush", "sql", runUuid, runUuid + ".sql", reason);
}

void KZOutboxService::AckReplay(const std::string &runUuid, const char *reason)
{
	FinishQueueFile("flush", "replay", runUuid, runUuid + ".replay.meta", reason);
}

void KZOutboxService::DropReplay(const std::string &runUuid, const char *reason)
{
	FinishQueueFile("drop", "replay", runUuid, runUuid + ".replay.meta", reason);
}

void KZOutboxService::UpdateReplayMetaUuid(const std::string &runUuid, const std::string &newReplayUuid)
{
	std::string name = runUuid + ".replay.meta";
	if (!QueueFileExists(name))
	{
		return; // мета уже квитирована (или не писалась) — обновлять нечего
	}
	std::vector<char> buffer;
	if (!utils::ReadBufferFromFile(QueueRelPath(name).c_str(), buffer))
	{
		return;
	}
	ReplayMeta meta;
	if (!ParseReplayMeta(std::string(buffer.begin(), buffer.end()), meta))
	{
		MoveToDead("replay", runUuid, name, "bad_meta", 0);
		return;
	}
	meta.replayUuid = newReplayUuid;
	meta.replayPath = std::string(KZ_REPLAY_FILE("/")) + newReplayUuid + ".replay";
	EnqueueReplayMeta(meta); // перезапись содержимого; имя файла (runUuid) не меняется
	KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] update kind=replay run=%s replay_uuid=%s reason=late_api_uuid\n", runUuid.c_str(),
				newReplayUuid.c_str());
}

// ---------------------------------------------------------------------------
// Отправка: событие ingest
// ---------------------------------------------------------------------------

void KZOutboxService::SendEvent(const std::string &runUuid, const std::string &body)
{
	if (!KZOptionService::GetOptionInt("cybStyledRecords", 0))
	{
		const auto payload = nlohmann::json::parse(body, nullptr, false);
		if (!payload.is_object() || !payload.contains("events") || !payload["events"].is_array())
		{
			return;
		}
		for (const auto &event : payload["events"])
		{
			if (event.is_object() && event.contains("type") && event["type"] == "kz.run_finished" && event.contains("data")
				&& event["data"].contains("styles") && !event["data"]["styles"].empty())
			{
				return;
			}
		}
	}
	std::string fileName = runUuid + ".event.json";
	std::string url = ApiUrl("/ingest/v1/events");
	if (url.empty())
	{
		return; // платформа не сконфигурирована — файл остаётся до TTL
	}
	g_outboxInFlight.insert(fileName);

	HTTP::Request req(HTTP::Method::POST, url);
	req.SetHeader("Content-Type", "application/json");
	SetAuthHeader(req);
	const std::string headerServerId = KZ::analytics::MovementSourceHeader(body);
	if (KZ::analytics::ValidSourceServerId(headerServerId))
	{
		req.SetHeader("X-Server-Id", headerServerId);
	}
	req.SetBody(body);

	// clang-format off
	req.Send(
		[runUuid, fileName](HTTP::Response resp)
		{
			g_outboxInFlight.erase(fileName);
			if (resp.status >= 200 && resp.status < 300)
			{
				AckEvent(runUuid, "ingest_2xx");
			}
			else if (resp.status >= 400 && resp.status < 500)
			{
				MoveToDead("event", runUuid, fileName, "rejected", resp.status);
			}
			else
			{
				// 5xx и прочее — временное, остаёмся в очереди
				KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] event send HTTP %u run=%s (stays queued)\n", (unsigned)resp.status, runUuid.c_str());
			}
		},
		[runUuid, fileName]()
		{
			g_outboxInFlight.erase(fileName);
			KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] event send network error run=%s (stays queued)\n", runUuid.c_str());
		});
	// clang-format on
}

// ---------------------------------------------------------------------------
// Отправка: отложенный INSERT в Times (только ретраер, см. заголовок)
// ---------------------------------------------------------------------------

void KZOutboxService::SendTimeInsert(const std::string &runUuid, const std::string &query)
{
	if (!KZDatabaseService::IsReady())
	{
		return; // БД так и не поднялась — файл остаётся до TTL/следующего тика
	}
	std::string fileName = runUuid + ".sql";
	g_outboxInFlight.insert(fileName);

	Transaction txn;
	txn.queries.push_back(query);
	// clang-format off
	KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(txn,
		[runUuid, fileName](std::vector<ISQLQuery *>)
		{
			g_outboxInFlight.erase(fileName);
			AckSql(runUuid, "db_txn_ok");
		},
		[runUuid, fileName](std::string error, int)
		{
			g_outboxInFlight.erase(fileName);
			// Duplicate-key = вставка уже есть (файлы старых версий без IGNORE-семантики) — успех.
			if (error.find("Duplicate entry") != std::string::npos || error.find("UNIQUE constraint failed") != std::string::npos)
			{
				AckSql(runUuid, "duplicate");
				return;
			}
			KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] sql retry failed run=%s reason=%s (stays queued)\n", runUuid.c_str(), error.c_str());
		});
	// clang-format on
}

// ---------------------------------------------------------------------------
// Отправка: центральный реплей
// ---------------------------------------------------------------------------

// Один POST /replays/v1/upload заданного типа (pb/wr); done(status), status=0 — сетевая ошибка.
static_function void PostReplay(const KZOutboxService::ReplayMeta &meta, const std::shared_ptr<std::string> &body, const char *type,
								std::function<void(u32 status)> done)
{
	std::string url = ApiUrl("/replays/v1/upload");
	HTTP::Request req(HTTP::Method::POST, url);
	req.SetQuery("steamId64", std::to_string(meta.steamId64));
	req.SetQuery("map", meta.map);
	req.SetQuery("course", std::to_string(meta.course));
	req.SetQuery("mode", meta.mode);
	req.SetQuery("type", type);
	req.SetQuery("replayUuid", meta.replayUuid);
	req.SetHeader("Content-Type", "application/octet-stream");
	SetAuthHeader(req);
	// std::string корректно хранит бинарные данные с внутренними '\0' — длина
	// берётся из .size() (SetHTTPRequestRawPostBody в utils/http.cpp).
	req.SetBody(*body);
	req.Send([done](HTTP::Response resp) { done((u32)resp.status); }, [done]() { done(0); });
}

// Цепочка POST'ов одного реплея по списку типов, строго по очереди (тело одно, держим одну
// копию). anyOk — доехал ли хоть один тип (для причины квитанции). pb/wr — как раньше: 4xx →
// dead/ (api отверг сам аплоад, повтор не поможет). pbpro —
// иначе: 4xx на нём означает только «api ещё не знает этот тип» (форк выкачен раньше api) либо
// отказ именно pro-строки, и хоронить из-за этого уже доехавшие pb/wr нельзя — пишем warn и
// идём дальше. Сеть/5xx на любом типе — мета остаётся в очереди, ретраер пройдёт цепочку
// заново (pb/pbpro — upsert, повтор безвреден; wr — ещё одна строка истории, как и раньше).
static_function void SendReplayChain(const KZOutboxService::ReplayMeta &meta, const std::shared_ptr<std::string> &body,
									 std::shared_ptr<std::vector<const char *>> types, size_t idx, const std::string &fileName, bool anyOk)
{
	if (idx >= types->size())
	{
		g_outboxInFlight.erase(fileName);
		// Ни один тип не доехал (единственный pbpro получил 4xx) — это не «2xx», а отказ.
		if (anyOk)
		{
			KZOutboxService::AckReplay(meta.runUuid, "upload_2xx");
			// Именно здесь, а не на финише (RunSubmission::UpdateLocalCache): до аплоада резолв
			// реплея отдал бы ПРОШЛУЮ запись, и путь дельты перезагрузился бы в тот же старый.
			KZLeadService::OnReplayUploaded(meta.steamId64, meta.course, meta.uploadPb && meta.isServerRecord);
		}
		else
		{
			KZOutboxService::DropReplay(meta.runUuid, "pro_rejected");
		}
		return;
	}
	const char *type = (*types)[idx];
	// clang-format off
	PostReplay(meta, body, type,
		[meta, body, types, idx, fileName, type, anyOk](u32 status)
		{
			const bool isPro = KZ_STREQ(type, "pbpro");
			if (status == 0)
			{
				g_outboxInFlight.erase(fileName);
				KZ_LOG_INFO(LogChannel::Replays, "[cyb_outbox] replay upload (%s) network error run=%s (stays queued)\n", type, meta.runUuid.c_str());
				return;
			}
			if (status >= 400 && status < 500)
			{
				if (isPro)
				{
					KZ_LOG_WARN(LogChannel::Replays, "[cyb_outbox] replay upload rejected type=pbpro status=%u run=%s reason=pro_rejected\n", status,
								meta.runUuid.c_str());
					SendReplayChain(meta, body, types, idx + 1, fileName, anyOk);
					return;
				}
				g_outboxInFlight.erase(fileName);
				MoveToDead("replay", meta.runUuid, fileName, KZ_STREQ(type, "wr") ? "rejected_wr" : "rejected", status);
				return;
			}
			if (status < 200 || status >= 300)
			{
				g_outboxInFlight.erase(fileName);
				KZ_LOG_INFO(LogChannel::Replays, "[cyb_outbox] replay upload (%s) HTTP %u run=%s (stays queued)\n", type, status, meta.runUuid.c_str());
				return;
			}
			SendReplayChain(meta, body, types, idx + 1, fileName, true);
		});
	// clang-format on
}

void KZOutboxService::SendReplay(const ReplayMeta &meta, const std::vector<char> &buffer)
{
	if (!meta.style.empty() && !KZOptionService::GetOptionInt("cybStyledRecords", 0))
	{
		return;
	}
	std::string fileName = meta.runUuid + ".replay.meta";
	if (buffer.size() >= KZOutboxService::maxReplayBytes)
	{
		DropReplay(meta.runUuid, "too_large");
		return;
	}
	std::string url = ApiUrl("/replays/v1/upload");
	if (url.empty())
	{
		return;
	}

	// Порядок: pb → pbpro → wr. NUB-строка первой — она кормит ленту/лидерборд сайта и `!replay
	// pb`. wr — последней: это ЕДИНСТВЕННЫЙ не-идемпотентный POST (каждый — новая строка истории),
	// а ретраер после сбоя проходит цепочку с начала — так повтор upsert'ов pb/pbpro безвреден, а
	// wr пишется лишь тогда, когда всё до него уже доехало. wr — только вместе с pb: локальный
	// рекорд инстанса (overall ранг 1) без нового NUB-PB не бывает.
	auto types = std::make_shared<std::vector<const char *>>();
	if (meta.uploadPb)
	{
		types->push_back("pb");
	}
	if (meta.uploadPro)
	{
		types->push_back("pbpro");
	}
	if (meta.uploadPb && meta.isServerRecord)
	{
		types->push_back("wr");
	}
	if (types->empty())
	{
		DropReplay(meta.runUuid, "nothing_to_upload");
		return;
	}

	g_outboxInFlight.insert(fileName);
	auto body = std::make_shared<std::string>(buffer.begin(), buffer.end());
	SendReplayChain(meta, body, types, 0, fileName, false);
}

// ---------------------------------------------------------------------------
// Отправка: кусок реплея незавершённого рана (kz/savedrun/kz_partial_replay.h)
// ---------------------------------------------------------------------------

void KZOutboxService::SendPartial(const std::string &stem, const PartialMeta &meta, std::shared_ptr<std::vector<char>> body)
{
	std::string fileName = stem + ".partial.meta";
	const bool put = meta.op == "put";
	if (put && (!body || body->empty()))
	{
		return;
	}
	if (put && body->size() >= KZOutboxService::maxReplayBytes)
	{
		FinishPartialIfSame(stem, meta, "drop", "too_large");
		return;
	}
	std::string url = ApiUrl("/replays/v1/partial");
	if (url.empty())
	{
		return;
	}
	g_outboxInFlight.insert(fileName);

	HTTP::Request req(put ? HTTP::Method::POST : HTTP::Method::DELETE_, url);
	req.SetQuery("steamId64", std::to_string(meta.steamId64));
	req.SetQuery("map", meta.map);
	req.SetQuery("course", std::to_string(meta.course));
	req.SetQuery("mode", meta.mode);
	req.SetQuery("styles", meta.styles);
	req.SetQuery("partialId", meta.partialId);
	SetAuthHeader(req);
	if (put)
	{
		req.SetHeader("Content-Type", "application/octet-stream");
		req.SetBody(std::string(body->begin(), body->end()));
	}

	// clang-format off
	req.Send(
		[stem, meta, fileName, put](HTTP::Response resp)
		{
			g_outboxInFlight.erase(fileName);
			// 404 на удаление — строки уже нет (или она чужая, id другой): удалять нечего.
			if ((resp.status >= 200 && resp.status < 300) || (!put && resp.status == 404))
			{
				FinishPartialIfSame(stem, meta, "flush", put ? "upload_2xx" : "delete_2xx");
			}
			else if (resp.status >= 400 && resp.status < 500)
			{
				if (PartialIntentIsCurrent(stem, meta))
				{
					MoveToDead("partial", meta.partialId, fileName, put ? "rejected" : "delete_rejected", resp.status);
				}
			}
			else
			{
				KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] partial %s HTTP %u key=%s (stays queued)\n", meta.op.c_str(), (unsigned)resp.status,
							stem.c_str());
			}
		},
		[stem, meta, fileName]()
		{
			g_outboxInFlight.erase(fileName);
			KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] partial %s network error key=%s (stays queued)\n", meta.op.c_str(), stem.c_str());
		});
	// clang-format on
}

void KZOutboxService::RetryPartialFile(const std::string &name, const std::string &stem)
{
	std::vector<char> buffer;
	if (!utils::ReadBufferFromFile(QueueRelPath(name).c_str(), buffer) || buffer.empty())
	{
		return;
	}
	PartialMeta meta;
	if (!ParsePartialMeta(std::string(buffer.begin(), buffer.end()), meta))
	{
		MoveToDead("partial", stem, name, "bad_meta", 0);
		return;
	}
	KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] retry kind=partial key=%s op=%s partial=%s\n", stem.c_str(), meta.op.c_str(),
				meta.partialId.c_str());
	if (meta.op == "delete")
	{
		SendPartial(stem, meta, nullptr);
		return;
	}
	if (!g_asyncFileIO)
	{
		return;
	}
	// Чтение файла куска — на потоке AsyncFileIO, как у реплеев (RetryReplayRead).
	g_outboxInFlight.insert(name);
	g_asyncFileIO->QueueRead(meta.path,
							 [meta, stem, name](bool success, std::vector<char> &&file)
							 {
								 g_outboxInFlight.erase(name);
								 if (!success || file.empty())
								 {
									 // Файла куска больше нет — ран инвалидирован на этом сервере (тогда
									 // намерение уже delete) либо снесён TTL: выгружать нечего.
									 FinishPartialIfSame(stem, meta, "drop", "file_missing");
									 return;
								 }
								 // Файл уже перезаписан НОВЫМ куском (повторный выход), а его мета ещё
								 // не легла: тело нового куска под старым id api всё равно отвергнет —
								 // старое намерение снимаем, новое придёт своей метой.
								 static constexpr char magic[] = "KZPART01";
								 const size_t prefix = sizeof(magic) - 1;
								 if (file.size() < prefix + meta.partialId.size() || memcmp(file.data(), magic, prefix) != 0
									 || memcmp(file.data() + prefix, meta.partialId.data(), meta.partialId.size()) != 0)
								 {
									 FinishPartialIfSame(stem, meta, "drop", "file_superseded");
									 return;
								 }
								 SendPartial(stem, meta, std::make_shared<std::vector<char>>(std::move(file)));
							 });
}

// ---------------------------------------------------------------------------
// Ретраер
// ---------------------------------------------------------------------------

f64 KZOutboxService::Tick()
{
	ProcessQueue();
	return KZ_OUTBOX_TICK_INTERVAL;
}

void KZOutboxService::ProcessQueue()
{
	namespace fs = std::filesystem;

	char absDir[1024];
	QueueAbsPath(absDir, sizeof(absDir), KZ_OUTBOX_DIR(""));

	std::error_code ec;
	const auto now = fs::file_time_type::clock::now();
	const i64 ttlHours = KZOptionService::GetOptionInt("cybOutboxTtlHours", 168);

	u32 pending = 0;
	u32 processed = 0;
	u32 scanned = 0;
	bool scanTruncated = false;
	for (const auto &entry : fs::directory_iterator(absDir, ec))
	{
		if (++scanned > KZ_OUTBOX_MAX_SCAN_PER_TICK)
		{
			scanTruncated = true; // pending в логе ниже становится нижней оценкой («+»)
			break;
		}
		std::error_code entryEc;
		if (!entry.is_regular_file(entryEc))
		{
			continue; // dead/ и прочие каталоги
		}
		std::string name = entry.path().filename().string();
		// .tmp — недописанный WriteBufferToFile (например, после краша посреди записи).
		if (name.find(".tmp") != std::string::npos)
		{
			continue;
		}

		const char *kind = nullptr;
		if (HasSuffix(name, ".event.json"))
		{
			kind = "event";
		}
		else if (HasSuffix(name, ".sql"))
		{
			kind = "sql";
		}
		else if (HasSuffix(name, ".replay.meta"))
		{
			kind = "replay";
		}
		else if (HasSuffix(name, ".partial.meta"))
		{
			kind = "partial";
		}
		else
		{
			continue; // чужой файл — не трогаем
		}

		auto mtime = fs::last_write_time(entry.path(), entryEc);
		if (entryEc)
		{
			continue;
		}
		auto age = now - mtime;
		if (age < std::chrono::seconds(KZ_OUTBOX_MIN_AGE_SECONDS))
		{
			continue; // слишком свежий — не гоняемся с онлайн-путём (и не считаем застрявшим)
		}
		pending++;

		if (processed >= KZ_OUTBOX_MAX_PER_TICK)
		{
			continue; // только досчитываем pending для лога
		}
		if (g_outboxInFlight.count(name))
		{
			continue; // отправка предыдущего тика ещё в полёте
		}

		std::string runUuid = name.substr(0, name.find('.'));

		if (age > std::chrono::hours(ttlHours))
		{
			processed++;
			utils::RemoveFile(QueueRelPath(name).c_str());
			KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] drop kind=%s run=%s reason=expired ttl_hours=%lld\n", kind, runUuid.c_str(),
						(long long)ttlHours);
			continue;
		}

		// Онлайн-путь этого рана ещё жив (например, ждёт очереди глобального API) —
		// не соревнуемся с ним; после смены карты RunSubmission::Clear() снимет блок.
		UUID_t uuid;
		if (UUID_t::FromString(runUuid.c_str(), &uuid) && RunSubmission::GetByUUID(uuid))
		{
			continue;
		}

		processed++;
		if (KZ_STREQ(kind, "event"))
		{
			RetryEventFile(name, runUuid);
		}
		else if (KZ_STREQ(kind, "sql"))
		{
			RetrySqlFile(name, runUuid);
		}
		else if (KZ_STREQ(kind, "partial"))
		{
			// Для куска «runUuid» — ключ SavedRuns (имя файла до первой точки, точек в ключе нет).
			RetryPartialFile(name, runUuid);
		}
		else
		{
			RetryReplayFile(name, runUuid);
		}
	}
	if (ec)
	{
		KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] scan failed reason=%s\n", ec.message().c_str());
		return;
	}
	if (pending > 0 || scanTruncated)
	{
		KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] tick pending=%u%s processed=%u\n", pending, scanTruncated ? "+" : "", processed);
	}
}

void KZOutboxService::RetryEventFile(const std::string &name, const std::string &runUuid)
{
	std::vector<char> buffer;
	if (!utils::ReadBufferFromFile(QueueRelPath(name).c_str(), buffer) || buffer.empty())
	{
		return;
	}
	KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] retry kind=event run=%s\n", runUuid.c_str());
	SendEvent(runUuid, std::string(buffer.begin(), buffer.end()));
}

void KZOutboxService::RetrySqlFile(const std::string &name, const std::string &runUuid)
{
	if (!KZDatabaseService::IsReady())
	{
		return;
	}
	std::vector<char> buffer;
	if (!utils::ReadBufferFromFile(QueueRelPath(name).c_str(), buffer) || buffer.empty())
	{
		return;
	}
	KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] retry kind=sql run=%s\n", runUuid.c_str());
	SendTimeInsert(runUuid, std::string(buffer.begin(), buffer.end()));
}

void KZOutboxService::RetryReplayFile(const std::string &name, const std::string &runUuid)
{
	std::vector<char> buffer;
	if (!utils::ReadBufferFromFile(QueueRelPath(name).c_str(), buffer) || buffer.empty())
	{
		return;
	}
	ReplayMeta meta;
	if (!ParseReplayMeta(std::string(buffer.begin(), buffer.end()), meta))
	{
		MoveToDead("replay", runUuid, name, "bad_meta", 0);
		return;
	}
	// runUuid внутри меты обязан совпадать с именем файла: по нему строятся ключи
	// in-flight/ack, и расхождение (файл руками переименовали) зависило бы очередь.
	if (meta.runUuid + ".replay.meta" != name)
	{
		MoveToDead("replay", runUuid, name, "uuid_mismatch", 0);
		return;
	}
	if (!meta.style.empty() && !KZOptionService::GetOptionInt("cybStyledRecords", 0))
	{
		return;
	}
	std::string url = ApiUrl("/ingest/v1/kz/records");
	if (url.empty())
	{
		return;
	}
	KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] retry kind=replay run=%s unconfirmed_pb=%d\n", runUuid.c_str(), (int)meta.unconfirmedPb);
	g_outboxInFlight.insert(name);

	// Перед аплоадом сверяемся с платформой — И для unconfirmed-мет (БД не подтвердила PB),
	// И для confirmed-остатков после краша: за время простоя игрок мог поставить более
	// свежий PB/WR, а платформенный upload — upsert по ключу и перетёр бы его вслепую.
	HTTP::Request req(HTTP::Method::GET, url);
	req.SetQuery("map", meta.map);
	req.SetQuery("steamId64", std::to_string(meta.steamId64));
	if (!meta.style.empty())
	{
		req.SetQuery("style", KZ::style::EncodeStyleKey(meta.style));
	}
	SetAuthHeader(req);

	// clang-format off
	req.Send(
		[meta, name](HTTP::Response resp)
		{
			if (resp.status < 200 || resp.status >= 300)
			{
				g_outboxInFlight.erase(name);
				KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] pb check HTTP %u run=%s (stays queued)\n", (unsigned)resp.status, meta.runUuid.c_str());
				return;
			}
			std::optional<std::string> body = resp.Body();
			if (!body.has_value())
			{
				g_outboxInFlight.erase(name);
				return;
			}
			Json json(*body);
			std::vector<PlatformRecordJson> records;
			if (!json.IsValid() || !json.Get("records", records))
			{
				g_outboxInFlight.erase(name);
				KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] pb check parse failed run=%s (stays queued)\n", meta.runUuid.c_str());
				return;
			}
			ReplayMeta adjusted = meta;
			for (const PlatformRecordJson &rec : records)
			{
				if ((i32)rec.course != meta.course || rec.mode != meta.mode)
				{
					continue;
				}
				// Платформа уже знает NUB-время лучше нашего — pb/wr этого рана устарели.
				if (rec.pbTimeMs.has_value() && (f64)meta.timeMs > *rec.pbTimeMs + 0.5)
				{
					adjusted.uploadPb = false;
					adjusted.isServerRecord = false;
					// PRO-время платформа здесь не отдаёт. Подтверждённая pro-мета (локальная БД
					// сказала «новый PRO-PB») остаётся: pro-ран медленнее NUB-PB — её нормальный
					// случай. Неподтверждённую (БД лежала) проверить нечем — не грузим, чтобы не
					// перетереть более быстрый pro-файл. Ран, побивший NUB-PB, заведомо и PRO-PB,
					// поэтому до этой ветки он не доходит и pro у него сохраняется.
					if (adjusted.unconfirmedPb)
					{
						adjusted.uploadPro = false;
					}
				}
				// WR на платформе свежее нашего — pb грузим, wr не перетираем.
				if (adjusted.isServerRecord && rec.wrTimeMs.has_value() && (f64)meta.timeMs > *rec.wrTimeMs + 0.5)
				{
					adjusted.isServerRecord = false;
				}
				break;
			}
			if (!adjusted.uploadPb && !adjusted.uploadPro)
			{
				g_outboxInFlight.erase(name);
				DropReplay(meta.runUuid, "superseded");
				return;
			}
			RetryReplayRead(adjusted);
		},
		[name, meta]()
		{
			g_outboxInFlight.erase(name);
			KZ_LOG_INFO(LogChannel::General, "[cyb_outbox] pb check network error run=%s (stays queued)\n", meta.runUuid.c_str());
		});
	// clang-format on
}

void KZOutboxService::RetryReplayRead(const ReplayMeta &meta)
{
	std::string fileName = meta.runUuid + ".replay.meta";
	if (!g_asyncFileIO)
	{
		g_outboxInFlight.erase(fileName);
		return;
	}
	ReplayMeta metaCopy = meta;
	g_asyncFileIO->QueueRead(meta.replayPath,
							 [metaCopy, fileName](bool success, std::vector<char> &&buffer)
							 {
								 g_outboxInFlight.erase(fileName);
								 if (!success || buffer.empty())
								 {
									 // Файл реплея не нашёлся (переименован поздним ответом API или удалён
									 // ретенцией) — оставляем мету до TTL, вдруг файл появится после rename.
									 KZ_LOG_WARN(LogChannel::General, "[cyb_outbox] retry kind=replay run=%s reason=replay_file_missing path=%s\n",
												 metaCopy.runUuid.c_str(), metaCopy.replayPath.c_str());
									 return;
								 }
								 SendReplay(metaCopy, buffer);
							 });
}
