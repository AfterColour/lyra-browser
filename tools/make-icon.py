# Draws the Lyra icon, a cut star whose two long rays make a slanted L, and writes
#   src/Lyra.ico                every size Windows asks for (16-256 px), used by Lyra.exe
#   art/lyra-icon-<n>.png       256 / 512 / 1024 px copies for the installer and the readme
#   resources/lyra-icon.png     the welcome screen
#   docs/icon.png               the website
#   dev/icon-preview.png        all sizes on light and dark backgrounds
# Below 30 px the star has one colour: its facets would only blur there.
#   python tools/make-icon.py               (needs Pillow)
#   python tools/make-icon.py --paths       the outlines, for an SVG or an Android drawable
import io, math, os, struct, sys
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIGHT, SHADE = (0xF6, 0xEF, 0xE0), (0xAE, 0xB0, 0xEE)
TOP, BOTTOM = (0x6A, 0x74, 0xE0), (0x2B, 0x2F, 0x74)
CORNER = 9                                  # how far the inner corners are from the axes
SLANT = math.tan(math.radians(13))
SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]

# In a 100 x 100 space. Rays: direction, length, how the width falls off (below 1: a little full)
RAYS = [((0, -1), 57, .88), ((1, 0), 55, .88), ((0, 1), 25, 1), ((-1, 0), 25, 1)]

def place(x, y):
    return (x - SLANT * y + 13.5, y)

def facets():
    """[(points, shaded)]: each ray is split along its axis into a shaded and a light half."""
    out = []
    for (dx, dy), length, power in RAYS:
        edge = [(CORNER, CORNER)]
        steps = 24 if power != 1 else 1
        for i in range(1, steps + 1):
            t = i / steps
            edge.append((CORNER + t * (length - CORNER), CORNER * (1 - t) ** power))
        for side in (1, -1):
            pts = [(37, 66)] + [(37 + dx * a + dy * b * side, 66 + dy * a - dx * b * side) for a, b in edge]
            out.append(([place(*p) for p in pts], side == 1))
    return out

def outline():
    """The star as one shape, clockwise from the tip of the upper ray."""
    f = [p for p, _ in facets()]            # up: left, right; right: upper, lower; down: right, left; left: lower, upper
    pts = []
    for right, left in ((f[1], f[2]), (f[3], f[4]), (f[5], f[6]), (f[7], f[0])):
        pts += right[:0:-1] + left[2:]      # from a tip to the inner corner and out to the next tip
    return pts

def tile(half):
    pts = []
    for i in range(360):
        c, s = math.cos(math.radians(i)), math.sin(math.radians(i))
        pts.append((50 + half * math.copysign(abs(c) ** .4, c), 50 + half * math.copysign(abs(s) ** .4, s)))
    return pts

def draw(n):
    k = 4 if n >= 512 else 16
    big = n * k
    up = lambda pts: [(x * big / 100, y * big / 100) for x, y in pts]
    column = Image.new("RGB", (1, big))
    for y in range(big):
        t = y / (big - 1)
        column.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip(TOP, BOTTOM)))
    img = column.resize((big, big)).convert("RGB")
    d = ImageDraw.Draw(img)
    d.polygon(up(outline()), fill=LIGHT)
    if n >= 30:
        for pts, shaded in facets():
            if shaded:
                d.polygon(up(pts), fill=SHADE)
    mask = Image.new("L", (big, big), 0)
    ImageDraw.Draw(mask).polygon(up(tile(48 if n > 48 else 50)), fill=255)
    out = img.resize((n, n), Image.BOX)     # colour and coverage apart, so the edge gets no dark rim
    out.putalpha(mask.resize((n, n), Image.BOX))
    return out

def png(img):
    b = io.BytesIO()
    img.save(b, "PNG", optimize=True)
    return b.getvalue()

def path(pts):
    return "M" + "L".join("%.2f,%.2f" % p for p in pts) + "Z"

def main():
    if "--paths" in sys.argv:
        print("outline", path(outline()))
        print("shade", "".join(path(p) for p, shaded in facets() if shaded))
        return
    at = lambda *p: os.path.join(ROOT, *p)
    pngs = [png(draw(n)) for n in SIZES]
    offset, head, body = 6 + 16 * len(SIZES), struct.pack("<HHH", 0, 1, len(SIZES)), b""
    for n, data in zip(SIZES, pngs):
        head += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(data), offset + len(body))
        body += data
    open(at("src", "Lyra.ico"), "wb").write(head + body)
    for n in (256, 512, 1024):
        data = png(draw(n))
        open(at("art", "lyra-icon-%d.png" % n), "wb").write(data)
        if n == 256: open(at("docs", "icon.png"), "wb").write(data)
        if n == 512: open(at("resources", "lyra-icon.png"), "wb").write(data)
    os.makedirs(at("dev"), exist_ok=True)
    sheet = Image.new("RGB", (900, 560), (245, 245, 245))
    sheet.paste((32, 32, 36), (0, 280, 900, 560))
    for row in (0, 280):
        x = 12
        for n in SIZES:
            img = draw(n)
            sheet.paste(img, (x, row + 12), img)
            x += n + 14
    sheet.save(at("dev", "icon-preview.png"))
    print("icon written: src/Lyra.ico (%d bytes)" % len(head + body))

main()
