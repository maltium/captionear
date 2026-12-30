"""Makes the app's icons. Run with a Python that has cairo and Rsvg."""
import sys, pathlib, struct, cairo, gi
gi.require_version("Rsvg", "2.0")
from gi.repository import Rsvg

here = pathlib.Path(__file__).resolve().parent

def line(x, y, w, h):
    """A line of text, as a path so that it can be cut out of another."""
    r = h / 2
    return f"M{x + r} {y}H{x + w - r}a{r} {r} 0 0 1 0 {h}H{x + r}a{r} {r} 0 0 1 0 {-h}Z"

# A box of subtitles with ears. Drawn on a 16-unit grid.
box = ("M1 9C1 6.500 1.100 4 1.700 2.400C1.900 1.800 2.400 1.700 2.900 1.900C4.300 2.400 5.500 3.200 6.300 4.200H9.700"
       "C10.500 3.200 11.700 2.400 13.100 1.900C13.600 1.700 14.100 1.800 14.300 2.400C14.900 4 15 6.500 15 9V11.500"
       "C15 13 14 14 12.500 14H3.500C2 14 1 13 1 11.500Z")
# Small ones get whole numbers, so that the lines stay sharp.
lines = line(3.4, 6.7, 9.2, 1.7) + line(3.4, 9.9, 5.8, 1.7)
small_lines = line(3, 6, 10, 2) + line(3, 10, 6, 2)

def svg(body):
    return f'<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">{body}</svg>\n'

def glyph(text, attributes):
    return f'<path fill-rule="evenodd" {attributes} d="{box}{text}"/>'

def tile(text, place):
    return svg('<defs><linearGradient id="g" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#ffdf5c"/>'
               '<stop offset="1" stop-color="#ffb917"/></linearGradient></defs>'
               f'<rect width="16" height="16" rx="3.6" fill="url(#g)"/><g transform="{place}">'
               + glyph(text, 'fill="#1f2349"') + '</g>')

files = {
    "captionear": tile(lines, "translate(2.16 2.2) scale(.73)"),
    # The desktop gives these two the panel's own text colour.
    "captionear-symbolic": svg(glyph(small_lines, 'fill="#bebebe"')),
    "captionear-off-symbolic": svg(glyph(small_lines, 'fill="#bebebe" opacity="0.45"')),
}
# At 16 to 24 pixels there's no room for a margin.
small = tile(small_lines, "translate(1 1) scale(.875)")

def png(text, size, path):
    surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
    area = Rsvg.Rectangle()
    area.x, area.y, area.width, area.height = 0, 0, size, size
    Rsvg.Handle.new_from_data(text.encode()).render_document(cairo.Context(surface), area)
    surface.write_to_png(str(path))

def ico(sizes, path):
    """Windows' own format: the same pictures in one file."""
    pictures = [(size, (here / f"captionear-{size}.png").read_bytes()) for size in sizes]
    data = struct.pack("<3H", 0, 1, len(pictures))
    offset = len(data) + 16 * len(pictures)
    for size, picture in pictures:
        data += struct.pack("<4B2H2I", size % 256, size % 256, 0, 0, 1, 32, len(picture), offset)
        offset += len(picture)
    path.write_bytes(data + b"".join(picture for _, picture in pictures))

for name, text in files.items():
    (here / f"{name}.svg").write_text(text)
    for size in (16, 22, 24, 32, 48) + ((64, 128, 256) if name == "captionear" else ()):
        png(small if name == "captionear" and size <= 24 else text, size, here / f"{name}-{size}.png")
ico((16, 24, 32, 48, 64, 128, 256), here / "captionear.ico")
