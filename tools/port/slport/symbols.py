# SPDX-License-Identifier: GPL-3.0-or-later
"""No object, library or program a port links defines or uses a symbol of an API the port must not reach, such as GX
for a port whose every draw goes through seams on the kits: each symbol nm lists, defined or used, against a
pattern."""

import re
import subprocess
import sys

from .decomp import Error

# Mach-O puts an underscore before each C name; ELF and 64-bit Windows do not.
_MACHO = sys.platform == "darwin"


def symbols(nm, path):
    """The names of the symbols the file at path defines or uses, by nm: an archive's members' together, without ELF's
    version (GXInit@V1) or the underscore Mach-O puts before each C name."""
    try:
        result = subprocess.run([nm, "--format=just-symbols", path], capture_output=True, text=True)
    except OSError as error:
        raise Error(f"cannot run {nm}: {error}") from None
    if result.returncode != 0:
        raise Error(f"{nm} failed on {path}:\n{result.stderr.strip()}")
    names = set()
    for line in result.stdout.splitlines():
        name = line.strip()
        if not name or name.endswith(":"):  # an archive member's heading
            continue
        name = name.split("@")[0]
        names.add(name[1:] if _MACHO and name.startswith("_") else name)
    return names


def check_symbols(pattern, paths, nm="nm"):
    """Raises Error naming each file and each of its symbols that pattern, a regular expression, finds; else the
    number of files checked."""
    try:
        found = re.compile(pattern)
    except re.error as error:
        raise Error(f"symbols: the pattern {pattern!r} is not a regular expression: {error}") from None
    if not paths:
        raise Error("symbols: no files to check")
    failures = []
    for path in paths:
        names = sorted(name for name in symbols(nm, path) if found.search(name))
        if names:
            failures.append(f"{path}: {', '.join(names)}")
    if failures:
        raise Error(f"{len(failures)} of {len(paths)} files define or use a symbol {pattern} finds:\n"
                    + "\n".join("  " + line for line in failures))
    return len(paths)
