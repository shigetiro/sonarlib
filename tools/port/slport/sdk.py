# SPDX-License-Identifier: GPL-3.0-or-later
"""The SDK functions a port's game calls that its glue does not define.

The SDK's functions are the global functions of symbols.txt in the units the manifest's [sdk] units take; those in
the units [sdk] later takes are left out. The game is the units the port compiles that are not the SDK's,
and a call is a use of the function's name in their sources, outside comments and literals, or of a macro that a
header in the decompilation's include roots defines on it (OSAlloc for OSAllocFromHeap). The glue's functions are the
global symbols its libraries or objects define, by nm."""

import bisect
import collections
import os
import re
import subprocess
import sys

from . import overlay
from .decomp import Error
from .locate import take

# Mach-O puts an underscore before each C name; ELF and 64-bit Windows do not.
_MACHO = sys.platform == "darwin"
_STRIP = re.compile(r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", re.S)
_NAME = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_][A-Za-z0-9_]*)(.*)$", re.M)
_HEADERS = (".h", ".hpp", ".hh", ".inc")


def _code(path):
    """The text of a source without its comments and literals, its continued lines joined."""
    with open(path, encoding="latin-1") as file:
        text = file.read()
    return _STRIP.sub(" ", text.replace("\\\r\n", "").replace("\\\n", ""))


def _unit_of_split(units, module, split_path):
    """The one unit of units for a split, as decomp.unit_of finds it, or None."""
    stem = split_path.rsplit(".", 1)[0] if "." in split_path.rsplit("/", 1)[-1] else split_path
    found = [u for u in units if u.endswith("/" + stem) or u == stem]
    if len(found) > 1:
        found = [u for u in found if u.startswith(module + "/")]
    return found[0] if len(found) == 1 else None


def sdk_functions(manifest, decomp):
    """{name: unit} for each global function the SDK's units define."""
    if not manifest.sdk_units:
        raise Error("port.toml has no [sdk] units naming the SDK's units")
    units = [unit.name for unit in decomp.units if take(manifest.sdk_units, unit.name)]
    if not units:
        raise Error("[sdk] units takes none of the decompilation's units")
    functions = {}
    for module in decomp.modules:
        ranges = collections.defaultdict(list)  # section: [(start, end, unit)], sorted
        for path, sections in decomp.splits(module):
            unit = _unit_of_split(units, module, path)
            if unit is not None:
                for section, (start, end) in sections.items():
                    ranges[section].append((start, end, unit))
        for section in ranges:
            ranges[section].sort()
        starts = {section: [r[0] for r in found] for section, found in ranges.items()}
        for (section, address), (name, attributes) in decomp.symbols(module).items():
            if attributes.get("type") != "function" or attributes.get("scope") == "local" or section not in ranges:
                continue
            index = bisect.bisect_right(starts[section], address) - 1
            if index >= 0 and address < ranges[section][index][1]:
                functions.setdefault(name, ranges[section][index][2])
    return functions


def _aliases(manifest, decomp, names):
    """{macro: {function}} for each macro a header in the include roots defines with an SDK function in its body."""
    aliases = {}
    for root in manifest.include:
        for directory, _, files in os.walk(decomp.path(root)):
            for file in sorted(files):
                if not file.endswith(_HEADERS):
                    continue
                for match in _DEFINE.finditer(_code(os.path.join(directory, file))):
                    used = names.intersection(_NAME.findall(match.group(2)))
                    if used and match.group(1) not in names:
                        aliases.setdefault(match.group(1), set()).update(used)
    return aliases


def game_uses(manifest, decomp, functions):
    """{function: uses} in the sources of the units the port compiles that are not the SDK's."""
    names = set(functions)
    aliases = _aliases(manifest, decomp, names)
    sdk = set(functions.values())
    by_name = {unit.name: unit for unit in decomp.units}
    uses = collections.Counter()
    for name in overlay.unit_sets(manifest, decomp).units:
        if name in sdk or take(manifest.sdk_units, name):
            continue
        for token in _NAME.findall(_code(decomp.path(by_name[name].source))):
            if token in names:
                uses[token] += 1
            for function in aliases.get(token, ()):
                uses[function] += 1
    return uses


def defined_symbols(nm, paths):
    """The C names the libraries or objects at paths define globally, by nm: on macOS each symbol without the underscore
    Mach-O puts before a C name."""
    defined = set()
    for path in paths:
        try:
            result = subprocess.run([nm, "-g", "--defined-only", "--format=just-symbols", path], capture_output=True,
                                    text=True)
        except OSError as error:
            raise Error(f"cannot run {nm}: {error}") from None
        if result.returncode != 0:
            raise Error(f"{nm} failed on {path}:\n{result.stderr.strip()}")
        for line in result.stdout.splitlines():
            symbol = line.strip()
            if symbol:
                defined.add(symbol[1:] if _MACHO and symbol.startswith("_") else symbol)
    return defined


def check_sdk(manifest, decomp, libraries, nm="nm"):
    """([(name, uses)] the game calls and the glue lacks, most used first, and how many it calls that the glue
    defines; those in the units [sdk] later takes are in neither."""
    if not libraries:
        raise Error("sdk: no glue libraries or objects to read")
    functions = sdk_functions(manifest, decomp)
    uses = game_uses(manifest, decomp, functions)
    defined = defined_symbols(nm, libraries)
    missing, present = [], 0
    for name, count in uses.items():
        if take(manifest.sdk_later, functions[name]):
            continue
        if name in defined:
            present += 1
        else:
            missing.append((name, count))
    missing.sort(key=lambda item: (-item[1], item[0]))
    return missing, present
