"""Verify the ordered SQLite candidates for local BHop replay and lead."""
from pathlib import Path
import re
import sqlite3

root = Path(__file__).resolve().parents[1]
queries = root / "src/kz/replays/bhop_record_replay.h"
sql = re.search(r'R"\((.*?)\)"', queries.read_text(), re.S).group(1).replace("%llu", "%d")

db = sqlite3.connect(":memory:")
db.executescript("""
CREATE TABLE Maps (ID INTEGER PRIMARY KEY, Name TEXT);
CREATE TABLE MapCourses (ID INTEGER PRIMARY KEY, MapID INTEGER, Name TEXT);
CREATE TABLE Players (SteamID64 INTEGER PRIMARY KEY, Alias TEXT);
CREATE TABLE Bans (ID TEXT PRIMARY KEY, SteamID64 INTEGER, ExpiresAt TEXT);
CREATE TABLE Times (ID TEXT PRIMARY KEY, SteamID64 INTEGER, MapCourseID INTEGER,
                    ModeID INTEGER, StyleIDFlags INTEGER, RunTime REAL, Teleports INTEGER,
                    Created TEXT);
INSERT INTO Maps VALUES (1, 'bhop_test'), (2, 'bhop_other');
INSERT INTO MapCourses VALUES (1, 1, 'Main'), (2, 1, 'Bonus 1'), (3, 2, 'Main');
INSERT INTO Players VALUES (7, 'runner'), (8, 'other'), (9, 'banned');
INSERT INTO Bans VALUES ('ban', 9, NULL);
""")

def run(n, player, course, mode, time, teleports=0):
    uuid = f"{n:08x}-0000-7000-8000-000000000000"
    db.execute("INSERT INTO Times VALUES (?, ?, ?, ?, 0, ?, ?, CURRENT_TIMESTAMP)",
               (uuid, player, course, mode, time, teleports))
    return uuid

# The old fastest row can be unplayable (e.g. from another workshop revision).
stale = run(1, 7, 1, 3, 1.20)
active = run(3, 7, 1, 3, 1.30)
tied = run(4, 8, 1, 3, 1.30)
non_pro = run(5, 7, 1, 3, 1.25, 1)
auto128 = run(7, 7, 1, 4, 1.10)
bonus = run(8, 7, 2, 3, 1.00)
other_map = run(9, 7, 3, 3, 0.90)
run(10, 9, 1, 3, 0.80)

def candidates(mode=3, player=0, pro=False, course="Main", map_name="bhop_test"):
    query = sql % (map_name, course, mode, player, player, int(pro))
    return [result[0] for result in db.execute(query)]

assert candidates() == [stale, non_pro, active, tied], candidates()
assert candidates(pro=True) == [stale, active, tied]
assert candidates(player=7, pro=True) == [stale, active]
assert candidates(mode=4) == [auto128]
assert candidates(course="Bonus 1") == [bonus]
assert candidates(map_name="bhop_other") == [other_map]
print("BHop replay candidates preserve ordered fallback by mode, course, player and category")
