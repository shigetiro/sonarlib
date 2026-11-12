#!/usr/bin/env python3
# gpu_timestamps: a program's use of the GPU, timed by the GPU's own clock (docs/validation.md, Measured runs).
#
# The program runs under VK_LAYER_SONAR_gpu_timestamps (layer.c beside this file), which writes a row for each primary
# command buffer: seq cpu_begin gpu_start gpu_end cpu_record_ns thread. This script runs the program, reads the rows
# and prints the GPU's time a frame and its share of a second, the CPU's share of a core and nvidia-smi's clocks.
# Standard library only; run it with python3 -I.
#
#   run [--size WxH] [--cap N] -- <program> <args>   one run and its figures
#   grid -- <program> <args>                          the standard run: three sizes, five caps and uncapped
#   scales -- <program> <args>                        the measured runs: render scales 1, 3 and 5, three runs each
#   analyze <rows> [--fps-lines FILE | --frames N]    the figures of rows already written
#
# The program's arguments may name {size} (WxH), {cap} (the frame limit, 0 uncapped), {pacing} (limiter, or immediate
# with cap 0), {scale} (scales only) and {user} (a fresh directory each run). The program must print a stderr line
# beginning "fps <n> tick <t>" each second of the host's time, or, for scales, a stdout line holding "frames <n>",
# the frames it measured, "frames" a word of its own. SDL_VIDEO_DRIVER=offscreen and SDL_AUDIO_DRIVER=dummy are
# always set, so nothing opens on the desktop.
#
# The analysis (16c's spec, The measurement):
#   - rows of six fields from the counted threads (every thread, or those whose names begin with a --threads prefix),
#     with a start above zero, an end at or after it and a duration under 10^8 ns;
#   - the window: the rows starting from 2/5 to 19/20 of the span from their first start to their last end;
#   - the drop rule: of the durations sorted, a duration over three times the median of the longest 2/5 is another
#     process's work, dropped and counted;
#   - with fps lines: fps is their median from --from-tick on; the GPU's time a second is the window's kept durations
#     over the window's span; GPU us a frame is that over fps, and the share is it as a percentage of a second;
#   - with frames: GPU us a frame is all the rows' kept durations over the frames, as a measured run's command
#     buffers a frame vary.
# Each thread is also analyzed alone, as --threads with its name would count it, so one run gives every thread's
# figures and each thread's.

import argparse
import collections
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

LAYER = "VK_LAYER_SONAR_gpu_timestamps"
SIZES = ("1280x720", "2560x1369", "3840x2160")
CAPS = (60, 120, 240, 500, 1000, 0)
SCALES = (1, 3, 5)
SCALE_PIXELS = 640 * 480  # a measured run draws 640 x 480 times its scale
MAX_DURATION_NS = 10**8
FPS_LINE = re.compile(r"fps (\d+(?:\.\d+)?) tick (\d+)")
# "frames" a word of its own: the port's play line, before its measure line, holds "refused-frames 0".
FRAMES = re.compile(r"(?<!\S)frames (\d+)")
SUBSTITUTED = ("{size}", "{cap}", "{pacing}", "{scale}", "{user}")


class Failure(Exception):
    pass


def read_rows(lines, threads):
    """The counted rows as (start, end, thread), sorted by start."""
    prefixes = tuple(threads)
    rows = []
    for line in lines:
        fields = line.split()
        if len(fields) != 6:
            continue
        try:
            start, end = int(fields[2]), int(fields[3])
        except ValueError:
            continue
        if prefixes and not fields[5].startswith(prefixes):
            continue
        if start > 0 and end >= start and end - start < MAX_DURATION_NS:
            rows.append((start, end, fields[5]))
    rows.sort()
    return rows


def drop(durations):
    """(kept, dropped count, limit in ns): the drop rule over durations."""
    ordered = sorted(durations)
    if not ordered:
        return [], 0, 0
    limit = 3 * statistics.median(ordered[len(ordered) * 3 // 5:])
    kept = [d for d in ordered if d <= limit]
    return kept, len(ordered) - len(kept), limit


def window(rows):
    """(the rows starting in the window, its span in ns)."""
    first = rows[0][0]
    last = max(end for _, end, _ in rows)
    low = first + (last - first) * 2 // 5
    high = first + (last - first) * 19 // 20
    return [row for row in rows if low <= row[0] < high], high - low


def fps_of(lines, from_tick):
    values = []
    for line in lines:
        match = FPS_LINE.match(line)
        if match and int(match.group(2)) >= from_tick:
            values.append(float(match.group(1)))
    return statistics.median(values) if values else None


def frames_of(text):
    match = FRAMES.search(text)
    return int(match.group(1)) if match else None


Figures = collections.namedtuple("Figures", "rows window dropped limit us_frame share")


def figures(rows, fps=None, frames=None):
    """One set of rows' figures, by fps (the window) or by frames (every row); None without a row to count."""
    if not rows:
        return None
    if frames is not None:
        kept, dropped, limit = drop(end - start for start, end, _ in rows)
        return Figures(len(rows), len(rows), dropped, limit, sum(kept) / 1e3 / frames, None)
    inside, span = window(rows)
    if not inside or span <= 0:
        return Figures(len(rows), 0, 0, 0, None, None)
    kept, dropped, limit = drop(end - start for start, end, _ in inside)
    per_second = sum(kept) / span
    return Figures(len(rows), len(inside), dropped, limit, per_second * 1e6 / fps if fps else None, per_second * 100)


def analysis(rows, threads, fps=None, frames=None):
    """[(label, figures)]: the counted threads, then each thread alone, by name."""
    label = "threads " + ",".join(threads) if threads else "all threads"
    out = [(label, figures(rows, fps, frames))]
    names = sorted({thread for _, _, thread in rows})
    for name in names:
        out.append((name, figures([row for row in rows if row[2] == name], fps, frames)))
    return out


def number(value, digits):
    return "-" if value is None else f"{value:.{digits}f}"


def describe(label, f, indent):
    if f is None:
        return f"{indent}{label}  no rows"
    text = f"{indent}{label}  rows {f.rows}"
    if f.share is not None or f.window != f.rows:
        text += f"  window {f.window}"
    if f.window == 0:
        return text
    text += f"  GPU/frame {number(f.us_frame, 1)} us"
    if f.share is not None:
        text += f"  GPU share {f.share:.2f}%"
    return text + f"  dropped {f.dropped} > {f.limit / 1e3:.1f} us"


def print_analysis(results, out=sys.stdout):
    for i, (label, f) in enumerate(results):
        if i == 1 and len(results) == 2 and results[0][1] == f:
            break  # one thread counted: its own line says the same
        print(describe(label, f, "  " if i == 0 else "    "), file=out)


# Running a program under the layer.

Run = collections.namedtuple("Run", "results fps frames cpu smi")


class Sampler:
    """nvidia-smi every 250 ms, when it is found: its clock, performance state and utilization."""

    def __init__(self, path):
        self.path = path
        self.process = None
        smi = shutil.which("nvidia-smi")
        if smi:
            self.file = open(path, "w")
            self.process = subprocess.Popen(
                [smi, "--query-gpu=clocks.sm,pstate,utilization.gpu", "--format=csv,noheader,nounits", "-lms", "250"],
                stdout=self.file, stderr=subprocess.DEVNULL)

    def stop(self):
        if self.process is None:
            return None
        self.process.terminate()
        self.process.wait()
        self.file.close()
        samples = []
        with open(self.path) as f:
            for line in f:
                fields = [x.strip() for x in line.split(",")]
                if len(fields) == 3 and fields[0].isdigit() and fields[2].isdigit():
                    samples.append(fields)
        samples = samples[len(samples) * 2 // 5:len(samples) * 19 // 20] or samples
        if not samples:
            return None
        states = collections.Counter(s[1] for s in samples)
        return (statistics.median(int(s[0]) for s in samples), states.most_common(1)[0][0],
                statistics.median(int(s[2]) for s in samples))


def layer_environment(layer_dir, rows_path):
    env = dict(os.environ)

    def prepend(name, value, separator):
        env[name] = value + separator + env[name] if env.get(name) else value

    prepend("VK_ADD_LAYER_PATH", layer_dir, os.pathsep)
    prepend("VK_INSTANCE_LAYERS", LAYER, ":")
    env["GPU_TIMESTAMPS_OUT"] = rows_path
    env["SDL_VIDEO_DRIVER"] = "offscreen"  # never a window on the desktop
    env["SDL_AUDIO_DRIVER"] = "dummy"
    return env


def substitute(command, values):
    out = []
    for arg in command:
        for key, value in values.items():
            arg = arg.replace(key, value)
        for key in SUBSTITUTED:
            if key in arg:
                raise Failure(f"the command line names {key}, which this command does not give")
        out.append(arg)
    return out


def run_once(options, work, values, by_frames=False):
    """One run of the program under the layer, in a fresh directory of work."""
    run_dir = tempfile.mkdtemp(prefix="run.", dir=work)
    user = os.path.join(run_dir, "user")
    os.mkdir(user)
    values = dict(values, **{"{user}": user})
    command = substitute(options.command, values)
    rows_path = os.path.join(run_dir, "rows")
    sampler = Sampler(os.path.join(run_dir, "smi"))
    with open(os.path.join(run_dir, "out"), "w") as out, open(os.path.join(run_dir, "err"), "w") as err:
        begun = time.monotonic()
        try:
            process = subprocess.Popen(command, stdout=out, stderr=err, env=layer_environment(options.layer, rows_path))
        except OSError as e:
            sampler.stop()
            raise Failure(f"cannot run {command[0]}: {e}")
        _, status, usage = os.wait4(process.pid, 0)
        wall = time.monotonic() - begun
    smi = sampler.stop()
    code = os.waitstatus_to_exitcode(status)
    with open(os.path.join(run_dir, "err")) as f:
        err_lines = f.read().splitlines()
    if code != 0:
        raise Failure(f"{' '.join(command)} exited {code}; its stderr ends:\n" + "\n".join(err_lines[-10:]))
    if not os.path.exists(rows_path):
        raise Failure(f"the layer wrote no rows: is {LAYER} built in {options.layer}?")
    with open(rows_path) as f:
        rows = read_rows(f, options.threads)
    fps = frames = None
    if by_frames:
        with open(os.path.join(run_dir, "out")) as f:
            frames = frames_of(f.read())
        if not frames:
            raise Failure(f"{' '.join(command)} printed no frames line")
    else:
        fps = fps_of(err_lines, options.from_tick)
        if fps is None:
            raise Failure(f"{' '.join(command)} printed no fps line from tick {options.from_tick}")
    cpu = (usage.ru_utime + usage.ru_stime) / wall * 100 if wall > 0 else 0.0
    return Run(analysis(rows, options.threads, fps, frames), fps, frames, cpu, smi)


def host_line(run):
    text = f"CPU {run.cpu:.0f}% of a core"
    if run.smi:
        clock, state, utilization = run.smi
        text += f"  sm {clock:.0f} MHz {state}  nvidia-smi {utilization:.0f}% (the whole GPU)"
    return text


def pacing(cap):
    return "immediate" if cap == 0 else "limiter"


def cap_label(cap):
    return "uncapped" if cap == 0 else str(cap)


def in_work(options, body):
    """body(work) with the work directory: --work's, kept, or a temporary one, removed."""
    if options.work:
        os.makedirs(options.work, exist_ok=True)
        return body(options.work)
    with tempfile.TemporaryDirectory(prefix="gpu_timestamps.") as work:
        return body(work)


def command_run(options):
    values = {}
    if options.size:
        values["{size}"] = options.size
    if options.cap is not None:
        values["{cap}"] = str(options.cap)
        values["{pacing}"] = pacing(options.cap)

    def body(work):
        run = run_once(options, work, values)
        print(f"fps {run.fps:.0f}  {host_line(run)}")
        print_analysis(run.results)

    in_work(options, body)


def table(title, sizes, caps, cell):
    print(f"\n{title}")
    print("| Size | " + " | ".join(cap_label(c) for c in caps) + " |")
    print("|---|" + "---|" * len(caps))
    for size in sizes:
        print(f"| {size} | " + " | ".join(cell(size, cap) for cap in caps) + " |")


def command_grid(options):
    sizes = options.sizes.split(",")
    caps = [int(c) for c in options.caps.split(",")]

    def body(work):
        runs = {}
        for size in sizes:
            for cap in caps:
                values = {"{size}": size, "{cap}": str(cap), "{pacing}": pacing(cap)}
                run = run_once(options, work, values)
                runs[size, cap] = run
                print(f"{size:>10} {cap_label(cap):>8}  fps {run.fps:6.0f}  {host_line(run)}", flush=True)
                print_analysis(run.results)
        labels = []
        for run in runs.values():
            for label, _ in run.results:
                if label not in labels:
                    labels.append(label)
        for label in labels:
            def found(size, cap):
                return dict(runs[size, cap].results).get(label)

            def us(size, cap):
                f = found(size, cap)
                text = number(f.us_frame if f else None, 1)
                return f"{text} at {runs[size, cap].fps:.0f} fps" if cap == 0 and f else text

            def share(size, cap):
                f = found(size, cap)
                return number(f.share if f else None, 2) + ("%" if f and f.share is not None else "")

            table(f"{label}: GPU us a frame", sizes, caps, us)
            table(f"{label}: GPU share", sizes, caps, share)

    in_work(options, body)


def fit(points):
    """(slope, intercept) of the least-squares line through points."""
    xs = [x for x, _ in points]
    ys = [y for _, y in points]
    mx, my = statistics.fmean(xs), statistics.fmean(ys)
    sxx = sum((x - mx) ** 2 for x in xs)
    slope = sum((x - mx) * (y - my) for x, y in points) / sxx
    return slope, my - slope * mx


def command_scales(options):
    scales = [int(s) for s in options.scales.split(",")]

    def body(work):
        by_label = collections.OrderedDict()
        for repeat in range(options.runs):
            for scale in scales:  # interleaved: each scale once a round
                run = run_once(options, work, {"{scale}": str(scale)}, by_frames=True)
                mpx = SCALE_PIXELS * scale * scale / 1e6
                print(f"scale {scale}  {mpx:.3f} Mpx  frames {run.frames}  {host_line(run)}", flush=True)
                print_analysis(run.results)
                for label, f in run.results:
                    if f is not None and f.us_frame is not None:
                        by_label.setdefault(label, []).append((scale, mpx, f.us_frame))
        for label, points in by_label.items():
            print(f"\n{label}:")
            means = []
            for scale in scales:
                values = [us for s, _, us in points if s == scale]
                if values:
                    mpx = SCALE_PIXELS * scale * scale / 1e6
                    means.append((mpx, statistics.fmean(values)))
                    print(f"  scale {scale}  {mpx:.3f} Mpx  GPU/frame " + ", ".join(f"{v:.1f}" for v in values) +
                          f" us, mean {means[-1][1]:.1f}")
            if len({s for s, _, _ in points}) >= 2:
                slope, intercept = fit([(mpx, us) for _, mpx, us in points])
                steps = ", ".join(f"{(b[1] - a[1]) / (b[0] - a[0]):.1f}" for a, b in zip(means, means[1:]))
                print(f"  per million pixels {slope:.1f} us, fixed {intercept:.1f} us (scale to scale: {steps})")

    in_work(options, body)


def command_analyze(options):
    with open(options.rows) as f:
        rows = read_rows(f, options.threads)
    fps = frames = None
    if options.frames is not None:
        frames = options.frames
    elif options.fps_lines:
        with open(options.fps_lines) as f:
            fps = fps_of(f.read().splitlines(), options.from_tick)
        if fps is None:
            raise Failure(f"{options.fps_lines} holds no fps line from tick {options.from_tick}")
    else:
        raise Failure("analyze needs --fps-lines or --frames")
    if fps is not None:
        print(f"fps {number(fps, 1)}")
    else:
        print(f"frames {frames}")
    print_analysis(analysis(rows, options.threads, fps, frames))


def main(argv):
    here = os.path.dirname(os.path.abspath(__file__))
    parser = argparse.ArgumentParser(prog="gpu_timestamps", description="A program's GPU time by the GPU's clock.")
    commands = parser.add_subparsers(dest="name", required=True)

    def common(p, from_tick):
        p.add_argument("--threads", default="", help="comma-separated thread-name prefixes to count; default every")
        p.add_argument("--from-tick", type=int, default=from_tick, help="fps lines from this tick on")

    def running(p):
        p.add_argument("--layer", default=here, help="the directory holding the layer's manifest")
        p.add_argument("--work", help="keep each run's rows and output in this directory")
        p.add_argument("command", nargs=argparse.REMAINDER, help="-- then the program and its arguments")

    p = commands.add_parser("run", help="one run and its figures")
    common(p, 0)
    p.add_argument("--size", help="WxH for {size}")
    p.add_argument("--cap", type=int, help="the frame limit for {cap} and {pacing}, 0 uncapped")
    running(p)
    p = commands.add_parser("grid", help="the standard run: sizes by caps")
    common(p, 700)
    p.add_argument("--sizes", default=",".join(SIZES))
    p.add_argument("--caps", default=",".join(str(c) for c in CAPS))
    running(p)
    p = commands.add_parser("scales", help="the measured runs at render scales")
    common(p, 0)
    p.add_argument("--scales", default=",".join(str(s) for s in SCALES))
    p.add_argument("--runs", type=int, default=3)
    running(p)
    p = commands.add_parser("analyze", help="the figures of rows already written")
    common(p, 0)
    p.add_argument("rows")
    p.add_argument("--fps-lines", help="the program's stderr, holding its fps lines")
    p.add_argument("--frames", type=int, help="the frames measured, for a measured run's figures")

    options = parser.parse_args(argv)
    options.threads = [t for t in options.threads.split(",") if t]
    if options.name != "analyze":
        if options.command[:1] == ["--"]:
            options.command = options.command[1:]
        if not options.command:
            parser.error(f"{options.name}: give -- and the program to run")
    try:
        {"run": command_run, "grid": command_grid, "scales": command_scales, "analyze": command_analyze}[
            options.name](options)
    except (Failure, OSError) as e:
        print(f"gpu_timestamps: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
