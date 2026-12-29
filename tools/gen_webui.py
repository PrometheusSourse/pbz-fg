#!/usr/bin/env python3
"""gen_webui.py - the settings page the loader serves (loader/web.c), made at build time.

  gen_webui.py <switches.def> <index.html> <out.c> [--debug] [--html <out.html>]

web/index.html with this build's settings table put into it (between /*NG_SCHEMA*/ and /*NG_SCHEMA_END*/), gzip, as
the C array ng_webui_gz with its length ng_webui_gz_len. The table, from switches/switches.def:

  sections  groups selected by the PBZ profile, in display order
  rows      for a setting with an NG_MENU line: its label, its short text, start (1 = takes effect at the game's
            next start), and options [[value, name], ...] when the line names its values
  switches  PBZ settings in display order: name, cls, def, min, max, text

The release build's page has no DEBUG setting (the loader takes none either); --debug keeps them. The page's logo is
not in it: the page draws NG's start-screen mark from the picture the core carries (GET /logo.bin).
--html also writes the page as a browser gets it after gzip, for a look at it.
"""
import gzip
import json
import re
import sys
from pathlib import Path

SWITCH = re.compile(r'^NG_SWITCH\(\s*(\w+)\s*,\s*(USER|TUNE|DEBUG)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*[01]\s*,\s*"([^"\\]*)"\s*\)\s*$')
SECTION = re.compile(r'^NG_SECTION\(\s*(\w+)\s*,\s*"([^"\\]*)"\s*\)\s*$')
MENU = re.compile(r'^NG_MENU\(\s*(\w+)\s*,\s*"([^"\\]*)"\s*,\s*"([^"\\]*)"\s*,\s*"([^"\\]*)"\s*,\s*(LIVE|START)\s*\)\s*$')
MARK = re.compile(r"/\*NG_SCHEMA\*/.*?/\*NG_SCHEMA_END\*/", re.S)


def options_of(name, values, lo, hi):
    """[[value, name], ...] of an NG_MENU line's values ("a|b|c" from the setting's least value on, or "v:a|w:b"),
    None for a line without any and for a plain Off|On"""
    names = values.split("|") if values else []
    if not names:
        return None
    if all(re.match(r"-?\d+:", v) for v in names):
        out = [[int(v.split(":", 1)[0]), v.split(":", 1)[1]] for v in names]
    elif len(names) == hi - lo + 1:
        out = [[lo + i, v] for i, v in enumerate(names)]
    else:
        sys.exit(f"NG_MENU {name}: {len(names)} names for {lo}..{hi}")
    for v, _ in out:
        if v < lo or v > hi:
            sys.exit(f"NG_MENU {name}: value {v} outside {lo}..{hi}")
    if [v.lower() for _, v in out] == ["off", "on"] and (lo, hi) == (0, 1):
        return None
    return out


def table(path, debug):
    switches, by, sections, rows = [], {}, [], {}
    for number, line in enumerate(open(path, encoding="utf-8"), 1):
        line = line.rstrip("\n")
        if line.startswith("NG_SWITCH("):
            m = SWITCH.match(line)
            if not m:
                sys.exit(f"{path}:{number}: cannot read this NG_SWITCH line")
            name, cls, d, lo, hi, text = m.groups()
            s = dict(name=name, cls=cls, **{"def": int(d)}, min=int(lo), max=int(hi), text=text)
            by[name] = s
            if debug or cls != "DEBUG":
                switches.append(s)
        elif line.startswith("NG_SECTION("):
            m = SECTION.match(line)
            if not m:
                sys.exit(f"{path}:{number}: cannot read this NG_SECTION line")
            sections.append(dict(id=m.group(1), title=m.group(2), rows=[]))
        elif line.startswith("NG_MENU("):
            m = MENU.match(line)
            if not m or m.group(1) not in by or not sections:
                sys.exit(f"{path}:{number}: cannot read this NG_MENU line (a setting above it, a section above it)")
            name, label, text, values, when = m.groups()
            s = by[name]
            if not debug and s["cls"] == "DEBUG":
                continue
            row = dict(label=label, text=text, start=1 if when == "START" else 0)
            options = options_of(name, values, s["min"], s["max"])
            if options:
                row["options"] = options
            rows[name] = row
            sections[-1]["rows"].append(name)
    titles = {"fg": "Frame Generation", "picture": "Picture", "overlay": "Overlay", "system": "System"}
    pbz_en = {
        "enabled": dict(label="Frame generation"),
        "mode": dict(label="Frame-rate mode", start=1, options=[[0, "30 → 60"], [1, "40 → 120"], [2, "60 → 120"], [3, "Unlocked"]]),
        "generator": dict(label="Generator", options=[[0, "MOTION"], [1, "FSR3"]]),
        "hdr": dict(label="HDR output", options=[[0, "Auto"], [1, "Force 10-bit"], [2, "Force 8-bit"]]),
        "sharpen": dict(label="Sharpening"),
        "color": dict(label="Color profile", options=[[0, "Off"], [1, "Soft"], [2, "Vivid"], [3, "Cinema"]]),
        "fps_counter": dict(label="FPS counter", options=[[0, "Off"], [1, "FPS"], [2, "Detailed"], [3, "Graph"]]),
        "auto_launch": dict(label="Auto-launch", start=1),
        "web_qr": dict(label="Phone settings QR"),
        "web": dict(label="Settings web UI"),
        "report": dict(label="Save report.zip"),
        "anti_lag": dict(label="Anti-Lag"),
        "queue": dict(label="Flip queue"),
        "scenes": dict(label="Scene changes", options=[[0, "REAL"], [1, "BLEND"], [2, "MIXED"]]),
        "ui_masks": dict(label="UI masks", options=[[0, "Off"], [1, "On"], [2, "On (highlight UI)"]]),
        "counter_box": dict(label="Counter backdrop"),
        "pace_grid": dict(label="Frame pacing", start=0, options=[[0, "Queue only"], [1, "Cushioned"], [2, "Low latency"]]),
        "force_120hz": dict(label="120 Hz detection", start=1, options=[[0, "System only"], [1, "Display measure"], [2, "Force 120 Hz"]]),
    }
    groups = {key: [] for key in [*titles, "advanced"]}
    selected, labels = {}, {}
    profile = Path(path).with_name("pbz.def")
    for line in profile.read_text(encoding="utf-8").splitlines():
        if not line.startswith("PBZ_ROW"):
            continue
        m = re.fullmatch(r'PBZ_ROW\((\w+), (\w+), "([^"]+)"\)', line)
        if not m:
            sys.exit(f"{profile}: invalid row {line}")
        group, name, help_text = m.groups()
        if group not in groups or name in selected or name not in by or by[name] not in switches:
            sys.exit(f"{profile}: unknown or duplicate row {name}")
        groups[group].append(name)
        selected[name] = dict(by[name], text=help_text)
        base = dict(rows[name]) if name in rows else dict(label=name, start=0)
        if name in pbz_en:
            base.update(pbz_en[name])
        base["text"] = help_text
        labels[name] = base
    if not selected:
        sys.exit(f"{profile}: empty profile")
    return dict(sections=[dict(id=k, title=v, rows=groups[k]) for k, v in titles.items()],
                advanced=groups["advanced"], rows=labels, switches=list(selected.values()))


def main():
    args = sys.argv[1:]
    debug = "--debug" in args
    html_out = args[args.index("--html") + 1] if "--html" in args else None
    plain = [a for i, a in enumerate(args) if not a.startswith("--") and (i == 0 or args[i - 1] != "--html")]
    if len(plain) != 3:
        sys.exit(__doc__)
    def_path, html_path, out = plain
    t = table(def_path, debug)
    page = open(html_path, encoding="utf-8").read()
    if len(MARK.findall(page)) != 1:
        sys.exit(f"{html_path}: the place for the settings table (/*NG_SCHEMA*/ ... /*NG_SCHEMA_END*/) must be there once")
    # inside a <script>: no "</" (it could end the script), and plain ASCII
    data = json.dumps(t, ensure_ascii=True, separators=(",", ":")).replace("</", "<\\/")
    page = MARK.sub(lambda _: data, page)
    if not debug:
        # the release page is inside the loader as gzip, where `make check-release` (a grep of the ELF for debug text)
        # cannot see it: the same proof here, before the gzip. No DEBUG setting is a name in the settings table (a
        # name there is a whole JSON string), and the page holds none of the texts check-release looks for
        for line in open(def_path, encoding="utf-8"):
            m = SWITCH.match(line.rstrip("\n"))
            if m and m.group(2) == "DEBUG" and f'"{m.group(1)}"' in data:
                sys.exit(f"{out}: the release page's table names the debug setting {m.group(1)} (a DEBUG line of {def_path})")
        found = re.search(r"NGDBG|log_level|debug_view", page)
        if found:
            sys.exit(f"{out}: the release page holds debug text ({found.group(0)})")
    raw = page.encode("utf-8")
    packed = gzip.compress(raw, 9, mtime=0)  # no time in it: the same input gives the same build
    if html_out:
        open(html_out, "wb").write(raw)
    with open(out, "w") as f:
        f.write(f"/* made by tools/gen_webui.py from {html_path} and {def_path} - do not edit */\n")
        f.write("const unsigned char ng_webui_gz[] = {\n")
        for i in range(0, len(packed), 16):
            f.write("    " + ", ".join(f"0x{b:02x}" for b in packed[i:i + 16]) + ",\n")
        f.write(f"}};\nconst unsigned ng_webui_gz_len = {len(packed)};\n")
    print(f"{out}: {len(t['switches'])} settings, {len(t['rows'])} rows in {len(t['sections'])} sections, "
          f"page {len(raw)} bytes, gzip {len(packed)}")


if __name__ == "__main__":
    main()
