"""Compare the C99 physics on Windows and emulated ARM7TDMI."""
from pathlib import Path
import math
import os
import struct
import subprocess
import tempfile
import statistics
import ctypes as c
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from header import LOGO
import surfaces

TEMP = Path(tempfile.gettempdir())
TOOLS = Path(os.getenv("ARM_TOOLS", TEMP / "ignition-arm-compiler"))
SRC = Path(os.getenv("IGNITION_C99", TEMP / "ignition-c99-7665e4")) / "src"
WORK = Path(os.getenv("IGNITION_WORK", TOOLS / "bench"))
SAMPLE = struct.Struct("<6dII")


def executable_reader():
    raw = (HERE.parents[1] / "Ign_win.exe").read_bytes()
    pe = struct.unpack_from("<I", raw, 60)[0]
    count = struct.unpack_from("<H", raw, pe+6)[0]
    base = struct.unpack_from("<I", raw, pe+52)[0]
    sections = pe + 24 + struct.unpack_from("<H", raw, pe+20)[0]

    def read(address, fmt):
        for i in range(count):
            va, size, offset = struct.unpack_from("<III", raw, sections+40*i+12)
            delta = address - base - va
            if 0 <= delta <= size - struct.calcsize(fmt):
                return struct.unpack_from(fmt, raw, offset + delta)[0]
        raise ValueError(hex(address))

    return read


def parameters():
    read = executable_reader()
    values = dict(MASS=read(0x4923b8,"<i"), TRACTION=read(0x492358,"<d"),
                  SURFACE=read(0x4972d0,"<d"), GRIP_SCALE=read(0x492a08,"<d"))
    if tuple(values.values()) != (500,1.3,4.5,1.0):
        raise ValueError("Unexpected Ignition version")
    values["ICE"] = read(0x4972d0 + 9*8, "<d")
    grip = [read(0x4972d0 + 8*i,"<d") for i in range(30)]
    (WORK / "grip.h").write_text("static const fixed grip_table[30] = {" +
                                 ", ".join(str(round(x*2**20)) for x in grip) + "};\n")
    table = [round(math.sin(i*math.pi/512)*2**20) for i in range(257)]
    (WORK / "sine.h").write_text("const fixed sine[257] = {" +
                                 ", ".join(map(str,table)) + "};\n")
    (WORK / "parameters.h").write_text("".join(f"#define {k} {v}\n" for k,v in values.items()))


    return grip, values["TRACTION"]


def run(*args):
    subprocess.run(args, cwd=WORK, check=True)


def build_arm(common, first=0):
    arm = TOOLS / "bin" / "arm-none-eabi-gcc.exe"
    run(arm, "-mcpu=arm7tdmi", "-marm", f"-DFIRST_SCENE={first}", "-nostartfiles", "-Wl,--gc-sections",
        "-T", HERE / "rom.ld", HERE / "start.s", *common, "-lm", "-lc", "-lgcc",
        "-o", "physics.elf", f"-Wl,-Map={Path(tempfile.gettempdir())/'ignition-ultimo.map'}")
    # Keep the last ELF and map next to each other for profiling.
    (Path(tempfile.gettempdir())/"ignition-ultimo.elf").write_bytes((WORK/"physics.elf").read_bytes())
    run(arm.with_name("arm-none-eabi-objcopy.exe"), "-O", "binary", "physics.elf", "physics.gba")
    rom = bytearray((WORK / "physics.gba").read_bytes())
    rom[4:160] = LOGO
    rom[160:179] = b"PHYSICS TESTAPHE00\x96"
    rom[189] = (-sum(rom[160:189])-25)&255
    (WORK / "physics.gba").write_bytes(rom.ljust(524288, b"\xff"))


def build(fixed, first):
    common = ["-O2", "-ffunction-sections", "-fdata-sections", "-I", SRC, "-I", WORK,
              HERE / "bench.c"]
    if fixed:
        common.extend(["-DFIXED_POINT", HERE / "fixed.c"])
    else:
        common.append(SRC / "phys.c")
    build_arm(common, first)
    if fixed or first:
        return
    run(TOOLS / "ziglang" / "zig.exe", "cc", *common, "-o", "reference.exe")
    run(WORK / "reference.exe")



def emulate(size_bytes, video=None, inputs=None, extra_frames=10, *, save=None,
            opening=False, audio=None, max_frames=None):
    core = c.CDLL(str(TOOLS / "core" / "mgba_libretro.dll"))
    ptr, uint, size = c.c_void_p, c.c_uint, c.c_size_t
    class Game(c.Structure):
        _fields_ = [("path", c.c_char_p), ("data",ptr), ("size",size), ("meta",c.c_char_p)]

    callbacks = []
    def bind(name, result, args, handler):
        callback = c.CFUNCTYPE(result,*args)(handler)
        callbacks.append(callback)
        getattr(core, "retro_set_" + name)(callback)
    # Keep race replays aligned at the menu even when the cartridge has
    # a long boot movie. Only the ordinary Start button is used to skip.
    skip = False
    def show(*args):
        if video and not skip:
            video(*args)
    def pad(port,device,index,key):
        if skip:
            return int(key==3)
        return inputs(port,device,index,key) if inputs else 0
    bind("environment", c.c_bool, [uint,ptr], lambda cmd,data: cmd == 10)
    bind("video_refresh", None, [ptr,uint,uint,size], show)
    bind("input_poll", None, [], lambda: None)
    bind("input_state", c.c_int16, [uint]*4, pad)
    bind("audio_sample", None, [c.c_int16]*2, lambda *args: None)
    bind("audio_sample_batch", size, [ptr,size], audio or (lambda data,n: n))
    core.retro_get_memory_data.restype = ptr
    core.retro_load_game.restype = c.c_bool
    core.retro_init()
    image = (WORK / "physics.gba").read_bytes()
    skip = not opening and image[188] in (3,4) and image[160:167] in (b"IGNITIO",b"AUSTRIA")
    buf = c.create_string_buffer(image)
    game = Game(b"physics.gba",c.addressof(buf),len(image),None)
    if not core.retro_load_game(c.byref(game)):
        raise RuntimeError("mGBA rejected ROM")
    try:
        # Optional in-memory cartridge save for a single isolated libretro run.
        if save is not None:
            sram = core.retro_get_memory_data(0)
            if not sram or len(save)!=32768 or core.retro_get_memory_size(0)<len(save):
                raise RuntimeError(f"No cartridge SRAM: {core.retro_get_memory_size(0)}")
            c.memmove(sram,bytes(save),len(save))
        ram = core.retro_get_memory_data(2)
        if not ram or core.retro_get_memory_size(2) < 0x7ffe:
            raise RuntimeError(f"No EWRAM {ram} {core.retro_get_memory_size(2)}")
        for frame in range(max_frames if max_frames is not None else (3500 if opening else 300)):
            core.retro_run()
            if c.string_at(ram+0x7ffc,2) == b"\x0d\x60":
                skip = False
                if video:
                    for _ in range(extra_frames):
                        core.retro_run()
                if save is not None:
                    save[:] = c.string_at(core.retro_get_memory_data(0),len(save))
                return c.string_at(ram,size_bytes)
        raise TimeoutError("ARM fixture did not finish")
    finally:
        core.retro_unload_game()
        core.retro_deinit()


def measure(fixed):
    fmt = struct.Struct("<6iII") if fixed else SAMPLE
    rows = []
    batch = 6 if fixed else 3
    for first in range(0,6,batch):
        build(fixed, first)
        rows.extend(fmt.iter_unpack(emulate(batch * 144 * fmt.size)))
    if fixed:
        rows = [tuple(value / (65536 if i < 2 else 1048576)
                      for i,value in enumerate(row[:6])) + row[6:] for row in rows]
    return rows


def compare():
    baseline = measure(False)
    pc = list(SAMPLE.iter_unpack((WORK / "pc.bin").read_bytes()))
    assert len(pc) == len(baseline) == 864
    assert all(abs(a[i]-b[i]) < 1e-8 for a,b in zip(pc,baseline) for i in range(6))
    fast = measure(True)
    for phase, label in enumerate(["straight","turn","airborne","brake"]):
        means = []
        for rows in (baseline, fast):
            clocks = [row[6] for row in rows if row[7] == phase]
            assert len(clocks) == 216 and 0 < min(clocks) <= max(clocks) < 233017
            means.append(round(statistics.mean(clocks)))
        print(label, *means, "peak fixed", max(clocks))
    for index,name in enumerate(["road","reverse","low grip","slope","stationary","boost"]):
        group = slice(index*144, (index+1)*144)
        pairs = list(zip(pc[group], fast[group]))
        position = max(math.hypot(a[0]-b[0], a[1]-b[1]) for a,b in pairs)
        velocity = max(math.hypot(a[2]-b[2], a[3]-b[3]) for a,b in pairs)
        angle = max(abs(a[4]-b[4]) for a,b in pairs)
        print(name, "max m, m/s, rad:", position, velocity, angle)
        assert position < 0.05 and velocity < 0.05 and angle < 0.005


def check_ground(grip, traction):
    tracks = sorted(surfaces.LEVELS.glob("*/*.srf"))
    if len(tracks) != 7:
        raise ValueError("Expected seven tracks")
    assembly = WORK / "tracks.s"
    assembly.write_text(
        '.section .tracks,"a"\n.balign 4\n.global track,probes\n'
        'track: .incbin "ground.bin"\nprobes: .incbin "probes.bin"\n')
    for track in tracks:
        cells, records = surfaces.resolve(track)
        queries = surfaces.probes(cells,records)
        (WORK / "ground.bin").write_bytes(surfaces.pack(cells,records))
        (WORK / "probes.bin").write_bytes(b"".join(
            struct.pack("<iii",x,y,z) for x,y,z,_ in queries))
        build_arm(["-O2","-I",WORK,HERE/"fixed.c",HERE/"ground.c",HERE/"contact_bench.c",assembly])
        rows = list(struct.iter_unpack("<iI",emulate(512*8)))
        results = rows[:256]
        costs = []
        for (x,y,z,_),(speed,cost) in zip(queries,rows[256:]):
            kinds = [surfaces.reference_at(cells,records,x+dx,y,z+dz)
                     for dx in (-16,16) for dz in (-26,26)]
            if all(0 <= k < 30 for k in kinds):
                expected = min(100,traction*9.81*statistics.mean(grip[k] for k in kinds))/72
                assert abs(speed/2**20-expected) < 0.00001
                costs.append(cost)
            else:
                assert speed == -1
        assert costs
        print("4 wheels + step:",len(costs),"mean cycles",round(statistics.mean(costs)))
        for (x,y,z,expected),(actual,cycles) in zip(queries,results):
            if actual != expected:
                raise ValueError((track.name,x,y,z,expected,actual))
        times = [cycles for _,cycles in results]
        print(track.stem, len(results), "queries, mean/peak cycles:",
              round(statistics.mean(times)),max(times))


if __name__ == "__main__":
    WORK.mkdir(exist_ok=True)
    grip, traction = parameters()
    compare()
    check_ground(grip, traction)


