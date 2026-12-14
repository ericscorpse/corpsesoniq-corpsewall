#!/usr/bin/env python3
"""Draw the panel the way the firmware would, from the built skin rather than from layout.py.

This exists because the first VK build loaded to a blank screen while the old preview - which
read the layout tables directly - showed a perfect panel. The preview was right about what I
meant and useless about what I had written. So this one opens skins/TUI.json, resolves the
custom component definitions the same way the MPC does, and composites the images named in it
at the bounds given in it. If an entry is malformed or an image is missing, it shows up here.

Frames come from build/params.json defaults, so the picture is a fresh instance.
"""

import json
import os
import sys
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
PLUG = os.path.dirname(HERE)
SKIN = os.path.join(PLUG, "skins")

W, H = 1280, 628


def load_params():
    p = os.path.join(PLUG, "build", "params.json")
    if not os.path.exists(p):
        return {}
    d = json.load(open(p))
    d = d if isinstance(d, list) else d.get("params", d)
    return {x["index"]: x for x in d}


def rect(s):
    return tuple(int(v) for v in s.split())


class Preview:
    def __init__(self):
        self.tui = json.load(open(os.path.join(SKIN, "TUI.json")))
        self.params = load_params()
        self.defs = {d["key"]: d["value"] for d
                     in self.tui["pageData"]["componentDefinitions"]["localComponentDefinitions"]}
        self.cache = {}
        self.override = {}
        self.problems = []
        self.drawn = 0

    def image(self, name):
        if name not in self.cache:
            p = os.path.join(SKIN, name)
            if not os.path.exists(p):
                self.problems.append("missing image: %s" % name)
                self.cache[name] = None
            else:
                self.cache[name] = Image.open(p).convert("RGBA")
        return self.cache[name]

    def value(self, handle):
        """A handle is 'Parameter N'. Returns its normalised default, 0..1."""
        if not isinstance(handle, str) or not handle.startswith("Parameter "):
            return 0.0
        try:
            i = int(handle.split()[1])
        except (ValueError, IndexError):
            return 0.0
        if i in self.override:
            return self.override[i]
        p = self.params.get(i)
        if p is None:
            self.problems.append("handle %s has no such parameter" % handle)
            return 0.0
        return float(p.get("default", 0.0))

    def paste(self, canvas, im, box, frame=0, frames=1):
        x, y, w, h = box
        fh = im.height // max(1, frames)
        if frames > 1:
            im = im.crop((0, frame * fh, im.width, frame * fh + fh))
        if (im.width, im.height) != (w, h):
            self.problems.append(
                "bounds %dx%d do not match the frame %dx%d - the firmware does not rescale"
                % (w, h, im.width, im.height))
        canvas.alpha_composite(im, (x, y))
        self.drawn += 1

    def entry(self, canvas, c, ox, oy, remap):
        cd = c["componentData"]
        typ = cd["type"]
        d = cd.get("data", {}) or {}
        x, y, w, h = rect(c["bounds"]["bounds"])
        x += ox
        y += oy

        if typ in self.defs:
            # A custom component. The MPC needs a data block on the instance; without one the
            # whole skin fails to parse, which is what the blank screen was.
            if not isinstance(d, dict) or "handleName" not in d:
                self.problems.append("custom component '%s' instance has no data.handleName" % typ)
            m = {e["key"]: e["value"] for e in c.get("handle remapping", {}).get("map", [])}
            for child in self.defs[typ]["componentsData"]:
                self.entry(canvas, child, x, y, m)
            return

        if typ == "Image":
            name = d.get("image", "")
            if not name:
                return
            im = self.image(name)
            if im is None:
                return
            frames = int(d.get("numFrames", 1) or 1)
            frame = 0
            if d.get("imageType") == "FilmStrip":
                h_ = remap.get(d.get("handleName"), d.get("handleName"))
                v = self.value(h_)
                frame = int(round(v * (frames - 1)))
                frame = max(0, min(frames - 1, frame))
            self.paste(canvas, im, (x, y, w, h), frame, frames)
            return

        if typ == "Knob":
            name = d.get("filmStrip", "")
            im = self.image(name) if name else None
            if im is None:
                return
            frames = int(d.get("numFrames", 1) or 1)
            h_ = remap.get(d.get("handleName"), d.get("handleName"))
            frame = int(round(self.value(h_) * (frames - 1)))
            frame = max(0, min(frames - 1, frame))
            self.paste(canvas, im, (x, y, w, h), frame, frames)
            return

        # Button and Focus draw nothing here: the buttons are deliberately clear and the focus
        # ring only appears once something is selected on the hardware.

    def run(self, out):
        canvas = Image.new("RGBA", (W, H), (0, 0, 0, 255))
        tab = self.tui["pageData"]["tabs"][0]
        for c in tab["componentDefinition"]["componentsData"]:
            self.entry(canvas, c, 0, 0, {})
        canvas.convert("RGB").save(out)
        print("preview: %s  (%d images composited)" % (out, self.drawn))
        if self.problems:
            seen = []
            for p in self.problems:
                if p not in seen:
                    seen.append(p)
            print("problems:")
            for p in seen:
                print("   " + p)
            return 1
        print("no problems")
        return 0


if __name__ == "__main__":
    # preview.py [out.png] [index=value ...] - values are normalised, for showing a state
    # other than a fresh instance.
    args = sys.argv[1:]
    out = "/tmp/vk_panel.png"
    pv = Preview()
    for a in args:
        if "=" in a:
            k, v = a.split("=", 1)
            pv.override[int(k)] = float(v)
        else:
            out = a
    sys.exit(pv.run(out))
