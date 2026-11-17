#!/usr/bin/env python3
"""The fixture's configure: objdiff.json and compile_commands.json from its config, as dtk-template's writes them.

Each module's splits.txt names its units, '<module>/<path without extension>'; a unit whose file is under src/ has it
as its source, and one whose file is not has none."""

import json
import os
import re

ROOT = os.path.dirname(os.path.abspath(__file__))
CONFIG = "config/GFXE01/config.yml"


def modules():
    text = open(os.path.join(ROOT, CONFIG)).read()
    name = re.search(r"^name: (\S+)", text, re.M).group(1)
    found = [(name, re.search(r"^splits: (\S+)", text, re.M).group(1))]
    for obj, splits in re.findall(r"^- object: (\S+)\n(?:  .*\n)*?  splits: (\S+)", text, re.M):
        found.append((obj.rsplit("/", 1)[-1].rsplit(".", 1)[0], splits))
    return found


def main():
    units = []
    commands = []
    for module, splits in modules():
        for line in open(os.path.join(ROOT, splits)):
            if not line.strip() or line[0].isspace() or line.startswith("Sections:"):
                continue
            path = line.split(":", 1)[0]
            stem = path.rsplit(".", 1)[0]
            source = "src/" + path
            cxx = path.endswith(".cpp")
            unit = {"name": f"{module}/{stem}", "target_path": f"build/GFXE01/obj/{stem}.o",
                    "scratch": {"platform": "gc_wii", "compiler": "mwcc_247_92",
                                "c_flags": ("-lang c++ " if cxx else "-lang c ") + "-char signed -d FIXTURE=1"},
                    "metadata": {"complete": True, "auto_generated": False}}
            if os.path.exists(os.path.join(ROOT, source)):
                unit["metadata"]["source_path"] = source
                unit["base_path"] = f"build/GFXE01/src/{stem}.o"
                commands.append({
                    "directory": ROOT, "file": os.path.join(ROOT, source),
                    "arguments": ["clang", "-x", "c++" if cxx else "c", "-Iinclude", "-Isrc", "-DFIXTURE=1", "-c",
                                  os.path.join(ROOT, source), "-o", f"build/GFXE01/src/{stem}.o"]})
            units.append(unit)
    with open(os.path.join(ROOT, "objdiff.json"), "w") as file:
        json.dump({"min_version": "2.0.0", "custom_make": "ninja", "units": units}, file, indent=2)
    with open(os.path.join(ROOT, "compile_commands.json"), "w") as file:
        json.dump(commands, file, indent=2)


if __name__ == "__main__":
    main()
