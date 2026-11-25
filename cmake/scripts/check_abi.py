#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The abi_check test: libsonar's binary interface against the baseline in abi/, with libabigail.

  check_abi.py --abidw <abidw> --abidiff <abidiff> --library <libsonar> --baseline <abi/libsonar-....abi>
               --source-dir <sonarlib's source> --work-dir <a scratch directory in the build>
               --headers-dir <a public header directory> [--headers-dir ...] [--record]

abidw records the library's interface: its exported functions and the types they reach, as far as the public headers
define them. A type defined elsewhere, such as the C++ class behind an opaque handle, is left out, so its changes are
not changes to the interface. The baseline is such a record of the last release, made with --record.

The check compares the two with abidiff and judges what changed by the library's SONAME:

- The same SONAME as the baseline's: the library promises the same interface, so only additions pass: new
  functions, new values at the end of an enum, and fields added at the end of a struct that may grow. A struct may
  grow when its first field is struct_size, or when the comment just before it says that it "may gain fields at its
  end". Its fields are only ever appended where they grow it, so the check takes them off before abidiff compares, and
  then any other change to it, such as a field's new type, still fails.
- Another SONAME: the version says the interface may break (before 1.0 a new minor version, from 1.0 a new major one).
  The check prints what changed and passes; the release records a new baseline.

The baseline holds no locations and its paths are relative to the source, so it is the same on every checkout.
Exit status: 0 passed, 1 failed, 77 skipped (the library has no debug information to read its types from).
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET

SKIP = 77

# A comment that says its struct may grow, ending just before the struct's typedef.
_MARKED_GROWABLE = re.compile(
    r"may\s+gain\s+fields\s+at\s+its\s+end(?:(?!\*/).)*\*/\s*typedef\s+struct\s+(\w+)", re.DOTALL)


def record(args, out_path):
    """Writes the library's interface as abidw records it, with the source directory taken off its paths."""
    command = [args.abidw, "--exported-interfaces-only", "--no-elf-needed", "--no-show-locs", "--no-corpus-path",
               "--no-comp-dir-path", "--type-id-style", "hash", "-o", out_path]
    for directory in args.headers_dir:
        command += ["--headers-dir", directory]
    command.append(args.library)
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f"abi_check: abidw could not read {args.library} ({result.returncode}):\n"
                 f"{result.stdout}{result.stderr}")
    with open(out_path, encoding="utf-8") as f:
        text = f.read()
    prefix = os.path.abspath(args.source_dir).rstrip("/") + "/"
    text = text.replace("path='" + prefix, "path='")
    with open(out_path, "w", encoding="utf-8") as f:
        f.write(text)
    return text


def soname(text):
    match = re.search(r"<abi-corpus [^>]*soname='([^']*)'", text)
    return match.group(1) if match else ""


def marked_growable(header_dirs):
    """The structs whose comments say they may gain fields at their end."""
    names = set()
    for directory in header_dirs:
        for root, _, files in os.walk(directory):
            for name in files:
                if name.endswith(".h"):
                    with open(os.path.join(root, name), encoding="utf-8") as f:
                        names.update(_MARKED_GROWABLE.findall(f.read()))
    return names


def members(struct):
    """A struct's fields as (name, offset in bits)."""
    fields = []
    for member in struct.findall("data-member"):
        if member.get("static") == "yes":
            continue
        var = member.find("var-decl")
        fields.append((var.get("name") if var is not None else "", int(member.get("layout-offset-in-bits", "0"))))
    return fields


def structs(root):
    """Each defined struct's elements by name: a type appears once in each translation unit that uses it."""
    found = {}
    for element in root.iter("class-decl"):
        if element.get("is-declaration-only") == "yes" or not element.get("name"):
            continue
        found.setdefault(element.get("name"), []).append(element)
    return found


# The compilers' own types that GCC and Clang name differently, by the name Clang gives them.
_BUILTIN_NAMES = {"typedef__va_list_tag__va_list_tag": "__va_list_tag"}


def normalize(root):
    """Gives the compilers' own types one name, and takes off libabigail's type hashes, so that a struct cut back
    below compares by its fields alone."""
    for element in root.iter():
        element.attrib.pop("hash", None)
        name = element.get("name")
        if name in _BUILTIN_NAMES:
            element.set("name", _BUILTIN_NAMES[name])


def cut_appended_fields(baseline, current, growable):
    """Takes the fields appended to each growable struct off the current record. Returns what each struct gained.

    A struct's fields count as appended when the baseline's fields start it, by name and offset, and each new one
    lies at or past the baseline's size, which the struct outgrew. Anything else is left for abidiff to report."""
    grown = []
    old_structs = structs(baseline)
    for name, elements in sorted(structs(current).items()):
        if name not in growable or name not in old_structs:
            continue
        old = old_structs[name][0]
        old_fields = members(old)
        old_size = int(old.get("size-in-bits", "0"))
        for element in elements:
            fields = members(element)
            size = int(element.get("size-in-bits", "0"))
            added = fields[len(old_fields):]
            if (not added or fields[:len(old_fields)] != old_fields or size <= old_size
                    or any(offset < old_size for _, offset in added)):
                continue
            for member in [m for m in element.findall("data-member") if m.get("static") != "yes"][len(old_fields):]:
                element.remove(member)
            element.set("size-in-bits", str(old_size))
            entry = f"{name}: {', '.join(field for field, _ in added)}"
            if entry not in grown:
                grown.append(entry)
    return grown


def abidiff(args, old_path, new_path, *options):
    result = subprocess.run([args.abidiff, "--no-default-suppression", *options, old_path, new_path],
                            capture_output=True, text=True)
    if result.returncode & 1:
        sys.exit(f"abi_check: abidiff failed ({result.returncode}):\n{result.stdout}{result.stderr}")
    return result.returncode, result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--abidw", required=True)
    parser.add_argument("--abidiff")
    parser.add_argument("--library", required=True)
    parser.add_argument("--baseline", required=True)
    parser.add_argument("--source-dir", required=True)
    parser.add_argument("--work-dir", required=True)
    parser.add_argument("--headers-dir", action="append", default=[])
    parser.add_argument("--record", action="store_true", help="write the baseline instead of checking against it")
    args = parser.parse_args()
    os.makedirs(args.work_dir, exist_ok=True)

    current_path = os.path.join(args.work_dir, "libsonar.abi")
    current_text = record(args, current_path)
    if "<class-decl " not in current_text and "<enum-decl " not in current_text:
        print(f"abi_check: {args.library} has no debug information to read its types from; build it with -g",
              file=sys.stderr)
        return SKIP
    if args.record:
        shutil.copyfile(current_path, args.baseline)
        functions = len(set(re.findall(r"<elf-symbol name='([^']*)' type='func-type'", current_text)))
        print(f"abi_check: recorded {soname(current_text)}'s interface, {functions} functions, in {args.baseline}")
        return 0
    if not args.abidiff:
        sys.exit("abi_check: give --abidiff to check against the baseline")

    with open(args.baseline, encoding="utf-8") as f:
        baseline_text = f.read()
    baseline = ET.fromstring(baseline_text)
    current = ET.fromstring(current_text)
    old_soname, new_soname = soname(baseline_text), soname(current_text)

    growable = {name for name, elements in structs(baseline).items()
                if members(elements[0])[:1] == [("struct_size", 0)]}
    growable |= marked_growable(args.headers_dir)
    grown = cut_appended_fields(baseline, current, growable)
    normalize(baseline)
    normalize(current)
    old_path = os.path.join(args.work_dir, "baseline.cmp.abi")
    new_path = os.path.join(args.work_dir, "libsonar.cmp.abi")
    ET.ElementTree(baseline).write(old_path, encoding="unicode")
    ET.ElementTree(current).write(new_path, encoding="unicode")

    status, report = abidiff(args, old_path, new_path)
    if grown:
        print("abi_check: structs that gained fields at their end:\n  " + "\n  ".join(grown))
    if status == 0:
        print(f"abi_check: {new_soname}'s interface matches {args.baseline}")
        return 0
    if new_soname != old_soname:
        print(f"abi_check: {new_soname} is a new interface version after {old_soname}, which {args.baseline} "
              f"records, so it may break it. What changed:\n{report}")
        return 0
    additions_only, _ = abidiff(args, old_path, new_path, "--no-added-syms")
    if additions_only == 0:
        print(f"abi_check: {new_soname} adds to the interface {args.baseline} records:\n{report}")
        return 0
    print(f"abi_check: {new_soname} changes the interface {args.baseline} records, under the same SONAME. Undo the "
          f"change, or raise the version (before 1.0 the minor, from 1.0 the major) with CHANGELOG.md saying so:\n"
          f"{report}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
