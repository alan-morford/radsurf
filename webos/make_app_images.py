#!/usr/bin/env python3
"""Draw the hybrid app's images (bookmarks/history/downloads panel).

Original artwork in the style of the webOS 3 browser; Enyo icon sprites are
32x64: normal state on top, pressed/selected underneath.

usage: make_app_images.py <webos/hybrid/images>
"""
import math
import sys
from PIL import Image, ImageDraw, ImageFilter

SS = 4


def canvas(w, h):
    return Image.new("L", (w * SS, h * SS), 0)


def bookmark(d, x0, y0, x1, y1, notch):
    d.polygon([(x0, y0), (x1, y0), (x1, y1), ((x0 + x1) / 2, y1 - notch),
               (x0, y1)], fill=255)


def g_bookmarks():
    m = canvas(32, 32); d = ImageDraw.Draw(m); s = SS
    bookmark(d, 10 * s, 6 * s, 22 * s, 26 * s, 6 * s)
    return m


def g_history():
    m = canvas(32, 32); d = ImageDraw.Draw(m); s = SS
    c, r, t = 16 * s, 10 * s, int(2.4 * s)
    d.ellipse([c - r, c - r, c + r, c + r], outline=255, width=t)
    d.rectangle([c - t / 2, c - 6.5 * s, c + t / 2, c + t / 2], fill=255)
    d.rectangle([c - t / 2, c - t / 2, c + 5.5 * s, c + t / 2], fill=255)
    return m


def g_downloads():
    m = canvas(32, 32); d = ImageDraw.Draw(m); s = SS
    t = 2.6 * s
    d.rectangle([15 * s - t / 2, 5 * s, 15 * s + t / 2, 17 * s], fill=255)
    d.polygon([(8.5 * s, 14 * s), (21.5 * s, 14 * s), (15 * s, 21 * s)],
              fill=255)
    d.rectangle([6 * s, 23 * s, 24 * s, 23 * s + t], fill=255)
    d.rectangle([6 * s, 19 * s, 6 * s + t, 23 * s + t], fill=255)
    d.rectangle([24 * s - t, 19 * s, 24 * s, 23 * s + t], fill=255)
    return m


def g_add_bookmark():
    m = canvas(32, 32); d = ImageDraw.Draw(m); s = SS
    bookmark(d, 8 * s, 9 * s, 18 * s, 27 * s, 5 * s)
    t = 2.6 * s
    d.rectangle([18 * s, 8 * s - t / 2, 28 * s, 8 * s + t / 2], fill=255)
    d.rectangle([23 * s - t / 2, 3 * s, 23 * s + t / 2, 13 * s], fill=255)
    return m


def tint(mask, w, h, colour, shadow=True):
    mask = mask.resize((w, h), Image.LANCZOS)
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    if shadow:
        sh = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        sa = Image.new("L", (w, h), 0)
        sa.paste(mask, (0, 1))
        sh.putalpha(sa.point(lambda v: int(v * 0.55)))
        out = Image.alpha_composite(out, sh)
    f = Image.new("RGBA", (w, h), colour + (0,))
    f.putalpha(mask)
    return Image.alpha_composite(out, f)


def sprite(mask, top, bottom, shadow=True):
    im = Image.new("RGBA", (32, 64), (0, 0, 0, 0))
    im.alpha_composite(tint(mask, 32, 32, top, shadow), (0, 0))
    im.alpha_composite(tint(mask, 32, 32, bottom, shadow), (0, 32))
    return im


def info_icon():
    w = 26 * SS
    a = Image.new("L", (w, w), 0); d = ImageDraw.Draw(a)
    d.ellipse([0, 0, w - 1, w - 1], fill=255)
    g = Image.new("L", (w, w), 0); gd = ImageDraw.Draw(g)
    s = SS
    gd.ellipse([11.2 * s, 5 * s, 14.8 * s, 8.6 * s], fill=255)
    gd.polygon([(10.5 * s, 11 * s), (15 * s, 11 * s), (14.5 * s, 21 * s),
                (11 * s, 21 * s)], fill=255)
    a = a.resize((26, 26), Image.LANCZOS)
    g = g.resize((26, 26), Image.LANCZOS)
    out = Image.new("RGBA", (26, 26), (170, 170, 170, 0))
    out.putalpha(a)
    white = Image.new("RGBA", (26, 26), (255, 255, 255, 0))
    white.putalpha(g)
    return Image.alpha_composite(out, white)


def default_bookmark():
    """46x46 page tile: a light globe on blue"""
    w = 46 * SS; s = SS
    im = Image.new("RGBA", (w, w), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    for y in range(w):
        f = y / w
        c = (int(70 + 40 * (1 - f)), int(130 + 50 * (1 - f)), int(200 + 40 * (1 - f)), 255)
        d.line([(0, y), (w, y)], fill=c)
    c, r, t = w / 2, 15 * s, int(2 * s)
    d.ellipse([c - r, c - r, c + r, c + r], outline=(255, 255, 255, 230), width=t)
    d.ellipse([c - r * 0.45, c - r, c + r * 0.45, c + r], outline=(255, 255, 255, 230), width=t)
    d.line([(c, c - r), (c, c + r)], fill=(255, 255, 255, 230), width=t)
    d.line([(c - r, c), (c + r, c)], fill=(255, 255, 255, 230), width=t)
    for yy in (c - r * 0.55, c + r * 0.55):
        hw = math.sqrt(r * r - (yy - c) ** 2)
        d.line([(c - hw, yy), (c + hw, yy)], fill=(255, 255, 255, 230), width=t)
    return im.resize((46, 46), Image.LANCZOS)


def frame():
    """52x52 frame drawn over list thumbnails"""
    w = 52 * SS; s = SS
    im = Image.new("RGBA", (w, w), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    d.rounded_rectangle([3 * s, 4 * s, 49 * s, 50 * s], radius=3 * s,
                        outline=(0, 0, 0, 70), width=int(2 * s))
    d.rounded_rectangle([3 * s, 3 * s, 49 * s, 49 * s], radius=3 * s,
                        outline=(120, 120, 120, 255), width=int(1.2 * s))
    return im.resize((52, 52), Image.LANCZOS)


def mime_download():
    m = g_downloads()
    return tint(m, 36, 36, (90, 90, 90), shadow=False)


def main(out):
    LIGHT = (205, 205, 205)
    WHITE = (255, 255, 255)
    sprite(g_bookmarks(), LIGHT, WHITE).save(out + "/toaster-icon-bookmarks.png")
    sprite(g_history(), LIGHT, WHITE).save(out + "/toaster-icon-history.png")
    sprite(g_downloads(), LIGHT, WHITE).save(out + "/toaster-icon-downloads.png")
    sprite(g_add_bookmark(), LIGHT, WHITE).save(out + "/menu-icon-add.png")
    tint(g_history(), 32, 32, (110, 110, 110), shadow=False).save(out + "/list-icon-history.png")
    info_icon().save(out + "/bookmark-info-icon.png")
    default_bookmark().save(out + "/bookmark-icon-default.png")
    frame().save(out + "/bookmark-icon-frame.png")
    mime_download().save(out + "/mime-icon-download.png")


if __name__ == "__main__":
    main(sys.argv[1])
