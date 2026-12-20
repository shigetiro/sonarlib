#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A port built from a decompilation it never edits.

  configure --out <dir> [--rewrite <pass>]...
                             the decompilation's configure where needed, check, then the overlays and sl_port.cmake;
                             with passes, the rewrite step writes the overlays
  rewrite --out <dir> --pass <pass>... [--jobs <n>] [--check | --faults] <compile_commands.json>
                             the build's step: each unit's overlay with every pass's edits, from libclang's parse;
                             with --check, fail if a pass would edit or a diagnostic it removes is left; with
                             --faults, the build's parse alone, writing no overlay, fail if a pass lists a fault
  check                      the pin, the decompilation untouched, and each edit against the lock
  lock [--repin]             locate each edit at the decompilation's HEAD and write port.lock
  update [<commit-ish>] [--dry-run] [--resolved <dir>]
                             move the pin, merging each edit, and run the gate
  new <module> <address> <kind> [<file>]
                             start an override of a function: its tag and the original's definition
  shadow <include path> <kind>
                             start a shadowed header: its tag and the original's text
  show <module> <address>    the symbol, unit, source and definition of a function
  status                     the readiness counts and the units with no source
  headers --out <dir> <compile_commands.json>
                             preprocess each unit the port compiles: none may reach a stand-in for the host's headers
  libm [--nm <nm>] <object>...
                             no object calls the host's math library, but fma and fmaf; it reads no port
  symbols --none <regex> [--nm <nm>] <file>...
                             no object, library or program defines or uses a symbol the regex finds, by nm; it
                             reads no port
  sdk [--nm <nm>] <library>...
                             each SDK function the game calls that no library or object defines, but [sdk] later's
  declarations --reviewed <file> --out <dir> <sarif>
                             each warning of GCC's LTO link of the port's units, -Wlto-type-mismatch's and -Wodr's,
                             in the reviewed list, and each entry of the list a warning's (sonar_port_declarations)
  puns --safe <file> --out <dir> [--jobs <n>] [--skip-missing <test>] <compile_commands.json>
                             each byte-order pun of the code the build compiles, the tree's units with the overrides'
                             bodies: a pointer cast, a byte of a wider value, a copy or a union member whose bytes do
                             not line up with what wrote them; each in the safe list, and each entry of the list a
                             finding's (sonar_port_puns); --skip-missing passes, saying why, without libclang or the
                             commands
  census [--target <target>] [--nm <nm>] [--json <file>] <build dir>
                             build the game's library going on past failures: the units that compile and fail,
                             each name its objects use that nothing defines, the units whose console static
                             initializer has no host one and, a warning, those with a host initializer the console
                             had not; <port name>_game by default. Linux's ELF objects by GCC or Clang only

Every command takes --port <dir>, the port's root, by default the current directory. Each exits 1 with a message on
stderr at its first failure, headers with every unit's, and sdk after it prints each missing function; census
exits 0 whatever fails to compile or link.
"""

import argparse
import contextlib
import json
import os
import re
import sys

sys.dont_write_bytecode = True  # nothing written into sonarlib's tree, a port's submodule
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from slport import cwnames, overlay, puns, rewrite  # noqa: E402
from slport.census import census  # noqa: E402
from slport import decomp as dc  # noqa: E402
from slport.decomp import Error, parse_address  # noqa: E402
from slport.declarations import check_declarations  # noqa: E402
from slport.headers import check_headers  # noqa: E402
from slport.libm import check_libm  # noqa: E402
from slport.locate import locate  # noqa: E402
from slport.manifest import KINDS, Tag, read_override, write_if_changed, write_lock  # noqa: E402
from slport.port import (Port, check, entry_of, header_entry, original_header, run_configure,  # noqa: E402
                         write_lock_at_head)
from slport.sdk import check_sdk  # noqa: E402
from slport.symbols import check_symbols  # noqa: E402
from slport.update import update  # noqa: E402

EXTENSIONS = {"C": ".c", "CXX": ".cpp"}
# The commands that read the decompilation's objdiff.json or compile_commands.json, which its configure writes.
READS_UNITS = ("check", "lock", "update", "new", "show", "status", "headers", "sdk", "puns")


def command_configure(port, args):
    passes = args.rewrite or []
    rewrite.check_passes(passes)
    if passes:
        rewrite.load()
    run_configure(port.manifest, port.decomp.root)
    check(port)
    out = os.path.abspath(args.out)
    sets = overlay.unit_sets(port.manifest, port.decomp)
    if passes:
        # The rewrite step writes every unit's file in tree/ as the build runs.
        plan = overlay.Plan()
        units = set(sets.units)
        for unit in port.decomp.units:
            if unit.name in units:
                source = port.decomp.path(unit.source)
                plan.overlays[source] = os.path.join(out, "tree", unit.source)
    else:
        plan = overlay.plan(port.manifest, port.decomp, port.lock, out)
        overlay.write(plan, out)
        rewrite.remove_outputs(out)
    text, include_dirs = overlay.cmake_text(port.manifest, port.decomp, port.lock, plan, sets, out, passes)
    for root in port.manifest.include:
        os.makedirs(os.path.join(out, "tree", root), exist_ok=True)
    shadows = overlay.shadows_dir(port.lock, out)
    os.makedirs(shadows, exist_ok=True)
    for name in os.listdir(os.path.dirname(shadows)):
        if name != os.path.basename(shadows):
            with contextlib.suppress(OSError):
                os.rmdir(os.path.join(os.path.dirname(shadows), name))
    write_if_changed(os.path.join(out, "sl_port.cmake"), text.encode())


def command_rewrite(port, args):
    passes = list(dict.fromkeys(args.passes))
    report = rewrite.run(port, args.out, passes, os.path.abspath(args.commands), args.jobs, args.check,
                         write=not args.faults)
    for name in passes:
        result = report.results[name]
        edits = sum(len(found) for found in result.edits.values())
        files = sum(1 for found in result.edits.values() if found)
        if args.check:
            print(f"sl_port: rewrite --check {name}: {edits} edit{'' if edits == 1 else 's'} left in {files} "
                  f"file{'' if files == 1 else 's'}, {len(result.left)} site{'' if len(result.left) == 1 else 's'} "
                  f"reported")
        else:
            print(f"sl_port: rewrite {name}: {edits} edit{'' if edits == 1 else 's'} in {files} "
                  f"file{'' if files == 1 else 's'}, {len(result.left)} site{'' if len(result.left) == 1 else 's'} "
                  f"left; parsed {report.parsed} of {report.units} units")
    if not args.check:
        faults = rewrite.fault_list(report, port.decomp, port.manifest)
        if args.faults:
            for fault in faults[:200]:
                print(fault)
            if len(faults) > 200:
                print(f"... and {len(faults) - 200} more")
            if faults:
                if report.errors:
                    print(f"libclang parse errors ({len(report.errors)} units; first 10):")
                    for error in report.errors[:10]:
                        print(f"  {error}")
                raise Error(f"rewrite --faults failed: {len(faults)} fault{'' if len(faults) == 1 else 's'}")
            print("sl_port: rewrite --faults passed")
        elif faults:
            reports = ", ".join(os.path.join(args.out, "rewrite", f"{name}.txt") for name in passes
                                if getattr(report.results[name], "FAULTS", ()))
            print(f"sl_port: rewrite: {len(faults)} fault{'' if len(faults) == 1 else 's'}, which --faults fails "
                  f"on, listed in {reports}")
            for fault in faults[:20]:
                print(f"  {fault}")
            if len(faults) > 20:
                print(f"  ... and {len(faults) - 20} more")
        return
    failures = []
    for name in passes:
        result = report.results[name]
        lines = rewrite._Lines()
        for path, found in sorted(result.edits.items()):
            for begin, end, text in found:
                failures.append(f"{rewrite._place(lines, path, begin, port.decomp, port.manifest)}: {name} would "
                                f"edit: {text.decode(errors='replace')!r}")
    for path, line, option, text in report.diagnostics:
        failures.append(f"{path}:{line}: {text} [{option}]")
    for failure in failures[:200]:
        print(failure)
    if len(failures) > 200:
        print(f"... and {len(failures) - 200} more")
    if failures:
        raise Error(f"rewrite --check failed: {len(failures)} edit{'' if len(failures) == 1 else 's'} or "
                    f"diagnostic{'' if len(failures) == 1 else 's'} left")
    print("sl_port: rewrite --check passed")


def command_check(port, args):
    check(port)
    print("sl_port: check passed")


def command_lock(port, args):
    lock = write_lock_at_head(port, args.repin)
    overrides, headers = len(lock["overrides"]), len(lock["headers"])
    print(f"sl_port: port.lock at {lock['decomp']['commit'][:12]}, {overrides} override{'' if overrides == 1 else 's'}"
          f" and {headers} shadowed header{'' if headers == 1 else 's'}")


def command_update(port, args):
    update(port, args.commit, args.dry_run, os.path.abspath(args.resolved) if args.resolved else None)


def _pinned(port):
    head = dc.head(port.decomp.root)
    if head != port.lock["decomp"]["commit"]:
        raise Error(f"the decompilation is at {head[:12]}, the lock at {port.lock['decomp']['commit'][:12]}: "
                    f"run 'sl_port.py check'")


def default_file(located):
    """The symbol's qualified name, '::' written '_', with the unit's extension."""
    name = cwnames.parse(located.symbol.name)
    text = "_".join(name.qualifiers + [name.base]) if not name.is_c else name.base
    text = re.sub(r"[^A-Za-z0-9_]", "_", text)
    return text + EXTENSIONS[located.symbol.unit.language]


def command_new(port, args):
    _pinned(port)
    if args.kind not in KINDS:
        raise Error(f"the kind {args.kind!r} is not one of {', '.join(KINDS)}")
    section, address = parse_address(args.address)
    located = locate(port.decomp, args.module, section, address, port.manifest.resolve_flags)
    file = "override/" + (args.file or default_file(located))
    if os.path.exists(port.path(file)):
        raise Error(f"{file} exists; give another file name")
    if any(entry["module"] == args.module and entry["address"] == dc.format_address(section, address)
           for entry in port.lock["overrides"]):
        raise Error(f"{args.module} {dc.format_address(section, address)} already has an override")
    tag = Tag(args.module, section, address, args.kind, None)
    write_if_changed(port.path(file), tag.line().encode() + located.text + b"\n")
    port.lock["overrides"].append(entry_of(file, tag, located, port.decomp))
    write_lock(port.manifest, port.lock)
    print(f"sl_port: wrote {file}, {located.symbol.name} from {located.source}:{located.line}")


def command_shadow(port, args):
    _pinned(port)
    if args.kind not in KINDS:
        raise Error(f"the kind {args.kind!r} is not one of {', '.join(KINDS)}")
    include = args.path.replace("\\", "/").lstrip("/")
    original = original_header(port.manifest, port.decomp, include)
    if original is None:
        raise Error(f"no include root or stand-in of the decompilation has {include}")
    file = "include/" + include
    if os.path.exists(port.path(file)):
        raise Error(f"{file} exists")
    with open(port.decomp.path(original), "rb") as handle:
        data = handle.read()
    write_if_changed(port.path(file), f"// sonar-shadow: {args.kind}\n".encode() + data)
    port.lock["headers"].append(header_entry(port, port.decomp, file))
    write_lock(port.manifest, port.lock)
    print(f"sl_port: wrote {file}, a copy of {original}")


def command_show(port, args):
    section, address = parse_address(args.address)
    name = text = None
    for entry in port.lock["overrides"] if port.has_lock() else ():
        if entry["module"] == args.module and entry["address"] == dc.format_address(section, address):
            tag, text = read_override(port.path(entry["file"]))
            name = tag.name
    located = locate(port.decomp, args.module, section, address, port.manifest.resolve_flags, name, text)
    last = located.line + located.text.count(b"\n")
    print(f"symbol  {located.symbol.name}")
    print(f"unit    {located.symbol.unit.name}")
    print(f"source  {located.source}:{located.line}-{last}")
    sys.stdout.flush()
    sys.stdout.buffer.write(located.text + b"\n")


def command_status(port, args):
    units = port.decomp.units
    sets = overlay.unit_sets(port.manifest, port.decomp)
    rows = [
        ("units", len(units)),
        ("matched", sum(1 for unit in units if unit.complete)),
        ("with source", sum(1 for unit in units if unit.compiles)),
        ("replaced", len(sets.replaced)),
        ("left out", len(sets.left_out)),
        ("missing", len(sets.missing)),
    ]
    for label, count in rows:
        print(f"{label:<12}{count}")
    lock = port.lock if port.has_lock() else {"overrides": [], "headers": []}
    for label, entries in (("overrides", lock["overrides"]), ("headers", lock["headers"])):
        kinds = {}
        for entry in entries:
            kinds[entry["kind"]] = kinds.get(entry["kind"], 0) + 1
        detail = ", ".join(f"{kind} {kinds[kind]}" for kind in KINDS if kind in kinds)
        print(f"{label:<12}{len(entries)}" + (f" ({detail})" if detail else ""))
    if sets.missing:
        print("missing units:")
        for name in sets.missing:
            print(f"  {name}")


def command_headers(port, args):
    units, in_decomp, in_port = check_headers(port.manifest, port.decomp, os.path.abspath(args.out),
                                              os.path.abspath(args.commands))
    print(f"{'units':<12}{units}")
    print(f"{'headers':<12}{in_decomp} in the decompilation, {in_port} in the port")


def command_libm(args):
    count = check_libm(args.objects, args.nm)
    print(f"sl_port: libm passed, {count} object{'' if count == 1 else 's'} calling none of the host's math library")


def command_symbols(args):
    count = check_symbols(args.none, args.files, args.nm)
    print(f"sl_port: symbols passed, {count} file{'' if count == 1 else 's'} with no symbol {args.none} finds")


def command_sdk(port, args):
    missing, present = check_sdk(port.manifest, port.decomp, args.libraries, args.nm)
    for name, uses in missing:
        print(f"missing {name} {uses}")
    print(f"ok {present}")
    if missing:
        raise Error(f"{len(missing)} of the {len(missing) + present} SDK functions the game calls are not defined")


def command_declarations(port, args):
    found, entries = check_declarations(args.sarif, args.reviewed, port.manifest.root, args.out)
    counts = {}
    for item in found:
        counts[item.kind] = counts.get(item.kind, 0) + 1
    fixed = sum(1 for entry in entries if entry.fixed_by)
    detail = ", ".join(f"{kind} {counts[kind]}" for kind in sorted(counts))
    print(f"sl_port: declarations passed, {len(found)} warning{'' if len(found) == 1 else 's'} of GCC's LTO"
          + (f" ({detail})" if detail else "") + f", each in the reviewed list's {len(entries)} entries, "
          f"{fixed} of them fixed by the port")


def command_puns(port, args):
    report, findings, new, stale, path = puns.check(port, args.out, os.path.abspath(args.commands),
                                                    os.path.abspath(args.safe), args.jobs)
    shown = os.path.relpath(path)
    for item in new[:200]:
        print(f"{item.where}: {item.pattern} in {item.function} ({item.unit} {item.address}): {item.types}, "
              f"neither fixed nor in the safe list; the entry: [[safe]] {puns.entry_text(item)}")
    if len(new) > 200:
        print(f"... and {len(new) - 200} more, in {shown}")
    for entry, ordinal in stale:
        print(f"{args.safe}: {entry.function} {entry.pattern} {entry.types} #{ordinal}: no finding is this entry's; "
              f"remove it")
    if new or stale:
        if report.errors:
            print(f"libclang parse errors ({len(report.errors)} units; first 10):")
            for error in report.errors[:10]:
                print(f"  {error}")
        raise Error(f"puns failed: {len(new)} finding{'' if len(new) == 1 else 's'} not in the safe list, "
                    f"{len(stale)} stale entr{'y' if len(stale) == 1 else 'ies'}; the report: {shown}")
    counts = {}
    for item in findings:
        counts[item.pattern] = counts.get(item.pattern, 0) + 1
    detail = ", ".join(f"{pattern} {counts[pattern]}" for pattern in puns.PATTERNS if pattern in counts)
    print(f"sl_port: puns passed, {len(findings)} finding{'' if len(findings) == 1 else 's'}"
          + (f" ({detail})" if detail else "") + f", each in the safe list; parsed {report.parsed} of "
          f"{report.units} units; the report: {shown}")


def skip_puns(args):
    """Why the puns check cannot run here, or None: no libclang, or no compile_commands.json."""
    if not os.path.exists(args.commands):
        return f"no {args.commands}"
    try:
        rewrite.load()
    except Error as error:
        return str(error)
    return None


def command_census(args):
    port = Port(args.port)
    target = args.target or port.manifest.name + "_game"
    found = census(args.build, target, args.nm, port.decomp)
    print(f"compiling {len(found['compiling'])}")
    print(f"failing {len(found['failing'])}")
    print(f"missing {len(found['missing'])}")
    print(f"uninitialized {len(found['uninitialized'])}")
    print(f"host-initialized {len(found['host_initialized'])}")
    for unit, errors in found["failing"]:
        print(f"failed {unit} {errors}")
    for name, uses in found["missing"]:
        print(f"missing {name} {uses}")
    for unit in found["uninitialized"]:
        print(f"uninitialized {unit}")
    for unit in found["host_initialized"]:
        print(f"host-initialized {unit}")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as file:
            json.dump(found, file, indent=1)
            file.write("\n")


class _ArgParser(argparse.ArgumentParser):
    def convert_arg_line_to_args(self, arg_line):
        line = arg_line.strip()
        return [line] if line else []


def main(argv):
    parser = _ArgParser(prog="sl_port.py", description=__doc__.split("\n\n")[0],
                        formatter_class=argparse.RawDescriptionHelpFormatter,
                        fromfile_prefix_chars="@")
    parser.add_argument("--port", default=".", help="the port's root (default: the current directory)")
    commands = parser.add_subparsers(dest="command", required=True)
    sub = commands.add_parser("configure")
    sub.add_argument("--out", required=True)
    sub.add_argument("--rewrite", action="append", metavar="pass")
    sub = commands.add_parser("rewrite")
    sub.add_argument("--out", required=True)
    sub.add_argument("--pass", dest="passes", action="append", required=True, metavar="pass")
    sub.add_argument("--jobs", type=int, help="the parses at once (default: the host's processors, up to 8)")
    modes = sub.add_mutually_exclusive_group()
    modes.add_argument("--check", action="store_true")
    modes.add_argument("--faults", action="store_true")
    sub.add_argument("commands", metavar="compile_commands.json")
    commands.add_parser("check")
    sub = commands.add_parser("lock")
    sub.add_argument("--repin", action="store_true")
    sub = commands.add_parser("update")
    sub.add_argument("commit", nargs="?")
    sub.add_argument("--dry-run", action="store_true")
    sub.add_argument("--resolved")
    sub = commands.add_parser("new")
    sub.add_argument("module")
    sub.add_argument("address")
    sub.add_argument("kind")
    sub.add_argument("file", nargs="?")
    sub = commands.add_parser("shadow")
    sub.add_argument("path")
    sub.add_argument("kind")
    sub = commands.add_parser("show")
    sub.add_argument("module")
    sub.add_argument("address")
    commands.add_parser("status")
    sub = commands.add_parser("headers")
    sub.add_argument("--out", required=True)
    sub.add_argument("commands", metavar="compile_commands.json")
    sub = commands.add_parser("libm")
    sub.add_argument("--nm", default="nm")
    sub.add_argument("objects", nargs="+", metavar="object")
    sub = commands.add_parser("symbols")
    sub.add_argument("--none", required=True, metavar="regex", help="the symbols no file may define or use")
    sub.add_argument("--nm", default="nm")
    sub.add_argument("files", nargs="+", metavar="file")
    sub = commands.add_parser("sdk")
    sub.add_argument("--nm", default="nm")
    sub.add_argument("libraries", nargs="+", metavar="library")
    sub = commands.add_parser("declarations")
    sub.add_argument("--reviewed", required=True, metavar="file")
    sub.add_argument("--out", required=True, metavar="dir")
    sub.add_argument("sarif")
    sub = commands.add_parser("puns")
    sub.add_argument("--safe", required=True, metavar="file", help="the port's safe list")
    sub.add_argument("--out", required=True, metavar="dir", help="the build's sl_port folder")
    sub.add_argument("--jobs", type=int, help="the parses at once (default: the host's processors, up to 8)")
    sub.add_argument("--skip-missing", metavar="test",
                     help="without libclang or the commands, print '<test>: skipped, <why>' and pass")
    sub.add_argument("commands", metavar="compile_commands.json")
    sub = commands.add_parser("census", description="Builds the game's library from the build directory, going on "
                              "past failures, and prints the units that compile and fail and the names nothing "
                              "defines. Linux's ELF objects by GCC or Clang only.")
    sub.add_argument("--target", help="the game's library (default: <port.toml's port.name>_game)")
    sub.add_argument("--nm", help="nm (default: the build's CMAKE_NM)")
    sub.add_argument("--json", metavar="file", help="write the census as JSON")
    sub.add_argument("build", metavar="build_dir")
    for name in ("configure", "rewrite", "check", "lock", "update", "new", "shadow", "show", "status", "headers",
                 "libm", "symbols", "sdk", "census", "declarations", "puns"):
        commands.choices[name].add_argument("--port", default=argparse.SUPPRESS, help=argparse.SUPPRESS)
    args = parser.parse_args(argv[1:])
    try:
        if args.command in ("libm", "symbols", "census"):
            globals()["command_" + args.command](args)
            return 0
        if args.command == "puns" and args.skip_missing:
            why = skip_puns(args)
            if why:
                print(f"{args.skip_missing}: skipped, {why}")
                return 0
        port = Port(args.port)
        if args.command in READS_UNITS:
            run_configure(port.manifest, port.decomp.root)
        globals()["command_" + args.command](port, args)
    except Error as error:
        sys.stderr.write(f"sl_port: {error}\n")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
