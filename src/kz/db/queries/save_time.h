// =====[ GENERAL ]=====

constexpr char sql_getpb[] = R"(
    SELECT Times.RunTime, Times.Teleports 
        FROM Times 
        WHERE Times.MapCourseID=%d
        AND Times.SteamID64=%llu
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu
        ORDER BY Times.RunTime 
        LIMIT %d
)";

constexpr char sql_getpbpro[] = R"(
    SELECT Times.RunTime 
        FROM Times 
        WHERE Times.MapCourseID=%d
        AND Times.SteamID64=%llu
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu
        AND Times.Teleports=0 
        ORDER BY Times.RunTime 
        LIMIT %d
)";

// Run after the insert in the same transaction. Compare stored times before
// the SQL result API narrows numbers to float, and exclude the submitted UUID.
constexpr char sql_get_bhop_finish[] = R"(
    SELECT run.PreviousPB IS NULL,
           run.PreviousPB IS NULL OR run.RunTime < run.PreviousPB,
           COALESCE(run.RunTime - run.PreviousPB, 0),
           NOT EXISTS (
               SELECT 1
               FROM Times best
               JOIN Players p ON p.SteamID64 = best.SteamID64
               WHERE best.ID <> run.ID AND best.MapCourseID = run.MapCourseID
                 AND best.ModeID = run.ModeID AND best.StyleIDFlags = run.StyleIDFlags
                 AND (%d = 0 OR best.Teleports = 0) AND best.RunTime <= run.RunTime
                 AND NOT EXISTS (SELECT 1 FROM Bans b WHERE b.SteamID64 = best.SteamID64
                                 AND (b.ExpiresAt IS NULL OR b.ExpiresAt > CURRENT_TIMESTAMP))
           )
    FROM (
        SELECT t.ID, t.MapCourseID, t.ModeID, t.StyleIDFlags, t.RunTime, (
            SELECT MIN(pb.RunTime)
            FROM Times pb
            WHERE pb.ID <> t.ID AND pb.SteamID64 = t.SteamID64
              AND pb.MapCourseID = t.MapCourseID AND pb.ModeID = t.ModeID AND pb.StyleIDFlags = t.StyleIDFlags
              AND (%d = 0 OR pb.Teleports = 0)
        ) AS PreviousPB
        FROM Times t WHERE t.ID = '%s'
    ) run
)";

constexpr char sql_getmaprank[] = R"(
    SELECT COUNT(DISTINCT Times.SteamID64) + 1
        FROM Times 
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Times.MapCourseID=%d
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu AND Times.RunTime <
        (SELECT MIN(Times.RunTime) 
        FROM Times 
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Times.SteamID64=%llu AND Times.MapCourseID=%d
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu)
)";

constexpr char sql_getmaprankpro[] = R"(
    SELECT COUNT(DISTINCT Times.SteamID64) + 1
        FROM Times 
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Times.MapCourseID=%d
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu AND Times.Teleports=0
        AND Times.RunTime < 
        (SELECT MIN(Times.RunTime) 
        FROM Times 
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Times.SteamID64=%llu 
        AND Times.MapCourseID=%d AND Times.ModeID=%d 
        AND Times.StyleIDFlags=%llu AND Times.Teleports=0)
)";

constexpr char sql_getlowestmaprank[] = R"(
    SELECT COUNT(DISTINCT Times.SteamID64) 
        FROM Times 
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Times.MapCourseID=%d
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu
)";

constexpr char sql_getlowestmaprankpro[] = R"(
    SELECT COUNT(DISTINCT Times.SteamID64) 
        FROM Times 
        INNER JOIN Players ON Players.SteamID64=Times.SteamID64 
        LEFT JOIN Bans ON Bans.SteamID64=Players.SteamID64 AND (Bans.ExpiresAt IS NULL OR Bans.ExpiresAt > CURRENT_TIMESTAMP)
        WHERE Bans.ID IS NULL AND Times.MapCourseID=%d
        AND Times.ModeID=%d AND Times.StyleIDFlags=%llu AND Times.Teleports=0
)";
