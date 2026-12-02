#!/usr/bin/env python3
"""speedlock's popup: speedlock/speedlock-page.svg.make, from the unit's own pictures.

  OPEN_FIELD=<your open-field> python3 -I tools/speedlock_picture.py <your copy of content/display>

The instructions are of the second kind (open-field's docs/base.md): the unit puts the page together from its own
delete_popup.svg (the head, the black ground and TE's popup box, the widest of TE's popups: a light grey frame with an
icon's place on the left and a black field for two rows of words) and undo_popup.svg (TE's red tape icon, as the UNDO
popup shows it), moved into the box's icon place, with two text placeholders of ours where TE's delete popup sets its
two rows of words (row 1 at y 89.25, row 2 at y 114.35, centred on the black field's middle, x 272.5). The words are
set at run time in TE's own letters (op1f_text_set, centred). Nothing of the unit's pictures is written into the
instructions: only places in them, found here by the parts' names. Without a copy of the unit's pictures the file is
kept as it is. Never put the unit's pictures into this repository.

From speedlock 6 the work shows TE's own progress line, the red line of the tape list's erase (tapebrowser.svg's
eraseprogress, TE's bar for a long tape operation), moved and scaled into the black field's second row inside a group
of ours, sl_bar, that the pack scales at run time (op1f_move) from the line's left end; the percentage in TE's letters
is the stand-in only when the part is not there.
"""
import os
import re
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
PACK = os.path.join(os.path.dirname(HERE), "speedlock")
ROOT = os.environ.get("OPEN_FIELD") or os.path.join(os.path.dirname(os.path.dirname(HERE)), "open-field")   # open-field: its tools/picture_map.py
OUT = os.path.join(PACK, "speedlock-page.svg.make")

LIGHT = "#CDD0C2"                 # TE's popup words (delete_popup.svg's letters)
CENTRE_X = 272.5                  # the middle of delete_popup's black field (177.5 .. 367.5)
ROWS = (89.25 - 1.0, 114.35 - 1.0)   # op1f_text puts the letters' top stroke 1 px below the placeholder's y
ICON_DX = -39.5                   # undo_popup's tape icon (frame x 152.5) to delete_popup's icon place (frame x 113)
BAR_SCALE = 782                   # tapebrowser's erase line (x 131.7 .. 349.2, y 135.4) to x 187.5 .. 357.6 in 1000ths
BAR_LEFT, BAR_Y = 187.5, 120.85   # its left end, and row 2's middle (113.35 .. 128.35)


def element_span(text, start):
    """The bytes of the element whose tag starts at `start`, through its matching end tag."""
    depth, i = 0, start
    for m in re.compile(r"<(/?)g\b[^>]*?(/?)>").finditer(text, start):
        if m.group(2):
            continue
        depth += -1 if m.group(1) else 1
        if depth == 0:
            return start, m.end()
    raise SystemExit("no end to the group at %d" % start)


def main():
    display = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("UNIT_DISPLAY", "")
    dpath, upath = os.path.join(display, "delete_popup.svg"), os.path.join(display, "undo_popup.svg")
    bpath = os.path.join(display, "tapebrowser.svg")
    if not (os.path.isfile(dpath) and os.path.isfile(upath) and os.path.isfile(bpath)):
        print("no unit pictures in %s: %s kept as it is" % (display, OUT))
        return 0
    dbytes, ubytes = open(dpath, "rb").read(), open(upath, "rb").read()
    dtext, utext = dbytes.decode("latin-1"), ubytes.decode("latin-1")
    bbytes = open(bpath, "rb").read(); btext = bbytes.decode("latin-1")
    # tapebrowser: the erase's progress line, one tag
    l0 = btext.index('<line id="eraseprogress"'); l1 = btext.index("/>", l0) + 2
    # delete_popup: from the start through its box's two paths, up to the first icon group (drum) inside the box
    box = dtext.index('<g id="save">')
    drum = dtext.index('<g id="drum">', box)
    head_len = drum
    # undo_popup: its tape icon group
    tape_at = utext.index('<g id="tape">')
    t0, t1 = element_span(utext, tape_at)
    ours = "".join('\n<g id="sl_r%d"><path fill="none" stroke="%s" stroke-width="1.3" stroke-linecap="square" d="M%s,%sV%s"/></g>'
                   % (i + 1, LIGHT, CENTRE_X, fmt(y + 15.0), fmt(y)) for i, y in enumerate(ROWS))
    ours += "\n</g>\n</svg>"   # the line after the added bytes ends them (picture_make)
    # the moved icon: picture_make's map writes x' = x + dx (scale 1000)
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    from picture_map import map_range
    moved = bytes(map_range(ubytes[t0:t1], 1000, int(round(ICON_DX * 1000)), 0)).decode("latin-1")
    bdx = int(round(BAR_LEFT * 1000 - BAR_SCALE * 131.7)); bdy = int(round(BAR_Y * 1000 - BAR_SCALE * 135.4))
    bar = bytes(map_range(bbytes[l0:l1], BAR_SCALE, bdx, bdy)).decode("latin-1")
    open_bar = '\n<g id="sl_bar">'
    ours = '</g>' + ours
    size = head_len + len(moved.encode("latin-1")) + len(open_bar) + len(bar.encode("latin-1")) + len(ours.encode("latin-1"))
    lines = [
        "op1f picture 2",
        "size %d" % size,
        "from delete_popup.svg %d %08x" % (len(dbytes), zlib.crc32(dbytes)),
        "from undo_popup.svg %d %08x" % (len(ubytes), zlib.crc32(ubytes)),
        "from tapebrowser.svg %d %08x" % (len(bbytes), zlib.crc32(bbytes)),
        "c 0 0 %d" % head_len,
        "m 1 %d %d 1000 %d 0" % (t0, t1 - t0, int(round(ICON_DX * 1000))),
        "a %d" % len(open_bar),
    ]
    tail = ["m 2 %d %d %d %d %d" % (l0, l1 - l0, BAR_SCALE, bdx, bdy), "a %d" % len(ours.encode("latin-1"))]
    with open(OUT, "wb") as f:
        f.write(("\n".join(lines) + "\n").encode("ascii") + open_bar.encode("ascii") + b"\n"
                + ("\n".join(tail) + "\n").encode("ascii") + ours.encode("latin-1") + b"\n")
    print("%s: %d bytes made on the unit (%d of delete_popup.svg, %d of undo_popup.svg moved, %d of tapebrowser.svg "
          "moved, %d ours)" % (OUT, size, head_len, t1 - t0, l1 - l0, len(ours) + len(open_bar)))
    return 0


def fmt(v):
    return ("%.2f" % v).rstrip("0").rstrip(".")


if __name__ == "__main__":
    sys.exit(main())
