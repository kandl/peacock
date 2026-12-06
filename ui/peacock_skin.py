#!/usr/bin/env python3
"""Generate the Peacock MPC skins: TUI.json, Q-Links.json and PNGs for the Peacock plugins.

    .venv/bin/python -I ui/peacock_skin.py                        # all of them
    .venv/bin/python -I ui/peacock_skin.py Plume Halo             # some
    .venv/bin/python -I ui/peacock_skin.py --validate             # also run the SDK validator on a copy
    .venv/bin/python -I ui/peacock_skin.py Iris --params Iris=stand-in.json --out /tmp/skins
                                    # stand-in params: skins and previews go to --out, never a plugin

Look: direction A, Iridescent glass (ui/explore/NOTES.md), plus B's Q-Link slot numerals and
knob tick ring. Contract: docs/DESIGN.md "Skin contract".

Inputs: plugins/<Name>/build/params.json (controls are resolved by parameter name; a missing
name fails), plugins/Plume/Content/Sources/*.wav (Plume's waveform strip).
Outputs: plugins/<Name>/skins/ (build.py copies it verbatim into "Plugin Skins/"), replaced
atomically, and ui/previews/<Name>-<PAGE>.png painted from the files just written the way the
MPC paints them (ui/previews/alt/ shows the other mode of every toggle).

Drawing one image at another scale (the desktop editor's Retina art):

    pl = plan(PLUGINS[name], Params(params_path))
    img = render_strip(pl.assets[file], scale)     # -> PIL RGBA image

render_strip(asset: Asset, scale: float = 1.0) -> PIL.Image.Image draws the asset at `scale`
device pixels per MPC pixel and returns its film strip, frames stacked top to bottom like the
MPC strips: device_px(w) wide and asset.frames * device_px(h) tall, where device_px rounds
n * scale half up (peacock_raster). At scale 1 it is byte for byte the PNG written here.

Every widget shape comes from the SDK's own tools/gen_ui.py builders. Checks that fail the run:
strip geometry (frames divide the strip, frame size equals the bounds, strips at most 11430 px
tall), decoded memory at most 40 MiB per plugin, every touch control left of x 1025, display
parameters (the non-automatable ones the plugin writes: Viz meters, Plume's browser rows and
waveform) never on a touch control, Q-Link rectangles that enclose their controls, every
other parameter on screen, label text that fits its box, fixed text bound to a live handle,
at most 6 function keys (pages with sub=True share the previous key) with 8 sub-tabs each and
32 tabs in all, each tab's Q-Links entry turning exactly its controls.
"""
from __future__ import annotations

import argparse
import importlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import wave
from dataclasses import dataclass, field
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
SDK_TOOLS = ROOT / "vendor" / "mpc-plugin-builder-sdk" / "tools"
sys.path[:0] = [str(HERE), str(SDK_TOOLS)]
sys.dont_write_bytecode = True   # leave no __pycache__ in ui/ or the vendored SDK

import numpy as np  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

import gen_ui as G  # noqa: E402
import peacock_art  # noqa: E402
from peacock_art import (CAPTION, COL_W, DORMANT_NAME_TS, DORMANT_NOTE_TS, HEAD_H, HEADER, KNOB, KNOB_FRAMES,  # noqa: E402
                         NAME_TS, NAVY_BOT, NAVY_TOP, SLOT_H, TAB_H, TAB_W, TOGGLE, VALUE_TS, Art)
from peacock_raster import TextStyle, device_px, draw_label, font, scaled, text_width  # noqa: E402

for _art in sorted(HERE.glob("art_*.py")):   # later plugins' scenes, icons and radio curves
    importlib.import_module(_art.stem)

PREVIEWS = HERE / "previews"
STAGING = HERE / ".staging"
SCREEN_W, SCREEN_H, TAB_Y = 1280, 800, 110
MARGIN, TOP, GAP = 16, 10, 12
SIDEBAR_X = 1025               # the Q-Link sidebar can cover anything right of this
MAX_STRIP_H = 11430            # tallest strip the SDK kit ships (90 x 127)
MEMORY_BUDGET_MB = 40.0
QPAD = 4
QBADGE = 40                    # the host's Q badge in the active Q-Link rectangle's top-left corner (MPC OS 3.10.1)
HEADER_X = QBADGE - QPAD + 2   # header image x in its column: its text starts right of the badge
LONE_QPAD = 16                 # a lone slot has no header row; the wider rectangle keeps the badge off its knob

# --------------------------------------------------------------------------- what goes on screen


@dataclass(frozen=True)
class Ctl:
    param: str
    kind: str = "knob"          # knob | menu (choice knob, double-tap opens a list) | toggle | radio
                                # | press (a bool the plugin sets back to Off: a tap always sets On)
    bipolar: bool = False
    icons: tuple = ()           # toggle, press: (icon,); radio: one icon per choice
    when: tuple = ()            # (bool parameter, choice label) while which this control is shown
    dormant: str = ""           # note shown in its place otherwise
    note: str = ""              # fixed text in place of the value (a value too long for the slot)
    enter: str = ""             # bool parameter the data-wheel push flips while this control has focus


def K(p, bipolar=False, **kw):
    return Ctl(p, "knob", bipolar, **kw)


def M(p, **kw):
    return Ctl(p, "menu", **kw)


def T(p, icon):
    return Ctl(p, "toggle", icons=(icon,))


def R(p, *icons):
    return Ctl(p, "radio", icons=icons)


def B(p, icon, note):
    return Ctl(p, "press", icons=(icon,), note=note, enter=p)


@dataclass(frozen=True)
class Group:
    """One Q-Link group: up to four controls in a column, under the Live II's column of knobs."""
    title: str
    ctls: tuple


@dataclass(frozen=True)
class Page:
    name: str
    groups: tuple
    scene: str = ""             # the visualisation panel; "" is the plugin's own scene
    sub: bool = False           # a sub-tab of the previous page's function key (the key cycles them)


@dataclass(frozen=True)
class Plugin:
    name: str
    tagline: str
    spec: str
    ramp: tuple                 # the plugin's stretch of the iridescent ramp
    key: str                    # its hue key: focus ring, glows
    scene: str
    pages: tuple
    program: tuple              # Program Mode Q-Links, most useful first
    lone: Group | None = None   # a group inside the visualisation panel, on every page


WINDOWS = ("win:Smooth", "win:Soft", "win:Perc", "win:Gate")


def dice(sub=False):
    """The Dice page every plugin ends with: the roll button and what it rolls (docs/DESIGN.md).
    Its own function key where a key is free; a sub-tab of the last key where all six are used."""
    return Page("DICE", (Group("DICE", (B("Dice", "dice", "roll"), M("Dice Mode"))),), sub=sub)

PLUGINS = {p.name: p for p in (
    # Plume: SAMPLE pairs the browser with the region it plays. Drift joins the LFO depths on
    # MOTION, Vel Sens takes PLAY's third slot, and Steal, set once, sits beside the Dice: DICE's
    # background takes the place of the one it had, so the skin keeps its three.
    Plugin("Plume", "GRANULAR SYNTHESIZER", "8 VOICES  ·  64 GRAINS  ·  4 WINDOWS",
           ("ff2f6bff", "ff19d3c5", "ff1fd08a", "ffe8b74a", "ff9a6bff"), "ff19d3c5", "plume",
           (Page("GRAIN", (Group("SOURCE", (M("Source"), K("Position"), K("Scan", True), K("Size"))),
                           Group("CLOUD", (K("Density"), K("Spray"), R("Window", *WINDOWS), K("Spread"))))),
            Page("SAMPLE", (Group("BROWSER", (K("Browse", note="turn, push", enter="Open"),
                                              B("Open", "open", "load, enter"), B("Back", "back", "folder up"),
                                              M("Source"))),
                            Group("REGION", (K("Start"), K("End"), K("Loop Start"), K("Loop End")))), scene="browser"),
            Page("PITCH", (Group("PITCH", (K("Transpose", True), K("Pitch Rnd"), M("Shift Int"), K("Shift Amt"))),
                           Group("PLAY", (K("Reverse"), T("Key Track", "keys"), K("Vel Sens"), K("Output"))))),
            Page("SHAPE", (Group("FILTER", (K("Cutoff"), K("Resonance"), R("Filter", "flt:LP", "flt:BP", "flt:HP"),
                                            K("Env Amt", True))),
                           Group("AMP", (K("Attack"), K("Decay"), K("Sustain"), K("Release"))))),
            Page("MOTION", (Group("LFO", (T("LFO Sync", "sync"),
                                          K("LFO Rate", when=("LFO Sync", "Off"), dormant="synced to tempo"),
                                          M("LFO Div", when=("LFO Sync", "On"), dormant="free running"),
                                          M("LFO Shape"))),
                            Group("MOD DEPTH", (K("LFO>Pos", True), K("LFO>Cutoff", True), K("LFO>Size", True),
                                                K("Drift"))))),
            Page("DICE", (Group("DICE", (B("Dice", "dice", "roll"), M("Dice Mode"))), Group("VOICES", (M("Steal"),))))),
           ("Position", "Size", "Density", "Scan", "Spray", "Cutoff", "Resonance", "Attack", "Release", "Pitch Rnd",
            "Shift Amt", "Reverse", "Spread", "LFO>Pos", "Env Amt", "Output")),
    Plugin("Iris", "LIVE GRANULAR", "8 S BUFFER  ·  32 GRAINS  ·  TEMPO GRID",
           ("ff19d3c5", "ff1fd08a", "ffe8b74a", "ffd45ad0", "ff9a6bff"), "ff1fd08a", "iris",
           (Page("CLOUD", (Group("GRAIN", (K("Delay"), K("Size"), K("Density"), M("Sync"))),
                           Group("LOOP", (T("Freeze", "freeze"), K("Feedback"), K("Tone", True), K("Output"))))),
            Page("PITCH", (Group("PITCH", (K("Pitch", True), K("Pitch Rnd"), M("Shift Int"), K("Shift Amt"))),
                           Group("SCATTER", (K("Spray"), K("Spread"), K("Reverse"), R("Window", *WINDOWS))))),
            dice()),
           ("Mix", "Size", "Delay", "Density", "Spray", "Feedback", "Freeze", "Pitch", "Pitch Rnd", "Shift Amt",
            "Reverse", "Spread", "Tone", "Sync", "Window", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Halo: HALO holds the sound (the tank and both shimmer voices), TIME everything on the tempo
    # (Pre-Delay or its Division, and Step, the time between climbs), TONE the tank's colour.
    Plugin("Halo", "SHIMMER REVERB", "8-LINE FDN  ·  2 SHIMMER VOICES  ·  TEMPO SYNC",
           ("ff9a6bff", "ff5a7cff", "ff19d3c5", "ffa6f0e0", "fff0d27a"), "ffa98bff", "halo",
           (Page("HALO", (Group("REVERB", (K("Decay"), K("Size"), K("Shimmer"), K("Mix"))),
                          Group("VOICES", (M("Voice A"), M("Voice B"), K("A/B Mix"), T("Freeze", "freeze"))))),
            Page("TIME", (Group("TEMPO", (T("Sync", "sync"),
                                          K("Pre-Delay", when=("Sync", "Off"), dormant="synced to tempo"),
                                          M("Division", when=("Sync", "On"), dormant="free time"), M("Step"))),)),
            Page("TONE", (Group("TANK", (K("Hi Damp"), K("Low Cut"), K("Mod Depth"), K("Mod Rate"))),
                          Group("SPACE", (K("Diffusion"), K("Width"), K("Ducking"), K("Output"))))),
            dice()),
           ("Mix", "Decay", "Shimmer", "Voice A", "Voice B", "A/B Mix", "Size", "Pre-Delay", "Freeze", "Step",
            "Hi Damp", "Low Cut", "Diffusion", "Mod Depth", "Width", "Output")),
    Plugin("Ferro", "TAPE MACHINE", "2X OVERSAMPLED  ·  5 MACHINES  ·  HYSTERESIS",
           ("ffe8b74a", "ffe8875a", "ffd45ad0", "ff9a6bff", "ff2f6bff"), "ffe8b74a", "ferro",
           (Page("TAPE", (Group("RECORD", (K("Drive"), K("Bias", True), M("Machine"), K("Head Bump"))),
                          Group("WEAR", (K("Wow"), K("Flutter"), K("Age"), K("Hiss"))))),
            Page("OUTPUT", (Group("OUTPUT", (K("Tone", True), K("Mix"), T("Auto Gain", "auto"), K("Output"))),)),
            dice()),
           ("Drive", "Mix", "Machine", "Bias", "Wow", "Flutter", "Hiss", "Age", "Tone", "Head Bump", "Auto Gain",
            "Output")),
    Plugin("Cryo", "FREEZE DELAY", "8 S BUFFER  ·  FREEZE  ·  SLICE  ·  RE-PITCH",
           ("ff2f6bff", "ff3f9dff", "ff5ad1ff", "ffbfefff", "ff9a6bff"), "ff5ad1ff", "cryo",
           (Page("ECHO", (Group("DELAY", (T("Sync", "sync"), K("Time", when=("Sync", "Off"), dormant="synced to tempo"),
                                          M("Division", when=("Sync", "On"), dormant="free time"), K("Feedback"))),
                          Group("FREEZE", (T("Freeze", "freeze"), M("Slice"), M("Speed"), K("Mix"))))),
            Page("COLOUR", (Group("MOTION", (K("Pitch", True), T("Reverse", "reverse"), T("Ping Pong", "pingpong"),
                                             K("Diffuse"))),
                            Group("TONE", (R("Character", "chr:Clean", "chr:Tape", "chr:Lo-Fi"), K("Tone", True),
                                           K("Output"))))),
            dice()),
           ("Mix", "Time", "Division", "Feedback", "Freeze", "Slice", "Speed", "Pitch", "Reverse", "Tone", "Character",
            "Ping Pong", "Diffuse", "Sync", "Output")),
    # Pulse: tremolo and trance gate. Steps sit three columns to a page, so the Live II's four
    # Q-Links turn four steps at a time.
    Plugin("Pulse", "TREMOLO GATE", "32 STEPS  ·  SWING  ·  DUCK  ·  FILTER GATE",
           ("ffd45ad0", "ffff5a8a", "ffff8a4a", "ffe8b74a", "ff9a6bff"), "ffff5a8a", "pulse",
           (Page("PULSE", (Group("RHYTHM", (M("Rate"), K("Length"), K("Swing"), K("Shape"))),
                           Group("GATE", (K("Gate Len"), K("Depth"), R("Mode", "pm:Gate", "pm:Duck"), M("Stereo"))))),
            Page("PATTERN", (Group("PATTERN", (M("Pattern", enter="Write"), B("Write", "write", "fill steps"))),
                             Group("COLOUR", (K("Dynamics", True), K("Filter"), K("Output"))))),
            *(Page(f"{a}-{min(a + 11, 32)}",
                   tuple(Group(f"STEPS {s}-{s + 3}", tuple(K(f"Step {k}") for k in range(s, s + 4)))
                         for s in range(a, min(a + 12, 33), 4)))
              for a in (1, 13, 25)),
            dice()),
           ("Depth", "Rate", "Shape", "Gate Len", "Swing", "Length", "Mode", "Stereo", "Filter", "Dynamics", "Pattern",
            "Output")),
    Plugin("Dust", "LO-FI SAMPLER", "1-16 BITS  ·  0.5-44 KHZ  ·  VINYL",
           ("ffe8875a", "ffe8b74a", "ffc9d6a0", "ff5aa3a8", "ff9a6bff"), "ffe8a05a", "dust",
           (Page("DUST", (Group("CONVERT", (K("Bits"), K("Rate"), R("Curve", "q:Linear", "q:Mu-Law"), K("Drive"))),
                          Group("FILTER", (K("Alias"), K("Jitter"), K("Lowpass"), K("Mix"))))),
            Page("VINYL", (Group("WEAR", (K("Crackle"), K("Noise"), K("Wobble"))),
                           Group("OUTPUT", (K("Width"), K("Output"))))),
            dice()),
           ("Bits", "Rate", "Drive", "Mix", "Alias", "Jitter", "Lowpass", "Curve", "Crackle", "Noise", "Wobble", "Width",
            "Output")),
    Plugin("Helix", "SPIRAL SHIFTER", "FREQUENCY SHIFT  ·  ENDLESS SWEEP  ·  FEEDBACK",
           ("ff1fd08a", "ff19d3c5", "ff3f9dff", "ff9a6bff", "ffd45ad0"), "ff6f9bff", "helix",
           (Page("HELIX", (Group("SPIRAL", (T("Sync", "sync"), K("Shift", when=("Sync", "Off"), dormant="synced to tempo"),
                                            M("Division", when=("Sync", "On"), dormant="free shift"),
                                            R("Direction", "dir:Up", "dir:Down"))),
                           Group("LOOP", (K("Feedback"), K("Delay"), K("Tone", True), K("Mix"))))),
            Page("WIDTH", (Group("OUTPUT", (K("Stereo"), K("Output"))),)),
            dice()),
           ("Shift", "Feedback", "Delay", "Mix", "Direction", "Division", "Sync", "Tone", "Stereo", "Output")),
    Plugin("Veil", "ENSEMBLE CHORUS", "6 VOICES  ·  3 MODES  ·  BBD CHARACTER",
           ("ffd8a6ff", "ffa98bff", "ffff9ad5", "fff0d27a", "ffa6f0e0"), "ffe0a6ff", "veil",
           # Mode is a radio, not a menu knob: "Dimension" is 122 px of Titillium Light 42 and
           # the slot's value box is 122 px wide, so the knob's own value text would be cut.
           (Page("VEIL", (Group("VOICES", (R("Mode", "vm:Chorus", "vm:Ensemble", "vm:Dimension"),
                                           M("Voices"), K("Rate"), K("Depth"))),
                          Group("SPACE", (K("Delay"), K("Drift"), K("Width"), K("Mix"))))),
            Page("COLOUR", (Group("TONE", (R("Character", "vc:Clean", "vc:Warm", "vc:BBD"), K("Tone", True), K("Low Cut"),
                                           K("Feedback"))),
                            Group("OUTPUT", (K("Output"),)))),
            dice()),
           ("Mix", "Depth", "Rate", "Voices", "Mode", "Delay", "Drift", "Width", "Character", "Tone", "Low Cut",
            "Feedback", "Output")),
    # Orbit: FM synth. One page per operator; the LFO key cycles LFO, MOD 1-4, MOD 5-8, PLAY and
    # DICE, so the AMOUNT column's four Q-Links are four modulation depths. The 14 core parameters
    # do not fit ORBIT's 12 slots: Output takes VOICE's last slot, Drift the one beside Glide, and
    # Transpose, Bend and Steal, set once, go to PLAY.
    Plugin("Orbit", "FM SYNTHESIZER", "4 OPERATORS  ·  8 ALGORITHMS  ·  8 VOICES",
           ("ff3f6bff", "ff38c8ff", "fff0d27a", "ffff8a5a", "ffd45ad0"), "ff6fd8ff", "orbit",
           (Page("ORBIT", (Group("ALGO", (M("Algorithm"), K("Feedback"), K("Index"), K("Spread"))),
                           Group("FILTER", (K("Cutoff"), K("Resonance"),
                                            R("Filter", "of:LP 24", "of:LP 12", "of:BP", "of:HP"), K("Env Amt", True))),
                           Group("VOICE", (R("Mode", "ov:Poly", "ov:Mono", "ov:Legato", "ov:Poly2"), K("Glide"),
                                           K("Drift"), K("Output"))))),
            *(Page(f"OP {op}", (Group("TUNE", (M(f"Ratio {op}"), K(f"Fine {op}", True), K(f"Level {op}"),
                                               M(f"Wave {op}"))),
                                Group("ENVELOPE", (K(f"Attack {op}"), K(f"Decay {op}"), K(f"Sustain {op}"),
                                                   K(f"Release {op}"))),
                                Group("RESPONSE", (R(f"Mode {op}", "om:FM", "om:Ring", "om:Fold"), K(f"Vel Sens {op}"),
                                                   K(f"Key Scale {op}", True), K(f"Pan {op}", True)))))
              for op in "ABCD"),
            Page("LFO", tuple(Group(f"LFO {n}", (T(f"LFO{n} Sync", "sync"),
                                                 K(f"LFO{n} Rate", when=(f"LFO{n} Sync", "Off"), dormant="synced to tempo"),
                                                 M(f"LFO{n} Div", when=(f"LFO{n} Sync", "On"), dormant="free running"),
                                                 M(f"LFO{n} Shape"))) for n in (1, 2)) +
                 (Group("MOD ENV", (K("Mod Attack"), K("Mod Decay"), K("Mod Sustain"), K("Mod Release"))),)),
            *(Page(f"MOD {a}-{a + 3}", (Group("SOURCE", tuple(M(f"Mod {k} Src") for k in range(a, a + 4))),
                                        Group("DEST", tuple(M(f"Mod {k} Dst") for k in range(a, a + 4))),
                                        Group("AMOUNT", tuple(K(f"Mod {k} Amt", True) for k in range(a, a + 4)))),
                   sub=True)
              for a in (1, 5)),
            Page("PLAY", (Group("PLAY", (K("Transpose", True), K("Bend"), M("Steal"))),), sub=True),
            dice(sub=True)),
           ("Index", "Feedback", "Cutoff", "Resonance", "Algorithm", "Spread", "Env Amt", "Level B", "Level D",
            "Ratio B", "Ratio D", "Decay A", "Release A", "Glide", "Mod 1 Amt", "Output")),
    # Strata: wavetable synth. One page per oscillator, its stack showing that oscillator's table;
    # the LFO key cycles LFO, MOD 1-4 and MOD 5-8. Every page has three columns, so the stack keeps
    # one place on every page. Filter has five types, one more than a radio holds, so it is a
    # menu; Steal joins VOICE, and Vel Sens moves to AMP's third column beside Output.
    Plugin("Strata", "WAVETABLE SYNTHESIZER", "16 TABLES  ·  64 FRAMES  ·  4 WARPS  ·  8 VOICES",
           ("ff1fd08a", "ff19d3c5", "ff5a9dff", "ffb06bff", "ffff7ab0"), "ff4fe3c1", "strata",
           (*(Page(f"OSC {o}", (Group("WAVE", (M(f"Table {o}"), K(f"Position {o}"), K(f"Warp {o}"),
                                               R(f"Warp Mode {o}", "sw:Bend", "sw:Sync", "sw:Mirror", "sw:Crush"))),
                                Group("TUNE", (K(f"Coarse {o}", True), K(f"Fine {o}", True), K(f"Level {o}"),
                                               K(f"Pan {o}", True))),
                                {1: Group("UNISON", (K("Unison"), K("Detune"), K("Width"), K("Drift"))),
                                 2: Group("NOISE", (K("Noise"), K("Noise Color", True), K("Sub Level"),
                                                    R("Sub Wave", "sb:Sine", "sb:Square"))),
                                 3: Group("CROSS", (K("FM 3>1"), K("FM 3>2"), K("Ring 1x3"), T("Osc3 Key", "keys")))}[o]),
                   scene="" if o == 1 else f"strata{o}")
              for o in (1, 2, 3)),
            Page("FILTER", (Group("FILTER", (K("Cutoff"), K("Resonance"), M("Filter"), K("Drive"))),
                            Group("SHAPE", (K("Env Amt", True), K("Key Track"), K("Vel>Filter"))),
                            Group("FILTER ENV", (K("F Attack"), K("F Decay"), K("F Sustain"), K("F Release"))))),
            Page("AMP", (Group("AMP ENV", (K("Attack"), K("Decay"), K("Sustain"), K("Release"))),
                         Group("VOICE", (R("Mode", "sv:Poly", "sv:Mono", "sv:Legato", "sv:Poly2"), M("Steal"),
                                         K("Glide"), K("Bend"))),
                         Group("LEVEL", (K("Vel Sens"), K("Output"))))),
            Page("LFO", tuple(Group(f"LFO {n}", (T(f"LFO{n} Sync", "sync"),
                                                 K(f"LFO{n} Rate", when=(f"LFO{n} Sync", "Off"), dormant="synced to tempo"),
                                                 M(f"LFO{n} Div", when=(f"LFO{n} Sync", "On"), dormant="free running"),
                                                 M(f"LFO{n} Shape"))) for n in (1, 2)) +
                 (Group("MOD ENV", (K("Mod Attack"), K("Mod Decay"), K("Mod Sustain"), K("Mod Release"))),)),
            *(Page(f"MOD {a}-{a + 3}", (Group("SOURCE", tuple(M(f"Mod {k} Src") for k in range(a, a + 4))),
                                        Group("DEST", tuple(M(f"Mod {k} Dst") for k in range(a, a + 4))),
                                        Group("AMOUNT", tuple(K(f"Mod {k} Amt", True) for k in range(a, a + 4)))),
                   sub=True)
              for a in (1, 5)),
            dice(sub=True)),
           ("Position 1", "Warp 1", "Cutoff", "Resonance", "Env Amt", "Drive", "Position 2", "Level 2", "Detune",
            "Noise", "FM 3>1", "Attack", "Release", "Glide", "Mod 1 Amt", "Output")),
    # Patina: PATINA is a texture layer's usual six (Amount for Volume) with the texture and its Mode; DRIVE
    # the follower and the grains' motion; COLOUR the rest of the tone. FILE is Plume's browser.
    Plugin("Patina", "TEXTURE LAYER", "20 TEXTURES  ·  3 MODES  ·  16-BAND MATCH",
           # Key: deep verdigris, out of the mint corner Plume, Iris, Strata, Aura and Swarm
           # share: 21.4 CIEDE2000 from the nearest key (Plume's), 22.7 from Iris's. The ramp is
           # copper going green: the bare metal, fresh verdigris, the key, then teal and the
           # blue of old bronze, its darkest stop at L* 45.
           ("ffd9895a", "ff5fbf9a", "ff2f8a78", "ff49a9b0", "ff2f6f9a"), "ff2f8a78", "patina",
           (Page("PATINA", (Group("TEXTURE", (M("Texture"), R("Mode", "ptm:Follow", "ptm:Hit", "ptm:Free"), K("Amount"),
                                              K("Pitch", True))),
                            Group("SHAPE", (K("Rise"), K("Fall"), K("Low Cut"), K("High Cut"))))),
            Page("DRIVE", (Group("FOLLOW", (K("Sensitivity"), K("Threshold"), K("Duck"), T("Input Mute", "inmute"))),
                           Group("MOTION", (K("Scatter"), K("Grain"), K("Drift"), K("Fine", True))))),
            Page("COLOUR", (Group("COLOUR", (K("Match"), K("Width"), K("Output"))),)),
            Page("FILE", (Group("BROWSER", (K("Browse", note="turn, push", enter="Open"),
                                            B("Open", "open", "load, enter"), B("Back", "back", "folder up"),
                                            M("Texture"))),), scene="browser"),
            dice()),
           ("Amount", "Rise", "Fall", "Texture", "Pitch", "Low Cut", "High Cut", "Match", "Drift", "Scatter",
            "Sensitivity", "Threshold", "Duck", "Width", "Grain", "Output")),
    # Prism: PRISM holds the light (Blur, Freeze, Drift, Mix) and the shape of the spectrum;
    # MOTION what moves on the tempo and on the partials' own paths; COLOUR the rest.
    Plugin("Prism", "SPECTRAL FREEZE", "2048-POINT STFT  ·  PHASE-LOCKED PARTIALS  ·  TEMPO RETRIG",
           ("ffff6a6a", "ffffc46a", "ff8ef07a", "ff5ab8ff", "ffb07aff"), "ffe8f0ff", "prism",
           (Page("PRISM", (Group("LIGHT", (K("Blur", when=("Blur Sync", "Off"), dormant="synced to tempo"),
                                           T("Freeze", "freeze"), K("Drift"))),
                           Group("SHAPE", (K("Pitch", True), K("Shift", True), K("Stretch", True), K("Thin"))))),
            Page("MOTION", (Group("TEMPO", (T("Blur Sync", "sync"),
                                            M("Blur Div", when=("Blur Sync", "On"), dormant="free time"),
                                            M("Retrig"), K("Swell"))),
                            Group("DRIFT", (K("Drift Rate"), K("Spread"))))),
            Page("COLOUR", (Group("COLOUR", (K("Tilt", True), K("Feedback"), K("Output"))),)),
            dice()),
           ("Mix", "Blur", "Freeze", "Drift", "Pitch", "Shift", "Stretch", "Thin", "Tilt", "Feedback", "Swell",
            "Drift Rate", "Spread", "Retrig", "Blur Div", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Flare: FLARE holds the circuit and what leaves it; INPUT what reaches it and the loop
    # round it; MOTION the LFO; ENV the follower. Depths in rows of four, one per target.
    Plugin("Flare", "CREATIVE DISTORTION", "6 CIRCUITS  ·  4X OVERSAMPLED  ·  LFO AND ENVELOPE  ·  FEEDBACK",
           ("ffffb43d", "ffff7a3d", "ffff3d3d", "ffd42a6a", "ff8a2aff"), "ffff3d3d", "flare",
           (Page("FLARE", (Group("CIRCUIT", (M("Circuit"), K("Drive"), K("Bias", True), K("Character"))),
                           Group("OUTPUT", (K("Tone", True), T("Auto Gain", "auto"), K("Output", True))))),
            Page("INPUT", (Group("INPUT", (K("Low Cut"), K("Emphasis", True), R("Band", "flb:Full", "flb:Low", "flb:High"),
                                           K("Crossover"))),
                           Group("LOOP", (K("Feedback", True), T("Fb Tune", "fbtune"),
                                          K("Fb Time", when=("Fb Tune", "Off"), dormant="tuned to a note"),
                                          M("Fb Note", when=("Fb Tune", "On"), dormant="free time"))))),
            Page("MOTION", (Group("LFO", (M("LFO Shape"), T("LFO Sync", "sync"),
                                          K("LFO Rate", when=("LFO Sync", "Off"), dormant="synced to tempo"),
                                          M("LFO Div", when=("LFO Sync", "On"), dormant="free rate"))),
                            Group("LFO DEPTH", (K("LFO>Drive", True), K("LFO>Bias", True), K("LFO>Char", True),
                                                K("LFO>Tone", True))))),
            Page("ENV", (Group("FOLLOWER", (K("Env Time"), K("Stereo"))),
                         Group("ENV DEPTH", (K("Env>Drive", True), K("Env>Bias", True), K("Env>Char", True),
                                             K("Env>Tone", True))))),
            dice()),
           ("Drive", "Mix", "Tone", "Circuit", "Bias", "Character", "Feedback", "Fb Time", "LFO>Drive", "Env>Drive",
            "LFO Rate", "Low Cut", "Emphasis", "Band", "Stereo", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Shard: MUTATE is what happens on the grid (how often, how many repeats, freeze) and the
    # chance of each kind of edit; SHAPE how an edit sounds; OUTPUT the rest.
    Plugin("Shard", "BEAT REPEATER", "1/4-1/32 GRID  ·  8 REPEATS  ·  TAPE STOP  ·  SMEAR  ·  FREEZE",
           ("ff7dff6a", "ffd4ff3a", "ffffe14a", "ffff9f3a", "ffff4f8f"), "ffffe14a", "shard",
           (Page("MUTATE", (Group("EVENT", (K("Mutation"), K("Repeats"), M("Grid"), T("Freeze", "freeze"))),
                            Group("CHANCE", (K("Reverse"), K("Stop"), K("Smear"), K("Scatter"))))),
            Page("SHAPE", (Group("PITCH", (K("Pitch", True), R("Pitch Mode", "shard:Step", "shard:Glide"), K("Drift"),
                                           K("Filter", True))),
                           Group("REPEAT", (K("Decay"), K("Gate"), K("Edge"))))),
            Page("OUTPUT", (Group("OUTPUT", (K("Tone"), K("Seed"), K("Output"))),)),
            dice()),
           ("Mutation", "Repeats", "Grid", "Reverse", "Mix", "Pitch", "Gate", "Decay", "Stop", "Smear", "Scatter",
            "Drift", "Filter", "Freeze", "Tone", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Flint: one voice per page, most played first; each key after KICK cycles a pair (SNARE and
    # CLAP, the hats, the toms), and KIT cycles DICE. A voice is two Q-Link groups: its sound
    # (Model, Tune, Decay, Tone) and its hit (its own shaping control, Vary, Level, Pan). Models
    # are menus, as their names are too long for four radio buttons.
    Plugin("Flint", "DRUM SYNTHESIZER", "8 VOICES  ·  24 MODELS  ·  4 STEREO OUTS",
           ("ff35c9e0", "ff6fe88a", "ffd4ff4a", "fff5d65a", "ffff8f5a"), "ffd4ff4a", "flint",
           (*(Page(page, (Group(page, (M(f"{v} Model"), K(f"{v} Tune", True), K(f"{v} Decay"), K(f"{v} Tone"))),
                          Group("HIT", (K(f"{v} {shape}"), K(f"{v} Vary"), K(f"{v} Level"), K(f"{v} Pan", True)))),
                   sub=sub)
              for page, v, shape, sub in (("KICK", "Kick", "Punch", False), ("SNARE", "Snare", "Snap", False),
                                          ("CLAP", "Clap", "Spread", True), ("C.HAT", "C.Hat", "Metal", False),
                                          ("O.HAT", "O.Hat", "Metal", True), ("L.TOM", "L.Tom", "Bend", False),
                                          ("H.TOM", "H.Tom", "Bend", True), ("PERC", "Perc", "Ring", False))),
            Page("KIT", (Group("BUS", (K("Drive"), K("Tone", True), R("Routing", "flr:All Main", "flr:Split"),
                                       K("Output"))),
                         Group("PLAY", (K("Vel Sens"), K("Drift"), T("Hat Choke", "hatchoke"))))),
            dice(sub=True)),
           ("Kick Tune", "Kick Decay", "Kick Punch", "Snare Tone", "Snare Snap", "Clap Spread", "C.Hat Decay",
            "C.Hat Metal", "O.Hat Decay", "L.Tom Tune", "Perc Tune", "Perc Ring", "Drive", "Tone", "Drift",
            "Output")),
    # Loom: the TAPE key cycles the three engines' pages (TAPE, SMEAR, MOSAIC), each with the
    # Engine radio first, so the player picks an engine where its controls are. SAMPLE is Plume's
    # browser and region; PLAY pitch and voicing; SHAPE the filter, the amp and the output (a
    # third column, the narrow panel); MOTION the LFO and the depths. Drift, Width and LFO>Pos
    # also sit on the engine pages where they shape that engine most.
    Plugin("Loom", "CREATIVE SAMPLER", "TAPE  ·  SMEAR  ·  MOSAIC  ·  8 VOICES",
           ("ff6a7bff", "ffb36aff", "ffff6ad5", "ffff8f9e", "ffffc89a"), "ffff6ad5", "loom",
           (Page("TAPE", (Group("TAPE", (R("Engine", "lme:Tape", "lme:Smear", "lme:Mosaic"), K("Phase"), K("Wear"),
                                         K("Age"))),
                          Group("MACHINE", (K("Overdub"), K("Wow"), K("Flutter"), T("Reverse", "reverse"))))),
            Page("SMEAR", (Group("SMEAR", (R("Engine", "lme:Tape", "lme:Smear", "lme:Mosaic"), K("Stretch"), K("Scan"),
                                           K("Blur"))),
                           Group("AIR", (K("Shimmer"), K("Drift"), K("LFO>Pos", True), K("Width")))), sub=True),
            Page("MOSAIC", (Group("MOSAIC", (R("Engine", "lme:Tape", "lme:Smear", "lme:Mosaic"), K("Match"),
                                             K("Fragment"), R("Slice", "lsl:Grid", "lsl:Onset"))),
                            Group("CHOICE", (K("Shuffle"), K("Wander"), K("Drift"), K("LFO>Pos", True)))), sub=True),
            Page("SAMPLE", (Group("BROWSER", (K("Browse", note="turn, push", enter="Open"),
                                              B("Open", "open", "load, enter"), B("Back", "back", "folder up"),
                                              M("Source"))),
                            Group("REGION", (K("Start"), K("End"), K("Loop Start"), K("Loop End")))), scene="browser"),
            Page("PLAY", (Group("PITCH", (K("Transpose", True), K("Tune", True), T("Key Track", "keys"), K("Bend"))),
                          Group("VOICE", (R("Mode", "ov:Poly", "ov:Mono", "ov:Legato", "ov:Poly2"), K("Glide"),
                                          M("Steal"), K("Vel Sens"))))),
            Page("SHAPE", (Group("FILTER", (K("Cutoff"), K("Resonance"), R("Filter", "flt:LP", "flt:BP", "flt:HP"),
                                            K("Env Amt", True))),
                           Group("AMP", (K("Attack"), K("Decay"), K("Sustain"), K("Release"))),
                           Group("OUTPUT", (K("Width"), K("Output"))))),
            Page("MOTION", (Group("LFO", (T("LFO Sync", "sync"),
                                          K("LFO Rate", when=("LFO Sync", "Off"), dormant="synced to tempo"),
                                          M("LFO Div", when=("LFO Sync", "On"), dormant="free running"),
                                          M("LFO Shape"))),
                            Group("DEPTH", (K("LFO>Pitch", True), K("LFO>Cutoff", True), K("LFO>Pos", True),
                                            K("Drift"))))),
            dice()),
           ("Phase", "Wear", "Overdub", "Stretch", "Blur", "Match", "Fragment", "Cutoff", "Resonance", "Attack",
            "Release", "Drift", "LFO>Pos", "Loop Start", "Loop End", "Output")),
    # Ember: OSC tunes the three oscillators; its MOD sub-tab is Osc 3 as a modulator, the cross
    # modulation and the player's controllers. MIX sets the levels and widths beside HEAT, the
    # four knobs that make the coal glow (Feedback, Drive, Cutoff, Resonance). Every page but
    # MOTION and DICE is four, four, four, so they share one background.
    Plugin("Ember", "MONO SYNTHESIZER", "3 OSCILLATORS  ·  3 FILTERS  ·  2X OVERSAMPLED",
           ("ff6a5a90", "ffc8404a", "ffff7a3d", "ffffb04a", "fffff0c8"), "ffff7a3d", "ember",
           (Page("OSC", tuple(Group(f"OSC {o}", (K(f"Wave {o}"), M(f"Octave {o}"), K(f"Semi {o}", True),
                                                 K(f"Fine {o}", True))) for o in (1, 2, 3))),
            Page("MOD", (Group("OSC 3", (T("Osc3 Lo", "emlo"), T("Osc3 Key", "keys"), K("Osc3>Pitch"),
                                         K("Osc3>Cutoff", True))),
                         Group("CROSS", (T("Sync 2>1", "emsync"), K("Env>Pitch 2", True), K("FM 3>1"),
                                         K("Osc3>Wave"))),
                         Group("TOUCH", (R("Wheel Dest", "emw:Vibrato", "emw:Cutoff"), K("Wheel Amt"), K("Bend"),
                                         K("Vel Sens")))), sub=True),
            Page("MIX", (Group("MIXER", (K("Level 1"), K("Level 2"), K("Level 3"), K("Noise"))),
                         Group("PULSE", (K("PW 1"), K("PW 2"), K("PW 3"), R("Noise Color", "emn:White", "emn:Pink"))),
                         Group("HEAT", (K("Feedback"), K("Drive"), K("Cutoff"), K("Resonance"))))),
            Page("FILTER", (Group("FILTER", (R("Filter", "emf:Ladder", "emf:SVF", "emf:Scream"), K("Cutoff"),
                                             K("Resonance"), K("Drive"))),
                            Group("TRACK", (K("Env Amt", True), K("Key Track"), K("Vel>Filter"), K("Accent"))),
                            Group("FILTER ENV", (K("F Attack"), K("F Decay"), K("F Sustain"), K("F Release"))))),
            Page("AMP", (Group("AMP ENV", (K("Attack"), K("Decay"), K("Sustain"), K("Release"))),
                         Group("PLAY", (T("Legato", "emleg"), R("Priority", "emp:Last", "emp:Low", "emp:High"),
                                        K("Glide"), T("Glide Auto", "emglide"))),
                         Group("LEVEL", (K("Vel Sens"), K("Accent"), K("Accent Vel"), K("Output"))))),
            Page("MOTION", (Group("LFO", (T("LFO Sync", "sync"),
                                          K("LFO Rate", when=("LFO Sync", "Off"), dormant="synced to tempo"),
                                          M("LFO Div", when=("LFO Sync", "On"), dormant="free running"),
                                          M("LFO Shape"))),
                            Group("DEPTH", (K("LFO>Pitch", True), K("LFO>Cutoff", True), K("LFO>PW"))),
                            Group("DRIFT", (K("Drift"), K("Detune"), K("Wobble"), K("Wobble Rate"))))),
            dice()),
           ("Cutoff", "Resonance", "Env Amt", "Drive", "Feedback", "F Decay", "Accent", "Glide", "Wave 1", "Level 2",
            "Detune", "Drift", "LFO>Cutoff", "Decay", "Release", "Output")),
    # Tide: TIDE is the two filters, a column each; PATH how they are wired and what reaches
    # them; then the three things that move them, each with its depths to Cut A, Cut B and Res:
    # the LFO (with the phase between the filters), the follower and the drift. Mix sits in the
    # panel on every page, beside the moon.
    Plugin("Tide", "MOVING FILTER", "2 FILTERS  ·  5 TYPES  ·  TEMPO-LOCKED LFO  ·  FOLLOWER  ·  DRIFT",
           # Key: a deeper sea blue than the ramp's own, 22.5 CIEDE2000 from Helix's periwinkle
           # (was 9.9, under the set's threshold of 10) and 22.6 from Halo's.
           ("ff1fb5c4", "ff2a8fea", "ff3f7bff", "ff5a5fe6", "ffb4ccff"), "ff2a5ad8", "tide",
           (Page("TIDE", (Group("FILTER A", (M("Type A"), K("Cutoff A"), K("Resonance A"), K("Morph A"))),
                          Group("FILTER B", (M("Type B"), K("Cutoff B"), K("Resonance B"), K("Morph B"))))),
            Page("PATH", (Group("PATH", (R("Routing", "trt:Serial", "trt:Parallel", "trt:Stereo"), K("Drive"),
                                         K("Spread"), K("Output"))),)),
            Page("LFO", (Group("LFO", (T("LFO Sync", "sync"),
                                       K("LFO Rate", when=("LFO Sync", "Off"), dormant="synced to tempo"),
                                       M("LFO Div", when=("LFO Sync", "On"), dormant="free rate"),
                                       M("LFO Shape"))),
                         Group("LFO DEPTH", (K("LFO>Cut A", True), K("LFO>Cut B", True), K("LFO>Res", True),
                                             K("LFO Phase"))))),
            Page("SWELL", (Group("FOLLOWER", (K("Attack"), K("Release"), K("Sensitivity"))),
                           Group("ENV DEPTH", (K("Env>Cut A", True), K("Env>Cut B", True), K("Env>Res", True))))),
            Page("DRIFT", (Group("DRIFT", (K("Drift Rate"), K("Drift>Cut A", True), K("Drift>Cut B", True),
                                           K("Drift>Res", True))),)),
            dice()),
           ("Cutoff A", "Resonance A", "Mix", "LFO>Cut A", "Env>Cut A", "Cutoff B", "Resonance B", "Drive",
            "LFO Rate", "Morph A", "Spread", "Drift>Cut A", "Sensitivity", "LFO>Res", "Morph B", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Mirage: MIRAGE is the instability, every page's first look: drift, the tape's wobble, the
    # ensemble and the level after it. The OSC key cycles OSC 1 (with Unison), OSC 2 (with the
    # mixer) and POLY MOD, which repeats Osc 2's level and tuning, as they set what the
    # modulation sounds like. Every page but DICE has three columns, so the horizon keeps one
    # place, and the columns hold 4-3-3, 4-4-3 or 4-4-4 controls (LFO alone 4-4-1), five
    # backgrounds in all. Ensemble has five modes, one more than a radio holds, so it is a menu.
    Plugin("Mirage", "ANALOG POLYSYNTH", "8 VOICES  ·  4X UNISON  ·  DRIFT  ·  BBD ENSEMBLE",
           ("ff6f5cf0", "ffe2679f", "ffffb08a", "fff4dc9c", "ff8fd3f0"), "ffffb08a", "mirage",
           (Page("MIRAGE", (Group("DRIFT", (K("Drift"), K("Vintage"), K("Wobble"), K("Flutter"))),
                            Group("WOBBLE", (T("Wob Sync", "sync"),
                                             K("Wob Rate", when=("Wob Sync", "Off"), dormant="synced to tempo"),
                                             M("Wob Div", when=("Wob Sync", "On"), dormant="free running"))),
                            Group("ENSEMBLE", (M("Ensemble"), K("Ens Mix"), K("Output"))))),
            Page("OSC 1", (Group("OSC 1", (K("Saw 1"), K("Pulse 1"), K("PW 1"), K("Level 1"))),
                           Group("TUNE 1", (K("Octave 1", True), K("Semi 1", True), K("Fine 1", True))),
                           Group("UNISON", (K("Unison"), K("Detune"), K("Spread"))))),
            Page("OSC 2", (Group("OSC 2", (K("Saw 2"), K("Pulse 2"), K("PW 2"), K("Level 2"))),
                           Group("TUNE 2", (K("Octave 2", True), K("Semi 2", True), K("Fine 2", True),
                                            T("Osc2 Key", "keys"))),
                           Group("MIXER", (K("Sub"), R("Sub Wave", "sb:Square", "sb:Sine"), K("Noise")))), sub=True),
            Page("POLY MOD", (Group("POLY MOD", (K("PM Env", True), K("PM Osc 2"), K("Level 2"), T("Sync", "mrsync"))),
                              Group("TARGETS", (T("PM>Pitch", "mrpitch"), T("PM>PW", "mrpw"), T("PM>Filter", "mrcut"))),
                              Group("TUNE 2", (K("Octave 2", True), K("Semi 2", True), K("Fine 2", True)))), sub=True),
            Page("FILTER", (Group("FILTER", (R("Filter", "mrf:LP 24", "mrf:LP 12", "mrf:SVF"), K("Cutoff"),
                                             K("Resonance"), K("Morph"))),
                            Group("SHAPE", (K("Env Amt", True), K("Drive"), K("Low Cut"), K("Key Track"))),
                            Group("FILTER ENV", (K("F Attack"), K("F Decay"), K("F Sustain"), K("F Release"))))),
            Page("AMP", (Group("AMP ENV", (K("Attack"), K("Decay"), K("Sustain"), K("Release"))),
                         Group("VOICE", (R("Mode", "sv:Poly", "sv:Mono", "sv:Legato", "sv:Poly2"), M("Steal"),
                                         K("Glide"), K("Bend"))),
                         Group("LEVEL", (K("Vel Sens"), K("Vel>Filter"), K("Output"))))),
            Page("LFO", tuple(Group(f"LFO {n}", (T(f"LFO{n} Sync", "sync"),
                                                 K(f"LFO{n} Rate", when=(f"LFO{n} Sync", "Off"), dormant="synced to tempo"),
                                                 M(f"LFO{n} Div", when=(f"LFO{n} Sync", "On"), dormant="free running"),
                                                 M(f"LFO{n} Shape"))) for n in (1, 2)) +
                 (Group("DELAY", (K("LFO1 Delay"),)),)),
            *(Page(f"MOD {a}-{a + 3}", (Group("SOURCE", tuple(M(f"Mod {k} Src") for k in range(a, a + 4))),
                                        Group("DEST", tuple(M(f"Mod {k} Dst") for k in range(a, a + 4))),
                                        Group("AMOUNT", tuple(K(f"Mod {k} Amt", True) for k in range(a, a + 4)))),
                   sub=True)
              for a in (1, 5)),
            dice()),
           ("Cutoff", "Resonance", "Drift", "Vintage", "Wobble", "Flutter", "Env Amt", "Detune", "Ens Mix", "Attack",
            "Release", "PW 1", "Level 2", "Glide", "Mod 1 Amt", "Output")),
    # Glass: physical modelling. GLASS is the object: how it is played, what it is made of, how it
    # rings (the tube beside it). MOTION is its life (Drift, Beat, Sag, Width) and the LFO with its
    # three depths; PLAY the filter, the voice and the level. Every page has three columns, so the
    # crystal keeps one place.
    Plugin("Glass", "PHYSICAL MODELLING", "16 PARTIALS  ·  6 MATERIALS  ·  4 EXCITERS  ·  8 VOICES",
           ("ff3f9f9a", "ff7fe0e6", "ffaef3ff", "ffd6c8ff", "ffffd6ec"), "ffaef3ff", "glass",
           (Page("GLASS", (Group("EXCITER", (R("Exciter", "gx:Strike", "gx:Pluck", "gx:Bow", "gx:Blow"), K("Hardness"),
                                             K("Pressure"), K("Noise"))),
                           Group("BODY", (K("Material"), K("Inharm"), K("Position"), K("Decay"))),
                           Group("RING", (K("Damping"), K("Damper"), K("Tube"), K("Tube Tune", True))))),
            Page("MOTION", (Group("LIFE", (K("Drift"), K("Beat"), K("Sag", True), K("Width"))),
                            Group("LFO", (T("LFO Sync", "sync"),
                                          K("LFO Rate", when=("LFO Sync", "Off"), dormant="synced to tempo"),
                                          M("LFO Div", when=("LFO Sync", "On"), dormant="free running"),
                                          M("LFO Shape"))),
                            Group("DEPTH", (K("LFO>Pos", True), K("LFO>Matl", True), K("LFO>Pitch", True))))),
            Page("PLAY", (Group("FILTER", (K("Cutoff"), K("Resonance"), R("Filter", "flt:LP", "flt:BP", "flt:HP"),
                                           K("Attack"))),
                          Group("VOICE", (R("Mode", "sv:Poly", "sv:Mono", "sv:Legato", "sv:Poly2"), M("Steal"),
                                          K("Glide"), K("Bend"))),
                          Group("LEVEL", (K("Vel Sens"), K("Transpose", True), K("Output"))))),
            dice()),
           ("Material", "Decay", "Position", "Inharm", "Hardness", "Pressure", "Drift", "Beat", "Damping", "Tube",
            "Cutoff", "Noise", "Width", "LFO>Matl", "Damper", "Output")),
    # Swarm: detune cloud. SWARM is the cloud and how it moves; TEXTURE what it is made of (the
    # splices, the interval cloud) and the wash it feeds; OUTPUT the wet's own path after them
    # (Low Cut, Tone, Output), in signal order. Voices and Interval are menu knobs: sixteen and
    # six choices are too many for radios. Mix sits in the panel on every page, which needs the
    # pages at two Q-Link columns: a third column leaves the lone slot outside the touch area.
    Plugin("Swarm", "DETUNE CLOUD", "16 VOICES  ·  TRUE PITCH SHIFT  ·  DRIFT  ·  WASH",
           ("ff4a5cff", "ff36c6e8", "ff6affb0", "ffe6ff9a", "ffff8fc0"), "ff6affb0", "swarm",
           (Page("SWARM", (Group("CLOUD", (M("Voices"), K("Detune"), K("Spread"))),
                           Group("MOTION", (K("Drift"), K("Drift Rate"), K("Wobble"), K("Wobble Rate"))))),
            Page("TEXTURE", (Group("GRAIN", (K("Grain"), K("Smear"), M("Interval"), K("Int Level"))),
                             Group("WASH", (K("Feedback"), K("Damping"))))),
            Page("OUTPUT", (Group("OUTPUT", (K("Low Cut"), K("Tone", True), K("Output"))),)),
            dice()),
           ("Mix", "Detune", "Drift", "Voices", "Smear", "Feedback", "Spread", "Grain", "Wobble", "Drift Rate",
            "Wobble Rate", "Int Level", "Interval", "Damping", "Tone", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Relic: a tape loop that wears. LOOP is the loop and how it records (Capture and Restore are
    # presses, like Dice); WEAR the macro and its parts, then the age and the output; MOTION the
    # transport. Mix sits in the panel on every page.
    Plugin("Relic", "DECAYING TAPE LOOP", "45 S TAPE  ·  DARKEN  ·  DROPOUTS  ·  SATURATION  ·  WOW AND FLUTTER",
           # Key: oxide gone dark, the rust under the bright scale. The old key sat 8.0 CIEDE2000
           # from Dust's amber, so the two plugins read as one; this one is 23.7 from Dust and at
           # least 20 from every other key. The ramp follows it down: burnt rust, oxide, bone,
           # then the cold of a shelf, 20.6 from the nearest ramp (Ember's).
           ("ff4e2a1e", "ff8a6a4a", "ffc2b08c", "ff74818b", "ff343c45"), "ff8a6a4a", "relic",
           (Page("LOOP", (Group("LOOP", (T("Sync", "sync"), K("Time", when=("Sync", "Off"), dormant="synced to tempo"),
                                         M("Length", when=("Sync", "On"), dormant="free time"), K("Feedback"))),
                          Group("RECORD", (R("Record", "rlc:Always", "rlc:Capture", "rlc:Hold"),
                                           B("Capture", "rlcapture", "one loop"), K("Level"), K("Fade"))))),
            Page("WEAR", (Group("WEAR", (K("Wear"), K("Darken"), K("Dropouts"), K("Saturation"))),
                          Group("AGE", (K("Hiss"), B("Restore", "rlrestore", "fresh tape"), K("Tone", True),
                                        K("Output"))))),
            Page("MOTION", (Group("SPEED", (K("Speed"), T("Reverse", "reverse"), K("Smear"))),
                            Group("WOW", (K("Wow"), K("Wow Rate"), K("Flutter"), K("Flutter Rate"))))),
            dice()),
           ("Wear", "Feedback", "Mix", "Length", "Speed", "Wow", "Darken", "Dropouts", "Saturation", "Hiss", "Smear",
            "Tone", "Flutter", "Fade", "Time", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Comet: PATH is the movement (the shape and its clock), SPACE where it sits and the room
    # round it; Mode and Output on their own key, which shares DICE's background. Mix on every
    # page, in the radar's panel.
    Plugin("Comet", "SPATIAL MOVER", "6 PATHS  ·  BINAURAL HEAD  ·  DOPPLER  ·  ROOM",
           ("ff4f5bd5", "ff8c9cff", "ffb8c4ff", "ffe8ecff", "ffffc27a"), "ffb8c4ff", "comet",
           (Page("PATH", (Group("PATH", (M("Path"), K("Distance"), K("Width"), K("Tilt", True))),
                          Group("MOTION", (T("Sync", "sync"), K("Rate", when=("Sync", "Off"), dormant="synced to tempo"),
                                           M("Division", when=("Sync", "On"), dormant="free rate"), K("Phase"))))),
            Page("SPACE", (Group("PLACE", (K("Azimuth", True), K("Elevation", True), K("Spread"), K("Drift"))),
                           Group("ROOM", (K("Room"), K("Size"), K("Doppler"), K("Tone", True))))),
            Page("OUTPUT", (Group("OUTPUT", (R("Mode", "cm:Headphones", "cm:Speakers"), K("Output"))),)),
            dice()),
           ("Path", "Division", "Distance", "Mix", "Room", "Spread", "Width", "Rate", "Azimuth", "Elevation", "Drift",
            "Doppler", "Tilt", "Size", "Tone", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Aura: additive. SPECTRUM is the tone built partial by partial (the two shapes and the morph,
    # then what tilts and stretches them, then the spectral filter); LIFE what will not hold still
    # (the per-partial motion, the body it gives the tone, the amp envelope); MOD the second
    # envelope and the LFO; PLAY their depths and the keyboard. Four pages of twelve, nine and the
    # Dice: two backgrounds for the lot.
    Plugin("Aura", "ADDITIVE SYNTHESIZER", "24 PARTIALS  ·  11 SPECTRA  ·  DRIFT  ·  BLOOM  ·  8 VOICES",
           # Key: the green of an aurora's foot, 10.4 CIEDE2000 from the nearest key (Strata's).
           # The ramp climbs the curtain as a real one does, from its dim green foot through
           # green and pale ice to the red that only a tall curtain reaches: 19.9 from the
           # nearest ramp (Strata's). The foot sits at L* 40, as the set's darkest stops do, so
           # a knob turned a little way still lights its arc.
           ("ff1f6b4c", "ff0ac455", "ff3df58a", "ffb2ffe4", "ffd42f62"), "ffb2ffe4", "aura",
           (Page("SPECTRUM", (Group("SHAPE", (M("Spec A"), M("Spec B"), K("Morph"), K("Seed"))),
                              Group("COLOUR", (K("Tilt", True), K("Odd/Even", True), K("Stretch", True),
                                               K("Partials"))),
                              Group("FILTER", (K("Cutoff"), K("Emphasis"), K("Low Cut"), K("Noise"))))),
            Page("LIFE", (Group("MOTION", (K("Drift"), K("Drift Rate"), K("Shimmer"), K("Shim Rate"))),
                          Group("BODY", (K("Bloom", True), K("Damping"), K("Detune"), K("Width"))),
                          Group("AMP", (K("Attack"), K("Decay"), K("Sustain"), K("Release"))))),
            Page("MOD", (Group("MOD ENV", (K("Mod Attack"), K("Mod Decay"), K("Mod Sustain"), K("Mod Release"))),
                         Group("DEPTH", (K("Env>Cutoff", True), K("Env>Emph", True), K("Env>Morph", True),
                                         K("Vel Sens"))),
                         Group("LFO", (T("LFO Sync", "sync"),
                                       K("LFO Rate", when=("LFO Sync", "Off"), dormant="synced to tempo"),
                                       M("LFO Div", when=("LFO Sync", "On"), dormant="free running"),
                                       M("LFO Shape"))))),
            Page("PLAY", (Group("SWEEP", (K("LFO>Morph", True), K("LFO>Cutoff", True), K("LFO>Pitch", True))),
                          Group("VOICE", (R("Mode", "sv:Poly", "sv:Mono", "sv:Legato", "sv:Poly2"), M("Steal"),
                                          K("Glide"), K("Bend"))),
                          Group("LEVEL", (K("Transpose", True), K("Output"))))),
            dice()),
           ("Morph", "Cutoff", "Tilt", "Emphasis", "Drift", "Shimmer", "Bloom", "Damping", "Detune", "Stretch",
            "Odd/Even", "Attack", "Release", "Width", "Noise", "Output")),
    # Felt: FELT is the instrument itself, in the order a note is made: the hammer, the body it
    # speaks into, how long it rings. WEAR is what time did to it, the keys' own tuning and the
    # tape it was recorded to. MOTION is the tremolo and the field. Model is a radio: four
    # instruments read better as four buttons than as a menu, and each draws its own note.
    Plugin("Felt", "WORN PIANO", "4 MODELS  ·  16 PARTIALS  ·  KEY DETUNE  ·  16 VOICES",
           # Key: the crimson of the felt that sits under the keys, 14.2 CIEDE2000 from the
           # nearest key (Pulse's). The ramp is the inside of the case: its walnut, the felt in
           # shadow and then in the light, worn ivory, and the brass of the pedals. The walnut
           # sits at L* 40, as the set's darkest stops do, so a knob turned a little way still
           # lights its arc. 15.5 from the nearest ramp (Ember's).
           ("ff7c5452", "ff9a4870", "ffb8537a", "ffe8d2cc", "ffc9a26a"), "ffb8537a", "felt",
           (Page("FELT", (Group("HAMMER", (R("Model", "ft:Felt", "ft:Tine", "ft:Reed", "ft:Toy"), K("Hardness"),
                                           K("String Beat"), K("Bark"))),
                          Group("BODY", (K("Body"), K("Mechanics"), K("Stretch"), K("Tone", True))),
                          Group("RING", (K("Decay"), K("Damper"), K("Attack"), K("Vel Sens"))))),
            Page("WEAR", (Group("KEYS", (K("Drift"), K("Detune"), K("Seed"))),
                          Group("TAPE", (K("Wow"), K("Wow Rate"), K("Flutter"), K("Age"))))),
            Page("MOTION", (Group("TREMOLO", (T("Trem Sync", "sync"),
                                              K("Trem Rate", when=("Trem Sync", "Off"), dormant="synced to tempo"),
                                              M("Trem Div", when=("Trem Sync", "On"), dormant="free running"),
                                              K("Tremolo"))),
                            Group("STEREO", (K("Trem Pan"), K("Width"))))),
            Page("PLAY", (Group("VOICE", (R("Mode", "sv:Poly", "sv:Mono", "sv:Legato", "sv:Poly2"), M("Steal"),
                                          K("Glide"), K("Bend"))),
                          Group("LEVEL", (K("Transpose", True), K("Output"))))),
            dice()),
           ("Hardness", "Decay", "Bark", "String Beat", "Body", "Mechanics", "Damper", "Drift", "Detune", "Wow",
            "Age", "Tone", "Stretch", "Attack", "Width", "Output")),
    # Moire: MOIRE is the interference itself -- the mode, how many notches and where they sit,
    # then what the feedback and the tone do to them. MOTION is the one thing that moves the
    # sweep by the clock, with the depths that place it in the two channels; ENV is the other,
    # the playing, with the wobble that unsettles both. Mix sits in the panel on every page,
    # beside the wheel. Delay is on MOIRE with the notch count, because in Flanger and Tape it
    # is the notch count: the comb's teeth are 1 / delay apart.
    Plugin("Moire", "PHASER AND FLANGER", "4 MODES  ·  1-8 NOTCHES  ·  THROUGH-ZERO TAPE  ·  DRIFT",
           # Key: the chartreuse of a light through two screens, 19.5 CIEDE2000 from the nearest
           # key (Flint's) and 19.7 from Iris's, against the set's threshold of 10. The ramp runs
           # from that light down through the greens into teal and back up to a pale wash, 30.6
           # from the nearest ramp (Flint's) by mean distance across the five stops, 31.6 from
           # Patina's.
           ("ffd4e157", "ffa8d84a", "ff6fc96b", "ff3fae8e", "ffdff2a0"), "ff79b200", "moire",
           (Page("MOIRE", (Group("GRID", (R("Mode", "mo:Phaser", "mo:Flanger", "mo:Tape", "mo:Barber"),
                                          K("Notches"), K("Centre"), K("Delay"))),
                           Group("COMB", (K("Feedback", True), K("Spread"), K("Tone", True),
                                          K("Output"))))),
            Page("MOTION", (Group("LFO", (T("Sync", "sync"),
                                          K("Rate", when=("Sync", "Off"), dormant="synced to tempo"),
                                          M("Division", when=("Sync", "On"), dormant="free rate"),
                                          M("Shape"))),
                            Group("SWEEP", (K("Depth"), K("Stereo"), K("Drift"), K("Drift Rate"))))),
            Page("ENV", (Group("FOLLOWER", (K("Attack"), K("Release"), K("Sensitivity"),
                                            K("Env>Sweep", True))),
                         Group("WOBBLE", (K("Wobble"), K("Wobble Rate"))))),
            dice()),
           ("Centre", "Feedback", "Mix", "Notches", "Depth", "Rate", "Delay", "Spread", "Stereo",
            "Drift", "Env>Sweep", "Tone", "Sensitivity", "Wobble", "Drift Rate", "Output"),
           lone=Group("MIX", (K("Mix"),))),
    # Ripple: RIPPLE is the time base and the pattern the bands' delays make of it; COLOUR what
    # each pass does to the repeats and how the bands wander; OUTPUT the wet's cuts and the level.
    Plugin("Ripple", "SPECTRAL DELAY", "24 BANDS  ·  A DELAY EACH  ·  ON THE GRID  ·  CLIMB  ·  FREEZE",
           # Key: spectral violet, 13.3 CIEDE2000 from the nearest key (Halo's) and 14.4 from
           # Tide's, against the set's threshold of 10. The ramp runs from a dusk indigo through
           # the key to an ultraviolet magenta and a pale lilac. The indigo sits at L* 40, as the
           # set's darkest stops do, so a knob turned a little way still lights its arc: 16.8 from
           # the nearest ramp (Loom's) by mean distance across the five stops, 17.5 from Tide's.
           ("ff66568f", "ff7a5ab5", "ff8a5cf6", "ffc330df", "ffecbafa"), "ff8a5cf6", "ripple",
           (Page("RIPPLE", (Group("TIME", (T("Sync", "sync"),
                                           K("Time", when=("Sync", "Off"), dormant="synced to tempo"),
                                           M("Division", when=("Sync", "On"), dormant="free time"),
                                           K("Feedback"))),
                            Group("PATTERN", (M("Shape"), K("Spread", True), K("Steps"), K("Seed"))))),
            Page("COLOUR", (Group("REPEATS", (K("Damping", True), K("Climb", True), K("Smear"),
                                              T("Freeze", "freeze"))),
                            Group("MOTION", (K("Drift"), K("Drift Rate"), K("Width"))))),
            Page("OUTPUT", (Group("WET", (K("Low Cut"), K("High Cut"), K("Output"))),)),
            dice()),
           ("Mix", "Division", "Spread", "Feedback", "Shape", "Climb", "Damping", "Smear", "Drift", "Freeze",
            "Steps", "Seed", "Width", "Time", "Low Cut", "Output"),
           lone=Group("MIX", (K("Mix"),))),
)}

PREVIEW_VIZ = {"Viz Grains": 0.7, "Viz Pos": 0.42, "Viz Level": 0.62, "Viz Energy": 0.72, "Viz VU": 0.66,
               "Viz Sat": 0.45, **{f"Wave {k + 1}": 0.12 + 0.8 * abs(np.sin(0.9 + k * 0.41)) * np.exp(-k / 26)
                                   for k in range(32)}}
PREVIEW_TEXT = {"Row 1": "../", "Row 2": "Drums/", "Row 3": "Textures/", "Row 4": "Glass Pad C3",
                "Row 5": "Hype_Kick09", "Row 6": "Vox Chop 128", "Row 7": "Wind Loop", "File": "Glass Pad C3",
                "Status": "loaded 4.2 s", "Folder": "PeacockSSD/Samples/Pads"}

# --------------------------------------------------------------------------- params.json


@dataclass(frozen=True)
class P:
    index: int
    name: str
    kind: str
    choices: tuple
    default: float
    display: str

    automatable: bool = True

    @property
    def viz(self):
        """Written by the plugin for the screen (Viz meters, browser rows, waveform), never by a control."""
        return not self.automatable

    @property
    def handle(self):
        return f"Parameter {self.index}"


class Params:
    def __init__(self, path):
        data = json.loads(Path(path).read_text())
        self.path = path
        self.meta = data
        self.all = [P(p["index"], p["name"], p.get("kind") or "float",
                      tuple(p.get("choices") or (("Off", "On") if p.get("kind") == "bool" else ())),
                      float(p.get("default") or 0.0), str(p.get("display", "")), bool(p.get("automatable", True)))
                    for p in data["params"]]
        self.by_name = {p.name: p for p in self.all}

    def __getitem__(self, name):
        if name not in self.by_name:
            raise SystemExit(f"peacock_skin: {self.meta.get('name')}: no parameter named {name!r} in {self.path}.\n"
                             f"  Names: {', '.join(repr(p.name) for p in self.all)}")
        return self.by_name[name]


# --------------------------------------------------------------------------- layout


def column_rects(counts):
    return [(MARGIN + g * (COL_W + GAP), TOP, COL_W, HEAD_H + n * SLOT_H) for g, n in enumerate(counts)]


def panel_rect(ncols):
    x = MARGIN + ncols * (COL_W + GAP)
    return (x, TOP, TAB_W - MARGIN - x, TAB_H - 2 * TOP)


def grow(r, d):
    return (r[0] - d, r[1] - d, r[2] + 2 * d, r[3] + 2 * d)


def overlaps(a, b):
    return min(a[0] + a[2], b[0] + b[2]) > max(a[0], b[0]) and min(a[1] + a[3], b[1] + b[3]) > max(a[1], b[1])


def rect_str(r):
    return " ".join(str(int(round(v))) for v in r)


def slug(s):
    return re.sub(r"[^a-z0-9]+", "_", s.lower()).strip("_")


@dataclass
class Slot:
    ctl: Ctl
    p: P
    rect: tuple
    qlink: int


@dataclass
class PagePlan:
    page: Page
    slots: list
    headers: list               # (file, title, rect)
    qrects: list
    bg: str
    viz: tuple
    readouts: tuple
    fn: int                     # function key, 0-based
    sub: int                    # sub-tab on that key, 0-based


@dataclass
class Asset:
    file: str
    frames: int
    size: tuple                 # frame w, h in MPC pixels (render_strip scales them)
    draw: object                # () -> list of Canvas, at the current peacock_raster scale


@dataclass
class Plan:
    plugin: Plugin
    params: Params
    pages: list = field(default_factory=list)
    assets: dict = field(default_factory=dict)
    defs: dict = field(default_factory=dict)        # definition name -> a Ctl it draws

    def need(self, file, frames, size, draw):
        a = self.assets.get(file)
        if a is None:
            self.assets[file] = Asset(file, frames, tuple(int(v) for v in size), draw)
        elif (a.frames, a.size) != (frames, tuple(int(v) for v in size)):
            raise SystemExit(f"peacock_skin: {file} is used at two sizes: {a.frames}x{a.size} and {frames}x{size}")
        return file


def source_strips(params):
    """Plume's Source waveform frames from Content/Sources/<name>.wav (stand-ins when absent)."""
    out = []
    for i, choice in enumerate(params["Source"].choices):
        if choice == "File":     # drawn by the Wave columns over this frame
            out.append(("FILE", "", None))
            continue
        path = ROOT / "plugins" / "Plume" / "Content" / "Sources" / f"{choice.lower()}.wav"
        if not path.is_file():
            u = np.linspace(0, 1, 640, dtype=np.float32)
            out.append((choice.upper(), "STAND-IN", (0.5 + 0.3 * np.sin(2 * np.pi * (u * (1.3 + i * 0.4)))) * 0.9))
            continue
        with wave.open(str(path), "rb") as w:
            n, ch, sw, rate = w.getnframes(), w.getnchannels(), w.getsampwidth(), w.getframerate()
            raw = w.readframes(n)
        if sw != 2:
            raise SystemExit(f"peacock_skin: {path} is {8 * sw}-bit; the waveform reader expects 16-bit PCM")
        x = np.frombuffer(raw, "<i2").astype(np.float32).reshape(-1, ch).mean(1) / 32768
        cols = np.array_split(np.abs(x), 640)
        peak = np.array([c.max() for c in cols], np.float32)
        env = 0.94 * (peak / max(peak.max(), 1e-6)) ** 0.85
        out.append((choice.upper(), f"{n / rate:.1f} S  ·  MONO", env))
    return out


def plan(plugin, params):
    art = Art(plugin.name, plugin.tagline, plugin.spec, plugin.ramp, plugin.key)
    pl = Plan(plugin, params)
    scenes = {}

    def scene_for(name, panel):
        if (name, panel) not in scenes:
            if name == "plume":
                scenes[name, panel] = art.scene_plume(panel, source_strips(params))
            elif name in peacock_art.SCENES:
                scenes[name, panel] = peacock_art.SCENES[name](art, panel)
            else:
                scenes[name, panel] = getattr(art, "scene_" + name)(panel)
        return scenes[name, panel]

    for page, (fn, sub, subs) in zip(plugin.pages, fn_keys(plugin)):
        counts = tuple(len(g.ctls) for g in page.groups)
        cols = column_rects(counts)
        panel = panel_rect(len(counts))
        scene = scene_for(page.scene or plugin.scene, panel)
        groups = list(zip(page.groups, cols))
        slots, headers, qrects = [], [], []
        letter_x = COL_W - 20 - text_width("D", font("michroma", 12))   # Art.background's column letter
        room = letter_x - 12 - (HEADER_X + 4)                             # Art.header's text starts 4 px in
        for g, (group, (cx, cy, cw, ch)) in enumerate(groups):
            if text_width(group.title, font("michroma", 13), 4) > room:
                raise SystemExit(f"peacock_skin: {plugin.name}: {page.name}: column title {group.title!r} is wider "
                                 f"than the {room:.0f} px between the Q badge and the column letter")
            hdr = pl.need(f"hdr_{slug(group.title)}.png", 1, HEADER, lambda t=group.title: [art.header(t)])
            headers.append((hdr, group.title, (cx + HEADER_X, cy + 8, *HEADER)))
            qrects.append(grow((cx, cy, cw, ch), QPAD))
            for i, ctl in enumerate(group.ctls):
                slots.append(Slot(ctl, params[ctl.param], (cx, cy + HEAD_H + i * SLOT_H, COL_W, SLOT_H), 13 + g - 4 * i))
        if plugin.lone:
            if scene.lone is None:
                raise SystemExit(f"peacock_skin: {plugin.name}: the {plugin.scene} scene has no slot for {plugin.lone.title}")
            (ctl,) = plugin.lone.ctls
            rect = (*scene.lone, COL_W, SLOT_H)
            slots.append(Slot(ctl, params[ctl.param], rect, 13 + len(groups)))
            qrects.append(grow(rect, LONE_QPAD))
        wells = [grow((*scene.lone, COL_W, SLOT_H), 0)] if plugin.lone else []
        bg_key = "bg_" + (page.scene + "_" if page.scene else "") + "".join(map(str, counts)) + ".png"
        letters = "ABCD"
        pl.need(bg_key, 1, (TAB_W, TAB_H),
                lambda c=cols, n=counts, pn=panel, s=scene, w=wells:
                [art.background([(r, k, letters[i]) for i, (r, k) in enumerate(zip(c, n))], pn, s, w)])
        viz = scene.viz
        if subs > 1:
            dots = art.page_dots(panel, sub, subs)
            if any(overlaps(dots.rect, r) for r in qrects + [s.rect for s in slots] +
                   [v.rect for v in scene.viz + scene.readouts]):
                raise SystemExit(f"peacock_skin: {plugin.name}: {page.name}: the page dots at {dots.rect} overlap a "
                                 f"control, a Q-Link rectangle or a scene image; keep the wordmark row clear")
            viz += (dots,)
        for v in viz:
            pl.need(v.file, v.frames, v.rect[2:], lambda v=v: [v.draw(k) for k in range(v.frames)])
        for s in slots:
            c, p = s.ctl, s.p
            if c.kind in ("knob", "menu"):
                bip = c.bipolar
                pl.need("knob_bi.png" if bip else "knob_uni.png", KNOB_FRAMES, (KNOB, KNOB),
                        lambda b=bip: art.knob_strip(b))
            elif c.kind in ("toggle", "press"):
                for state in ("on", "off"):
                    pl.need(f"tgl_{slug(p.name)}_{state}.png", 1, (TOGGLE, TOGGLE),
                            lambda ic=c.icons[0], on=state == "on": [art.toggle(ic, on)])
            elif c.kind == "radio":
                w, _ = radio_geometry(len(p.choices))
                for ci, (icon, choice) in enumerate(zip(c.icons, p.choices)):
                    for state in ("on", "off"):
                        pl.need(radio_file(p, ci, state), 1, (w, RADIO_H),
                                lambda ic=icon, ch=choice, on=state == "on", w=w: [art.radio(ic, ch, on, w, RADIO_H)])
            if c.dormant:
                pl.need("seat_dormant.png", 1, (KNOB, KNOB), lambda: [art.dormant_seat()])
            pl.defs.setdefault(definition_name(c), c)
        pl.pages.append(PagePlan(page, slots, headers, qrects, bg_key, viz, scene.readouts, fn, sub))
    return pl


RADIO_H, RADIO_Y = 72, 50


def radio_geometry(n):
    gap = {2: 8, 3: 6, 4: 4}[n]
    w = (COL_W - 10 - gap * (n - 1)) // n
    return w, [5 + i * (w + gap) for i in range(n)]


def radio_file(p, ci, state):
    return f"rad_{slug(p.name)}_{slug(p.choices[ci])}_{state}.png"


def definition_name(c):
    """Knobs share three definitions; a control with its own text, images or actions has its own."""
    if c.kind in ("knob", "menu") and not (c.note or c.enter):
        return "knob" + ("Bi" if c.bipolar else "Uni") + ("Menu" if c.kind == "menu" else "")
    return f"{c.kind} {c.param}"


# --------------------------------------------------------------------------- spec checks

MAX_KEYS, MAX_SUBS, MAX_TABS = 6, 8, 32   # the Live II's function keys; the SDK's limits (ui-reference 3.5)


def fn_keys(plugin):
    """(function key, sub-tab, sub-tabs on that key), 0-based, for each page in order."""
    if plugin.pages[0].sub:
        raise SystemExit(f"peacock_skin: {plugin.name}: the first page, {plugin.pages[0].name}, cannot be a sub-tab")
    keys = []
    for page in plugin.pages:
        if page.sub:
            keys[-1].append(page.name)
        else:
            keys.append([page.name])
    if len(keys) > MAX_KEYS:
        raise SystemExit(f"peacock_skin: {plugin.name}: {len(keys)} function keys, the Live II has {MAX_KEYS}; "
                         f"put more pages on one key with sub=True")
    for k, names in enumerate(keys):
        if len(names) > MAX_SUBS:
            raise SystemExit(f"peacock_skin: {plugin.name}: function key {k + 1} holds {len(names)} sub-tabs "
                             f"({', '.join(names)}), at most {MAX_SUBS}")
    if len(plugin.pages) > MAX_TABS:
        raise SystemExit(f"peacock_skin: {plugin.name}: {len(plugin.pages)} pages, at most {MAX_TABS} tabs")
    return [(k, s, len(names)) for k, names in enumerate(keys) for s in range(len(names))]


def check_spec(plugin, params):
    seen = {}
    fn_keys(plugin)             # fails on a sub-tab first page and on the key and tab limits
    if len({page.name for page in plugin.pages}) != len(plugin.pages):
        raise SystemExit(f"peacock_skin: {plugin.name}: two pages share a name; previews are named by page")
    for page in plugin.pages:
        if len(page.name) > 8:
            raise SystemExit(f"peacock_skin: {plugin.name}: page name {page.name!r} is longer than 8 characters")
        for group in page.groups + ((plugin.lone,) if plugin.lone else ()):
            if not 1 <= len(group.ctls) <= 4:
                raise SystemExit(f"peacock_skin: {plugin.name}: group {group.title} has {len(group.ctls)} controls")
            for c in group.ctls:
                p = params[c.param]
                seen[p.name] = p
                if p.viz:
                    raise SystemExit(f"peacock_skin: {plugin.name}: {p.name} is a Viz parameter on a touch control")
                want = {"knob": ("float", "int"), "menu": ("choice",), "toggle": ("bool",), "radio": ("choice", "bool"),
                        "press": ("bool",)}
                if p.kind not in want[c.kind]:
                    raise SystemExit(f"peacock_skin: {plugin.name}: {p.name} is a {p.kind} parameter on a {c.kind}")
                if c.kind == "radio" and len(c.icons) != len(p.choices):
                    raise SystemExit(f"peacock_skin: {plugin.name}: {p.name} has {len(p.choices)} choices, "
                                     f"{len(c.icons)} icons")
                if c.enter and params[c.enter].kind != "bool":
                    raise SystemExit(f"peacock_skin: {plugin.name}: {p.name} pushes {c.enter}, which is not a bool")
                if c.when:
                    q = params[c.when[0]]
                    if q.kind != "bool" or c.when[1] not in q.choices:
                        raise SystemExit(f"peacock_skin: {plugin.name}: {p.name} visible when {c.when}: "
                                         f"that needs a bool parameter and one of its choices {q.choices}")
    missing = [p.name for p in params.all if not p.viz and p.name not in seen]
    if missing:
        raise SystemExit(f"peacock_skin: {plugin.name}: parameters not on any page: {', '.join(missing)}")
    prog = [params[n] for n in plugin.program]
    if len(prog) > 16 or len({p.index for p in prog}) != len(prog) or any(p.viz for p in prog):
        raise SystemExit(f"peacock_skin: {plugin.name}: Program Mode Q-Links must be at most 16 distinct non-Viz "
                         f"parameters")


# --------------------------------------------------------------------------- TUI.json and Q-Links.json


def label_data(ts: TextStyle, label_type, text=None):
    """gen_ui.label_data with our font style and case (same keys, same order)."""
    pairs = [("version", 1),
             ("textStyle", G.obj(("version", 1),
                                 ("font", G.obj(("version", 1), ("name", ts.family), ("style", ts.style),
                                                ("height", float(ts.height)))),
                                 ("colour", ts.colour), ("justification", ts.justification), ("case", ts.case))),
             ("type", label_type), ("handleName", "Data")]
    if text is not None:
        pairs.append(("text", text))
    return G.Obj(pairs)


def image_data(file, frames=None):
    if frames is None:
        return G.obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", file))
    return G.obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", file), ("numFrames", frames),
                 ("handleName", "Data"))


SLOT_FOCUS = (4, 3, COL_W - 8, SLOT_H - 6)
SLOT_KNOB = (8, 10, KNOB, KNOB)
SLOT_NAME = (134, 38, 122, 28)
SLOT_VALUE = (134, 66, 122, 42)
SLOT_RADIO_NAME = (16, 10, 230, 28)
NOTE_TS = TextStyle("Titillium Web", "Regular", 24, CAPTION)


def focus_child(key):
    data = G.obj(("version", 1), ("backgroundColour", "12" + key[2:]), ("outlineColour", "cc" + key[2:]),
                 ("backgroundInset", 4.0), ("outlineThickness", 2.0))
    return G.entry("focus", "Focus", data, rect_str(SLOT_FOCUS), "No", "Show", "WhenFocussed")


def name_value(radio=False, note=""):
    if radio:
        return [G.entry("name", "Label", label_data(NAME_TS, "Name"), rect_str(SLOT_RADIO_NAME), "No", "Show", "Always")]
    second = (G.entry("note", "Label", label_data(NOTE_TS, "Text", note), rect_str(SLOT_VALUE), "No", "Show", "Always")
              if note else
              G.entry("value", "Label", label_data(VALUE_TS, "Value"), rect_str(SLOT_VALUE), "No", "Show", "Always"))
    return [G.entry("name", "Label", label_data(NAME_TS, "Name"), rect_str(SLOT_NAME), "No", "Show", "Always"), second]


def actions(c, params, overlay, double_click=True):
    """The SDK's control actions; with c.enter the data-wheel push flips that bool instead of
    opening the overlay (Browse: turn the wheel to scroll, push it to open)."""
    acts = G.control_actions(overlay, double_click)
    if not c.enter:
        return acts
    handle = "Data" if c.enter == c.param else params[c.enter].handle
    return [a for a in acts if get(a, "onAction") != "Enter Pressed"] + [
        G.action("Enter Pressed", "Toggle Switch", handle, "")]


def build_definition(c, plugin, params):
    key = plugin.key
    if c.kind in ("knob", "menu"):
        overlay = "menu overlay" if c.kind == "menu" else ("knob overlay bipolar" if c.bipolar else "knob overlay")
        strip = "knob_bi.png" if c.bipolar else "knob_uni.png"
        children = [focus_child(key),
                    G.entry("knob", "Knob", G.knob_filmstrip_data(strip, KNOB_FRAMES), rect_str(SLOT_KNOB), "No",
                            "Show", "Always")] + name_value(note=c.note)
        return G.component_definition(actions(c, params, overlay), children, "00000000")
    p = params[c.param]
    if c.kind in ("toggle", "press"):
        s = slug(p.name)
        # A toggle is one button of one and flips. A press button is button 1 of a group of two,
        # so a tap always sets On; the plugin acts on it and sets it back to Off.
        group = 1 if c.kind == "toggle" else 2
        children = [focus_child(key)] + name_value(note=c.note) + [
            G.entry("toggle", "Button", G.button_data(f"tgl_{s}_on.png", f"tgl_{s}_off.png", 1, group),
                    rect_str(SLOT_KNOB), "No", "Show", "Always")]
        return G.component_definition(actions(c, params, "menu overlay", double_click=False), children, "00000000")
    w, xs = radio_geometry(len(p.choices))
    children = [focus_child(key)] + name_value(radio=True)
    for i, x in enumerate(xs):
        children.append(G.entry(f"seg {i}", "Button",
                                G.button_data(radio_file(p, i, "on"), radio_file(p, i, "off"), i, len(p.choices)),
                                rect_str((x, RADIO_Y, w, RADIO_H)), "No", "Show", "Always"))
    return G.component_definition(G.control_actions("menu overlay", double_click=False), children, "00000000")


def enabling(params, when, want):
    q = params[when[0]]
    idx = q.choices.index(when[1])
    return [f"IndexedEnabling/{idx if want else 1 - idx}/{len(q.choices)}/{q.handle}"]


def build_tab(pp, pl):
    params = pl.params
    children = []
    for file, title, rect in pp.headers:
        children.append(G.entry(f"header {title}", "Image", image_data(file), rect_str(rect), "No", "Show", "Always"))
    for v in pp.viz:
        when = enabling(params, v.when, want=True) if v.when else None
        if v.bind is None:
            children.append(G.entry(f"viz {v.file}", "Image", image_data(v.file), rect_str(v.rect), "No", "Show",
                                    "Always", invalidating=when))
        else:
            p = params[v.bind]
            children.append(G.entry(f"viz {p.name}", "Image", image_data(v.file, v.frames), rect_str(v.rect), "No",
                                    "Hide", "Always", remap=[("Data", p.handle)], invalidating=when))
    for r in pp.readouts:
        p = params[r.bind]
        children.append(G.entry(f"readout {p.name}", "Label", label_data(r.style, "Value"), rect_str(r.rect), "No",
                                "Hide", "Always", remap=[("Data", p.handle)],
                                invalidating=enabling(params, r.when, want=True) if r.when else None))
    for s in pp.slots:
        c = s.ctl
        if not c.dormant:
            continue
        x, y = s.rect[:2]
        off = enabling(params, c.when, want=False)
        # The MPC draws a fixed-text label only while its handle resolves to something valid
        # (measured: "Data" left unmapped or "Invalid" draws nothing), so the dormant labels
        # bind to the enabling handle itself. "Hide" then removes all three pieces while the
        # control is active.
        children.append(G.entry(f"{c.param} dormant seat", "Image", image_data("seat_dormant.png"),
                                rect_str((x + SLOT_KNOB[0], y + SLOT_KNOB[1], KNOB, KNOB)), "No", "Hide", "Always",
                                invalidating=off))
        children.append(G.entry(f"{c.param} dormant name", "Label", label_data(DORMANT_NAME_TS, "Text", c.param),
                                rect_str((x + SLOT_NAME[0], y + SLOT_NAME[1], *SLOT_NAME[2:])), "No", "Hide", "Always",
                                remap=[("Data", off[0])], invalidating=off))
        children.append(G.entry(f"{c.param} dormant note", "Label", label_data(DORMANT_NOTE_TS, "Text", c.dormant),
                                rect_str((x + SLOT_VALUE[0], y + SLOT_VALUE[1], *SLOT_VALUE[2:])), "No", "Hide",
                                "Always", remap=[("Data", off[0])], invalidating=off))
    for s in pp.slots:
        c = s.ctl
        children.append(G.entry(c.param, definition_name(c), G.obj(("version", 1), ("handleName", "Data")),
                                rect_str(s.rect), "Yes", "Hide", "Always", remap=[("Data", s.p.handle)],
                                invalidating=enabling(params, c.when, want=True) if c.when else None))
    root = G.component_definition([], children, NAVY_BOT, bg_image=pp.bg)
    return G.obj(("version", 1), ("tabName", pp.page.name), ("fnKeyIndex", pp.fn), ("fnKeySubIndex", pp.sub),
                 ("componentDefinition", root), ("qlinkBoundsData", [rect_str(r) for r in pp.qrects]))


def build_tui(pl):
    params = pl.params
    defs = [(name, build_definition(c, pl.plugin, params)) for name, c in sorted(pl.defs.items())]
    defs.append(("knob overlay", G.overlay_component("KnobOverlay", G.knob_overlay_data(False), NAVY_TOP)))
    defs.append(("knob overlay bipolar", G.overlay_component("KnobOverlay", G.knob_overlay_data(True), NAVY_TOP)))
    defs.append(("menu overlay", G.overlay_component("MenuOverlay", G.menu_overlay_data(), NAVY_TOP)))
    discrete = {}
    for pp in pl.pages:
        for s in pp.slots:
            for p in [s.p] + ([params[s.ctl.when[0]]] if s.ctl.when else []):
                if p.kind in ("choice", "bool"):
                    discrete[p.index] = p
        for v in pp.viz + pp.readouts:
            for name in filter(None, (v.bind, v.when[0] if v.when else None)):
                if params[name].kind in ("choice", "bool"):
                    discrete[params[name].index] = params[name]
        for s in pp.slots:
            if s.ctl.enter:
                discrete[params[s.ctl.enter].index] = params[s.ctl.enter]
    repl = [G.obj(("key", p.handle), ("value", list(p.choices))) for _, p in sorted(discrete.items())]
    tabs = [build_tab(pp, pl) for pp in pl.pages]
    page_data = G.obj(
        ("version", 1),
        ("componentDefinitions", G.obj(("version", 2), ("importFiles", []),
                                       ("localComponentDefinitions", [G.obj(("key", k), ("value", v)) for k, v in defs]))),
        ("replacementStrings", repl),
        ("info", G.obj(("version", 1), ("type", "CompleteDescription"))),
        ("tabs", tabs))
    return G.obj(("pageData", page_data))


def build_qlinks(pl):
    entries = []
    for pp in pl.pages:
        assigned = {s.qlink: s.p.index for s in pp.slots}
        qmap = G.Obj(("Q-Link %d" % q, assigned.get(q, -1)) for q in range(1, 17))
        entries.append(G.obj(("Tab", pp.fn + 1), ("SubTab", pp.sub + 1), ("Bank Direction", "Column"), ("Q-Links", qmap)))
    prog = [pl.params[n].index for n in pl.plugin.program]
    program = G.Obj(("Q-Link %d" % (q + 1), prog[q] if q < len(prog) else -1) for q in range(16))
    return G.obj(("version", 4),
                 ("info", G.obj(("version", 1), ("type", "CompleteDescription"))),
                 ("Screen Mode Q-Links", G.obj(("version", 4), ("map", entries))),
                 ("Program Mode Q-Links", program))


# --------------------------------------------------------------------------- writing


def render_strip(asset, scale=1.0):
    """The asset's film strip drawn at scale, frames stacked top to bottom (see the docstring)."""
    with scaled(scale):
        frames = asset.draw()
        w, h = (device_px(v) for v in asset.size)
        assert len(frames) == asset.frames, (asset.file, len(frames), asset.frames)
        assert all(cv.px.shape[:2] == (h, w) for cv in frames), (asset.file, (w, h), [cv.px.shape for cv in frames])
        arr = np.concatenate([np.asarray(cv.image()) for cv in frames], 0)
    return Image.fromarray(arr, "RGBA")


def write_skins(pl, out):
    out.mkdir(parents=True)
    for a in pl.assets.values():
        render_strip(a).save(out / a.file, optimize=True)
    (out / "TUI.json").write_text(G.dump_json(build_tui(pl)) + "\n", encoding="utf-8")
    (out / "Q-Links.json").write_text(G.dump_json(build_qlinks(pl)) + "\n", encoding="utf-8")


def swap_in(staged, target, name):
    """Replace target with staged by renames on one volume, so a build never copies half a skin."""
    old = STAGING / f"{name}.old"
    if old.exists():
        shutil.rmtree(old)
    if target.exists():
        shutil.move(target, old)   # a rename on one volume; a copy only for an --out elsewhere
    shutil.move(staged, target)
    if old.exists():
        shutil.rmtree(old)


# --------------------------------------------------------------------------- reading the files back like the MPC


def load_json_pairs(path):
    return json.loads(Path(path).read_text(), object_pairs_hook=G.Obj)


def get(o, k, default=None):
    for kk, v in o:
        if kk == k:
            return v
    return default


def parse_rect(s):
    return tuple(float(v) for v in str(s).split())


class Skin:
    """TUI.json and Q-Links.json as the MPC reads them."""

    def __init__(self, folder, params):
        self.dir = Path(folder)
        self.tui = load_json_pairs(self.dir / "TUI.json")
        self.qlinks = load_json_pairs(self.dir / "Q-Links.json")
        pd = get(self.tui, "pageData")
        self.defs = {get(e, "key"): get(e, "value") for e in get(get(pd, "componentDefinitions"), "localComponentDefinitions")}
        self.repl = {get(e, "key"): get(e, "value") for e in get(pd, "replacementStrings")}
        self.tabs = get(pd, "tabs")
        self.params = params
        self._img = {}

    def image(self, file):
        if file not in self._img:
            self._img[file] = Image.open(self.dir / file).convert("RGBA")
        return self._img[file]

    @staticmethod
    def resolve(h, remaps):
        for m in remaps:
            for pair in m:
                if get(pair, "key") == h:
                    h = get(pair, "value")
                    break
        return h

    def param_of(self, h, remaps):
        h = self.resolve(h, remaps)
        m = re.fullmatch(r"Parameter (\d+)", h)
        return int(m.group(1)) if m else None

    def walk(self, comp, ox, oy, remaps, visit, path=()):
        """Call visit(entry, type, data, abs_rect, remaps, path) for every child, depth first."""
        for e in get(comp, "componentsData"):
            cd = get(e, "componentData")
            b = get(e, "bounds")
            x, y, w, h = parse_rect(get(b, "bounds"))
            rm = [get(get(e, "handle remapping"), "map")] + remaps
            rect = (ox + x, oy + y, w, h)
            typ = get(cd, "type")
            visit(e, typ, get(cd, "data"), rect, rm, path)
            if typ in self.defs:
                self.walk(self.defs[typ], rect[0], rect[1], rm, visit, path + (get(cd, "name"),))


def step(v, n):
    return int(round(min(max(v, 0.0), 1.0) * (n - 1)))


def frame(img, n, v):
    fh = img.height // n
    k = step(v, n)
    return img.crop((0, k * fh, img.width, (k + 1) * fh))


def chrome(img, title, keys, active):
    """Neutral stand-in for the MPC's own header and function-key bar; keys: function key -> name."""
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, SCREEN_W, 56), fill=(40, 40, 42, 255))
    d.rectangle((0, 56, SCREEN_W, TAB_Y), fill=(28, 28, 30, 255))
    f, f2 = font("titillium:SemiBold", 22), font("titillium:Regular", 19)
    d.text((24, 36), "PROGRAM EDIT", font=f, fill=(200, 200, 204, 255), anchor="ls")
    for k in range(5):
        d.rounded_rectangle((980 + k * 56, 12, 1022 + k * 56, 44), 5, fill=(58, 58, 62, 255))
    d.text((24, 92), title, font=f2, fill=(150, 150, 156, 255), anchor="ls")
    d.rectangle((0, TAB_Y + TAB_H, SCREEN_W, SCREEN_H), fill=(24, 24, 26, 255))
    for k in range(6):
        name = keys.get(k, "")
        x0, on = 8 + k * 212, k == active
        d.rounded_rectangle((x0, TAB_Y + TAB_H + 8, x0 + 200, SCREEN_H - 8), 6,
                            fill=(70, 70, 74, 255) if on else (40, 40, 43, 255))
        d.text((x0 + 100, SCREEN_H - 23), name, font=f, fill=(235, 235, 238, 255) if on else (140, 140, 146, 255),
               anchor="ms")


def text_style(data):
    ts = get(data, "textStyle")
    fnt = get(ts, "font")
    return TextStyle(get(fnt, "name"), get(fnt, "style"), get(fnt, "height"), get(ts, "colour"),
                     get(ts, "justification"), get(ts, "case"))


def paint(skin, ti, values, focus_name, active_group, overflow):
    """Compose tab ti at 1280 x 800 from the skin files alone: images at native size, film-strip
    frame = round(value * (n - 1)), labels drawn by the host, focus ring on focus_name, the
    host's Q-Link rectangle and Q badge (the host's colours, simulated)."""
    params = skin.params
    tab = skin.tabs[ti]
    img = Image.new("RGBA", (SCREEN_W, SCREEN_H), (0, 0, 0, 255))
    keys = {}
    for t in skin.tabs:   # a key shows its first sub-tab's name; the active key, the sub-tab shown
        keys.setdefault(get(t, "fnKeyIndex"), get(t, "tabName"))
    keys[get(tab, "fnKeyIndex")] = get(tab, "tabName")
    chrome(img, f"Program 1  ·  {params.meta['name']}  ·  {params.meta['programs'][0]}", keys, get(tab, "fnKeyIndex"))
    root = get(tab, "componentDefinition")
    bgd = get(get(root, "backgroundData"), "unfocussed")
    img.alpha_composite(skin.image(get(bgd, "image")), (0, TAB_Y))
    by_index = {p.index: p for p in params.all}
    hidden = []

    def value(i):
        return values[i]

    def valid(e, rm):
        b = get(e, "bounds")
        for h in get(b, "additionalInvalidatingHandles") or []:
            m = re.fullmatch(r"IndexedEnabling/(\d+)/(\d+)/(.+)", h)
            i = skin.param_of(m.group(3), rm)
            if step(value(i), int(m.group(2))) != int(m.group(1)):
                return False
        return True

    def visit(e, typ, data, rect, rm, path):
        if any(p in hidden for p in path) or not valid(e, rm):
            hidden.append(get(get(e, "componentData"), "name") if typ in skin.defs else None)
            return
        when = get(get(e, "bounds"), "whenVisible")
        focussed = bool(path) and path[0] == focus_name
        if when == "WhenFocussed" and not focussed:
            return
        x, y, w, h = rect
        y += TAB_Y
        if typ == "Knob":
            i = skin.param_of(get(data, "handleName"), rm)
            img.alpha_composite(frame(skin.image(get(data, "filmStrip")), get(data, "numFrames"), value(i)), (int(x), int(y)))
        elif typ == "Image":
            im = skin.image(get(data, "image"))
            if get(data, "imageType") == "FilmStrip":
                im = frame(im, get(data, "numFrames"), value(skin.param_of(get(data, "handleName"), rm)))
            img.alpha_composite(im, (int(x), int(y)))
        elif typ == "Button":
            i = skin.param_of(get(data, "handleName"), rm)
            n = max(get(data, "numButtonsInGroup"), 2)
            im = skin.image(get(data, "onImage") if step(value(i), n) == get(data, "buttonId") else get(data, "offImage"))
            img.alpha_composite(im, (int(x + (w - im.width) / 2), int(y + (h - im.height) / 2)))
        elif typ == "Label":
            ts = text_style(data)
            kind = get(data, "type")
            if kind == "Text":
                text = get(data, "text")
                if skin.resolve(get(data, "handleName"), rm) in ("Data", "Invalid"):
                    overflow.append(f"text label {text!r} has no bound handle, so the MPC does not draw it")
            else:
                p = by_index[skin.param_of(get(data, "handleName"), rm)]
                choices = skin.repl.get(p.handle)
                text = (p.name if kind == "Name" else choices[step(value(p.index), len(choices))] if choices else
                        PREVIEW_TEXT.get(p.name, p.display))
            tw = draw_label(img, (x, y, w, h), text, ts)
            if tw > w:
                overflow.append(f"label {ts.cased(text)!r} is {tw:.0f} px wide in a {w:.0f} px box")
        elif typ == "Focus":
            inset = get(data, "backgroundInset")
            layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
            d = ImageDraw.Draw(layer)
            fill, outline = (tuple(int(c[i:i + 2], 16) for i in (2, 4, 6, 0)) for c in
                             (get(data, "backgroundColour"), get(data, "outlineColour")))
            d.rectangle((x + inset, y + inset, x + w - inset, y + h - inset), fill=fill)
            d.rectangle((x, y, x + w, y + h), outline=outline, width=int(get(data, "outlineThickness")))
            img.alpha_composite(layer)

    skin.walk(root, 0, 0, [], visit)
    qx, qy, qw, qh = parse_rect(get(tab, "qlinkBoundsData")[active_group])
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    d.rectangle((qx, qy + TAB_Y, qx + qw, qy + qh + TAB_Y), outline=(225, 225, 230, 210), width=2)
    d.rounded_rectangle((qx, qy + TAB_Y, qx + QBADGE - 1, qy + TAB_Y + QBADGE - 1), 7, fill=(58, 58, 60, 235))
    d.text((qx + QBADGE / 2, qy + TAB_Y + QBADGE / 2), "Q", font=font("grotesk:Bold", 22), fill=(240, 150, 40, 255),
           anchor="mm")
    img.alpha_composite(layer)
    return img


# --------------------------------------------------------------------------- checks on the written files


def decoded_mb(folder):
    total = 0
    for f in sorted(Path(folder).glob("*.png")):
        with Image.open(f) as im:
            total += im.width * im.height * 4
    return total / 2 ** 20


def check_skin(skin, pl):
    """Fail on anything the MPC would draw wrongly or that breaks the contract."""
    errors = []
    params = pl.params
    by_index = {p.index: p for p in params.all}
    referenced = set()
    for name, a in pl.assets.items():
        with Image.open(skin.dir / name) as im:
            if im.mode != "RGBA":
                errors.append(f"{name}: mode {im.mode}, expected RGBA")
            if im.height % a.frames or (im.width, im.height // a.frames) != a.size:
                errors.append(f"{name}: {im.size} does not hold {a.frames} frames of {a.size}")
            if im.height > MAX_STRIP_H:
                errors.append(f"{name}: {im.height} px tall, above the proven {MAX_STRIP_H}")

    def frame_size(file, frames=1):
        with Image.open(skin.dir / file) as im:
            return im.width, im.height // frames

    qmaps = {(get(e, "Tab"), get(e, "SubTab")): {v for _, v in get(e, "Q-Links")} - {-1}
             for e in get(get(skin.qlinks, "Screen Mode Q-Links"), "map")}
    for ti, tab in enumerate(skin.tabs):
        tname = get(tab, "tabName")
        root = get(tab, "componentDefinition")
        referenced.add(get(get(get(root, "backgroundData"), "unfocussed"), "image"))
        boxes, shown, knobs = [], set(), []

        def visit(e, typ, data, rect, rm, path):
            x, y, w, h = rect
            if typ in skin.defs and not path:
                i = skin.param_of("Data", rm)
                shown.add(i)
                if get(get(e, "bounds"), "acceptsHWFocus") == "Yes" and x + w > SIDEBAR_X:
                    errors.append(f"{tname}: touch control {by_index[i].name} reaches x {x + w:.0f} > {SIDEBAR_X}")
                if by_index[i].viz:
                    errors.append(f"{tname}: Viz parameter {by_index[i].name} on a touch control")
            if not path:
                boxes.append((get(get(e, "componentData"), "name"), (x, y, x + w, y + h)))
            for k in ("filmStrip", "image", "onImage", "offImage"):
                if get(data, k):
                    referenced.add(get(data, k))
            if typ == "Knob":
                knobs.append(rect)
                if frame_size(get(data, "filmStrip"), get(data, "numFrames")) != (w, h):
                    errors.append(f"{tname}: knob {get(data, 'filmStrip')} frame differs from bounds {rect}")
            elif typ == "Image":
                n = get(data, "numFrames") if get(data, "imageType") == "FilmStrip" else 1
                if frame_size(get(data, "image"), n) != (w, h):
                    errors.append(f"{tname}: image {get(data, 'image')} frame differs from bounds {rect}")
            elif typ == "Button":
                fw, fh = frame_size(get(data, "onImage"))
                if (fw, fh) != frame_size(get(data, "offImage")) or fw > w or fh > h:
                    errors.append(f"{tname}: button images do not fit {rect}")
            if typ in ("Knob", "Button", "Label") and path:
                i = skin.param_of(get(data, "handleName"), rm)
                if i is not None and by_index[i].viz:
                    errors.append(f"{tname}: Viz parameter {by_index[i].name} bound to a {typ}")

        skin.walk(root, 0, 0, [], visit)
        key = (get(tab, "fnKeyIndex") + 1, get(tab, "fnKeySubIndex") + 1)
        if qmaps.pop(key, None) != shown:
            errors.append(f"{tname}: Q-Links Tab {key[0]} SubTab {key[1]} does not turn exactly this page's controls")
        for r in get(tab, "qlinkBoundsData"):
            qx, qy, qw, qh = parse_rect(r)
            q = (qx, qy, qx + qw, qy + qh)
            for label, b in boxes:
                if label.startswith("header ") and overlaps((qx, qy, QBADGE, QBADGE), (b[0], b[1], b[2] - b[0], b[3] - b[1])):
                    errors.append(f"{tname}: the host's Q badge at the top-left of {r} covers {label}")
            for kx, ky, kw, kh in knobs:
                kcx, kcy = kx + kw / 2, ky + kh / 2
                dx, dy = max(qx - kcx, 0, kcx - qx - QBADGE), max(qy - kcy, 0, kcy - qy - QBADGE)
                if np.hypot(dx, dy) < kw / 2:
                    errors.append(f"{tname}: the host's Q badge at the top-left of {r} covers the knob at {kx:.0f} {ky:.0f}")
            inside = []
            for label, b in boxes:
                if min(q[2], b[2]) - max(q[0], b[0]) <= 0 or min(q[3], b[3]) - max(q[1], b[1]) <= 0:
                    continue
                if b[0] >= q[0] and b[1] >= q[1] and b[2] <= q[2] and b[3] <= q[3]:
                    inside.append(b)
                else:
                    errors.append(f"{tname}: Q-Link rectangle {r} cuts through {label}")
            gaps = (min(b[0] for b in inside) - q[0], min(b[1] for b in inside) - q[1],
                    q[2] - max(b[2] for b in inside), q[3] - max(b[3] for b in inside))
            if abs(gaps[0] - gaps[2]) > 12 or abs(gaps[1] - gaps[3]) > 12:
                errors.append(f"{tname}: Q-Link rectangle {r} sits unevenly round its controls {gaps}")
    if qmaps:
        errors.append(f"Q-Links entries (Tab, SubTab) {sorted(qmaps)} match no tab in TUI.json")
    viz_ix = {p.index for p in params.all if p.viz}
    for e in get(get(skin.qlinks, "Screen Mode Q-Links"), "map"):
        for k, v in get(e, "Q-Links"):
            if v in viz_ix:
                errors.append(f"Q-Links tab {get(e, 'Tab')}: {k} is a Viz parameter")
    for k, v in get(skin.qlinks, "Program Mode Q-Links"):
        if v in viz_ix:
            errors.append(f"Program Mode {k} is a Viz parameter")
    files = {f.name for f in skin.dir.glob("*.png")}
    if referenced != files:
        errors.append(f"images referenced but missing: {sorted(referenced - files)}; shipped but unused: "
                      f"{sorted(files - referenced)}")
    mb = decoded_mb(skin.dir)
    if mb > MEMORY_BUDGET_MB:
        errors.append(f"decoded images {mb:.1f} MiB > {MEMORY_BUDGET_MB} MiB budget")
    return errors, mb


def design_rows():
    """docs/DESIGN.md parameter tables: plugin -> name -> (kind, range text, unit)."""
    rows, current = {}, None
    for line in (ROOT / "docs" / "DESIGN.md").read_text().splitlines():
        m = re.match(r"^## (\w+) \(", line)
        if m:
            current = rows.setdefault(m.group(1), {})
            continue
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if current is not None and len(cells) == 7 and cells[0].isdigit():
            current[cells[2]] = (cells[3], cells[4], cells[6].split(" ")[0])
    return rows


def mimic(display, v, unit=""):
    """Format v the way the plugin formats its default display string (a lint estimate).
    shared/peacock/units.h shows ms from 1000 up as s and Hz from 1000 up as kHz."""
    if unit == "ms" and v >= 999.5:
        return f"{v / 1000:.2f} s"
    if unit == "Hz" and v >= 999.5 and "kHz" not in display:
        return f"{v / 1000:.1f} kHz"
    m = re.fullmatch(r"([+-]?)(\d+)(?:\.(\d+))?(.*)", display.strip())
    if not m:
        return display
    sign, _, dec, suffix = m.groups()
    if "kHz" in suffix:
        v /= 1000
    s = f"{abs(v):.{len(dec) if dec else 0}f}"
    return ("-" if v < 0 else "+" if sign == "+" else "") + s + suffix


def worst_case_labels(pl):
    """Text every label could show: names, every choice, range ends formatted like the default."""
    rows = design_rows().get(pl.plugin.name, {})
    problems = []
    for pp in pl.pages:
        for s in pp.slots:
            p, c = s.p, s.ctl
            box = SLOT_RADIO_NAME[2] if c.kind == "radio" else SLOT_NAME[2]
            texts = [(NAME_TS, p.name, box)]
            if c.note:
                texts.append((NOTE_TS, c.note, SLOT_VALUE[2]))
            elif c.kind in ("knob", "menu", "toggle"):
                vals = list(p.choices) or [p.display]
                kind, rng, unit = rows.get(p.name, ("", "", ""))
                m = re.fullmatch(r"(-?[\d.]+)\.\.(-?[\d.]+)", rng)
                if m and not p.choices:
                    vals += [mimic(p.display, float(m.group(1)), unit), mimic(p.display, float(m.group(2)), unit)]
                texts += [(VALUE_TS, t, SLOT_VALUE[2]) for t in vals]
            if c.dormant:
                texts += [(DORMANT_NAME_TS, c.param, SLOT_NAME[2]), (DORMANT_NOTE_TS, c.dormant, SLOT_VALUE[2])]
            for ts, t, w in texts:
                if ts.width(t) > w:
                    problems.append(f"{pp.page.name}: {ts.cased(t)!r} needs {ts.width(t):.0f} px, box {w} px")
        for r in pp.readouts:
            for t in r.worst:
                if r.style.width(t) > r.rect[2]:
                    problems.append(f"{pp.page.name}: {r.bind} {t!r} needs {r.style.width(t):.0f} px, "
                                    f"box {r.rect[2]} px")
    return problems


# --------------------------------------------------------------------------- previews


def preview_values(params, alt=False):
    vals = {p.index: p.default for p in params.all}
    for p in params.all:
        if p.viz:
            vals[p.index] = PREVIEW_VIZ.get(p.name, peacock_art.PREVIEW_VIZ.get(p.name, 0.6)) * (1.25 if alt else 1.0)
        elif alt and p.kind == "bool":
            vals[p.index] = 1.0 - round(p.default)
        elif alt and p.kind == "choice" and len(p.choices) > 1:
            vals[p.index] = (step(p.default, len(p.choices)) + 1) % len(p.choices) / (len(p.choices) - 1)
    return {k: min(v, 1.0) for k, v in vals.items()}


def write_previews(skin, pl, out):
    overflow = []
    (out / "alt").mkdir(parents=True, exist_ok=True)
    for ti, pp in enumerate(pl.pages):
        focus = pp.slots[0].ctl.param
        for alt, folder in ((False, out), (True, out / "alt")):
            img = paint(skin, ti, preview_values(pl.params, alt), focus, 0, overflow)
            img.convert("RGB").save(folder / f"{pl.plugin.name}-{pp.page.name}.png", optimize=True)
    return sorted(set(overflow))


# --------------------------------------------------------------------------- SDK validator on a copy


def validate_copy(name, skins, params_path):
    # the SDK names the build folder by plugin.json, which may differ from the folder
    title = json.loads((ROOT / "plugins" / name / "plugin.json").read_text(encoding="utf-8"))["name"]
    built = ROOT / "plugins" / name / "build" / f"Peacock - VST - {title}"
    if not (built / "plugin.json").is_file():
        return f"no build folder at {built}; validator not run"
    with tempfile.TemporaryDirectory() as tmp:
        dst = Path(tmp) / built.name
        shutil.copytree(built, dst, ignore=shutil.ignore_patterns("Plugin Skins"))
        shutil.copytree(skins, dst / "Plugin Skins")
        r = subprocess.run([sys.executable, "-I", str(SDK_TOOLS / "validate.py"), str(dst), "--params", str(params_path)],
                           capture_output=True, text=True)
    lines = r.stdout.strip().splitlines()
    bad = [ln for ln in lines if ln.startswith(("ERROR", "WARN"))]
    return "\n".join(bad + lines[-1:])


# --------------------------------------------------------------------------- main


def run(name, params_path, validate, target, previews):
    plugin = PLUGINS[name]
    params = Params(params_path)
    check_spec(plugin, params)
    pl = plan(plugin, params)
    lint = worst_case_labels(pl)
    STAGING.mkdir(exist_ok=True)
    staged = STAGING / name
    if staged.exists():
        shutil.rmtree(staged)
    write_skins(pl, staged)
    skin = Skin(staged, params)
    errors, mb = check_skin(skin, pl)
    overflow = write_previews(skin, pl, previews)
    errors += overflow + lint
    if errors:
        print(f"{name}: skin NOT installed, {len(errors)} problem(s):\n  " + "\n  ".join(errors))
        return False
    target.parent.mkdir(parents=True, exist_ok=True)
    swap_in(staged, target, name)
    groups = "; ".join(f"{pp.page.name} " + " ".join(f"[{', '.join(c.param for c in g.ctls)}]" for g in pp.page.groups)
                       for pp in pl.pages)
    if plugin.lone:
        groups += f"; every page [{plugin.lone.ctls[0].param}] in the panel"
    print(f"{name}: {target} ({len(pl.assets)} images, {mb:.1f} MiB decoded, params "
          f"{Path(params_path).resolve()})\n  {groups}")
    if validate:
        print("  validate.py: " + validate_copy(name, target, params_path).replace("\n", "\n    "))
    return True


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("plugins", nargs="*", default=list(PLUGINS), help="plugin names (default: all of them)")
    ap.add_argument("--params", action="append", default=[], metavar="NAME=PATH",
                    help="use this params.json instead of plugins/NAME/build/params.json")
    ap.add_argument("--validate", action="store_true", help="run validate.py on a copy of each built plugin folder")
    ap.add_argument("--out", metavar="DIR", help="write skins to DIR/NAME and previews to DIR/previews "
                    "(required with --params, so stand-in skins never reach a plugin folder)")
    args = ap.parse_args(argv)
    overrides = dict(a.split("=", 1) for a in args.params)
    if overrides and not args.out:
        raise SystemExit("peacock_skin: --params needs --out; a skin built from stand-in params must not be "
                         "installed where build.py would copy it")
    ok = True
    for name in args.plugins:
        if name not in PLUGINS:
            raise SystemExit(f"peacock_skin: unknown plugin {name}; choose from {', '.join(PLUGINS)}")
        path = Path(overrides.get(name, ROOT / "plugins" / name / "build" / "params.json"))
        if not path.is_file():
            print(f"{name}: no params.json at {path}; skipped (pass --params {name}=<file>)")
            ok = False
            continue
        target = Path(args.out).resolve() / name if args.out else ROOT / "plugins" / name / "skins"
        previews = Path(args.out).resolve() / "previews" if args.out else PREVIEWS
        ok = run(name, path, args.validate, target, previews) and ok
    try:
        if STAGING.is_dir() and not any(STAGING.iterdir()):
            STAGING.rmdir()
    except OSError:   # another run is staging a skin right now
        pass
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
