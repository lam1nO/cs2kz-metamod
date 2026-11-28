#include "cs2kz.h"
#include "data.h"
#include "session.h"
#include "filesystem.h"
#include "utils/utils.h"
#include "utils/uuid.h"
#include "compression.h"
#include "playback.h"
#include "bot.h"
#include <thread>
#include <mutex>
#include <atomic>

CConVar<bool> kz_replay_playback_skins_enable("kz_replay_playback_skins_enable", FCVAR_NONE, "Enables applying player skins during replay playback.",
											  true);
CConVar<CUtlString> kz_replay_bot_default_crosshair("kz_replay_bot_default_crosshair", FCVAR_NONE,
													"Static crosshair code for the replay bot when the replay has none.", "");

static KZ::replaysystem::data::ReplayPlayback g_currentReplays[KZ::replaysystem::session::Count] = {};
static KZ::replaysystem::data::AsyncLoadStatus g_loadStatuses[KZ::replaysystem::session::Count] = {};
static std::thread g_loadThreads[KZ::replaysystem::session::Count];
static std::atomic<bool> g_cancelLoads[KZ::replaysystem::session::Count] {};

namespace KZ::replaysystem::data
{
	void FreeReplayData(ReplayPlayback *replay)
	{
		if (replay->tickData)
		{
			delete[] replay->tickData;
			replay->tickData = nullptr;
		}
		if (replay->subtickData)
		{
			delete[] replay->subtickData;
			replay->subtickData = nullptr;
		}
		if (replay->weapons)
		{
			delete[] replay->weapons;
			replay->weapons = nullptr;
		}
		if (replay->weaponIndices)
		{
			delete[] replay->weaponIndices;
			replay->weaponIndices = nullptr;
		}
		if (replay->jumps)
		{
			delete[] replay->jumps;
			replay->jumps = nullptr;
		}
		if (replay->events)
		{
			delete[] replay->events;
			replay->events = nullptr;
		}
		// AWR-разрез принадлежит реплею (ReplayPlayback копируется по значению, владелец —
		// текущий g_currentReplays[session::Current()]), поэтому освобождается здесь же, вместе с кадрами.
		if (replay->awrDead)
		{
			delete replay->awrDead;
		}
		*replay = {};
	}

	void ResetReplayState(ReplayPlayback *replay)
	{
		// Reset all tracking indices
		replay->currentJump = 0;
		replay->currentEvent = 0;

		// Reset checkpoint/teleport counters
		replay->currentCpIndex = -1;
		replay->currentCheckpoint = 0;
		replay->currentTeleport = 0;

		// Reset timer state
		replay->courseName[0] = '\0';
		replay->startTime = 0.0f;
		replay->paused = false;
		replay->pausedTime = 0.0f;
		replay->accumulatedPauseTime = 0.0f;
		replay->pauseStartTime = 0.0f;
		replay->endTime = 0.0f;
		replay->stopTick = 0;
		replay->lastSplitTime = 0.0f;
		replay->lastCPZTime = 0.0f;
		replay->lastStageTime = 0.0f;

		// Reset replay pause state
		replay->replayPaused = false;

		// Позиция плейхеда внутри кадра — часть состояния воспроизведения, обнуляется
		// вместе с ним. Саму скорость (playbackSpeed) здесь НЕ трогаем: сик не должен
		// сбрасывать выбранную зрителем скорость; она задаётся на старте реплея.
		replay->tickFraction = 0.0f;
	}

	ReplayPlayback *GetCurrentReplay()
	{
		return &g_currentReplays[session::Current()];
	}

	bool IsReplayValid()
	{
		return g_currentReplays[session::Current()].valid;
	}

	bool IsReplayPlaying()
	{
		return g_currentReplays[session::Current()].playingReplay;
	}

	void SetCurrentTick(u32 tick)
	{
		g_currentReplays[session::Current()].currentTick = tick;
	}

	u32 GetCurrentTick()
	{
		return g_currentReplays[session::Current()].currentTick;
	}

	u32 GetTickCount()
	{
		return g_currentReplays[session::Current()].tickCount;
	}

	i32 GetCurrentCpIndex()
	{
		return g_currentReplays[session::Current()].currentCpIndex;
	}

	i32 GetCheckpointCount()
	{
		return g_currentReplays[session::Current()].currentCheckpoint;
	}

	i32 GetTeleportCount()
	{
		return g_currentReplays[session::Current()].currentTeleport;
	}

	bool IsAwrMode()
	{
		return g_currentReplays[session::Current()].awrMode;
	}

	f32 GetReplayTime()
	{
		if (g_currentReplays[session::Current()].startTime == 0.0f)
		{
			return 0.0f;
		}
		if (g_currentReplays[session::Current()].paused)
		{
			// На записанной паузе время заморожено (TIMER_PAUSE в events.cpp).
			return g_currentReplays[session::Current()].pausedTime;
		}
		// Активное время ВСЕГДА исключает всю накопленную паузу.
		return g_pKZUtils->GetServerGlobals()->curtime - g_currentReplays[session::Current()].startTime
			   - g_currentReplays[session::Current()].accumulatedPauseTime;
	}

	f32 GetEndTime()
	{
		if (g_currentReplays[session::Current()].stopTick == 0)
		{
			return 0.0f;
		}
		if (g_currentReplays[session::Current()].stopTick + 192 < g_currentReplays[session::Current()].currentTick) // 3 seconds
		{
			return 0.0f;
		}
		return g_currentReplays[session::Current()].endTime;
	}

	bool GetPaused()
	{
		return g_currentReplays[session::Current()].paused;
	}

	static_function void UpdateProgress(const char *cursor, const char *dataStart, size_t totalSize, std::atomic<f32> &progress)
	{
		if (totalSize > 0)
		{
			size_t bytesRead = static_cast<size_t>(cursor - dataStart);
			progress = static_cast<f32>(bytesRead) / static_cast<f32>(totalSize);
			KZ_LOG_DEBUG(LogChannel::Replays, "Replay load progress: %zu bytes, %.2f%%\n", bytesRead, progress.load() * 100.0f);
		}
	}

	// Шапка файла: u32 длины + protobuf + проверка версии. Общий первый шаг обоих
	// разборов (полного плейбека и CutSource) — раскладка не имеет права разъехаться.
	// cursor сдвигается на начало секции тиков.
	static_function bool ParseHeaderPrefixed(const char *&cursor, const char *end, ReplayHeader &header)
	{
		if (cursor + (ptrdiff_t)sizeof(u32) > end)
		{
			return false;
		}
		u32 headerSize = 0;
		memcpy(&headerSize, cursor, sizeof(headerSize));
		cursor += sizeof(headerSize);

		if (headerSize == 0 || headerSize > 5 * 1024 * 1024) // sanity limit 5MB
		{
			return false;
		}
		if (cursor + (ptrdiff_t)headerSize > end)
		{
			return false;
		}

		std::string serialized(cursor, cursor + headerSize);
		cursor += headerSize;

		if (!header.ParseFromString(serialized))
		{
			return false;
		}
		return header.version() >= 1 && header.version() <= KZ_REPLAY_VERSION;
	}

	// Пропуск zstd-секции без распаковки: 12-байтная шапка CompressedSectionHeader
	// (compression.h) плюс сжатые байты. Нужен CutSource, чтобы перескочить оружие и
	// джампстаты и добраться до событий.
	//
	// Потолка на `uncompressedSize` здесь НЕТ намеренно: секция не распаковывается, ни одной
	// аллокации по этому числу не делается, и байтовая граница тут защищала бы не от чего.
	// Единственное, что важно, — `compressedSize` в пределах буфера: он двигает курсор, и
	// мусорное значение увело бы разбор событий за конец файла (проверка ниже).
	static_function bool SkipCompressedSection(const char *&cursor, const char *end)
	{
		using SectionHeader = KZ::replaysystem::compression::CompressedSectionHeader;
		if (cursor + (ptrdiff_t)sizeof(SectionHeader) > end)
		{
			return false;
		}
		SectionHeader header;
		memcpy(&header, cursor, sizeof(header));
		cursor += sizeof(header);
		if (cursor + (ptrdiff_t)header.compressedSize > end)
		{
			return false;
		}
		cursor += header.compressedSize;
		return true;
	}

	// Потолок РАСПАКОВАННЫХ БАЙТ секции по умолчанию — 256 МиБ. Применяется к тикам и
	// событиям; сабтики этот тракт вообще не распаковывает (см. ReadTickDataSkipSubticks),
	// поэтому потолка у них больше нет. У тиков это размер ДЕЛЬТА-буфера (только изменённые
	// поля плюс 8 Б флагов на кадр), а не массива TickData: замер на WR kz_kiwiconvulsion —
	// 68 МБ на 1 371 445 кадров, ~50 Б на кадр. Самый большой файл, который примет api
	// (128 МБ сжатых, REPLAY_UPLOAD_MAX_BYTES), даёт ~200 МБ — потолок с запасом его
	// пропускает и при этом остаётся тормозом на абсурд из мусорной шапки. В пике у тиков
	// живут ОБА буфера сразу (`new char[uncompressedSize]` в compression::ReadTickSection плюс
	// `resize(elementCount)` в DecodeTickDataBuffer); второй ограничивает maxTicks. Ссылки
	// здесь и ниже — по ИМЕНАМ функций, а не по номерам строк: номера в
	// compression.cpp сдвигаются при каждой правке файла.
	static constexpr u64 KZ_CUT_MAX_SECTION_BYTES = 256ull * 1024ull * 1024ull;

	// Максимум на ЧИСЛО КАДРОВ (elementCount секции тиков) задаёт ВЫЗЫВАЮЩИЙ (maxTicks,
	// константы KZ_CUT_MAX_TICKS_* в data.h): бэкфиллу — 4 000 000 (~17 часов при 64 тик/с),
	// `!lead` и дельте таймера — прежний 1 000 000 (~4.3 часа).
	//
	// Почему отдельной границей, а не байтами: смысл проверки — отсечь абсурд из мусорной
	// шапки (там elementCount доходит до 4 млрд, то есть до терабайтов запроса), а не
	// выгадать память на легальных файлах. Отказ здесь у бэкфилла необратим: воркер
	// отправляет на него `awrMs: null`, и файл больше никогда не вернётся в бэклог.
	//
	// До этой правки потолок был один, 1 000 000 кадров, в расчёте на «двухчасовой ран как
	// самый длинный». Реальность другая: WR kz_kiwiconvulsion (4:24:51, 09.10) — это 1 371 445
	// кадров в файле (с предзаписью и паузами), секция тиков 39.8 МБ сжатых / 68 МБ
	// дельта-буфера. Файл отвергался как parse_failed, и AWR на карте не было вовсе.
	//
	// Бэкфиллу 4 млн — ОЦЕНКА сверху того, что вообще попадёт на платформу: api принимает
	// файл до 128 МБ (REPLAY_UPLOAD_MAX_BYTES) целиком, и при плотности этого файла (~29 Б
	// сжатых тиков на кадр, плюс сабтики и прочие секции) это меньше 4 млн кадров; плотный
	// ран сжимается иначе, поэтому это граница-тормоз, а не точный предел. Пик памяти одного
	// разбора на 4 млн кадров — ~1.4 ГБ (вектор TickData 264 Б на кадр ~1 ГиБ + дельта-буфер
	// ~200 МБ + сам файл до 128 МБ), по одному файлу на слот kz_awr_backfill_concurrency
	// (по умолчанию 1; расчёт для N слотов — CYBER.md, «Память разбора»).
	//
	// `!lead` и дельта таймера остаются на 1 млн НАМЕРЕННО: они разбирают файл в потоке на
	// каждого игрока (у первичных загрузок общего бюджета нет, см. KZ_LEAD_REBUILD_BUDGET), и
	// на смене карты с 20–30 игроками ~0.5 ГБ на разбор длинного WR сложились бы в гигабайты
	// на инстанс. Поднимать его — только вместе с общим бюджетом или дедупом разбора по файлу.

	// Подглядеть шапку секции, НЕ сдвигая курсор, и проверить общие границы: шапка целиком
	// лежит в буфере, сжатые байты не выходят за его конец, распакованный размер не больше
	// `maxUncompressedBytes`. false — файл битый.
	//
	// Потолок распакованных байт задаёт ВЫЗЫВАЮЩИЙ, а не функция: у секций разная цена
	// элемента, и общий потолок обязательно оказался бы ложным отказом для одной из них
	// (сабтики — 868 Б на кадр, у легитимного двухчасового рана это 381 МБ). Отказ здесь
	// необратим — воркер бэкфилла отправляет на него `awrMs: null`.
	static_function bool PeekSectionHeader(const char *cursor, const char *end, u64 maxUncompressedBytes,
										   KZ::replaysystem::compression::CompressedSectionHeader &out)
	{
		using SectionHeader = KZ::replaysystem::compression::CompressedSectionHeader;
		if (!cursor || cursor > end || (size_t)(end - cursor) < sizeof(SectionHeader))
		{
			return false;
		}
		memcpy(&out, cursor, sizeof(out));
		const size_t avail = (size_t)(end - cursor) - sizeof(SectionHeader);
		if ((u64)out.compressedSize > (u64)avail)
		{
			return false;
		}
		if ((u64)out.uncompressedSize > maxUncompressedBytes)
		{
			return false;
		}
		return true;
	}

	CutSource LoadCutSourceFromMemory(const char *data, size_t size, u64 maxTicks)
	{
		CutSource out;
		if (!data || size == 0)
		{
			return out;
		}

		const char *cursor = data;
		const char *end = data + size;

		if (!ParseHeaderPrefixed(cursor, end, out.header))
		{
			return out;
		}

		// ПРЕ-ВАЛИДАЦИЯ секций до всякой распаковки. Это единственная защита от битого файла
		// в данном тракте: форк собирается с `-fno-exceptions` (AMBuildScript), то есть
		// bad_alloc/length_error поймать нечем в принципе, а распаковщик аллоцирует ровно по
		// числам ИЗ ФАЙЛА. Поэтому абсурдные размеры отсекаются здесь, а не в аллокаторе.
		// Все проверки — на подглядывании шапки без сдвига курсора, сам разбор ниже не
		// меняется.
		using SectionHeader = KZ::replaysystem::compression::CompressedSectionHeader;
		SectionHeader tickHeader {}, eventHeader {};
		const char *probe = cursor;

		// Секция тиков. compression::ReadTickSection делает `new char[uncompressedSize]`
		// (границу держит PeekSectionHeader), а DecodeTickDataBuffer — `resize(elementCount)`
		// уже массивом TickData, поэтому ограничиваем И число кадров (maxTicks).
		if (!PeekSectionHeader(probe, end, KZ_CUT_MAX_SECTION_BYTES, tickHeader))
		{
			return out;
		}
		if ((u64)tickHeader.elementCount > maxTicks)
		{
			out.failReason = "too_many_ticks";
			return out;
		}

		// Секция сабтиков идёт сразу за тиками. Разрезу и `!lead` она НЕ НУЖНА, а стоит она
		// 868 Б на кадр против 264 Б у самих тиков — три четверти пика памяти разбора (на
		// двухчасовом ране ~400 МиБ на ОДИН файл, а файлов в полёте до N, см.
		// kz_awr_backfill_concurrency). Поэтому её здесь не распаковывают вовсе:
		// ReadTickDataSkipSubticks двигает курсор по compressedSize из её шапки.
		//
		// Заодно отпали и её проверки (elementCount, uncompressedSize, делимость для v<4):
		// они защищали аллокации по числам ИЗ ФАЙЛА, а аллокаций в этой секции больше нет.
		// Границу буфера держит сам пропуск. Побочно это перестало отвергать древние файлы
		// без сабтиков (v<4 с elementCount == 0) — для них разрез теперь считается.
		if (!KZ::replaysystem::compression::ReadTickDataSkipSubticks(cursor, end, out.ticks, out.header.version()))
		{
			return out;
		}

		// Оружие и джампстаты — мимо: разрезу и !lead они не нужны, а распаковка стоила бы
		// памяти на рабочем потоке. Отсюда и единственная проверка у них — что `compressedSize`
		// не уводит курсор за конец буфера (см. SkipCompressedSection).
		if (!SkipCompressedSection(cursor, end) || !SkipCompressedSection(cursor, end))
		{
			return out;
		}

		// Секция событий: compression::ReadEventsCompressed делает `resize(elementCount)`
		// массивом RpEvent, а Decompress следом пишет туда до `uncompressedSize` байт. Как
		// было и у сабтиков —
		// ВЕРХНЯЯ ГРАНИЦА, не равенство: меньший `uncompressedSize` законен, больший означает
		// запись за концом вектора.
		//
		// Число элементов здесь ограничиваем БАЙТОВЫМ потолком (а не maxTicks, как у
		// кадров): событий в ране единицы тысяч (сплиты, ТП, смены стиля), и 256 МиБ — это
		// миллионы записей, то есть на легальный файл граница не влияет вообще. Без неё
		// мусорный elementCount (до 4 млрд) ушёл бы прямо в resize.
		if (!PeekSectionHeader(cursor, end, KZ_CUT_MAX_SECTION_BYTES, eventHeader)
			|| (u64)eventHeader.elementCount * sizeof(RpEvent) > KZ_CUT_MAX_SECTION_BYTES
			|| (u64)eventHeader.uncompressedSize > (u64)eventHeader.elementCount * sizeof(RpEvent))
		{
			return out;
		}

		if (!KZ::replaysystem::compression::ReadEventsCompressed(cursor, end, out.events))
		{
			return out;
		}

		// Кадры `!prac` — замороженными (позиции/счётчики точки входа): разрез и луч `!lead`
		// обязаны видеть prac как обычную паузу, а не ноуклип-полёт (playback.h).
		playback::FreezePracFrames(out.ticks.data(), (u32)out.ticks.size());

		out.valid = true;
		return out;
	}

	// Parses replay data from an in-memory byte array.
	static_function ReplayPlayback LoadReplayFromMemory(const char *data, size_t size, UUID_t uuid, std::atomic<f32> &progress,
														std::atomic<bool> &shouldCancel)
	{
		ReplayPlayback result = {};
		progress = 0.0f;

		const char *cursor = data;
		const char *end = data + size;

		// Read length-prefixed protobuf header
		if (shouldCancel)
		{
			return result;
		}
		KZ_LOG_DEBUG(LogChannel::Replays, "Loading replay protobuf header...\n");

		// Шапка и проверка версии — общий помощник (см. ParseHeaderPrefixed).
		if (!ParseHeaderPrefixed(cursor, end, result.header))
		{
			return result;
		}

		UpdateProgress(cursor, data, size, progress);

		// Load tick data
		if (shouldCancel)
		{
			return result;
		}
		KZ_LOG_DEBUG(LogChannel::Replays, "Loading compressed tick data...\n");

		std::vector<TickData> tickDataVec;
		std::vector<SubtickData> subtickDataVec;

		if (!KZ::replaysystem::compression::ReadTickDataCompressed(cursor, end, tickDataVec, subtickDataVec, result.header.version()))
		{
			return result;
		}
		// Playback reads the first tick immediately and indexes subticks by the same playhead.
		if (tickDataVec.empty() || subtickDataVec.size() < tickDataVec.size())
		{
			return result;
		}

		result.tickCount = tickDataVec.size();
		tickDataVec.shrink_to_fit();
		subtickDataVec.shrink_to_fit();
		result.tickData = tickDataVec.data();
		result.subtickData = subtickDataVec.data();
		new (&tickDataVec) std::vector<TickData>();
		new (&subtickDataVec) std::vector<SubtickData>();

		UpdateProgress(cursor, data, size, progress);

		// Load weapon data
		if (shouldCancel)
		{
			delete[] result.tickData;
			delete[] result.subtickData;
			return {};
		}
		KZ_LOG_DEBUG(LogChannel::Replays, "Loading weapons...\n");

		std::vector<std::pair<i32, EconInfo>> weaponTableVec;

		if (!KZ::replaysystem::compression::ReadWeaponsCompressed(cursor, end, weaponTableVec))
		{
			delete[] result.tickData;
			delete[] result.subtickData;
			return {};
		}

		result.weaponTableSize = weaponTableVec.size();
		result.weaponIndices = new i32[result.weaponTableSize];
		result.weapons = new EconInfo[result.weaponTableSize];
		for (size_t i = 0; i < weaponTableVec.size(); i++)
		{
			result.weaponIndices[i] = weaponTableVec[i].first;
			result.weapons[i] = weaponTableVec[i].second;
		}

		UpdateProgress(cursor, data, size, progress);

		// Load jump stats
		if (shouldCancel)
		{
			delete[] result.tickData;
			delete[] result.subtickData;
			delete[] result.weaponIndices;
			delete[] result.weapons;
			return {};
		}
		KZ_LOG_DEBUG(LogChannel::Replays, "Loading compressed jump stats...\n");

		std::vector<RpJumpStats> jumpsVec;

		if (!KZ::replaysystem::compression::ReadJumpsCompressed(cursor, end, jumpsVec, result.header.version()))
		{
			delete[] result.tickData;
			delete[] result.subtickData;
			delete[] result.weaponIndices;
			delete[] result.weapons;
			return {};
		}

		result.numJumps = jumpsVec.size();
		if (result.numJumps > 0)
		{
			result.jumps = new RpJumpStats[result.numJumps];
			for (size_t i = 0; i < result.numJumps; i++)
			{
				result.jumps[i] = std::move(jumpsVec[i]);
			}
		}
		else
		{
			result.jumps = nullptr;
		}

		UpdateProgress(cursor, data, size, progress);

		// Load events
		if (shouldCancel)
		{
			delete[] result.tickData;
			delete[] result.subtickData;
			delete[] result.weaponIndices;
			delete[] result.weapons;
			delete[] result.jumps;
			return {};
		}
		KZ_LOG_DEBUG(LogChannel::Replays, "Loading compressed events...\n");

		std::vector<RpEvent> eventsVec;

		if (!KZ::replaysystem::compression::ReadEventsCompressed(cursor, end, eventsVec))
		{
			delete[] result.tickData;
			delete[] result.subtickData;
			delete[] result.weaponIndices;
			delete[] result.weapons;
			delete[] result.jumps;
			return {};
		}

		result.numEvents = eventsVec.size();
		eventsVec.shrink_to_fit();
		result.events = eventsVec.data();
		new (&eventsVec) std::vector<RpEvent>();

		UpdateProgress(cursor, data, size, progress);

		result.uuid = uuid;
		result.valid = true;
		progress = 1.0f;
		return result;
	}

	// File-based entry point: reads the entire file into memory then parses.
	static_function ReplayPlayback LoadReplayWithProgress(const char *path, std::atomic<f32> &progress, std::atomic<bool> &shouldCancel)
	{
		ReplayPlayback result = {};

		FileHandle_t file = g_pFullFileSystem->Open(path, "rb");
		if (!file)
		{
			return result;
		}

		size_t fileSize = g_pFullFileSystem->Size(file);
		std::vector<char> fileData(fileSize);
		if (g_pFullFileSystem->Read(fileData.data(), (int)fileSize, file) != (int)fileSize)
		{
			g_pFullFileSystem->Close(file);
			return result;
		}
		g_pFullFileSystem->Close(file);

		UUID_t uuid = {};
		if (!UUID_t::FromString(CUtlString(path).GetBaseFilename().StripExtension().Get(), &uuid))
		{
			return result;
		}

		return LoadReplayFromMemory(fileData.data(), fileSize, uuid, progress, shouldCancel);
	}

	// Memory-based entry point: parse directly from a provided buffer.
	static_function ReplayPlayback LoadReplayWithProgress(const char *data, size_t size, UUID_t uuid, std::atomic<f32> &progress,
														  std::atomic<bool> &shouldCancel)
	{
		return LoadReplayFromMemory(data, size, uuid, progress, shouldCancel);
	}

	static_function void PrepareAsyncLoad(LoadSuccessCallback onSuccess, LoadFailureCallback onFailure)
	{
		CancelAsyncLoad();
		g_loadStatuses[session::Current()].state = LoadingState::Loading;
		g_loadStatuses[session::Current()].progress = 0.0f;
		g_cancelLoads[session::Current()] = false;
		{
			std::lock_guard<std::mutex> lock(g_loadStatuses[session::Current()].callbackMutex);
			g_loadStatuses[session::Current()].successCallback = onSuccess;
			g_loadStatuses[session::Current()].failureCallback = onFailure;
		}
		{
			std::lock_guard<std::mutex> lock(g_loadStatuses[session::Current()].errorMutex);
			g_loadStatuses[session::Current()].errorMessage.clear();
		}
		{
			std::lock_guard<std::mutex> lock(g_loadStatuses[session::Current()].replayMutex);
			FreeReplayData(&g_loadStatuses[session::Current()].completedReplay);
			g_loadStatuses[session::Current()].completedReplay = {};
		}
	}

	static_function void HandleAsyncResult(ReplayPlayback &result)
	{
		if (g_cancelLoads[session::Current()])
		{
			// Load was cancelled, cleanup and exit
			FreeReplayData(&result);
			{
				std::lock_guard<std::mutex> lock(g_loadStatuses[session::Current()].errorMutex);
				g_loadStatuses[session::Current()].errorMessage = "Replay - Load Cancelled";
			}
			g_loadStatuses[session::Current()].state = LoadingState::Failed;
			return;
		}

		if (!result.valid)
		{
			{
				std::lock_guard<std::mutex> lock(g_loadStatuses[session::Current()].errorMutex);
				g_loadStatuses[session::Current()].errorMessage = "Replay - Invalid File Format";
			}
			g_loadStatuses[session::Current()].state = LoadingState::Failed;
			return;
		}

		// Success - store result for main thread to process
		{
			std::lock_guard<std::mutex> lock(g_loadStatuses[session::Current()].replayMutex);
			g_loadStatuses[session::Current()].completedReplay = result;
		}
		g_loadStatuses[session::Current()].state = LoadingState::Completed;
	}

	void LoadReplayAsync(std::string path, LoadSuccessCallback onSuccess, LoadFailureCallback onFailure)
	{
		PrepareAsyncLoad(onSuccess, onFailure);
		g_loadThreads[session::Current()] = std::thread(
			[path = std::move(path), index = session::Current()]()
			{
				session::Scope scope(index);
				ReplayPlayback result =
					LoadReplayWithProgress(path.c_str(), g_loadStatuses[session::Current()].progress, g_cancelLoads[session::Current()]);
				HandleAsyncResult(result);
			});
	}

	void LoadReplayMemoryAsync(std::vector<char> data, UUID_t uuid, LoadSuccessCallback onSuccess, LoadFailureCallback onFailure)
	{
		PrepareAsyncLoad(onSuccess, onFailure);
		g_loadThreads[session::Current()] = std::thread(
			[data = std::move(data), uuid, index = session::Current()]() mutable
			{
				session::Scope scope(index);
				ReplayPlayback result = LoadReplayWithProgress(data.data(), data.size(), uuid, g_loadStatuses[session::Current()].progress,
															   g_cancelLoads[session::Current()]);
				HandleAsyncResult(result);
			});
	}

	AsyncLoadStatus *GetLoadStatus()
	{
		return &g_loadStatuses[session::Current()];
	}

	bool IsLoading()
	{
		return g_loadStatuses[session::Current()].state == LoadingState::Loading;
	}

	void CancelAsyncLoad()
	{
		g_cancelLoads[session::Current()] = true;
		auto &worker = g_loadThreads[session::Current()];
		if (worker.joinable())
		{
			worker.join();
		}
		g_loadStatuses[session::Current()].state = LoadingState::Idle;
	}

	void ProcessAsyncLoadCompletion()
	{
		LoadingState currentState = g_loadStatuses[session::Current()].state.load();

		if (currentState == LoadingState::Completed)
		{
			// Handle successful load
			ReplayPlayback completedReplay;
			LoadSuccessCallback successCallback;

			// Get the completed replay and callback
			{
				std::lock_guard<std::mutex> replayLock(g_loadStatuses[session::Current()].replayMutex);
				std::lock_guard<std::mutex> callbackLock(g_loadStatuses[session::Current()].callbackMutex);

				completedReplay = g_loadStatuses[session::Current()].completedReplay;
				successCallback = g_loadStatuses[session::Current()].successCallback;

				// Clear the completed replay from the status struct
				g_loadStatuses[session::Current()].completedReplay = {};
			}

			// Process the completion on the main thread
			if (completedReplay.valid)
			{
				// Заменяется только бот текущего владельца; чужая/битая карта не оставит старую пешку.
				bot::KickBot();
				playback::ClearPauseSegments();
				FreeReplayData(&g_currentReplays[session::Current()]);
				g_currentReplays[session::Current()] = completedReplay;

				// Call the success callback if it exists
				if (successCallback)
				{
					successCallback();
				}
			}

			// Reset state to idle
			g_loadStatuses[session::Current()].state = LoadingState::Idle;
		}
		else if (currentState == LoadingState::Failed)
		{
			// Handle failed load
			std::string errorMessage;
			LoadFailureCallback failureCallback;

			// Get the error message and callback
			{
				std::lock_guard<std::mutex> errorLock(g_loadStatuses[session::Current()].errorMutex);
				std::lock_guard<std::mutex> callbackLock(g_loadStatuses[session::Current()].callbackMutex);

				errorMessage = g_loadStatuses[session::Current()].errorMessage;
				failureCallback = g_loadStatuses[session::Current()].failureCallback;
			}

			// Call the failure callback if it exists
			if (failureCallback)
			{
				failureCallback(errorMessage.c_str());
			}

			// Reset state to idle
			g_loadStatuses[session::Current()].state = LoadingState::Idle;
		}
	}

} // namespace KZ::replaysystem::data
