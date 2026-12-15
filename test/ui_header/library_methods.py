"""Compose the production Library painter and its frozen parent for pixel comparison."""
from pathlib import Path
import sys

root, output = map(Path, sys.argv[1:])
source = (root / "src/activities/library/LibraryListActivity.cpp").read_text()
start = source.index("void LibraryListActivity::paintHeader(")
end = source.index("\nMappedInputManager::Labels LibraryListActivity::footerLabels()", start)
parent = (root / "test/ui_header/native_oracle/library-paint-header.txt").read_text()
output.write_text(
    source[start:end].replace("LibraryListActivity::", "HeaderOwner::")
    + parent.replace("LibraryListActivity::paintHeader", "HeaderOwner::paintBaseline")
)
