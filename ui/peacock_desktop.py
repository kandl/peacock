#!/usr/bin/env python3
"""Generate the desktop editor's layout and art from the MPC skin's page model (docs/VST3.md).

    .venv/bin/python -I ui/peacock_desktop.py                  # every plugin of ui/peacock_skin.py
    .venv/bin/python -I ui/peacock_desktop.py Halo Plume       # some
    .venv/bin/python -I ui/peacock_desktop.py --scale 1        # art at the MPC's pixel size
    .venv/bin/python -I ui/peacock_desktop.py --force          # redraw even what is up to date

Inputs: the page model and plan() of ui/peacock_skin.py, plugins/<Name>/build/params.json.
Outputs: build-desktop-ui/<Name>/layout.json and the PNG strips it names, replaced whole, and
build-desktop-ui/Fonts, the fonts the editor draws text with. Plugins are drawn in parallel, one
process each; a plugin whose inputs (digest in build-desktop-ui/.<Name>.inputs) have not changed
is left as it is. At 2x a plugin takes one to two minutes.
The editor (desktop/editor) places everything in the MPC's coordinates (1280 x 628 for the page
area) and scales the window; images carry the scale they were drawn at.

Fonts: VSTGUI on macOS finds a font by family name alone, so of Titillium Web it would only ever
reach the Regular face. Every face is written as a family of its own, "Peacock <family> <style>",
which the editor names directly (a style's "font").

layout.json:
  name, tagline, spec, key, ramp        the plugin's identity and colours (aarrggbb)
  page [w, h]                           the page area
  slot {size, focus, knob, name, value, radioName, radioY, radioH}   rects inside a slot
  styles {name, value, note, dormantName, dormantNote}               text styles:
                                        {font, height, em, ascent, colour, just, case}
  images {file: {frames, w, h, scale}}  w, h: one frame, in page units
  pages [{name, fn, sub, bg, headers, viz, readouts, slots}]
     headers  [{image, rect}]
     viz      [{image, frames, rect, param|null, when|null}]    when: [param, choice, choices]
     readouts [{param, rect, style, when|null}]
     slots    [{param, kind, bipolar, rect, note, dormant, when|null, images}]
     files    {list, panel} | null  the desktop's file browser, on a page with the MPC's (files_area)
     markers  {rect, x0, x1, params, loop} | null   region marks to drag along a waveform (markers)
  dice {press, mode}                    parameter indices of the Dice button and Dice Mode
  chrome {top, bottom, name, value}     the MPC's colours for the editor's own bars
  fonts {title, ui, uiRegular, uiLight} the editor's own text: plugin name, header, tabs
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import shutil
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path[:0] = [str(HERE)]
sys.dont_write_bytecode = True

import peacock_skin as S  # noqa: E402
from peacock_art import (CAPTION, COL_W, DORMANT_NAME_TS, DORMANT_NOTE_TS, KNOB, KNOB_FRAMES, NAME, NAME_TS,  # noqa: E402
                         NAVY_BOT, NAVY_TOP, SLOT_H, TAB_H, TAB_W, TOGGLE, VALUE, VALUE_TS)

OUT = ROOT / "build-desktop-ui"
FONT_DIR = HERE / "fonts"
# (family, style) -> file under ui/fonts: every face the editor draws text with
FONTS = {("Titillium Web", s): f"titilliumweb/TitilliumWeb-{s}.ttf" for s in ("Light", "Regular", "SemiBold", "Bold")}
FONTS[("Michroma", "Regular")] = "michroma/Michroma-Regular.ttf"


def font_name(family: str, face: str) -> str:
    if (family, face) not in FONTS:
        raise SystemExit(f"peacock_desktop: no desktop font for {family} {face}: add it to FONTS")
    return f"Peacock {family} {face}"


def write_fonts() -> None:
    """build-desktop-ui/Fonts: each face renamed into a family of its own (see the docstring)."""
    from fontTools.ttLib import TTFont
    out = OUT / "Fonts"
    out.mkdir(parents=True, exist_ok=True)
    for (family, face), rel in FONTS.items():
        src = FONT_DIR / rel
        name = font_name(family, face)
        dst = out / (name.replace(" ", "") + ".ttf")
        if dst.exists() and dst.stat().st_mtime >= src.stat().st_mtime:
            continue
        f = TTFont(src)
        table = f["name"]
        ps = name.replace(" ", "")
        for nid in (1, 2, 4, 6, 16, 17, 21, 22):
            table.removeNames(nameID=nid)
        for nid, text in ((1, name), (2, "Regular"), (4, name), (6, ps)):
            table.setName(text, nid, 3, 1, 0x409)
            table.setName(text, nid, 1, 0, 0)
        f.save(dst)


def style(ts) -> dict:
    """An MPC Label style for the editor. The MPC's height is JUCE's ascent + descent, so the editor
    gets the em size and the ascent that height means for this face, as the art code draws them."""
    fnt, ascent = ts.font()
    return {"font": font_name(ts.family, ts.style), "height": ts.height, "em": round(float(fnt.size), 3),
            "ascent": round(float(ascent), 3), "colour": ts.colour, "just": ts.justification, "case": ts.case}


def when(params, w):
    if not w:
        return None
    p = params[w[0]]
    return [p.index, p.choices.index(w[1]), len(p.choices)]


def slot_entry(s, params) -> dict:
    c, p = s.ctl, s.p
    e = {"param": p.index, "kind": c.kind, "bipolar": c.bipolar, "rect": list(s.rect), "note": c.note,
         "dormant": c.dormant, "when": when(params, c.when), "images": {}}
    if c.kind in ("knob", "menu"):
        e["images"]["strip"] = "knob_bi.png" if c.bipolar else "knob_uni.png"
    elif c.kind in ("toggle", "press"):
        e["images"]["on"] = f"tgl_{S.slug(p.name)}_on.png"
        e["images"]["off"] = f"tgl_{S.slug(p.name)}_off.png"
    elif c.kind == "radio":
        w, xs = S.radio_geometry(len(p.choices))
        e["images"]["segments"] = [{"x": x, "w": w, "on": S.radio_file(p, i, "on"), "off": S.radio_file(p, i, "off")}
                                   for i, x in enumerate(xs)]
    if c.dormant:
        e["images"]["dormant"] = "seat_dormant.png"
    return e


BROWSER_CONTROLS = ("Browse", "Open", "Back")


def union(rects) -> list:
    x0, y0 = min(r[0] for r in rects), min(r[1] for r in rects)
    x1, y1 = max(r[0] + r[2] for r in rects), max(r[1] + r[3] for r in rects)
    return [x0, y0, x1 - x0, y1 - y0]


def files_area(pp):
    """A page with the MPC's file browser (scene "browser", Plume's SAMPLE): where the desktop's file
    browser goes instead (desktop/editor/files.h), and the page's readouts and viz without the MPC
    browser's rows, folder line and scroll thumb, which it covers."""
    if pp.page.scene != "browser":
        return None, pp.readouts, pp.viz
    rows = [r for r in pp.readouts if r.bind.startswith("Row ") or r.bind == "Folder"]
    thumbs = [v for v in pp.viz if v.bind == "Browse"]
    controls = [s for s in pp.slots if s.ctl.param in BROWSER_CONTROLS]
    if not rows or len(controls) != len(BROWSER_CONTROLS):
        raise SystemExit(f"peacock_desktop: {pp.page.name}: a browser scene needs the rows and {BROWSER_CONTROLS}")
    lx, ly, lw, lh = union([r.rect for r in rows] + [v.rect for v in thumbs])
    area = {"list": [lx - 10, ly + 8, lw + 20, lh + 2], "panel": union([s.rect for s in controls])}
    return (area, [r for r in pp.readouts if r not in rows], [v for v in pp.viz if v not in thumbs])


def markers(viz, params):
    """The region markers a mouse can drag: the strips that show a parameter as a mark under a
    waveform (mark_*.png, peacock_art.region_marks), over the waveform's columns (wave_bar_*.png).
    x0 and x1 are where a mark sits at 0 and at 1 (region_mark: 6 units in from each end)."""
    marks = [v for v in viz if v.file.startswith("mark_") and v.bind]
    if not marks:
        return None
    bars = [v for v in viz if v.file.startswith("wave_bar_")]
    x, _, w, _ = marks[0].rect
    return {"rect": union([v.rect for v in bars + marks]), "x0": x + 6, "x1": x + w - 6,
            "params": [params[v.bind].index for v in marks], "loop": [v.file == "mark_loop.png" for v in marks]}


def inputs(name: str, scale: float, viz_scale: float) -> str:
    """A digest of everything a plugin's desktop UI is drawn from: the art code, its fonts, the
    plugin's parameters and name, the scales and Pillow (whose FreeType draws the baked text)."""
    import PIL
    h = hashlib.sha256(f"{scale} {viz_scale} {PIL.__version__}".encode())
    files = sorted(HERE.glob("*.py")) + sorted(FONT_DIR.rglob("*.ttf"))
    for f in files + [ROOT / "plugins" / name / "build" / "params.json", ROOT / "plugins" / name / "plugin.json"]:
        h.update(str(f.relative_to(ROOT)).encode())
        h.update(f.read_bytes())
    return h.hexdigest()


def build(name: str, scale: float, viz_scale: float, force: bool = False) -> tuple[Path, bool]:
    """build-desktop-ui/<name>, unless it was already drawn from the same inputs. True if drawn."""
    out = OUT / name
    stamp = OUT / f".{name}.inputs"   # beside the folder: CMake bundles everything inside it
    key = inputs(name, scale, viz_scale)
    if not force and (out / "layout.json").exists() and stamp.exists() and stamp.read_text() == key:
        return out, False

    plugin = S.PLUGINS[name]
    params = S.Params(ROOT / "plugins" / name / "build" / "params.json")
    S.check_spec(plugin, params)
    pl = S.plan(plugin, params)

    staged = OUT / f".{name}.staging"
    if staged.exists():
        shutil.rmtree(staged)
    staged.mkdir(parents=True)

    viz_files = {v.file for pp in pl.pages for v in pp.viz if v.frames > 1}
    images = {}
    for a in pl.assets.values():
        s = viz_scale if a.file in viz_files else scale
        img = S.render_strip(a, s)
        w, h = a.size
        pw, ph = (math.floor(v * s + 0.5) for v in a.size)   # peacock_raster.device_px
        if img.size != (pw, ph * a.frames):
            raise SystemExit(f"peacock_desktop: {name}: {a.file} is {img.size}, expected {a.frames} frames of "
                             f"{pw} x {ph}")
        img.save(staged / a.file, optimize=True)
        images[a.file] = {"frames": a.frames, "w": w, "h": h, "scale": s}

    pages = []
    for pp in pl.pages:
        files, readouts, viz = files_area(pp)
        pages.append({
            "name": pp.page.name, "fn": pp.fn, "sub": pp.sub, "bg": pp.bg,
            "headers": [{"image": f, "rect": list(r)} for f, _, r in pp.headers],
            "viz": [{"image": v.file, "frames": v.frames, "rect": list(v.rect),
                     "param": params[v.bind].index if v.bind else None, "when": when(params, v.when)} for v in viz],
            "readouts": [{"param": params[r.bind].index, "rect": list(r.rect), "style": style(r.style),
                          "when": when(params, r.when)} for r in readouts],
            "slots": [slot_entry(s, params) for s in pp.slots],
            "files": files,
            "markers": markers(viz, params),
        })
    # the name the header shows is the manifest's, which may differ from the folder
    title = json.loads((ROOT / "plugins" / name / "plugin.json").read_text(encoding="utf-8"))["name"]
    layout = {
        "name": title, "tagline": plugin.tagline, "spec": plugin.spec, "key": plugin.key,
        "ramp": list(plugin.ramp), "page": [TAB_W, TAB_H],
        "slot": {"size": [COL_W, SLOT_H], "focus": list(S.SLOT_FOCUS), "knob": list(S.SLOT_KNOB),
                 "name": list(S.SLOT_NAME), "value": list(S.SLOT_VALUE), "radioName": list(S.SLOT_RADIO_NAME),
                 "radioY": S.RADIO_Y, "radioH": S.RADIO_H, "toggle": TOGGLE, "knobFrames": KNOB_FRAMES,
                 "knobSize": KNOB},
        "styles": {"name": style(NAME_TS), "value": style(VALUE_TS), "note": style(S.NOTE_TS),
                   "dormantName": style(DORMANT_NAME_TS), "dormantNote": style(DORMANT_NOTE_TS)},
        "caption": CAPTION,
        "images": images,
        "pages": pages,
        "dice": {"press": params["Dice"].index, "mode": params["Dice Mode"].index},
        "chrome": {"top": NAVY_TOP, "bottom": NAVY_BOT, "name": NAME, "value": VALUE},
        "fonts": {"title": font_name("Michroma", "Regular"), "ui": font_name("Titillium Web", "SemiBold"),
                  "uiRegular": font_name("Titillium Web", "Regular"), "uiLight": font_name("Titillium Web", "Light")},
    }
    (staged / "layout.json").write_text(json.dumps(layout, indent=1) + "\n", encoding="utf-8")
    if out.exists():
        shutil.rmtree(out)
    staged.rename(out)
    stamp.write_text(key)
    return out, True


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("plugins", nargs="*", default=list(S.PLUGINS))
    ap.add_argument("--scale", type=float, default=2.0, help="art scale for static images (default 2, Retina)")
    ap.add_argument("--viz-scale", type=float, default=None, help="art scale for animated strips (default: --scale)")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4, help="plugins drawn at once")
    ap.add_argument("--force", action="store_true", help="draw even the plugins whose inputs have not changed")
    a = ap.parse_args()
    unknown = sorted(set(a.plugins) - set(S.PLUGINS))
    if unknown:
        raise SystemExit(f"peacock_desktop: unknown plugin {', '.join(unknown)}")
    viz_scale = a.viz_scale if a.viz_scale is not None else a.scale
    write_fonts()
    with ProcessPoolExecutor(max_workers=max(1, min(a.jobs, len(a.plugins)))) as pool:
        jobs = {name: pool.submit(build, name, a.scale, viz_scale, a.force) for name in a.plugins}
        for name, job in jobs.items():
            out, drawn = job.result()
            if not drawn:
                print(f"{name}: {out.relative_to(ROOT)} up to date")
                continue
            mb = sum(f.stat().st_size for f in out.iterdir()) / 1e6
            print(f"{name}: {out.relative_to(ROOT)} ({mb:.1f} MB, art at {a.scale:g}x)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
