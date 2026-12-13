# Updraft icons: a bold tile (cool cyan-to-blue) with three white air streams rising,
# the middle one ending in an arrow - air pushed up into the laptop.
# Run from the project root: python3 tools/make_icons.py  (needs cairocffi + Pillow)
import cairocffi as cairo, math, io
from PIL import Image

BLUE = ((0.13, 0.83, 0.93), (0.11, 0.31, 0.85))   # top-left, bottom-right
GREY = ((0.70, 0.72, 0.75), (0.36, 0.38, 0.42))

def tile(c, size, colors):
    def rr(x, y, w, h, rad):
        c.new_sub_path()
        c.arc(x + w - rad, y + rad, rad, -math.pi / 2, 0)
        c.arc(x + w - rad, y + h - rad, rad, 0, math.pi / 2)
        c.arc(x + rad, y + h - rad, rad, math.pi / 2, math.pi)
        c.arc(x + rad, y + rad, rad, math.pi, 1.5 * math.pi)
        c.close_path()
    m = 1.0 if size <= 20 else 2.0           # small sizes: use the whole square
    rad = 12 if size <= 20 else 14
    rr(m, m, 64 - 2 * m, 64 - 2 * m, rad)
    (r1, g1, b1), (r2, g2, b2) = colors
    grad = cairo.LinearGradient(0, 0, 64, 64)
    grad.add_color_stop_rgb(0, r1, g1, b1)
    grad.add_color_stop_rgb(1, r2, g2, b2)
    c.set_source(grad)
    c.fill_preserve()
    if size >= 32:                            # soft top light for depth on large sizes
        hl = cairo.LinearGradient(0, 0, 0, 40)
        hl.add_color_stop_rgba(0, 1, 1, 1, 0.22)
        hl.add_color_stop_rgba(1, 1, 1, 1, 0.0)
        c.set_source(hl)
        c.fill()
    else:
        c.new_path()

def streams(c, size):
    w = 6.4 if size <= 20 else (5.6 if size <= 32 else 5.0)
    c.set_line_width(w)
    c.set_line_cap(cairo.LINE_CAP_ROUND)
    c.set_line_join(cairo.LINE_JOIN_ROUND)
    c.set_source_rgb(1, 1, 1)
    # side streams: gentle S curves rising
    for x in (18.5, 45.5):
        c.move_to(x, 51)
        c.curve_to(x - 4, 44, x + 4, 36, x, 28)
        c.stroke()
    # middle stream, taller, ending in an arrow
    c.move_to(32, 54)
    c.curve_to(28, 45, 36, 33, 32, 16)
    c.stroke()
    c.move_to(23.5, 23.5)
    c.line_to(32, 13.5)
    c.line_to(40.5, 23.5)
    c.stroke()

def draw(size, colors):
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
    c = cairo.Context(s)
    c.scale(size / 64.0, size / 64.0)
    tile(c, size, colors)
    streams(c, size)
    buf = io.BytesIO()
    s.write_to_png(buf)
    buf.seek(0)
    return Image.open(buf).convert('RGBA')

def save_ico(path, colors, sizes=(16, 20, 24, 32, 40, 48, 64, 256)):
    sizes = list(sizes)
    imgs = [draw(sz, colors) for sz in sizes]
    imgs[-1].save(path, format='ICO', sizes=[(sz, sz) for sz in sizes], append_images=imgs[:-1])

if __name__ == '__main__':
    save_ico('res/app.ico', BLUE)
    save_ico('res/tray_on.ico', BLUE, (16, 20, 24, 32, 40, 48))
    save_ico('res/tray_off.ico', GREY, (16, 20, 24, 32, 40, 48))
    # preview: each size at 1x and 4x, on light and dark, on and off
    sizes = (16, 20, 24, 32, 48)
    W = sum(sz * 4 + 20 for sz in sizes) + 300
    sheet = Image.new('RGBA', (W, 2 * (48 * 4 * 2 + 60)), (255, 255, 255, 255))
    half = sheet.height // 2
    sheet.paste(Image.new('RGBA', (W, half), (32, 32, 36, 255)), (0, half))
    for base in (0, half):
        x = 10
        for sz in sizes:
            for k, col in enumerate((BLUE, GREY)):
                im = draw(sz, col)
                y = base + 10 + k * (sz * 4 + 30)
                sheet.alpha_composite(im.resize((sz * 4, sz * 4), Image.NEAREST), (x, y))
                sheet.alpha_composite(im, (x, y + sz * 4 + 4))
            x += sz * 4 + 20
        sheet.alpha_composite(draw(256, BLUE).resize((200, 200), Image.LANCZOS), (x + 30, base + 20))
    sheet.save('/tmp/icon_sheet.png')
    print('ok')
