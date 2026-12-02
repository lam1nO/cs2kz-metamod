#include "kz/hud/layout/gsmenu.h"
#include "jumptop.h"

#include <cmath>

#include "cs2kz.h"

#include "kz/kz.h"
#include "kz/db/kz_db.h"
#include "kz/db/queries/jumptop.h"
#include "kz/mode/kz_mode.h"
#include "kz/style/kz_style.h"
#include "kz/language/kz_language.h"
#include "kz/anticheat/kz_anticheat.h"
#include "kz/option/kz_option.h"
#include "kz/recording/kz_recording.h"
#include "kz/replays/kz_replay.h"
#include "kz/replays/commands.h"
#include "utils/simplecmds.h"
#include "utils/utils.h"
#include "utils/json.h"
#include "utils/tables.h"
#include "utils/ctimer.h"
#include <ctime>
#include "kz/analytics/movement_evidence.h"

#include "filesystem.h"
#include "vendor/sql_mm/src/public/sql_mm.h"
#include <vendor/mm-cs2menus/src/public/ics2menus.h>
#include <ixwebsocket/IXBase64.h>

#include <cstdlib>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

using namespace KZ::Database;
using KZ::jumptop::rules::IsJumpId;
using KZ::jumptop::rules::JumpStorageId;
using KZ::jumptop::rules::PublicJumpId;

extern ICS2Menus *g_pMenus;

// Порядок режимов в меню и в разборе аргумента !jumptop <режим>.
static_global const char *const jumptopModes[] = {"CKZ", "KZT", "VNL"};
static_global const char *const jumpBoardModes[] = {"KZT", "CKZ", "VNL"};

/*
 * Кэш личных рекордов игрока (по слоту). Грузится на OnClientSetup; пока не загружен, прыжки
 * в топ не идут вовсе: без кэша каждый прыжок считался бы PB и улетал бы в базу.
 */
namespace
{
	struct Best
	{
		i32 block;
		f64 distance;
		// Остальное — для строки «Вы» окна !jstop; strafes < 0 — неизвестно.
		i32 strafes = -1;
		f64 sync = 0.0, pre = 0.0;
		std::string map;
	};

	struct PlayerCache
	{
		u64 steamID64 {};
		bool loaded {};
		std::unordered_map<u32, Best> bests;
		// Сессионный результат для уведомления без записи в топ и без повтора на каждом прыжке.
		std::unordered_map<u32, Best> unregisteredBests;
	};

	PlayerCache g_cache[MAXPLAYERS + 1];

	// Направление — как стиль: свой PB на каждое (Forward/Sideways/Backwards).
	u32 CacheKey(i32 modeID, i32 jumpType, bool isBlock, i32 direction, bool nopre)
	{
		return ((u32)modeID << 16) | ((u32)jumpType << 8) | ((u32)direction << 4) | (isBlock ? 1u : 0u) | (nopre ? 2u : 0u);
	}

	const char *JumpStyle(bool nopre)
	{
		return nopre ? KZ::style::NopreName : "";
	}

	const char *JumpTable(bool styled)
	{
		return styled ? "JumptopStyled" : "Jumptop";
	}

	const char *JumpReplayTable(bool styled)
	{
		return styled ? "JumptopStyledReplays" : "JumptopReplays";
	}

	bool IsCkz(i32 modeID)
	{
		return KZ::mode::GetModeInfo("CKZ").databaseID == modeID;
	}

	i32 ClampDirection(i32 direction)
	{
		return direction >= 0 && direction < KZ::jumpstats::direction::Count ? direction : KZ::jumpstats::direction::Forward;
	}

	// «Long Jump» / «Sideways Long Jump» — Forward без приставки: это обычный прыжок.
	std::string TypeName(i32 jumpType, i32 direction, bool shortName)
	{
		const char *type = (jumpType >= 0 && jumpType < JUMPTYPE_COUNT) ? (shortName ? jumpTypeShortStr[jumpType] : jumpTypeStr[jumpType]) : "?";
		if (direction <= KZ::jumpstats::direction::Forward || direction >= KZ::jumpstats::direction::Count)
		{
			return type;
		}
		return std::string(KZ::jumpstats::direction::Name(direction)) + " " + type;
	}

	PlayerCache *GetCache(KZPlayer *player)
	{
		i32 slot = player->GetPlayerSlot().Get();
		if (slot < 0 || slot > MAXPLAYERS)
		{
			return nullptr;
		}
		PlayerCache *cache = &g_cache[slot];
		if (!cache->loaded || cache->steamID64 != player->GetSteamId64())
		{
			return nullptr;
		}
		return cache;
	}

	bool IsMySQL()
	{
		return KZDatabaseService::GetDatabaseType() == DatabaseType::MySQL;
	}

	f64 ResultDouble(ISQLResult *result, u32 column)
	{
		const char *str = result->GetString(column);
		return str ? atof(str) : 0.0;
	}

	const char *ServerID()
	{
		// Тот же id инстанса, что агент кладёт в контейнер (X-Server-Id у cyber-presence).
		const char *id = getenv("CS2_INSTANCE_ID");
		return (id && id[0]) ? id : "unknown";
	}

	std::string ModeShortName(i32 modeID)
	{
		auto info = KZ::mode::GetModeInfoFromDatabaseID(modeID);
		return info.databaseID >= 0 ? info.shortModeName.Get() : "?";
	}

	// «LJ 265.1234» или «LJ 260 блок (265.1234)» — общая подпись прыжка для чата и меню.
	std::string JumpLabel(const char *lang, i32 jumpType, bool isBlock, i32 block, f64 distance, i32 direction)
	{
		std::string typeName = TypeName(jumpType, direction, true);
		const char *type = typeName.c_str();
		char buf[160];
		if (isBlock)
		{
			std::string blockWord = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Block Word");
			V_snprintf(buf, sizeof(buf), "%s %d %s (%.4f)", type, block, blockWord.c_str(), distance);
		}
		else
		{
			V_snprintf(buf, sizeof(buf), "%s %.4f", type, distance);
		}
		return buf;
	}

	bool UsedTurnbinds(Jump *jump)
	{
		FOR_EACH_VEC(jump->strafes, i)
		{
			Strafe &strafe = jump->strafes[i];
			FOR_EACH_VEC(strafe.aaCalls, j)
			{
				u64 *buttons = strafe.aaCalls[j].buttons;
				if (CInButtonState::IsButtonPressed(buttons, IN_TURNLEFT, true) || CInButtonState::IsButtonPressed(buttons, IN_TURNRIGHT, true))
				{
					return true;
				}
			}
		}
		return false;
	}

	nlohmann::json VecJson(const Vector &v)
	{
		return nlohmann::json::array({v.x, v.y, v.z});
	}

	// Полная статистика прыжка для разбора на АХК. Всё, что видно в консольном отчёте, плюс
	// стрейфы поштучно. Посубтиковые данные (вызовы AirAccelerate, кнопки) — в реплее прыжка.
	std::string BuildDetails(KZPlayer *player, Jump *jump, const char *replayUuid)
	{
		nlohmann::json d;
		d["v"] = 1;
		d["plugin"] = g_KZPlugin.GetVersion();
		d["map"] = g_pKZUtils->GetCurrentMapName().Get();
		d["server"] = ServerID();
		d["replay"] = replayUuid;
		d["mode"] = KZ::mode::GetModeInfo(player->modeService).shortModeName.Get();
		d["style"] = JumpStyle(KZ::style::HasNopre(player));
		d["jumpType"] = jump->GetJumpType();
		d["direction"] = KZ::jumpstats::direction::Name(jump->GetDirection());
		d["originalJumpType"] = jump->originalJumpType;
		d["distance"] = jump->GetDistance();
		d["block"] = jump->GetBlock();
		d["miss"] = jump->GetMiss();
		d["edge"] = jump->GetEdge(false);
		d["landingEdge"] = jump->GetEdge(true);
		d["offset"] = jump->GetOffset();
		d["height"] = jump->GetMaxHeight();
		d["pre"] = jump->GetTakeoffSpeed();
		d["max"] = jump->GetMaxSpeed();
		d["airtime"] = jump->airtime;
		d["strafes"] = jump->GetStrafeCount();
		d["sync"] = jump->GetSync();
		d["badAngles"] = jump->GetBadAngles();
		d["overlap"] = jump->GetOverlap();
		d["deadAir"] = jump->GetDeadAir();
		d["width"] = jump->GetWidth();
		d["gainEff"] = jump->GetGainEfficiency();
		d["airPath"] = jump->GetAirPath();
		d["deviation"] = jump->GetDeviation();
		d["releaseTicks"] = jump->GetReleaseInTick();
		d["duckEnd"] = jump->GetDuckTime(true);
		d["duck"] = jump->GetDuckTime(false);
		d["hitHead"] = jump->DidHitHead();
		d["touchDuration"] = jump->touchDuration;
		d["takeoffOrigin"] = VecJson(jump->takeoffOrigin);
		d["adjustedTakeoffOrigin"] = VecJson(jump->adjustedTakeoffOrigin);
		d["takeoffVelocity"] = VecJson(jump->takeoffVelocity);
		d["landingOrigin"] = VecJson(jump->landingOrigin);
		d["adjustedLandingOrigin"] = VecJson(jump->adjustedLandingOrigin);
		d["serverTick"] = jump->serverTick;

		nlohmann::json strafes = nlohmann::json::array();
		FOR_EACH_VEC(jump->strafes, i)
		{
			Strafe &s = jump->strafes[i];
			nlohmann::json js;
			js["duration"] = s.GetStrafeDuration();
			js["sync"] = s.GetSync();
			js["syncDuration"] = s.GetSyncDuration();
			js["badAngles"] = s.GetBadAngleDuration();
			js["overlap"] = s.GetOverlapDuration();
			js["deadAir"] = s.GetDeadAirDuration();
			js["width"] = s.GetWidth();
			js["gain"] = s.GetGain();
			js["loss"] = s.GetLoss();
			js["maxGain"] = s.GetMaxGain();
			js["externalGain"] = s.GetGain(true);
			js["externalLoss"] = s.GetLoss(true);
			js["maxSpeed"] = s.GetStrafeMaxSpeed();
			js["aaCalls"] = s.aaCalls.Count();
			if (s.arStats.available)
			{
				js["arMax"] = s.arStats.max;
				js["arMedian"] = s.arStats.median;
				js["arAverage"] = s.arStats.average;
			}
			strafes.push_back(js);
		}
		d["strafeList"] = strafes;
		// График клавиш и мыши — тот же, что в обычном отчёте в консоли (для разбора на АХК).
		std::string strafeLeft, strafeRight, mouseLeft, mouseRight;
		if (jump->BuildConsoleStrafeMouseGraph(strafeLeft, strafeRight, mouseLeft, mouseRight))
		{
			d["graph"] = {{"strafeLeft", strafeLeft}, {"strafeRight", strafeRight}, {"mouseLeft", mouseLeft}, {"mouseRight", mouseRight}};
		}

		// Битый UTF-8 (имя карты) не должен уронить сервер: исключения выключены, throw = abort.
		return d.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
	}

	struct ReplayRetention
	{
		u64 steamID64;
		bool styled;
		bool permanent = false;
	};

	void WriteReplayTransaction(const std::shared_ptr<Transaction> &txn, const std::string &uuid, size_t bytes, bool canRetry = true)
	{
		if (!KZDatabaseService::IsReady())
		{
			KZ_LOG_WARN(LogChannel::DB, "[cyb] jumptop_replay_store_failed reason=db_not_ready replay=%s\n", uuid.c_str());
			return;
		}
		KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
			*txn,
			[uuid, bytes, statementCount = txn->queries.size()](std::vector<ISQLQuery *> queries)
			{
				if (queries.size() != statementCount)
				{
					KZ_LOG_ERROR(LogChannel::DB, "[cyb] jumptop_replay_store_failed reason=incomplete_result replay=%s\n", uuid.c_str());
					return;
				}
				ISQLResult *result = queries.back()->GetResultSet();
				if (result && result->FetchRow())
				{
					KZ_LOG_INFO(LogChannel::DB, "[cyb] jumptop_replay_stored replay=%s bytes=%zu\n", uuid.c_str(), bytes);
				}
			},
			[txn, uuid, bytes, canRetry](std::string error, int)
			{
				if (canRetry && (error.find("Deadlock") != std::string::npos || error.find("Lock wait timeout") != std::string::npos
								 || error.find("database is locked") != std::string::npos))
				{
					WriteReplayTransaction(txn, uuid, bytes, false);
					return;
				}
				KZ_LOG_ERROR(LogChannel::DB, "[cyb] jumptop_replay_store_failed reason=db replay=%s error=%s\n", uuid.c_str(), error.c_str());
			});
	}

	void InsertReplayRow(const std::string &uuidStr, const std::vector<char> &buffer, const ReplayRetention &retention)
	{
		std::string encoded = macaron::Base64::Encode(std::string(buffer.begin(), buffer.end()));
		std::string query = IsMySQL() ? mysql_jumptop_replay_insert : sqlite_jumptop_replay_insert;
		const std::string steamID = std::to_string(retention.steamID64);
		// Имена таблиц фиксированы, UUID и base64 не требуют экранирования.
		query.replace(query.find("%s"), 2, JumpReplayTable(retention.styled));
		query.replace(query.find("%s"), 2, uuidStr);
		query.replace(query.find("%s"), 2, encoded);
		query.replace(query.find("%s"), 2, JumpTable(retention.styled));
		query.replace(query.find("%s"), 2, uuidStr);
		query.replace(query.find("%s"), 2, steamID);

		Transaction txn;
		if (IsMySQL())
		{
			txn.queries.push_back("SELECT SteamID64 FROM Players WHERE SteamID64 = " + steamID + " FOR UPDATE");
		}
		txn.queries.push_back(query);
		const char *replays = JumpReplayTable(retention.styled);
		if (!retention.permanent)
		{
			char mark[512];
			V_snprintf(mark, sizeof(mark), sql_jumptop_replay_mark_personal, IsMySQL() ? "IGNORE" : "OR IGNORE", retention.steamID64,
					   (int)retention.styled, uuidStr.c_str(), replays, uuidStr.c_str());
			txn.queries.push_back(mark);
		}
		char prune[1024];
		V_snprintf(prune, sizeof(prune), sql_jumptop_replay_prune, replays, retention.steamID64, (int)retention.styled, JumpTable(retention.styled),
				   retention.steamID64, JumpTable(retention.styled), retention.steamID64);
		txn.queries.push_back(prune);
		V_snprintf(prune, sizeof(prune), sql_jumptop_replay_prune_owners, retention.steamID64, (int)retention.styled, replays);
		txn.queries.push_back(prune);
		txn.queries.push_back(std::string("SELECT 1 FROM ") + replays + " WHERE ReplayUUID = '" + uuidStr + "' AND LENGTH(Data) > 0");
		WriteReplayTransaction(std::make_shared<Transaction>(std::move(txn)), uuidStr, buffer.size());
	}

	// UUID прыжков, удалённых из админки (kz_jumptop_forget): буфер их реплея может прийти уже ПОСЛЕ
	// удаления (рекордер останавливается через 2 с после прыжка) — тогда его не пишем. Ограничено.
	std::deque<std::string> g_forgottenReplays;

	bool IsForgotten(const std::string &uuid)
	{
		for (auto &f : g_forgottenReplays)
		{
			if (f == uuid)
			{
				return true;
			}
		}
		return false;
	}

	// The recorder and both SQL submissions share this state until delivery.
	// Results and data may arrive in either order.
	struct ReplayQualification
	{
		std::string uuid;
		ReplayRetention retention;
		i32 remaining;
		bool accepted = false;
		bool announcedWorldRecord = false;
		std::optional<std::vector<char>> buffer {};

		void Resolve(bool saved, bool top = false)
		{
			accepted |= saved;
			retention.permanent |= top;
			--remaining;
			TryStore();
		}

		void Offer(std::vector<char> &&data)
		{
			if (IsForgotten(uuid))
			{
				return;
			}
			char path[512];
			V_snprintf(path, sizeof(path), KZ_REPLAY_PATH "/%s.replay", uuid.c_str());
			utils::WriteBufferToFile(path, data);
			buffer.emplace(std::move(data));
			TryStore();
		}

		void TryStore()
		{
			if (remaining != 0 || !buffer)
			{
				return;
			}
			if (accepted && !IsForgotten(uuid))
			{
				InsertReplayRow(uuid, *buffer, retention);
			}
			buffer.reset();
		}
	};

	// Вставка строки PB и сразу место в топе — одной транзакцией.
	// Место в топе и объявление — по базе ПОСЛЕ коммита вставки. Не в той же транзакции: там
	// чтение шло бы по снимку, и две почти одновременные вставки на разных серверах (284 и 283)
	// не видели бы друг друга — WR засчитался бы обоим. После коммита второй сервер видит
	// чужую строку. Кэш «WR на момент захода» не используется вовсе — рекорд спрашивается у
	// общей базы на каждом PB.
	void AnnouncePB(CPlayerUserId userID, const std::string &name, u64 steamID64, i32 modeID, i32 jumpType, bool isBlock, i32 block, f64 distance,
					const std::shared_ptr<ReplayQualification> &qualification, const std::string &mapName, u32 id, i32 direction, bool nopre)
	{
		if (!KZDatabaseService::IsReady())
		{
			qualification->Resolve(true);
			return;
		}
		char rank[2048];
		V_snprintf(rank, sizeof(rank), sql_jumptop_rank, JumpTable(nopre), modeID, jumpType, isBlock ? 1 : 0, direction, block, block, distance, distance, id,
				   steamID64, JumpTable(nopre), modeID, jumpType, isBlock ? 1 : 0, direction, JumpTable(nopre), modeID, jumpType,
				   isBlock ? 1 : 0, direction);
		Transaction txn;
		txn.queries.push_back(rank);
		// clang-format off
		KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
			txn,
			[userID, name, steamID64, modeID, jumpType, isBlock, block, distance, qualification, mapName, id, direction, nopre](std::vector<ISQLQuery *> queries)
			{
				i32 place = 0;
				i32 total = 0;
				bool isWorldRecord = false;
				ISQLResult *result = queries[0]->GetResultSet();
				if (result && result->FetchRow())
				{
					place = result->GetInt(0) + 1;
					total = result->GetInt(1);
					isWorldRecord = id != 0 && result->GetInt64(2) == id;
				}
				KZ_LOG_INFO(LogChannel::DB, "[cyb] jumptop_pb id=%d steam_id=%llu mode=%d type=%d dir=%d block=%d dist=%.4f map=%s place=%d total=%d\n", PublicJumpId(id, nopre),
							steamID64, modeID, jumpType, direction, isBlock ? block : 0, distance, mapName.c_str(), place, total);

				qualification->Resolve(true, place >= 1 && place <= KZ::jumptop::topCount);

				std::string mode = ModeShortName(modeID) + (nopre ? " · NOPRE" : "");
				std::string typeName = TypeName(jumpType, direction, false);
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				// Античит мог забанить за этот же прыжок, пока шёл запрос: рекорд не объявляем
				// (из топа строку уберёт фильтр по Bans).
				if (player && player->anticheatService->isBanned)
				{
					return;
				}
				// Строка PB — как в GOKZ. Самому игроку всегда; остальным — если у них включён преф
				// jsBroadcastPB (дефолт on, «Джампстаты» и «Игра → Сообщения» в !options). На WR остальным
				// уходит только строка WR ниже, без дубля PB.
				for (i32 i = 0; i <= MAXPLAYERS; i++)
				{
					KZPlayer *target = g_pKZPlayerManager->ToPlayer(i);
					if (!target || !target->IsInGame() || target->IsFakeClient() || target->IsCSTV())
					{
						continue;
					}
					bool self = target == player;
					if (!self && (place == 1 || !target->optionService->GetPreferenceBool("jsBroadcastPB", true)))
					{
						continue;
					}
					if (isBlock)
					{
						target->languageService->PrintChat(true, false, "Jumptop - New Block PB", name.c_str(), block, typeName.c_str(), distance,
														   mode.c_str());
					}
					else
					{
						target->languageService->PrintChat(true, false, "Jumptop - New PB", name.c_str(), typeName.c_str(), distance, mode.c_str());
					}
				}
				if (place != 1)
				{
					return;
				}
				// Distance and block results share this state for a single jump.
				const bool playRecordSound = isWorldRecord && !std::exchange(qualification->announcedWorldRecord, true);
				for (i32 i = 0; i <= MAXPLAYERS; i++)
				{
					KZPlayer *other = g_pKZPlayerManager->ToPlayer(i);
					if (!other || !other->IsInGame() || other->IsFakeClient() || other->IsCSTV())
					{
						continue;
					}
					std::string label = JumpLabel(other->languageService->GetLanguage(), jumpType, isBlock, block, distance, direction);
					other->languageService->PrintChat(true, false, "Jumptop - New World Record", name.c_str(), label.c_str(), mapName.c_str(),
													  mode.c_str());
					if (playRecordSound)
					{
						utils::PlaySoundToClient(other->GetPlayerSlot(), "kz.holyshit",
												 other->optionService->GetPreferenceFloat("recordVolume", 1.0f));
					}
				}
			},
			[steamID64, jumpType, qualification](std::string error, int failIndex)
			{
				qualification->Resolve(true);
				KZ_LOG_ERROR(LogChannel::DB, "[cyb] jumptop_rank_failed reason=db steam_id=%llu type=%d error=%s\n", steamID64, jumpType,
							 error.c_str());
			});
		// clang-format on
	}

	void SubmitPB(KZPlayer *player, i32 modeID, i32 jumpType, bool isBlock, i32 block, i32 direction, bool nopre, Jump *jump,
				  const std::shared_ptr<ReplayQualification> &qualification, const std::string &details)
	{
		ISQLConnection *db = KZDatabaseService::GetDatabaseConnection();
		std::string mapName = g_pKZUtils->GetCurrentMapName().Get();
		std::string map = db->Escape(mapName.c_str());
		std::string server = db->Escape(ServerID());
		std::string cleanDetails = db->Escape(details.c_str());
		u64 steamID64 = player->GetSteamId64();
		f64 distance = jump->GetDistance();

		// %f печатает NaN/inf как «nan»/«inf» — MySQL читает это как имя колонки и отвергает
		// запрос (Unknown column 'nan', 11.10). Такой прыжок в топ не пишем вовсе.
		const f64 numbers[] = {distance,           (f64)jump->GetSync(),      (f64)jump->GetTakeoffSpeed(), (f64)jump->GetMaxSpeed(),
							   (f64)jump->airtime, (f64)jump->GetMaxHeight(), (f64)jump->GetOffset()};
		for (f64 v : numbers)
		{
			if (!std::isfinite(v))
			{
				qualification->Resolve(false);
				KZ_LOG_WARN(LogChannel::DB, "[cyb] jumptop_pb_skipped reason=non_finite steam_id=%llu type=%d\n", steamID64, jumpType);
				return;
			}
		}

		std::vector<char> insert(cleanDetails.size() + map.size() + 1024);
		V_snprintf(insert.data(), (int)insert.size(), sql_jumptop_insert, JumpTable(nopre), steamID64, modeID, jumpType, isBlock ? 1 : 0, block, distance,
				   jump->GetStrafeCount(), (f64)jump->GetSync(), (f64)jump->GetTakeoffSpeed(), (f64)jump->GetMaxSpeed(), (f64)jump->airtime,
				   (f64)jump->GetMaxHeight(), (f64)jump->GetOffset(), map.c_str(), server.c_str(), qualification->uuid.c_str(), cleanDetails.c_str(),
				   direction);

		Transaction txn;
		txn.queries.push_back(insert.data());

		CPlayerUserId userID = player->GetClient()->GetUserID();
		std::string name = player->GetName();
		// clang-format off
		db->ExecuteTransaction(
			txn,
			[userID, name, steamID64, modeID, jumpType, isBlock, block, distance, qualification, mapName, direction, nopre](std::vector<ISQLQuery *> queries)
			{
				AnnouncePB(userID, name, steamID64, modeID, jumpType, isBlock, block, distance, qualification, mapName, queries[0]->GetInsertId(),
						   direction, nopre);
			},
			[steamID64, jumpType, qualification](std::string error, int failIndex)
			{
				qualification->Resolve(false);
				KZ_LOG_ERROR(LogChannel::DB, "[cyb] jumptop_pb_failed reason=db steam_id=%llu type=%d index=%d error=%s\n", steamID64, jumpType,
							 failIndex, error.c_str());
			});
		// clang-format on
	}

	void LoadPBs(Player *basePlayer, u64 steamID64)
	{
		KZPlayer *player = g_pKZPlayerManager->ToKZPlayer(basePlayer);
		if (!player || player->IsFakeClient() || player->IsCSTV() || !KZDatabaseService::IsReady())
		{
			return;
		}
		i32 slot = player->GetPlayerSlot().Get();
		if (slot < 0 || slot > MAXPLAYERS)
		{
			return;
		}
		g_cache[slot] = PlayerCache();

		char query[512];
		V_snprintf(query, sizeof(query), sql_jumptop_getpbs, steamID64, steamID64);
		Transaction txn;
		txn.queries.push_back(query);

		CPlayerUserId userID = player->GetClient()->GetUserID();
		// clang-format off
		KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
			txn,
			[userID, steamID64](std::vector<ISQLQuery *> queries)
			{
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (!player || player->GetSteamId64() != steamID64)
				{
					return;
				}
				i32 slot = player->GetPlayerSlot().Get();
				if (slot < 0 || slot > MAXPLAYERS)
				{
					return;
				}
				PlayerCache &cache = g_cache[slot];
				cache = PlayerCache();
				ISQLResult *result = queries[0]->GetResultSet();
				while (result && result->FetchRow())
				{
					i32 mode = result->GetInt(0);
					i32 type = result->GetInt(1);
					bool isBlock = result->GetInt(2) != 0;
					i32 block = result->GetInt(3);
					f64 distance = ResultDouble(result, 4);
					u32 key = CacheKey(mode, type, isBlock, ClampDirection(result->GetInt(9)), KZ_STREQ(result->GetString(10), KZ::style::NopreName));
					auto it = cache.bests.find(key);
					if (it == cache.bests.end() || KZ::jumptop::IsBetter(isBlock, block, distance, it->second.block, it->second.distance))
					{
						const char *map = result->GetString(8);
						cache.bests[key] = {block, distance, result->GetInt(5), ResultDouble(result, 6), ResultDouble(result, 7), map ? map : ""};
					}
				}
				cache.steamID64 = steamID64;
				cache.loaded = true;
			},
			[steamID64](std::string error, int failIndex)
			{
				KZ_LOG_ERROR(LogChannel::DB, "[cyb] jumptop_pbs_load_failed steam_id=%llu error=%s\n", steamID64, error.c_str());
			});
		// clang-format on
	}

	class : public KZDatabaseServiceEventListener
	{
	public:
		virtual void OnClientSetup(Player *player, u64 steamID64, bool isBanned) override
		{
			LoadPBs(player, steamID64);
		}
	} databaseEventListener;
} // namespace

// Пороги jumptop_rules.h — копии констант форка (заголовок без SDK ради host-теста).
static_assert(KZ::jumptop::rules::typeLongJump == JumpType_LongJump);
static_assert(KZ::jumptop::rules::typeLadderJump == JumpType_LadderJump);
static_assert(KZ::jumptop::rules::typeJumpbug == JumpType_Jumpbug);
static_assert(KZ::jumptop::rules::minDistance == (float)JS_MIN_BLOCK_DISTANCE);
static_assert(KZ::jumptop::rules::minLadderDistance == (float)JS_MIN_LAJ_BLOCK_DISTANCE);
static_assert(KZ::jumptop::rules::offsetEpsilon == JS_EPSILON);
static_assert(KZ::jumptop::rules::maxLadderDrop == JS_MAX_LADDERJUMP_OFFSET);

void KZ::jumptop::Init()
{
	KZDatabaseService::RegisterEventListener(&databaseEventListener);
	StartTimer<>(
		+[]() -> f64
		{
			static bool pending = false;
			if (pending || !KZDatabaseService::IsReady())
			{
				return 60.0;
			}
			pending = true;
			Transaction txn;
			// Bounded and indexed on both engines; no unbounded fleet-wide purge.
			txn.queries.push_back(KZ::analytics::evidence::ExpireSQL(std::time(nullptr)));
			KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
				txn, [](std::vector<ISQLQuery *>) { pending = false; }, [](std::string, int) { pending = false; });
			return 60.0;
		},
		60.0, true, true);
}

void KZ::jumptop::OnJumpFinish(KZPlayer *player, Jump *jump)
{
	if (!player || player->IsFakeClient() || player->IsCSTV() || !KZDatabaseService::IsReady())
	{
		return;
	}
	if (!jump->IsValid() || jump->IsFailstat())
	{
		return;
	}
	i32 jumpType = jump->GetJumpType();
	f32 distance = jump->GetDistance();
	if (!PassesDistanceRules(jumpType, distance, jump->GetOffset()))
	{
		return;
	}
	if (!KZ::style::CanRankJumps(player) || player->anticheatService->isBanned)
	{
		return;
	}
	// Бинды поворота на нашем флоте разрешены (kz_allow_turnbinds), но в топ прыжки с ними не
	// идут: в GOKZ +left/+right инвалидирует прыжок, а cl_yawspeed даёт идеальный поворот.
	if (UsedTurnbinds(jump))
	{
		return;
	}
	i32 modeID = KZ::mode::GetModeInfo(player->modeService).databaseID;
	if (modeID < 0)
	{
		return;
	}
	PlayerCache *cache = GetCache(player);
	if (!cache)
	{
		return;
	}

	const bool nopre = KZ::style::HasNopre(player);
	i32 block = (i32)jump->GetBlock();
	i32 direction = jump->GetDirection();
	const bool canRegister = player->CanRegisterRecords();
	bool categories[2] = {true, block > 0};
	bool isPB[2] = {};
	for (i32 c = 0; c < 2; c++)
	{
		if (!categories[c])
		{
			continue;
		}
		bool isBlock = c == 1;
		i32 rowBlock = isBlock ? block : 0;
		u32 key = CacheKey(modeID, jumpType, isBlock, direction, nopre);
		auto it = cache->bests.find(key);
		if (it == cache->bests.end() || IsBetter(isBlock, rowBlock, distance, it->second.block, it->second.distance))
		{
			if (!canRegister)
			{
				auto previous = cache->unregisteredBests.find(key);
				if (previous == cache->unregisteredBests.end()
					|| IsBetter(isBlock, rowBlock, distance, previous->second.block, previous->second.distance))
				{
					cache->unregisteredBests[key] = {rowBlock, distance, -1, 0.0, 0.0, {}};
					isPB[c] = true;
				}
				continue;
			}
			isPB[c] = true;
			cache->bests[key] = {rowBlock,
								 distance,
								 jump->GetStrafeCount(),
								 (f64)jump->GetSync(),
								 (f64)jump->GetTakeoffSpeed(),
								 g_pKZUtils->GetCurrentMapName().Get()};
		}
	}
	if (!isPB[0] && !isPB[1])
	{
		return;
	}

	if (!canRegister)
	{
		player->languageService->PrintChat(true, false, "Record Not Registered");
		return;
	}

	UUID_t replayUuid = player->recordingService->GetLastJumpUUID();
	auto qualification = std::make_shared<ReplayQualification>(
		ReplayQualification {replayUuid.ToString(), {player->GetSteamId64(), nopre}, isPB[0] + isPB[1]});
	player->recordingService->MarkJumpForJumptop(replayUuid, jump,
		[qualification](std::vector<char> &&buffer) { qualification->Offer(std::move(buffer)); });
	std::string details = BuildDetails(player, jump, qualification->uuid.c_str());

	for (i32 c = 0; c < 2; c++)
	{
		if (isPB[c])
		{
			SubmitPB(player, modeID, jumpType, c == 1, c == 1 ? block : 0, direction, nopre, jump, qualification, details);
		}
	}
}

void KZ::jumptop::StoreMovementEvidence(const UUID_t &uuid, const std::vector<char> &buffer, u64 steamId, const std::string &mapName, int endTick,
										std::function<void(bool)> done)
{
	if (!KZDatabaseService::IsReady() || !KZ::analytics::evidence::CanStore(buffer.size(), endTick))
	{
		done(false);
		return;
	}
	auto *db = KZDatabaseService::GetDatabaseConnection();
	const std::string encoded = macaron::Base64::Encode(std::string(buffer.begin(), buffer.end()));
	const std::string query = "INSERT INTO KzMovementEvidenceReplays (ReplayUUID,Data,SteamID64,MapName,EndTick,ExpiresAt) VALUES ('"
							  + uuid.ToString() + "','" + encoded + "'," + std::to_string(steamId) + ",'" + db->Escape(mapName.c_str()) + "',"
							  + std::to_string(endTick) + "," + std::to_string(std::time(nullptr) + KZ::analytics::evidence::ttlSeconds) + ")";
	Transaction txn;
	txn.queries.push_back(query);
	db->ExecuteTransaction(
		txn, [done](std::vector<ISQLQuery *>) { done(true); },
		[done](std::string error, int)
		{
			KZ_LOG_WARN(LogChannel::DB, "[analytics] replay evidence insert failed: %s\n", error.c_str());
			done(false);
		});
}

/*
 * Реплей прыжка: локальный файл (свой инстанс) либо base64 из базы → downloads/ → штатный плеер.
 */
static bool HasLocalJumpReplay(const std::string &uuid)
{
	char local[512], downloaded[512];
	V_snprintf(local, sizeof(local), KZ_REPLAY_PATH "/%s.replay", uuid.c_str());
	V_snprintf(downloaded, sizeof(downloaded), KZ_REPLAY_DOWNLOADS_PATH "/%s.replay", uuid.c_str());
	return g_pFullFileSystem->FileExists(local) || g_pFullFileSystem->FileExists(downloaded);
}

static_function void PlayJumpReplay(KZPlayer *player, const std::string &uuid, bool evidence = false, bool styled = false)
{
	if (!player->RequirePrimeForReplay())
	{
		return;
	}
	UUID_t parsed;
	if (!UUID_t::FromString(uuid.c_str(), &parsed))
	{
		player->languageService->PrintChat(true, false, "Jumptop - No Replay");
		return;
	}
	std::string clean = parsed.ToString();
	if (!evidence && HasLocalJumpReplay(clean))
	{
		KZ::replaysystem::commands::LoadReplay(player, clean.c_str());
		return;
	}
	if (!KZDatabaseService::IsReady())
	{
		player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
		return;
	}

	char query[256];
	V_snprintf(query, sizeof(query), sql_jumptop_replay_fetch, JumpReplayTable(styled), clean.c_str());
	Transaction txn;
	txn.queries.push_back(evidence ? KZ::analytics::evidence::FetchSQL(clean, std::time(nullptr)) : std::string(query));
	CPlayerUserId userID = player->GetClient()->GetUserID();
	// clang-format off
	KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
		txn,
		[userID, clean, evidence](std::vector<ISQLQuery *> queries)
		{
			KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
			if (!player)
			{
				return;
			}
			ISQLResult *result = queries[0]->GetResultSet();
			if (!result || !result->FetchRow())
			{
				player->languageService->PrintChat(true, false, "Jumptop - No Replay");
				return;
			}
			// Recheck after async DB latency; an already downloaded file cannot bypass TTL.
			if (evidence && result->GetInt64(1) <= (long long)std::time(nullptr))
			{
				player->languageService->PrintChat(true, false, "Jumptop - No Replay");
				return;
			}
			size_t len = 0;
			const char *data = result->GetString(0, &len);
			std::string decoded;
			if (!data || (evidence && len > KZ::analytics::evidence::maxEncodedBytes)
				|| !macaron::Base64::Decode(std::string(data, len), decoded).empty() || decoded.empty()
				|| (evidence && decoded.size() > KZ::analytics::evidence::maxBytes))
			{
				KZ_LOG_WARN(LogChannel::DB, "[cyb] jumptop_replay_bad_data replay=%s\n", clean.c_str());
				player->languageService->PrintChat(true, false, "Jumptop - No Replay");
				return;
			}
			char path[512];
			V_snprintf(path, sizeof(path), KZ_REPLAY_DOWNLOADS_PATH "/%s.replay", clean.c_str());
			if (!utils::WriteBufferToFile(path, std::vector<char>(decoded.begin(), decoded.end())))
			{
				player->languageService->PrintChat(true, false, "Jumptop - No Replay");
				return;
			}
			KZ::replaysystem::commands::LoadReplay(player, clean.c_str());
		},
		[userID](std::string error, int failIndex)
		{
			KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
			if (player)
			{
				player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
			}
		});
	// clang-format on
}

/*
 * Полная статистика прыжка из базы — в формате обычного отчёта о прыжке в консоли
 * (KZJumpstatsService::PrintJumpToConsole): сводка, две строки деталей, таблица стрейфов, график.
 * Сверху строка джамптопа (номер, карта, сервер, дата), снизу SteamID и UUID реплея.
 */
struct StoredJump
{
	i32 id;
	u64 steamID64;
	std::string alias, style;
	i32 mode;
	i32 type;
	bool isBlock;
	i32 block;
	f64 distance;
	std::string map;
	std::string server;
	std::string replay;
	std::string created;
	bool removed;
	std::string details;
	i32 direction = -1; // -1 — строка записана без направления
};

static_function f64 JsonNum(const nlohmann::json &j, const char *key, f64 def = 0.0)
{
	auto it = j.find(key);
	return (it != j.end() && it->is_number()) ? it->get<f64>() : def;
}

static_function std::string JsonStr(const nlohmann::json &j, const char *key)
{
	auto it = j.find(key);
	return (it != j.end() && it->is_string()) ? it->get<std::string>() : "";
}

// Как Jump::GetReleaseString(false): отпускание W относительно отрыва, в тиках.
static_function std::string ReleaseString(f64 ticks)
{
	if (ticks < -20)
	{
		return "";
	}
	if (ticks > 10)
	{
		return " | ✗ W";
	}
	if (ticks == 0)
	{
		return " | ✓ W";
	}
	char buf[64];
	V_snprintf(buf, sizeof(buf), " | %s%.1f W", ticks > 0 ? "+" : "", ticks);
	return buf;
}

static_global const char *storedColumnKeys[] = {"#.",
												"Sync",
												"Gain",
												"",
												"Loss",
												"",
												"Max",
												"Air Time",
												"Bad Angles (Short)",
												"Overlap (Short)",
												"Dead Air (Short)",
												"Width (Short)",
												"Average Gain (Short)",
												"Gain Efficiency (Short)",
												"Angle Ratio"};

static_function void PrintStoredJumpReport(KZPlayer *target, const StoredJump &s)
{
	const char *lang = target->languageService->GetLanguage();
	std::string typeLongName = TypeName(s.type, s.direction, false);
	const char *typeLong = typeLongName.c_str();
	std::string modeName = ModeShortName(s.mode) + (s.style.empty() ? "" : " · " + s.style);

	char head[512];
	char blockPart[32] = "";
	if (s.isBlock)
	{
		V_snprintf(blockPart, sizeof(blockPart), " · %d block", s.block);
	}
	std::string typeName = TypeName(s.type, s.direction, true);
	V_snprintf(head, sizeof(head), "\n[Jumptop #%d] %s%s · %s · %s · %s · %s%s\n", s.id, typeName.c_str(), blockPart, modeName.c_str(), s.map.c_str(),
			   s.server.c_str(), s.created.c_str(), s.removed ? " · REMOVED" : "");
	utils::PrintConsole(target->GetController(), "%s", head);

	nlohmann::json d = nlohmann::json::parse(s.details, nullptr, false);
	if (d.is_discarded() || !d.is_object())
	{
		d = nlohmann::json::object();
	}

	target->languageService->PrintConsole(false, false, "Jumpstats Report - Console Summary", s.alias.c_str(), s.distance, typeLong, "");

	std::string modeStyle = JsonStr(d, "mode");
	if (modeStyle.empty())
	{
		modeStyle = modeName;
	}
	// Направление — как в живом отчёте; у строк до cyb.316 его нет вовсе.
	if (s.direction >= 0)
	{
		modeStyle += KZLanguageService::PrepareMessageWithLang(lang, "Jumpstat Report - Console Segment - Direction",
															   KZ::jumpstats::direction::Name(s.direction));
	}
	std::string blockStr, edgeStr, landingEdgeStr, missStr;
	if (JsonNum(d, "edge", -1.0) >= 0.0)
	{
		edgeStr = KZLanguageService::PrepareMessageWithLang(lang, "Jumpstat Report - Console Segment - Edge", JsonNum(d, "edge"));
	}
	if (JsonNum(d, "landingEdge") > 0.0)
	{
		landingEdgeStr =
			KZLanguageService::PrepareMessageWithLang(lang, "Jumpstat Report - Console Segment - Landing Edge", JsonNum(d, "landingEdge"));
	}
	if (JsonNum(d, "block") > 0.0)
	{
		blockStr = KZLanguageService::PrepareMessageWithLang(lang, "Jumpstat Report - Console Segment - Block", JsonNum(d, "block"));
	}
	if (JsonNum(d, "miss") > 0.0)
	{
		missStr = KZLanguageService::PrepareMessageWithLang(lang, "Jumpstat Report - Console Segment - Miss", JsonNum(d, "miss"));
	}
	std::string releaseStr;
	if ((s.type == JumpType_LongJump || s.type == JumpType_LadderJump || s.type == JumpType_WeirdJump) && d.contains("releaseTicks"))
	{
		releaseStr = ReleaseString(JsonNum(d, "releaseTicks"));
	}
	i32 strafeCount = (i32)JsonNum(d, "strafes");
	// clang-format off
	target->languageService->PrintConsole(false, false, "Jumpstat Report - Console Details 1",
		modeStyle.c_str(),
		blockStr.c_str(),
		edgeStr.c_str(),
		landingEdgeStr.c_str(),
		missStr.c_str(),
		strafeCount,
		KZLanguageService::PrepareMessageWithLang(lang, strafeCount > 1 ? "Strafes" : "Strafe").c_str(),
		JsonNum(d, "sync") * 100.0,
		JsonNum(d, "pre"),
		JsonNum(d, "max"),
		JsonNum(d, "badAngles") * 100.0,
		JsonNum(d, "overlap") * 100.0,
		JsonNum(d, "deadAir") * 100.0,
		JsonNum(d, "height"),
		releaseStr.c_str()
	);
	target->languageService->PrintConsole(false, false, "Jumpstat Report - Console Details 2",
		JsonNum(d, "gainEff") * 100.0,
		JsonNum(d, "airPath"),
		JsonNum(d, "deviation"),
		JsonNum(d, "width"),
		JsonNum(d, "airtime"),
		JsonNum(d, "offset"),
		JsonNum(d, "duckEnd"),
		JsonNum(d, "duck")
	);
	// clang-format on

	auto list = d.find("strafeList");
	if (list != d.end() && list->is_array() && !list->empty())
	{
		CUtlString headers[KZ_ARRAYSIZE(storedColumnKeys)];
		for (u32 i = 0; i < KZ_ARRAYSIZE(storedColumnKeys); i++)
		{
			headers[i] = target->languageService->PrepareMessage(storedColumnKeys[i]).c_str();
		}
		utils::Table<KZ_ARRAYSIZE(storedColumnKeys)> table("", headers);
		u32 row = 0;
		for (const nlohmann::json &st : *list)
		{
			if (!st.is_object())
			{
				continue;
			}
			f64 duration = JsonNum(st, "duration");
			f64 gain = JsonNum(st, "gain");
			f64 maxGain = JsonNum(st, "maxGain");
			char num[8], sync[16], gainS[16], extGain[16], loss[16], extLoss[16], maxS[16], dur[16];
			char ba[16], ol[16], da[16], width[16], avgGain[16], gainEff[16], ar[32];
			V_snprintf(num, sizeof(num), "%u.", row + 1);
			V_snprintf(sync, sizeof(sync), "%.0f%%%%", JsonNum(st, "sync") * 100.0);
			V_snprintf(gainS, sizeof(gainS), "%.2f", gain);
			V_snprintf(extGain, sizeof(extGain), "(+%.2f)", fabs(JsonNum(st, "externalGain")));
			V_snprintf(loss, sizeof(loss), "-%.2f", fabs(JsonNum(st, "loss")));
			V_snprintf(extLoss, sizeof(extLoss), "(-%.2f)", fabs(JsonNum(st, "externalLoss")));
			V_snprintf(maxS, sizeof(maxS), "%.2f", JsonNum(st, "maxSpeed"));
			V_snprintf(dur, sizeof(dur), "%.3f", duration);
			V_snprintf(ba, sizeof(ba), "%.1f", JsonNum(st, "badAngles") * ENGINE_FIXED_TICK_RATE);
			V_snprintf(ol, sizeof(ol), "%.1f", JsonNum(st, "overlap") * ENGINE_FIXED_TICK_RATE);
			V_snprintf(da, sizeof(da), "%.1f", JsonNum(st, "deadAir") * ENGINE_FIXED_TICK_RATE);
			V_snprintf(width, sizeof(width), "%.1f", fabs(JsonNum(st, "width")));
			V_snprintf(avgGain, sizeof(avgGain), "%.2f", duration > 0.0 ? gain / duration * ENGINE_FIXED_TICK_INTERVAL : 0.0);
			V_snprintf(gainEff, sizeof(gainEff), "%.0f%%%%", maxGain > 0.0 ? gain / maxGain * 100.0 : 0.0);
			if (st.contains("arAverage"))
			{
				V_snprintf(ar, sizeof(ar), "%.2f/%.2f/%.2f", JsonNum(st, "arAverage"), JsonNum(st, "arMedian"), JsonNum(st, "arMax"));
			}
			else
			{
				V_snprintf(ar, sizeof(ar), "N/A");
			}
			table.SetRow(row, num, sync, gainS, extGain, loss, extLoss, maxS, dur, ba, ol, da, width, avgGain, gainEff, ar);
			row++;
		}
		target->PrintConsole(false, false, table.GetHeader());
		for (u32 i = 0; i < table.GetNumEntries(); i++)
		{
			target->PrintConsole(false, false, table.GetLine(i));
		}
	}

	// График клавиш и мыши — только у прыжков, записанных с cyb.271 (раньше не сохранялся).
	auto graph = d.find("graph");
	if (graph != d.end() && graph->is_object())
	{
		target->languageService->PrintConsole(false, false, "Jumpstat Report - Console Graph - Strafe Keys");
		target->languageService->PrintConsole(false, false, "Jumpstat Report - Console Graph - Left", JsonStr(*graph, "strafeLeft").c_str());
		target->languageService->PrintConsole(false, false, "Jumpstat Report - Console Graph - Right", JsonStr(*graph, "strafeRight").c_str());
		target->languageService->PrintConsole(false, false, "Jumpstat Report - Console Graph - Mouse Movement");
		target->languageService->PrintConsole(false, false, "Jumpstat Report - Console Graph - Left", JsonStr(*graph, "mouseLeft").c_str());
		target->languageService->PrintConsole(false, false, "Jumpstat Report - Console Graph - Right", JsonStr(*graph, "mouseRight").c_str());
	}

	char tail[256];
	V_snprintf(tail, sizeof(tail), "SteamID %llu · replay %s\n\n", s.steamID64, s.replay.empty() ? "—" : s.replay.c_str());
	utils::PrintConsole(target->GetController(), "%s", tail);
}

/*
 * !jumpinfo <id> — строка топа целиком в консоль (разбор на АХК).
 */
static_function void PrintJumpInfo(KZPlayer *player, i32 id, bool andReplay)
{
	if (!KZDatabaseService::IsReady())
	{
		player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
		return;
	}
	char query[1024];
	V_snprintf(query, sizeof(query), sql_jumptop_getjump, JumpTable(id < 0), JumpStorageId(id));
	Transaction txn;
	txn.queries.push_back(query);
	CPlayerUserId userID = player->GetClient()->GetUserID();
	// clang-format off
	KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
		txn,
		[userID, id, andReplay](std::vector<ISQLQuery *> queries)
		{
			KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
			if (!player)
			{
				return;
			}
			ISQLResult *r = queries[0]->GetResultSet();
			if (!r || !r->FetchRow())
			{
				player->languageService->PrintChat(true, false, "Jumptop - Jump Not Found", id);
				return;
			}
			StoredJump sj;
			sj.id = id;
			sj.steamID64 = (u64)r->GetInt64(1);
			sj.alias = r->GetString(2) ? r->GetString(2) : "";
			sj.mode = r->GetInt(3);
			sj.type = r->GetInt(4);
			sj.isBlock = r->GetInt(5) != 0;
			sj.block = r->GetInt(6);
			sj.distance = ResultDouble(r, 7);
			sj.map = r->GetString(15) ? r->GetString(15) : "";
			sj.server = r->GetString(16) ? r->GetString(16) : "";
			sj.replay = r->GetString(17) ? r->GetString(17) : "";
			sj.details = r->GetString(18) ? r->GetString(18) : "";
			sj.removed = r->GetInt(19) != 0;
			sj.created = r->GetString(20) ? r->GetString(20) : "";
			sj.direction = r->GetInt(21);
			sj.style = JumpStyle(id < 0);
			PrintStoredJumpReport(player, sj);

			const std::string &alias = sj.alias;
			const std::string &replay = sj.replay;
			std::string label = JumpLabel(player->languageService->GetLanguage(), sj.type, sj.isBlock, sj.block, sj.distance, sj.direction);
			std::string modeName = ModeShortName(sj.mode) + (sj.style.empty() ? "" : " · " + sj.style);
			player->languageService->PrintChat(true, false, "Jumptop - Info Printed", alias.c_str(), label.c_str(), modeName.c_str(), id);
			if (andReplay && !replay.empty())
			{
				// Топ общий для всех карт, а плеер играет реплей только на его карте — не качаем
				// заведомо отбиваемый файл, а говорим, где прыжок.
				std::string jumpMap = r->GetString(15) ? r->GetString(15) : "";
				if (!KZ_STREQI(jumpMap.c_str(), g_pKZUtils->GetCurrentMapName().Get()))
				{
					player->languageService->PrintChat(true, false, "Jumptop - Replay Other Map", jumpMap.c_str());
					return;
				}
				PlayJumpReplay(player, replay, false, id < 0);
			}
		},
		[userID](std::string error, int failIndex)
		{
			KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
			if (player)
			{
				player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
			}
		});
	// clang-format on
}

/*
 * Меню !jumptop: корень (режим и вид топа листаются A/D + 7 типов) → топ-20 → карточка прыжка
 * (статистика, реплей ботом, полная статистика в консоль). R в топе и карточке — шаг назад.
 */
namespace
{
	MenuHandle g_rootMenu[MAXPLAYERS + 1] = {};
	MenuHandle g_topMenu[MAXPLAYERS + 1] = {};
	MenuHandle g_cardMenu[MAXPLAYERS + 1] = {};
	i32 g_menuMode[MAXPLAYERS + 1] = {};
	bool g_menuBlock[MAXPLAYERS + 1] = {};
	i32 g_menuDir[MAXPLAYERS + 1] = {};
	// Карта прыжка в открытой карточке: реплей играет только на ней, перепроверяем при выборе.
	std::string g_cardMap[MAXPLAYERS + 1];

	// Строки корня: 0 — режим, 1 — вид топа, 2 — направление, дальше типы прыжков по порядку.
	constexpr int rootRowMode = 0;
	constexpr int rootRowBoard = 1;
	constexpr int rootRowDirection = 2;
	constexpr int rootRowFirstType = 3;

	void ResetMenu(MenuHandle *slotMenu)
	{
		if (*slotMenu != kInvalidMenuHandle)
		{
			g_pMenus->DestroyMenu(*slotMenu);
			*slotMenu = kInvalidMenuHandle;
		}
	}

	// R в child возвращает в parent. AddSubMenu ставит связь только вместе с пунктом-ссылкой,
	// а топ и карточка строятся асинхронно после выбора — пункт сразу убираем, связь остаётся.
	void LinkParent(MenuHandle parent, MenuHandle child)
	{
		if (parent == kInvalidMenuHandle || child == kInvalidMenuHandle)
		{
			return;
		}
		int item = g_pMenus->AddSubMenu(parent, "", child, "");
		if (item >= 0)
		{
			g_pMenus->RemoveItem(parent, item);
		}
	}

	bool IsSlotValid(int slot)
	{
		return slot >= 0 && slot <= MAXPLAYERS;
	}

	// Ответ базы пришёл, а игрок уже ушёл из меню, откуда ждал (вышел, открыл другое) — не
	// перебиваем. Без родителя (прямой !jumptop lj) показываем всегда.
	bool StillWaitingIn(int slot, MenuHandle parent, MenuHandle current)
	{
		return parent == kInvalidMenuHandle || (parent == current && g_pMenus->GetActiveMenu(slot) == parent);
	}

	// Цвет тира — как у отчёта о прыжке в чате; пороги режима топа, а не режима смотрящего.
	// Цвет не сбрасываем: значение стоит в конце строки, а сброс ({default}) дал бы жёсткий белый
	// и съел бы подсветку курсора у остальной строки.
	std::string TierColored(KZModeService *tiers, i32 jumpType, f64 distance, f64 pre, bool nopre, const char *text)
	{
		DistanceTier tier = GetJumpDistanceTier(tiers, (JumpType)jumpType, (f32)distance, (f32)pre, nopre);
		if (tier == DistanceTier_None)
		{
			tier = DistanceTier_Meh;
		}
		char tagged[128];
		V_snprintf(tagged, sizeof(tagged), "%s%s", distanceTierColors[tier], text);
		char out[128];
		if (!utils::CFormat(out, sizeof(out), tagged))
		{
			return text;
		}
		// CFormat ставит пробел в начало (для чата) — в меню он лишний.
		return out[0] == ' ' ? out + 1 : out;
	}

	// «2026-10-09 12:34:56» → «09.10.2026».
	std::string ShortDate(const char *created)
	{
		if (!created || V_strlen(created) < 10)
		{
			return "";
		}
		char buf[16];
		V_snprintf(buf, sizeof(buf), "%.2s.%.2s.%.4s", created + 8, created + 5, created);
		return buf;
	}

	void OpenRootMenu(KZPlayer *player, i32 modeID, bool isBlock, i32 direction);
	void ShowTop(KZPlayer *player, i32 modeID, i32 jumpType, bool isBlock, i32 direction, bool nopre);

	void OnCardMenuSelect(MenuHandle menu, int slot, int item)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(CPlayerSlot(slot));
		const char *info = g_pMenus->GetItemInfo(menu, item);
		if (!player || !info || !info[0] || !IsSlotValid(slot))
		{
			return;
		}
		std::string action = info;
		if (action.rfind("c:", 0) == 0)
		{
			PrintJumpInfo(player, V_StringToInt32(action.c_str() + 2, 0), false);
		}
		else if (action.rfind("r:", 0) == 0 || action.rfind("n:", 0) == 0)
		{
			// Карточка могла пережить смену карты, пока висела.
			if (!KZ_STREQI(g_cardMap[slot].c_str(), g_pKZUtils->GetCurrentMapName().Get()))
			{
				player->languageService->PrintChat(true, false, "Jumptop - Replay Other Map", g_cardMap[slot].c_str());
				return;
			}
			g_pMenus->CancelMenu(slot);
			PlayJumpReplay(player, action.substr(2), false, action[0] == 'n');
		}
	}

	void OpenCard(KZPlayer *player, i32 id, MenuHandle parent)
	{
		if (!KZDatabaseService::IsReady())
		{
			player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
			return;
		}
		char query[1024];
		V_snprintf(query, sizeof(query), sql_jumptop_getjump, JumpTable(id < 0), JumpStorageId(id));
		Transaction txn;
		txn.queries.push_back(query);
		CPlayerUserId userID = player->GetClient()->GetUserID();
		// clang-format off
		KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
			txn,
			[userID, id, parent](std::vector<ISQLQuery *> queries)
			{
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (!player || g_pMenus == nullptr)
				{
					return;
				}
				int slot = player->GetPlayerSlot().Get();
				if (!IsSlotValid(slot))
				{
					return;
				}
				if (!StillWaitingIn(slot, parent, g_topMenu[slot]))
				{
					return;
				}
				ISQLResult *r = queries[0]->GetResultSet();
				// Снятый админом, пока висел топ, — как не найденный.
				if (!r || !r->FetchRow() || r->GetInt(19) != 0)
				{
					player->languageService->PrintChat(true, false, "Jumptop - Jump Not Found", id);
					return;
				}
				const char *lang = player->languageService->GetLanguage();
				std::string alias = r->GetString(2) ? r->GetString(2) : "";
				i32 type = r->GetInt(4);
				bool isBlock = r->GetInt(5) != 0;
				i32 block = r->GetInt(6);
				f64 distance = ResultDouble(r, 7);
				std::string map = r->GetString(15) ? r->GetString(15) : "";
				std::string replay = r->GetString(17) ? r->GetString(17) : "";
				std::string typeName = TypeName(type, r->GetInt(21), true);
				const char *typeStr = typeName.c_str();

				char title[192];
				if (isBlock)
				{
					std::string blockWord = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Block Word");
					V_snprintf(title, sizeof(title), "%s · %s %d %s (%.2f)", alias.c_str(), typeStr, block, blockWord.c_str(), distance);
				}
				else
				{
					V_snprintf(title, sizeof(title), "%s · %s %.2f", alias.c_str(), typeStr, distance);
				}

				ResetMenu(&g_cardMenu[slot]);
				MenuHandle m = g_pMenus->CreateMenu(MenuType::Default, title, &OnCardMenuSelect);
				if (m == kInvalidMenuHandle)
				{
					return;
				}
				std::string date = ShortDate(r->GetString(20));
				std::string where = date.empty() ? map : map + " · " + date;
				g_pMenus->AddItem(m, where.c_str(), "", true);
				std::string stats1 = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Card Stats", r->GetInt(8), ResultDouble(r, 9) * 100.0);
				g_pMenus->AddItem(m, stats1.c_str(), "", true);
				std::string stats2 = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Card Speed", ResultDouble(r, 10), ResultDouble(r, 11));
				g_pMenus->AddItem(m, stats2.c_str(), "", true);

				g_cardMap[slot] = map;
				int startItem = 4;
				if (replay.empty())
				{
					std::string text = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Card No Replay");
					g_pMenus->AddItem(m, text.c_str(), "", true);
				}
				else if (!KZ_STREQI(map.c_str(), g_pKZUtils->GetCurrentMapName().Get()))
				{
					std::string text = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Card Replay Other Map", map.c_str());
					g_pMenus->AddItem(m, text.c_str(), "", true);
				}
				else
				{
					std::string text = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Card Replay");
					std::string info = (id < 0 ? "n:" : "r:") + replay;
					startItem = g_pMenus->AddItem(m, text.c_str(), info.c_str(), false);
				}
				std::string consoleText = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Card Console");
				char info[24];
				V_snprintf(info, sizeof(info), "c:%d", id);
				g_pMenus->AddItem(m, consoleText.c_str(), info, false);

				// Первые строки — справка, курсор сразу на действии (реплей, если он доступен).
				g_pMenus->SetStartItem(m, startItem);
				g_pMenus->SetCloseOnSelect(m, false);
				if (parent != kInvalidMenuHandle)
				{
					LinkParent(parent, m);
				}
				g_cardMenu[slot] = m;
				g_pMenus->DisplayMenu(m, slot, 0);
			},
			[userID](std::string error, int failIndex)
			{
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (player)
				{
					player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
				}
			});
		// clang-format on
	}

	void OnTopMenuSelect(MenuHandle menu, int slot, int item)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(CPlayerSlot(slot));
		const char *info = g_pMenus->GetItemInfo(menu, item);
		if (!player || !info || !info[0])
		{
			return;
		}
		// Вернувшись из карточки по R, курсор встанет на тот же прыжок.
		g_pMenus->SetStartItem(menu, item);
		OpenCard(player, V_StringToInt32(info, 0), menu);
	}

	void ShowTop(KZPlayer *player, i32 modeID, i32 jumpType, bool isBlock, i32 direction, bool nopre, MenuHandle parent)
	{
		if (!KZDatabaseService::IsReady())
		{
			player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
			return;
		}
		char query[2048];
		V_snprintf(query, sizeof(query), sql_jumptop_gettop, JumpReplayTable(nopre), JumpTable(nopre), modeID, jumpType, isBlock ? 1 : 0, direction,
				   KZ::jumptop::topCount);
		Transaction txn;
		txn.queries.push_back(query);
		CPlayerUserId userID = player->GetClient()->GetUserID();
		// clang-format off
		KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
			txn,
			[userID, modeID, jumpType, isBlock, direction, nopre, parent](std::vector<ISQLQuery *> queries)
			{
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (!player)
				{
					return;
				}
				const char *lang = player->languageService->GetLanguage();
				std::string mode = ModeShortName(modeID) + (nopre ? " · NOPRE" : "");
				std::string kind = KZLanguageService::PrepareMessageWithLang(lang, isBlock ? "Jumptop - Kind Block" : "Jumptop - Kind Distance");
				std::string typeName = TypeName(jumpType, direction, false);
				std::string typeShort = TypeName(jumpType, direction, true);
				std::string title = KZLanguageService::PrepareMessageWithLang(lang, isBlock ? "Jumptop - Top Title Block" : "Jumptop - Top Title",
																			  typeName.c_str(), mode.c_str());
				std::string blockWord = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Block Word");

				// Пороги тиров — у сервиса режима ТОПА (смотрящий может стоять в другом режиме).
				// Сервис временный: только для GetDistanceTier, без Init — как в смене режима.
				auto modeInfo = KZ::mode::GetModeInfoFromDatabaseID(modeID);
				KZModeService *tiers = modeInfo.factory ? modeInfo.factory(player) : nullptr;

				ISQLResult *r = queries[0]->GetResultSet();
				std::vector<std::pair<std::string, std::string>> rows;
				utils::PrintConsole(player->GetController(), "\n%s\n", title.c_str());
				i32 place = 0;
				while (r && r->FetchRow())
				{
					place++;
					i32 id = PublicJumpId(r->GetInt(0), nopre);
					std::string alias = r->GetString(2) ? r->GetString(2) : "";
					i32 block = r->GetInt(3);
					f64 distance = ResultDouble(r, 4);
					f64 pre = ResultDouble(r, 7);
					const char *map = r->GetString(11) ? r->GetString(11) : "";
					char value[64];
					if (isBlock)
					{
						V_snprintf(value, sizeof(value), "%d %s (%.2f)", block, blockWord.c_str(), distance);
					}
					else
					{
						V_snprintf(value, sizeof(value), "%.2f", distance);
					}
					std::string colored = TierColored(tiers, jumpType, distance, pre, nopre, value);
					char text[256];
					V_snprintf(text, sizeof(text), "%d. %s  ·  %s", place, alias.c_str(), colored.c_str());
					char info[16];
					V_snprintf(info, sizeof(info), "%d", id);
					rows.emplace_back(text, info);
					char blockPrefix[32] = "";
					if (isBlock)
					{
						V_snprintf(blockPrefix, sizeof(blockPrefix), "%d %s ", block, blockWord.c_str());
					}
					utils::PrintConsole(player->GetController(),
										"%2d. %s%.4f  %s  | %s | %d Strafes | %.1f%% Sync | %.2f Pre | %.2f Max | %.3f Airtime | !jumpinfo %d\n",
										place, blockPrefix, distance, alias.c_str(), map, r->GetInt(5), ResultDouble(r, 6) * 100.0, pre,
										ResultDouble(r, 8), ResultDouble(r, 9), id);
				}
				delete tiers;
				if (rows.empty())
				{
					player->languageService->PrintChat(true, false, "Jumptop - Empty", typeShort.c_str(), kind.c_str(), mode.c_str());
					return;
				}
				int slot = player->GetPlayerSlot().Get();
				if (g_pMenus == nullptr || !IsSlotValid(slot))
				{
					player->languageService->PrintChat(true, false, "Jumptop - See Console");
					return;
				}
				if (!StillWaitingIn(slot, parent, g_rootMenu[slot]))
				{
					return;
				}
				ResetMenu(&g_cardMenu[slot]);
				ResetMenu(&g_topMenu[slot]);
				MenuHandle m = g_pMenus->CreateMenu(MenuType::Default, title.c_str(), &OnTopMenuSelect);
				if (m == kInvalidMenuHandle)
				{
					return;
				}
				for (auto &row : rows)
				{
					g_pMenus->AddItem(m, row.first.c_str(), row.second.c_str(), false);
				}
				g_pMenus->SetCloseOnSelect(m, false);
				if (parent != kInvalidMenuHandle)
				{
					LinkParent(parent, m);
				}
				g_topMenu[slot] = m;
				g_pMenus->DisplayMenu(m, slot, 0);
			},
			[userID](std::string error, int failIndex)
			{
				KZ_LOG_ERROR(LogChannel::DB, "[cyb] jumptop_top_failed error=%s\n", error.c_str());
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (player)
				{
					player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
				}
			});
		// clang-format on
	}

	void ShowTop(KZPlayer *player, i32 modeID, i32 jumpType, bool isBlock, i32 direction, bool nopre)
	{
		ShowTop(player, modeID, jumpType, isBlock, direction, nopre, kInvalidMenuHandle);
	}

	// Следующий/предыдущий режим джамптопа из загруженных (dir = +1/-1).
	i32 StepModeID(i32 modeID, i32 dir)
	{
		i32 count = KZ_ARRAYSIZE(jumptopModes);
		i32 current = -1;
		for (i32 i = 0; i < count; i++)
		{
			if (KZ::mode::GetModeInfo(CUtlString(jumptopModes[i])).databaseID == modeID)
			{
				current = i;
			}
		}
		if (current < 0)
		{
			current = dir > 0 ? count - 1 : 0;
		}
		for (i32 step = 1; step <= count; step++)
		{
			i32 id = KZ::mode::GetModeInfo(CUtlString(jumptopModes[((current + dir * step) % count + count) % count])).databaseID;
			if (id >= 0)
			{
				return id;
			}
		}
		return modeID;
	}

	std::string RootModeText(const char *lang, i32 modeID)
	{
		return KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Menu Mode", ModeShortName(modeID).c_str());
	}

	std::string RootBoardText(const char *lang, bool isBlock)
	{
		return KZLanguageService::PrepareMessageWithLang(lang, isBlock ? "Jumptop - Menu Board Block" : "Jumptop - Menu Board Distance");
	}

	std::string RootDirectionText(const char *lang, i32 direction)
	{
		return KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Menu Direction", KZ::jumpstats::direction::Name(direction));
	}

	// A/D на строках режима и вида топа; E на них (и чат-меню, где A/D нет) — шаг вперёд.
	void StepRootRow(MenuHandle menu, int slot, int item, i32 dir)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(CPlayerSlot(slot));
		if (!player || !IsSlotValid(slot))
		{
			return;
		}
		const char *lang = player->languageService->GetLanguage();
		if (item == rootRowMode)
		{
			g_menuMode[slot] = StepModeID(g_menuMode[slot], dir);
			g_pMenus->SetItemText(menu, item, RootModeText(lang, g_menuMode[slot]).c_str());
		}
		else if (item == rootRowBoard)
		{
			g_menuBlock[slot] = !g_menuBlock[slot];
			g_pMenus->SetItemText(menu, item, RootBoardText(lang, g_menuBlock[slot]).c_str());
		}
		else if (item == rootRowDirection)
		{
			i32 count = KZ::jumpstats::direction::Count;
			g_menuDir[slot] = ((g_menuDir[slot] + dir) % count + count) % count;
			g_pMenus->SetItemText(menu, item, RootDirectionText(lang, g_menuDir[slot]).c_str());
		}
	}

	void OnRootMenuAdjust(MenuHandle menu, int slot, int item, float delta, float minValue, float maxValue)
	{
		StepRootRow(menu, slot, item, delta < 0 ? -1 : 1);
	}

	void OnRootMenuSelect(MenuHandle menu, int slot, int item)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(CPlayerSlot(slot));
		const char *info = g_pMenus->GetItemInfo(menu, item);
		if (!player || !info || !info[0] || !IsSlotValid(slot))
		{
			return;
		}
		if (item == rootRowMode || item == rootRowBoard || item == rootRowDirection)
		{
			StepRootRow(menu, slot, item, 1);
			return;
		}
		i32 type = V_StringToInt32(info, -1);
		if (type < 0)
		{
			return;
		}
		// Вернувшись из топа по R, курсор встанет на тот же тип.
		g_pMenus->SetStartItem(menu, item);
		ShowTop(player, g_menuMode[slot], type, g_menuBlock[slot], g_menuDir[slot], IsCkz(g_menuMode[slot]) && KZ::style::HasNopre(player), menu);
	}

	void OpenRootMenu(KZPlayer *player, i32 modeID, bool isBlock, i32 direction)
	{
		int slot = player->GetPlayerSlot().Get();
		if (!IsSlotValid(slot))
		{
			return;
		}
		ResetMenu(&g_cardMenu[slot]);
		ResetMenu(&g_topMenu[slot]);
		ResetMenu(&g_rootMenu[slot]);
		g_menuMode[slot] = modeID;
		g_menuBlock[slot] = isBlock;
		g_menuDir[slot] = ClampDirection(direction);
		const char *lang = player->languageService->GetLanguage();
		std::string title = KZLanguageService::PrepareMessageWithLang(lang, "Jumptop - Menu Title");
		MenuHandle m = g_pMenus->CreateMenu(MenuType::Default, title.c_str(), &OnRootMenuSelect);
		if (m == kInvalidMenuHandle)
		{
			return;
		}
		// Значение строк держим сами (g_menuMode/g_menuBlock), границы движку не нужны.
		g_pMenus->AddAdjustableItem(m, RootModeText(lang, modeID).c_str(), "mode", 1.0f, -1.0f, 1.0f);
		g_pMenus->AddAdjustableItem(m, RootBoardText(lang, isBlock).c_str(), "board", 1.0f, -1.0f, 1.0f);
		g_pMenus->AddAdjustableItem(m, RootDirectionText(lang, g_menuDir[slot]).c_str(), "dir", 1.0f, -1.0f, 1.0f);
		for (i32 type = JumpType_LongJump; type <= JumpType_Jumpbug; type++)
		{
			char info[8];
			V_snprintf(info, sizeof(info), "%d", type);
			g_pMenus->AddItem(m, jumpTypeStr[type], info, false);
		}
		g_pMenus->SetAdjustCallback(m, &OnRootMenuAdjust);
		g_pMenus->SetStartItem(m, rootRowFirstType);
		g_pMenus->SetCloseOnSelect(m, false);
		g_rootMenu[slot] = m;
		g_pMenus->DisplayMenu(m, slot, 0);
	}

	i32 ParseJumpType(const char *arg)
	{
		for (i32 type = JumpType_LongJump; type <= JumpType_Jumpbug; type++)
		{
			if (KZ_STREQI(arg, jumpTypeShortStr[type]))
			{
				return type;
			}
		}
		return -1;
	}

	i32 ParseModeID(const char *arg)
	{
		for (const char *mode : jumptopModes)
		{
			if (KZ_STREQI(arg, mode))
			{
				return KZ::mode::GetModeInfo(CUtlString(mode)).databaseID;
			}
		}
		return -1;
	}

	void PrintPlayerBests(KZPlayer *player, u64 steamID64, std::string alias, i32 modeID, bool nopre)
	{
		if (!KZDatabaseService::IsReady())
		{
			player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
			return;
		}
		char query[1024];
		V_snprintf(query, sizeof(query), sql_jumptop_getplayerbests, JumpTable(nopre), steamID64, modeID);
		Transaction txn;
		txn.queries.push_back(query);
		CPlayerUserId userID = player->GetClient()->GetUserID();
		// clang-format off
		KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
			txn,
			[userID, alias, modeID, nopre](std::vector<ISQLQuery *> queries)
			{
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (!player)
				{
					return;
				}
				const char *lang = player->languageService->GetLanguage();
				std::string mode = ModeShortName(modeID) + (nopre ? " · NOPRE" : "");
				ISQLResult *r = queries[0]->GetResultSet();
				std::string line;
				i32 count = 0;
				while (r && r->FetchRow())
				{
					std::string label = JumpLabel(lang, r->GetInt(1), r->GetInt(2) != 0, r->GetInt(3), ResultDouble(r, 4), r->GetInt(11));
					const char *map = r->GetString(10) ? r->GetString(10) : "";
					utils::PrintConsole(player->GetController(), "[jumptop #%d] %s %s | %s | strafes %d | sync %.1f%% | pre %.2f | max %.2f | air %.3f\n",
										PublicJumpId(r->GetInt(0), nopre), label.c_str(), mode.c_str(), map, r->GetInt(5), ResultDouble(r, 6) * 100.0, ResultDouble(r, 7),
										ResultDouble(r, 8), ResultDouble(r, 9));
					if (!line.empty())
					{
						line += "{grey}, {default}";
					}
					line += label;
					count++;
				}
				if (count == 0)
				{
					player->languageService->PrintChat(true, false, "Jumptop - No PBs", alias.c_str(), mode.c_str());
					return;
				}
				player->languageService->PrintChat(true, false, "Jumptop - PBs", alias.c_str(), mode.c_str(), line.c_str());
			},
			[userID](std::string error, int failIndex)
			{
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (player)
				{
					player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
				}
			});
		// clang-format on
	}
} // namespace

// !jumptop [тип] [block] [режим] — без аргументов меню; с типом сразу топ.
// === Окно !jumptop (общее panorama-окно, layout/gsmenu.cpp) =====================================
//
// Вкладки типов прыжков, «дистанция/блоки», режимы; таблица (лучший прыжок каждого игрока) листается
// по 10 у себя; ▶ — реплей прыжка (!jumpreplay); под чертой — свой рекорд из кэша PB. Прежнее
// cs2menus-меню остаётся запасным путём, когда панорама недоступна.
namespace
{
	constexpr i32 kJumptopWindowLimit = 50;

	struct JumptopRow
	{
		i32 id;
		u64 steamID64;
		std::string alias, map;
		i32 block, strafes;
		f64 distance, sync, pre;
		bool replay;
	};

	struct PersonalJumpTarget
	{
		u64 steamID64 {};
		std::string alias;
	};

	struct JumptopView
	{
		i32 modeID = -1, jumpType = JumpType_LongJump, page = 0;
		i32 direction = KZ::jumpstats::direction::Forward;
		bool isBlock = false;
		bool nopre = false;
		bool loading = true;
		std::optional<PersonalJumpTarget> personal;
		u64 pendingQuery = 0; // ответ показываем только на последний запрос
		std::vector<JumptopRow> rows;
		JumptopRow own {};
		i32 shownOwnReplay = 0;
		std::vector<i32> shownIds; // строка на экране -> ID прыжка
	};

	JumptopView g_jtView[MAXPLAYERS + 1];
	u64 g_jtQuerySeq = 0;

	const char *JumpWindowOwner(const JumptopView &view)
	{
		return view.personal ? "jspb" : "jumptop";
	}

	JumptopRow ReadJumptopRow(ISQLResult *result, bool nopre)
	{
		JumptopRow row {};
		row.id = PublicJumpId(result->GetInt(0), nopre);
		row.steamID64 = (u64)result->GetInt64(1);
		row.alias = result->GetString(2) ? result->GetString(2) : "";
		row.block = result->GetInt(3);
		row.distance = ResultDouble(result, 4);
		row.strafes = result->GetInt(5);
		row.sync = ResultDouble(result, 6);
		row.pre = ResultDouble(result, 7);
		const char *replay = result->GetString(10);
		UUID_t uuid;
		row.replay = replay && UUID_t::FromString(replay, &uuid)
			&& (result->GetInt(12) != 0 || HasLocalJumpReplay(uuid.ToString()));
		row.map = result->GetString(11) ? result->GetString(11) : "";
		return row;
	}

	bool QueryJumptopWindow(KZPlayer *player);

	std::string JumpDistanceText(const JumptopRow &r, bool isBlock, bool personal = false)
	{
		char buf[48];
		if (isBlock)
		{
			V_snprintf(buf, sizeof(buf), "%d (%.2f)", r.block, r.distance);
		}
		else
		{
			V_snprintf(buf, sizeof(buf), personal ? "%.4f" : "%.3f", r.distance);
		}
		return buf;
	}

	std::string JumpSyncText(f64 sync)
	{
		char buf[16];
		V_snprintf(buf, sizeof(buf), "%.0f%%", sync * 100.0);
		return buf;
	}

	std::string JumpPreText(f64 pre)
	{
		char buf[16];
		V_snprintf(buf, sizeof(buf), "%.1f", pre);
		return buf;
	}

	bool RenderJumptopWindow(KZPlayer *player);

	void OnJumptopWindowClick(KZPlayer *player, const char *id)
	{
		JumptopView &v = g_jtView[player->GetPlayerSlot().Get()];
		const bool boards = KZ::gsmenu::UsesBoardLayout();
		i32 k = -1, row = -1;
		int end = -1;
		if (sscanf(id, "gf0_%d", &k) == 1 && k >= 0 && JumpType_LongJump + k <= JumpType_Jumpbug)
		{
			if (v.jumpType != JumpType_LongJump + k)
			{
				v.jumpType = JumpType_LongJump + k;
				QueryJumptopWindow(player);
			}
			return;
		}
		if (sscanf(id, "gf1_%d", &k) == 1 && k >= 0 && k < (boards ? 2 : 2 + KZ::jumpstats::direction::Count))
		{
			if (k < 2)
			{
				if (v.isBlock == (k == 1))
				{
					return;
				}
				v.isBlock = k == 1;
			}
			else
			{
				if (v.direction == k - 2)
				{
					return;
				}
				v.direction = k - 2;
			}
			QueryJumptopWindow(player);
			return;
		}
		if (sscanf(id, "gf2_%d", &k) == 1 && k >= 0)
		{
			i32 shown = 0;
			for (const char *mode : (boards ? jumpBoardModes : jumptopModes))
			{
				const i32 dbID = KZ::mode::GetModeInfo(CUtlString(mode)).databaseID;
				if (dbID >= 0 && shown++ == k)
				{
					if (v.modeID != dbID)
					{
						v.modeID = dbID;
						v.nopre = v.nopre && IsCkz(dbID);
						QueryJumptopWindow(player);
					}
					return;
				}
			}
			if (!boards && IsCkz(v.modeID) && (k == shown || k == shown + 1) && v.nopre != (k == shown + 1))
			{
				v.nopre = k == shown + 1;
				QueryJumptopWindow(player);
			}
			return;
		}

		if (boards && sscanf(id, "gf3_%d", &k) == 1 && k >= 0 && k < KZ::jumpstats::direction::Count)
		{
			if (v.direction != k)
			{
				v.direction = k;
				QueryJumptopWindow(player);
			}
			return;
		}
		if (boards && sscanf(id, "gf4_%d", &k) == 1 && k >= 0 && k < 2)
		{
			if (IsCkz(v.modeID) && v.nopre != (k == 1))
			{
				v.nopre = k == 1;
				QueryJumptopWindow(player);
			}
			return;
		}
		if (v.loading)
		{
			return;
		}
		if (KZ_STREQ(id, "gw_prev") || KZ_STREQ(id, "gw_next"))
		{
			const i32 pages = ((i32)v.rows.size() + KZ_GSMENU_TABLE_ROWS - 1) / KZ_GSMENU_TABLE_ROWS;
			v.page = KZ_STREQ(id, "gw_next") ? (std::min)(v.page + 1, (std::max)(pages - 1, 0)) : (std::max)(v.page - 1, 0);
			RenderJumptopWindow(player);
			return;
		}
		if (KZ_STREQ(id, "gm_go") && IsJumpId(v.shownOwnReplay))
		{
			KZ::gsmenu::Close(player, "jump_replay");
			PrintJumpInfo(player, v.shownOwnReplay, true);
			return;
		}
		if (sscanf(id, "gr%d_go%n", &row, &end) == 1 && end >= 0 && !id[end] && row >= 0 && row < (i32)v.shownIds.size()
			&& IsJumpId(v.shownIds[row]))
		{
			KZ::gsmenu::Close(player, "jump_replay");
			PrintJumpInfo(player, v.shownIds[row], true);
		}
	}

	bool RenderJumptopWindow(KZPlayer *player)
	{
		JumptopView &v = g_jtView[player->GetPlayerSlot().Get()];
		v.page = 0; // топ-20 без листания (решение владельца 14.10), свой рекорд — строкой снизу

		KZ::gsmenu::Table t;
		const bool english = V_stricmp(player->languageService->GetLanguage(), "ru") != 0;
		const bool boards = KZ::gsmenu::UsesBoardLayout();
		const bool personal = v.personal.has_value();
		t.title = personal ? (english ? "Personal bests" : "Личные рекорды") : "Топ прыжков";
		t.sub = personal ? v.personal->alias : TypeName(v.jumpType, v.direction, false) + " · " + ModeShortName(v.modeID) + (v.nopre ? " · NOPRE" : "");
		t.jumpPB = personal;
		t.actionEpoch = v.pendingQuery;
		t.actionsReady = !v.loading;
		t.cols = "cols-jumptop";
		for (i32 type = JumpType_LongJump; type <= JumpType_Jumpbug; type++)
		{
			static const char *shortTypes[] = {"LJ", "BH", "MBH", "WJ", "LAJ", "LAH", "JB"};
			t.filters[0].push_back({boards ? shortTypes[type - JumpType_LongJump] : jumpTypeStr[type], type == v.jumpType});
		}
		t.filters[1] = {{personal && english ? "Distance" : "Дистанция", !v.isBlock}, {personal && english ? "Blocks" : "Блоки", v.isBlock}};
		for (i32 d = 0; d < KZ::jumpstats::direction::Count; d++)
		{
			t.filters[boards ? 3 : 1].push_back({KZ::jumpstats::direction::Name(d), d == v.direction});
		}
		for (const char *mode : (boards ? jumpBoardModes : jumptopModes))
		{
			const i32 dbID = KZ::mode::GetModeInfo(CUtlString(mode)).databaseID;
			if (dbID >= 0)
			{
				t.filters[2].push_back({mode, dbID == v.modeID});
			}
		}
		if (IsCkz(v.modeID))
		{
			t.filters[boards ? 4 : 2].push_back({"Normal", !v.nopre});
			t.filters[boards ? 4 : 2].push_back({KZ::style::NopreName, v.nopre});
		}
		if (!personal)
		{
			t.headers[0] = "Место";
			t.headers[1] = "Игрок";
		}
		t.headers[2] = personal && english ? (v.isBlock ? "Block" : "Distance") : (v.isBlock ? "Блок" : "Дистанция");
		t.headers[3] = personal && english ? "Strafes" : "Стрейфы";
		t.headers[4] = personal && english ? "Sync" : "Синхр.";
		t.headers[5] = (boards || personal) ? (english ? "Pre" : "Пре") : "Скорость";
		t.headers[6] = personal && english ? "Map" : "Карта";

		v.shownIds.clear();
		const u64 me = player->GetSteamId64();
		bool meShown = false;
		const i32 first = v.page * KZ_GSMENU_TABLE_ROWS;
		for (i32 i = first; i < (i32)v.rows.size() && i < first + KZ_GSMENU_TABLE_ROWS; i++)
		{
			const JumptopRow &r = v.rows[i];
			KZ::gsmenu::Row row;
			if (!personal)
			{
				row.cells[0] = std::to_string(i + 1);
			}
			row.cells[1] = r.alias;
			row.cells[2] = JumpDistanceText(r, v.isBlock, boards || personal);
			row.cells[3] = std::to_string(r.strafes);
			row.cells[4] = JumpSyncText(r.sync);
			row.cells[5] = JumpPreText(r.pre);
			row.cells[6] = r.map;
			row.initial = KZ::gsmenu::Initial(r.alias.c_str());
			row.colour = (u32)(r.steamID64 % 8);
			row.wr = !personal && i == 0;
			row.me = !personal && r.steamID64 == me;
			row.noGo = !r.replay;
			meShown |= row.me;
			t.rows.push_back(row);
			v.shownIds.push_back(r.replay ? r.id : 0);
		}
		v.shownOwnReplay = 0;
		if (!personal && !meShown && IsJumpId(v.own.id))
		{
			const auto it = std::find_if(v.rows.begin(), v.rows.end(), [me](const JumptopRow &row) { return row.steamID64 == me; });
			const JumptopRow &own = it == v.rows.end() ? v.own : *it;
			t.hasMe = true;
			t.me.cells[0] = it == v.rows.end() ? "—" : std::to_string(it - v.rows.begin() + 1);
			t.me.cells[1] = player->GetName();
			t.me.cells[2] = JumpDistanceText(own, v.isBlock);
			t.me.cells[3] = std::to_string(own.strafes);
			t.me.cells[4] = JumpSyncText(own.sync);
			t.me.cells[5] = JumpPreText(own.pre);
			t.me.cells[6] = own.map.empty() ? "—" : own.map;
			t.me.initial = KZ::gsmenu::Initial(player->GetName());
			t.me.colour = (u32)(me % 8);
			if (own.replay)
			{
				t.me.actions[0] = "▶";
				v.shownOwnReplay = own.id;
			}
		}
		if (v.rows.empty())
		{
			// [cyb] класс empty: плашка в теле окна вместо заголовков и клавиш (как у !maptop) —
			// с направлениями пустые топы (Sideways/Backwards редких типов) попадаются часто.
			t.empty = true;
			if (v.loading)
			{
				t.hint = english ? "Loading…" : "Загрузка…";
			}
			else if (personal)
			{
				t.hint = english ? "No personal best in this category" : "В этом зачёте пока нет личного рекорда";
			}
			else
			{
				t.hint = "В этом топе пока пусто";
			}
		}
		return KZ::gsmenu::ShowTable(player, t, OnJumptopWindowClick, JumpWindowOwner(v));
	}

	void QueryPersonalJumpWindow(KZPlayer *player)
	{
		JumptopView &v = g_jtView[player->GetPlayerSlot().Get()];
		if (!v.personal->steamID64)
		{
			RenderJumptopWindow(player);
			return;
		}
		v.loading = true;
		const u64 seq = ++g_jtQuerySeq;
		v.pendingQuery = seq;
		if (!KZ::gsmenu::IsOpenBy(player, "jspb") && !RenderJumptopWindow(player))
		{
			PrintPlayerBests(player, v.personal->steamID64, v.personal->alias, v.modeID, v.nopre);
			return;
		}
		if (!KZDatabaseService::IsReady())
		{
			KZ::gsmenu::Close(player, "jump_pb_db_unavailable");
			player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
			return;
		}
		char query[2048];
		V_snprintf(query, sizeof(query), sql_jumptop_getpersonal, JumpReplayTable(v.nopre), JumpTable(v.nopre), v.modeID, v.jumpType,
				   v.isBlock ? 1 : 0, v.direction, v.personal->steamID64);
		Transaction txn;
		txn.queries.push_back(query);
		const CPlayerUserId userID = player->GetClient()->GetUserID();
		KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
			txn,
			[userID, seq](std::vector<ISQLQuery *> queries)
			{
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (!player || !KZ::gsmenu::IsOpenBy(player, "jspb"))
				{
					return;
				}
				JumptopView &v = g_jtView[player->GetPlayerSlot().Get()];
				if (!v.personal || v.pendingQuery != seq)
				{
					return;
				}
				v.rows.clear();
				ISQLResult *result = queries[0]->GetResultSet();
				if (result && result->FetchRow())
				{
					v.rows.push_back(ReadJumptopRow(result, v.nopre));
				}
				v.loading = false;
				if (!RenderJumptopWindow(player))
				{
					PrintPlayerBests(player, v.personal->steamID64, v.personal->alias, v.modeID, v.nopre);
				}
			},
			[userID, seq](std::string error, int)
			{
				KZ_LOG_ERROR(LogChannel::DB, "[cyb] jump_pb_window_failed error=%s\n", error.c_str());
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (player && KZ::gsmenu::IsOpenBy(player, "jspb") && g_jtView[player->GetPlayerSlot().Get()].pendingQuery == seq)
				{
					KZ::gsmenu::Close(player, "jump_pb_query_failed");
					player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
				}
			});
	}

	bool QueryJumptopWindow(KZPlayer *player)
	{
		JumptopView &v = g_jtView[player->GetPlayerSlot().Get()];
		if (v.personal)
		{
			QueryPersonalJumpWindow(player);
			return true;
		}
		v.page = 0;
		const u64 seq = ++g_jtQuerySeq;
		v.pendingQuery = seq;
		v.loading = true;
		// Keep the currently visible table until the latest query can replace it.
		if (!KZ::gsmenu::IsOpenBy(player, "jumptop") && !RenderJumptopWindow(player))
		{
			return false;
		}
		if (!KZDatabaseService::IsReady())
		{
			KZ::gsmenu::Close(player, "jumptop_db_unavailable");
			player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
			return true;
		}
		char query[2048];
		V_snprintf(query, sizeof(query), sql_jumptop_gettop, JumpReplayTable(v.nopre), JumpTable(v.nopre), v.modeID, v.jumpType, v.isBlock ? 1 : 0,
				   v.direction, kJumptopWindowLimit);
		Transaction txn;
		txn.queries.push_back(query);
		V_snprintf(query, sizeof(query), sql_jumptop_getown, JumpReplayTable(v.nopre), JumpTable(v.nopre), v.modeID, v.jumpType, v.isBlock ? 1 : 0,
				   v.direction, player->GetSteamId64());
		txn.queries.push_back(query);
		CPlayerUserId userID = player->GetClient()->GetUserID();
		// clang-format off
		KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
			txn,
			[userID, seq](std::vector<ISQLQuery *> queries)
			{
				KZPlayer *p = g_pKZPlayerManager->ToPlayer(userID);
				if (!p)
				{
					return;
				}
				JumptopView &v = g_jtView[p->GetPlayerSlot().Get()];
				if (seq != v.pendingQuery || !KZ::gsmenu::IsOpenBy(p, "jumptop"))
				{
					return;
				}
				v.rows.clear();
				ISQLResult *r = queries[0]->GetResultSet();
				while (r && r->FetchRow())
				{
					v.rows.push_back(ReadJumptopRow(r, v.nopre));
				}
				ISQLResult *own = queries[1]->GetResultSet();
				v.own = own && own->FetchRow() ? ReadJumptopRow(own, v.nopre) : JumptopRow {};
				v.loading = false;
				RenderJumptopWindow(p);
			},
			[userID, seq](std::string error, int)
			{
				KZ_LOG_ERROR(LogChannel::DB, "[cyb] jumptop_window_failed error=%s\n", error.c_str());
				KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
				if (player && KZ::gsmenu::IsOpenBy(player, "jumptop") && g_jtView[player->GetPlayerSlot().Get()].pendingQuery == seq)
				{
					KZ::gsmenu::Close(player, "jumptop_query_failed");
					player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
				}
			});
		// clang-format on
		return true;
	}

	// true — окно показано (иначе вызывающий идёт в прежнее cs2menus-меню).
	bool OpenJumptopWindow(KZPlayer *player, i32 modeID, i32 jumpType, bool isBlock, i32 direction, bool nopre)
	{
		if (!KZ::gsmenu::Available(player) || !player->GetClient())
		{
			return false;
		}
		JumptopView &v = g_jtView[player->GetPlayerSlot().Get()];
		v = {};
		v.modeID = modeID;
		v.jumpType = jumpType >= JumpType_LongJump && jumpType <= JumpType_Jumpbug ? jumpType : JumpType_LongJump;
		v.isBlock = isBlock;
		v.direction = ClampDirection(direction);
		v.nopre = nopre;
		return QueryJumptopWindow(player);
	}
} // namespace

SCMD(kz_jumptop, SCFL_JUMPSTATS | SCFL_RECORD | SCFL_HELP)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	if (!player)
	{
		return true;
	}
	if (!KZDatabaseService::IsReady())
	{
		player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
		return true;
	}
	i32 modeID = KZ::mode::GetModeInfo(player->modeService).databaseID;
	i32 jumpType = -1;
	bool isBlock = false;
	bool nopre = KZ::style::HasNopre(player);
	i32 direction = KZ::jumpstats::direction::Forward;
	for (i32 i = 1; i < args->ArgC(); i++)
	{
		const char *arg = args->Arg(i);
		i32 type = ParseJumpType(arg);
		i32 mode = ParseModeID(arg);
		if (type >= 0)
		{
			jumpType = type;
		}
		else if (mode >= 0)
		{
			modeID = mode;
		}
		else if (KZ_STREQI(arg, KZ::style::NopreName) || KZ_STREQI(arg, "none"))
		{
			nopre = KZ_STREQI(arg, KZ::style::NopreName);
		}
		else if (KZ_STREQI(arg, "block") || KZ_STREQI(arg, "blocks") || KZ_STREQI(arg, "блок") || KZ_STREQI(arg, "блоки"))
		{
			isBlock = true;
		}
		else if (KZ_STREQI(arg, "sideways") || KZ_STREQI(arg, "sw") || KZ_STREQI(arg, "боком"))
		{
			direction = KZ::jumpstats::direction::Sideways;
		}
		else if (KZ_STREQI(arg, "backwards") || KZ_STREQI(arg, "bw") || KZ_STREQI(arg, "спиной"))
		{
			direction = KZ::jumpstats::direction::Backwards;
		}
	}
	if (modeID < 0)
	{
		player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
		return true;
	}
	// Повторный !jumptop при открытом окне закрывает его (под захватом курсора — выход без клика).
	if (KZ::gsmenu::IsOpenBy(player, "jumptop"))
	{
		KZ::gsmenu::Close(player, "command_toggle");
		return true;
	}
	nopre = nopre && IsCkz(modeID);
	if (OpenJumptopWindow(player, modeID, jumpType, isBlock, direction, nopre))
	{
		return true;
	}
	if (jumpType >= 0)
	{
		ShowTop(player, modeID, jumpType, isBlock, direction, nopre);
		return true;
	}
	if (g_pMenus == nullptr)
	{
		player->languageService->PrintChat(true, false, "Jumptop - Usage");
		return true;
	}
	OpenRootMenu(player, modeID, isBlock, direction);
	return true;
}

SCMD_LINK(kz_jstop, kz_jumptop);
SCMD_LINK(kz_jt, kz_jumptop);

// !jspb [ник] — личные рекорды в текущем режиме (своём или указанном ником).
SCMD(kz_jspb, SCFL_JUMPSTATS | SCFL_RECORD | SCFL_HELP)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	if (!player || !player->GetClient())
	{
		return true;
	}
	const i32 modeID = KZ::mode::GetModeInfo(player->modeService).databaseID;
	if (!KZDatabaseService::IsReady() || modeID < 0)
	{
		player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
		return true;
	}

	const bool nopre = IsCkz(modeID) && KZ::style::HasNopre(player);
	std::string query = args->ArgC() > 1 ? args->ArgS() : "";
	u64 seq = 0;
	if (KZ::gsmenu::Available(player))
	{
		JumptopView &v = g_jtView[player->GetPlayerSlot().Get()];
		v = {};
		v.modeID = modeID;
		v.nopre = nopre;
		v.personal = PersonalJumpTarget {query.empty() ? player->GetSteamId64() : 0, query.empty() ? player->GetName() : query};
		v.pendingQuery = ++g_jtQuerySeq;
		if (RenderJumptopWindow(player))
		{
			seq = v.pendingQuery;
			if (query.empty())
			{
				QueryPersonalJumpWindow(player);
				return true;
			}
		}
	}
	if (query.empty())
	{
		PrintPlayerBests(player, player->GetSteamId64(), player->GetName(), modeID, nopre);
		return true;
	}

	const CPlayerUserId userID = player->GetClient()->GetUserID();
	KZDatabaseService::FindPlayerByAlias(
		query.c_str(),
		[userID, modeID, nopre, seq](std::vector<ISQLQuery *> queries)
		{
			KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
			if (!player)
			{
				return;
			}
			JumptopView &v = g_jtView[player->GetPlayerSlot().Get()];
			if (seq && (!v.personal || !KZ::gsmenu::IsOpenBy(player, "jspb") || v.pendingQuery != seq))
			{
				return;
			}
			ISQLResult *result = queries[0]->GetResultSet();
			if (!result || !result->FetchRow())
			{
				if (seq)
				{
					KZ::gsmenu::Close(player, "jump_pb_player_not_found");
				}
				player->languageService->PrintChat(true, false, "Jumptop - Player Not Found");
				return;
			}
			const auto steamID = (u64)result->GetInt64(0);
			const char *alias = result->GetString(1) ? result->GetString(1) : "";
			if (!seq)
			{
				PrintPlayerBests(player, steamID, alias, modeID, nopre);
				return;
			}
			v.personal->steamID64 = steamID;
			v.personal->alias = alias;
			QueryPersonalJumpWindow(player);
		},
		[userID, seq](std::string, int)
		{
			KZPlayer *player = g_pKZPlayerManager->ToPlayer(userID);
			if (player && (!seq || (KZ::gsmenu::IsOpenBy(player, "jspb") && g_jtView[player->GetPlayerSlot().Get()].pendingQuery == seq)))
			{
				if (seq)
				{
					KZ::gsmenu::Close(player, "jump_pb_lookup_failed");
				}
				player->languageService->PrintChat(true, false, "Jumptop - Database Unavailable");
			}
		});
	return true;
}

SCMD_LINK(kz_jsbest, kz_jspb);

// !jumpinfo <id> — полная статистика строки топа в консоль; !jumpreplay <id> — то же + реплей.
SCMD(kz_jumpinfo, SCFL_JUMPSTATS | SCFL_RECORD)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	if (!player)
	{
		return true;
	}
	i32 id = args->ArgC() > 1 ? V_StringToInt32(args->Arg(1), 0) : 0;
	if (!IsJumpId(id))
	{
		player->languageService->PrintChat(true, false, "Jumptop - Info Usage");
		return true;
	}
	PrintJumpInfo(player, id, false);
	return true;
}

SCMD(kz_jumpreplay, SCFL_JUMPSTATS | SCFL_REPLAY)
{
	KZPlayer *player = g_pKZPlayerManager->ToPlayer(controller);
	if (!player)
	{
		return true;
	}
	UUID_t evidenceUUID;
	if (args->ArgC() > 1 && UUID_t::FromString(args->Arg(1), &evidenceUUID))
	{
		PlayJumpReplay(player, evidenceUUID.ToString(), true);
		return true;
	}
	i32 id = args->ArgC() > 1 ? V_StringToInt32(args->Arg(1), 0) : 0;
	if (!IsJumpId(id))
	{
		player->languageService->PrintChat(true, false, "Jumptop - Info Usage");
		return true;
	}
	PrintJumpInfo(player, id, true);
	return true;
}

// Снятие прыжка с топа (читерский/багнутый) — только с серверной консоли/RCON. Мягкое: строка
// и реплей остаются для разбора. Кэш PB игрока перечитается на его следующем заходе.
static_function void SetJumpRemoved(i32 id, bool removed)
{
	if (!KZDatabaseService::IsReady())
	{
		META_CONPRINTF("[jumptop] database not ready\n");
		return;
	}
	if (!IsJumpId(id))
	{
		return;
	}

	char query[256];
	V_snprintf(query, sizeof(query), sql_jumptop_setremoved, JumpTable(id < 0), removed ? 1 : 0, JumpStorageId(id));
	Transaction txn;
	txn.queries.push_back(query);
	// clang-format off
	KZDatabaseService::GetDatabaseConnection()->ExecuteTransaction(
		txn,
		[id, removed](std::vector<ISQLQuery *> queries)
		{
			META_CONPRINTF("[jumptop] #%d %s (rows: %u)\n", id, removed ? "removed" : "restored", queries[0]->GetAffectedRows());
			KZ_LOG_INFO(LogChannel::DB, "[cyb] jumptop_set_removed id=%d removed=%d rows=%u\n", id, removed ? 1 : 0, queries[0]->GetAffectedRows());
		},
		[id](std::string error, int failIndex) { META_CONPRINTF("[jumptop] #%d failed: %s\n", id, error.c_str()); });
	// clang-format on
}

CON_COMMAND_F(kz_jumptop_remove, "Снять прыжок с джамптопа по ID (строка и реплей остаются в базе).", FCVAR_NONE)
{
	// Игрокам не отдаём, как и прочие настоящие ConCommand форка (канон — kz_invisible.cpp).
	if (utils::GetController(context.GetPlayerSlot()))
	{
		return;
	}
	if (args.ArgC() != 2)
	{
		META_CONPRINTF("Usage: kz_jumptop_remove <id>\n");
		return;
	}
	SetJumpRemoved(V_StringToInt32(args.Arg(1), 0), true);
}

CON_COMMAND_F(kz_jumptop_restore, "Вернуть снятый прыжок в джамптоп по ID.", FCVAR_NONE)
{
	if (utils::GetController(context.GetPlayerSlot()))
	{
		return;
	}
	if (args.ArgC() != 2)
	{
		META_CONPRINTF("Usage: kz_jumptop_restore <id>\n");
		return;
	}
	SetJumpRemoved(V_StringToInt32(args.Arg(1), 0), false);
}

// Админка удалила прыжок(и) игрока из базы (api, DELETE /admin/v1/kz/jumps) и рассылает это по
// всем kz-серверам. Здесь: перечитать кэш PB игрока, если он на этом сервере (иначе до реконнекта
// ему не засчитывались бы честные прыжки ниже удалённого), удалить локальные файлы реплея и не
// дать позднему буферу реплея доехать в базу. Ответ «kz_jumptop_forget: ok» — подтверждение для api.
CON_COMMAND_F(kz_jumptop_forget, "Забыть удалённые прыжки: kz_jumptop_forget <steamid64> [replayUuid ...]", FCVAR_NONE)
{
	if (utils::GetController(context.GetPlayerSlot()))
	{
		return;
	}
	if (args.ArgC() < 2)
	{
		META_CONPRINTF("Usage: kz_jumptop_forget <steamid64> [replayUuid ...]\n");
		return;
	}
	u64 steamID64 = strtoull(args.Arg(1), nullptr, 10);
	if (steamID64 == 0)
	{
		META_CONPRINTF("kz_jumptop_forget: bad steamid\n");
		return;
	}
	i32 files = 0;
	for (i32 i = 2; i < args.ArgC(); i++)
	{
		UUID_t parsed;
		if (!UUID_t::FromString(args.Arg(i), &parsed))
		{
			continue;
		}
		std::string uuid = parsed.ToString();
		if (!IsForgotten(uuid))
		{
			g_forgottenReplays.push_back(uuid);
			// api шлёт UUID пачками по 10 — 256 с запасом держит недавние удаления.
			while (g_forgottenReplays.size() > 256)
			{
				g_forgottenReplays.pop_front();
			}
		}
		char path[512];
		V_snprintf(path, sizeof(path), KZ_REPLAY_PATH "/%s.replay", uuid.c_str());
		if (g_pFullFileSystem->FileExists(path))
		{
			utils::RemoveFile(path);
			files++;
		}
		V_snprintf(path, sizeof(path), KZ_REPLAY_DOWNLOADS_PATH "/%s.replay", uuid.c_str());
		if (g_pFullFileSystem->FileExists(path))
		{
			utils::RemoveFile(path);
			files++;
		}
	}
	KZPlayer *player = g_pKZPlayerManager->SteamIdToPlayer(steamID64, false);
	bool reloaded = false;
	if (player && !player->IsFakeClient())
	{
		LoadPBs(player, steamID64);
		reloaded = true;
	}
	KZ_LOG_INFO(LogChannel::DB, "[cyb] jumptop_forget steam_id=%llu replays=%d files=%d pb_reloaded=%d\n", steamID64, args.ArgC() - 2, files,
				reloaded ? 1 : 0);
	// Msg, как у kz_db_status: этот вывод возвращается в ответ RCON, по нему api считает подтверждения.
	Msg("kz_jumptop_forget: ok\n");
}
