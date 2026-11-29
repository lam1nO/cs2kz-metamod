#ifndef KZ_REPLAY_H
#define KZ_REPLAY_H

#include "common.h"
#include "sdk/entity/cbaseplayerweapon.h"
#include "kz_replay.pb.h" // Protobuf definitions for replay header
// relative to csgo/
#include "kz/mode/kz_bhop.h"
// Runtime links cs2kz/data into the instance's persistent volume.
#define KZ_REPLAY_FILE(suffix) (KZ::bhop::Enabled() ? "addons/cs2kz/data/bhop-replays" suffix : "kzreplays" suffix)
#define KZ_REPLAY_PATH KZ_REPLAY_FILE("")
#define KZ_REPLAY_DOWNLOADS_PATH KZ_REPLAY_FILE("/downloads")

class CSubtickMoveStep;
class KZPlayer;

enum : u32
{
	// v6: RpJumpStats::GeneralData дополнена originalJumpType и failstat-полями (#7 — в реплей
	// рана пишутся ВСЕ прыжки, включая невалидные и failstat'ы). Секция прыжков пишется сырым
	// memcpy структуры, поэтому рост layout обязан ехать через версию: читатель v<=5 разбирает
	// старую раскладку отдельно (см. ReadJumpsCompressed).
	KZ_REPLAY_VERSION = 6,
};

// Maximum subtick moves per tick. The theoretical engine maximum is 64, but 36 is a much more reasonable amount.
static constexpr u32 MAX_SUBTICK_MOVES = 36;

enum ReplayType : u32
{
	RP_MANUAL = 0,  // Contain who saved the replay.
	RP_CHEATER = 1, // Contain a reason and a reporter.
	RP_RUN = 2,
	RP_JUMPSTATS = 3 // Contain all jumpstats events that happen throughout the replay. Does not contain timer events.
};

enum RpEventType
{
	RPEVENT_TIMER_EVENT,
	RPEVENT_MODE_CHANGE,
	RPEVENT_STYLE_CHANGE,
	RPEVENT_TELEPORT,
};

struct RpFlags
{
	bool ducking: 1;
	bool ducked: 1;
	bool desiresDuck: 1;
	// Кадр записан в `!prac` (опция replayRecordPrac): лежит внутри паузной пары PAUSE→RESUME,
	// обычный плейбек его пропускает вместе с паузой, показывает только `!replay … full`.
	// Разрез AWR и `!lead` видят такой кадр ЗАМОРОЖЕННЫМ в точке входа в prac
	// (playback::FreezePracFrames) — иначе ноуклип-полёт сшивался бы с телепортами рана.
	// Старые сборки бит не читают: размер структуры тот же (1 байт), бит для них — ноль.
	bool prac: 1;
	// Последний кадр КУСКА рана из бэкапа (SavedRuns, kz/savedrun/kz_partial_replay.h): сразу
	// после него — стык склейки «до выхода игрока | после восстановления». Кадры куска и
	// продолжения идут подряд по serverTick, стык лежит внутри паузной пары, поэтому обычный
	// плейбек его пропускает, а `!replay … full` показывает разрыв. Разрез AWR читает бит как
	// прибытие телепорта (восстановление возвращает игрока на чекпоинт — та же петля, что `!tp`).
	// Как и prac — размер структуры тот же, старые сборки бит не читают.
	bool splice: 1;
};

struct RpModeStyleInfo
{
	char name[64];
	char shortName[64];
	char md5[33];
};

struct RpStyleChangeInfo : public RpModeStyleInfo
{
	bool clearStyles;
};

class Jump;

// This struct is really big; run replays therefore store a slim variant of it, without aaCalls
// (see Recorder::PushData).
struct RpJumpStats
{
	struct GeneralData
	{
		u32 serverTick;
		f32 takeoffOrigin[3];
		f32 adjustedTakeoffOrigin[3];
		f32 takeoffVelocity[3];
		f32 landingOrigin[3];
		f32 adjustedLandingOrigin[3];

		u8 jumpType;
		u8 distanceTier;
		f32 totalDistance;
		f32 maxSpeed;
		f32 maxHeight;
		f32 airtime;
		f32 duckDuration;
		f32 duckEndDuration;
		f32 release;
		f32 block;
		f32 edge;
		f32 landingEdge;
		char invalidateReason[256];

		// --- v6 ---
		// Тип прыжка до инвалидации: GetReportJumpType() читает его на failstat'ах и при jsAlways,
		// а невалидные прыжки теперь в реплей попадают, так что копией jumpType уже не обойтись.
		u8 originalJumpType;
		// Failstat нельзя восстановить из invalidateReason: Jump::IsFailstat() смотрит failstatValid,
		// а дистанция/синк/страйфы у failstat'а берутся из отдельных полей, не из агрегатов.
		bool isFailstat;
		// Паддинг здесь явный: секция прыжков едет в файл сырым memcpy, а `= {}` зануления
		// паддинг-байтов не гарантирует — без этого поля два байта в файле были бы мусором.
		u8 reserved[2];
		f32 miss;
		f32 failstatDistance;
		f32 failstatOffset;
		f32 failstatSync;
		f32 failstatBadAngles;
		f32 failstatTotalDistance;
		i32 failstatStrafeCount;
	} overall;

	struct StrafeData
	{
		f32 duration;
		f32 badAngles;
		f32 overlap;
		f32 deadAir;
		f32 syncDuration;
		f32 width;
		f32 airGain;
		f32 maxGain;
		f32 airLoss;
		f32 collisionGain;
		f32 collisionLoss;
		f32 externalGain;
		f32 externalLoss;
		f32 strafeMaxSpeed;
		bool hasArStats;
		f32 arMax;
		f32 arMedian;
		f32 arAverage;
	};

	std::vector<StrafeData> strafes;

	struct AAData
	{
		u32 strafeIndex;
		f32 externalSpeedDiff;
		f32 prevYaw;
		f32 currentYaw;
		f32 startFraction;
		f32 endFraction;
		f32 wishDir[3];
		f32 wishSpeed;
		f32 accel;
		f32 surfaceFriction;
		f32 duration;
		u32 buttons[3];
		f32 velocityPre[3];
		f32 velocityPost[3];
		bool ducking;
	};

	std::vector<AAData> aaCalls;

	static void FromJump(RpJumpStats &out, Jump *jump);
	static void ToJump(Jump &out, RpJumpStats *js);
	void PrintJump(KZPlayer *bot);
};

struct RpEvent
{
	RpEventType type;
	u32 serverTick;

	union RpEventData
	{
		struct TimerEvent
		{
			enum TimerEventType
			{
				TIMER_START,
				TIMER_END,
				TIMER_STOP,
				TIMER_PAUSE,
				TIMER_RESUME,
				TIMER_SPLIT,
				TIMER_CPZ,
				TIMER_STAGE,
			} type;

			i32 index; // Course ID for start/end, split number for split, checkpoint number for cpz, stage number for stage.
			f32 time;  // Final time for end, time reached split/checkpoint/stage for split/cpz/stage. Current time for pause/stop/resume.
		} timer;

		RpModeStyleInfo modeChange;

		RpStyleChangeInfo styleChange;

		struct
		{
			bool hasOrigin;
			bool hasAngles;
			bool hasVelocity;
			f32 origin[3];
			f32 angles[3];
			f32 velocity[3];
		} teleport;
	} data;
};

static_assert(std::is_trivial<RpEvent>::value, "RpEvent must be a trivial type");

struct SubtickData
{
	u32 numSubtickMoves;

	struct RpSubtickMove
	{
		f32 when;
		// u32 instead of u64 because buttons above 32 bits look irrelevant.
		u32 button;

		union
		{
			bool pressed;

			struct
			{
				f32 analog_forward_delta;
				f32 analog_left_delta;
				f32 pitch_delta;
				f32 yaw_delta;
			} analogMove;
		};

		bool IsAnalogInput()
		{
			return button == 0;
		}

		void FromMove(const CSubtickMoveStep &step);
	} subtickMoves[MAX_SUBTICK_MOVES];
};

static_assert(std::is_trivial<SubtickData>::value, "SubtickData must be a trivial type");

struct TickData
{
	u32 serverTick {};
	f32 gameTime {};
	f32 realTime {};
	u64 unixTime {};
	/* Note:
		Pre data is obtained at the start of physics simulation, post data is obtained at the end.
		Current input represents a simple version of CUserCmd, and is obtained on SetupMove/CreateMove pre hook.
	*/
	// This can change multiple times in a tick.
	// For the sake of playback we just store and use the very last input (which should have a non zero frametime).
	u32 cmdNumber {};
	u32 clientTick {};
	f32 forward {};
	f32 left {};
	f32 up {};
	bool leftHanded {};
	i32 weapon; // -1 if no weapon

	struct
	{
		i32 index;
		i32 checkpointCount;
		i32 teleportCount;
	} checkpoint {};

	struct MovementData
	{
		Vector origin = vec3_origin;
		Vector velocity = vec3_origin;
		QAngle angles = vec3_angle;
		u32 buttons[3] {};
		f32 jumpPressedTime {};
		// Quack
		f32 duckSpeed {};
		f32 duckAmount {};
		f32 duckOffset {};
		f32 lastDuckTime {};
		RpFlags replayFlags {};
		u32 entityFlags {};
		MoveType_t moveType = MOVETYPE_WALK;
	} pre, post;

	struct ModernJumpPre
	{
		i32 lastActualJumpPressTick {};
		f32 lastActualJumpPressFrac {};
		i32 lastUsableJumpPressTick {};
		f32 lastUsableJumpPressFrac {};
		i32 lastLandedTick {};
		f32 lastLandedFrac {};
		Vector lastLandedVelocity {};
	} modernJump {};
};

// While tick data is only recorded during certain conditions, metadata is recorded every time the server receives a move message from the client.
struct CmdData
{
	u32 serverTick {};
	f32 gameTime {};
	f32 realTime {};
	u64 unixTime {};
	f32 framerate {};
	f32 latency {};
	f32 avgLoss {};
	u32 cmdNumber {};
	u32 clientTick {};
	f32 forward {};
	f32 left {};
	f32 up {};
	u64 buttons[3] {};
	QAngle angles {};
	i32 mousedx {};
	i32 mousedy {};
	f32 sensitivity {};
	f32 m_yaw {};
	f32 m_pitch {};
};

// Unified protobuf header type
using ReplayHeader = cs2kz::replay::ReplayHeader;

#endif // KZ_REPLAY_H
