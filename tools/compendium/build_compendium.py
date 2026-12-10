"""Builds the Compendium: weapons, enemies and intel read from the player's own game files, shown as a local web
page (compendium\\index.html in the port folder; the launcher's Compendium button opens it).

Nothing from the game is shipped with the port: the extract_r*.py script next to this file reads the text tables,
pictures and stat sheets from gamefiles\\ on this PC (Setup runs it after the build, and again when the game files
or the language change). Needs Pillow and numpy (Setup installs them); every part fails soft.

    python tools\\compendium\\build_compendium.py [--port <port folder>] [--lang <code>] [--force]
"""
import argparse
import html
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
TITLES = {"r1": "Resistance: Fall of Man", "r2": "Resistance 2", "r3": "Resistance 3"}
MODES = {"player": "Player", "npc": "Enemy", "multiplayer": "Multiplayer", "coop": "Co-op", "coop_npc": "Co-op enemy",
         "ally_bot": "Ally", "enemy_bot": "Enemy", "competitive": "Multiplayer"}


def game_id():
    for g in ("r1", "r2", "r3"):
        if (HERE / ("extract_%s.py" % g)).exists():
            return g
    raise SystemExit("no extract_r*.py next to build_compendium.py")


def sources(port, g):
    """The game files the Compendium is read from (their sizes and times decide when to build it again)."""
    gf = port / "gamefiles" / "PS3_GAME" / "USRDIR"
    if g == "r1":
        return [gf / "game.psarc"]
    if g == "r2":
        return [gf / "packed" / "game" / "global_cached.psarc", port / "game" / "EBOOT.elf"]
    return [gf / "packed" / "game" / "global_cached.psarc", port / "game" / "EBOOT.elf"]


def fingerprint(paths, lang):
    parts = [lang, (HERE / "build_compendium.py").stat().st_size]
    for p in paths:
        st = p.stat()
        parts += [p.name, st.st_size, int(st.st_mtime)]
    return "|".join(str(x) for x in parts)


def extract(port, g, out, lang):
    cmd = [sys.executable, str(HERE / ("extract_%s.py" % g)), "--out", str(out), "--lang", lang]
    gf = port / "gamefiles" / "PS3_GAME" / "USRDIR"
    if g == "r1":
        cmd += ["--psarc", str(gf / "game.psarc")]
    elif g == "r2":
        cmd += ["--psarc", str(gf / "packed" / "game" / "global_cached.psarc"), "--eboot", str(port / "game" / "EBOOT.elf")]
    else:
        cmd += ["--usrdir", str(gf), "--eboot", str(port / "game" / "EBOOT.elf")]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", cwd=str(HERE))
    if r.returncode != 0:
        raise RuntimeError((r.stdout + r.stderr).strip()[-1500:])
    return r.stdout.strip()


# ---------------------------------------------------------------- page
def esc(s):
    s = re.sub(r"(?i)<br\s*/?>", "\n", s or "")
    s = re.sub(r"</?[a-z][a-z0-9]*>", "", s)
    return html.escape(s.strip()).replace("\n", "<br>")


def num(v):
    try:
        f = float(v)
    except (TypeError, ValueError):
        return html.escape(str(v))
    return ("%d" % f) if f == int(f) else ("%.2f" % f).rstrip("0").rstrip(".")


def stats_table(stats):
    if not stats:
        return ""
    cols = []
    for v in stats.values():
        if isinstance(v, dict):
            for k in v:
                if k not in cols:
                    cols.append(k)
    rows = []
    for name, v in stats.items():
        if not isinstance(v, dict) or not any(str(x).strip() for x in v.values()):
            continue
        label = re.sub(r"(?<=[a-z])(?=[A-Z])", " ", name.replace("Upgrades[0].", "Upgrade 1 ").replace("Upgrades[1].", "Upgrade 2 "))
        rows.append("<tr><th>%s</th>%s</tr>" % (html.escape(label), "".join("<td>%s</td>" % num(v.get(c, "")) for c in cols)))
    if not rows:
        return ""
    head = "<tr><th></th>%s</tr>" % "".join("<th>%s</th>" % html.escape(MODES.get(c, c)) for c in cols)
    return '<details class="stats"><summary>Stats</summary><table>%s%s</table></details>' % (head, "".join(rows))


def card(kind, title, body, img=None, meta="", extra=""):
    pic = '<img loading="lazy" src="%s" alt="">' % html.escape(img) if img else ""
    m = '<div class="meta">%s</div>' % html.escape(meta) if meta else ""
    return ('<article class="card %s">%s<div class="txt"><h3>%s</h3>%s<p>%s</p>%s</div></article>'
            % (kind, pic, html.escape(title or "?"), m, body, extra))


def img_of(e):
    i = e.get("image")
    return i.get("file") if isinstance(i, dict) and i.get("file") else None


def render(data, g):
    secs = []
    weapons = []
    for w in data.get("weapons") or []:
        extra = stats_table(w.get("stats"))
        ups = [u.get("text") if isinstance(u, dict) else u for u in (w.get("upgrade_texts") or [])]
        ups = [u for u in ups if u]
        if ups:
            extra = "<ul class=\"ups\">%s</ul>" % "".join("<li>%s</li>" % esc(u) for u in ups) + extra
        weapons.append(card("weapon", w.get("name"), esc(w.get("description")), img_of(w), w.get("chapter") or "", extra))
    if weapons:
        secs.append(("weapons", "Weapons", weapons))
    enemies = [card("enemy", e.get("name"), esc(e.get("description")), img_of(e), e.get("chapter") or "")
               for e in data.get("enemies") or [] if e.get("name")]
    if enemies:
        secs.append(("enemies", "Enemies", enemies))
    vehicles = [card("enemy", e.get("name"), esc(e.get("description")), img_of(e)) for e in data.get("vehicles") or []]
    if vehicles:
        secs.append(("vehicles", "Vehicles", vehicles))
    groups = {}
    for d in data.get("intel") or []:
        if not (d.get("text") or img_of(d)):
            continue
        if d.get("campaign"):
            grp = "Co-op" if d["campaign"].startswith("co") else "Campaign"
            if d.get("location"):
                grp += " - " + d["location"]
        else:
            grp = d.get("chapter") or "Intel"
            if d.get("location") and d.get("location") != grp:
                grp += " - " + d["location"]
        kind = {"audio": "Audio log", "malikov": "Malikov's journal"}.get((d.get("type") or "").lower(), "")
        meta = " / ".join(x for x in (kind, d.get("date") or "") if x)
        groups.setdefault(grp, []).append(card("intel", d.get("title"), esc(d.get("text")), img_of(d), meta))
    for grp, cards in groups.items():
        secs.append(("intel-%d" % len(secs), "Intel: " + grp, cards))
    nav = "".join('<a href="#%s">%s <span>%d</span></a>' % (k, html.escape(t), len(c)) for k, t, c in secs)
    body = "".join('<section id="%s"><h2>%s</h2><div class="grid">%s</div></section>' % (k, html.escape(t), "".join(c))
                   for k, t, c in secs)
    title = TITLES[g] + " - Compendium"
    return PAGE % {"title": html.escape(title), "nav": nav, "body": body,
                   "note": "Read from your own copy of the game on %s. Nothing here was downloaded." % time.strftime("%Y-%m-%d")}


PAGE = """<!doctype html><html lang="en"><head><meta charset="utf-8"><title>%(title)s</title>
<meta name="viewport" content="width=device-width,initial-scale=1"><style>
body{margin:0;background:#111315;color:#d9d6cf;font:15px/1.5 Segoe UI,Arial,sans-serif;display:flex}
nav{position:sticky;top:0;height:100vh;overflow:auto;width:250px;flex:none;background:#1a1d20;padding:14px;box-sizing:border-box}
nav h1{font-size:17px;margin:0 0 10px;color:#e8c37a}nav a{display:flex;justify-content:space-between;color:#c9c4b8;
text-decoration:none;padding:4px 6px;border-radius:4px;font-size:14px}nav a:hover{background:#2a2e33}nav a span{color:#7d7a72}
input{width:100%%;box-sizing:border-box;margin:0 0 10px;padding:6px 8px;background:#0d0f10;color:#ddd;border:1px solid #3a3f45;border-radius:4px}
main{flex:1;padding:18px 26px;max-width:1300px}h2{color:#e8c37a;border-bottom:1px solid #33373c;padding-bottom:4px}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(360px,1fr));gap:14px}
.card{background:#1b1e21;border:1px solid #2c3035;border-radius:6px;overflow:hidden;display:flex;flex-direction:column}
.card img{width:100%%;max-height:300px;object-fit:contain;background:#000}.txt{padding:10px 14px}
.card h3{margin:0 0 4px;font-size:17px;color:#f0ece2}.meta{color:#9b968b;font-size:13px;margin-bottom:6px}
.card p{margin:0;white-space:normal}.intel p{font-family:Georgia,serif;font-size:14px}
table{border-collapse:collapse;font-size:13px;margin-top:6px}td,th{padding:2px 8px;text-align:right;border-bottom:1px solid #2a2e33}
th:first-child{text-align:left;color:#b5b0a5;font-weight:normal}summary{cursor:pointer;color:#e8c37a;margin-top:8px}
.ups{padding-left:18px;color:#c8c2b4}.note{color:#77736b;font-size:12px;margin-top:30px}.hide{display:none}
</style></head><body><nav><h1>%(title)s</h1><input id="q" placeholder="Search..." autofocus>%(nav)s</nav>
<main>%(body)s<p class="note">%(note)s</p></main><script>
document.getElementById('q').addEventListener('input',function(){var q=this.value.toLowerCase();
document.querySelectorAll('.card').forEach(function(c){c.classList.toggle('hide',q&&c.textContent.toLowerCase().indexOf(q)<0)});
document.querySelectorAll('section').forEach(function(s){s.classList.toggle('hide',!s.querySelector('.card:not(.hide)'))});});
</script></body></html>"""


def main(argv=None):
    ap = argparse.ArgumentParser(description="Build the Compendium page from your own game files.")
    ap.add_argument("--port", default=str(HERE.parents[1]))
    ap.add_argument("--lang", default="")
    ap.add_argument("--force", action="store_true")
    a = ap.parse_args(argv)
    port = Path(a.port).resolve()
    g = game_id()
    lang = a.lang or ("e" if g == "r1" else "us")
    out = port / "compendium"
    src = sources(port, g)
    missing = [str(p) for p in src if not p.exists()]
    if missing:
        print("Compendium: game files not found (%s); skipped." % ", ".join(missing))
        return 2
    fp = fingerprint(src, lang)
    stamp = out / ".source"
    if not a.force and stamp.exists() and (out / "index.html").exists() and stamp.read_text(encoding="utf-8") == fp:
        print("Compendium: up to date.")
        return 0
    t0 = time.time()
    out.mkdir(parents=True, exist_ok=True)
    print(extract(port, g, out, lang))
    data = json.loads((out / "compendium.json").read_text(encoding="utf-8"))
    tmp = out / "index.html.tmp"
    tmp.write_text(render(data, g), encoding="utf-8")
    os.replace(tmp, out / "index.html")
    stamp.write_text(fp, encoding="utf-8")
    print("Compendium: %s (%.0f s)" % (out / "index.html", time.time() - t0))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as e:  # never stops Setup: the Compendium is an extra
        print("Compendium: could not be built: %s" % e)
        sys.exit(1)
