
constexpr char sql_getpb[] = R"(
    SELECT Times.ID, Times.RunTime, Times.Teleports 
        FROM Times
        INNER JOIN MapCourses ON Times.MapCourseID = MapCourses.ID
        INNER JOIN Maps ON MapCourses.MapID = Maps.ID
        WHERE Times.SteamID64=%llu 
        AND Maps.Name='%s' AND MapCourses.Name='%s' 
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu
        ORDER BY Times.RunTime 
        LIMIT %d
)";

constexpr char sql_getpbpro[] = R"(
    SELECT Times.ID, Times.RunTime 
        FROM Times
        INNER JOIN MapCourses ON MapCourses.ID = Times.MapCourseID
        INNER JOIN Maps ON Maps.ID = MapCourses.MapID
        WHERE Times.SteamID64=%llu
        AND Maps.Name='%s' AND MapCourses.Name='%s' 
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu
        AND Times.Teleports=0 
        ORDER BY Times.RunTime 
        LIMIT %d
)";

// Match the UUIDv7 tie-break used by the course top and the WR replay.
constexpr char sql_get_bhop_pb[] = R"(
    SELECT t.ID, t.RunTime, t.Teleports
        FROM Times t
        INNER JOIN MapCourses mc ON t.MapCourseID = mc.ID
        INNER JOIN Maps m ON mc.MapID = m.ID
        WHERE t.SteamID64 = %llu
        AND m.Name = '%s' AND mc.Name = '%s'
        AND t.ModeID = %d AND t.StyleIDFlags = %llu
        AND (%d = 0 OR t.Teleports = 0)
        ORDER BY t.RunTime, t.ID
        LIMIT 1
)";

constexpr char sql_getmaprank[] = R"(
    SELECT COUNT(DISTINCT Times.SteamID64) + 1
        FROM Times 
        INNER JOIN MapCourses ON MapCourses.ID=Times.MapCourseID 
        INNER JOIN Maps ON Maps.ID = MapCourses.MapID
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Maps.Name='%s' AND MapCourses.Name='%s' 
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu AND Times.RunTime <
            (SELECT MIN(Times.RunTime) 
            FROM Times 
            INNER JOIN MapCourses ON MapCourses.ID=Times.MapCourseID 
            INNER JOIN Maps ON Maps.ID = MapCourses.MapID
            INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
            LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
            WHERE Bans.ID IS NULL AND Times.SteamID64=%llu AND Maps.Name='%s'
            AND MapCourses.Name='%s' AND Times.ModeID=%d AND Times.StyleIDFlags=%llu)
)";

constexpr char sql_getmaprankpro[] = R"(
    SELECT COUNT(DISTINCT Times.SteamID64) + 1
        FROM Times 
        INNER JOIN MapCourses ON MapCourses.ID=Times.MapCourseID 
        INNER JOIN Maps ON Maps.ID = MapCourses.MapID
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Maps.Name='%s' AND MapCourses.Name='%s' 
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu AND Times.Teleports=0
        AND Times.RunTime < 
            (SELECT MIN(Times.RunTime) 
            FROM Times 
            INNER JOIN MapCourses ON MapCourses.ID=Times.MapCourseID 
            INNER JOIN Maps ON Maps.ID = MapCourses.MapID
            INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
            LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
            WHERE Bans.ID IS NULL AND Times.SteamID64=%llu AND Maps.Name='%s' 
            AND MapCourses.Name='%s' AND Times.ModeID=%d 
            AND Times.StyleIDFlags=%llu AND Times.Teleports=0)
)";

constexpr char sql_getlowestmaprank[] = R"(
    SELECT COUNT(DISTINCT Times.SteamID64) 
        FROM Times 
        INNER JOIN MapCourses ON MapCourses.ID=Times.MapCourseID 
        INNER JOIN Maps ON Maps.ID = MapCourses.MapID
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Maps.Name='%s' 
        AND MapCourses.Name='%s' AND Times.ModeID=%d 
        AND Times.StyleIDFlags=%llu
)";

constexpr char sql_getlowestmaprankpro[] = R"(
    SELECT COUNT(DISTINCT Times.SteamID64) 
        FROM Times 
        INNER JOIN MapCourses ON MapCourses.ID=Times.MapCourseID 
        INNER JOIN Maps ON Maps.ID = MapCourses.MapID
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Maps.Name='%s'
        AND MapCourses.Name='%s' AND Times.ModeID=%d 
        AND Times.StyleIDFlags=%llu AND Times.Teleports=0
)";

// Caching PBs

constexpr char sql_getpbs[] = R"(
    SELECT x.RunTime, x.MapCourseID, x.ModeID, t.Metadata, x.StyleIDFlags
        FROM Times t
        INNER JOIN MapCourses mc ON mc.ID = t.MapCourseID
        INNER JOIN Maps m ON m.ID = mc.MapID
        INNER JOIN (
            SELECT MIN(t.RunTime) AS RunTime, t.MapCourseID, t.ModeID, t.StyleIDFlags, t.SteamID64
                FROM Times t
                WHERE t.SteamID64=%llu
                GROUP BY t.MapCourseID, t.ModeID, t.StyleIDFlags, t.SteamID64
        ) x ON x.RunTime = t.RunTime AND x.MapCourseID = t.MapCourseID AND x.ModeID = t.ModeID AND x.StyleIDFlags = t.StyleIDFlags AND x.SteamID64 = t.SteamID64
        WHERE m.Name = '%s'
)";

constexpr char sql_getpbspro[] = R"(
    SELECT x.RunTime, x.MapCourseID, x.ModeID, t.Metadata, x.StyleIDFlags
        FROM Times t
        INNER JOIN MapCourses mc ON mc.ID = t.MapCourseID
        INNER JOIN Maps m ON m.ID = mc.MapID
        INNER JOIN (
            SELECT MIN(t.RunTime) AS RunTime, t.MapCourseID, t.ModeID, t.StyleIDFlags, t.SteamID64
                FROM Times t
                WHERE t.SteamID64=%llu AND t.Teleports=0 
                GROUP BY t.MapCourseID, t.ModeID, t.StyleIDFlags, t.SteamID64
        ) x ON x.RunTime = t.RunTime AND x.MapCourseID = t.MapCourseID AND x.ModeID = t.ModeID AND x.StyleIDFlags = t.StyleIDFlags AND x.SteamID64 = t.SteamID64
        WHERE m.Name = '%s' AND t.Teleports = 0
)";
