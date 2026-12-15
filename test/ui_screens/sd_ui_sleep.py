"""Check all sleep screens from Home and an EPUB with no cover, using the public Pretendard UI fixture."""
import argparse
from pathlib import Path
import subprocess

from PIL import Image, ImageChops

from fixtures import bitmap, prepare
from pretendard import PANELS, fixture


def check_picture(folder, mode, book, panel):
    start, sleep = [Image.open(folder / (name + '.png')).convert('L') for name in ('start', 'sleep')]
    w, h = start.size
    # A monochrome underlay can lose its intermediate grays when replayed.
    before, after = [im.point(lambda value: 255 if value < 225 else 0) for im in (start, sleep)]
    # The SSD1677 transparent sleep fixture preserves the page in reverse polarity.
    if mode in (7, 8) and panel == 'ssd1677':
        after = sleep.point(lambda value: 255 if value > 225 else 0)
    ink = after.histogram()[255]
    changed = ImageChops.difference(before, after).getbbox()
    if book and before.crop((0, 0, w, h - 64)).histogram()[255] < 10000:
        raise ValueError(f'{folder}: missing reader page')
    if mode in (0, 3):  # No cover, so Cover falls back to Dark.
        return 0.90 * w * h < ink < 0.995 * w * h and after.getpixel((0, 0)) == 255
    if mode == 1:
        return 0.005 * w * h < ink < 0.1 * w * h and after.getpixel((0, 0)) == 0
    if mode in (2, 4):  # Custom bitmap with four gray levels.
        return 0.4 * w * h < ink < 0.9 * w * h and len(sleep.getcolors()) >= 4
    if mode == 5:
        return ink == 0
    if not changed:
        return False
    left, top, right, bottom = changed
    if mode == 6:
        return right < 80 and top >= h - 64
    # The transparent fixture is centered at native size. Cover + Transparent falls back to it too.
    return (w // 2 - 48 <= left < right <= w // 2 + 48 and
            h // 2 - 64 <= top < bottom <= h // 2 + 64 and right - left >= 72 and bottom - top >= 96)


def run(args, mode, book):
    case = args.out / args.panel / f'{mode}-{"book" if book else "home"}'
    files = fixture(case, dict(sleepScreen=mode, uiFontFamilyName='Pretendard', fontSize=14), 'EN')
    files.append((args.family, '/.fonts'))
    for name in ('sleep.bmp', 'sleep-overlay.bmp'):
        bitmap(case / name, overlay='overlay' in name)
        files.append((case / name, '/'))
    steps = ['timeout:90', 'ready', 'wait-quiet:2']
    if book:
        files.extend(prepare(case, 'reader'))
        steps += ['press:confirm:75', 'wait-quiet:2', 'press:confirm:75', 'wait-log:Page render', 'wait-quiet:2']
    steps += ['shot:start', 'press:power:1600', 'wait-log:Entering deep sleep', 'wait-quiet:1', 'shot:sleep']
    (case / 'steps').write_text('\n'.join(steps) + '\n')
    out = case / 'emu'
    command = [args.tools / 'bin/eink-qemu', 'run', args.build, '--machine', 'x4' if args.panel == 'ssd1677' else 'x3',
               '--qemu', args.tools / 'qemu/bin', '--sleep', 'off', '--rtc', '2026-01-01T09:00:00', '--timeout', '240',
               '--script', case / 'steps', '--no-frames', '--out', out]
    if args.panel == 'uc8279d':
        command += ['--qemu-arg=-global', '--qemu-arg=uc8279.uc8253=off']
    for path, target in files:
        command += ['--put', f'{path}={target}']
    try:
        with (case / 'run.log').open('w') as log:
            subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    finally:
        (out / 'card.img').unlink(missing_ok=True)
    text = (out / 'log.txt').read_text(errors='replace')
    if 'Found family: Pretendard (' not in text or 'Entering deep sleep' not in text or 'Guru Meditation' in text:
        raise RuntimeError(f'{case}: failed to reach deep sleep with Pretendard')
    if not check_picture(out / 'shots', mode, book, args.panel):
        raise RuntimeError(f'{case}: unexpected sleep picture')
    print(case, 'passed', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('tools', 'build', 'family', 'out'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--panel', choices=PANELS, required=True)
    options = parser.parse_args()
    for value in range(9):
        for reading in (False, True):
            run(options, value, reading)
