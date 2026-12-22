# SPDX-License-Identifier: GPL-3.0-or-later
"""The headers each unit a port compiles opens, listed by preprocessing it with its own compile command: none may be
under one of the decompilation's stand-ins for the host's headers."""

import json
import os
import re
import shlex
import subprocess
from concurrent.futures import ThreadPoolExecutor

from . import folders
from .decomp import Error, split_command, strip_launcher
from .overlay import unit_sets

# -H's line for each header the compiler opens: a dot for each level of #include, then the header's path.
_OPENED = re.compile(r"^(\.+) (.+)$")
# GCC's list of the headers with no include guard, after -H's lines.
_GUARDS = "Multiple include guards may be useful for:"
# The output, dependency-file and compile options, those with a value and those without.
_WITH_VALUE = ("-o", "-MF", "-MT", "-MQ", "-MJ", "-dependency-file", "--dependency-file")
_ALONE = ("-c", "-MD", "-MMD")


def read_commands(path):
    """{absolute source path: (directory, [arguments])} from a compile_commands.json."""
    try:
        with open(path, encoding="utf-8") as file:
            data = json.load(file)
    except (OSError, ValueError) as error:
        raise Error(f"cannot read {path}: {error}")
    commands = {}
    for entry in data:
        directory = entry.get("directory", os.path.dirname(path))
        args = entry.get("arguments")
        if args is None:
            args = split_command(entry.get("command", ""))
        commands[os.path.normcase(os.path.normpath(os.path.join(directory, entry["file"])))] = (directory, args)
    return commands


def preprocess_arguments(args):
    """A compile command's arguments with its output, dependency-file and compile options replaced by -E -H, so it
    only preprocesses and lists the headers it opens."""
    args = strip_launcher(args)
    out = []
    i = 0
    while i < len(args):
        arg = args[i]
        i += 1
        if arg in _WITH_VALUE:
            i += 1
        elif arg.startswith(_WITH_VALUE) and len(arg) > 2:
            continue
        elif arg not in _ALONE:
            out.append(arg)
    return out + ["-E", "-H", "-o", os.devnull]


def _under(path, folder):
    norm_p = os.path.normcase(path)
    norm_f = os.path.normcase(folder)
    return norm_p == norm_f or norm_p.startswith(norm_f + os.sep)


def _preprocess(job):
    """(the compiler's exit code, [(depth, header)] it opened, its error output) for one unit."""
    directory, args = job
    try:
        result = subprocess.run(preprocess_arguments(args), cwd=directory, stdout=subprocess.DEVNULL,
                                stderr=subprocess.PIPE, text=True, errors="replace")
    except OSError as error:
        return 1, [], str(error)
    opened = []
    errors = []
    for line in result.stderr.split(_GUARDS + "\n", 1)[0].splitlines():
        match = _OPENED.match(line)
        if match:
            opened.append((len(match.group(1)), os.path.normpath(os.path.join(directory, match.group(2)))))
        else:
            errors.append(line)
    return result.returncode, opened, "\n".join(errors)


def check_headers(manifest, decomp, out, commands_path):
    """Preprocesses each unit the port compiles, one for each of the host's processors at a time; (the units, the
    distinct headers they opened in the decompilation, those in the port and its overlays under out, sonarlib's and
    the host's in neither). Raises Error
    with every failure: a unit with no command, one that does not preprocess, and each header under a stand-in that
    a unit reaches from outside the stand-ins."""
    commands = read_commands(commands_path)
    tree = os.path.join(out, "tree")
    # Each entry with its place in the decompilation and in the overlay; one that starts with "!" is a file or folder
    # under an earlier stand-in that units may reach. The last entry that holds a header decides.
    stand_ins = []
    for entry in manifest.stand_ins:
        stand_in = entry.removeprefix("!")
        both = (decomp.path(stand_in), os.path.normpath(os.path.join(tree, stand_in)))
        stand_ins.append((None if entry.startswith("!") else stand_in, both))
    sources = {unit.name: unit.source for unit in decomp.units}
    units = unit_sets(manifest, decomp).units

    def shown(path):
        return decomp.relative(path) if _under(path, decomp.root) else path

    def stand_in_of(path):
        found = None
        for stand_in, both in stand_ins:
            if any(_under(path, folder) for folder in both):
                found = stand_in
        return found

    failures = {name: [] for name in units}
    jobs = []
    for name in units:
        overlay = os.path.normpath(os.path.join(tree, sources[name]))
        file = overlay if os.path.isfile(overlay) else decomp.path(sources[name])
        key = os.path.normcase(file)
        if key in commands:
            jobs.append((name, file, commands[key]))
        else:
            failures[name].append(f"{name} has no command for {shown(file)} in {commands_path}")
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 1) as pool:
        results = list(pool.map(_preprocess, [command for _, _, command in jobs]))

    headers = set()
    for (name, file, _), (code, opened, errors) in zip(jobs, results):
        if code != 0:
            failures[name].append(f"{name} does not preprocess:\n" +
                                  "\n".join("  " + line for line in errors.splitlines()))
        chain = []
        for depth, header in opened:
            chain[depth - 1:] = [header]
            headers.add(header)
            stand_in = stand_in_of(header)
            if stand_in is not None and (len(chain) == 1 or stand_in_of(chain[-2]) is None):
                failures[name].append(f"{name} reaches the stand-in {stand_in}:\n" +
                                      "\n".join("  " + shown(path) for path in [file] + chain))
    failed = [name for name in units if failures[name]]
    if failed:
        raise Error(f"{len(failed)} of {len(units)} units failed:\n" +
                    "\n".join(line for name in failed for line in failures[name]))

    # The library's headers and those a build fetched or generated are neither's, wherever they lie (folders.py).
    foreign = folders.foreign([directory for directory, _ in commands.values()], manifest.root)
    named = [(tree, "port"), (decomp.root, "decomp"), (manifest.root, "port")]
    named += [(folder, None) for folder in foreign]
    places = [folders.nearest(header, named)[1] for header in headers]
    return len(units), places.count("decomp"), places.count("port")
