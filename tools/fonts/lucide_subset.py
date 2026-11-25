#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes third_party/fonts/lucide/lucide-sonar.ttf: the icons the overlay draws, from Lucide's official release.

The overlay (src/core/ui) draws a few of Lucide's icons by their code points in Lucide's icon font. The whole font is
986 KB, so sonarlib keeps a subset of it holding those glyphs alone, at their code points. This script makes that
subset from the release's zip (https://github.com/lucide-icons/lucide/releases/download/1.70.0/lucide-font-1.70.0.zip),
checked by its SHA-256, with fontTools' subsetter, and checks the subset against the file kept, or writes it.

    python3 -I tools/fonts/lucide_subset.py <lucide-font-1.70.0.zip> [--write]

The icons' names are ICONS below; src/core/ui/layout.cpp and src/core/ui/rml/overlay.rml use their code points.
"""

import hashlib
import io
import json
import pathlib
import sys
import zipfile

from fontTools import subset
from fontTools.ttLib import TTFont

ZIP_SHA256 = "456d114d4cf5702349ae4471818e5b2705eeb304ef67591c93076328c48c123c"

# The icons the overlay draws: its pages', its footer's and its controls', and a PlayStation pad's face buttons.
ICONS = [
    "activity",
    "chevron-down",
    "chevron-left",
    "chevron-right",
    "circle",
    "copy",
    "download",
    "gamepad-2",
    "image",
    "layers",
    "monitor",
    "refresh-cw",
    "rotate-ccw",
    "save",
    "shapes",
    "sliders-horizontal",
    "trash-2",
    "triangle",
    "undo-2",
    "upload",
    "volume-2",
    "x",
]

KEPT = pathlib.Path(__file__).resolve().parents[2] / "third_party" / "fonts" / "lucide" / "lucide-sonar.ttf"


def make(zip_path):
    data = pathlib.Path(zip_path).read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if digest != ZIP_SHA256:
        sys.exit(f"{zip_path}: SHA-256 {digest}, not Lucide 1.70.0's font zip ({ZIP_SHA256})")
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        codepoints = json.loads(archive.read("lucide-font/codepoints.json"))
        font = TTFont(io.BytesIO(archive.read("lucide-font/lucide.ttf")), recalcTimestamp=False)
    missing = [name for name in ICONS if name not in codepoints]
    if missing:
        sys.exit(f"not in Lucide 1.70.0: {', '.join(missing)}")
    options = subset.Options()
    options.layout_features = []
    options.name_IDs = ["*"]
    options.notdef_outline = True
    options.recalc_timestamp = False
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=[codepoints[name] for name in ICONS])
    subsetter.subset(font)
    out = io.BytesIO()
    font.save(out)
    return out.getvalue(), {name: codepoints[name] for name in ICONS}


def main():
    if len(sys.argv) not in (2, 3) or (len(sys.argv) == 3 and sys.argv[2] != "--write"):
        sys.exit(__doc__)
    made, points = make(sys.argv[1])
    for name, point in points.items():
        print(f"{name}: U+{point:04X}")
    if len(sys.argv) == 3:
        KEPT.write_bytes(made)
        print(f"wrote {KEPT} ({len(made)} bytes)")
    elif not KEPT.exists() or KEPT.read_bytes() != made:
        sys.exit(f"{KEPT} is not the subset made from the zip: run with --write")
    else:
        print(f"{KEPT} is the subset made from the zip ({len(made)} bytes)")


if __name__ == "__main__":
    main()
