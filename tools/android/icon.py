#!/usr/bin/env python3
"""The app's icon from the box art: icon.py boxart.tga RES_DIR writes RES_DIR/mipmap-*/icon.png and the adaptive icon's layers."""
import os, sys
from PIL import Image

art = Image.open(sys.argv[1]).convert("RGBA")
res = sys.argv[2]

def square(size, share):
    """The art inside a share of a square, over its own top left color."""
    out = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    f = size * share / max(art.size)
    a = art.resize((round(art.width * f), round(art.height * f)), Image.LANCZOS)
    out.alpha_composite(a, ((size - a.width) // 2, (size - a.height) // 2))
    return out

for name, scale in (("mdpi", 1), ("hdpi", 1.5), ("xhdpi", 2), ("xxhdpi", 3), ("xxxhdpi", 4)):
    d = os.path.join(res, "mipmap-" + name)
    os.makedirs(d, exist_ok=True)
    square(round(48 * scale), 1.0).save(os.path.join(d, "icon.png"))
    square(round(108 * scale), 0.62).save(os.path.join(d, "icon_front.png"))   # a round mask leaves the middle 66 of 108
d = os.path.join(res, "mipmap-anydpi-v26")
os.makedirs(d, exist_ok=True)
with open(os.path.join(d, "icon.xml"), "w") as f:
    f.write('<?xml version="1.0" encoding="utf-8"?>\n<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
            '    <background android:drawable="@android:color/black" />\n    <foreground android:drawable="@mipmap/icon_front" />\n</adaptive-icon>\n')
