# SPDX-License-Identifier: GPL-3.0-or-later
"""A port's census: its game library built from a build directory, going on past failures;
the units that compile and fail, with each failing unit's error count, from the build's log; and each name the
objects use that nothing defines, by nm. A name is defined by the game's objects, the other objects and archives in
the build directory (the port's other libraries and sonarlib's), the host's C and C++ libraries as its compiler
finds them, or the host's linker and C runtime start files, such as `__dso_handle`. Weak symbols count as defined, and a weak reference is no use. And the static initializers: the units
whose objects the console's `.ctors` table ran, by the decompilation's splits, against the objects that have a host
initializer. Linux's ELF objects, by GCC or Clang."""

import collections
import os
import re
import struct
import subprocess
import sys

from .decomp import Error, unit_of

_GENERATORS = {"Ninja": ["-k", "0"], "Unix Makefiles": ["-k"]}
_COMPILERS = ("GNU", "Clang")
# The host's libraries a GCC or Clang program links, as its compiler finds them; those it does not find are skipped.
_HOST = ("libc.so", "libm.so", "libstdc++.so", "libc++.so", "libc++abi.so", "libgcc_s.so")
# The names a host's linker and its C runtime's start files define in every program, which no library does.
_LINKED = frozenset((
    "_GLOBAL_OFFSET_TABLE_", "_DYNAMIC", "__dso_handle", "__ehdr_start", "__executable_start", "__bss_start", "_edata",
    "_end", "_etext", "__init_array_start", "__init_array_end", "__fini_array_start", "__fini_array_end",
    "__preinit_array_start", "__preinit_array_end", "__GNU_EH_FRAME_HDR", "__TMC_END__"))
_ESCAPES = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
_ERROR = re.compile(r"^(?:\S[^:]*:\d+:(?:\d+:)? |[^\s:]+: )?(?:fatal )?error: ")
_NINJA_FAILED = re.compile(r"^FAILED: (?:\[code=\d+\] )?(.*?)\s*$")
_NINJA_EDGE = re.compile(r"^\[\d+/\d+\] |^ninja: ")
_MAKE_BUILDING = re.compile(r"^\[\s*\d+%\] Building \S+ object (\S+)\s*$")
_MAKE_FAILED = re.compile(r"\*\*\* \[(?:[^\]]*: )?([^\]]+)\] Error \d+")
_MAKE_OTHER = re.compile(r"^\[\s*\d+%\] |^make(?:\[\d+\])?: ")
_SCRIPT_COMMENT = re.compile(r"/\*.*?\*/", re.S)
_SCRIPT_SKIP = re.compile(r"\b(?:OUTPUT_FORMAT|OUTPUT_ARCH|SEARCH_DIR|TARGET)\s*\([^)]*\)")
_ARCHIVES = (b"!<arch>\n", b"!<thin>\n")
_CONFIGURE = ("build.ninja", "cmake_check_build_system")  # CMake's configure again, failing
# The sections a host's object runs its initializers from, alone or with a priority's suffix.
_INITIALIZERS = re.compile(rb"^\.(?:init_array|ctors)(?:\.\d+)?$")


def _cache(build):
    path = os.path.join(build, "CMakeCache.txt")
    if not os.path.isfile(path):
        raise Error(f"{build} is not a CMake build directory: no CMakeCache.txt")
    values = {}
    with open(path, encoding="utf-8", errors="replace") as file:
        for line in file:
            match = re.match(r"^([^#/][^:=]*):[A-Z]+=(.*)$", line.rstrip("\n"))
            if match:
                values[match.group(1)] = match.group(2)
    return values


def _compiler(build, cache):
    """The compiler CMake found, C++'s or else C's, which must be GCC's or Clang's."""
    for language in ("CXX", "C"):
        path = cache.get(f"CMAKE_{language}_COMPILER", "")
        if not path or path.endswith("-NOTFOUND"):
            continue
        ident = None
        files = os.path.join(build, "CMakeFiles")
        for version in sorted(os.listdir(files)) if os.path.isdir(files) else ():
            found = os.path.join(files, version, f"CMake{language}Compiler.cmake")
            if os.path.isfile(found):
                with open(found, encoding="utf-8", errors="replace") as file:
                    match = re.search(rf'set\(CMAKE_{language}_COMPILER_ID "([^"]*)"\)', file.read())
                ident = match.group(1) if match else ident
        if ident not in _COMPILERS:
            raise Error(f"census reads objects by GCC or Clang; {build}'s {language} compiler is {ident or 'unknown'}")
        return path
    raise Error(f"{build} has no C or C++ compiler in its CMakeCache.txt")


def _run(command, what):
    try:
        return subprocess.run(command, capture_output=True, text=True, errors="replace")
    except OSError as error:
        raise Error(f"cannot run {what}: {error}") from None


def build(build_dir, cache, target, cmake):
    """The log of the target's build, going on past failures, and its exit status."""
    generator = cache.get("CMAKE_GENERATOR", "")
    if generator not in _GENERATORS:
        raise Error(f"census reads Ninja's or Make's log; {build_dir} is built by "
                    f"{generator or 'an unknown generator'}")
    sys.stderr.write(f"sl_port: building {target} in {build_dir}\n")
    command = [cmake, "--build", build_dir, "--target", target, "--"] + _GENERATORS[generator]
    try:
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                errors="replace")
    except OSError as error:
        raise Error(f"cannot run {cmake}: {error}") from None
    return _ESCAPES.sub("", result.stdout), result.returncode


def read_log(log, generator):
    """{output: errors} for each output of the build that failed. Each error is counted to the edge whose output it
    is in: always so with Ninja, which prints an edge's output whole, and with Make when it builds one at a time."""
    failed = []
    counts = collections.Counter()
    current = None
    for line in log.splitlines():
        if generator == "Ninja":
            match = _NINJA_FAILED.match(line)
            if match:
                current = match.group(1).split()[-1] if match.group(1) else None
                failed.append(current)
                continue
            if _NINJA_EDGE.match(line):
                current = None
                continue
        else:
            match = _MAKE_BUILDING.match(line)
            if match:
                current = match.group(1)
                continue
            match = _MAKE_FAILED.search(line)
            if match:
                output = match.group(1).strip()
                same = current is not None and (output == current or current.endswith("/" + output))
                failed.append(current if same else output)
                current = None
                continue
            if _MAKE_OTHER.match(line):
                current = None
                continue
        if current is not None and _ERROR.match(line):
            counts[current] += 1
    return {output: counts[output] for output in failed if output}


def target_objects(build_dir, cache, target):
    """The objects the target compiles, from its build directory's top, by the generator's own lists."""
    marker = re.compile(r"(?:^|/)CMakeFiles/" + re.escape(target) + r"\.dir/")
    found = []
    if cache.get("CMAKE_GENERATOR") == "Ninja":
        program = cache.get("CMAKE_MAKE_PROGRAM") or "ninja"
        result = _run([program, "-C", build_dir, "-t", "targets", "all"], program)
        if result.returncode != 0:
            raise Error(f"{program} -t targets failed in {build_dir}:\n{result.stderr.strip()}")
        for line in result.stdout.splitlines():
            output, _, rule = line.rpartition(": ")
            if marker.search(output) and output.endswith((".o", ".obj")) and "COMPILER" in rule:
                found.append(output)
    else:
        for top, dirs, files in os.walk(build_dir):
            if os.path.basename(top) == target + ".dir" and "build.make" in files:
                base = os.path.relpath(os.path.dirname(os.path.dirname(top)), build_dir)
                with open(os.path.join(top, "build.make"), encoding="utf-8", errors="replace") as file:
                    text = file.read().replace("\\\n", " ")
                match = re.search(rf"^{re.escape(target)}_OBJECTS =(.*)$", text, re.M)
                for word in match.group(1).split() if match else ():
                    path = os.path.normpath(os.path.join(base, word.strip('"')))
                    found.append(path)
    if not found:
        raise Error(f"{build_dir} has no target {target} that compiles objects")
    return sorted(set(found))


def unit_name(target, output):
    """An object's unit: its source's path as CMake writes it under the target's directory."""
    name = re.split(r"(?:^|/)CMakeFiles/" + re.escape(target) + r"\.dir/", output, maxsplit=1)[-1]
    return os.path.splitext(name)[0]


def _kind(path):
    """'elf', 'archive' or None, by the file's first bytes."""
    try:
        with open(path, "rb") as file:
            head = file.read(8)
    except OSError:
        return None
    if head.startswith(b"\x7fELF"):
        return "elf"
    return "archive" if head in _ARCHIVES else None


def _symbols(nm, paths, dynamic=False, defined_only=False):
    """{path: [(name, type)]} of each file's global symbols, by nm, in batches; an archive's members under its path."""
    out = collections.defaultdict(list)
    flags = ["-A", "-P", "-g"] + (["-D"] if dynamic else []) + (["--defined-only"] if defined_only else [])
    paths = list(paths)
    for start in range(0, len(paths), 200):
        batch = paths[start:start + 200]
        result = _run([nm] + flags + batch, nm)
        if result.returncode != 0:
            raise Error(f"{nm} failed:\n{result.stderr.strip()}")
        for line in result.stdout.splitlines():
            where, _, rest = line.rpartition(": ")
            fields = rest.split()
            if len(fields) < 2:
                continue
            if where.endswith("]") and "[" in where:
                where = where[:where.rindex("[")]
            name = fields[0].split("@", 1)[0] if dynamic else fields[0]
            out[where].append((name, fields[1]))
    return out


def _defined(symbols):
    """The names the symbols define: every global but an undefined one or a weak reference."""
    return {name for entries in symbols.values() for name, kind in entries if kind not in ("U", "w", "v")}


def _print_file_name(compiler, name):
    result = _run([compiler, f"-print-file-name={name}"], compiler)
    found = result.stdout.strip()
    return found if result.returncode == 0 and os.path.isabs(found) and os.path.isfile(found) else None


def host_libraries(compiler):
    """The ELF files and archives of the host's C and C++ libraries, linker scripts followed."""
    shared, static = [], []
    seen = set()

    def take(path):
        path = os.path.realpath(path)
        if path in seen:
            return
        seen.add(path)
        kind = _kind(path)
        if kind == "elf":
            shared.append(path)
        elif kind == "archive":
            static.append(path)
        else:
            with open(path, encoding="utf-8", errors="replace") as file:
                text = _SCRIPT_SKIP.sub(" ", _SCRIPT_COMMENT.sub(" ", file.read()))
            for word in re.findall(r"[^\s(),]+", text):
                if word in ("GROUP", "INPUT", "AS_NEEDED"):
                    continue
                if word.startswith("-l"):
                    found = (_print_file_name(compiler, f"lib{word[2:]}.so")
                             or _print_file_name(compiler, f"lib{word[2:]}.a"))
                else:
                    near = os.path.join(os.path.dirname(path), word)
                    found = near if os.path.isfile(near) else _print_file_name(compiler, word)
                if found:
                    take(found)

    for name in _HOST:
        found = _print_file_name(compiler, name)
        if found:
            take(found)
    if not shared:
        raise Error(f"{compiler} -print-file-name finds none of the host's C libraries")
    return shared, static


def _build_files(build_dir, target):
    """The objects, archives and shared libraries in the build directory outside the target's own directory and
    CMake's checks of the compilers."""
    objects, shared = [], []
    for top, dirs, files in os.walk(build_dir):
        dirs[:] = [d for d in dirs if d != target + ".dir" and d != "CMakeScratch"
                   and not (os.path.basename(top) == "CMakeFiles" and re.match(r"^\d+\.\d+", d))]
        for name in files:
            path = os.path.join(top, name)
            if name.endswith((".o", ".obj", ".a")) and _kind(path):
                objects.append(path)
            elif re.search(r"\.so(?:\.\d+)*$", name) and _kind(path) == "elf":
                shared.append(path)
    return objects, shared


def has_initializer(path):
    """Whether the ELF object at path has a non-empty .init_array or .ctors section."""
    with open(path, "rb") as file:
        data = file.read()
    if data[:4] != b"\x7fELF" or data[4] not in (1, 2) or data[5] not in (1, 2):
        raise Error(f"{path} is not an ELF object: census reads Linux's objects by GCC or Clang")
    order = "<" if data[5] == 1 else ">"
    try:
        if data[4] == 2:
            shoff, = struct.unpack_from(order + "Q", data, 0x28)
            shentsize, shnum, shstrndx = struct.unpack_from(order + "HHH", data, 0x3A)
            header, name_at, size_at, offset_at = order + "I4xQQQQ", 0, 4, 3
        else:
            shoff, = struct.unpack_from(order + "I", data, 0x20)
            shentsize, shnum, shstrndx = struct.unpack_from(order + "HHH", data, 0x2E)
            header, name_at, size_at, offset_at = order + "I4xIIII", 0, 4, 3
        sections = [struct.unpack_from(header, data, shoff + index * shentsize) for index in range(shnum)]
        names = sections[shstrndx][offset_at] if shnum else 0
        for section in sections:
            if section[size_at] == 0:
                continue
            start = names + section[name_at]
            name = data[start:data.index(b"\0", start)]
            if _INITIALIZERS.match(name):
                return True
    except (struct.error, IndexError, ValueError):
        raise Error(f"{path}: its ELF section headers cannot be read") from None
    return False


def console_initialized(decomp):
    """The sources, from the decompilation's root, of the units with an entry in the console's `.ctors` table, by
    each module's splits."""
    sources = set()
    for name in decomp.modules:
        for path, sections in decomp.splits(name):
            start, end = sections.get(".ctors", (0, 0))
            if end <= start:
                continue
            try:
                unit = unit_of(decomp.units, name, path)
            except Error:
                continue
            if unit.source:
                sources.add(unit.source.replace("\\", "/"))
    return sources


def initializers(build_dir, outputs, decomp, target):
    """(uninitialized, host_initialized): the compiled units of the decompilation's whose console `.ctors` entry has
    no host initializer, and those with a host initializer and no console entry, by census unit name."""
    sources = {unit.source.replace("\\", "/") for unit in decomp.units if unit.source}
    console = console_initialized(decomp)
    uninitialized, host = [], []
    for output in outputs:
        unit = unit_name(target, output)
        source = next((s for s in sources if unit == s or unit.endswith("/" + s)), None)
        if source is None:
            continue
        initialized = has_initializer(os.path.join(build_dir, output))
        if source in console and not initialized:
            uninitialized.append(unit)
        elif initialized and source not in console:
            host.append(unit)
    return sorted(uninitialized), sorted(host)


def census(build_dir, target, nm=None, decomp=None):
    """The census of the target in the build directory: {"target", "compiling": [unit], "failing": [[unit, errors]],
    "missing": [[name, uses]]}, the failing by name and the missing the most used first; with the decompilation,
    also "uninitialized" and "host_initialized", [unit] by initializers."""
    if not sys.platform.startswith("linux"):
        raise Error(f"census reads ELF objects by GCC or Clang on Linux; this host is {sys.platform}")
    build_dir = os.path.abspath(build_dir)
    cache = _cache(build_dir)
    compiler = _compiler(build_dir, cache)
    nm = nm or cache.get("CMAKE_NM") or "nm"
    log, status = build(build_dir, cache, target, cache.get("CMAKE_COMMAND") or "cmake")
    failed = read_log(log, cache["CMAKE_GENERATOR"])
    if status != 0 and (not failed or any(output in _CONFIGURE for output in failed)):
        raise Error(f"the build of {target} failed:\n" + "\n".join(log.splitlines()[-20:]))
    objects = target_objects(build_dir, cache, target)
    failing = {output: errors for output, errors in failed.items() if output in objects}
    compiled = [output for output in objects
                if output not in failing and os.path.isfile(os.path.join(build_dir, output))]
    unbuilt = [output for output in objects if output not in failing and output not in compiled]
    if unbuilt:
        others = [output for output in failed if output not in failing]
        tail = "\n".join(log.splitlines()[-20:])
        raise Error(f"{len(unbuilt)} of {target}'s objects were not built, {unbuilt[0]} the first"
                    + (f"; what failed outside it: {', '.join(others[:5])}" if others else f":\n{tail}"))
    paths = [os.path.join(build_dir, output) for output in compiled]
    for path in paths:
        if _kind(path) != "elf":
            raise Error(f"{path} is not an ELF object: census reads Linux's objects by GCC or Clang")
    game = _symbols(nm, paths)
    defined = _defined(game)
    others, others_shared = _build_files(build_dir, target)
    defined |= _defined(_symbols(nm, others, defined_only=True))
    host_shared, host_static = host_libraries(compiler)
    defined |= _defined(_symbols(nm, others_shared + host_shared, dynamic=True, defined_only=True))
    defined |= _defined(_symbols(nm, host_static, defined_only=True))
    defined |= _LINKED
    uses = collections.Counter()
    for entries in game.values():
        uses.update({name for name, kind in entries if kind == "U" and name not in defined})
    found = {
        "target": target,
        "compiling": sorted(unit_name(target, output) for output in compiled),
        "failing": sorted([unit_name(target, output), errors] for output, errors in failing.items()),
        "missing": sorted(([name, count] for name, count in uses.items()), key=lambda item: (-item[1], item[0])),
    }
    if decomp is not None:
        found["uninitialized"], found["host_initialized"] = initializers(build_dir, compiled, decomp, target)
    return found
