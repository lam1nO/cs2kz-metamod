#pragma once

// Keep every candidate: a prior revision's PB can outrank a playable run
// by the same player. SQLite preserves numeric time and UUIDv7 ordering.
inline constexpr char sql_get_bhop_replay_candidates[] = R"(
    SELECT t.ID
    FROM Times t
    JOIN MapCourses c ON c.ID = t.MapCourseID
    JOIN Maps m ON m.ID = c.MapID
    JOIN Players p ON p.SteamID64 = t.SteamID64
    WHERE m.Name = '%s' AND c.Name = '%s' AND t.ModeID = %d AND t.StyleIDFlags = 0
        AND (%llu = 0 OR t.SteamID64 = %llu)
        AND (%d = 0 OR t.Teleports = 0)
        AND NOT EXISTS (
            SELECT 1 FROM Bans b WHERE b.SteamID64 = t.SteamID64
                AND (b.ExpiresAt IS NULL OR b.ExpiresAt > CURRENT_TIMESTAMP)
        )
    ORDER BY t.RunTime, t.ID
)";
