# Post-build proof for builds with LAMP_ROLLBACK (docs/rollback.md): what would
# otherwise be found out by a lamp that no longer starts.
#
#  - the guard (src/rollback/Entry.cpp) runs with the flash cache off: nothing
#    of it may lie in flash, and it may call only the chip's ROM and the few
#    core functions the core's own version of it calls;
#  - the areas of src/rollback/Journal.h are checked against the linker script:
#    firmware, copy, staged image, file system, record, SDK settings;
#  - the words that tell one build from another are where the guard reads them;
#  - the bootloader in the image is the known one. The bootloader rewrites
#    itself when an image brings another: a core update must not do that unseen.
import hashlib
import os
import re
import struct
import subprocess

try:
    Import("env")
except NameError:
    env = None

FLASH_BASE = 0x40200000
# The first sector of our images: eboot of core 3.1.2, DIO, 4 MB, 40 MHz.
BOOTLOADER = "0ce1b495ac9a113bfdedadd7abce10fc1de2e551e517cc972dd0c451e0760e75"

ROM = {"SPIRead", "SPIWrite", "SPIEraseSector", "ets_printf", "ets_wdt_disable", "ets_wdt_restore", "ets_wdt_enable",
       "Wait_SPI_Idle",
       "memcpy", "memset", "ets_memcpy", "ets_memset"}
ROM_DATA = {"flashchip": 0x3FFFC714}  # the ROM's own variables, set up by it at every reset
CORE = {"g_pcont", "mmu_wrap_irom_fn", "umm_init", "call_user_start"}
IRAM = range(0x40100000, 0x4010C000)
ROM_CODE = range(0x40000000, 0x40010000)


def tool(cc, name, *args):
    return subprocess.check_output([cc.replace("-gcc", "-" + name), *args]).decode()


def constants(path):
    text = open(path, encoding="utf-8").read()
    found = re.findall(r"constexpr uint32_t (k\w+) = (0x[0-9A-Fa-f]+|\d+);", text)
    return {name: int(value, 0) for name, value in found}


def check_guard(cc, obj, symbols):
    for line in tool(cc, "objdump", "-h", obj).splitlines():
        m = re.match(r"\s*\d+ (\S+)\s+([0-9a-f]{8}) ", line)
        if m and int(m[2], 16) and re.match(r"\.(text|irom|literal|init|gnu\.linkonce\.t)", m[1]):
            yield f"{os.path.basename(obj)} has code outside RAM: {m[1]}, {int(m[2], 16)} B"
    needs = {line.split()[-1] for line in tool(cc, "nm", "-u", obj).splitlines() if line.strip()}
    for name in sorted(needs - ROM - ROM_DATA.keys() - CORE):
        yield f"the guard needs {name}, which may be in flash"
    for name in sorted(needs & ROM):
        if symbols.get(name, 0) not in ROM_CODE:
            yield f"{name} is not the chip's ROM function but {symbols.get(name, 0):#x}"
    for name in sorted(needs & ROM_DATA.keys()):
        if symbols.get(name, 0) != ROM_DATA[name]:
            yield f"{name} is not the chip's ROM variable but {symbols.get(name, 0):#x}"
    for name in ("app_entry_redefinable", "mmu_wrap_irom_fn", "call_user_start"):
        if symbols.get(name, 0) not in IRAM:
            yield f"{name} is not in RAM: {symbols.get(name, 0):#x}"
    if "disable_extra4k_at_link_time" in symbols:
        yield "disable_extra4k_at_link_time is linked: the core's app_entry_redefinable comes with it"


def check_layout(c, ld_text, symbols):
    ld = {n: int(v, 16) - FLASH_BASE for n, v in re.findall(r"PROVIDE \( (_\w+) = (0x4\w+) \)", ld_text)}
    fs, fs_end, eeprom = ld["_FS_start"], ld["_FS_end"], ld["_EEPROM_start"]
    if symbols.get("_FS_start") != fs + FLASH_BASE:
        yield "the ELF was linked with another flash layout than the script read here"
    # Update stages an image right below the file system, whole sectors down
    # (Updater.cpp); no image is larger than what is saved.
    stage = fs - c["kImageSize"]
    areas = sorted([
        (c["kImage"], c["kImageSize"], "firmware and modules"),
        (c["kImage"] + c["kImageSize"], c["kSector"], "export table"),
        (c["kCopy"], c["kImageSize"], "saved copy"),
        (stage, c["kImageSize"], "staged image, the largest"),
        (fs, fs_end - fs, "file system"),
        (c["kJournal"], c["kSector"], "rollback record"),
        (eeprom, c["kSector"], "EEPROM"),
        (eeprom + c["kSector"], 4 * c["kSector"], "SDK: calibration, settings (and the journal of eboot PR 9354)"),
    ])
    for (at, size, name), (at2, _, name2) in zip(areas, areas[1:]):
        if at + size > at2:
            yield f"{name} ({at:#x}+{size:#x}) runs into {name2} ({at2:#x})"
    if areas[-1][0] + areas[-1][1] != 0x400000:
        yield "the layout does not end with 4 MB of flash"
    if not c["kCopy"] + c["kImageSize"] <= c["kStageFloor"] <= stage:
        yield "kStageFloor does not separate the copy from a staged image"
    for at, _, name in areas:
        if at % c["kSector"]:
            yield f"{name} does not start with a sector"
    print("rollback: flash " + ", ".join(f"{at:#08x} {name}" for at, _, name in areas))


def check_image(c, image, symbols):
    if len(image) > c["kImageSize"]:
        yield f"the image is {len(image)} B, more than is saved"
    if symbols.get("__crc_len") != FLASH_BASE + c["kIdOffset"]:
        yield "the build's id is not at kIdOffset"
    length, crc = struct.unpack_from("<2I", image, c["kIdOffset"])
    if not (0 < length <= len(image) and crc not in (0, 0xFFFFFFFF)):
        yield f"no id in the image: {length:#x} {crc:#x}"
    digest = hashlib.sha256(image[:4096]).hexdigest()
    if digest != BOOTLOADER:
        yield f"another bootloader or flash mode in the image: sector 0 is {digest}"


def check(source, target, env):
    build, root = env.subst("$BUILD_DIR"), env.subst("$PROJECT_DIR")
    cc = env.subst("$CC")
    cc = env.WhereIs(cc) or cc
    elf = os.path.join(build, env.subst("${PROGNAME}.elf"))
    symbols = {p[2]: int(p[0], 16) for p in (l.split() for l in tool(cc, "nm", elf).splitlines()) if len(p) == 3}
    framework = env.PioPlatform().get_package_dir("framework-arduinoespressif8266")
    script = os.path.join(framework, "tools", "sdk", "ld", env.BoardConfig().get("build.arduino.ldscript"))
    c = constants(os.path.join(root, "src", "rollback", "Journal.h"))
    errors = [
        *check_guard(cc, os.path.join(build, "src", "rollback", "Entry.cpp.o"), symbols),
        *check_layout(c, open(script).read(), symbols),
        *check_image(c, open(os.path.join(build, env.subst("${PROGNAME}.bin")), "rb").read(), symbols),
    ]
    for e in errors:
        print("rollback: FAIL " + e)
    if errors:
        env.Exit(1)
    print("rollback: the guard is in RAM, the flash areas do not overlap, the bootloader is the known one")


if env is not None:
    env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", check)
