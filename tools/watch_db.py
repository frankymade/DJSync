"""Copy a rekordbox database (with its WAL) every time it changes. Read-only on the source.

usage: python tools/watch_db.py <master.db> <output folder> <path to djsync-cli.exe> [minutes]
"""
import os
import shutil
import subprocess
import sys
import time

src, out, cli = map(os.path.abspath, sys.argv[1:4])
stop = time.time() + 60 * float(sys.argv[4] if len(sys.argv) > 4 else 180)
os.makedirs(out, exist_ok=True)


def state():
    s = []
    for e in ("", "-wal"):
        try:
            st = os.stat(src + e)
            s.append((st.st_size, st.st_mtime_ns))
        except FileNotFoundError:
            s.append(None)
    return s


last, n = None, len(os.listdir(out))
while time.time() < stop:
    now = state()
    if now != last:
        time.sleep(0.7)  # let a burst of writes finish
        if state() != now:
            continue
        d = os.path.join(out, f"{n:03d}")
        os.makedirs(d)
        try:
            for e in ("", "-wal"):
                if os.path.exists(src + e):
                    shutil.copy2(src + e, os.path.join(d, "master.db" + e))
            r = subprocess.run([cli, "rb-query", os.path.join(d, "master.db"), "PRAGMA quick_check"], capture_output=True, text=True)
            good = r.returncode == 0 and r.stdout.startswith("ok") and state() == now
        except OSError as x:
            good, r = False, x
        print(time.strftime("%H:%M:%S"), f"{n:03d}", "ok" if good else f"retry: {r}", flush=True)
        n += 1
        if good:
            last = now
    time.sleep(1)
