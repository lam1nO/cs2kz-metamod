# BHop local records

- In BHOP100 and BHOP128, compare previous PB and WR with the exact time stored in SQLite before converting the result to float. Keep every valid finish. An equal PB has no improvement delta. Matching someone else's WR can improve the player's own PB but never sets a new WR.
- Use the same UUIDv7 tie-break for PB, WR and the course top so equal times use the replay with the earlier UUID timestamp. For finishes in the same millisecond, select the smallest UUIDv7 consistently across all three paths. Check both NUB and PRO, both rates and a real improvement smaller than the timer's display precision with `tests/bhop_records_test.py`.
