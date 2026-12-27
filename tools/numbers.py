# Writes down how often each file of each release has been downloaded: python tools/numbers.py numbers.jsonl
# GitHub only knows the totals, so numbers.yml runs this once a day. numbers.html makes days out of them.
import datetime, json, os, sys, urllib.request

FILES = {"DJSync.exe": "exe", "DJSync.exe.sha256": "sum", "count-first.txt": "first", "count-day.txt": "day", "count-month.txt": "month"}


def releases():
    page = 1
    while True:
        q = urllib.request.Request(f"https://api.github.com/repos/frankymade/DJSync/releases?per_page=100&page={page}", headers={"User-Agent": "DJSync", "Accept": "application/vnd.github+json"})
        if os.environ.get("GH_TOKEN"):
            q.add_header("Authorization", "Bearer " + os.environ["GH_TOKEN"])
        with urllib.request.urlopen(q, timeout=30) as answer:
            some = json.load(answer)
        yield from some
        if len(some) < 100:
            return
        page += 1


now = {r["tag_name"]: {FILES[a["name"]]: a["download_count"] for a in r["assets"] if a["name"] in FILES} for r in releases() if not r["draft"]}
if not now:
    sys.exit("GitHub named no releases.")
line = {"at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"), "releases": now}
with open(sys.argv[1], "a", encoding="utf-8", newline="\n") as f:
    f.write(json.dumps(line, separators=(",", ":")) + "\n")
