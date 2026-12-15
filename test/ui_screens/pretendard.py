"""Exercise the SD UI font picker, fallback and saved selection on C3 panels.

Run with --tools <eink-qemu tools> --build .pio/build/default --out <new folder>.
Requires Pillow. Also requires freetype-py and fonttools unless --family <Pretendard folder> is supplied.
The public OFL files are fetched from the revision in sd-fonts.yaml.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import urllib.request

from PIL import Image

from capture import activity_at, records, save
from fixtures import epub, prepare

ROOT = Path(__file__).resolve().parents[2]
URL = 'https://raw.githubusercontent.com/orioncactus/pretendard/v1.3.9/packages/pretendard/dist/public/static/'
HASHES = {'Regular': '3ffbacde6ab8411f1d2db54bb9b1f0b3ee2a738932033722cf0388c06aed1c93',
          'Bold': '2e91915fab54df71cc9598ebf608b2bdb54c6fe3c066ac61dff0bc44fca71cc7'}
PANELS = ('uc8279d', 'uc8253', 'ssd1677')


def convert(folder):
    folder.mkdir(parents=True, exist_ok=True)
    command = [sys.executable, ROOT / 'lib/EpdFont/scripts/fontconvert_sdcard.py']
    for style, digest in HASHES.items():
        path = folder / f'Pretendard-{style}.otf'
        if not path.exists():
            with urllib.request.urlopen(URL + path.name, timeout=60) as response:
                path.write_bytes(response.read())
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError(f'Unexpected contents of {path}')
        command.extend(['--' + style.lower(), path])
    family = folder / 'Pretendard'
    subprocess.run(command + ['--name', family.name, '--sizes', '8,10,12', '--intervals',
                              'hangul,latin-ext,punctuation,reading,symbols', '--output-dir', family], check=True)
    return family


def run(args, panel, case, screens, files=(), card=None, ui_family='Pretendard'):
    case.mkdir(parents=True, exist_ok=True)
    script = case / 'steps'
    steps = ['timeout:60', 'ready']
    buttons = dict(u='up:75', d='down:75', l='left:75', r='right:75', c='confirm', b='back', C='confirm:1200')
    for label, activity, keys in screens:
        for key in keys:
            steps.append('press:' + buttons[key])
            steps.append('wait-quiet:1')
        if label == 'book':
            steps.append('wait:6')
        steps.extend(['wait:6', 'wait-quiet:2', 'shot:' + label])
    script.write_text('\n'.join(steps) + '\n')
    output = case / 'emu'
    cli = args.tools / 'bin/eink-qemu'
    command = [cli, 'run', args.build, '--machine', 'x4' if panel == 'ssd1677' else 'x3',
               '--qemu', args.tools / 'qemu/bin', '--sleep', 'off', '--rtc', '2026-01-01T09:00:00',
               '--timeout', '300', '--script', script, '--no-frames', '--out', output]
    if panel == 'uc8279d':
        command.extend(['--qemu-arg=-global', '--qemu-arg=uc8279.uc8253=off'])
    if card:
        command.extend(['--sd', card, '--sd-in-place'])
    else:
        card = output / 'card.img'
        command.extend(['--put', f'{args.family}=/.fonts'])
    for path, target in files:
        command.extend(['--put', f'{path}={target}'])
    with (case / 'launch.log').open('w') as log:
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    text = (output / 'log.txt').read_text(errors='replace')
    saved = case / 'saved.json'
    subprocess.run([cli, 'sd', 'get', card, '/.crosspoint/settings.json', saved], check=True)
    settings = json.loads(saved.read_text())
    if settings.get('language') != args.language:
        raise RuntimeError(f'{case}: firmware did not retain {args.language}')
    if settings.get('uiFontFamilyName', '') != ui_family:
        raise RuntimeError(f'{case}: UI font selection did not persist')
    if 'Found family: Pretendard (' not in text:
        raise RuntimeError(f'{case}: Pretendard was not discovered')
    failure = re.search(r'Cannot record list|Cannot build or paint Home|Screen glyph missing|UI pixel miss|'
                        r'UI font .*failed|using built-in|end failed|List stopped at a refused item|'
                        r'Failed to reserve mini bitmap|Guru Meditation|panic.ed|assert failed', text)
    if failure:
        raise RuntimeError(f'{case}: {failure.group()}')
    console = records(output / 'console.jsonl')
    shots = {r['name']: r for r in records(output / 'run.jsonl') if r.get('step') == 'shot'}
    for label, expected, _ in screens:
        actual = activity_at(console, shots[label]['t'])
        if expected != actual:
            raise RuntimeError(f'{case}/{label}: expected {expected}, reached {actual}')
    if 'book' in shots and 'Page render' not in text:
        raise RuntimeError(f'{case}: no reader page')
    if 'toolbar' in shots and 'Reader toolbar bands=' not in text:
        raise RuntimeError(f'{case}: no toolbar paint')
    if 'chosen' in shots:
        # Activity stays Settings even if a popup was never submitted.
        if shots['chosen']['pixels_sha256'] == shots['unchanged']['pixels_sha256']:
            raise RuntimeError(f'{case}: invisible font picker')
        if 'selected' in shots and shots['options']['pixels_sha256'] == shots['files']['pixels_sha256']:
            raise RuntimeError(f'{case}: invisible file options')
    print(case, 'passed', flush=True)
    return card


def fixture(case, settings, language):
    case.mkdir(parents=True)
    save(case / 'settings.json', dict(language=language, sleepTimeoutMinutes=30, **settings))
    save(case / 'state.json', {'showBootScreen': True})
    return [(case / name, '/.crosspoint') for name in ('settings.json', 'state.json')]


def reference(args, panel, case):
    files = fixture(case, dict(uiFontFamilyName='Pretendard'), args.language)
    books = []
    for title in ['안녕 hello', '안녕 א 汉']:
        path = case / (title + '.epub')
        epub(path, title)
        files.append((path, '/'))
        books.append(dict(path='/' + path.name, author='Fixture', title=title, coverBmpPath=''))
    save(case / 'recent.json', {'books': books})
    files.append((case / 'recent.json', '/.crosspoint'))
    card = run(args, panel, case, [
        ('home', 'Home', ''),
        ('files', 'FileBrowser', 'dc'),
        ('connectivity', 'Settings', 'buucdddddc'),
    ], files)
    card.unlink()


def walk(args, panel, case):
    files = fixture(case, dict(readerMenuStyle=1), args.language)
    # Width measurements exceed the 512-codepoint scan. The visible runs fit.
    for row in range(12):
        title = ''.join(chr(0xac00 + ((row * 80 + i) * 71) % 11172) for i in range(72))
        path = case / f'{row:02} {title}.epub'
        epub(path, '안녕 hello' if row == 0 else title)
        files.append((path, '/'))
    picker = 'ucdc' + 'd' * 7 + 'c'
    screens = [
        ('picker', 'Settings', picker),
        ('selected', 'Settings', 'dc'),
        ('home', 'Home', 'bb'),
        ('files', 'FileBrowser', 'dc'),
        ('options', 'FileBrowser', 'C'),
        ('dismiss', 'FileBrowser', 'b'),
        ('home-again', 'Home', 'b'),
        ('library', 'Library', 'dc'),
        ('keyboard', 'KeyboardEntry', 'u'),
        ('leave-library', 'Home', 'bb'),
        ('general', 'Settings', 'uucc'),
        ('language', 'LanguageSelect', 'c'),
        ('display', 'Settings', 'bbdc'),
        ('theme', 'Settings', 'ddddddc'),
        ('reader-settings', 'Settings', 'bbdc'),
        ('text-picker', 'TextSettings', 'c'),
        ('controls', 'Settings', 'bbdc'),
        ('library-settings', 'Settings', 'bdc'),
        ('return-home', 'Home', 'bb'),
        ('open-files', 'FileBrowser', 'dc'),
        ('book', 'EpubReader', 'c'),
        ('toolbar', 'EpubReader', 'c'),
        ('close-toolbar', 'EpubReader', 'b'),
        ('back-home', 'Home', 'b'),
        ('chosen', 'Settings', picker),
        ('unchanged', 'Settings', 'c'),
        ('before-reboot', 'Home', 'bb'),
    ]
    card = run(args, panel, case, screens, files)
    reboot = case.parent / 'reboot'
    run(args, panel, reboot, [('boot', 'Home', ''), ('chosen', 'Settings', picker),
                              ('unchanged', 'Settings', 'c')], card=card)
    # Compare the popup and font row. Other rows can retain partial refresh artifacts.
    def selection(folder, label):
        with Image.open(folder / 'emu/shots' / (label + '.png')) as shot:
            return shot.crop((0, shot.height // 3, shot.width, 2 * shot.height // 3)).convert('L').tobytes()

    for label in ('chosen', 'unchanged'):
        if selection(case, label) != selection(reboot, label):
            raise RuntimeError(f'{case}: {label} changed after reboot')
    if selection(case, 'selected') != selection(reboot, 'unchanged'):
        raise RuntimeError(f'{case}: selected row changed after reboot')


def image_navigation(args, panel, case):
    files = fixture(case, dict(uiFontFamilyName='Pretendard'), args.language)
    files += prepare(case, 'image-siblings')
    run(args, panel, case, [('first', 'BmpViewer', 'cc'), ('next', 'BmpViewer', 'r'),
                            ('previous', 'BmpViewer', 'l')], files)
    # Second.bmp inverts the four-by-four grid. Sample only its black and white tiles.
    for label in ('first', 'next', 'previous'):
        with Image.open(case / 'emu/shots' / (label + '.png')) as shot:
            image = shot.convert('L')
            for row in range(4):
                for col in (row, (row + 1) % 4):
                    x = image.width // 2 - 36 + 24 * col
                    y = image.height // 2 - 48 + 32 * row
                    black = (row == col) == (label == 'next')
                    if panel == 'ssd1677':  # Absolute gray uses the opposite polarity.
                        black = not black
                    value = image.getpixel((x, y))
                    if (black and value > 64) or (not black and value < 200):
                        raise RuntimeError(f'{case}/{label}: wrong sibling bitmap at tile {row}, {col}')


def reader_lookup(args, panel, case, ui_family):
    files = fixture(case, dict(uiFontFamilyName=ui_family, sdFontFamilyName='Pretendard',
                               fontSize=12, dictionaryName='Oracle'), args.language)
    files += prepare(case, 'reader')
    run(args, panel, case, [('book', 'EpubReader', 'cc'),
                            ('select', 'ClipSelection', 'cdddddcc'),
                            ('definition', 'DictionaryDefinition', 'c'),
                            ('back', 'ClipSelection', 'b')], files, ui_family=ui_family)
    if 'Loaded SD card font family: Pretendard' not in (case / 'emu/log.txt').read_text(errors='replace'):
        raise RuntimeError(f'{case}: SD reader font not loaded')

    def page(label):
        with Image.open(case / 'emu/shots' / (label + '.png')) as shot:
            # Ignore the footer and residual gray levels from partial refreshes.
            body = shot.convert('L').crop((0, 0, shot.width, shot.height - 64))
            return body.point(lambda value: 255 if value < 225 else 0)

    back = page('back')
    if back.histogram()[255] < 10000 or back.tobytes() != page('select').tobytes():
        raise RuntimeError(f'{case}: lost reader text behind the selection after Back')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('tools', 'build', 'out'):
        parser.add_argument('--' + option, required=True, type=Path)
    parser.add_argument('--family', type=Path)
    parser.add_argument('--language', default='EN', help='language code compiled into the test firmware')
    parser.add_argument('--panel', choices=PANELS)
    args = parser.parse_args()
    if not args.family:
        args.family = convert(args.out / 'fonts')
    for panel in [args.panel] if args.panel else PANELS:
        case = args.out / panel
        try:
            reference(args, panel, case / 'reference')
            walk(args, panel, case / 'walk')
            image_navigation(args, panel, case / 'images')
            reader_lookup(args, panel, case / 'lookup-builtin', '')
            reader_lookup(args, panel, case / 'lookup-sd', 'Pretendard')
        finally:
            for card in case.glob('*/emu/card.img'):
                card.unlink()
