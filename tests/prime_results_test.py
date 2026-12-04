"""Verify the record access gate precedes result side effects in each entry path."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def function(path, signature):
    text = (ROOT / "src/kz" / path).read_text()
    start = text.index(signature)
    end = text.index("\n}", start)
    return text[start:end]


timer = function("timer/kz_timer.cpp", "bool KZTimerService::TimerEnd(")
assert timer.index("CanRegisterRecords()") < timer.index("RunSubmission::Create")
assert timer.index("timerRunning = false") < timer.index("Record Not Registered")
assert timer.index("Record Not Registered") < timer.index("KZ::analytics::OnRunFinished")
assert timer.index("KZ::analytics::OnRunFinished") < timer.index('InvalidateCurrent("finish")')

for method, effect in [
    ("OnTimerStart", "runRecorders.push_back"),
    ("OnTimerEnd", "recorder.End("),
]:
    body = function("recording/events.cpp", f"void KZRecordingService::{method}(")
    gate = "MayRegisterRecordsBeforeRunEnd()" if method == "OnTimerStart" else "CanRegisterRecords()"
    assert body.index(gate) < body.index(effect)

restore = function("savedrun/kz_partial_replay.cpp", "void KZPartialReplay::ResumeAfterRestore(")
assert restore.index("MayRegisterRecordsBeforeRunEnd()") < restore.index("runRecorders.push_back")

jump = function("jumpstats/kz_jumpstats.cpp", "void KZJumpstatsService::EndJump(")
assert jump.index("CanRegisterRecords()") < jump.index("AnnounceJump(")
assert jump.index("anticheatService->OnJumpFinish") < jump.index("KZ::jumptop::OnJumpFinish")
top = function("jumpstats/jumptop.cpp", "void KZ::jumptop::OnJumpFinish(")
assert top.index("CanRegisterRecords()") < top.index("SubmitPB(")
assert top.index("Record Not Registered") < top.index("MarkJumpForJumptop(")

record = function("recording/kz_recording.cpp", "SCMD(kz_rpsave,")
assert record.index("player->RequireReplayAccess()") < record.index("WriteCircularBufferToFileAsync")
assert record.index("target->CanUseReplays()") < record.index("WriteCircularBufferToFileAsync")


for signature in ["void LoadReplay(", "void LoadReplayForRecord("]:
    playback = function("replays/commands.cpp", signature)
    assert playback.index("RequireReplayAccess()") < playback.index("session::Bind(")

for signature in ["void CybReplayDownload::RequestAndPlay(", "void CybReplayDownload::RequestAndPlayByUuid("]:
    download = function("replays/cyb_replay_download.cpp", signature)
    assert download.index("RequireReplayAccess()") < download.index("req.Send(")


jump_replay = function("recording/events.cpp", "void KZRecordingService::OnJumpFinish(")
assert jump_replay.index("circularRecording->jumps.push_back") < jump_replay.index("CanRegisterRecords()")
assert jump_replay.index("CanRegisterRecords()") < jump_replay.index("jumpRecorders.push_back")

submission = function("timer/submission.cpp", "RunSubmission::RunSubmission(")
assert submission.index("verifiedPrime = player->HasVerifiedPrime()") < submission.index("this->global &= verifiedPrime")
assert submission.index("this->global &= verifiedPrime") < submission.index("SubmitGlobal()")
assert "this->submitEligible && verifiedPrime" in submission

access = function("kz_player.cpp", "bool KZPlayer::CanRegisterRecords()")
assert "IsAuthenticated() && this->HasRecordAccess()" in access
refresh = function("profile/kz_profile.cpp", "void KZProfileService::RefreshRecordPlaytime()")
assert refresh.index("recordPlaytimeRequestId != requestId") < refresh.index("recordPlaytimeRequestId = 0")
assert "qualifies && player->IsAuthenticated() && player->GetSteamId64() == steamID" in refresh
assert 'response.status == 200 && Json(response.Body().value_or("")).Get("totalSec", totalSeconds)' in refresh
assert "requiredSeconds = 50 * 60 * 60" in refresh
assert "totalSeconds >= requiredSeconds" in refresh

report = function("profile/kz_profile.cpp", "void KZProfileService::ReportRecordAccess(")
assert "this->player->CanRegisterRecords()" in report
assert '"/record-access-observation"' in report
profile_tick = function("profile/kz_profile.cpp", "void KZProfileService::OnPhysicsSimulatePost()")
assert "this->ReportRecordAccess();" in profile_tick

replay_access = function("kz_player.cpp", "bool KZPlayer::CanUseReplays()")
assert "IsAuthenticated()" in replay_access
assert "HasActiveRecordSubscription()" in replay_access
assert "HasRecordPlaytime()" not in replay_access

partial = function("savedrun/kz_partial_replay.cpp", "void KZPartialReplay::SaveOnDisconnect(")
assert partial.index("HasRecordAccess()") < partial.index("runRecorders.end()")
