#!/usr/bin/env python3
"""Generate the webOS-style toolbar icons for NetSurf on the TouchPad.

Original artwork drawn in the style of the webOS 3 browser chrome: light
grey glyphs with a soft drop shadow, a blue glow when pressed and half
opacity when disabled.

usage: make_webos_icons.py <netsurf/frontends/framebuffer/res/icons>
"""
import math
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageChops

SS = 4  # supersampling factor

NORMAL_TOP = (222, 222, 222)
NORMAL_BOT = (176, 176, 176)
PRESSED_FILL = (232, 244, 255)
GLOW = (64, 156, 255)


def glyph_canvas(w, h):
    return Image.new("L", (w * SS, h * SS), 0)


def arrow(w, h, left=True):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    cx, cy = w * SS / 2, h * SS / 2
    s = SS
    head_w, head_h = 10 * s, 19 * s   # arrow head depth / height
    shaft_h, length = 7.5 * s, 23 * s
    x0 = cx - length / 2
    pts = [(x0, cy), (x0 + head_w, cy - head_h / 2),
           (x0 + head_w, cy - shaft_h / 2), (x0 + length, cy - shaft_h / 2),
           (x0 + length, cy + shaft_h / 2), (x0 + head_w, cy + shaft_h / 2),
           (x0 + head_w, cy + head_h / 2)]
    d.polygon(pts, fill=255)
    if not left:
        m = m.transpose(Image.FLIP_LEFT_RIGHT)
    return m


def reload_glyph(w, h, size):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    s = SS
    cx, cy = w * s / 2, h * s / 2
    r = size * s / 2
    t = size * s * 0.2
    # open ring: gap at the top right where the arrow head sits
    d.arc([cx - r, cy - r, cx + r, cy + r], start=-20, end=280,
          fill=255, width=int(t))
    # arrow head at the end of the arc (angle 280 deg = top, slightly left)
    a = math.radians(-20)
    ex, ey = cx + (r - t / 2) * math.cos(a), cy + (r - t / 2) * math.sin(a)
    hs = t * 1.35
    d.polygon([(ex - hs, ey - hs * 0.1), (ex + hs, ey - hs * 0.1),
               (ex, ey + hs * 1.1)], fill=255)
    return m


def stop_glyph(w, h, size):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    s = SS
    cx, cy = w * s / 2, h * s / 2
    r = size * s / 2
    t = int(size * s * 0.24)
    d.line([(cx - r, cy - r), (cx + r, cy + r)], fill=255, width=t)
    d.line([(cx - r, cy + r), (cx + r, cy - r)], fill=255, width=t)
    return m


def clock_glyph(w, h, size):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    s = SS
    cx, cy = w * s / 2, h * s / 2
    r = size * s / 2
    t = int(size * s * 0.12)
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=255, width=t)
    ht = int(t * 0.9)
    d.line([(cx, cy), (cx, cy - r * 0.62)], fill=255, width=ht)
    d.line([(cx, cy), (cx + r * 0.45, cy + r * 0.2)], fill=255, width=ht)
    d.ellipse([cx - ht, cy - ht, cx + ht, cy + ht], fill=255)
    return m


def keyboard_glyph(w, h, size):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    s = SS
    cx, cy = w * s / 2, h * s / 2
    kw, kh = size * s, size * s * 0.66
    t = int(size * s * 0.09)
    d.rounded_rectangle([cx - kw / 2, cy - kh / 2, cx + kw / 2, cy + kh / 2],
                        radius=4 * s, outline=255, width=t)
    # three rows of keys, space bar on the last
    k = size * s * 0.085
    gx = (kw - 2 * t - 4 * s) / 6
    for row in range(2):
        y = cy - kh / 2 + t + 2.5 * s + row * (k + 2.5 * s) + k / 2
        for col in range(6):
            x = cx - kw / 2 + t + 2 * s + gx * (col + 0.5)
            d.rectangle([x - k / 2, y - k / 2, x + k / 2, y + k / 2],
                        fill=255)
    y = cy + kh / 2 - t - 2.5 * s - k / 2
    d.rectangle([cx - kw * 0.28, y - k / 2, cx + kw * 0.28, y + k / 2],
                fill=255)
    return m


def lock_glyph(w, h, size):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    s = SS
    cx, cy = w * s / 2, h * s / 2 + size * s * 0.12
    bw, bh = size * s * 0.8, size * s * 0.58
    t = int(size * s * 0.13)
    sr = bw * 0.3
    top = cy - bh / 2
    d.arc([cx - sr, top - sr * 1.6, cx + sr, top + sr * 0.6], start=180,
          end=360, fill=255, width=t)
    d.line([(cx - sr + t / 2, top - sr * 0.5), (cx - sr + t / 2, top)],
           fill=255, width=t)
    d.line([(cx + sr - t / 2, top - sr * 0.5), (cx + sr - t / 2, top)],
           fill=255, width=t)
    d.rounded_rectangle([cx - bw / 2, top, cx + bw / 2, top + bh],
                        radius=2 * s, fill=255)
    return m


def open_box(d, cx, cy, bw, bh, t, gapx, gapy):
    """box outline open at the top right corner: the top edge stops gapx
    short of the right, the right edge starts gapy down"""
    x0, y0, x1, y1 = cx - bw / 2, cy - bh / 2, cx + bw / 2, cy + bh / 2
    d.rectangle([x0, y0, x1 - gapx, y0 + t], fill=255)
    d.rectangle([x0, y0, x0 + t, y1], fill=255)
    d.rectangle([x0, y1 - t, x1, y1], fill=255)
    d.rectangle([x1 - t, y0 + gapy, x1, y1], fill=255)


def share_glyph(w, h, size):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    s = SS
    t = 1.9 * s
    cx, cy = w * s / 2 - 2 * s, h * s / 2 + 2.5 * s
    bw, bh = 20 * s, 15 * s
    open_box(d, cx, cy, bw, bh, t, 10 * s, 7 * s)
    # arrow: rises from inside the box and bends right
    x0 = cx - 2 * s
    yb = cy + 3 * s
    yt = cy - 9.5 * s
    r = 7 * s
    d.arc([x0, yt, x0 + 2 * r, yt + 2 * r], start=180, end=270, fill=255,
          width=int(t + 0.6 * s))
    d.rectangle([x0, yt + r, x0 + t + 0.6 * s, yb], fill=255)
    tip = x0 + 17 * s
    d.rectangle([x0 + r, yt, tip - 4 * s, yt + t + 0.6 * s], fill=255)
    hy = yt + (t + 0.6 * s) / 2
    d.polygon([(tip, hy), (tip - 7 * s, hy - 6.5 * s),
               (tip - 7 * s, hy + 6.5 * s)], fill=255)
    return m


def newcard_glyph(w, h, size):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    s = SS
    t = 1.9 * s
    cx, cy = w * s / 2 - 2 * s, h * s / 2 + 2.5 * s
    bw, bh = 20 * s, 15 * s
    open_box(d, cx, cy, bw, bh, t, 7 * s, 6 * s)
    px, py = cx + bw / 2 - 1 * s, cy - bh / 2 - 1 * s
    a = 6 * s
    d.rectangle([px - a, py - t / 2, px + a, py + t / 2], fill=255)
    d.rectangle([px - t / 2, py - a, px + t / 2, py + a], fill=255)
    return m


def bookmarks_glyph(w, h, size):
    m = glyph_canvas(w, h)
    d = ImageDraw.Draw(m)
    s = SS
    t = int(1.9 * s)
    cx, cy = w * s / 2 - 3 * s, h * s / 2 - 1.5 * s
    r = 9.5 * s
    # clock face, open at the bottom right where the ribbon sits
    d.arc([cx - r, cy - r, cx + r, cy + r], start=95, end=350, fill=255,
          width=t)
    d.rectangle([cx - t / 2, cy - r * 0.6, cx + t / 2, cy + t / 2], fill=255)
    d.rectangle([cx - r * 0.55, cy - t / 2, cx, cy + t / 2], fill=255)
    # bookmark ribbon
    bx0, bx1 = cx + 3 * s, cx + 11 * s
    by0, by1 = cy + 1 * s, cy + 14 * s
    d.polygon([(bx0, by0), (bx1, by0), (bx1, by1),
               ((bx0 + bx1) / 2, by1 - 4 * s), (bx0, by1)], fill=255)
    return m


def render(mask, w, h, state):
    """mask: supersampled L glyph. state: normal/pressed/disabled"""
    mask = mask.resize((w, h), Image.LANCZOS)
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    if state == "pressed":
        glow = Image.new("RGBA", (w, h), GLOW + (0,))
        ga = mask.filter(ImageFilter.GaussianBlur(3.2))
        ga = ImageChops.multiply(ga, Image.new("L", (w, h), 255))
        ga = ga.point(lambda v: min(255, int(v * 2.2)))
        glow.putalpha(ga)
        out = Image.alpha_composite(out, glow)
        fill = Image.new("RGBA", (w, h), PRESSED_FILL + (0,))
        fill.putalpha(mask)
        return Image.alpha_composite(out, fill)

    # drop shadow, one pixel down
    sh = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    sa = Image.new("L", (w, h), 0)
    sa.paste(mask, (0, 1))
    sa = sa.point(lambda v: int(v * 0.6))
    sh.putalpha(sa)
    out = Image.alpha_composite(out, sh)

    grad = Image.new("RGBA", (w, h))
    gp = grad.load()
    for y in range(h):
        f = y / max(1, h - 1)
        c = tuple(int(NORMAL_TOP[i] * (1 - f) + NORMAL_BOT[i] * f)
                  for i in range(3))
        for x in range(w):
            gp[x, y] = c + (255,)
    grad.putalpha(mask)
    out = Image.alpha_composite(out, grad)
    if state == "disabled":
        a = out.getchannel("A").point(lambda v: int(v * 0.4))
        out.putalpha(a)
    return out


def main(outdir):
    BW, BH = 48, 54      # toolbar buttons (full toolbar height)
    PW, PH = 36, 30      # buttons inside the url pill
    SW = 50              # share / new card / bookmarks, as in the stock bar
    icons = {
        "back": (lambda: arrow(BW, BH, True), BW, BH, ("", "_p", "_g")),
        "forward": (lambda: arrow(BW, BH, False), BW, BH, ("", "_p", "_g")),
        "history": (lambda: clock_glyph(BW, BH, 25), BW, BH, ("", "_p", "_g")),
        "osk": (lambda: keyboard_glyph(BW, BH, 30), BW, BH, ("", "_p")),
        "share": (lambda: share_glyph(SW, BH, 22), SW, BH, ("", "_p", "_g")),
        "newcard": (lambda: newcard_glyph(SW, BH, 22), SW, BH, ("", "_p")),
        "bookmarks": (lambda: bookmarks_glyph(SW, BH, 23), SW, BH, ("", "_p")),
        "reload": (lambda: reload_glyph(PW, PH, 17), PW, PH, ("", "_p", "_g")),
        "stop": (lambda: stop_glyph(PW, PH, 13), PW, PH, ("", "_p", "_g")),
        "lock": (lambda: lock_glyph(26, PH, 17), 26, PH, ("",)),
    }
    states = {"": "normal", "_p": "pressed", "_g": "disabled"}
    for name, (fn, w, h, variants) in icons.items():
        m = fn()
        for v in variants:
            render(m, w, h, states[v]).save("%s/%s%s.png" % (outdir, name, v))
    # contact sheet for review
    names = [(n, v) for n, (f, w, h, vs) in icons.items() for v in vs]
    sheet = Image.new("RGBA", (len(names) * 52, 60), (70, 70, 70, 255))
    for i, (n, v) in enumerate(names):
        im = Image.open("%s/%s%s.png" % (outdir, n, v))
        sheet.alpha_composite(im, (i * 52 + 2, 3))
    sheet.save("%s/../webos-icons-sheet.png" % outdir)


if __name__ == "__main__":
    main(sys.argv[1])
