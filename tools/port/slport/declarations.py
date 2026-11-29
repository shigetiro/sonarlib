# SPDX-License-Identifier: GPL-3.0-or-later
"""Declarations that disagree from one unit to another: the warnings of GCC's LTO link of a port's units,
-Wlto-type-mismatch's (a name declared with two types) and -Wodr's (a C++ class, enum or vtable defined two ways),
against a list of those a review has read.

The link writes its diagnostics as SARIF (-fdiagnostics-add-output=sarif:file=<path>, GCC 15). Each warning is keyed
by its kind, the name it quotes first and the set of files it and its notes are in, each file as the port names it:
under the port's root by its path there (decomp/..., override/..., include/...), a file of the overlay tree by the
decompilation's path it stands for, and one of sonarlib by sonarlib/<its path>. No line is in the key, so an edit that
moves a declaration leaves its entry as it was.

The reviewed list is a TOML file of [[reviewed]] tables, each with `warning` ("lto-type-mismatch" or "odr"), `name`,
`files` and a `reason`, and `fixed_by`, the port's files that make the original's value on the host, when the
disagreement changes one; `count`, when more than one warning has the entry's key (as GCC gives one for each of a
template's specializations), is how many. A warning no entry names fails the check, and so does an entry no warning
matches, or more warnings or fewer than its count: once the decompilation agrees with itself, its entry leaves the
list.
"""

import json
import os
import re
import tomllib
from collections import Counter
from dataclasses import dataclass, field

from .decomp import Error

KINDS = {"-Wlto-type-mismatch": "lto-type-mismatch", "-Wodr": "odr"}
_NAME = re.compile(r"[‘'`]([^’']+)[’']")
_SONARLIB = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))


@dataclass
class Found:
    kind: str
    name: str
    files: tuple
    message: str
    where: str  # file:line of the warning
    notes: list = field(default_factory=list)  # (file:line, text)

    @property
    def key(self):
        return (self.kind, self.name, self.files)


def port_path(path, port_root, out):
    """A diagnostic's file as the port names it (the module's docstring)."""
    path = os.path.realpath(path)
    tree = os.path.realpath(os.path.join(out, "tree")) + os.sep
    root = os.path.realpath(port_root) + os.sep
    if path.startswith(tree):
        return "decomp/" + path[len(tree):].replace(os.sep, "/")
    if path.startswith(root):
        return path[len(root):].replace(os.sep, "/")
    sonarlib = os.path.realpath(_SONARLIB) + os.sep
    if path.startswith(sonarlib):
        return "sonarlib/" + path[len(sonarlib):].replace(os.sep, "/")
    return path


def _location(location, base):
    physical = location.get("physicalLocation", {})
    uri = physical.get("artifactLocation", {}).get("uri")
    if not uri:
        return None, 0
    if uri.startswith("file://"):
        uri = uri[len("file://"):]
    return os.path.join(base, uri), physical.get("region", {}).get("startLine", 0)


def read_sarif(path, port_root, out):
    """The warnings of the kinds checked in a SARIF file, each with its notes: those GCC gives as the warning's related
    locations, and those it gives as results of their own after it."""
    try:
        with open(path, encoding="utf-8") as file:
            data = json.load(file)
    except (OSError, ValueError) as error:
        raise Error(f"declarations: cannot read {path}: {error}") from None
    base = os.path.dirname(os.path.abspath(path))
    found = []
    current = None

    def place(location):
        file, line = _location(location, base)
        return (port_path(file, port_root, out), line) if file else (None, 0)

    for run in data.get("runs", []):
        for result in run.get("results", []):
            text = result.get("message", {}).get("text", "")
            locations = [place(location) for location in result.get("locations", [])]
            related = [(place(location), location.get("message", {}).get("text", ""))
                       for location in result.get("relatedLocations", [])]
            if result.get("level") == "note" or result.get("ruleId") == "note":
                if current is not None:
                    current.notes.extend((spot, text) for spot in locations[:1])
                    current.notes.extend(related)
                continue
            kind = KINDS.get(result.get("ruleId"))
            if kind is None:
                current = None
                continue
            name = _NAME.search(text)
            file, line = locations[0] if locations else (None, 0)
            current = Found(kind, name.group(1) if name else text, (), text, f"{file}:{line}", list(related))
            found.append(current)
    for item in found:
        files = {item.where.rsplit(":", 1)[0]} | {spot[0] for spot, _ in item.notes if spot[0]}
        item.files = tuple(sorted(files - {"None"}))
    return found


@dataclass
class Entry:
    kind: str
    name: str
    files: tuple
    reason: str
    fixed_by: tuple
    count: int = 1

    @property
    def key(self):
        return (self.kind, self.name, self.files)


def read_reviewed(path, port_root):
    """The reviewed list's entries, checked: each kind known, a reason given, each file of fixed_by in the port."""
    try:
        with open(path, "rb") as file:
            data = tomllib.load(file)
    except (OSError, tomllib.TOMLDecodeError) as error:
        raise Error(f"declarations: cannot read {path}: {error}") from None
    entries = []
    for index, table in enumerate(data.get("reviewed", [])):
        where = f"{path}: reviewed entry {index + 1}"
        unknown = set(table) - {"warning", "name", "files", "reason", "fixed_by", "count"}
        if unknown:
            raise Error(f"{where} has keys no entry takes: {', '.join(sorted(unknown))}")
        kind, name, files = table.get("warning"), table.get("name"), table.get("files")
        if kind not in KINDS.values():
            raise Error(f"{where}: warning must be one of {', '.join(KINDS.values())}")
        if not isinstance(name, str) or not name:
            raise Error(f"{where}: name must be the name the warning quotes")
        if not isinstance(files, list) or not files or not all(isinstance(item, str) for item in files):
            raise Error(f"{where}: files must list the files the warning and its notes are in")
        reason = table.get("reason")
        if not isinstance(reason, str) or not reason.strip():
            raise Error(f"{where} ({name}): a reason is required")
        fixed_by = table.get("fixed_by", [])
        if not isinstance(fixed_by, list) or not all(isinstance(item, str) for item in fixed_by):
            raise Error(f"{where} ({name}): fixed_by must list the port's files that fix it")
        for item in fixed_by:
            if not os.path.exists(os.path.join(port_root, item)):
                raise Error(f"{where} ({name}): fixed_by names {item}, which the port does not have")
        count = table.get("count", 1)
        if "count" in table and (not isinstance(count, int) or isinstance(count, bool) or count < 2):
            raise Error(f"{where} ({name}): count must be the number of warnings with the entry's key, 2 or more")
        entries.append(Entry(kind, name, tuple(sorted(set(files))), reason, tuple(fixed_by), count))
    keys = [entry.key for entry in entries]
    for key in sorted({key for key in keys if keys.count(key) > 1}):
        raise Error(f"{path}: {key[0]} {key[1]} in {', '.join(key[2])} is listed twice")
    return entries


def check_declarations(sarif, reviewed, port_root, out):
    """(the warnings found, the entries) when every warning is listed and every entry matches its count of them; else
    raises Error naming each warning not listed, with its notes, and each entry stale."""
    found = read_sarif(sarif, port_root, out)
    entries = read_reviewed(reviewed, port_root)
    listed = {entry.key: entry.count for entry in entries}
    seen = Counter(item.key for item in found)
    new, taken = [], Counter()
    for item in found:
        taken[item.key] += 1
        if taken[item.key] > listed.get(item.key, 0):
            new.append(item)
    stale = [entry for entry in entries if seen[entry.key] < entry.count]
    if new or stale:
        lines = []
        for item in new:
            lines.append(f"  {item.where}: {item.message} [{item.kind}]")
            lines.extend(f"    {spot[0]}:{spot[1]}: {text}" for spot, text in item.notes if spot[0])
            lines.append(f"    the entry: warning = \"{item.kind}\", name = \"{item.name}\", files = "
                         f"[{', '.join(json.dumps(file) for file in item.files)}]")
        for entry in stale:
            matched = seen[entry.key]
            which = f"which {matched} of its {entry.count} warnings match" if matched else "which no warning matches"
            lines.append(f"  stale: {entry.kind} {entry.name} in {', '.join(entry.files)}, {which}")
        raise Error(f"declarations: {len(new)} warning{'' if len(new) == 1 else 's'} of GCC's LTO not in {reviewed}, "
                    f"and {len(stale)} entr{'y' if len(stale) == 1 else 'ies'} stale. A declaration that disagrees "
                    f"is fixed where it changes a value and listed with its reason; a stale entry leaves the "
                    f"list:\n" + "\n".join(lines))
    return found, entries
