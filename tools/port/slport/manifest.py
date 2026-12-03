# SPDX-License-Identifier: GPL-3.0-or-later
"""A port's manifest, port.toml, written by hand; its lock, port.lock, written by sl_port.py; and the tags that open
each override and shadowed header."""

import json
import os
import re
import tomllib
from dataclasses import dataclass, field

from .decomp import Error, format_address, parse_address

KINDS = ("seam", "portability", "interpolation", "enhancement", "change")
LOCK_FORMAT = 1

_SCHEMA = {
    "port": {"name": str, "prefix": str},
    "decomp": {"path": str, "config": str, "remote": str, "branch": str, "configure": "commands",
               "include": [str], "resolve_flags": [str], "stand_ins": [str]},
    "units": {"replace": [str], "leave_out": [str]},
    "gate": {"command": [str]},
    "sdk": {"units": [str], "later": [str]},
    # sl_port.py puns: the port's copy helpers, and the types it lays out in the host's order, by name; the port's
    # directories whose units it walks too; the macros the port has made the host's, each with its reason.
    "puns": {"copies": [str], "host_order": [str], "units": [str], "macros": "reasons"},
}
# [rewrite.<pass>]: each rewrite pass's keys (rewrite.py, D54).
_REWRITE = {"host64": {"unsigned": str, "signed": str, "keep": [str]},
            "layout": {"allocators": [str], "aggregate_alignment": int, "in_bounds": [str], "punned": [str],
                       "data": [str], "byte_counts": [str], "bytes": [str], "pools": [str]},
            "convert": {"function": str, "include": str, "reviewed": [str], "fctiwz_function": str,
                        "fctiwz_include": str, "fctiwz_reviewed": [str]}}
_REQUIRED = {"port": ("name", "prefix"), "decomp": ("path", "config", "configure")}


@dataclass
class Manifest:
    root: str
    name: str
    prefix: str
    decomp_path: str
    config: str
    remote: str = "origin"
    branch: str = ""
    configure: list = field(default_factory=list)  # each command a list of arguments
    include: list = field(default_factory=list)
    resolve_flags: list = field(default_factory=list)
    stand_ins: list = field(default_factory=list)  # the decompilation's stand-ins for the host's headers
    replace: list = field(default_factory=list)
    leave_out: list = field(default_factory=list)
    gate: list = field(default_factory=list)
    sdk_units: list = field(default_factory=list)  # the SDK's units, by pattern, for sl_port.py sdk
    sdk_later: list = field(default_factory=list)  # the SDK's units whose functions the port defines later
    rewrite: dict = field(default_factory=dict)  # a rewrite pass's name: its table in [rewrite]
    puns_copies: list = field(default_factory=list)  # the port's copy helpers, for sl_port.py puns
    puns_host_order: list = field(default_factory=list)  # the types the port lays out in the host's order
    puns_units: list = None  # the port's directories whose units puns walks; None: the layout's (puns.UNITS)
    puns_macros: dict = field(default_factory=dict)  # the macros the port has made the host's: each one's reason

    @property
    def decomp(self):
        return os.path.normpath(os.path.join(self.root, self.decomp_path))

    @property
    def toml(self):
        return os.path.join(self.root, "port.toml")

    @property
    def lock_path(self):
        return os.path.join(self.root, "port.lock")


def _strings(value, where):
    if not isinstance(value, list) or not all(isinstance(item, str) for item in value):
        raise Error(f"port.toml: {where} must be a list of strings")
    return list(value)


def _commands(value, where):
    """One command, a list of strings, or several, a list of them."""
    if isinstance(value, list) and value and all(isinstance(item, list) for item in value):
        commands = [_strings(item, where) for item in value]
    else:
        commands = [_strings(value, where)]
    if not all(commands):
        raise Error(f"port.toml: {where} has an empty command")
    return commands


def load_manifest(root):
    path = os.path.join(root, "port.toml")
    try:
        with open(path, "rb") as file:
            text = file.read().decode()
    except (OSError, UnicodeDecodeError) as error:
        raise Error(f"cannot read {path}: {error}")
    return parse_manifest(root, text)


def parse_manifest(root, text):
    """The manifest port.toml's text gives, for the port at root."""
    try:
        data = tomllib.loads(text)
    except tomllib.TOMLDecodeError as error:
        raise Error(f"port.toml: {error}")
    values = {}
    rewrite = {}
    tables = data.pop("rewrite", {})
    if not isinstance(tables, dict):
        raise Error("port.toml: rewrite must be a table of passes' tables")
    for name, entries in tables.items():
        if name not in _REWRITE:
            raise Error(f"port.toml: unknown rewrite pass [rewrite.{name}]")
        if not isinstance(entries, dict):
            raise Error(f"port.toml: rewrite.{name} must be a table")
        for key, value in entries.items():
            kind = _REWRITE[name].get(key)
            if kind is None:
                raise Error(f"port.toml: unknown key rewrite.{name}.{key}")
            if kind is str and not isinstance(value, str):
                raise Error(f"port.toml: rewrite.{name}.{key} must be a string")
            if kind is int and (not isinstance(value, int) or isinstance(value, bool) or value < 0
                                or value & (value - 1)):
                raise Error(f"port.toml: rewrite.{name}.{key} must be 0 or a power of two")
            if kind is not str and kind is not int:
                value = _strings(value, f"rewrite.{name}.{key}")
        rewrite[name] = dict(entries)
    for table, entries in data.items():
        if table not in _SCHEMA:
            raise Error(f"port.toml: unknown table [{table}]")
        if not isinstance(entries, dict):
            raise Error(f"port.toml: {table} must be a table")
        for key, value in entries.items():
            kind = _SCHEMA[table].get(key)
            where = f"{table}.{key}"
            if kind is None:
                raise Error(f"port.toml: unknown key {where}")
            if kind is str:
                if not isinstance(value, str):
                    raise Error(f"port.toml: {where} must be a string")
            elif kind == "commands":
                value = _commands(value, where)
            elif kind == "reasons":
                if not isinstance(value, dict) or not all(isinstance(name, str) and name and isinstance(reason, str)
                                                          and reason.strip() for name, reason in value.items()):
                    raise Error(f"port.toml: {where} must be a table of names, each with its reason")
                value = dict(value)
            else:
                value = _strings(value, where)
            values[where] = value
    for table, keys in _REQUIRED.items():
        for key in keys:
            if f"{table}.{key}" not in values:
                raise Error(f"port.toml: {table}.{key} is required")
    prefix = values["port.prefix"]
    if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", prefix):
        raise Error(f"port.toml: port.prefix {prefix!r} is not a CMake name")
    return Manifest(
        root=os.path.abspath(root),
        name=values["port.name"],
        prefix=prefix,
        decomp_path=values["decomp.path"],
        config=values["decomp.config"],
        remote=values.get("decomp.remote", "origin"),
        branch=values.get("decomp.branch", ""),
        configure=values["decomp.configure"],
        include=values.get("decomp.include", []),
        resolve_flags=values.get("decomp.resolve_flags", []),
        stand_ins=values.get("decomp.stand_ins", []),
        replace=values.get("units.replace", []),
        leave_out=values.get("units.leave_out", []),
        gate=values.get("gate.command", []),
        sdk_units=values.get("sdk.units", []),
        sdk_later=values.get("sdk.later", []),
        rewrite=rewrite,
        puns_copies=values.get("puns.copies", []),
        puns_host_order=values.get("puns.host_order", []),
        puns_units=values.get("puns.units"),
        puns_macros=values.get("puns.macros", {}),
    )


# The lock


def empty_lock(path, commit):
    return {"format": LOCK_FORMAT, "decomp": {"path": path, "commit": commit}, "overrides": [], "headers": []}


def read_lock(manifest):
    try:
        with open(manifest.lock_path, encoding="utf-8") as file:
            lock = json.load(file)
    except FileNotFoundError:
        return None
    except (OSError, ValueError) as error:
        raise Error(f"cannot read port.lock: {error}")
    if not isinstance(lock, dict) or lock.get("format") != LOCK_FORMAT:
        raise Error(f"port.lock: not format {LOCK_FORMAT}")
    lock.setdefault("overrides", [])
    lock.setdefault("headers", [])
    return lock


def lock_text(lock):
    lock = dict(lock)
    lock["overrides"] = sorted(lock["overrides"], key=lambda entry: entry["file"])
    lock["headers"] = sorted(lock["headers"], key=lambda entry: entry["file"])
    return json.dumps(lock, sort_keys=True, indent=2) + "\n"


def write_lock(manifest, lock):
    write_if_changed(manifest.lock_path, lock_text(lock).encode())


def write_if_changed(path, data):
    """Writes bytes to path unless it already holds them; True when it wrote."""
    try:
        with open(path, "rb") as file:
            if file.read() == data:
                return False
    except OSError:
        pass
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "wb") as file:
        file.write(data)
    return True


# The tags

_OVERRIDE = re.compile(rb"^// sonar-override: (\S+) (\S+) (\S+)(?: name (\S+))?[ \t]*\r?$")
_SHADOW = re.compile(rb"^// sonar-shadow: (\S+)[ \t]*\r?$")


@dataclass
class Tag:
    module: str
    section: str
    address: int
    kind: str
    name: str | None

    @property
    def address_text(self):
        return format_address(self.section, self.address)

    def line(self):
        name = f" name {self.name}" if self.name else ""
        return f"// sonar-override: {self.module} {self.address_text} {self.kind}{name}\n"


def split_first_line(data):
    """(the first line without its end, the rest after it)."""
    end = data.find(b"\n")
    return (data, b"") if end < 0 else (data[:end], data[end + 1:])


def read_override(path):
    """(Tag, the definition's bytes after the tag's line)."""
    try:
        with open(path, "rb") as file:
            data = file.read()
    except OSError as error:
        raise Error(f"cannot read {path}: {error}")
    return parse_override(data, path)


def parse_override(data, where):
    first, rest = split_first_line(data)
    match = _OVERRIDE.match(first)
    if not match:
        raise Error(f"{where}: the first line is not '// sonar-override: <module> <address> <kind> [name <name>]'")
    kind = match.group(3).decode()
    if kind not in KINDS:
        raise Error(f"{where}: the kind {kind!r} is not one of {', '.join(KINDS)}")
    section, address = parse_address(match.group(2).decode())
    name = match.group(4).decode() if match.group(4) else None
    return Tag(match.group(1).decode(), section, address, kind, name), rest


def read_shadow(path):
    """(kind, the header's bytes after the tag's line)."""
    try:
        with open(path, "rb") as file:
            data = file.read()
    except OSError as error:
        raise Error(f"cannot read {path}: {error}")
    first, rest = split_first_line(data)
    match = _SHADOW.match(first)
    if not match:
        raise Error(f"{path}: the first line is not '// sonar-shadow: <kind>'")
    kind = match.group(1).decode()
    if kind not in KINDS:
        raise Error(f"{path}: the kind {kind!r} is not one of {', '.join(KINDS)}")
    return kind, rest


def port_files(manifest, folder):
    """Each file under the port's folder, as a path from the port's root with '/', sorted; dot files left out."""
    base = os.path.join(manifest.root, folder)
    found = []
    for directory, folders, files in os.walk(base):
        folders[:] = sorted(f for f in folders if not f.startswith("."))
        for name in files:
            if not name.startswith("."):
                found.append(os.path.relpath(os.path.join(directory, name), manifest.root).replace(os.sep, "/"))
    return sorted(found)
