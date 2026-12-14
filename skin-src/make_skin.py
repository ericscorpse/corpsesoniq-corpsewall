#!/usr/bin/env python3
"""Builds Corpsewall's MPC skin: skins/TUI.json, skins/Q-Links.json and every PNG.

The plate, the knob, the two rocker states and the stomp are Eric's, generated with Gemini.
The film strips are made from them here: the knob by rotating the single source image, the
rocker by stacking its two states, the stomp by cutting its JPEG to a circle and scaling it
up. The lamps are drawn from scratch, and so is every caption - the plate arrives blank.

The JSON machinery is the same as the Corpsecoil and EPS16 Plus skins', which is the part
worth recycling: custom component definitions, the data block that is fatal to omit, the knob
overlay copied verbatim from a skin known to load on hardware, and a bounds check that catches
a frame-size mismatch before it reaches the device.
"""

import json
import math
import os

from PIL import Image, ImageDraw, ImageFilter, ImageFont

import layout

HERE = os.path.dirname(os.path.abspath(__file__))
ART = os.path.join(HERE, "art")
OUT = os.path.join(os.path.dirname(HERE), "skins")

W, H = layout.W, layout.H
P = json.load(open(os.path.join(os.path.dirname(HERE), "build", "params.json")))
if isinstance(P, dict):
    P = P.get("params", P)
BYNAME = {p["name"]: p for p in P}

SS = 4
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"

# Silkscreen white on the blue plate, and the red of the jewels.
SILK = (233, 238, 244)
INK = (8, 16, 28)
JEWEL = (236, 46, 38)
JEWEL_DIM = (46, 14, 13)


def idx(name):
    if name not in BYNAME:
        raise SystemExit("layout names a parameter the plugin does not have: %r" % name)
    return BYNAME[name]["index"]


def steps(name):
    p = BYNAME.get(name)
    ch = p.get("choices") if p else None
    return list(ch) if ch else None


# ------------------------------------------------------------------ JSON machinery
def obj(*pairs):
    return dict(pairs)


def bounds(rect, focus="No", show="Show", when="Always"):
    return obj(("version", 1), ("acceptsHWFocus", focus), ("showWhenDataModelInvalid", show),
               ("whenVisible", when), ("boundsType", "Absolute"),
               ("bounds", "%d %d %d %d" % tuple(int(v) for v in rect)))


def entry(name, typ, data, rect, focus="No", when="Always"):
    return obj(("version", 2),
               ("componentData", obj(("version", 1), ("name", name), ("type", typ), ("data", data))),
               ("handle remapping", obj(("version", 1), ("map", []))),
               ("bounds", bounds(rect, focus, "Show", when)))


def action(on, handler, extra=""):
    return obj(("version", 1), ("onAction", on), ("handler", handler),
               ("handleName", "Data"), ("additionalData", extra))


def focus_entry(w, h):
    # Outline only. A translucent fill reads as a control being held down.
    return entry("focus", "Focus",
                 obj(("version", 1), ("backgroundColour", "00000000"), ("outlineColour", "ffd04030"),
                     ("backgroundInset", 2.0), ("outlineThickness", 2.0)),
                 (0, 0, w, h), when="WhenFocussed")


def component(actions, children, colour="0"):
    return obj(("version", 2), ("actions", actions),
               ("backgroundData", obj(("version", 1),
                                      ("focussed", obj(("version", 1), ("colour", colour), ("image", ""))),
                                      ("unfocussed", obj(("version", 1), ("colour", colour), ("image", ""))))),
               ("ignoreMousePresses", False), ("disableCoarseDataWheel", False),
               ("componentsData", children))


DEFS = {}


def use(name, make):
    if name not in DEFS:
        DEFS[name] = make()
    return name


def slot(param, comp, rect, focus="Yes"):
    """An instance of a custom component, bound to one parameter.

    The data block is the part that is easy to leave out and fatal to leave out: without it
    the whole TUI.json fails to parse and the plugin opens to a blank screen."""
    return obj(("version", 2),
               ("componentData", obj(("version", 1), ("name", param), ("type", comp),
                                     ("data", obj(("version", 1), ("handleName", "Data"))))),
               ("handle remapping", obj(("version", 1),
                                        ("map", [obj(("key", "Data"),
                                                     ("value", "Parameter %d" % idx(param)))]))),
               ("bounds", bounds(rect, focus)))


def strip_entry(param, image, frames, rect):
    """A film strip stepped by a parameter, with no input of its own - a readout, not a
    control. Used for everything inside the OLED."""
    return entry("s", "Image",
                 obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"),
                     ("image", image), ("numFrames", frames),
                     ("handleName", "Parameter %d" % idx(param))),
                 rect)


# ------------------------------------------------------------------ the control kinds
def knob_comp(size):
    return use("knob_%d" % size, lambda: component(
        [action("Mouse Down", "Q-Link"),
         action("Double Click", "Show Overlay", "knob overlay")],
        [focus_entry(size, size),
         entry("k", "Knob", obj(("version", 2), ("knobType", "FilmStrip"),
                                ("filmStrip", "knob.png"), ("numFrames", layout.KNOB_FRAMES),
                                ("invert", False), ("handleName", "Data")),
               (0, 0, size, size))]))


def stomp_comp(w, h):
    """The footswitch. A button group of one flips the parameter between its ends, which is
    what a latching stomp does."""
    return use("stomp_%dx%d" % (w, h), lambda: component(
        [action("Mouse Down", "Q-Link")],
        [focus_entry(w, h),
         entry("cap", "Image",
               obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"),
                   ("image", "stomp.png"), ("numFrames", 2), ("handleName", "Data")),
               (0, 0, w, h)),
         entry("hit", "Button",
               obj(("version", 2), ("onImage", "clear_%dx%d.png" % (w, h)),
                   ("offImage", "clear_%dx%d.png" % (w, h)),
                   ("buttonId", 1), ("numButtonsInGroup", 1), ("handleName", "Data"),
                   ("gestureBehaviour", "Instant")),
               (0, 0, w, h))]))


def key_comp(w, h):
    """A rocker switch. A button group of one flips the parameter between its ends, which is
    what a two-position switch does; a group of two would set rather than toggle."""
    return use("key_%dx%d" % (w, h), lambda: component(
        [action("Mouse Down", "Q-Link")],
        [focus_entry(w, h),
         entry("rocker", "Image",
               obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"),
                   ("image", "key.png"), ("numFrames", 2), ("handleName", "Data")),
               (0, 0, w, h)),
         entry("hit", "Button",
               obj(("version", 2), ("onImage", "clear_%dx%d.png" % (w, h)),
                   ("offImage", "clear_%dx%d.png" % (w, h)),
                   ("buttonId", 1), ("numButtonsInGroup", 1), ("handleName", "Data"),
                   ("gestureBehaviour", "Instant")),
               (0, 0, w, h))]))


# The knob overlay, copied verbatim from a skin known to load on hardware. It is a raw string
# and not a dict for one reason: the data block carries the key "version" twice, adjacent and
# first, and json.dumps cannot write a duplicate key. The firmware reads these positionally -
# scattering the two versions and omitting "actions" is what made Corpsecoil 1.2.0 open to a
# blank screen, because a definition the parser rejects takes the whole TUI.json down with it.
KNOB_OVERLAY = (
    '{"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": {"version": 1,'
    ' "colour": "0", "image": ""}, "unfocussed": {"version": 1, "colour": "0", "image": ""}},'
    ' "ignoreMousePresses": true, "disableCoarseDataWheel": false, "componentsData":'
    ' [{"version": 2, "componentData": {"version": 1, "name": "overlay", "type":'
    ' "KnobOverlay", "data": {"version": 2, "version": 1, "actions": [{"version": 1,'
    ' "onAction": "Focus Lost", "handler": "Focus Lost", "handleName": "Focus Lost",'
    ' "additionalData": ""}], "overlayType": "Knob With Header", "scaleType": "Linear",'
    ' "polarityType": "Unipolar", "showMinusSign": true, "handleName": "Data"}}, "handle'
    ' remapping": {"version": 1, "map": []}, "bounds": {"version": 1, "acceptsHWFocus": "Yes",'
    ' "showWhenDataModelInvalid": "Show", "whenVisible": "Always", "boundsType": "Absolute",'
    ' "bounds": "0 0 1280 800"}}]}'
)

CLEARS = {}


def tab_entries(tab):
    out = [entry("bg", "Image",
                 obj(("version", 2), ("imageType", "Regular"), ("colour", "0"),
                     ("image", "bg.png")),
                 (0, 0, W, H))]
    for kind, p, x, y, w, h in layout.components():
        if kind == "knob":
            out.append(slot(p, knob_comp(w), (x, y, w, h)))
        elif kind == "key":
            CLEARS[(w, h)] = True
            out.append(slot(p, key_comp(w, h), (x, y, w, h)))
        elif kind == "lamp":
            out.append(strip_entry(p, "lamp.png", layout.LAMP_FRAMES, (x, y, w, h)))
        elif kind == "lamp2":
            out.append(strip_entry(p, "lamp2.png", 2, (x, y, w, h)))
        elif kind == "stomp":
            CLEARS[(w, h)] = True
            out.append(slot(p, stomp_comp(w, h), (x, y, w, h)))
        else:
            raise SystemExit("unknown control kind %r" % kind)
    return out


def write_tui():
    tabs = []
    for tab in layout.TABS:
        root = component([], tab_entries(tab), colour="ff0d0a09")
        tabs.append(obj(("version", 1), ("tabName", tab["name"]), ("fnKeyIndex", tab["fn"]),
                        ("fnKeySubIndex", 0), ("componentDefinition", root),
                        ("qlinkBoundsData", ["%d %d %d %d" % r for r, _ in tab["banks"]])))
    defs = [obj(("key", k), ("value", v)) for k, v in DEFS.items()]
    defs += [obj(("key", "knob overlay"), ("value", "@@KNOB@@"))]
    repl = []
    for p in P:
        st = steps(p["name"])
        if st:
            repl.append(obj(("key", "Parameter %d" % p["index"]), ("value", st)))
    page = obj(("pageData", obj(("version", 1),
                                ("componentDefinitions", obj(("version", 2), ("importFiles", []),
                                                             ("localComponentDefinitions", defs))),
                                ("replacementStrings", repl),
                                ("info", obj(("version", 1), ("type", "CompleteDescription"))),
                                ("tabs", tabs))))
    s = json.dumps(page, indent=1)
    assert s.count('"@@KNOB@@"') == 1
    s = s.replace('"@@KNOB@@"', KNOB_OVERLAY)
    open(os.path.join(OUT, "TUI.json"), "w").write(s + "\n")


def write_qlinks():
    """Sixteen knobs as four groups of four; the MPC highlights the group whose control you
    last touched. A slot left at -1 is a knob that does nothing."""
    maps = []
    for tab in layout.TABS:
        q = {n: -1 for n in range(1, 17)}
        for col, (_, names) in enumerate(tab["banks"]):
            for r, name in enumerate(names):
                if name:
                    q[13 + col - 4 * r] = idx(name)
        maps.append(obj(("Tab", tab["fn"] + 1), ("SubTab", 1), ("Bank Direction", "Column"),
                        ("Q-Links", obj(*[("Q-Link %d" % n, q[n]) for n in range(1, 17)]))))
    prog = [n for _, names in layout.TABS[0]["banks"] for n in names if n]
    pq = {n: -1 for n in range(1, 17)}
    for i, name in enumerate(prog[:16]):
        pq[13 + (i // 4) - 4 * (i % 4)] = idx(name)
    doc = obj(("version", 4), ("info", obj(("version", 1), ("type", "CompleteDescription"))),
              ("Screen Mode Q-Links", obj(("version", 4), ("map", maps))),
              ("Program Mode Q-Links", obj(*[("Q-Link %d" % n, pq[n]) for n in range(1, 17)])))
    json.dump(doc, open(os.path.join(OUT, "Q-Links.json"), "w"), indent=1)


# ------------------------------------------------------------------ the images
def knob_strip(path):
    """The knob, swept across KNOB_SWEEP degrees. The whole thing turns.

    The scale is the horseshoe of ticks painted on the plate; the knob carries only its
    pointer dot. Frame 0 points at the low end of the horseshoe, the last frame at the high
    end, and each frame is the source rotated from where its dot already points
    (KNOB_REST), so the art is never redrawn, only turned and scaled."""
    size = layout.KNOB
    ss = 4
    src = Image.open(os.path.join(ART, "knob_src.png")).convert("RGBA")
    big = src.resize((size * ss, size * ss), Image.LANCZOS)
    n = layout.KNOB_FRAMES
    strip = Image.new("RGBA", (size, size * n), (0, 0, 0, 0))
    for f in range(n):
        target = -layout.KNOB_SWEEP / 2.0 + layout.KNOB_SWEEP * f / (n - 1.0)
        # PIL turns anticlockwise for a positive angle; the dial is read clockwise.
        rot = big.rotate(layout.KNOB_REST - target, resample=Image.BICUBIC,
                         center=(size * ss / 2, size * ss / 2))
        strip.paste(rot.resize((size, size), Image.LANCZOS), (0, f * size))
    strip.save(path)


def key_strip(path):
    """The rocker: OFF first, so frame 0 matches the parameter's 0."""
    size = layout.KEY
    off = Image.open(os.path.join(ART, "key_off.png")).convert("RGBA").resize((size, size), Image.LANCZOS)
    on = Image.open(os.path.join(ART, "key_on.png")).convert("RGBA").resize((size, size), Image.LANCZOS)
    strip = Image.new("RGBA", (size, size * 2), (0, 0, 0, 0))
    strip.paste(off, (0, 0))
    strip.paste(on, (0, size))
    strip.save(path)


def lamp_strip(path, size, frames):
    """The jewel, dark to lit, by blending Eric's two states.

    Drawn from his art rather than from scratch: the panel is a photograph of a thing and a
    procedural LED next to it would read as a sticker."""
    dark = Image.open(os.path.join(ART, "lamp_dark.png")).convert("RGBA").resize((size, size), Image.LANCZOS)
    lit = Image.open(os.path.join(ART, "lamp_lit.png")).convert("RGBA").resize((size, size), Image.LANCZOS)
    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    for f in range(frames):
        t = 0.0 if frames < 2 else f / (frames - 1.0)
        # A floor on the lit frames, as on Corpseplicator: the trigger lamp is a 0..32 ramp
        # and a linear blend leaves the low frames looking broken next to a static indicator.
        if frames > 2 and f > 0:
            t = 0.55 + 0.45 * (((f - 1) / (frames - 2.0)) ** 0.65)
        strip.paste(Image.blend(dark, lit, t), (0, f * size))
    strip.save(path)


def stomp_strip(path, size):
    """The footswitch: Eric's OFF state first, so frame 0 matches BYPASS, then ON.

    1.1.0 used one image for both frames on the theory that a latching stomp looks the same
    either way. On hardware that meant pressing it showed nothing at all, so he drew the two
    states."""
    def load(name):
        im = Image.open(os.path.join(ART, name)).convert("RGBA")
        return im if im.size == (size, size) else im.resize((size, size), Image.LANCZOS)
    strip = Image.new("RGBA", (size, size * 2), (0, 0, 0, 0))
    strip.paste(load("stomp_off.png"), (0, 0))
    strip.paste(load("stomp_on.png"), (0, size))
    strip.save(path)


def clear_png(path, w, h):
    Image.new("RGBA", (w, h), (0, 0, 0, 0)).save(path)


def background():
    """The plate.

    If art/plate.png is there it is used exactly as it arrives, captions and all, the way
    Corpseplicator uses its factory plate - that is the hand-off point for Eric's artwork.
    Until then this draws a plain one with the captions on, so the thing can be built, heard
    and carried to the device before any art exists.
    """
    custom = os.path.join(ART, "plate.png")
    if os.path.exists(custom):
        plate = Image.open(custom).convert("RGBA")
        if plate.size != (W, H):
            raise SystemExit("plate.png is %dx%d, the screen is %dx%d"
                             % (plate.width, plate.height, W, H))
        return plate

    plate = Image.new("RGBA", (W, H), (9, 10, 12, 255))
    d = ImageDraw.Draw(plate)
    px, py, pw, ph = layout.PLATE
    # A plain brushed slab, dark enough that white lettering sits on it cleanly.
    for y in range(py, py + ph):
        t = (y - py) / float(ph - 1)
        v = int(44 - 16 * t)
        d.line([(px, y), (px + pw, y)], fill=(v, v + 1, v + 3, 255))
    d.rectangle([px, py, px + pw, py + ph], outline=(96, 100, 106, 255), width=2)

    cap = ImageFont.truetype(FONT, 17)
    name = ImageFont.truetype(FONT, 27)
    sub = ImageFont.truetype(FONT, 13)

    def centred(cx, y, text, font, fill=(233, 238, 244)):
        box = d.textbbox((0, 0), text, font=font)
        x = cx - (box[2] - box[0]) / 2
        d.text((x + 1, y + 1), text, font=font, fill=(8, 9, 11))
        d.text((x, y), text, font=font, fill=fill)

    centred(layout.PLATE_CX, layout.TITLE_Y, "CORPSEWALL", name)
    centred(layout.PLATE_CX, layout.TITLE_Y + 30, "O N E   T A K E ,   F O U R   P L A Y E R S",
            sub, (150, 156, 164))
    for k, (_p, text) in enumerate(layout.KNOBS):
        centred(layout.knob_x(k), layout.CAP_KNOB_CY - 10, text, cap)
    for _p, text, cx in layout.KEYS:
        centred(cx, layout.CAP_KEY_CY - 10, text, cap)
    return plate


def check_bounds():
    """Every film strip entry's bounds must equal its frame size. The firmware does not
    rescale, so a mismatch puts the picture somewhere other than where it was meant to go."""
    frames = {"knob": ("knob.png", layout.KNOB_FRAMES), "key": ("key.png", 2),
              "lamp": ("lamp.png", layout.LAMP_FRAMES), "lamp2": ("lamp2.png", 2),
              "stomp": ("stomp.png", 2)}
    bad = []
    px, py, pw, ph = layout.PLATE
    for kind, p, x, y, w, h in layout.components():
        name, n = frames[kind]
        im = Image.open(os.path.join(OUT, name))
        if (im.width, im.height // n) != (w, h):
            bad.append("%s frame %dx%d but %s bounds %dx%d"
                       % (name, im.width, im.height // n, p, w, h))
        if x < 0 or y < 0 or x + w > W or y + h > H:
            bad.append("%s %s runs off the screen" % (kind, p))
        # Everything belongs on the plate. A control half on the enclosure rim is exactly the
        # sort of thing a preview makes look deliberate.
        if x < px or y < py or x + w > px + pw or y + h > py + ph:
            bad.append("%s %s is off the plate" % (kind, p))
    bg = Image.open(os.path.join(OUT, "bg.png"))
    if bg.size != (W, H):
        bad.append("background is %dx%d, the screen is %dx%d" % (bg.width, bg.height, W, H))
    if bad:
        raise SystemExit("bounds check failed:\n  " + "\n  ".join(dict.fromkeys(bad)))


def main():
    os.makedirs(OUT, exist_ok=True)
    for f in os.listdir(OUT):
        if f.endswith(".png"):
            os.remove(os.path.join(OUT, f))

    background().save(os.path.join(OUT, "bg.png"))
    knob_strip(os.path.join(OUT, "knob.png"))
    key_strip(os.path.join(OUT, "key.png"))
    lamp_strip(os.path.join(OUT, "lamp.png"), layout.LAMP, layout.LAMP_FRAMES)
    lamp_strip(os.path.join(OUT, "lamp2.png"), layout.LAMP, 2)
    stomp_strip(os.path.join(OUT, "stomp.png"), layout.STOMP)

    write_tui()
    for (w, h) in sorted(CLEARS):
        clear_png(os.path.join(OUT, "clear_%dx%d.png" % (w, h)), w, h)
    write_qlinks()
    check_bounds()

    n = len([f for f in os.listdir(OUT) if f.endswith(".png")])
    size = sum(os.path.getsize(os.path.join(OUT, f)) for f in os.listdir(OUT))
    print("skin written: %d images, %.1f MB, %d components"
          % (n, size / 1e6, len(layout.components()) + 1))


if __name__ == "__main__":
    main()
