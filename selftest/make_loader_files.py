"""Write the image loader test files (needs Pillow): a CMYK JPEG of a known
colour, and an RLE TGA and a PCX cut off in the middle of their pixel data.
cmyk.jpg: 32x32, RGB (200, 60, 30) stored as CMYK (Adobe, inverted, as
Photoshop writes it). cut.tga / cut.pcx: 64x64 noise, the first 60 % of
the file."""
import os, random, sys
from PIL import Image

out = sys.argv[1]
Image.new('RGB', (32, 32), (200, 60, 30)).convert('CMYK').save(os.path.join(out, 'cmyk.jpg'), quality=95)

random.seed(1)
noise = Image.frombytes('RGB', (64, 64), bytes(random.randrange(256) for _ in range(64 * 64 * 3)))
for name, kw in (('cut.tga', {'compression': 'tga_rle'}), ('cut.pcx', {})):
    p = os.path.join(out, name)
    noise.save(p, **kw)
    data = open(p, 'rb').read()
    open(p, 'wb').write(data[:len(data) * 6 // 10])
print('written')
