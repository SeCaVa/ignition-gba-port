"""Replay both Carib bridges or the Japan skyline in mGBA after a full build.

Run with --output before.csv, rebuild, then run with --baseline before.csv.
For a snapshot, pair --source with the matching prepared --assets directory.
All compilation takes place in a temporary directory.
Use --gif-dir DIR to record the displayed images with Pillow at emulated speed.

The default car starts from rest on pieces 29 and 99, without a grid title.
With --japan, start at piece 107 and hold R to inspect distant rooftops.
An untimed ARM pass records throttle and steering at 72 Hz. Replay injects
those buttons at simulation ticks, bypassing input polling latency. The
normal game handles physics, camera, adaptive resolution, HUD and VBlank.
These are short scripted drives, not a lap average or hardware timings.

FPS counts changed 240x160 images including the HUD from the initial pose
to the first displayed pose beyond each bridge. CPU cycles exclude the
start and exit frames, VBlank wait, OBJ transfer and diagnostic telemetry.
"""
import argparse
from contextlib import contextmanager
import csv
import ctypes
import math
from pathlib import Path
import re
import shutil
import statistics
import struct
import tempfile
from typing import NamedTuple
import zlib

from benchmark import REFRESH_HZ
from build_scene import HERE, LEVELS, check

BRIDGES = ((29, 35), (99, 110))
CARIB = LEVELS.index("Carib")
JAPAN = LEVELS.index("Japan")
ROUTES = {CARIB: BRIDGES, JAPAN: ((107,111),)}
TICKS = 5 * 72
POSE = struct.Struct("<4i")

START = r"""
static void starting_grid(void) {
    circuit = REPLAY_STAGE;
    reset();
    title_ticks = 0;
    race.running = 1;
    race.segment = ENTRY;
    recover();
}
"""

STEERING = r"""
static unsigned buttons(void) {
    if (ENTRY == 29 || race.segment >= FINISH) return 1;
    // Steer towards the next piece, allowing for the wheel's return time.
    const struct waypoint *next = &level->course->points[race.segment+1];
    int dx = next->x - player.x/UNIT;
    int dz = next->z - player.z/UNIT;
    int a = direction();
    int cross = ((sin_turn(a+256)>>7)*dz - (sin_turn(a)>>7)*dx)>>13;
    int lead = ((drive.steer>>10)*kmh(player.speed))>>7;
    int delta = cross - lead;
    return 1 | (delta>12 ? 16 : delta< -12 ? 32 : 0);
}
"""

REFERENCE = r"""
int main(void) {
    starting_grid();
    volatile int *out = (volatile int *)0x02000000;
    for (unsigned i=0; i<REPLAY_TICKS; ++i) {
        unsigned keys = buttons();
        *out++ = race.segment;
        *out++ = player.x/UNIT;
        *out++ = player.z/UNIT;
        *out++ = keys;
        move(keys);
    }
    REG16(0x02007ffc) = 0x600d;
    for (;;) {}
}
"""

# Insert only before main in the temporary translation unit. The game loop
# itself stays intact. Latch its stats after the page flip so the next draw
# cannot overwrite them while the core is still displaying the old page.
REPLAY = r"""
__attribute__((section(".tracks")))
static const uint8_t keys_by_tick[] = { BUTTONS };
static unsigned serial;
static void capture_display(volatile int *stats) {
    stats[18] = stats[0];
    stats[19] = stats[1];
    stats[20] = stats[2];
    stats[21] = stats[12];
    stats[22] = stats[15];
    stats[23] = stats[16];
    stats[24] = stats[5];
    stats[25] = stats[4];
    stats[26] = stats[3];
    stats[17] = ++serial;
}
#define reset() starting_grid()
#define move(keys) move(keys_by_tick[race.ticks < sizeof(keys_by_tick) ? race.ticks : 0])
#define display(page) do { display(page); capture_display(stats); } while(0)
"""


class Frame(NamedTuple):
    entry: int
    trajectory_crc: int
    refresh: int
    serial: int
    tick: int
    piece: int
    x: int
    z: int
    height: int
    kmh_x100: int
    cycles: int
    width: int
    faces: int
    video_crc: int


def build(source, entry, end, text, stage=CARIB):
    work = check.WORK
    (work / "bridge.c").write_text(text)
    check.build_arm(["-O3", f"-DREPLAY_STAGE={stage}", f"-DENTRY={entry}", f"-DFINISH={end+1}",
                     f"-DREPLAY_TICKS={TICKS}", "-ffunction-sections", "-fdata-sections",
                     "-I", source, "-I", work, "-I", check.HERE, work / "bridge.c",
                     source / "raster.s", check.HERE / "fixed.c", check.HERE / "ground.c",
                     work / "level.s"])
    path = work / "physics.gba"
    image = path.read_bytes()
    path.write_bytes(image.ljust(1 << (len(image)-1).bit_length(), b"\xff"))


def drive(source, entry, end, gif_dir, stage, *, straight=False):
    prefix, main, body = (source / "view.c").read_text().partition("int main(void) {")
    if not main or not all(call in body for call in ("reset();", "move(keys);", "display(page);")):
        raise RuntimeError("The bridge hooks no longer match view.c")
    controls = "static unsigned buttons(void) { return 1; }\n" if straight else STEERING
    build(source, entry, end, prefix + START + controls + REFERENCE, stage)
    tape = check.emulate(POSE.size*TICKS)
    poses = list(POSE.iter_unpack(tape))
    exit_tick = next((i for i, p in enumerate(poses) if p[0] == end+1), None)
    if exit_tick is None:
        raise RuntimeError(f"Reference drive failed to cross {entry}-{end}")
    trajectory = zlib.crc32(tape[:exit_tick*POSE.size])
    keys = ",".join(str(p[3]) for p in poses)
    replay = REPLAY.replace("BUTTONS", keys)
    if stage == JAPAN:
        replay += "\n#define follow(keys,ticks) follow(256,ticks)\n"
    build(source, entry, end, prefix + START + replay + main + body, stage)
    frames = capture(entry, end, trajectory, gif_dir, stage)
    for f in frames:
        if f.tick >= TICKS or (f.piece, f.x, f.z) != poses[f.tick][:3]:
            raise RuntimeError(f"Replay diverged on bridge {entry} at tick {f.tick}")
    return frames


def capture(entry, end, trajectory, gif_dir, stage):
    core = ctypes.CDLL(str(check.TOOLS / "core" / "mgba_libretro.dll"))
    core.retro_get_memory_data.restype = ctypes.c_void_p
    frames, images, recording = [], [], []
    last_pixels = None

    def video(ptr, w, h, pitch):
        nonlocal last_pixels
        if frames and frames[-1].piece == end+1:
            return
        ram = core.retro_get_memory_data(2)
        serial, cost, x, z, piece, tick, width, faces, speed, height = struct.unpack(
            "<10i", ctypes.string_at(ram + 17*4, 40))
        digest = images[-1] if images else 0
        if ptr:
            raw = ctypes.string_at(ptr, h*pitch)
            last_pixels = b"".join(raw[y:y+2*w] for y in range(0, len(raw), pitch))
            digest = zlib.crc32(last_pixels)
        images.append(digest)
        if serial and (not frames or serial != frames[-1].serial):
            frames.append(Frame(entry, trajectory, len(images)-1, serial, tick, piece,
                                x, z, height, round(speed*360/(1<<20)), cost, width, faces, digest))
            if gif_dir:
                recording.append(last_pixels)

    check.emulate(108, video, extra_frames=320)
    if list(dict.fromkeys(f.piece for f in frames)) != list(range(entry, end+2)):
        raise RuntimeError(f"Incomplete bridge {entry}-{end}")
    if any(f.serial != i for i, f in enumerate(frames, 1)):
        raise RuntimeError("Missing display telemetry")
    flips = {f.refresh for f in frames}
    if any(i not in flips and images[i] != images[i-1]
           for i in range(frames[0].refresh+1, len(images))):
        raise RuntimeError("Video changed without a corresponding page flip")
    if gif_dir:
        from PIL import Image
        # Round absolute times to the GIF centisecond grid to avoid drift.
        ticks = [round((f.refresh-frames[0].refresh)*100/REFRESH_HZ) for f in frames]
        delays = [10*(b-a) for a,b in zip(ticks, ticks[1:])]
        delays.append(delays[-1])
        pictures = [Image.frombytes("RGB", (240,160), data, "raw", "BGR;16", 480)
                    for data in recording]
        gif_dir.mkdir(parents=True, exist_ok=True)
        pictures[0].save(gif_dir/f"{LEVELS[stage]}-{entry}-{end}.gif", save_all=True,
                         append_images=pictures[1:], duration=delays, loop=0, disposal=2)
    return frames


@contextmanager
def replay_assets(assets, stage=CARIB):
    """Keep instrumented builds separate from the playable ROM."""
    original = check.WORK
    with tempfile.TemporaryDirectory(prefix="ignition-bridges-") as tmp:
        try:
            check.WORK = work = Path(tmp)
            shutil.copyfile(assets / "level.s", work / "level.s")
            files = re.findall(r'\.incbin\s+"(\w+\.bin)"', (work / "level.s").read_text())
            if f"stage{stage}_course.bin" not in files:
                raise ValueError(f"{LEVELS[stage]} missing. Run a full build_scene.py build first.")
            for name in files + [p.name for p in assets.glob("*.h")]:
                shutil.copyfile(assets / name, work / name)
            yield
        finally:
            check.WORK = original


def run(source, assets, gif_dir=None, stage=CARIB):
    with replay_assets(assets, stage):
        return [frame for route in ROUTES[stage] for frame in drive(source, *route, gif_dir, stage)]


def report(frames, previous, stage=CARIB):
    print("Tramo   Versión    FPS   p95 ms  máx ms   CPU media   CPU p95   120/144/160")
    for entry, end in ROUTES[stage]:
        current = [f for f in frames if f.entry == entry]
        before = [f for f in previous if f.entry == entry]
        if previous and (not before or before[0].trajectory_crc != current[0].trajectory_crc):
            raise ValueError(f"Different reference trajectory for {entry}-{end}")
        for label, rows in (("Antes", before), ("Actual", current)):
            if not rows:
                continue
            changes = [b.refresh for a, b in zip(rows, rows[1:]) if a.video_crc != b.video_crc]
            start, stop = rows[0].refresh, rows[-1].refresh
            fps = len(changes)*REFRESH_HZ/(stop-start)
            edges = [start, *changes, stop]
            holds = sorted((b-a)*1000/REFRESH_HZ for a, b in zip(edges, edges[1:]) if b>a)
            costs = sorted(f.cycles for f in rows[1:-1])
            modes = "/".join(str(sum(f.width == w for f in rows[1:-1])) for w in (120,144,160))
            print(f"{entry:2}-{end:<3}  {label:6}  {fps:5.2f} {holds[math.ceil(.95*len(holds))-1]:7.2f}"
                  f" {max(holds):7.2f} {statistics.mean(costs):11.0f}"
                  f" {costs[math.ceil(.95*len(costs))-1]:9}   {modes}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=HERE)
    parser.add_argument("--assets", type=Path, default=check.WORK)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--japan", action="store_true", help="Drive the city section with R held.")
    parser.add_argument("--gif-dir", type=Path, help="Record the runs as GIF files (requires Pillow).")
    args = parser.parse_args()
    if args.output and args.output.suffix.lower() != ".csv":
        parser.error("--output requires a CSV path")
    previous = []
    if args.baseline:
        with args.baseline.open(newline="") as file:
            data = csv.reader(file)
            if tuple(next(data, ())) != Frame._fields:
                parser.error("Unrecognized bridge baseline")
            previous = [Frame(*map(int, row)) for row in data]
    stage = JAPAN if args.japan else CARIB
    frames = run(args.source.resolve(), args.assets, args.gif_dir, stage)
    report(frames, previous, stage)
    if args.output:
        with args.output.open("w", newline="") as file:
            writer = csv.writer(file)
            writer.writerow(Frame._fields)
            writer.writerows(frames)


if __name__ == "__main__":
    main()
