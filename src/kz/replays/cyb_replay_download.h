/*
 * cyb_replay_download.h — `!replay pb`/`!replay wr`: резолв и докачка
 * центрального PB/WR-реплея Cyber-платформы (api GET /replays/v1/resolve),
 * затем запуск существующего плейбека (kz/replays/commands.cpp).
 *
 * Ключ резолва: map = текущая карта, course = cyber-номер ТЕКУЩЕГО курса
 * игрока (нет курса → 0, см. KZ::course::GetCyberCourseNumber), mode =
 * короткое api-имя ТЕКУЩЕГО режима игрока. Именно ключ по построению — это
 * mode-гейт спеки: kzt-реплей из vnl недоступен, т.к. запрос с mode=vnl
 * никогда не найдёт запись, загруженную под mode=kzt.
 *
 * WR = overall (nub) серверный рекорд.
 *
 * PRO (`WRPro`/`PBPro`, они же `!replay wrpro`/`pbpro`/`gpbpro`): с 26.09 новый
 * PRO-PB выгружается отдельной строкой type=pbpro (submission.cpp,
 * TryUploadCentralReplay) — в том числе когда NUB-PB держит более быстрый TP-ран.
 * Для истории до этого api отдаёт pb-файл, только если лучший overall-ран игрока
 * сам без телепортов (NUB-PB и PRO-PB — один ран). Иначе честный 404: показать
 * ран с ТП под видом pro-рекорда хуже, чем сказать «нет».
 *
 * Fail-open в сторону пользователя: любая ошибка (нет конфига, сеть, 404,
 * неожиданный ответ) — только сообщение в чат + лог, ран/сервер не страдают.
 */
#pragma once

#include "common.h"
#include "sdk/datatypes.h"

#include <functional>
#include <string>

class KZPlayer;
struct KZCourseDescriptor;

namespace CybReplayDownload
{
	enum class Kind
	{
		PB,
		WR,
		PBPro,
		WRPro,
		// AWR (absolute world record) — лучший ран ПОСЛЕ вырезки телепорт-петель.
		// steamId64 не нужен: это рекорд сети, как WR.
		AWR,
	};

	// targetSteamId64 используется только для Kind::PB и Kind::PBPro (0 — не задан
	// явно, вызывающий код обязан подставить player->GetSteamId64() для "своего" PB
	// заранее — см. commands.cpp). Для Kind::WR/WRPro параметр игнорируется:
	// резолв рекорда сети не фильтрует по игроку.
	void RequestAndPlay(KZPlayer *player, Kind kind, u64 targetSteamId64);

	// BHop records are local. Return the selected UUID and path on the game thread,
	// or empty strings when the current course/revision has no playable candidate.
	using BhopRecordCallback = std::function<void(CPlayerUserId, std::string, std::string)>;
	void RequestBhopRecord(KZPlayer *player, const KZCourseDescriptor *course, const char *mode, Kind kind,
						   u64 targetSteamId64, BhopRecordCallback onReady);
	const KZCourseDescriptor *GetBhopRecordCourse(KZPlayer *player);

	// Тот же резолв и та же докачка, но БЕЗ плейбека: колбэку уезжает ПУТЬ к готовому
	// файлу в `downloads/` (`!lead`, src/kz/lead). Ни ожидание (SetPending*), ни LoadReplay
	// здесь не зовутся — реплей-бот не спавнится, глобальный плейбек не трогается.
	//
	// Путь, а не байты, намеренно: файл реплея — до 32 МБ, и его чтение обязано жить на
	// рабочем потоке получателя, а не в тике колбэка. К моменту вызова файл гарантированно
	// лежит на диске (кэш-хит либо только что записанная докачка) — ровно то же, на что
	// опирается путь плейбека (LoadReplay читает файл сам, асинхронно).
	//
	// Колбэк зовётся на ГЛАВНОМ потоке (колбэк Steam HTTP). Игрок к этому моменту мог уйти —
	// поэтому в него приходит CPlayerUserId, а не указатель: получатель обязан сам сделать
	// ToPlayer и проверить результат. ПУСТАЯ строка означает отказ (нет записи, сеть, мусор в
	// ответе): фразу в чат выбирает вызывающая фича, сам RequestFile в чат НЕ пишет.
	void RequestFile(KZPlayer *player, Kind kind, u64 targetSteamId64, std::function<void(CPlayerUserId, std::string)> onReady);

	// Резолв БЕЗ докачки и БЕЗ плейбека: наружу уходят только метаданные записи. Нужен `!awr`
	// (src/kz/replays/cyb_awr_info.cpp): там спрашивают «сколько и чей», файл не нужен вовсе —
	// а он до 32 МБ, и качать его ради одной строки в чат было бы абсурдом.
	//
	// Колбэк зовётся на ГЛАВНОМ потоке (колбэк Steam HTTP) и РОВНО ОДИН раз, в том числе на
	// отказе: получатель обязан сам сделать ToPlayer по CPlayerUserId (игрок мог уйти) и сам
	// выбрать фразу — RequestInfo в чат не пишет ничего.
	struct Info
	{
		// HTTP-статус резолва. Ноль — сетевой отказ (ответа не было вовсе); минус один — запрос
		// не отправляли: резолв невозможен по построению (центральные реплеи на сервере
		// выключены либо режим/карта не поддержаны ключом), ровно то же условие, на котором
		// RequestAndPlay печатает «Central Not Found».
		int status {};
		// Разобрали ли тело ответа. У не-2xx всегда false (тела нет и не ждали). На 2xx false
		// означает «ответ пришёл, но прочитать его нечем»: нечитаемое тело или не-JSON.
		//
		// Отдельно от status НАМЕРЕННО: `!awr` делает УТОЧНЯЮЩИЙ запрос по wr, которому нужен
		// ровно статус («файлы на ключе есть?»), и понижать ему статус из-за неожиданного тела
		// нельзя — игрок получил бы «не удалось» вместо честного «AWR ещё не посчитан», то есть
		// ровно то, ради чего уточняющий запрос и делается.
		bool bodyUsable {};
		// Время AWR в мс. Ноль = поля нет или оно null («разрез ещё не считали»). У не-AWR видов
		// api его тоже кладёт в ответ, но там оно к делу не относится.
		u64 awrMs {};
		// Держатель записи. Ноль = поля нет или в нём мусор. Смотреть его имеет смысл только
		// при bodyUsable.
		u64 steamId64 {};
	};

	void RequestInfo(KZPlayer *player, Kind kind, u64 targetSteamId64, std::function<void(CPlayerUserId, Info)> onDone);

	// Ожидание AWR-режима для следующего LoadReplay: резолв асинхронный, а путь загрузки
	// общий (кэш downloads/ и докачка оба зовут commands::LoadReplay, и туда нечем донести
	// вид записи). Привязано к UUID: `!replay <uuid>` с диска идёт в LoadReplay напрямую,
	// мимо резолва, и без привязки съел бы чужое ожидание. Take возвращает true только на
	// тот же uuid и в ЛЮБОМ случае гасит состояние — протухнуть ожиданию негде.
	// Тем же ожиданием едет и ВИД запроса (Kind) — для бейджа PB/WR в шапке карточки меню
	// реплея: в файле записи типа нет, это свойство запроса (data-availability.md §3).
	// Ставится на КАЖДОМ успешном резолве, не только у AWR.
	struct Pending
	{
		bool hasKind {}; // false — плейбек запущен мимо резолва, вид записи неизвестен
		Kind kind {};
		u64 awrMs {}; // только при kind == AWR; 0 — разрез ещё не считали
		bool awr {};
	};

	void SetPendingKind(const char *uuid, Kind kind);
	void SetPendingAwr(const char *uuid, u64 awrMs);
	bool TakePending(const char *uuid, Pending &out);
	// Снять ожидание, не потребляя (error-пути докачки: файла не будет, LoadReplay не позовут).
	void ClearPending();

	// !replay <uuid>: докачка конкретного реплея по UUID (api GET
	// /replays/v1/by-uuid). Вызывается из LoadReplay, когда файла нет локально —
	// глобал-сервис у нас отключён, KZGlobalService::RequestReplay мёртвый путь.
	void RequestAndPlayByUuid(KZPlayer *player, const char *uuid);
} // namespace CybReplayDownload
