# SPDX-License-Identifier: GPL-3.0-or-later
"""Moving a port's pin to a new commit of its decompilation: each edit located again and, where its original
changed, merged three ways; the units reported; then the pin moved and the gate run, everything restored when it
fails."""

import os
import re
import shutil
import subprocess
import sys
import tempfile

from . import decomp as dc
from .decomp import Error
from .locate import idle, locate, take
from .manifest import (empty_lock, load_manifest, lock_text, parse_manifest, parse_override, read_override,
                       read_shadow, split_first_line, write_if_changed)
from .port import check, entry_of, host_command, include_path, original_header, run_configure, sha256

MARKERS = (b"<<<<<<< ", b"=======", b">>>>>>> ")


def has_markers(data):
    return any(line.startswith(marker) for line in data.splitlines() for marker in MARKERS)


def merge(ours, base, theirs, labels):
    """git merge-file of three texts: (the merged bytes, the count of conflicts)."""
    with tempfile.TemporaryDirectory(prefix="sl_port-merge-") as folder:
        paths = []
        for name, data in (("ours", ours), ("base", base), ("theirs", theirs)):
            path = os.path.join(folder, name)
            with open(path, "wb") as file:
                file.write(data)
            paths.append(path)
        command = ["git", "merge-file", "-p"]
        for label in labels:
            command += ["-L", label]
        result = subprocess.run(command + paths, capture_output=True)
    if result.returncode < 0 or result.returncode > 127:
        raise Error(f"git merge-file failed: {result.stderr.decode(errors='replace').strip()}")
    return result.stdout, result.returncode


def line_ended(data):
    """The text with a newline at its end: an override's file ends in one, its original's definition does not, and
    without it a change to the definition's last line would always conflict."""
    return data if data.endswith(b"\n") else data + b"\n"


def definition(data):
    """An override's definition: its text without the note the port wrote before it, the lines of // comments and
    the blank lines after the tag's line, with a newline at its end."""
    lines = line_ended(data).splitlines(keepends=True)
    while lines and (not lines[0].strip() or lines[0].lstrip().startswith(b"//")):
        lines.pop(0)
    return b"".join(lines)


def resolve_commit(root, manifest, ref):
    """The commit to move to: the ref, fetching the remote when it is not known here, or the manifest's remote
    branch after a fetch."""
    if ref is None:
        if not manifest.branch:
            raise Error("port.toml has no decomp.branch; name the commit to move to")
        dc.git(root, "fetch", manifest.remote, manifest.branch)
        return dc.git(root, "rev-parse", "FETCH_HEAD^{commit}").stdout.strip()
    found = dc.git(root, "rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}", check=False)
    if found.returncode != 0:
        dc.git(root, "fetch", manifest.remote)
        for name in (ref, f"{manifest.remote}/{ref}"):
            found = dc.git(root, "rev-parse", "--verify", "--quiet", f"{name}^{{commit}}", check=False)
            if found.returncode == 0:
                break
        else:
            raise Error(f"no commit {ref} in the decompilation or its remote {manifest.remote}")
    return found.stdout.strip()


def link_disc(root, tree):
    """Links each file under the decompilation's orig/, where dtk-template keeps the disc and git ignores it, into
    the new tree where it has none. A linked folder, such as a disc's files extracted elsewhere, is linked whole:
    os.walk lists it with the folders but does not go into it."""
    base = os.path.join(root, "orig")
    for directory, folders, names in os.walk(base):
        linked = [folder for folder in folders if os.path.islink(os.path.join(directory, folder))]
        for name in names + linked:
            source = os.path.join(directory, name)
            target = os.path.join(tree, os.path.relpath(source, root))
            if not os.path.lexists(target):
                os.makedirs(os.path.dirname(target), exist_ok=True)
                _link(source, target)


def _link(source, target):
    """A symbolic link to the file or folder; where the host refuses one, as Windows does without developer mode, a
    hard link to each file, or else a copy."""
    folder = os.path.isdir(source)
    try:
        os.symlink(source, target, target_is_directory=folder)
        return
    except OSError:
        if not folder:
            try:
                os.link(source, target)
            except OSError:
                shutil.copy2(source, target)
            return
    os.makedirs(target, exist_ok=True)
    for name in os.listdir(source):
        _link(os.path.join(source, name), os.path.join(target, name))


def renames(root, old, new):
    """{old path: new path} for the files git's rename detection finds moved between the commits."""
    out = dc.git(root, "diff", "-M", "--name-status", old, new).stdout
    moved = {}
    for line in out.splitlines():
        parts = line.split("\t")
        if parts[0].startswith("R") and len(parts) == 3:
            moved[parts[1]] = parts[2]
    return moved


def renamed_units(old_units, new_units, moved_paths):
    """{old unit's name: new unit's name} for each unit gone at the new commit whose source is a new unit's there,
    where it was, where git's rename detection finds it moved, or by its file's stem: the decompilation renamed the
    unit, as it does when it moves or regroups its sources."""
    by_source = {unit.source: unit.name for unit in new_units.values() if unit.source}
    renamed = {}
    gone = sorted(set(old_units) - set(new_units))
    for name in gone:
        source = old_units[name].source
        target = by_source.get(moved_paths.get(source, source)) if source else None
        if target is not None and target not in old_units:
            renamed[name] = target
    # A source moved and rewritten past git's detection, cut to a stub that includes its data or turned from C++ to C,
    # keeps its file's stem: a gone unit and a new one pair by it when the stem is the only gone and the only new
    # unit's source with it.
    def by_stem(names, units):
        stems = {}
        for name in names:
            if units[name].source:
                stems.setdefault(os.path.splitext(os.path.basename(units[name].source))[0], []).append(name)
        return stems
    left = by_stem([name for name in gone if name not in renamed], old_units)
    fresh = by_stem(sorted(set(new_units) - set(old_units) - set(renamed.values())), new_units)
    for stem, names in left.items():
        if len(names) == 1 and len(fresh.get(stem, ())) == 1:
            renamed[names[0]] = fresh[stem][0]
    return renamed


# A TOML string on a line, or the comment that ends it.
_TOML_STRING = re.compile(r'"(?:[^"\\\n]|\\.)*"|\'[^\'\n]*\'|#.*')
_TOML_TABLE = re.compile(r"\s*\[\s*([A-Za-z0-9_.-]+)\s*\]\s*(?:#.*)?$")
# The tables whose strings name the decompilation's units and files; [port] and [gate] name the port's own.
_FOLLOWED_TABLES = ("decomp", "units", "sdk", "puns", "rewrite")


def follow_renames(text, units, paths):
    """port.toml's text with each unit's name and each file's path the decompilation renamed, {old: new}, taken to
    its new name in the strings of the tables that name the decompilation's, as a whole word of the string and with
    a pattern's "!" kept; and the count of names changed. Comments are left as they are."""
    changed = 0
    table = ""

    def word(match):
        nonlocal changed
        bang, name = match.group(1), match.group(2)
        new = units.get(name) or paths.get(name)
        if new is None or new == name:
            return match.group(0)
        changed += 1
        return bang + new

    def string(match):
        found = match.group(0)
        if found.startswith("#"):
            return found
        return found[0] + re.sub(r"(!?)([^\s\"']+)", word, found[1:-1]) + found[-1]

    lines = []
    for line in text.splitlines(keepends=True):
        header = _TOML_TABLE.match(line)
        if header:
            table = header.group(1).split(".")[0]
        elif table in _FOLLOWED_TABLES:
            line = _TOML_STRING.sub(string, line)
        lines.append(line)
    return "".join(lines), changed


class Update:
    """What an update will write: {port file: bytes or None to remove}, the new lock, and its report."""

    def __init__(self):
        self.writes = {}
        self.conflicts = {}  # file name: the conflicting merge, tag and markers
        self.report = []


def read_resolved(folder):
    """The files of the folder --resolved names, by name. They are read before the update's state folder, which the
    conflicts' message names and so this folder often is, is emptied."""
    if not folder:
        return {}
    if not os.path.isdir(folder):
        raise Error(f"{folder}, the resolved merges' folder, is not a folder")
    taken = {}
    for name in sorted(os.listdir(folder)):
        path = os.path.join(folder, name)
        if os.path.isfile(path):
            with open(path, "rb") as handle:
                taken[name] = handle.read()
    return taken


def keep_resolved(state, resolved, manifest):
    """Writes the resolved merges an update took back into its state folder, since the update emptied that folder and
    one that fails restores everything: --resolved names the folder again. A file the update wrote there, the gate's
    log, stays. Returns the sentence that says so, or an empty string when the update took none."""
    if not resolved:
        return ""
    os.makedirs(state, exist_ok=True)
    for name, data in resolved.items():
        path = os.path.join(state, name)
        if not os.path.exists(path):
            with open(path, "wb") as handle:
                handle.write(data)
    where = os.path.relpath(state, manifest.root)
    return f"; the resolved merges are back in {where}, for --resolved {where}"


def is_ancestor(root, commit, of):
    """Whether commit is an ancestor of the commit of."""
    return dc.git(root, "merge-base", "--is-ancestor", commit, of, check=False).returncode == 0


def _resolved(resolved, file):
    name = os.path.basename(file)
    data = resolved.get(name)
    if data is not None and has_markers(data):
        raise Error(f"the resolved {name} still holds a conflict's marker")
    return data


def plan(port, old, new, tree, resolved):
    manifest, decomp, lock = port.manifest, port.decomp, port.lock
    newd = dc.Decomp(tree, manifest.config)
    result = Update()
    result.lock = empty_lock(manifest.decomp_path, new)

    def labels_for(what):
        return [f"{what} (the port)", f"original at {old[:12]}", f"original at {new[:12]}"]

    for entry in lock["overrides"]:
        file = entry["file"]
        tag, text = read_override(port.path(file))
        located = locate(newd, tag.module, tag.section, tag.address, manifest.resolve_flags, tag.name, text)
        moved = located.source != entry["source"] or located.begin != entry["begin"]
        if located.sha256 == entry["text_sha256"]:
            if moved:
                old_line = dc.show(decomp.root, old, entry["source"])[:entry["begin"]].count(b"\n") + 1
                result.report.append(f"moved     {file}: {entry['source']}:{old_line} -> "
                                     f"{located.source}:{located.line}")
        else:
            base = dc.show(decomp.root, old, entry["source"])[entry["begin"]:entry["end"]]
            merged, conflicts = merge(line_ended(text), line_ended(base), line_ended(located.text), labels_for(file))
            whole = tag.line().encode() + merged
            how = f"merged    {file}: its original changed"
            if conflicts:
                taken = _resolved(resolved, file)
                if taken is None:
                    result.conflicts[os.path.basename(file)] = whole
                    continue
                taken_tag, merged = parse_override(taken, file)
                if (taken_tag.module, taken_tag.address_text) != (tag.module, tag.address_text):
                    raise Error(f"the resolved {os.path.basename(file)} is tagged for another function")
                whole = taken
                how = f"resolved  {file}"
            # The decompilation now does what the override did: the override goes, and the original compiles.
            if definition(merged) == line_ended(located.text):
                result.writes[file] = None
                result.report.append(f"retired   {file}: its original at {new[:12]} now reads as it does")
                continue
            result.report.append(how)
            result.writes[file] = whole
        result.lock["overrides"].append(entry_of(file, tag, located, newd))

    moved_paths = renames(decomp.root, old, new)
    for entry in lock["headers"]:
        file = entry["file"]
        original = entry["original"]
        if dc.blob_at(decomp.root, new, original) is None:
            if original not in moved_paths:
                raise Error(f"{file} shadows {original}, which is gone at {new[:12]}")
            original = moved_paths[original]
        # The shadow keeps its root: include/clib/stdlib.h's shadow at include/stdlib.h stays the stand-in's.
        include = file[len("include/"):]
        root = entry["original"][:-len(include) - 1] if entry["original"].endswith("/" + include) else None
        found = include_path(manifest, newd, original, root)
        if found is None:
            raise Error(f"{file} shadows {original}, which is under no include root or stand-in at {new[:12]}")
        new_file = "include/" + found[1]
        kind, text = read_shadow(port.path(file))
        theirs = dc.show(decomp.root, new, original)
        whole = None
        if dc.blob_at(decomp.root, new, original) != entry["base"]:
            base = dc.git_bytes(decomp.root, "cat-file", "blob", entry["base"])
            merged, conflicts = merge(text, base, theirs, labels_for(file))
            whole = f"// sonar-shadow: {kind}\n".encode() + merged
            how = f"merged    {new_file}: its original changed"
            if conflicts:
                taken = _resolved(resolved, new_file)
                if taken is None:
                    result.conflicts[os.path.basename(new_file)] = whole
                    continue
                whole = taken
                _, merged = split_first_line(taken)
                how = f"resolved  {new_file}"
            # The decompilation's header now reads as the shadow: the shadow goes, where the same include then reaches
            # the original. A stand-in's shadow stays: without it the host's header is included.
            if (definition(merged) == definition(theirs) and found[0] in manifest.include
                    and original_header(manifest, newd, found[1]) == original):
                result.writes[file] = None
                result.report.append(f"retired   {file}: its original at {new[:12]} now reads as it does")
                continue
            result.report.append(how)
        if new_file != file:
            result.report.append(f"renamed   {file} -> {new_file}, as its original was")
            if whole is None:
                with open(port.path(file), "rb") as handle:
                    whole = handle.read()
            result.writes[file] = None
        if whole is not None:
            result.writes[new_file] = whole
        result.lock["headers"].append({"file": new_file, "original": original, "kind": kind,
                                       "base": dc.blob_at(decomp.root, new, original)})

    old_units = {unit.name: unit for unit in decomp.units}
    new_units = {unit.name: unit for unit in newd.units}
    renamed = renamed_units(old_units, new_units, moved_paths)
    for name, target in sorted(renamed.items()):
        result.report.append(f"renamed   unit {name} -> {target}, as its source was")
    for name in sorted(set(new_units) - set(old_units) - set(renamed.values())):
        result.report.append(f"added     unit {name}")
    gone = sorted(set(old_units) - set(new_units) - set(renamed))
    for name in gone:
        result.report.append(f"removed   unit {name}")
    # port.toml follows the decompilation's renames, as a shadow follows its header's, so that it names the units and
    # files of the new commit; at the pin it named the old ones, which its check there needs.
    with open(port.path("port.toml"), encoding="utf-8") as handle:
        text = handle.read()
    paths = dict(moved_paths)
    for name, target in renamed.items():
        paths.setdefault(old_units[name].source, new_units[target].source)
    followed, changed = follow_renames(text, renamed, paths)
    after = manifest
    if changed:
        after = parse_manifest(manifest.root, followed)
        result.writes["port.toml"] = followed.encode()
        result.report.append(f"followed  port.toml: {changed} {'name' if changed == 1 else 'names'} of units and "
                             f"files the decompilation renamed")
    for key, before, patterns in (("replace", manifest.replace, after.replace),
                                  ("leave_out", manifest.leave_out, after.leave_out)):
        for name in gone:
            if take(before, name):
                result.report.append(f"no longer taken by units.{key}: {name}, which is gone")
        for pattern in idle(patterns, sorted(new_units)):
            raise Error(f"units.{key}'s pattern {pattern!r} takes no unit at {new[:12]}: a unit it names is gone "
                        f"there, and no rename of its source says where to")
    for entry in result.lock["overrides"]:
        for key, patterns in (("replace", after.replace), ("leave_out", after.leave_out)):
            if take(patterns, entry["unit"]):
                raise Error(f"{entry['file']} moves into {entry['unit']}, which units.{key} takes")
    return result


def own_branch(manifest, root, pinned):
    """The branch port.toml follows in the decompilation itself (remote "."), when it is checked out there, a commit
    on it has moved the decompilation off the pin and no file is modified; otherwise None."""
    if manifest.remote != "." or not manifest.branch or dc.branch(root) != manifest.branch:
        return None
    if dc.head(root) == pinned or dc.modified(root):
        return None
    return manifest.branch


def checkout(port, *target):
    """Checks out target in the decompilation and configures it there."""
    manifest, root = port.manifest, port.decomp.root
    dc.git(root, "checkout", "--quiet", *target)
    run_configure(manifest, root, force=True)
    port._lock = None
    port.decomp = dc.Decomp(root, manifest.config)


def update(port, ref=None, dry_run=False, resolved=None):
    """Moves the pin. On the branch port.toml follows in the decompilation itself, moved off the pin by a commit, it
    plans from the pin, then returns to the branch: at the new pin when the pin moves to the branch's commit, where
    it was when nothing changed."""
    root = port.decomp.root
    old = port.lock["decomp"]["commit"]
    branch = own_branch(port.manifest, root, old)
    if branch is None:
        return move(port, ref, dry_run, resolved)
    tip = dc.head(root)
    print(f"sl_port: {branch} is at {tip[:12]}, the pin at {old[:12]}: planning from the pin")
    checkout(port, "--detach", old)
    try:
        move(port, ref, dry_run, resolved)
    finally:
        try:
            if dc.head(root) == old:
                checkout(port, branch)
            elif dc.head(root) == tip:
                dc.git(root, "checkout", "--quiet", branch)
        except Error as error:
            sys.stderr.write(f"sl_port: checking {branch} out again failed: {error}\n")


def move(port, ref, dry_run, resolved):
    manifest, decomp = port.manifest, port.decomp
    check(port)
    old = port.lock["decomp"]["commit"]
    new = resolve_commit(decomp.root, manifest, ref)
    state = os.path.join(manifest.root, ".sl_port", "update")
    resolved = read_resolved(resolved)
    if os.path.isdir(state):
        shutil.rmtree(state)
    if new == old:
        print(f"sl_port: the pin is already at {new[:12]}")
        return
    if ref is None and is_ancestor(decomp.root, new, old):
        raise Error(f"the pin {old[:12]} is ahead of {manifest.branch} at {new[:12]}, which would take the "
                    f"decompilation's newer work away; nothing changed; name the commit to move to")
    folder = tempfile.mkdtemp(prefix="sl_port-update-")
    tree = os.path.join(folder, "decomp")
    try:
        dc.git(decomp.root, "worktree", "add", "--detach", tree, new)
        link_disc(decomp.root, tree)
        run_configure(manifest, tree, force=True)
        result = plan(port, old, new, tree, resolved)
    finally:
        dc.git(decomp.root, "worktree", "remove", "--force", tree, check=False)
        shutil.rmtree(folder, ignore_errors=True)
        dc.git(decomp.root, "worktree", "prune", check=False)

    print(f"sl_port: update from {old[:12]} to {new[:12]}")
    for line in result.report:
        print(f"  {line}")
    if result.conflicts:
        os.makedirs(state, exist_ok=True)
        for name, data in sorted(result.conflicts.items()):
            with open(os.path.join(state, name), "wb") as handle:
                handle.write(data)
        names = ", ".join(sorted(result.conflicts))
        count = len(result.conflicts)
        where = os.path.relpath(state, manifest.root)
        raise Error(f"{count} {'merge conflicts' if count == 1 else 'merges conflict'}, nothing changed: {names}; "
                    f"resolve them in {where} and run update again with --resolved {where}")
    if dry_run:
        print("sl_port: --dry-run: nothing changed")
        return

    result.writes["port.lock"] = lock_text(result.lock).encode()
    saved = {}
    for file in result.writes:
        path = port.path(file)
        saved[file] = None
        if os.path.exists(path):
            with open(path, "rb") as handle:
                saved[file] = handle.read()

    def restore():
        for file, data in saved.items():
            path = port.path(file)
            if data is None:
                if os.path.exists(path):
                    os.remove(path)
            else:
                write_if_changed(path, data)
        dc.git(decomp.root, "checkout", "--quiet", "--detach", old, check=False)
        try:
            run_configure(manifest, decomp.root, force=True)
        except Error as error:
            sys.stderr.write(f"sl_port: configuring the old commit again failed: {error}\n")

    try:
        for file, data in result.writes.items():
            path = port.path(file)
            if data is None:
                os.remove(path)
            else:
                write_if_changed(path, data)
        dc.git(decomp.root, "checkout", "--quiet", "--detach", new)
        run_configure(manifest, decomp.root, force=True)
        port._lock = None
        port.manifest = load_manifest(manifest.root)
        port.decomp = dc.Decomp(decomp.root, manifest.config)
        check(port)
    except (Error, OSError) as error:
        restore()
        raise Error(f"moving the pin failed, everything restored: {error}{keep_resolved(state, resolved, manifest)}")
    if manifest.gate:
        os.makedirs(state, exist_ok=True)
        log = os.path.join(state, "gate.log")
        with open(log, "wb") as handle:
            gate = subprocess.run(host_command(manifest.gate), cwd=manifest.root, stdout=handle,
                                  stderr=subprocess.STDOUT)
        if gate.returncode != 0:
            restore()
            raise Error(f"the gate failed with {gate.returncode}, everything restored; its output is in "
                        f"{os.path.relpath(log, manifest.root)}{keep_resolved(state, resolved, manifest)}")
    print(f"sl_port: the pin is at {new[:12]}; the gate passed; commit the port's changes and the submodule")
