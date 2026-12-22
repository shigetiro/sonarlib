# SPDX-License-Identifier: GPL-3.0-or-later
"""No game object calls the host's math library: a port computes the game's math with the decompilation's own MSL,
under sonar/legacy/libm.h's names."""

import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

from .decomp import Error

_BATCH_SIZE = 128
_BATCH_CHARS = 24000


def _batches(paths):
    out = []
    cur = []
    chars = 0
    for path in paths:
        step = len(path) + 3
        if cur and (len(cur) >= _BATCH_SIZE or chars + step > _BATCH_CHARS):
            out.append(cur)
            cur = []
            chars = 0
        cur.append(path)
        chars += step
    if cur:
        out.append(cur)
    return out

# C17's <math.h> functions (7.12), each in its double, float and long double forms.
_C17 = """
acos asin atan atan2 cos sin tan acosh asinh atanh cosh sinh tanh exp exp2 expm1 frexp ilogb ldexp log log10 log1p
log2 logb modf scalbn scalbln cbrt fabs hypot pow sqrt erf erfc lgamma tgamma ceil floor nearbyint rint lrint llrint
round lround llround trunc fmod remainder remquo copysign nan nextafter nexttoward fdim fmax fmin fma
""".split()
# The helpers glibc's classification macros call when the compiler gives no builtin.
_GLIBC = "__fpclassify __isnan __isinf __finite __signbit __issignaling __iseqsig".split()
# fma and fmaf, which sl_fp_madds and its kin call on a host without the instruction: the one fused operation the
# exact-sim rules allow.
_ALLOWED = {"fma", "fmaf"}

HOST_LIBM = {name + suffix for name in _C17 + _GLIBC for suffix in ("", "f", "l")} - _ALLOWED


def c_name(symbol):
    """A symbol nm prints as the C name it stands for: without ELF's version (sinf@GLIBC_2.2.5), and without the
    underscore Mach-O puts before each C name (_sinf), which no C name of the math library begins with."""
    name = symbol.split("@")[0]
    return name[1:] if name.startswith("_") and name[1:] in HOST_LIBM else name


def undefined_symbols(nm, path):
    """The symbols the object at path uses and does not define, by nm."""
    try:
        result = subprocess.run([nm, "-u", "-j", path], capture_output=True, text=True)
    except OSError as error:
        raise Error(f"cannot run {nm}: {error}") from None
    if result.returncode != 0:
        raise Error(f"{nm} failed on {path}:\n{result.stderr.strip()}")
    return [line.strip() for line in result.stdout.splitlines() if line.strip()]


def _check_batch(nm, batch):
    """Returns per-object failure strings for batch, scanning the whole batch in one nm call when clean."""
    if len(batch) > 1:
        try:
            result = subprocess.run([nm, "-u", "-j", *batch], capture_output=True, text=True)
        except OSError as error:
            raise Error(f"cannot run {nm}: {error}") from None
        if result.returncode == 0:
            hit = False
            for line in result.stdout.splitlines():
                sym = line.strip()
                if not sym or sym.endswith(":"):
                    continue
                if c_name(sym) in HOST_LIBM:
                    hit = True
                    break
            if not hit:
                return []
    failures = []
    for path in batch:
        calls = sorted({c_name(symbol) for symbol in undefined_symbols(nm, path)} & HOST_LIBM)
        if calls:
            failures.append(f"{path} calls the host's math library: {', '.join(calls)}")
    return failures


def check_libm(objects, nm="nm"):
    """Raises Error naming each object and each function of the host's math library it calls; else the number of
    objects checked."""
    if not objects:
        raise Error("libm: no objects to check")
    batches = _batches(objects)
    workers = min(len(batches), os.cpu_count() or 1, 8)
    if workers <= 1:
        results = [_check_batch(nm, batch) for batch in batches]
    else:
        with ThreadPoolExecutor(max_workers=workers) as pool:
            results = list(pool.map(lambda batch: _check_batch(nm, batch), batches))
    failures = [line for group in results for line in group]
    if failures:
        raise Error(f"{len(failures)} of {len(objects)} objects call the host's math library, where the game's own "
                    f"MSL must compute (sonar/legacy/libm.h):\n" + "\n".join("  " + line for line in failures))
    return len(objects)
