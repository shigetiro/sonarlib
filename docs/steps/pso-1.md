# Step 1: Project OSP's repository

Phantasy Star Online's port, as its developer named it on 2026-11-20: Project OSP, in the repository `project-osp`.
It was started as `pso-sonarlib` in M7's step 1c ([m7-1c.md](m7-1c.md)). This step makes it the port's lasting home:

- simple to get, build and update;
- licensed;
- its sonarlib fetched by its build ([decisions.md](../decisions.md) D15, as amended that day);
- its decompilation moved to pso-decomp's master, matched in full.

No unit is compiled yet. Step 2 starts that.

## The repository

- **`LICENSE`:** the GNU GPL version 3, the same text as sonarlib's. The port is GPL-3.0-or-later.
- **`.gitmodules`:** `decomp` only (`git@github.com:zeroz41/pso-decomp.git`, branch `master`). The `sonarlib`
  submodule is removed.
- **`CMakeLists.txt`:**
  - CMake 3.28, the project `osp` in C and C++.
  - `SONARLIB_DIR`, a cache path, empty by default. When set, it becomes `FETCHCONTENT_SOURCE_DIR_SONARLIB`.
  - `FetchContent_Declare(sonarlib GIT_REPOSITORY git@github.com:zeroz41/sonarlib.git GIT_TAG <commit> EXCLUDE_FROM_ALL)`
    and `FetchContent_MakeAvailable`. The commit is sonarlib's at the step, `b89cae4`.
  - `SonarPort.cmake` included from the fetched source, and `sonar_port_read(PREFIX OSP PORT ...)`.
  - The tests `osp_check` and `osp_status`.
- **`CMakePresets.json`:** one preset of each type, `default`. It uses Ninja, `build/` and `RelWithDebInfo`, and
  its workflow configures, builds and tests.
- **`port.toml`:** as 1c's, with `name = "osp"`, `prefix = "OSP"` and the gate
  `cmake --workflow --preset default`.
- **`osp`:** a bash script, run from anywhere on the checkout it is in. `./osp` alone prints its commands:

  | Command | What it does |
  |---|---|
  | `build` | Initializes the submodule if the clone skipped it. Stops with a message when `decomp/orig/GPOE8P` holds no disc. Configures, passing `SONARLIB_DIR` from the environment or empty, and builds. |
  | `test` | `build`, then `ctest --preset default`. |
  | `status`, `check`, `update [<commit>] [--dry-run] [--resolved <dir>]` | `sl_port.py`'s, for this port. |
  | `show <address>`, `new <address> <kind> [<file>]` | `sl_port.py`'s, with the module `psov3`. |
  | `shadow <header> <kind>` | `sl_port.py`'s. |

  `sl_port.py` is taken from `SONARLIB_DIR` when it is set, and otherwise from the fetched source in
  `build/_deps/sonarlib-src`. The script configures first when that source is missing.
- **`README.md`:** what the port is, how to get it, build it and take the decompilation's new work, and its license.
- **`CONTRIBUTING.md`:** the gate, where a change goes (upstream, then sonarlib, then the port's edits), the kinds,
  and the commits.
- **`docs/architecture.md`:** the layers, the rules, how the port keeps up with the decompilation, 64-bit and the
  host, the files, and a pointer to these steps.
- **The pin:** `./osp update` moves the decompilation from `5175ead7f` to master's `49b48c32e`, "Matchpassz (#332)",
  169 commits later. The port has no edits to merge yet.

## Proof

- **From a fresh clone.** `git clone --recurse-submodules`, the disc linked into `decomp/orig/GPOE8P`. Then
  `./osp test` fetches sonarlib, configures the decompilation, and passes `osp_check` and `osp_status`.
- **`./osp status`:**
  - 2,449 units, all 2,449 matched, as pso-decomp's `objdiff.json` counts them;
  - 2,447 with a source;
  - 2 missing: TRK's `targsupp` and `exception`, assembly only. The host leaves them out in step 2.
- **`./osp update --dry-run`** at the pin moves nothing.
- **`SONARLIB_DIR=<checkout> ./osp build`** builds against that checkout, and `./osp build` without it goes back to
  the fetched commit.

## What it leaves out

- Compiling any unit, which is step 2 on.
- Moving Twilight Princess's `tp-sonarlib` off its sonarlib submodule. It moves at its next step.
- A sonarlib package that serves a port by `find_package`. The installed package does not carry
  `SonarPort.cmake` or `tools/port` yet, so a port fetches the source until 1.0.

## Documents

- [decisions.md](../decisions.md): D15 amended, sonarlib fetched by a port's build; D50's reasoning to match.
- [porting-model.md](../porting-model.md), Where a port lives: the tree and `sl_port.py`'s path.
- [architecture.md](../architecture.md): how a port consumes sonarlib.
- [roadmap.md](../roadmap.md): Active work, M7's introduction, the new section for Phantasy Star Online, and Later.
