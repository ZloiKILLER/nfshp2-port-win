"""The gate: nothing of the console may be in this program outside import/. The build runs it as its last step.

  python no_ps2.py --source DIR [--exe FILE] [--game-code FILE]     the whole tree and the finished program
  python no_ps2.py --source DIR --folder render                     one library's folder
  python no_ps2.py --exe FILE                                       a program alone
  python no_ps2.py --self-test                                      plants one leftover of every kind and wants each found

What is looked for:
  names       words of the console's hardware, its library and today's emulation, in code, comments and strings. An identifier is cut into
              its words first (DumpGifTag: dump, gif, tag), so AVIFileInfo, STEERING, tree_polygon, ClutchState are not touched.
              import/ may use them inside; its own headers (import/*.h), which the program includes, may not.
  scales      colours where 128 is one, the 1/16 pixel grid, fog in 256 steps, sizes in the old picture's pixels.
  includes    each folder only what it may know; render/ and audio/ never import/; system headers only in their place; Vulkan only; the
              build files name nothing outside the source folder. What the compiler and the linker really took in is for build_inputs.py.
  addresses   blocks of bytes read through a pointer to something else, a pointer cut to 32 bits, a number written as a pointer, 32-bit
              names of addresses, memory by hand. Outside platform/ no pointer is cast at all.
  time        counters inside functions: they run with the picture rate.
  files       a file of a kind that is not read here is a fault, whatever it holds.
  program     64-bit with addresses given out above 4 GB; no huge static block; none of the console's paths; no run of 64 bytes of the
              console program's code.

There is no list of exceptions. A pattern that hits something innocent is made exact here, with that name added to MUST_PASS. Only this one
file is not read, for the words stand in it.

What a reading of the text cannot see, whatever words it looks for: one great block of memory with offsets into it kept as plain numbers (the
check build wants an owner for every block of 16 MB and gives out no address below 4 GB, core/bytes.h checks every read), command lists,
opcodes and packs of vertices under innocent names, the importer called while a race runs, the old game's limits written as bare numbers.
These need a reader. The self-test names them as well, so that nobody takes this gate for more than it is.
"""
import argparse
import os
import random
import re
import struct
import sys

# ---- names ---------------------------------------------------------------------------------------------------------------------------

IDENTIFIER = re.compile(r"[A-Za-z_]\w*")
WORD = re.compile(r"[A-Z]+(?=[A-Z][a-z])|[A-Z]?[a-z]+|[A-Z]+|\d+")

# Single words, whatever their case.
FORBIDDEN_WORDS = set("""
    gif vif dma dmac vram spu iop sif rpc gs gsreg ee eeram ipu clut psm psmct psmt psmz vu
    psx psxe eefloat guest scratchpad irx cdvd cdrom memcard mcman padman vag adpcm
    qwc quadword tadr madr chcr dmatag giftag viftag mscal mscnt vblank vsyncint
    elfldr eekernel kseg
""".split())

# Words one after another.
FORBIDDEN_RUNS = [tuple(s.split()) for s in """
    ps 2
    vu 0
    vu 1
    g ram
    main ram
    memory card
    strip packet
    strip entry
    to spr
    from spr
    emotion engine
    graphics synthesizer
    guest ptr
""".strip().splitlines()]

# The same in plain words, which are identifiers of one word each.
FORBIDDEN_PHRASES = re.compile(r"(?i)\bplay\s?station[\s-]*(2|two)\b|\bvector units?\b|\bsound (chip|processor)s?\b|\bgraphics interface\b"
                               r"|\b(game|console)('s)?[ _]pixels?\b|\bpixels? of the (game|console)\b")

# Whole names that words cannot tell.
FORBIDDEN_NAMES = [re.compile(p) for p in (
    r"sce[A-Z]\w*",                             # the console's library: sceGsSyncV
    r"_sce\w+",
    r"Ctx|gptr",                                # the emulated processor and its pointers
    r"F_[0-9a-f]{8}|(sub|func|retail|loc)_[0-9A-Fa-f]{6,8}",           # generated code
    r"__ptr32|__sptr|__uptr|MAP_32BIT",
    r"PSM[A-Z]*\d+\w*",
    r"(TEX0|TEX1|TEX2|MIPTBP[12]|CLAMP|SCISSOR|ALPHA|TEST|FRAME|ZBUF|XYOFFSET|FBA)_[12]",
    r"PRMODECONT|PRMODE|RGBAQ|XYZF?[23]|BITBLTBUF|TRXPOS|TRXREG|TRXDIR|TEXFLUSH|COLCLAMP|FOGCOL",
    r"D[0-9]_(CHCR|MADR|TADR|QWC)|T[0-3]_(COUNT|MODE|COMP)|I_STAT|I_MASK",
    r"\w*([Uu]n|[Dd]e)[Ss]wizzle\w*|[Ss]wizzle_?(4|8|16|24|32)\w*|[Ss]wizzled\w*",
)]

# Read from the text itself, not from names.
FORBIDDEN_TEXT = [(kind, re.compile(p, re.S)) for kind, p in (
    ("names", r"\b(LWU|LHU|LBU|LWL|LWR|LQ|SQ|LW|SW|LH|SH|LB|SB|LD|SD)\s*\(\s*\w+\s*[,+)]"),           # load / store macros of generated code
    ("names", r"cdrom0?:|\brom0:|\bmc[01]:|\bhost0:|SL[UE]S_?\d{3}"),
    ("names", r"\b0x(1000|1200|1f80|7000)(?!0000)[0-9a-fA-F]{4}[uUlL]*\b"),              # where the hardware's registers are
    ("scales", r"[/*]\s*128\.0*f?\b(?!\d)|\b1(\.0*)?f?\s*/\s*128\b|\b0?\.0078125|\b1\.9921875|\b0?\.99609\d*"),
    ("scales", r"\bfloat\s+\w+\s*[={]\s*128(\.0*)?f?\s*[;,})]|\b25[56](\.0*)?f?\s*/\s*(128|256)(\.0*)?f?\b"),
    ("scales", r"\*[^;\n]*>>\s*7\b|\b0?\.0625f?\b"),
    ("scales", r"\b(floor|ceil|round|roundEven|rint|nearbyint|lround|trunc)f?\s*\([^;]*\*\s*16(\.0*)?f?\b[^;]*\)\s*(/\s*16|\*\s*0?\.0625)"),
    ("scales", r"(?i)\b(floor|ceil|round|roundEven|rint|trunc)f?\s*\([^;]*fog[^;]*\b25[56](\.0*)?f?\b"),
    ("scales", r"\b[iu]vec[234]\s*\([^;]*\*\s*16(\.0*)?f?\s*\)"),
    # ... and by way of a variable: x = p * 16; floor(x)
    ("scales", r"\b(\w+)\s*=[^;=]*\*\s*16(\.0*)?f?\s*;(?=.*?\b(floor|ceil|round|roundEven|rint|trunc|l?round)f?\s*\(\s*\1\b)"),
    ("scales", r"\b(\w+)\s*=[^;=]*(?i:fog)[^;=]*\*\s*25[56](\.0*)?f?\s*;(?=.*?\b(floor|ceil|round|roundEven|rint|trunc|l?round)f?\s*\(\s*\1\b)"),
)]

NOT_OURS = re.compile(r"no_ps2")                # the gate's own file name


def bad_words(identifier):
    """The first forbidden thing in one identifier, or None."""
    for pattern in FORBIDDEN_NAMES:
        if pattern.fullmatch(identifier):
            return identifier
    words = [w.lower() for w in WORD.findall(identifier)]
    for word in words:
        if word in FORBIDDEN_WORDS:
            return word
    for run in FORBIDDEN_RUNS:
        n = len(run)
        for i in range(len(words) - n + 1):
            if tuple(words[i:i + n]) == run:
                return " ".join(run)
    return None


# ---- includes ------------------------------------------------------------------------------------------------------------------------

INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*([<"])([^>"]+)[>"]', re.M)
OTHER_INCLUDE = re.compile(r'^[ \t]*#[ \t]*(?:(include_next|import|embed)\b|include\b[ \t]*[^<"\s])', re.M)
MAY_KNOW = {
    "core": {"core"},
    "world": {"core", "world"},
    "import": {"core", "world", "import"},
    "render": {"core", "world", "render"},
    "audio": {"core", "world", "audio"},
    "platform": {"core", "platform"},
    "app": {"core", "world", "import", "render", "audio", "platform", "app"},
}
OURS = set(MAY_KNOW) | {"check", "game", "src", "recomp", "gen"}
WINDOWS_HEADERS = re.compile(r"(?i)^(windows\w*|win\w+|shell\w*|shl\w+|objbase|combaseapi|mmdeviceapi|mmsystem|mmreg|audioclient|audiopolicy|"
                             r"functiondiscovery\w*|dinput|xinput|hidsdi|hidpi|hidusage|setupapi|cfgmgr32|dbt|dwmapi|process|corecrt_startup|"
                             r"ks|ksmedia|propsys|propidl|initguid|avrt|timeapi|wrl/.*)\.h(pp)?$")
OTHER_GRAPHICS = re.compile(r"(?i)^(d3d\w*|dxgi\w*|d2d\w*|dwrite\w*|dcomp|gl/.*|gles\d?/.*|egl/.*)(\.h)?$")
ANDROID_HEADERS = re.compile(r"^(android/.*|jni|aaudio/.*|game-activity/.*)(\.h)?$")
X86_HEADERS = re.compile(r"^(\w*mmintrin|x86intrin|immintrin|intrin)\.h$")


def include_faults(path, text):
    folder = path.split("/")[0]
    if folder not in MAY_KNOW:
        return
    taken = [(m.group(1), m.group(2), text.count("\n", 0, m.start()) + 1) for m in INCLUDE.finditer(text)]
    has_neon = any(name in ("arm_neon.h", "arm64_neon.h") for _, name, _ in taken)
    for m in OTHER_INCLUDE.finditer(text):
        yield text.count("\n", 0, m.start()) + 1, "an #include that does not say what it takes in"
    for _, name, line in taken:
        first = name.split("/")[0]
        if ".." in name.split("/") or re.match(r"[A-Za-z]:|/", name):
            yield line, f"#include {name}: headers are named from the source folder"
        elif "/" in name and first in OURS and first not in MAY_KNOW[folder]:
            yield line, f"#include {name}: {folder}/ may not know {first}/"
        elif folder == "app" and first == "import" and name.count("/") > 1:
            yield line, f"#include {name}: the inside of import/ is its own"
        elif WINDOWS_HEADERS.match(name) and not (path.startswith("platform/") and re.search(r"/windows/|_windows\.cpp$", path) or re.match(r"render/vulkan/surface_windows\.cpp$|render/d3d11/|render/test/test_window\.cpp$", path)):
            yield line, f"#include {name}: a system header outside platform/, render/vulkan/surface_windows.cpp, render/d3d11/ and render/test/test_window.cpp"
        elif ANDROID_HEADERS.match(name) and not (path.startswith("platform/") and re.search(r"/android/|_android\.cpp$", path) or path == "render/vulkan/surface_android.cpp"):
            yield line, f"#include {name}: a system header outside platform/ and render/vulkan/surface_android.cpp"
        elif OTHER_GRAPHICS.match(name) and not path.startswith("render/d3d11/"):
            yield line, f"#include {name}: Direct3D is of render/d3d11/, everything else draws through render/card/"
        elif X86_HEADERS.match(name) and not has_neon:
            yield line, f"#include {name}: x86 instructions without their arm64 twin (arm_neon.h) in the same file"


# ---- addresses -----------------------------------------------------------------------------------------------------------------------

ANY_POINTER_CAST = re.compile(r"\b(reinterpret_cast|bit_cast|static_cast)\s*<((?:[^<>;]|<[^<>;]*>)*\*(?:[^<>;()]|<[^<>;]*>)*)>\s*\(")
PLAIN_POINTER = re.compile(r"\s*(?:const\s+)?(?:std::byte|void)\s*(?:const\s*)?\*\s*(?:const\s*)?")
POINTER_CAST = re.compile(r"\b(?:reinterpret_cast|bit_cast)\s*<([^<>;]*(?:<[^<>;]*>[^<>;]*)*\*\s*(?:const)?\s*)>\s*\(")
C_POINTER_CAST = re.compile(r"\(\s*(?:const\s+|volatile\s+|struct\s+)*[A-Za-z_][\w:]*(?:\s+const)?\s*\*+\s*\)\s*(\(|0[xX][0-9a-fA-F]+|[1-9]\d{2,})")
NUMBER = re.compile(r"\s*(?:(?:std::)?u?intptr_t|u?int64_t|(?:std::)?size_t)?\s*[({]?\s*(0[xX][0-9a-fA-F']+|[0-9][0-9']*)[uUlLzZ]*\s*[)}]?\s*$")
CUT_POINTER = re.compile(r"\b(?:std::)?u?int32_t\s*>?\s*[({]\s*(?:reinterpret_cast|(?:std::)?bit_cast)\s*<\s*(?:std::)?u?intptr_t"
                         r"|\b(?:std::)?u?int32_t\s*>?\s*[({]\s*(?:std::)?u?intptr_t\s*[({]"
                         r"|\bu?intptr_t\b[^;\n]*&\s*0[xX]0*[fF]{8}[uUlL]*\b"
                         r"|\(\s*(?:std::)?(?:u?int32_t|unsigned|int|u32|uint32)\s*\)\s*\(\s*(?:std::)?u?intptr_t\s*\)")
SMALL_ADDRESS = re.compile(r"\bu?int32_t\s+(\w+)")
BY_HAND = re.compile(r"(?<![\w.>])(?:std::)?(?:malloc|calloc|realloc|aligned_alloc|_aligned_malloc|VirtualAlloc\w*|HeapAlloc|GlobalAlloc|LocalAlloc|mmap)\s*\(")
COPY = re.compile(r"\bmem(?:cpy|move)\s*\(")
ONE_THING = re.compile(r"\s*&\s*\w+(?:(?:\.|->)\w+)*\s*")


def argument(text, at):
    """The text between the bracket that ends just before `at` and its partner."""
    depth, i = 1, at
    while i < len(text) and depth:
        depth += (text[i] in "([{") - (text[i] in ")]}")
        i += 1
    return text[at:i - 1]


def without_comments(text):
    """Comments and the insides of strings turned to blanks, lines kept."""
    def blank(m):
        s = m.group(0)
        if s[0] in "\"'":
            return s[0] + " " * (len(s) - 2) + s[0]
        return re.sub(r"[^\n]", " ", s)
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'', blank, text, flags=re.S)


def pieces(text):
    """A call's arguments, cut at the commas between them."""
    depth, piece, out = 0, "", []
    for c in text:
        depth += (c in "([{") - (c in ")]}")
        if c == "," and depth == 0:
            out.append(piece)
            piece = ""
        else:
            piece += c
    return out + [piece]


def address_faults(path, text):
    code = without_comments(re.sub(r"(?<=[0-9a-fA-F])'(?=[0-9a-fA-F])", "", text))
    line = lambda m: code.count("\n", 0, m.start()) + 1
    in_platform, with_window = path.startswith("platform/"), re.match(r"render/vulkan/surface_\w+\.cpp$|render/d3d11/", path)
    for m in ANY_POINTER_CAST.finditer(code):
        way, kind = m.group(1), m.group(2)
        if in_platform or kind.strip().startswith(("decltype", "PFN_")) or way == "static_cast" and (with_window or PLAIN_POINTER.fullmatch(kind)):
            continue
        yield line(m), f"{way}<{kind.strip()}>: bytes are read and written through core/bytes.h, and things are held by their type"
    for m in re.finditer(r"\b(start_lifetime_as|launder)\w*\b", code):
        yield line(m), f"{m.group(0)}: bytes are read and written through core/bytes.h"
    for m in COPY.finditer(code):
        to_and_from = pieces(argument(code, m.end()))[:2]
        if path != "core/bytes.h" and any(ONE_THING.fullmatch(p) for p in to_and_from) and any(re.search(r"[+\[]", p) for p in to_and_from):
            yield line(m), "one value copied out of the middle of a block or into it: core::read_at, core::write_at check the place"
    for m in SMALL_ADDRESS.finditer(code):
        if {w.lower() for w in WORD.findall(m.group(1))} & {"address", "addresses", "addr", "pointer", "ptr"}:
            yield line(m), f"{m.group(1)}: an address of 32 bits"
    if not in_platform and "/test/" not in path:
        for m in BY_HAND.finditer(code):
            yield line(m), f"{m.group(0).strip(' (')}: memory by hand"
    for m in POINTER_CAST.finditer(code):
        inside = argument(code, m.end())
        if re.search(r"\+(?!\+)|&\s*\w+(?:(?:\.|->)\w+)*\s*\[", inside):
            yield line(m), "a pointer made of a base and an offset: read and write through core/bytes.h"
        elif NUMBER.match(inside) and NUMBER.match(inside).group(1) != "0":
            yield line(m), "a number written as a pointer"
    for m in C_POINTER_CAST.finditer(code):
        if m.group(1) != "(":
            yield line(m), "a number written as a pointer"
        elif re.search(r"\+(?!\+)|&\s*\w+(?:(?:\.|->)\w+)*\s*\[", argument(code, m.end())):
            yield line(m), "a pointer made of a base and an offset: read and write through core/bytes.h"
    for m in CUT_POINTER.finditer(code):
        yield line(m), "a pointer cut to 32 bits"


# ---- the source tree -----------------------------------------------------------------------------------------------------------------

CODE = (".h", ".hpp", ".cpp", ".cc", ".c", ".inl", ".inc")
SHADER = (".glsl", ".vert", ".frag", ".comp", ".geom", ".tesc", ".tese", ".mesh", ".task", ".hlsl", ".slang")
TEXT = (".txt", ".cmake", ".py", ".md", ".rc", ".json", ".ini", ".manifest")
THIS_FILE = "check/no_ps2.py"

ENVIRONMENT = re.compile(r"\b(getenv|_wgetenv|getenv_s|_wgetenv_s|_dupenv_s|_wdupenv_s|_?w?environ|GetEnvironment\w*|ExpandEnvironment\w*)\b")
COUNTER = re.compile(r"\bstatic\s+(?!const)(?:std::)?(?:int|long|unsigned|float|double|auto|bool|size_t|u?int\d+_t)\b[^;()]*[={][^;]*;")
BUILD_FILES = [(re.compile(p), what) for p, what in (
    (r"\.\./|\brecomp/|\brecompwin/|work/recomp\b", "the build takes files from outside the source folder"),
    (r"\b[A-Za-z]:[/\\]|\"/(?:usr|home|opt|mnt|[a-z]/)", "a fixed path: build.py gives the build its tools"),
    (r"(?i)\bPARENT_PATH\b|get_filename_component\s*\([^)]*\b(DIRECTORY|PATH)\s*\)", "the build looks into the folder above"),
    (r"\bENV\{", "the build reads the environment"),
    (r"\b(FetchContent\w*|ExternalProject\w*|file\s*\(\s*DOWNLOAD)\b", "the build fetches files"),
)]


def file_faults(path, text):
    """(kind, line, what) for one file; path is relative to the source folder, with /."""
    if path == THIS_FILE:
        return
    inside_import = path.startswith("import/") and path.count("/") > 1
    if not inside_import:
        plain = NOT_OURS.sub(lambda m: " " * len(m.group(0)), text)
        for number, line in enumerate(plain.split("\n"), 1):
            for m in IDENTIFIER.finditer(line):
                word = bad_words(m.group(0))
                if word:
                    yield "names", number, f"{m.group(0)} ({word})"
            for m in FORBIDDEN_PHRASES.finditer(line):
                yield "names", number, m.group(0)
        plain = re.sub(r"(?<=[0-9a-fA-F])'(?=[0-9a-fA-F])", "", plain)
        for kind, pattern in FORBIDDEN_TEXT:
            for m in pattern.finditer(plain):
                yield kind, plain.count("\n", 0, m.start()) + 1, " ".join(m.group(0).split())[:80]
    if path.endswith(CODE):
        for number, what in include_faults(path, text):
            yield "includes", number, what
        for number, what in address_faults(path, text):
            yield "addresses", number, what
        code = without_comments(text)
        for m in ENVIRONMENT.finditer(code):
            yield "names", code.count("\n", 0, m.start()) + 1, f"{m.group(0)}: settings live in the settings file"
        for m in COUNTER.finditer(code):
            yield "time", code.count("\n", 0, m.start()) + 1, "something that a function keeps from call to call: keep it in its owner, and count time"
        if path.startswith("import/") and not inside_import and re.search(r"\bstd::byte\b", code):
            yield "addresses", 1, "import/ hands out finished things, not bytes of the disc"
    if path.endswith((".txt", ".cmake")):
        plain = re.sub(r"(?m)#.*$", "", text)
        for pattern, what in BUILD_FILES:
            for m in pattern.finditer(plain):
                yield "includes", plain.count("\n", 0, m.start()) + 1, what


def text_of(name, data):
    """What a file says; None if it is of a kind that is not read here."""
    if not name.endswith(CODE + SHADER + TEXT) or b"\0" in data:
        return None
    try:
        return data.decode("utf-8").replace("\r\n", "\n")
    except UnicodeDecodeError:
        return None


def read_tree(source, folder=None):
    """{relative path: text} of all files that can be read, and the paths of those that cannot."""
    files, unread = {}, []
    for where, folders, names in os.walk(source):
        folders[:] = sorted(f for f in folders if f not in ("__pycache__", ".git"))
        if where == source and "game" in folders:       # the one place that reads the old game's memory, not a part of the renderer
            folders.remove("game")
        for name in sorted(names):
            path = os.path.relpath(os.path.join(where, name), source).replace("\\", "/")
            if folder and not path.startswith(folder.rstrip("/") + "/"):
                continue
            with open(os.path.join(where, name), "rb") as f:
                text = text_of(name, f.read())
            if text is None:
                unread.append(path)
            else:
                files[path] = text.replace("\r\n", "\n")
    return files, unread


# ---- the finished program ----------------------------------------------------------------------------------------------------------

BIGGEST_STATIC = 8 << 20                        # bytes of one section in memory: big blocks are made at run time, by name (core/big_block.h)
RUN = 64
CONSOLE_PATHS = (b"cdrom0:", b"rom0:", b"mc0:", b"host0:", b"SLUS_", b".IRX;1", b"sceSif", b"sceGs", b"PsIIlib")


def program_faults(exe):
    if exe[:2] != b"MZ":
        return ["not a Windows program"]
    pe = struct.unpack_from("<I", exe, 0x3c)[0]
    machine, sections = struct.unpack_from("<HH", exe, pe + 4)
    optional_size = struct.unpack_from("<H", exe, pe + 20)[0]
    optional = pe + 24
    magic = struct.unpack_from("<H", exe, optional)[0]
    traits = struct.unpack_from("<H", exe, optional + 70)[0]
    faults = []
    if magic != 0x20b or machine not in (0x8664, 0xaa64):
        faults.append("not a 64-bit program")
    elif not traits & 0x20 or not traits & 0x40:
        faults.append("addresses are not given out above 4 GB (/highentropyva, /dynamicbase)")
    for i in range(sections):
        name, size = struct.unpack_from("<8sI", exe, optional + optional_size + 40 * i)
        if size > BIGGEST_STATIC:
            faults.append(f"section {name.rstrip(bytes(1)).decode('latin1')} takes {size} bytes: a static block without an owner")
    faults += [f"a path or name of the console's: {p.decode()}" for p in CONSOLE_PATHS if p in exe]
    return faults


def game_code(elf):
    """The parts of the console's program that are code."""
    if elf[:4] != b"\x7fELF":
        raise ValueError("not the console's program")
    table, = struct.unpack_from("<I", elf, 32)
    size, count = struct.unpack_from("<HH", elf, 46)
    parts = []
    for i in range(count):
        _, kind, flags, _, at, length = struct.unpack_from("<6I", elf, table + size * i)
        if kind != 8 and flags & 4 and length:                          # 8: takes no place in the file
            parts.append(elf[at:at + length])
    return parts


def dull(run):
    """Zeros, a counter, a repeated pattern: every program has these."""
    if len(set(run)) < 12:
        return True
    steps = {(run[i + 1] - run[i]) & 255 for i in range(len(run) - 1)}
    return len(steps) <= 2 or any(run[:-p] == run[p:] for p in (1, 2, 4, 8, 16))


def shared_runs(exe, parts, limit=5):
    """Places in the program where 64 bytes or more are the same as in the console's code.
    Any such run holds one whole 32-byte block that begins at a multiple of 32 of its part."""
    half = RUN // 2
    blocks = {}
    for p, part in enumerate(parts):
        for at in range(0, len(part) - half + 1, half):
            blocks.setdefault(part[at:at + half], (p, at))
    zeros = bytes(half)
    found, i, last = [], 0, len(exe) - half
    while i <= last and len(found) < limit:
        block = exe[i:i + half]
        place = blocks.get(block) if block != zeros else None
        if place is None:
            i += 1
            continue
        part, at = parts[place[0]], place[1]
        low, high = 0, half
        while low < i and low < at and exe[i - low - 1] == part[at - low - 1]:
            low += 1
        while i + high < len(exe) and at + high < len(part) and exe[i + high] == part[at + high]:
            high += 1
        run = exe[i - low:i + high]
        if len(run) >= RUN and not dull(run):
            found.append((i - low, len(run)))
        i += max(1, high - half + 1)
    return found


# ---- the self-test ------------------------------------------------------------------------------------------------------------------

# Real names of the game's source: these are the console's ...
MUST_HIT = """DumpGifTag GIF_FLG_PACKED GifTag UpdateGifTags VIF_MSCAL DumpVifPacket PreviousVIFHandlerID SyncVif1Dma AddPath3GateDmaTag DMAState
    eDmaChain AddDmacHandler ServiceReadVRAMQueue VramBlockStart PaletteVramAddress FetchVRAM SOUND_HzToSPU InitSPU SOUND_SPU2StreamRef
    SOUND_TransIOPToSPU IOPBufferSize IOP_Cnt sceSifCallRpc _sceSifInitCheck SOUND_SIFTransfer sceGsSyncV GS_FRAME_1 GSRegister
    DecodeGSRegister GSREG_ALPHA_1 CurrentGSInterrupts StreamEEAddress SOUND_WaitEEAddress DownloadVUCode PatchVUCode sceVu0FMATRIX
    tIPU_CMD_read RemapLinearIntoClut8 ClutPixelStorageMode GetBitDepthFromPSM GetPS2HeapSize HotPursuit2PS2 bGetPSX2Version PSX2VBlank
    CheckVAGHeader StreamADPCM scratchpad bLoadIRXModule MemcardLoader eMEMCARD_PSX2_SLOT1 D5_CHCR eTransferVRAMRect scePadRead
    Ctx g_ram gptr F_0010a2b0 retail_0010a2b0 guest_ptr GuestMemory ee_mul eeFloat __ptr32 PSMT8 PSMCT32 TEX0_1 RGBAQ XYZF2 unswizzle8
    DeswizzlePage swizzle_4 stripPacket StripEntry vu0_macro VU1 read_vif1 dma_tag MemoryCardSlot""".split()
# ... and these only look like it.
MUST_PASS = """tree_polygon EventTree_ePANEL_Config EventTree_eICON_Config ClutchSpeed ClutchState AVIFileInfo AVIStream SpikeStrip FlailerStrip
    DrawSpikeStrip BIT_WHEEL_TURNING WHEEL STEERING SPEECH SPEED FREE GREEN GetSectorNumber SectorIndex ELMID_MOLDINGS SETTINGS
    DRAWINGS WINGS KINGS LogSettings Contexts TimerContext GraphicsContext ctx_ BeACop2PCarSelectHelp BeTheCopSetup AddCop UnpackMode
    unpack_colour EventHandler GrammarTree RAMP RampAngle Program Diagram Framework Gsound Signal Glossy Pages HorizontalSync VSync
    SwitchState Ship Shadow sceneName scene_index sceneCamera SceneryInstance descend Rescale KeyFrame PlayStation playstation Ps4 kPs5 TEXTURE_1
    FRAME_COUNT ALPHA_BLEND_1 SCISSOR XYZ XYZW RGBA QuadWorld quad_words StripLights LandingStrip strip_width MemoryCarded VkComponentSwizzle
    VK_COMPONENT_SWIZZLE_IDENTITY componentSwizzle Subway Function_3 sub_total func_name F_name Sharpness Lhd SWAP LDR SDR HDR""".split()


def tiny_program(body=b"", machine=0x8664, traits=0x8160, static=0x1000):
    head = bytearray(0x200)
    head[:2] = b"MZ"
    struct.pack_into("<I", head, 0x3c, 0x40)
    head[0x40:0x44] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", head, 0x44, machine, 1, 0, 0, 0, 0xf0, 0x22)
    struct.pack_into("<H", head, 0x58, 0x20b)
    struct.pack_into("<H", head, 0x58 + 70, traits)
    struct.pack_into("<8sI", head, 0x58 + 0xf0, b".data", static)
    return bytes(head) + body


def tiny_console_program(code):
    head = bytearray(52)
    head[:4] = b"\x7fELF"
    struct.pack_into("<I", head, 32, 52 + len(code))
    struct.pack_into("<HH", head, 46, 40, 2)
    sections = bytes(40) + struct.pack("<10I", 0, 1, 6, 0x100000, 52, len(code), 0, 0, 0, 0)
    return bytes(head) + code + sections


def self_test():
    """Every kind of leftover planted once. Returns the complaints, and how much was tried."""
    wrong, tried = [], 0

    def want(holds, what):
        nonlocal tried
        tried += 1
        if not holds:
            wrong.append(what)

    for name in MUST_HIT:
        want(bad_words(name), f"the name {name} is not found")
    for name in MUST_PASS:
        want(not bad_words(name), f"the innocent name {name} is found ({bad_words(name)})")

    def kinds(path, text):
        return {kind for kind, _, _ in file_faults(path, text)}

    planted = [
        ("names", "render/a.cpp", "void send() { kick(gif_packet); }"),
        ("names", "render/a.cpp", "// the VIF unpacks it"),
        ("names", "audio/a.cpp", 'const char *k = "SPU voice";'),
        ("names", "README.md", "It runs on the PS2 as well."),
        ("names", "render/shaders/a.frag", "vec4 clut_lookup(float i);"),
        ("names", "import/tracks.h", "int vram_pages();"),
        ("names", "app/a.cpp", "x = LW(a0, 4);"),
        ("names", "app/a.cpp", 'open("cdrom0:\\\\DATA");'),
        ("names", "platform/a.cpp", 'if (getenv("HP2_X")) return;'),
        ("scales", "render/a.cpp", "float a = alpha / 128.0f;"),
        ("scales", "render/shaders/a.frag", "c.a *= 0.0078125;"),
        ("scales", "render/shaders/a.vert", "p.xy = floor(p.xy * 16.0) / 16.0;"),
        ("scales", "render/shaders/a.frag", "float f = floor(fog * 255.0) / 255.0;"),
        ("includes", "render/a.cpp", '#include "import/tracks.h"'),
        ("includes", "audio/a.cpp", '#  include "import/sounds.h"'),
        ("includes", "world/a.h", '#include "render/frame.h"'),
        ("includes", "core/a.h", '#include "world/mesh.h"'),
        ("includes", "import/car/a.cpp", '#include "render/frame.h"'),
        ("includes", "app/a.cpp", '#include "import/common/chunks.h"'),
        ("includes", "render/a.cpp", '#include "../import/tracks.h"'),
        ("includes", "app/a.cpp", '#include "src/nfs.h"'),
        ("includes", "render/a.cpp", "#include <windows.h>"),
        ("includes", "audio/a.cpp", "#include <mmdeviceapi.h>"),
        ("includes", "audio/a_windows.cpp", "#include <windows.h>"),
        ("includes", "platform/common/a.cpp", "#include <windows.h>"),
        ("includes", "render/vulkan/surface_windows.cpp", "#include <d3d11.h>"),
        ("includes", "platform/windows/a.cpp", "#include <android/log.h>"),
        ("includes", "core/a.cpp", "#include <immintrin.h>"),
        ("includes", "CMakeLists.txt", "add_library(x ../../recomp/runtime/native.cpp)"),
        ("addresses", "render/a.cpp", "auto *p = reinterpret_cast<const Vertex *>(base + offset);"),
        ("addresses", "render/a.cpp", "auto *p = std::bit_cast<float *>(memory +\n    entry.offset);"),
        ("addresses", "import/car/a.cpp", "auto *p = (Vertex *)(base + offset);"),
        ("addresses", "app/a.cpp", "auto *p = reinterpret_cast<int *>(0x70000000);"),
        ("addresses", "app/a.cpp", "auto *p = std::bit_cast<void *>(std::uintptr_t{0x1000'0000});"),
        ("addresses", "app/a.cpp", "volatile int *p = (volatile int *)0x10003000;"),
        ("addresses", "app/a.cpp", "auto n = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p));"),
        ("addresses", "app/a.cpp", "auto n = (uint32_t)(uintptr_t)p;"),
        # one step further from the word itself
        ("addresses", "render/a.cpp", "auto *p = static_cast<const float *>(static_cast<const void *>(memory + at));"),
        ("addresses", "render/a.cpp", "const std::byte *from = memory + at; auto *p = reinterpret_cast<const float *>(from);"),
        ("addresses", "import/car/a.cpp", "auto *p = reinterpret_cast<const float *>(&memory[at]);"),
        ("addresses", "platform/windows/a.cpp", "auto *p = reinterpret_cast<const float *>(&memory[at]);"),
        ("addresses", "import/car/a.cpp", "auto *p = std::start_lifetime_as<Vertex>(from);"),
        ("addresses", "app/a.cpp", "std::memcpy(&v, whole.data() + std::uint32_t(at), 4);"),
        ("addresses", "app/a.cpp", "std::memcpy(&memory[at], &thing.value, sizeof thing.value);"),
        ("addresses", "world/a.h", "struct Thing { std::uint32_t next_address; };"),
        ("addresses", "app/a.cpp", "std::uint32_t meshPtr = 0;"),
        ("addresses", "app/a.cpp", "auto n = std::uint32_t(std::uintptr_t(p));"),
        ("addresses", "app/a.cpp", "auto n = where_is<std::uintptr_t>(p) & 0xffffffffu;"),
        ("addresses", "render/a.cpp", "std::byte *all = static_cast<std::byte *>(std::malloc(1 << 25));"),
        ("addresses", "import/raw.h", "std::span<const std::byte> raw_part(int number);"),
        ("names", "app/a.cpp", "write(0x1000'3c00u, value);"),
        ("names", "render/a.cpp", "// the vector unit runs this"),
        ("names", "render/a.cpp", "// as on the PlayStation 2"),
        ("names", "audio/a.cpp", "// the sound chip's voices"),
        ("names", "check/a.py", "emulate the VIF; open SLUS_203.62"),
        ("names", "check/a.cpp", "Ctx c; g_ram[0];"),
        ("names", "app/a.cpp", 'auto *v = std::getenv ("HP2");'),
        ("names", "app/a.cpp", "for (wchar_t **e = _wenviron; *e; ++e) look(*e);"),
        ("scales", "render/a.cpp", "constexpr float kOne = 128; float a = alpha / kOne;"),
        ("scales", "render/shaders/a.frag", "c.a *= 2.0 * 255.0 / 256.0;"),
        ("scales", "render/shaders/a.frag", "c.rgb *= 1.9921875;"),
        ("scales", "render/a.cpp", "int c = (texel * vertex) >> 7;"),
        ("scales", "render/shaders/a.vert", "p.xy = floor(p.xy / 0.0625) * 0.0625;"),
        ("scales", "render/shaders/a.vert", "vec2 q = p.xy * 16.0;\nq = floor(q); p.xy = q / 16.0;"),
        ("scales", "render/shaders/a.vert", "ivec2 q = ivec2(p.xy * 16.0);"),
        ("scales", "render/shaders/a.frag", "float f = fog * 255.0;\nf = floor(f) / 255.0;"),
        ("names", "world/a.h", "constexpr float kSize = 20;  // the game's pixels"),
        ("includes", "render/a.cpp", '#define H "import/tracks.h"\n#include H'),
        ("includes", "render/a.cpp", '#embed "table.bin"'),
        ("includes", "CMakeLists.txt", "add_library(old D:/Old/src/eDrawE.cpp)"),
        ("includes", "CMakeLists.txt", "get_filename_component(up ${CMAKE_SOURCE_DIR} DIRECTORY)\ninclude_directories(${up}/old)"),
        ("includes", "cmake/a.cmake", 'cmake_path(GET CMAKE_SOURCE_DIR PARENT_PATH up)'),
        ("includes", "cmake/a.cmake", 'include_directories("$ENV{OLD}")'),
        ("time", "app/a.cpp", "void f()\n{\n    static int calls = 0;\n    if (++calls == 60) one_second();\n}"),
    ]
    for kind, path, text in planted:
        want(kind in kinds(path, text), f"{path}: not found: {text}")
    clean = [
        ("import/car/a.cpp", "// strips are sent to the VIF; alpha / 128.0f is one\nint gif_tag;"),
        ("render/vulkan/surface_windows.cpp", "#include <windows.h>\n#include <vulkan/vulkan_win32.h>"),
        ("render/test/test_window.cpp", "#include <windows.h>"),
        ("platform/windows/a.cpp", '#include <dinput.h>\n#include "platform/window.h"\n#include "core/log.h"'),
        ("render/a.cpp", '#include <vulkan/vulkan.h>\n#include "render/frame.h"\n#include "world/mesh.h"\n#include <vector>'),
        ("core/a.cpp", "#include <arm_neon.h>\n#include <immintrin.h>"),
        ("app/a.cpp", '#include "import/tracks.h"\n#include "render/renderer.h"'),
        ("render/a.cpp", "int n = i++ + 128; float half = x * 16.0f; std::vector<char> v(128); constexpr int kSets = 128;"),
        ("platform/windows/a.cpp", "auto *q = reinterpret_cast<const RAWINPUT *>(bytes.data()); auto r = std::bit_cast<const void *>(at);"),
        ("render/vulkan/surface_windows.cpp", "auto make = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(get(\"x\")); auto *w = static_cast<ANativeWindow *>(window);"),
        ("render/a.cpp", "// reinterpret_cast<int *>(base + offset) is what we do not do\nauto a = (x * y) + (z * 300);"),
        ("app/a.cpp", "void *none = nullptr; auto k = reinterpret_cast<std::uintptr_t>(p) >> 32; sizeof(void *) * 8;"),
        ("render/a.cpp", "auto *all = static_cast<std::byte *>(mapped); std::memcpy(words.data(), &v, sizeof v); std::memcpy(&n, mapped().data(), 4);"),
        ("render/a.cpp", "    static std::atomic<int> number = 0;\n    static constexpr int kMost = 4;\n    static const char *kName = \"a\";"),
        ("render/a.cpp", "x.pixels = 16.0f; auto pointers = 3u; std::uint32_t colour = hash * 7 >> 17; // edge detection as on Playstation, PlayStation pads"),
        ("render/shaders/a.frag", "float turn = angle * (6.2831853 / 16.0); float cut = (n - 0.25) / 255.0; vec2 q = p * 16.0; q += 1.0;"),
        ("README.md", "Shift the pixels of the picture by 0x10000000; the vector is a unit vector. units of the menu"),
        ("cmake/shaders.cmake", 'get_filename_component(file "${shader}" NAME)  # ../ is not taken\nlist(FILTER sources EXCLUDE REGEX "/windows/")'),
        ("cmake/program.cmake", 'set(gate "check/no_ps2.py")'),
    ]
    for path, text in clean:
        faults = list(file_faults(path, text))
        want(not faults, f"{path}: found in innocent text: {faults}")

    # What this gate cannot see: said here, so that a rule that finds one of them is told about in the text above.
    unseen = [
        "struct SmallRun { std::array<std::uint8_t, 480> data; int count; };",
        "orders.push_back({0x6c000000u | count << 16 | row});",
        "case 0x14: case 0x15: case 0x17: run_program(); break;",
        "void every_frame() { disc::Loading l(data, jobs); }",
        "if (particles.size() >= 1000) return;",
        "const float x = *core::read_at<float>(everything, numbers[17] + 48);",
    ]
    for text in unseen:
        want(not kinds("app/a.cpp", text), f"now found, so say so above and here: {text}")

    want(text_of("a.cpp", b"int a;\r\n") == "int a;\n", "a source file is not read")
    for name, data in (("b.cxx", b"int b;"), ("c.S", b"c:"), ("d.tpp", b"int d;"), ("table", b"1 2 3"), ("e.txt", b"a\0b"), ("f.md", b"\xff\xfe")):
        want(text_of(name, data) is None, f"{name}: a kind of file that is not read is passed over")

    code = random.Random(1).randbytes(4096)
    parts = game_code(tiny_console_program(code))
    want(parts == [code], "the console program's code is not read")
    want(not program_faults(tiny_program()), f"an innocent program: {program_faults(tiny_program())}")
    want(program_faults(tiny_program(machine=0x14c)), "a 32-bit program is not found")
    want(program_faults(tiny_program(traits=0x8140)), "low addresses are not found")
    want(program_faults(tiny_program(static=32 << 20)), "a 32 MB static block is not found")
    want(program_faults(tiny_program(b"..cdrom0:\\X")), "a console path is not found")
    for at in (0, 32, 77, 1000):
        for shift in (0, 1, 13):
            exe = tiny_program(b"\x90" * shift + code[at:at + RUN] + b"\x90" * 40)
            want(shared_runs(exe, parts) == [(0x200 + shift, RUN)], f"64 bytes of console code from {at}, shifted by {shift}, are not found")
    want(not shared_runs(tiny_program(b"\x90" * 9 + code[77:77 + RUN - 1] + b"\x90" * 40), parts), "63 bytes are taken for a run")
    want(not shared_runs(tiny_program(bytes(500)), game_code(tiny_console_program(bytes(500)))), "zeros are taken for code")
    want(not shared_runs(tiny_program(bytes(range(256))), game_code(tiny_console_program(bytes(range(256))))), "a counter is taken for code")
    return wrong, tried


# ---- the run ------------------------------------------------------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source")
    parser.add_argument("--folder")
    parser.add_argument("--exe")
    parser.add_argument("--game-code", help="the console's program; found beside the game if not given")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--quiet", action="store_true", help="say something only if the self-test fails")
    asked = parser.parse_args()
    if not asked.self_test and not asked.source and not asked.exe:
        parser.error("--source, --exe or --self-test")
    failed = False
    if asked.self_test:
        wrong, tried = self_test()
        for w in wrong:
            print("gate self-test:", w)
        failed = bool(wrong)
        if not asked.quiet or wrong:
            print(f"gate self-test: {tried} planted or innocent things, {len(wrong)} judged wrong")
    if asked.source:
        files, unread = read_tree(asked.source, asked.folder)
        if not files:
            print(f"gate: nothing to read in {asked.folder or asked.source}")
            failed = True
        count = len(unread)
        for path in unread:
            print(f"{asked.source}/{path}: gate: files: a kind of file that the gate cannot read")
        for path, text in files.items():
            for kind, line, what in file_faults(path, text):
                print(f"{asked.source}/{path}:{line}: gate: {kind}: {what}")
                count += 1
        print(f"gate: {len(files)} files of {asked.folder or 'the tree'}, {count} leftovers")
        failed = failed or count > 0
    if asked.exe:
        with open(asked.exe, "rb") as f:
            exe = f.read()
        faults = program_faults(exe)
        code_file = asked.game_code or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "recompwin", "data", "SLUS_203.62")
        if os.path.exists(code_file):
            with open(code_file, "rb") as f:
                parts = game_code(f.read())
            faults += [f"{length} bytes at {at:#x} are the console program's code" for at, length in shared_runs(exe, parts)]
            compared = f"compared with {sum(map(len, parts))} bytes of the console's code"
        else:
            compared = "NOT compared with the console's code: its program is not here"
        for fault in faults:
            print(f"{asked.exe}: gate: program: {fault}")
        print(f"gate: {os.path.basename(asked.exe)}, {len(exe)} bytes, {compared}, {len(faults)} leftovers")
        failed = failed or bool(faults)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
