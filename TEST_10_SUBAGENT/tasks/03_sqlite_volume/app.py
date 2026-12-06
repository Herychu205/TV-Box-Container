"""task 03 - write rows into SQLite on a bind-mounted volume, like a small edge DB service."""
import sqlite3, sys, time

db = sys.argv[1] if len(sys.argv) > 1 else "/data/edge.db"
con = sqlite3.connect(db, timeout=10)
con.execute("CREATE TABLE IF NOT EXISTS readings(id INTEGER PRIMARY KEY, ts TEXT, value INTEGER)")
for i in range(5):
    con.execute("INSERT INTO readings(ts, value) VALUES (datetime('now'), ?)", (i * 7,))
    con.commit()
    time.sleep(0.2)
n = con.execute("SELECT count(*) FROM readings").fetchone()[0]
print("rows=%d" % n)
con.close()
