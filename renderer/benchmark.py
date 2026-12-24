"""Reproduce the straight and steering runs in mGBA.

Run python gba/renderer/benchmark.py [--baseline previous.gba] [--rom new.gba].
Both runs use the same emulated refresh schedule. An update is a change from
the preceding visible frame, including instruments. The times below are
emulated display times, independent of the host's execution speed.
"""
import argparse
import ctypes
import math
from pathlib import Path
import shutil
import statistics
import struct
import tempfile

from build_scene import HERE, LEVELS, check

REFRESH_HZ = 16_777_216 / 280_896
WINDOW = 180
WARMUP = 10
DOWN, LEFT, RIGHT, A = 5, 6, 7, 8
RUNS = {
    "recta": (),
    "giros": ((26, 54, RIGHT), (64, 106, LEFT), (133, 162, RIGHT)),
}


def test_save(cleared=2, league=0, round_index=0, car=0, points=0):
    """An isolated cartridge for automated drives, never the player's save."""
    data = bytearray(b"\xff"*32768)
    record = bytes([73,71,1,0,cleared,league,round_index,car,points,2*round_index-points,0,0])
    h = 2166136261
    for v in record:
        h = ((h^v)*16777619)&0xffffffff
    data[:16] = record + struct.pack("<I",h)
    return data


def drive_rom(size, video, inputs, extra_frames, *, shortcut_frames=0):
    """Press Start on menu builds before replaying the normal grid inputs."""
    with (check.WORK/"physics.gba").open("rb") as rom:
        rom.seek(188)
        revision=rom.read(1)
        if revision not in (b"\x01",b"\x02",b"\x03",b"\x04"):
            return check.emulate(size,video,inputs,extra_frames)
    elapsed = 0

    def frame(*args):
        nonlocal elapsed
        elapsed += 1
        if elapsed>16:
            video(*args)

    def pad(port,device,index,key):
        if elapsed<16:
            return int(key==3 and 8<=elapsed<12)
        if revision==b"\x04" and elapsed<16+shortcut_frames and key==2 and inputs(port,device,index,DOWN):
            return 1
        return inputs(port,device,index,key)

    return check.emulate(size,frame,pad,extra_frames+16,
                         save=test_save() if revision>=b"\x02" else None)


def measure(stage, turns):
    # Each DOWN tap advances a track. Allow 32 refreshes for the grid to settle.
    start = stage * 30 + 32
    first = start + WARMUP
    last = first + WINDOW
    elapsed = 0
    previous = None
    changes = []

    def buttons(port, device, index, button):
        if elapsed < stage * 30:
            return int(button == DOWN and elapsed % 30 < 15)
        if elapsed < start:
            return 0
        if button == A:
            return 1
        return int(any(lo <= elapsed - start < hi and button == key
                       for lo, hi, key in turns))

    def video(ptr, width, height, pitch):
        nonlocal elapsed, previous
        elapsed += 1
        # A null libretro video pointer repeats the last image.
        if not ptr or elapsed < first or elapsed > last:
            return
        data = ctypes.string_at(ptr, height * pitch)
        if pitch != 2 * width:
            # Ignore row padding in the core's 16-bit pixel buffer.
            data = b"".join(data[y:y + 2 * width] for y in range(0, len(data), pitch))
        if previous is not None and data != previous:
            changes.append(elapsed)
        previous = data

    telemetry = drive_rom(64, video, buttons, extra_frames=last + 1,shortcut_frames=stage*30)
    stats = struct.unpack("<16i", telemetry)
    if elapsed < last or stats[11] != stage or not stats[15] or not changes:
        raise RuntimeError(f"Invalid drive on {LEVELS[stage]}: {elapsed} refreshes, {stats}")
    # Limit the first and last holds to their visible portion of the window.
    edges = [first, *changes, last]
    holds = [1000 * (b - a) / REFRESH_HZ for a, b in zip(edges, edges[1:]) if b > a]
    return len(changes) * REFRESH_HZ / WINDOW, holds


def benchmark(rom, stages):
    results = {}
    original = check.WORK
    with tempfile.TemporaryDirectory(prefix="ignition-fps-") as work:
        try:
            check.WORK = Path(work)
            shutil.copyfile(rom, check.WORK / "physics.gba")
            for run, turns in RUNS.items():
                for stage in stages:
                    results[run, stage] = measure(stage, turns)
        finally:
            check.WORK = original
    return results


def summary(results):
    fps = statistics.mean(rate for rate, _ in results)
    intervals = sorted(ms for _, holds in results for ms in holds)
    p95 = intervals[math.ceil(0.95 * len(intervals)) - 1]
    return f"{fps:5.1f} {1000 / fps:6.1f} {p95:6.1f} {max(intervals):6.1f}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom", type=Path, default=HERE / "Ignition.gba")
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--stage", choices=LEVELS)
    args = parser.parse_args()
    stages = [LEVELS.index(args.stage)] if args.stage else list(range(len(LEVELS)))
    roms = [args.rom]
    if args.baseline:
        roms.insert(0, args.baseline)
    results = []
    for rom in roms:
        print(rom, flush=True)
        results.append(benchmark(rom, stages))

    print("Intervalos en ms, en el orden de las ROM indicadas")
    print("Prueba           " + "    ".join("  FPS  media    p95    max" for _ in roms))
    for run in RUNS:
        for stage in stages:
            values = [summary([data[run, stage]]) for data in results]
            print(f"{run:7} {LEVELS[stage]:9}" + "    ".join(values))
        values = [summary([data[run, i] for i in stages]) for data in results]
        print(f"{run:7} {'TOTAL':9}" + "    ".join(values))
    print(f"{'GLOBAL':17}" + "    ".join(summary(data.values()) for data in results))


if __name__ == "__main__":
    main()
