#!/usr/bin/env python3
"""Generate finger-sized toolbar icons for the NetSurf webOS port."""
import sys, math
from PIL import Image, ImageDraw

S = 40          # final icon size
K = 8           # supersampling factor
out = sys.argv[1]

BLUE = (40, 96, 200, 255)
GREY = (160, 160, 160, 255)
RED = (205, 40, 40, 255)
GREEN = (40, 150, 60, 255)

def canvas():
    im = Image.new('RGBA', (S*K, S*K), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)

def save(im, name):
    im.resize((S, S), Image.LANCZOS).save('%s/%s.png' % (out, name))

def P(*pts):
    return [(x*K, y*K) for x, y in pts]

def arrow(col, left):
    im, d = canvas()
    pts = [(6, 20), (20, 6), (20, 14), (34, 14), (34, 26), (20, 26), (20, 34)]
    if not left:
        pts = [(40 - x, y) for x, y in pts]
    d.polygon(P(*pts), fill=col)
    return im

def reload(col):
    im, d = canvas()
    w = 5*K
    d.arc([7*K, 7*K, 33*K, 33*K], 30, 330, fill=col, width=w)
    # arrow head at the 330 degree end (upper right)
    a = math.radians(-30)
    cx, cy, r = 20, 20, 13 - 2.5
    ex, ey = cx + r*math.cos(a), cy + r*math.sin(a)
    d.polygon(P((ex+6, ey-9), (ex+6, ey+3), (ex-6, ey-3)), fill=col)
    return im

def stop(col):
    im, d = canvas()
    w = 6*K
    d.line(P((10, 10), (30, 30)), fill=col, width=w)
    d.line(P((30, 10), (10, 30)), fill=col, width=w)
    return im

def history(col):
    im, d = canvas()
    d.ellipse([5*K, 5*K, 35*K, 35*K], outline=col, width=4*K)
    d.line(P((20, 11), (20, 21), (27, 25)), fill=col, width=4*K, joint='curve')
    return im

def home(col):
    im, d = canvas()
    d.polygon(P((20, 5), (36, 20), (31, 20), (31, 35), (23, 35), (23, 26),
                (17, 26), (17, 35), (9, 35), (9, 20), (4, 20)), fill=col)
    return im

def keyboard(col):
    im, d = canvas()
    d.rounded_rectangle([3*K, 9*K, 37*K, 31*K], radius=3*K, outline=col, width=3*K)
    for row, y in enumerate((13, 19)):
        for i in range(6):
            x = 7 + i*4.6
            d.rectangle([x*K, y*K, (x+3)*K, (y+3)*K], fill=col)
    d.rectangle([11*K, 25*K, 29*K, 28*K], fill=col)
    return im

for name, f in (('back', lambda c: arrow(c, True)),
                ('forward', lambda c: arrow(c, False)),
                ('reload', reload), ('stop', stop),
                ('history', history), ('home', home)):
    save(f(BLUE if name not in ('stop',) else RED), name)
    save(f(GREY), name + '_g')
save(keyboard((60, 60, 60, 255)), 'osk')
