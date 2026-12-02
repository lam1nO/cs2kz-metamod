#include "kz_partial_replay.h"

#include "cs2kz.h"
#include "kz/kz.h"
#include "kz_savedrun.h"
#include "kz/global/kz_global.h"
#include "kz/mappingapi/kz_mappingapi.h"
#include "kz/mode/kz_mode.h"
#include "kz/option/kz_option.h"
#include "kz/outbox/kz_outbox.h"
#include "kz/profile/kz_profile.h"
#include "kz/recording/kz_recording.h"
#include "kz/replays/compression.h"
#include "kz/replays/cyb_replay_common.h"
#include "kz/replays/cyb_subtick_repair.h"
#include "kz/replays/kz_replay.h"
#include "kz/timer/kz_timer.h"
#include "utils/async_file_io.h"
#include "utils/http.h"
#include "utils/json.h"
#include "utils/utils.h"
#include "utils/uuid.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <unordered_map>

#define KZ_PARTIAL_REPLAY_PATH KZ_REPLAY_PATH "/partial"

namespace
{
	// Префикс файла куска: 8 байт магии + id куска (UUID строкой, 36 символов), дальше — обычный
	// файл реплея (Recorder::WriteToMemory). Id внутри файла, а не в имени: файл назван ключом
	// SavedRuns (одна перезапись на ключ), а сверка с полем "rp" снапшота держит принадлежность.
	constexpr char kMagic[8] = {'K', 'Z', 'P', 'A', 'R', 'T', '0', '1'};
	constexpr size_t kIdLength = 36;
	constexpr size_t kPrefixLength = sizeof(kMagic) + kIdLength;
	// TTL куска — тот же, что у строки SavedRuns (queries/savedruns.h, PurgeExpiredSavedRuns).
	constexpr i64 kTtlSeconds = 30ll * 24 * 60 * 60;

	// Имя файла/ключ очереди: только [A-Za-z0-9_-] — в ключе бывают стили через запятую, а точка
	// в имени сломала бы разбор имени файла очереди outbox (суффикс .partial.meta).
	std::string Sanitize(const std::string &in)
	{
		std::string out;
		out.reserve(in.size());
		for (char c : in)
		{
			const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
			out.push_back(ok ? c : '-');
		}
		return out;
	}

	std::string Stem(const KZPartialReplay::Key &key)
	{
		return std::to_string(key.steamId64) + "_" + Sanitize(key.map) + "_" + std::to_string(key.course) + "_" + Sanitize(key.mode) + "_"
			   + (key.styles.empty() ? std::string("none") : Sanitize(key.styles));
	}

	// Путь относительно csgo/ (такой ждут utils::*File и AsyncFileIO).
	std::string LocalPath(const KZPartialReplay::Key &key)
	{
		return std::string(KZ_PARTIAL_REPLAY_PATH "/") + Stem(key) + ".replay";
	}

	std::string AbsPath(const std::string &relPath)
	{
		char abs[1024];
		V_snprintf(abs, sizeof(abs), "%s/csgo/%s", Plat_GetGameDirectory(), relPath.c_str());
		return abs;
	}

	bool LocalFileExists(const std::string &relPath)
	{
		std::error_code ec;
		return std::filesystem::exists(AbsPath(relPath), ec);
	}

	// Кусок уходит в api, только если ключ проходит его валидацию (как у PB-реплеев,
	// cyb_replay_upload.cpp): режим из трёх api-режимов, имя карты [a-z0-9_-], курс smallint,
	// стили [A-Za-z0-9,_-]{0,64}. Остальное живёт только на диске этого сервера.
	bool ApiEligible(const KZPartialReplay::Key &key, std::string &outApiMode)
	{
		const char *url = KZOptionService::GetOptionStr("cybEmitUrl", "");
		if (!url || url[0] == '\0')
		{
			return false;
		}
		outApiMode = CybReplayCommon::MapMode(key.mode);
		if (outApiMode.empty() || !CybReplayCommon::IsValidMapName(key.map) || key.course < 0 || key.course > 32767 || key.styles.size() > 64)
		{
			return false;
		}
		for (char c : key.styles)
		{
			const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ',';
			if (!ok)
			{
				return false;
			}
		}
		return true;
	}

	KZOutboxService::PartialMeta MakeMeta(const KZPartialReplay::Key &key, const std::string &apiMode, const char *op, const std::string &partialId)
	{
		KZOutboxService::PartialMeta meta;
		meta.op = op;
		meta.partialId = partialId;
		meta.steamId64 = key.steamId64;
		meta.map = key.map;
		meta.course = key.course;
		meta.mode = apiMode;
		meta.styles = key.styles;
		meta.path = LocalPath(key);
		return meta;
	}

	// Разобранный кусок. Сабтики сразу упакованы так, как их хранит Recorder (счётчики + плоский
	// массив ходов): вся тяжёлая работа — на рабочих потоках, главному остаются O(живых данных).
	struct Parsed
	{
		bool ok = false;
		const char *reason = "";
		std::string id;
		ReplayHeader header;
		std::vector<TickData> ticks;
		std::vector<u8> subtickCounts;
		std::vector<SubtickData::RpSubtickMove> subtickMoves;
		std::vector<std::pair<i32, EconInfo>> weapons;
		std::vector<RpJumpStats> jumps;
		std::vector<RpEvent> events;
		std::vector<CmdData> cmds;
		std::vector<u8> cmdSubtickCounts;
		std::vector<SubtickData::RpSubtickMove> cmdSubtickMoves;
		// Ремонт лишнего сабтика (см. ParseContainer): индекс мусорного элемента и его счётчик,
		// -1 — ремонта не было. Только для лога на главном потоке.
		i64 subtickRepairIdx = -1;
		u32 subtickRepairCount = 0;
		// Файл, докачанный из api: копия на диск этого сервера пишется только после того, как
		// главный поток подтвердил, что ран ещё ждёт кусок (иначе инвалидированный кусок воскрес бы).
		std::shared_ptr<std::vector<char>> raw;
	};

	void Pack(const std::vector<SubtickData> &in, std::vector<u8> &outCounts, std::vector<SubtickData::RpSubtickMove> &outMoves)
	{
		outCounts.reserve(in.size());
		for (const SubtickData &sd : in)
		{
			const u8 count = (u8)MIN(sd.numSubtickMoves, MAX_SUBTICK_MOVES);
			outCounts.push_back(count);
			for (u8 j = 0; j < count; j++)
			{
				outMoves.push_back(sd.subtickMoves[j]);
			}
		}
	}

	// Разбор файла куска. РАБОЧИЙ поток: ни логов, ни глобального состояния — причина отказа
	// уезжает в Parsed::reason и печатается на главном.
	void ParseContainer(const char *data, size_t size, Parsed &out)
	{
		if (!data || size < kPrefixLength + sizeof(u32))
		{
			out.reason = "short_file";
			return;
		}
		if (memcmp(data, kMagic, sizeof(kMagic)) != 0)
		{
			out.reason = "bad_magic";
			return;
		}
		out.id.assign(data + sizeof(kMagic), kIdLength);

		const char *cursor = data + kPrefixLength;
		const char *end = data + size;

		u32 headerSize = 0;
		memcpy(&headerSize, cursor, sizeof(headerSize));
		cursor += sizeof(headerSize);
		if (headerSize == 0 || headerSize > 5 * 1024 * 1024 || (size_t)(end - cursor) < headerSize)
		{
			out.reason = "bad_header";
			return;
		}
		if (!out.header.ParseFromString(std::string(cursor, cursor + headerSize)))
		{
			out.reason = "bad_header";
			return;
		}
		cursor += headerSize;
		const u32 version = out.header.version();
		if (version < 1 || version > KZ_REPLAY_VERSION)
		{
			out.reason = "unsupported_version";
			return;
		}

		std::vector<SubtickData> subticks;
		std::vector<SubtickData> cmdSubticks;
		// Порядок секций — как у Recorder::WriteToMemory.
		if (!KZ::replaysystem::compression::ReadTickDataCompressed(cursor, end, out.ticks, subticks, version)
			|| !KZ::replaysystem::compression::ReadWeaponsCompressed(cursor, end, out.weapons)
			|| !KZ::replaysystem::compression::ReadJumpsCompressed(cursor, end, out.jumps, version)
			|| !KZ::replaysystem::compression::ReadEventsCompressed(cursor, end, out.events)
			|| !KZ::replaysystem::compression::ReadCmdDataCompressed(cursor, end, out.cmds, cmdSubticks, version))
		{
			out.reason = "bad_sections";
			return;
		}
		// Запись сборкой с багом сброса чанка (до фикса в Recorder::PushData): у рана длиннее
		// 15 минут сабтиков на 1 больше кадров. Мусорный элемент стоит на первом сбросе
		// рекордера, писавшего живую часть: FLUSH_INTERVAL_TICKS-1 от его первого кадра — начала
		// файла либо кадра сразу за последним стыком (склеенный кусок рекордер вставляет готовым
		// чанком, живые кадры идут после него). Чиним, а не отказываем: отказ склейки снимает
		// рекордер, и ран теряет реплей целиком.
		if (!out.ticks.empty() && subticks.size() == out.ticks.size() + 1)
		{
			size_t firstLive = 0;
			for (size_t i = out.ticks.size(); i-- > 0;)
			{
				if (out.ticks[i].post.replayFlags.splice)
				{
					firstLive = i + 1;
					break;
				}
			}
			const size_t garbageIdx = firstLive + Recorder::FLUSH_INTERVAL_TICKS - 1;
			out.subtickRepairIdx = (i64)garbageIdx;
			out.subtickRepairCount = garbageIdx < subticks.size() ? (u32)subticks[garbageIdx].numSubtickMoves : 0;
			if (!KZ::replaysystem::subtickrepair::RepairExtraSubtick<SubtickData, MAX_SUBTICK_MOVES>(subticks, out.ticks.size(), garbageIdx))
			{
				out.reason = "bad_sections_subtick_repair";
				return;
			}
		}
		if (out.ticks.empty() || subticks.size() != out.ticks.size() || cmdSubticks.size() != out.cmds.size())
		{
			out.reason = "bad_sections";
			return;
		}
		for (size_t i = 1; i < out.ticks.size(); i++)
		{
			if (out.ticks[i].serverTick < out.ticks[i - 1].serverTick)
			{
				out.reason = "ticks_not_monotonic";
				return;
			}
		}
		// Хвосты куска бывают ПОЗЖЕ его последнего кадра: прыжки в !prac (кадры prac по умолчанию не
		// пишутся), команды из наблюдателей (RecordCommand пишет и без пешки), событие паузы входа в
		// prac. Живое продолжение ляжет на тик «последний кадр + 1», поэтому хвосты прижимаем к
		// последнему кадру — иначе порядок по serverTick (на нём держатся курсоры плейбека) сломался бы.
		const u32 lastTick = out.ticks.back().serverTick;
		for (RpEvent &e : out.events)
		{
			e.serverTick = MIN(e.serverTick, lastTick);
		}
		for (RpJumpStats &j : out.jumps)
		{
			j.overall.serverTick = MIN(j.overall.serverTick, lastTick);
		}
		for (CmdData &c : out.cmds)
		{
			c.serverTick = MIN(c.serverTick, lastTick);
		}
		Pack(subticks, out.subtickCounts, out.subtickMoves);
		std::vector<SubtickData>().swap(subticks);
		Pack(cmdSubticks, out.cmdSubtickCounts, out.cmdSubtickMoves);
		out.ok = true;
	}

	// Чтение целиком без логов (рабочий поток; utils::ReadBufferFromFile пишет WARN на промахе).
	bool ReadWholeFile(const std::string &absPath, std::vector<char> &out)
	{
		FILE *fp = fopen(absPath.c_str(), "rb");
		if (!fp)
		{
			return false;
		}
		bool ok = fseek(fp, 0, SEEK_END) == 0;
		long size = ok ? ftell(fp) : -1;
		ok = ok && size > 0 && fseek(fp, 0, SEEK_SET) == 0;
		if (ok)
		{
			out.resize((size_t)size);
			ok = fread(out.data(), 1, (size_t)size, fp) == (size_t)size;
		}
		fclose(fp);
		return ok;
	}

	// Контекст склейки: всё, что нужно колбэкам после асинхронной загрузки. Игрок за это время
	// мог уйти — поэтому userID + steamId64, а рекордер ищется по uuid (вектор рекордеров
	// перекладывается, указатели на него не живут).
	struct SpliceContext
	{
		explicit SpliceContext(CPlayerUserId id) : userID(id) {}

		CPlayerUserId userID;
		u64 steamId64 {};
		UUID_t recorderUuid;
		KZPartialReplay::Key key;
		std::string partialId;
		f64 restoredTime {};
		// Стояла ли пауза восстановления (ForcePause в ApplySnapshot) в момент заведения рекордера.
		// Снимается ТОГДА, а не при склейке: кусок едет секунды, и игрок успевает снять паузу —
		// её RESUME уже живым событием лежит в рекордере.
		bool pausedAtRestore = true;
	};

	KZPlayer *FindPlayer(const SpliceContext &ctx)
	{
		KZPlayer *player = g_pKZPlayerManager->ToPlayer(ctx.userID);
		if (!player || player->GetSteamId64() != ctx.steamId64)
		{
			return nullptr;
		}
		return player;
	}

	// Живой рекордер этой склейки (ещё ждёт кусок) либо nullptr: ран могли остановить или
	// закончить, пока кусок ехал.
	RunRecorder *FindPendingRecorder(const SpliceContext &ctx)
	{
		KZPlayer *player = FindPlayer(ctx);
		if (!player)
		{
			return nullptr;
		}
		for (RunRecorder &rec : player->recordingService->runRecorders)
		{
			if (rec.splicePending && rec.desiredStopTime < 0.0f && rec.uuid == ctx.recorderUuid)
			{
				return &rec;
			}
		}
		return nullptr;
	}

	// Отказ склейки: рекордер без начала рана файлом стать не имеет права — снимаем его, ран
	// остаётся без реплея (как было до склейки).
	void Abort(const SpliceContext &ctx, const char *reason)
	{
		KZ_LOG_WARN(LogChannel::Replays, "[cyb] partial_replay_splice_failed steam_id=%llu key=%s partial=%s reason=%s\n",
					(unsigned long long)ctx.steamId64, Stem(ctx.key).c_str(), ctx.partialId.c_str(), reason);
		KZPlayer *player = FindPlayer(ctx);
		if (!player)
		{
			return;
		}
		auto &recorders = player->recordingService->runRecorders;
		for (auto it = recorders.begin(); it != recorders.end(); ++it)
		{
			if (it->splicePending && it->uuid == ctx.recorderUuid)
			{
				recorders.erase(it);
				break;
			}
		}
	}

	// Шаг 3 (главный поток): кусок уже лежит временным чанком рекордера — рекордер подхватывает его
	// как свою первую сброшенную часть (LoadFlushedChunks читает чанки раньше памяти, то есть кусок
	// окажется в начале файла). O(1) на главном потоке при любой длине рана.
	void Attach(const SpliceContext &ctx, const std::string &chunkPath, bool written, size_t frames, const char *source)
	{
		RunRecorder *rec = FindPendingRecorder(ctx);
		if (!rec || !written || rec->numFlushedChunks > 0)
		{
			if (LocalFileExists(chunkPath))
			{
				utils::RemoveFile(chunkPath.c_str());
			}
			if (!rec)
			{
				KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_splice_skipped steam_id=%llu partial=%s reason=run_gone\n",
							(unsigned long long)ctx.steamId64, ctx.partialId.c_str());
				return;
			}
			Abort(ctx, !written ? "chunk_write_failed" : "recorder_flushed");
			return;
		}
		rec->tempFileBase = Recorder::ChunkBasePath(rec->uuid);
		rec->numFlushedChunks = 1;
		rec->totalTicksRecorded += (u32)frames;
		rec->splicePending = false;
		KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_spliced steam_id=%llu key=%s partial=%s source=%s frames=%zu\n",
					(unsigned long long)ctx.steamId64, Stem(ctx.key).c_str(), ctx.partialId.c_str(), source, frames);
	}

	// Шаг 2 (главный поток): сверки, стык и сдвиг живого продолжения. Тяжёлое (переписать оружие в
	// кадрах куска и сложить его временным чанком) уходит обратно на рабочий поток.
	void Prepare(const SpliceContext &ctx, std::shared_ptr<Parsed> p, const char *source)
	{
		KZPlayer *player = FindPlayer(ctx);
		RunRecorder *rec = FindPendingRecorder(ctx);
		if (!player || !rec)
		{
			KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_splice_skipped steam_id=%llu partial=%s reason=run_gone\n",
						(unsigned long long)ctx.steamId64, ctx.partialId.c_str());
			return;
		}
		if (p->subtickRepairIdx >= 0)
		{
			KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_subtick_repaired steam_id=%llu partial=%s idx=%lld garbage_count=%u\n",
						(unsigned long long)ctx.steamId64, ctx.partialId.c_str(), (long long)p->subtickRepairIdx, p->subtickRepairCount);
		}
		// Живые кадры уже ушли на диск частями (15 минут ожидания куска) — вставить кусок ПЕРЕД ними
		// нечем. Практически недостижимо, но склеивать «через» сброшенные части нельзя.
		if (rec->numFlushedChunks > 0)
		{
			Abort(ctx, "recorder_flushed");
			return;
		}
		const KZCourseDescriptor *course = player->timerService->GetCourse();
		if (!course)
		{
			Abort(ctx, "no_course");
			return;
		}
		// Кусок обязан быть записью ЭТОГО рана: тип, игрок, курс и режим — те же.
		if (p->header.type() != cs2kz::replay::RP_RUN || p->header.player().steamid64() != ctx.steamId64
			|| p->header.run().course_name() != rec->replayHeader.run().course_name()
			|| p->header.run().mode().short_name() != rec->replayHeader.run().mode().short_name())
		{
			Abort(ctx, "header_mismatch");
			return;
		}

		// Старт рана — ПОСЛЕДНИЙ TIMER_START куска (предзапись может нести чужие, см.
		// playback::RunWindowFromEvents). Его id курса переписываем на id этой сессии: окно рана
		// сверяет пару START/END по id, а на другом сервере/после ребилда карты id мог сдвинуться
		// (восстановление ищет курс по cyber-номеру, а не по id).
		i64 startEvent = -1;
		for (i64 i = (i64)p->events.size() - 1; i >= 0; i--)
		{
			const RpEvent &e = p->events[i];
			if (e.type == RPEVENT_TIMER_EVENT && e.data.timer.type == RpEvent::RpEventData::TimerEvent::TIMER_START)
			{
				startEvent = i;
				break;
			}
		}
		if (startEvent < 0)
		{
			Abort(ctx, "no_timer_start");
			return;
		}
		p->events[startEvent].data.timer.index = course->id;

		// Пауза на конце куска: выход из паузы или из prac (там кусок кончается открытой парой
		// PAUSE) — вторую паузу не открываем, её закроет RESUME восстановленного рана.
		bool pausedAtEnd = false;
		for (const RpEvent &e : p->events)
		{
			if (e.type != RPEVENT_TIMER_EVENT)
			{
				continue;
			}
			switch (e.data.timer.type)
			{
				case RpEvent::RpEventData::TimerEvent::TIMER_PAUSE:
					pausedAtEnd = true;
					break;
				case RpEvent::RpEventData::TimerEvent::TIMER_RESUME:
				case RpEvent::RpEventData::TimerEvent::TIMER_START:
				case RpEvent::RpEventData::TimerEvent::TIMER_END:
				case RpEvent::RpEventData::TimerEvent::TIMER_STOP:
					pausedAtEnd = false;
					break;
				default:
					break;
			}
		}

		// Оружие: индексы в кадрах куска — индексы списка ТОЙ сессии. Список этой сессии живёт на
		// главном потоке — здесь только таблица соответствия, переписывает кадры рабочий поток.
		KZRecordingService *rs = player->recordingService;
		auto weaponRemap = std::make_shared<std::unordered_map<i32, i32>>();
		for (const auto &entry : p->weapons)
		{
			i32 mapped = -1;
			for (i32 i = 0; i < (i32)rs->weapons.size(); i++)
			{
				if (rs->weapons[i] == entry.second)
				{
					mapped = i;
					break;
				}
			}
			if (mapped < 0)
			{
				rs->weapons.push_back(entry.second);
				mapped = (i32)rs->weapons.size() - 1;
			}
			(*weaponRemap)[entry.first] = mapped;
		}

		// Стык: живые тики ложатся сразу за последним кадром куска. Уже записанное с момента
		// восстановления (секунды) сдвигаем здесь, дальнейшее сдвинет PushData.
		const u32 spliceTick = p->ticks.back().serverTick + 1;
		p->ticks.back().post.replayFlags.splice = true;
		rec->tickShiftTo = spliceTick;
		rec->tickShiftActive = true;
		for (TickData &t : rec->tickData)
		{
			rec->ShiftFrame(t);
		}
		for (RpEvent &e : rec->rpEvents)
		{
			e.serverTick = rec->ShiftTick(e.serverTick);
		}
		for (RpJumpStats &j : rec->jumps)
		{
			j.overall.serverTick = rec->ShiftTick(j.overall.serverTick);
		}
		for (CmdData &c : rec->cmdData)
		{
			rec->ShiftCmd(c);
		}

		// Пара стыка. PAUSE — на первом тике продолжения (восстановленный ран стоит на ForcePause,
		// её RESUME придёт живым событием, когда игрок продолжит). Если паузы восстановления не было
		// (вето листенера) — закрываем пару сразу, иначе вся запись после стыка считалась бы паузой.
		RpEvent junction = {};
		junction.type = RPEVENT_TIMER_EVENT;
		junction.serverTick = spliceTick;
		junction.data.timer.index = -1;
		junction.data.timer.time = (f32)ctx.restoredTime;
		if (!pausedAtEnd)
		{
			junction.data.timer.type = RpEvent::RpEventData::TimerEvent::TIMER_PAUSE;
			p->events.push_back(junction);
		}
		if (!ctx.pausedAtRestore)
		{
			junction.data.timer.type = RpEvent::RpEventData::TimerEvent::TIMER_RESUME;
			p->events.push_back(junction);
		}

		if (!KZRecordingService::fileWriter)
		{
			Abort(ctx, "no_file_writer");
			return;
		}
		const std::string chunkPath = Recorder::ChunkBasePath(rec->uuid) + "_0.chunk";
		const std::string localPath = LocalPath(ctx.key);
		std::string sourceName = source;
		KZRecordingService::fileWriter->QueueTask(
			[ctx, p, weaponRemap, chunkPath, localPath, sourceName]() -> std::function<void()>
			{
				for (TickData &t : p->ticks)
				{
					if (t.weapon >= 0)
					{
						auto it = weaponRemap->find(t.weapon);
						t.weapon = it != weaponRemap->end() ? it->second : -1;
					}
				}
				std::vector<char> chunk;
				Recorder::BuildChunkBuffer(chunk, p->ticks, p->subtickCounts, p->subtickMoves, p->events, p->jumps, p->cmds, p->cmdSubtickCounts,
										   p->cmdSubtickMoves);
				const bool written = utils::WriteBufferToFile(chunkPath.c_str(), chunk);
				if (written && p->raw)
				{
					// Докачанный кусок — копией на диск этого сервера (повторный выход/возврат сюда же).
					utils::WriteBufferToFile(localPath.c_str(), *p->raw);
				}
				const size_t frames = p->ticks.size();
				return [ctx, chunkPath, written, frames, sourceName]() { Attach(ctx, chunkPath, written, frames, sourceName.c_str()); };
			});
	}

	void OnLoaded(const SpliceContext &ctx, std::shared_ptr<Parsed> p, bool fromLocal);

	// Шаг 1 (рабочий поток): чтение и разбор куска. buffer == nullptr — читать локальный файл.
	void ParseAsync(const SpliceContext &ctx, std::shared_ptr<std::vector<char>> buffer, bool fromLocal)
	{
		if (!KZRecordingService::fileWriter)
		{
			Abort(ctx, "no_file_writer");
			return;
		}
		const std::string relPath = LocalPath(ctx.key);
		KZRecordingService::fileWriter->QueueTask(
			[ctx, buffer, fromLocal, relPath]() -> std::function<void()>
			{
				auto parsed = std::make_shared<Parsed>();
				if (!buffer)
				{
					std::vector<char> local;
					if (ReadWholeFile(AbsPath(relPath), local))
					{
						ParseContainer(local.data(), local.size(), *parsed);
					}
					else
					{
						parsed->reason = "no_local_file";
					}
				}
				else
				{
					ParseContainer(buffer->data(), buffer->size(), *parsed);
					if (parsed->ok)
					{
						parsed->raw = buffer;
					}
				}
				return [ctx, parsed, fromLocal]() { OnLoaded(ctx, parsed, fromLocal); };
			});
	}

	// Докачка куска из api: GET /replays/v1/partial (сверка id на стороне api) → публичный URL.
	void LoadRemote(const SpliceContext &ctx)
	{
		// Ран уже остановлен/закончен, пока читался локальный файл, — качать незачем.
		if (!FindPendingRecorder(ctx))
		{
			return;
		}
		std::string apiMode;
		if (!ApiEligible(ctx.key, apiMode))
		{
			Abort(ctx, "no_local_file");
			return;
		}
		std::string url = KZOptionService::GetOptionStr("cybEmitUrl", "");
		if (!url.empty() && url.back() == '/')
		{
			url.pop_back();
		}
		HTTP::Request req(HTTP::Method::GET, url + "/replays/v1/partial");
		req.SetQuery("steamId64", std::to_string(ctx.key.steamId64));
		req.SetQuery("map", ctx.key.map);
		req.SetQuery("course", std::to_string(ctx.key.course));
		req.SetQuery("mode", apiMode);
		req.SetQuery("styles", ctx.key.styles);
		req.SetQuery("partialId", ctx.partialId);
		const char *token = KZOptionService::GetOptionStr("cybEmitToken", "");
		if (token && token[0] != '\0')
		{
			req.SetHeader("Authorization", std::string("Bearer ") + token);
		}
		// clang-format off
		req.Send(
			[ctx](HTTP::Response resp)
			{
				if (resp.status < 200 || resp.status >= 300)
				{
					Abort(ctx, resp.status == 404 ? "remote_not_found" : "remote_http_error");
					return;
				}
				std::optional<std::string> body = resp.Body();
				Json json(body.value_or(""));
				std::string downloadUrl, remoteId;
				if (!json.IsValid() || !json.Get("url", downloadUrl) || !json.Get("partialId", remoteId) || downloadUrl.empty()
					|| remoteId != ctx.partialId)
				{
					Abort(ctx, "remote_bad_response");
					return;
				}
				HTTP::Request download(HTTP::Method::GET, downloadUrl);
				download.Send(
					[ctx](HTTP::Response file)
					{
						if (file.status < 200 || file.status >= 300)
						{
							Abort(ctx, "download_http_error");
							return;
						}
						std::optional<std::vector<char>> raw = file.RawBody();
						if (!raw.has_value() || raw->empty() || raw->size() >= KZOutboxService::maxReplayBytes)
						{
							Abort(ctx, "download_bad_body");
							return;
						}
						ParseAsync(ctx, std::make_shared<std::vector<char>>(std::move(*raw)), false);
					},
					[ctx]() { Abort(ctx, "download_network_error"); });
			},
			[ctx]() { Abort(ctx, "remote_network_error"); });
		// clang-format on
	}

	void OnLoaded(const SpliceContext &ctx, std::shared_ptr<Parsed> p, bool fromLocal)
	{
		if (p->ok && p->id == ctx.partialId)
		{
			Prepare(ctx, p, fromLocal ? "local" : "remote");
			return;
		}
		if (fromLocal)
		{
			// Локального куска нет или он чужой (устарел: ран с этим ключом потом бежал на другом
			// сервере) — идём в api.
			if (p->ok)
			{
				KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_local_stale steam_id=%llu partial=%s local=%s\n",
							(unsigned long long)ctx.steamId64, ctx.partialId.c_str(), p->id.c_str());
			}
			LoadRemote(ctx);
			return;
		}
		Abort(ctx, p->ok ? "remote_id_mismatch" : p->reason);
	}
} // namespace

bool KZPartialReplay::MakeKey(KZPlayer *player, i32 courseNumber, Key &out)
{
	if (!player || !player->IsAuthenticated())
	{
		return false;
	}
	bool mapNameOk = false;
	CUtlString mapName = g_pKZUtils->GetCurrentMapName(&mapNameOk);
	if (!mapNameOk || mapName.IsEmpty())
	{
		return false;
	}
	out.steamId64 = player->GetSteamId64();
	out.map = mapName.Get();
	out.course = courseNumber;
	out.mode = KZ::mode::GetModeInfo(player->modeService).shortModeName.Get();
	out.styles = KZSavedRunService::BuildStylesString(player).Get();
	return true;
}

void KZPartialReplay::SaveOnDisconnect(KZPlayer *player, const Key &key, std::string &outPartialId)
{
	outPartialId.clear();
	// На disconnect движок уже может снять аутентификацию. Ключ проверен в MakeKey.
	if (!player->hasPrime && !player->profileService->HasRecordPlaytime())
	{
		return;
	}
	KZRecordingService *rs = player->recordingService;
	// Живой рекордер рана — САМЫЙ ПОЗДНИЙ из живых: он и принадлежит текущему рану.
	auto it = rs->runRecorders.end();
	for (auto candidate = rs->runRecorders.begin(); candidate != rs->runRecorders.end(); ++candidate)
	{
		if (candidate->desiredStopTime < 0.0f)
		{
			it = candidate;
		}
	}
	if (it == rs->runRecorders.end())
	{
		return; // рекордера нет (карта без записи ранов, ран без реплея) — куска не будет
	}
	if (it->splicePending)
	{
		// Кусок прошлого выхода ещё не вставлен (игрок вышел сразу после восстановления): прежний
		// кусок остаётся в силе — он покрывает ран до прошлого выхода, а с тех пор игрок стоял на
		// паузе восстановления.
		outPartialId = it->splicePartialId;
		rs->runRecorders.erase(it);
		KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_kept steam_id=%llu key=%s partial=%s reason=splice_pending\n",
					(unsigned long long)key.steamId64, Stem(key).c_str(), outPartialId.c_str());
		return;
	}
	if (!KZRecordingService::fileWriter)
	{
		return;
	}

	const std::string partialId = UUID_t().ToString();
	if (partialId.size() != kIdLength)
	{
		return;
	}
	auto rec = std::make_shared<RunRecorder>(std::move(*it));
	rs->runRecorders.erase(it);
	// Весь список оружия сессии: кадры куска могли уйти на диск частями, и отбор «упомянутых в
	// памяти» (CopyWeaponsToRecorder) их бы не увидел. Индексы — индексы этого списка.
	rec->weaponTable.clear();
	for (i32 i = 0; i < (i32)rs->weapons.size(); i++)
	{
		rec->weaponTable.push_back({i, rs->weapons[i]});
	}
	outPartialId = partialId;

	const std::string relPath = LocalPath(key);
	const std::string stem = Stem(key);
	std::string apiMode;
	const bool upload = ApiEligible(key, apiMode);
	KZOutboxService::PartialMeta meta = MakeMeta(key, apiMode, "put", partialId);
	const u64 steamId64 = key.steamId64;

	// Сериализация и запись — на рабочем потоке (длинный ран — десятки МБ): префикс пишется в
	// буфер ДО реплея, лишней копии нет. Аплоад — с главного (HTTP и outbox живут там).
	KZRecordingService::fileWriter->QueueTask(
		[rec, partialId, relPath, stem, upload, meta, steamId64]() -> std::function<void()>
		{
			auto buffer = std::make_shared<std::vector<char>>();
			buffer->insert(buffer->end(), kMagic, kMagic + sizeof(kMagic));
			buffer->insert(buffer->end(), partialId.begin(), partialId.end());
			const size_t frames = rec->totalTicksRecorded;
			const bool serialized = rec->WriteToMemory(*buffer);
			const bool written = serialized && utils::WriteBufferToFile(relPath.c_str(), *buffer);
			return [buffer, partialId, stem, upload, meta, steamId64, frames, written]()
			{
				if (!written)
				{
					KZ_LOG_WARN(LogChannel::Replays, "[cyb] partial_replay_save_failed steam_id=%llu key=%s partial=%s\n",
								(unsigned long long)steamId64, stem.c_str(), partialId.c_str());
					return;
				}
				KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_saved steam_id=%llu key=%s partial=%s frames=%zu bytes=%zu upload=%d\n",
							(unsigned long long)steamId64, stem.c_str(), partialId.c_str(), frames, buffer->size(), (int)upload);
				if (!upload)
				{
					return;
				}
				KZOutboxService::EnqueuePartial(stem, meta);
				KZOutboxService::SendPartial(stem, meta, buffer);
			};
		});
}

void KZPartialReplay::ResumeAfterRestore(KZPlayer *player, const Key &key, const std::string &partialId, f64 restoredTime)
{
	if (partialId.empty() || !KZRecordingService::fileWriter || !player->MayRegisterRecordsBeforeRunEnd())
	{
		return;
	}
	// Та же политика, что у OnTimerStart: сервер не пишет раны на неглобальных картах — не пишем и
	// восстановленный.
	if (!KZOptionService::GetOptionInt("recordNonGlobalRuns", true) && KZGlobalService::IsCurrentMapConfirmedNotGlobal())
	{
		return;
	}
	if (!player->timerService->GetCourse() || !player->GetPlayerPawn())
	{
		return;
	}
	KZRecordingService *rs = player->recordingService;
	for (const RunRecorder &existing : rs->runRecorders)
	{
		if (existing.desiredStopTime < 0.0f)
		{
			return; // живой рекордер уже есть — ран не наш (не должно случаться: таймер не бежал)
		}
	}

	rs->runRecorders.push_back(RunRecorder(player));
	RunRecorder &rec = rs->runRecorders.back();
	// Предзапись кольцевого буфера (спаун, телепорт восстановления) — не начало рана: начало
	// приедет куском. Шапку (курс/режим/стили/игрок) оставляем.
	rec.tickData.clear();
	rec.subtickCounts.clear();
	rec.subtickMoves.clear();
	rec.rpEvents.clear();
	rec.jumps.clear();
	rec.cmdData.clear();
	rec.cmdSubtickCounts.clear();
	rec.cmdSubtickMoves.clear();
	rec.totalTicksRecorded = 0;
	rec.splicePending = true;
	rec.splicePartialId = partialId;
	rec.tickShiftFrom = (u32)g_pKZUtils->GetServerGlobals()->tickcount;

	SpliceContext ctx(player->GetClient()->GetUserID());
	ctx.steamId64 = player->GetSteamId64();
	ctx.recorderUuid = rec.uuid;
	ctx.key = key;
	ctx.partialId = partialId;
	ctx.restoredTime = restoredTime;
	ctx.pausedAtRestore = player->timerService->GetPaused();
	KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_resume steam_id=%llu key=%s partial=%s local=%d\n", (unsigned long long)ctx.steamId64,
				Stem(key).c_str(), partialId.c_str(), (int)LocalFileExists(LocalPath(key)));
	if (LocalFileExists(LocalPath(key)))
	{
		ParseAsync(ctx, nullptr, true);
	}
	else
	{
		LoadRemote(ctx);
	}
}

void KZPartialReplay::Invalidate(const Key &key, const std::string &partialId, const char *reason)
{
	const std::string relPath = LocalPath(key);
	if (LocalFileExists(relPath))
	{
		utils::RemoveFile(relPath.c_str());
	}
	std::string apiMode;
	if (partialId.empty() || !ApiEligible(key, apiMode))
	{
		return;
	}
	KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_invalidate steam_id=%llu key=%s partial=%s reason=%s\n", (unsigned long long)key.steamId64,
				Stem(key).c_str(), partialId.c_str(), reason ? reason : "-");
	const std::string stem = Stem(key);
	KZOutboxService::PartialMeta meta = MakeMeta(key, apiMode, "delete", partialId);
	KZOutboxService::EnqueuePartial(stem, meta);
	KZOutboxService::SendPartial(stem, meta, nullptr);
}

void KZPartialReplay::PurgeExpiredLocal()
{
	namespace fs = std::filesystem;
	std::error_code ec;
	const std::string dir = AbsPath(KZ_PARTIAL_REPLAY_PATH);
	if (!fs::exists(dir, ec))
	{
		return;
	}
	const auto now = fs::file_time_type::clock::now();
	u32 removed = 0;
	for (const auto &entry : fs::directory_iterator(dir, ec))
	{
		std::error_code entryEc;
		if (!entry.is_regular_file(entryEc))
		{
			continue;
		}
		auto mtime = fs::last_write_time(entry.path(), entryEc);
		if (entryEc || now - mtime < std::chrono::seconds(kTtlSeconds))
		{
			continue;
		}
		if (fs::remove(entry.path(), entryEc))
		{
			removed++;
		}
	}
	if (removed > 0)
	{
		KZ_LOG_INFO(LogChannel::Replays, "[cyb] partial_replay_purged count=%u\n", removed);
	}
}
