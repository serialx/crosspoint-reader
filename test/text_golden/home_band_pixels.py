"""Feed live Rust Home layouts to the full-paint and band-paint fixtures."""
import subprocess
import sys
import tempfile
from pathlib import Path

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / 'home-scenes'
    with path.open('wb') as stream:
        subprocess.run([sys.argv[1], '--bands'], stdout=stream, check=True)
        if 'guard' in sys.argv[3:]:
            subprocess.run([Path(sys.argv[1]).with_name('home-grid'), '--bands'], stdout=stream, check=True)
    subprocess.run([sys.argv[2], path, *sys.argv[3:]], check=True)
