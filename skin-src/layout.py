# Where everything sits on the Corpsewall panel.
#
# These are not chosen numbers. Eric laid the panel out in his artwork and the positions here
# were measured off it: the control layer was thresholded, its blobs found, and each centre and
# size read back. So if the art moves, re-measure rather than nudging these by eye.
#
# Re-measured 2026-12-14 from Eric's re-export of wall_panel_bling.png (1280x628, the screen
# size): the plate now runs to the jacks, so every position moved by a few pixels.

W, H = 1280, 628

# The enclosure, for the off-the-plate check. Read off the background layer's content bounds.
PLATE = (128, 18, 1026, 589)
PLATE_CX = 640

# ---- the knobs ---------------------------------------------------------------------------
# Five across, centres at x 318.5 + 161 k, y 224.5, found by fitting circles to the small ring
# in the middle of each horseshoe.
#
# Eric's knob is a single black fluted knob with a pointer dot, and it sits INSIDE the
# horseshoe of ticks painted on the plate, not over it: the tick band starts 43 px from the
# centre, so the knob is 83 px across. At its native 128 px it would cover the scale it is
# meant to be read against. The horseshoe runs from -150 to +150 degrees; the pointer sweeps
# -145 to +145 so it stops on the end ticks rather than past them.
KNOB = 83
KNOB_FRAMES = 101
KNOB_SWEEP = 290.0          # degrees, clockwise, centred on 12 o'clock
KNOB_REST = -154.0          # where the dot points in knob_src.png, clockwise from 12 o'clock
KNOB_Y = 224.5
KNOB_X = (318.5, 479.5, 640.5, 801.5, 962.5)

KNOBS = (("Spread", "SPREAD"), ("Drift", "DRIFT"), ("Attack", "ATTACK"),
         ("Tone", "TONE"), ("Mix", "MIX"))

# ---- the rockers -------------------------------------------------------------------------
KEY = 76
KEY_Y = 342
KEYS = (("Voices", "FOUR", 550), ("Mono", "MONO", 731))

# ---- the lamps ---------------------------------------------------------------------------
# Three jewels, wider apart than the rockers: two sit on the towers and one in the breach.
# The middle one is driven by the plugin and flashes on each detected pick, so SENSE can be
# set by eye. It is dark when bypassed, which makes it the on light as well.
LAMP = 60
LAMP_Y = 411
LAMP_FRAMES = 33            # matches the Lamp parameter's 0..32
LAMPS = (("Voices", 401, 2), ("Lamp", 640, LAMP_FRAMES), ("Mono", 879, 2))

# ---- the stomp ---------------------------------------------------------------------------
# Eric's two footswitch states at their native 65 px, on the cobbles under the breach. The
# plate has no mount drawn for it, so this one is placed rather than measured.
STOMP = 65
STOMP_CX = 608 + STOMP // 2
STOMP_Y = 534

# The plate carries its own lettering, so nothing below is drawn at build time. Kept because
# make_skin.py falls back to a plain generated plate when art/plate.png is absent.
TITLE_Y = 46
LABEL_DY = 6
CAP_KNOB_CY = 295
CAP_KEY_CY = 384
CAP_KEY_MIN_W = 0


def knob_x(i):
    return KNOB_X[i]


def components():
    """Every widget on the tab, as (kind, parameter, x, y, w, h)."""
    c = []
    for i, (p, _cap) in enumerate(KNOBS):
        c.append(("knob", p, int(KNOB_X[i] - KNOB / 2), int(KNOB_Y - KNOB / 2), KNOB, KNOB))
    for p, _cap, cx in KEYS:
        c.append(("key", p, cx - KEY // 2, KEY_Y - KEY // 2, KEY, KEY))
    for p, cx, frames in LAMPS:
        c.append(("lamp2" if frames == 2 else "lamp", p,
                  cx - LAMP // 2, LAMP_Y - LAMP // 2, LAMP, LAMP))
    c.append(("stomp", "Pedal", 608, STOMP_Y - STOMP // 2, STOMP, STOMP))
    return c


def _rect(xs, ys, w, h, pad=14):
    x0, x1 = min(xs), max(xs) + w
    y0, y1 = min(ys), max(ys) + h
    return (x0 - pad, y0 - pad, x1 - x0 + 2 * pad, y1 - y0 + 2 * pad)


TABS = [{
    "name": "WALL",
    "fn": 0,
    "banks": [
        # The four that shape the performance, which is what you reach for while playing.
        (_rect([int(KNOB_X[i] - KNOB / 2) for i in range(4)], [int(KNOB_Y - KNOB / 2)], KNOB, KNOB),
         ["Spread", "Drift", "Attack", "Tone"]),
        # Mix has a knob; Width, Sense and Output do not. Sense especially wants to be here,
        # because you set it while watching the middle lamp.
        (_rect([int(KNOB_X[4] - KNOB / 2)], [int(KNOB_Y - KNOB / 2)], KNOB, KNOB),
         ["Mix", "Width", "Sense", "Output"]),
        # The switches.
        (_rect([cx - KEY // 2 for _p, _c, cx in KEYS] + [608],
               [KEY_Y - KEY // 2, STOMP_Y - STOMP // 2], KEY, STOMP),
         ["Voices", "Mono", "Pedal", None]),
    ],
}]

FOCUSABLE = tuple([p for p, _c in KNOBS] + [p for p, _c, _x in KEYS] + ["Pedal"])
