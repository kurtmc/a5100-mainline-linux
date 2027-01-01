"""Does each file of a row have its own picture? Photos that wait as raw pictures could get the picture of another one, and nobody sees it if the scene stands still.

row_check.py PHOTO..   files of "wish apart=2 series=6" (mainline/initramfs/wish.c), of a scene where nothing moves. Each was ordered with another brightness, and its EXIF data says which. Ends with 1 if a picture does not fit.
It looks at squares of 100 x 100 points that are neither dark nor bright in any of the photos. Between two photos they have to differ by what the EXIF data say, at least half of it and at most twice that, because the curve of a JPEG picture is not straight.
Damaged places inside a picture are not its work, build/live/tools/bands.py looks for them."""
import sys, numpy as np
from PIL import Image
LINEAR = np.where(np.arange(256) <= 10, np.arange(256) / 255 / 12.92, ((np.arange(256) / 255 + 0.055) / 1.055) ** 2.4)
def read(f):
    i = Image.open(f); more = float(i.getexif().get_ifd(0x8769)[0x9204]); x = np.asarray(i.convert('L')); h, w = (n // 100 for n in x.shape)
    return more, LINEAR[x[:h * 100, :w * 100]].reshape(h, 100, w, 100).mean((1, 3)), x[:h * 100, :w * 100].reshape(h, 100, w, 100).mean((1, 3))
photos = sorted((*read(f), f.split('/')[-1]) for f in sys.argv[1:]) if len(sys.argv) > 2 else sys.exit(__doc__)
good = np.all([(p[2] > 25) & (p[2] < 225) for p in photos], 0); bad = good.sum() < 50
if bad: print('only %d squares are neither dark nor bright: another scene or another exposure' % good.sum())
for a, b in zip(photos, photos[1:]):
    want = b[0] - a[0]; is_ = float(np.median(np.log2(b[1][good] / a[1][good]))) if good.any() else 0; fits = want > 0 and want / 2 <= is_ <= want * 2; bad |= not fits
    print('%s to %s: %+.2f stops ordered, %+.2f in the picture%s' % (a[3], b[3], want, is_, '' if fits else ': WRONG PICTURE'))
sys.exit(bool(bad))
