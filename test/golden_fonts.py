"""Read the original built-in font inputs for frozen host oracles."""
import io
from pathlib import Path
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
REVISION = 'c9330408c0ff5fd22a95d0dbb635b1ff5ffa5dca'


def builtin_headers():
    archive = subprocess.check_output(
        ['git', 'archive', '--format=zip', f'{REVISION}:lib/EpdFont/builtinFonts', '*.h'], cwd=ROOT)
    with zipfile.ZipFile(io.BytesIO(archive)) as headers:
        for name in headers.namelist():
            yield name, headers.read(name)


def extract(directory):
    source = directory / 'builtinFonts'
    source.mkdir(parents=True, exist_ok=True)
    for name, header in builtin_headers():
        (source / name).write_bytes(header)
    return source


if __name__ == '__main__':
    sys.path.insert(0, str(ROOT / 'lib/EpdFont/scripts'))
    from share_builtin_tables import generate

    output = Path(sys.argv[1])
    generate(extract(output), output)
    generate(ROOT / 'lib/EpdFont/builtinFonts', output / 'current')
