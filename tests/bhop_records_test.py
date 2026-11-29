"""Exercise the native BHop finish transaction and replay UUID selection on SQLite."""
from pathlib import Path
import sqlite3
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = r'''
#include <cstdio>
#include "kz/db/queries/times.h"
namespace save {
#include "kz/db/queries/save_time.h"
}
namespace read {
#include "kz/db/queries/personal_best.h"
#include "kz/db/queries/course_top.h"
}
int main() {
    std::printf("%s\x1e", sql_times_insert);
    std::printf("%s\x1e", save::sql_get_bhop_finish);
    std::printf("%s\x1e%s\x1e", save::sql_getmaprank, save::sql_getmaprankpro);
    std::printf("%s\x1e", read::sql_get_bhop_pb);
    std::printf("%s\x1e%s", read::sql_getcoursetop, read::sql_getcoursetoppro);
}
'''
with tempfile.TemporaryDirectory(prefix="kz-bhop-records-") as tmp:
    query_bin = Path(tmp) / "query"
    subprocess.run(
        ["c++", "-std=c++17", "-I", str(root / "src"), "-x", "c++", "-", "-o", query_bin],
        input=source, text=True, check=True,
    )
    insert_sql, finish_sql, rank_sql, rank_pro_sql, pb_sql, top_sql, top_pro_sql = (
        subprocess.check_output([query_bin], text=True).replace("%llu", "%d").split("\x1e")
    )

db = sqlite3.connect(":memory:")
db.executescript("""
CREATE TABLE Maps (ID INTEGER PRIMARY KEY, Name TEXT);
CREATE TABLE MapCourses (ID INTEGER PRIMARY KEY, MapID INTEGER, Name TEXT);
CREATE TABLE Players (SteamID64 INTEGER PRIMARY KEY, Alias TEXT);
CREATE TABLE Bans (ID INTEGER PRIMARY KEY, SteamID64 INTEGER, ExpiresAt TEXT);
CREATE TABLE Times (ID TEXT PRIMARY KEY, SteamID64 INTEGER, MapCourseID INTEGER,
                    ModeID INTEGER, StyleIDFlags INTEGER, RunTime REAL, Teleports INTEGER,
                    Metadata TEXT, Created TEXT DEFAULT CURRENT_TIMESTAMP);
INSERT INTO Maps VALUES (1, 'bhop_test');
INSERT INTO MapCourses VALUES (1, 1, 'Main'), (2, 1, 'Bonus 1');
INSERT INTO Players VALUES (7, 'nova'), (8, 'stonewave'), (9, 'banned');
INSERT INTO Bans VALUES (1, 9, NULL);
""")

def insert(timestamp, player, mode, time, *, tp=0, course=1, style=0):
    run_id = f"{timestamp:08x}-0000-7000-8000-000000000000"
    db.execute(insert_sql % (run_id, player, course, mode, style, time, tp, '{}'))
    return run_id

def finish(run_id, pro=False):
    return db.execute(finish_sql % (int(pro), int(pro), run_id)).fetchone()

def rank(player, mode, pro=False):
    sql = rank_pro_sql if pro else rank_sql
    return db.execute(sql % (1, mode, 0, player, 1, mode, 0)).fetchone()[0]

def replay_pb(player, mode, pro=False):
    return db.execute(pb_sql % (player, "bhop_test", "Main", mode, 0, int(pro))).fetchone()[0]

def top(mode, pro=False):
    sql = top_pro_sql if pro else top_sql
    return [row[0] for row in db.execute(sql % ("bhop_test", "Main", mode, 0, 10, 0))]

original100 = insert(1, 7, 3, 0.080002)
assert finish(original100) == (1, 1, 0.0, 1)
original128 = insert(2, 7, 4, 0.078125)
assert finish(original128, pro=True) == (1, 1, 0.0, 1)
slower = insert(3, 7, 4, 0.085938)
assert finish(slower)[:2] == (0, 0)
assert finish(slower)[2] > 0

# Both inputs persist at the same seven-decimal precision, in both boards.
tied = insert(4, 7, 4, 0.07812504)
assert finish(tied) == finish(tied, pro=True) == (0, 0, 0.0, 0)
assert rank(7, 4) == rank(7, 4, pro=True) == 1
assert db.execute("SELECT COUNT(*) FROM Times WHERE RunTime = 0.078125").fetchone()[0] == 2

# A new personal best may tie another player's WR. The WR and original replay stay put.
first_for_other = insert(5, 8, 4, 0.078125)
assert finish(first_for_other) == finish(first_for_other, pro=True) == (1, 1, 0.0, 0)
assert rank(8, 4) == rank(8, 4, pro=True) == 1
ties100 = insert(13, 7, 3, 0.080002)
assert finish(ties100) == finish(ties100, pro=True) == (0, 0, 0.0, 0)
for pro in (False, True):
    assert replay_pb(7, 3, pro) == original100
    assert top(4, pro) == [original128, first_for_other]
    assert replay_pb(7, 4, pro) == original128
    assert replay_pb(8, 4, pro) == first_for_other
    assert top(3, pro) == [original100]

# Course, mode, exact style and eligibility scope the leaderboard independently.
insert(6, 8, 4, 0.05, course=2)
insert(7, 8, 4, 0.05, style=1)
insert(8, 9, 4, 0.05)
assert top(4) == [original128, first_for_other]

# A genuine stored improvement smaller than the old tolerance still wins.
micro = insert(9, 7, 4, 0.0781249, tp=1)
first, new_pb, delta, new_wr = finish(micro)
assert (first, new_pb, new_wr) == (0, 1, 1)
assert abs(delta - (-1e-7)) < 1e-15
assert top(4) == [micro, first_for_other]
assert top(4, pro=True) == [original128, first_for_other]
assert replay_pb(7, 4) == micro

# PRO can improve without improving the NUB PB. A worse PRO run cannot get a WR.
pro = insert(10, 7, 4, 0.0781249)
assert finish(pro) == (0, 0, 0.0, 0)
assert finish(pro, pro=True)[1:] == (1, delta, 1)
assert replay_pb(7, 4) == micro
assert replay_pb(7, 4, pro=True) == pro
assert finish(slower, pro=True)[3] == 0

# Comparisons happen before any float32 conversion by ISQLResult::GetFloat.
long_pb = insert(11, 7, 3, 150.1000000, course=2)
assert finish(long_pb) == (1, 1, 0.0, 1)
long_improvement = insert(12, 7, 3, 150.0999999, course=2)
assert finish(long_improvement)[0:2] == (0, 1)
assert finish(long_improvement)[2] < 0
print("PASS BHop 100/128 PB/WR ties, retained runs and replay UUIDs, PRO/NUB and stored precision")
