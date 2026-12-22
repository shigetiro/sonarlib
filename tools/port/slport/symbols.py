# SPDX-License-Identifier: GPL-3.0-or-later
"""No object, library or program a port links defines or uses a symbol of an API the port must not reach, such as GX
for a port whose every draw goes through seams on the kits: each symbol nm lists, defined or used, against a
pattern."""

import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

from .decomp import Error

# Mach-O puts an underscore before each C name; ELF and 64-bit Windows do not.
_MACHO = sys.platform == "darwin"
_BATCH_SIZE = 128
_BATCH_CHARS = 24000


def _batches(paths):
    out = []
    cur = []
    chars = 0
    for path in paths:
        step = len(path) + 3
        if cur and (len(cur) >= _BATCH_SIZE or chars + step > _BATCH_CHARS):
            out.append(cur)
            cur = []
            chars = 0
        cur.append(path)
        chars += step
    if cur:
        out.append(cur)
    return out


def _parse_names(stdout):
    names = set()
    for line in stdout.splitlines():
        name = line.strip()
        if not name or name.endswith(":"):  # a file or archive member's heading
            continue
        name = name.split("@")[0]
        names.add(name[1:] if _MACHO and name.startswith("_") else name)
    return names


def symbols(nm, path):
    """The names of the symbols the file at path defines or uses, by nm: an archive's members' together, without ELF's
    version (GXInit@V1) or the underscore Mach-O puts before each C name."""
    try:
        result = subprocess.run([nm, "-j", path], capture_output=True, text=True)
    except OSError as error:
        raise Error(f"cannot run {nm}: {error}") from None
    if result.returncode != 0:
        raise Error(f"{nm} failed on {path}:\n{result.stderr.strip()}")
    return _parse_names(result.stdout)


def _check_batch(nm, found, batch):
    """Returns per-file failure strings for batch, scanning the whole batch in one nm call when clean."""
    if len(batch) > 1:
        try:
            result = subprocess.run([nm, "-j", *batch], capture_output=True, text=True)
        except OSError as error:
            raise Error(f"cannot run {nm}: {error}") from None
        if result.returncode == 0 and not any(found.search(name) for name in _parse_names(result.stdout)):
            return []
    failures = []
    for path in batch:
        names = sorted(name for name in symbols(nm, path) if found.search(name))
        if names:
            failures.append(f"{path}: {', '.join(names)}")
    return failures


def check_symbols(pattern, paths, nm="nm"):
    """Raises Error naming each file and each of its symbols that pattern, a regular expression, finds; else the
    number of files checked."""
    try:
        found = re.compile(pattern)
    except re.error as error:
        raise Error(f"symbols: the pattern {pattern!r} is not a regular expression: {error}") from None
    if not paths:
        raise Error("symbols: no files to check")
    batches = _batches(paths)
    workers = min(len(batches), os.cpu_count() or 1, 8)
    if workers <= 1:
        results = [_check_batch(nm, found, batch) for batch in batches]
    else:
        with ThreadPoolExecutor(max_workers=workers) as pool:
            results = list(pool.map(lambda batch: _check_batch(nm, found, batch), batches))
    failures = [line for group in results for line in group]
    if failures:
        raise Error(f"{len(failures)} of {len(paths)} files define or use a symbol {pattern} finds:\n"
                    + "\n".join("  " + line for line in failures))
    return len(paths)
