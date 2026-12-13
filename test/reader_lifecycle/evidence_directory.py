"""Keep requested evidence and clean up scratch output when a test exits."""
from contextlib import contextmanager
import os
from pathlib import Path
from tempfile import TemporaryDirectory


@contextmanager
def evidence_directory(variable, prefix):
    configured = os.environ.get(variable)
    if configured:
        output = Path(configured)
        output.mkdir(parents=True, exist_ok=True)
        yield output
    else:
        with TemporaryDirectory(prefix=prefix) as temporary:
            yield Path(temporary)
