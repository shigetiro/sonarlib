# SPDX-License-Identifier: GPL-3.0-or-later
"""A port's state, its manifest, decompilation and lock, and what more than one command does with it: running the
decompilation's configure, checking the port, and locating its edits for the lock."""

import hashlib
import os
import subprocess
import sys

from . import decomp as dc
from .decomp import Error
from .locate import idle, locate, take
from .manifest import empty_lock, load_manifest, port_files, read_lock, read_override, read_shadow, write_lock


class Port:
    def __init__(self, root):
        self.manifest = load_manifest(root)
        self.decomp = dc.Decomp(self.manifest.decomp, self.manifest.config)
        self._lock = None

    @property
    def lock(self):
        if self._lock is None:
            self._lock = read_lock(self.manifest)
            if self._lock is None:
                raise Error("no port.lock: run 'sl_port.py lock' to write it")
        return self._lock

    def has_lock(self):
        return os.path.exists(self.manifest.lock_path)

    def path(self, relative):
        return os.path.join(self.manifest.root, relative)


def host_command(command):
    """A command of port.toml as this host runs it: one that starts with python3 or python runs with the Python running
    sl_port, which every host has, where Windows has no python3 and macOS may have no python."""
    if command and command[0] in ("python3", "python"):
        return [sys.executable, *command[1:]]
    return list(command)


def run_configure(manifest, root, force=False):
    """Runs the manifest's configure commands in the decompilation at root when objdiff.json or
    compile_commands.json is missing or older than its HEAD or configure.py, or when forced."""
    outputs = [os.path.join(root, "objdiff.json"), os.path.join(root, "compile_commands.json")]
    inputs = [dc.head_file(root), os.path.join(root, "configure.py")]
    newest = max((os.path.getmtime(p) for p in inputs if os.path.exists(p)), default=0)
    if not force and all(os.path.exists(p) and os.path.getmtime(p) >= newest for p in outputs):
        return False
    for command in manifest.configure:
        sys.stderr.write(f"sl_port: running {' '.join(command)} in {root}\n")
        result = subprocess.run(host_command(command), cwd=root, stdout=sys.stderr)
        if result.returncode != 0:
            raise Error(f"the decompilation's configure, {' '.join(command)}, failed with {result.returncode}")
    for path in outputs:
        if not os.path.exists(path):
            raise Error(f"the decompilation's configure wrote no {os.path.basename(path)}")
    return True


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def header_roots(manifest):
    """The folders a shadowed header's include path is under, in order: the include roots, then the stand-ins, each of
    whose headers the host's header at the same include path stands in for, as <stdlib.h> for the console's
    include/clib/stdlib.h when the console's compiler had include/clib on its include path."""
    return list(manifest.include) + [entry for entry in manifest.stand_ins if not entry.startswith("!")]


def include_path(manifest, decomp, path, root=None):
    """(the root, the include path) under root when it holds the decompilation's file path, else under the first of
    header_roots that does, or None."""
    for folder in ([root] if root else []) + header_roots(manifest):
        prefix = folder.rstrip("/") + "/"
        if path.startswith(prefix):
            return folder, path[len(prefix):]
    return None


def original_header(manifest, decomp, include):
    """The decompilation's header at an include path, under the first of header_roots that has one, from the root."""
    for root in header_roots(manifest):
        candidate = root.rstrip("/") + "/" + include
        if os.path.isfile(decomp.path(candidate)):
            return candidate
    return None


def check(port):
    """Raises Error at the first thing wrong with the port against its decompilation."""
    manifest, decomp, lock = port.manifest, port.decomp, port.lock
    if lock["decomp"].get("path") != manifest.decomp_path:
        raise Error(f"port.lock is for the decompilation at {lock['decomp'].get('path')}, port.toml's is at "
                    f"{manifest.decomp_path}")
    head = dc.head(decomp.root)
    pinned = lock["decomp"]["commit"]
    if head != pinned:
        raise Error(f"the decompilation is at {head[:12]}, the lock at {pinned[:12]}: move the pin with "
                    f"'sl_port.py update', or after moving it by hand, 'sl_port.py lock --repin'")
    changed = dc.modified(decomp.root)
    if changed:
        raise Error(f"the decompilation's files are modified, and it is never edited: {', '.join(changed[:5])}")
    for index, entry in enumerate(manifest.stand_ins):
        stand_in = entry.removeprefix("!")
        if dc.blob_at(decomp.root, pinned, stand_in) is None:
            raise Error(f"decomp.stand_ins's {entry!r} is not in the decompilation at {pinned[:12]}")
        if entry.startswith("!") and not any(
                stand_in == earlier or stand_in.startswith(earlier.rstrip("/") + "/")
                for earlier in manifest.stand_ins[:index] if not earlier.startswith("!")):
            raise Error(f"decomp.stand_ins's {entry!r} is under no stand-in before it")

    entries = {entry["file"]: entry for entry in lock["overrides"]}
    files = port_files(manifest, "override")
    for file in files:
        if file not in entries:
            raise Error(f"{file} has no lock entry: run 'sl_port.py lock'")
        tag, _ = read_override(port.path(file))
        entry = entries[file]
        if (tag.module, tag.address_text, tag.kind) != (entry["module"], entry["address"], entry["kind"]):
            raise Error(f"{file}'s tag is not its lock entry's: run 'sl_port.py lock'")
    for file in entries:
        if file not in files:
            raise Error(f"port.lock has {file}, which does not exist: run 'sl_port.py lock'")

    headers = {entry["file"]: entry for entry in lock["headers"]}
    files = port_files(manifest, "include")
    for file in files:
        if file not in headers:
            raise Error(f"{file} has no lock entry: run 'sl_port.py lock'")
        kind, _ = read_shadow(port.path(file))
        entry = headers[file]
        if kind != entry["kind"]:
            raise Error(f"{file}'s tag is not its lock entry's: run 'sl_port.py lock'")
        if not os.path.isfile(decomp.path(entry["original"])):
            raise Error(f"{file} shadows {entry['original']}, which the decompilation does not have")
    for file in headers:
        if file not in files:
            raise Error(f"port.lock has {file}, which does not exist: run 'sl_port.py lock'")

    sources = [entry["source"] for entry in lock["overrides"]]
    blobs = dc.blobs_of(decomp.root, sources + [entry["original"] for entry in lock["headers"]])
    for entry in lock["overrides"]:
        if blobs[entry["source"]] != entry["blob"]:
            raise Error(f"{entry['file']}'s original, {entry['source']}, is not the lock's")
        with open(decomp.path(entry["source"]), "rb") as file:
            raw = file.read()
        text = raw[entry["begin"]:entry["end"]]
        if sha256(text) != entry["text_sha256"]:
            if b"\r\n" in raw and sha256(raw.replace(b"\r\n", b"\n")[entry["begin"]:entry["end"]]) == entry["text_sha256"]:
                raise Error(f"{entry['file']}'s original {entry['source']} is checked out with CRLF line endings; "
                            f"configure git with core.autocrlf=false and core.eol=lf and re-checkout the decompilation")
            raise Error(f"{entry['file']}'s original definition in {entry['source']} is not the lock's")
    for entry in lock["headers"]:
        if blobs[entry["original"]] != entry["base"]:
            raise Error(f"{entry['file']}'s original, {entry['original']}, is not the lock's")

    names = [unit.name for unit in decomp.units]
    for key, patterns in (("replace", manifest.replace), ("leave_out", manifest.leave_out)):
        for pattern in idle(patterns, names):
            raise Error(f"units.{key}'s pattern {pattern!r} takes no unit")
    for entry in lock["overrides"]:
        if take(manifest.replace, entry["unit"]):
            raise Error(f"{entry['file']} is in {entry['unit']}, which units.replace takes")
        if take(manifest.leave_out, entry["unit"]):
            raise Error(f"{entry['file']} is in {entry['unit']}, which units.leave_out takes")


def override_entry(port, decomp, file):
    """The lock entry of an override, located in the decompilation."""
    tag, text = read_override(port.path(file))
    located = locate(decomp, tag.module, tag.section, tag.address, port.manifest.resolve_flags, tag.name, text)
    return entry_of(file, tag, located, decomp)


def entry_of(file, tag, located, decomp):
    blob = dc.blobs_of(decomp.root, [located.source])[located.source]
    return {
        "file": file, "module": tag.module, "address": tag.address_text, "kind": tag.kind,
        "symbol": located.symbol.name, "unit": located.symbol.unit.name, "source": located.source, "blob": blob,
        "begin": located.begin, "end": located.end, "text_sha256": located.sha256,
    }


def header_entry(port, decomp, file):
    kind, _ = read_shadow(port.path(file))
    include = file[len("include/"):]
    original = original_header(port.manifest, decomp, include)
    if original is None:
        raise Error(f"{file} shadows {include}, which no include root or stand-in of the decompilation has")
    return {"file": file, "original": original, "kind": kind,
            "base": dc.blobs_of(decomp.root, [original])[original]}


def write_lock_at_head(port, repin=False):
    """Locates every override and shadowed header at the decompilation's HEAD and writes the lock."""
    manifest, decomp = port.manifest, port.decomp
    head = dc.head(decomp.root)
    if port.has_lock():
        pinned = port.lock["decomp"]["commit"]
        if pinned != head and not repin:
            raise Error(f"the decompilation is at {head[:12]}, the lock at {pinned[:12]}: 'sl_port.py update' "
                        f"moves the pin; 'lock --repin' takes the decompilation's HEAD as it is")
    changed = dc.modified(decomp.root)
    if changed:
        raise Error(f"the decompilation's files are modified, and it is never edited: {', '.join(changed[:5])}")
    lock = empty_lock(manifest.decomp_path, head)
    lock["overrides"] = [override_entry(port, decomp, file) for file in port_files(manifest, "override")]
    lock["headers"] = [header_entry(port, decomp, file) for file in port_files(manifest, "include")]
    write_lock(manifest, lock)
    port._lock = lock
    return lock
