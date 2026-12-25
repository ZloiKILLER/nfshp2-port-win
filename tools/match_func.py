#!/usr/bin/env python3
"""
match_func.py - compile a candidate C++ source and diff it against the original
function bytes, sweeping compiler flags until something matches.

The exact flag set the original build used is not recorded anywhere, so it has
to be recovered empirically. Once a couple of small leaf functions match, the
winning flags apply to the whole module and the search collapses to a single
compile per function.

  python src/tools/match_func.py src/bSlotPool.cpp --func bGetSlot__FP8SlotPooli
  python src/tools/match_func.py src/bSlotPool.cpp --all        # every func in file
  python src/tools/match_func.py src/x.cpp --func f --flags "-O2 -G4"   # fixed flags
"""

import atexit
import argparse
import ctypes
import hashlib
import itertools
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ELF = os.path.join(REPO, "src", "reference", "retail", "SLUS_203.62.sym")
BIN = os.path.join(REPO, "src", "toolchain", "prodg", "usr", "local", "sce", "ee",
                   "gcc", "bin")
# 2.9-ee-991111, NOT 2.95.2: the original saves $ra with sd (64-bit), which
# only 2.9 emits - 2.95.2 uses sq (128-bit). Leaf functions match under both,
# so only framed functions discriminate between the two versions.
CC = os.path.join(BIN, "ee-gcc.exe")
OBJDUMP = os.path.join(BIN, "ee-objdump.exe")

# Header search paths the ee-gcc DRIVER does not add by itself.
#
# Found 2026-08-28 by categorising 853 compile failures out of a 1305-task
# local-grind batch: 383 of them died on line 1 with "cstddef: No such file",
# another 47 on <stdint.h>. Neither was a modelling error - we invoke
# `ee-gcc.exe` (the C driver) on C++ sources, and GCC 2.x's C driver compiles
# .cpp with cc1plus but does NOT put the C++ standard header directory on the
# search path the way `g++` would. The headers were in the toolchain the whole
# time, one -I away. That single missing flag was silently failing 35% of
# every batch BEFORE any real verification could run.
#
# GXXINC pulls in <cstddef>/<cstdio>/<cstring>/...; GLIBINC is where those in
# turn find stddef.h; SYSINC is the newlib C headers. SHIMINC is ours and
# holds ONLY typedef-only stand-ins for headers this 1999 toolchain genuinely
# predates (stdint.h is C99). It goes LAST so a real header always wins.
_GCCROOT = os.path.join(REPO, "src", "toolchain", "prodg", "usr", "local", "sce", "ee",
                        "gcc")
GXXINC = os.path.join(_GCCROOT, "include", "g++-2")
GLIBINC = os.path.join(_GCCROOT, "lib", "gcc-lib", "ee", "2.9-ee-991111",
                       "include")
SYSINC = os.path.join(_GCCROOT, "ee", "include")
SHIMINC = os.path.join(REPO, "src", "toolchain", "shim")
STD_INCLUDES = [d for d in (GXXINC, GLIBINC, SYSINC, SHIMINC)
                if os.path.isdir(d)]

# The flag sets every tool in this repo must try, in order, before declaring a
# function unmatched. ONE central list, imported by apply_calltasks.py,
# progress.py, audit.py and the generators.
#
# Why this exists: on 2026-08-28 five separate tools each hard-coded
# "-O2 -G0 -fno-exceptions" independently, on the belief - written into the
# project plan - that the whole build used -G0. That belief is wrong for at
# least some modules. gen_opdelete.py decoded 59 operator-delete bodies
# perfectly and scored 0/59 under -G0, then 59/59 under -G4: with a 4-byte
# pointer in small data the original's single gp-relative `lw` appears, and
# without it the compiler emits a lui/lw pair, making a three-word function
# four words long. progress.py, holding the same assumption, then refused to
# COUNT those 59 verified matches.
#
# The rule the five bugs all violate: the matcher and every tool that grades
# the matcher must compile identically, or they measure their own
# configuration instead of the code.
FLAG_SETS = [
    # -fno-rtti, found 2026-12-22 on the virtual tables: the type-info slot (+4) of every game class is 0 in retail and
    # retail has no __tf<class> function for them, so the game was built without RTTI. EA's libraries bWare and
    # bSound have it, and libgcc: "20bVirtualDestructNode", the name in a type-info function, stands in the constants of
    # bWare's modules (found 2026-12-23 with the whole-game link). No function changes with the switch.
    "-O2 -G0 -fno-rtti -fno-exceptions",
    "-O2 -G4 -fno-rtti -fno-exceptions",
    "-O2 -G8 -fno-rtti -fno-exceptions",
    "-O2 -G16 -fno-rtti -fno-exceptions",
    # -O1 comes from the Klonoa 2 (kl2_lv_decomp) CMakeLists, the only other
    # public project on this exact compiler (ee-gcc 2.9-991111): it builds C
    # at -O1 and C++ at -O2 -fno-exceptions. This build mixes the two - the
    # .obj modules are EA's C++, but the .o library members (sifrpc, libpad,
    # kprintf, vfprintf, the newlib pieces) are C. Assuming -O2 everywhere is
    # the same class of mistake as assuming -G0 everywhere, so these are
    # tried too. Ordered last: they are the minority case, and FLAG_SETS is
    # walked in order with an early exit on a full match.
    "-O1 -G0 -fno-rtti -fno-exceptions",
    "-O1 -G4 -fno-rtti -fno-exceptions",
    # Dylan Cuthbert's VU0 patch in this ProDG (src/toolchain/prodg/usr/Dylan-vu0-patch):
    # the switch makes vf registers allocatable, and the asm constraint "j" asks
    # for one. bWare's bVector3 inlines in the physics were built this way: their
    # uint128 locals sit in vf registers the compiler chose (STABS "BADREGISTER
    # 80/81/82"), and a C load of one is removed by gcse where retail has no
    # location for the local (RigidBody::ApplyForce's second accumulate). Pinned
    # "b" registers cannot reproduce that, gcse leaves hard registers alone. A file
    # using "j" does not compile under the sets above, so it lands here; the sets
    # above give the same bytes with and without the switch (eMathE, 22/26 both).
    "-O2 -G0 -fno-rtti -fno-exceptions -mvu0-use-vf0-vf31",
    # The same switch with -G8: Mellovator's module (mellowmover.cpp) reads its float
    # constants through $gp, and with the vf registers allocatable loop.c's threshold
    # (twice the allocatable registers, less 3 per move) is high enough to move the
    # member addresses and constants out of ComputeSuspensionForces' loop as retail
    # does. Its other src functions give the same bytes with and without the switch.
    "-O2 -G8 -fno-rtti -fno-exceptions -mvu0-use-vf0-vf31",
    # -O0: bWare's bPrintf.obj (-G8: bPutCharBufferPos is a long in .sdata) and the
    # bsound library (libbsndm.a: bRegion.o, bAbs) were built unoptimised (his word
    # 2026-12-06: "as in retail"). Our -O0 matched once the root cause of the extra
    # `b; nop` pairs was found: g++ 2.9 ends a function with the return-label jumps
    # `b L2; b L3; b L2` until the translation unit has seen one function (inline
    # ones from headers count, even unused) that returns a variable - after that
    # every function gets one `b`. Retail's modules include bWare headers whose
    # inlines (bMax, bAbs ...) return their parameter; a src file needs the same
    # header inline ahead of its functions.
    "-O0 -G0 -fno-exceptions",
    "-O0 -G8 -fno-exceptions",
    # newlib's libc.a (the toolchain's own archive, byte-identical to retail) was built -O2 -G0 -fno-builtin,
    # as newlib always is: without it gcc treats _exit, memcpy, strlen ... as builtins (abort.o's loop branch
    # vanishes because builtin _exit is noreturn). Found 2026-12-09 on src/abort.cpp.
    "-O2 -G0 -fno-builtin -fno-exceptions",
    # -g, found 2026-12-09 moving src off vu0.h onto the real bMath.hpp: with debug info ee-as does not fill
    # delay slots itself, so a slot gcc's reorg left empty stays a nop. Retail never has sqc2 in a `jr $ra`
    # slot (546 sw do sit there), eRigidAnimation::GetMatrixAtFrame ends `sqc2; jr; nop`, and Race::
    # UpdateGhostCar keeps the nop after a jal; vu0.h's NOREORDER macros stood in for this. A1.56 carries full
    # STABS, so the game was built with -g. Last, so files already matched keep their sets.
    "-O2 -G0 -fno-rtti -fno-exceptions -mvu0-use-vf0-vf31 -g",
    "-O2 -G4 -fno-rtti -fno-exceptions -mvu0-use-vf0-vf31 -g",
    "-O2 -G8 -fno-rtti -fno-exceptions -mvu0-use-vf0-vf31 -g",
    # -ffast-math, his OK 2026-12-21: Engine.obj, CarInfo.obj and Table.obj were built with it (work/vehicle/
    # NOTES.md). Proof: Engine::ApplyTorque(-torque) inlined into DriveTrain::ApplyClutchTorque gives sub.s only
    # through fold's `a + -b -> a - b`; MakeAccelerationTable's first rpm folds to 0 (0 / r, 0 * x fold only under
    # fast-math); GenerateRandomRideInfo's bEqual(total, 0.0f, 0.001f) needs `total - 0.0f` folded. Every other
    # function of those objects gives the same bytes with and without it. Last, so files already matched keep
    # their sets.
    "-O2 -G4 -fno-rtti -fno-exceptions -ffast-math",
    "-O2 -G8 -fno-rtti -fno-exceptions -ffast-math",
    # Both together, 2026-12-22: of the 5549 functions in files that include the game's headers 5538 match with -g and 5507 with
    # -g -ffast-math, so -g was on for (nearly) the whole game and -ffast-math for some of its modules. EcstasyE.obj is
    # one: CreateViewMatricies needs combine to turn `-nearz + farz` into farz - nearz.
    "-O2 -G8 -fno-rtti -fno-exceptions -mvu0-use-vf0-vf31 -g -ffast-math",
    # 2026-12-23: -ffast-math was on for the whole game (bWare, bSound and liblgdev are without it): 75 functions reworded,
    # handoff.md "-ffast-math for the whole game". Profiler/DmaDump lack -g. The -G4 set is not used any more: Options.cpp and
    # JoystickConfiguration.cpp are -G8 too, retail has their strings of 5 to 8 bytes in .sdata.
    "-O2 -G4 -fno-rtti -fno-exceptions -mvu0-use-vf0-vf31 -g -ffast-math",
    "-O2 -G8 -fno-rtti -fno-exceptions -mvu0-use-vf0-vf31 -ffast-math",
    # bWare: with RTTI, without -ffast-math.
    "-O2 -G8 -fno-exceptions -mvu0-use-vf0-vf31 -g",
    # -fno-common, 2026-12-23: Sony's libcdvd (cdvd000.c). Its globals without a value stand in the member's own .data in retail, behind
    # every other variable, a function's static too; plain C would put them in COMMON at the end of .bss. A1.56's symbol table has
    # libdma's sceDmaCurrentEnv in .data in the same way.
    "-O2 -G0 -fno-common",
]

# Swept in order; first full match wins. Ordering puts the likely 2002 release
# settings first so the search usually stops on the first few combinations.
OPT = ["-O2", "-O1", "-O3", "-Os", "-O0"]
GPS = ["-G0", "-G4", "-G8", "-G16"]
EXTRA = [
    ["-fno-exceptions"],
    [],
    ["-fno-strict-aliasing"],
    ["-fno-exceptions"],
    ["-fno-strict-aliasing", "-fno-exceptions"],
    ["-mgpopt"],
    ["-funroll-loops"],
    # Found live 2026-08-28 on bDriverLowPS2.o's SOUND_* wrappers: this one
    # module keeps its frame pointer ($s8) even at -O2, which the rest of the
    # 298-module build does not - a real per-module flag difference, not a
    # source-level cause. Confirmed by a compile that matched every
    # instruction present, just in a different schedule, WITHOUT this flag;
    # scheduling-only differences of that shape are exactly what a missing
    # codegen flag looks like, not what a source rewrite fixes.
    ["-fno-exceptions", "-fno-omit-frame-pointer"],
]


def load_elf(path):
    with open(path, "rb") as fh:
        blob = fh.read()
    shoff = struct.unpack_from("<I", blob, 32)[0]
    shent = struct.unpack_from("<H", blob, 46)[0]
    shnum = struct.unpack_from("<H", blob, 48)[0]
    shstrn = struct.unpack_from("<H", blob, 50)[0]

    def sh(i):
        return struct.unpack_from("<10I", blob, shoff + i * shent)

    _, _, _, _, so, ss, _, _, _, _ = sh(shstrn)
    st = blob[so:so + ss]
    secs = {}
    for i in range(shnum):
        n, t, fl, a, o, sz, lk, inf, al, es = sh(i)
        secs[st[n:st.find(b"\0", n)].decode("latin1")] = {
            "type": t, "flags": fl, "addr": a, "off": o, "size": sz,
            "entsize": es, "link": lk, "info": inf, "addralign": al}
    return blob, secs


def symbols(blob, secs):
    sym = secs.get(".symtab")
    if not sym:
        return {}
    es = sym["entsize"] or 16
    strt = secs[".strtab"]
    sstr = blob[strt["off"]:strt["off"] + strt["size"]]
    out = {}
    for i in range(sym["size"] // es):
        nmo, val, size, info, oth, shx = struct.unpack_from(
            "<IIIBBH", blob, sym["off"] + i * es)
        if (info & 0xF) == 2:
            nm = sstr[nmo:sstr.find(b"\0", nmo)].decode("latin1")
            if nm:
                out[nm] = (val, size)
    return out


def original_bytes():
    blob, secs = load_elf(ELF)
    t = secs[".text"]
    text = blob[t["off"]:t["off"] + t["size"]]
    out = {}
    for nm, (val, size) in symbols(blob, secs).items():
        if size:
            o = val - t["addr"]
            if 0 <= o and o + size <= len(text):
                out[nm] = text[o:o + size]
    return out


# Compile cache. ee-gcc takes most of a project scan: 737 sources times six flag
# sets. The compiler is deterministic, so an object is reused only when the same
# source path, the source text, every header it can reach, the flags and the
# compiler binary are all unchanged. Nothing is accepted from the cache: gates
# still read the object, and NFSHP2_NO_CACHE=1 turns it off for a clean proof.
CACHE_DIR = os.path.join(REPO, "src", "build", "cache")
_INCLUDE = re.compile(rb'^\s*#\s*include\s*[<"]([^">]+)[">]', re.M)


def cache_enabled():
    return not os.environ.get("NFSHP2_NO_CACHE")


_read_once: dict = {}       # header path -> (time and size, text, names it includes)


def _source_digest(path, search, seen, digest):
    """Feed a file and everything it can include into digest, once each.

    A conditional include counts whether or not it is taken: at worst that costs
    a needless recompile, never a stale object.
    """
    path = os.path.normcase(os.path.abspath(path))
    if path in seen:
        return
    seen.add(path)
    try:
        stat = os.stat(path)
        stamp = (stat.st_mtime_ns, stat.st_size)
        kept = _read_once.get(path)
        if kept is None or kept[0] != stamp:
            with open(path, "rb") as handle:
                text = handle.read()
            kept = (stamp, text, _INCLUDE.findall(text))
            # The headers: read by every source, under every flag set. One written a moment ago is not kept: a second edit
            # within the same clock tick would leave its time and size as they are.
            if not path.endswith((".cpp", ".c", ".s")) and time.time_ns() - stat.st_mtime_ns > 2_000_000_000:
                _read_once[path] = kept
    except OSError:
        return
    _stamp, text, includes = kept
    digest.update(path.encode("utf-8", "replace") + b"\0" + text + b"\0")
    here = os.path.dirname(path)
    for name in includes:
        name = name.decode("latin1")
        for root in [here] + search:
            candidate = os.path.join(root, name)
            if os.path.isfile(candidate):
                _source_digest(candidate, search, seen, digest)
                break
        else:
            # Missing today may exist tomorrow; let the name change the key.
            digest.update(b"missing:" + name.encode("latin1") + b"\0")


SRC_ROOT = os.path.join(REPO, "src")
# The folders of the original tree. What else lies in src/ is not the game's source: iop/ (built by tools/iop), lib/ (taken by its own rule) and
# tools/, toolchain/, reference/, notes/, docs/, build/ (src/README.md).
SOURCE_DIRS = ("indep", "Psx2", "newlib", "gcc")


# Where the original's headers are (src/README.md): the -I folders of the game's build, as far as the debug information of A1.56 shows them
HEADER_DIRS = ("indep/inc", "Psx2/inc", "Psx2/bWare/inc", "Psx2/bSound/include", "indep/src/movieplayer", "indep/src/speech",
               "Psx2/bWare/devsys/psx2/ee/include")


def include_roots(src):
    """The -I folders a source gets before the compiler's own: its folder, and the folders of the original's headers for a source
    in the tree (since 2026-12-23, before that one common nfs.h; src/lib and src/iop keep to their own)."""
    here = os.path.dirname(os.path.abspath(src))
    rel = os.path.relpath(here, SRC_ROOT) if os.path.splitdrive(here)[0].lower() == os.path.splitdrive(SRC_ROOT)[0].lower() else ".."
    top = rel.replace("\\", "/").split("/")[0]
    return [here] if top not in SOURCE_DIRS else [here] + [os.path.join(SRC_ROOT, *d.split("/")) for d in HEADER_DIRS]


def build_place(src, roots):
    """(folder the compiler starts in, -I folders as the original build wrote them). __FILE__ of a header is its -I folder and its
    name, and retail's strings show them: "bWare/inc/bWare.hpp" in the game (built in Psx2), "../bware/inc/bWare.hpp" in bSound,
    "inc/bWare.hpp" in bWare. A source outside indep and Psx2 keeps its full paths."""
    m = re.match(r"(.*?)/(?:indep|Psx2)/", os.path.abspath(src).replace("\\", "/"))
    if not m or len(roots) < 2:
        return None, roots
    tree = m.group(1)
    rel = os.path.abspath(src).replace("\\", "/")[len(tree) + 1:]
    place = next((d for d in ("Psx2/bWare", "Psx2/bSound") if rel.startswith(d + "/src/")), "Psx2")
    cwd = os.path.join(tree, *place.split("/"))
    out = [roots[0]]
    for d in roots[1:]:
        out.append(os.path.relpath(d, cwd).replace("\\", "/").replace("../bWare/", "../bware/"))
    return cwd, out


def header_files():
    """Every header of the tree (not the ones of src/lib and src/iop, which come with their sources)."""
    out = []
    for folder, dirs, names in os.walk(SRC_ROOT):
        if os.path.abspath(folder) == os.path.abspath(SRC_ROOT):
            dirs[:] = [d for d in dirs if d in SOURCE_DIRS]
        out += [os.path.join(folder, n) for n in names if n.lower().endswith((".h", ".hpp"))]
    return sorted(out)


def find_source(path):
    """A source by its path, or, when there is no such file, by its name anywhere in src/ (names are unique there)."""
    if os.path.exists(path):
        return path
    name = os.path.basename(path).lower()
    for folder, dirs, names in os.walk(SRC_ROOT):
        if os.path.abspath(folder) == os.path.abspath(SRC_ROOT):
            dirs[:] = [d for d in dirs if d in SOURCE_DIRS + ("lib", "iop")]
        for n in names:
            if n.lower() == name:
                return os.path.join(folder, n)
    return path


def compile_key(src, flags):
    digest = hashlib.sha256()
    stat = os.stat(CC)
    digest.update(("%d %d\0" % (stat.st_size, stat.st_mtime_ns)).encode())
    digest.update(" ".join(flags).encode() + b"\0")
    search = include_roots(src) + STD_INCLUDES
    _source_digest(src, search, set(), digest)
    return digest.hexdigest()


class _MemoryStatus(ctypes.Structure):
    _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [
        (n, ctypes.c_ulonglong) for n in ("total", "free", "commit_total", "commit_free", "virtual", "virtual_free", "extended")]


def wait_for_memory(least_gb=2.0, patience=3600):
    """Hold a new compiler back while the computer has little memory to give (other builds, the game): a scan that takes the
    last of it fails itself and stops everything else. Commit memory, not free RAM: that is what a new process is refused."""
    if os.name != "nt":
        return
    status = _MemoryStatus()
    status.length = ctypes.sizeof(status)
    waited = 0
    while ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)) and status.commit_free < least_gb * 2**30:
        if waited >= patience:
            raise MemoryError("less than %.1f GB of commit memory for %d s" % (least_gb, patience))
        time.sleep(2)
        waited += 2


OUT_OF_MEMORY = re.compile(r"[Cc]an ?not (re)?allocate|virtual memory exhausted|cannot exec|out of memory", re.I)


def _publish(source, target):
    """Copy so that a concurrent reader sees the old file or the whole new one."""
    temp = "%s.%d.%d.tmp" % (target, os.getpid(), threading.get_ident())
    shutil.copyfile(source, temp)
    os.replace(temp, target)


def compile_src(src, flags, out_o):
    # -I the source's own directory explicitly. This old GCC fails to derive it
    # from a path containing Windows separators, so a sibling header resolves
    # when invoked as src/x.cpp but not as src\x.cpp.
    inc = []
    src = os.path.abspath(src)
    out_o = os.path.abspath(out_o)
    cwd, roots = build_place(src, include_roots(src))
    for d in roots + STD_INCLUDES:
        inc += ["-I", d]

    cached = None
    if cache_enabled():
        key = compile_key(src, flags)
        cached = os.path.join(CACHE_DIR, key[:2], key)
        if os.path.exists(cached + ".err"):
            with open(cached + ".err", encoding="utf-8") as handle:
                return False, handle.read()
        if os.path.exists(cached + ".o"):
            with open(cached + ".txt", encoding="utf-8") as handle:
                stderr = handle.read()
            shutil.copyfile(cached + ".o", out_o)
            return True, stderr

    wait_for_memory()
    # "@cc=<name>" in front of the flags: a Linux ee-gcc from src/toolchain/compilers, run in WSL (src/tools/wslcc.py;
    # SPP2A380's own 2.9-ee-990721). The name is part of the flags, so it is part of the cache key too.
    import wslcc
    wsl_cc, rest = wslcc.split(flags)
    wsl_as, rest_as = wslcc.split_asm(flags)
    if wsl_cc:
        ok, stderr = wslcc.compile_src(wsl_cc, src, rest, out_o, STD_INCLUDES)
    elif wsl_as:
        # "@as=<name>": this cc1 to a .s, then that assembler in WSL (wslcc.assemble).
        s_path = out_o + ".s"
        r = subprocess.run([CC, "-S", "-EL"] + inc + rest_as + [src, "-o", s_path], capture_output=True, text=True, cwd=cwd)
        ok, stderr = r.returncode == 0, (r.stderr or "").strip()
        if ok:
            if os.path.exists(out_o):
                os.remove(out_o)
            ok, as_err = wslcc.assemble(wsl_as, s_path, rest_as, out_o)
            stderr = (stderr + "\n" + as_err).strip()
        if os.path.exists(s_path):
            os.remove(s_path)
    else:
        cmd = [CC, "-c", "-EL"] + inc + flags + [src, "-o", out_o]
        r = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd)
        ok, stderr = r.returncode == 0, (r.stderr or "").strip()

    # The machine ran out of memory, or the compiler was killed: says nothing about the source, never cached.
    if not ok and (not stderr or OUT_OF_MEMORY.search(stderr)):
        return ok, stderr or "compiler died without a message"

    if cached:
        os.makedirs(os.path.dirname(cached), exist_ok=True)
        temp = "%s.%d.%d.txt" % (cached, os.getpid(), threading.get_ident())
        with open(temp, "w", encoding="utf-8") as handle:
            handle.write(stderr)
        if ok:
            os.replace(temp, cached + ".txt")
            _publish(out_o, cached + ".o")
        else:
            os.replace(temp, cached + ".err")
    return ok, stderr


def compiled_funcs(obj):
    """name -> (bytes, offset_in_text)"""
    blob, secs = load_elf(obj)
    t = secs.get(".text")
    if not t:
        return {}
    text = blob[t["off"]:t["off"] + t["size"]]
    out = {}
    for nm, (val, size) in symbols(blob, secs).items():
        out[nm] = ((text[val:val + size] if size else text[val:]), val)
    return out


# Bits of a relocated word the linker leaves alone: they must match retail.
KEEP_BITS = {4: 0xfc000000,                                        # R_MIPS_26: the opcode
             5: 0xffff0000, 6: 0xffff0000, 7: 0xffff0000,          # HI16, LO16, GPREL16: opcode and registers
             8: 0xffff0000, 10: 0xffff0000}                        # LITERAL, PC16


class RelocOffset(int):
    """Offset of a relocated word that remembers which of its bits are fixed (KEEP_BITS)."""
    keep = 0


def relocs(obj, func_off, size):
    """Offsets inside a function that carry a relocation.

    A call to a not-yet-written function assembles as `jal 0` plus a reloc, so
    comparing it raw would report a mismatch for every caller until the whole
    module exists. Masking relocated words lets a function be declared matched
    on its own merits. Only the bits the linker writes are masked: until
    2026-12-22 the whole word was, and 14 functions with other registers in
    their address words passed for matches.
    """
    blob, secs = load_elf(obj)
    out = set()
    for name, s in secs.items():
        # Only relocations that patch .text. Offsets in .rel.rodata /
        # .rel.data / .rel.debug are relative to THOSE sections; comparing
        # them against a .text range masked real code words at random
        # (found 2026-10-23: commandName and DumpVifPacket "matched" wrong).
        if name not in (".rel.text", ".rela.text"):
            continue
        es = s["entsize"] or 8
        for i in range(s["size"] // es):
            r_off, r_info = struct.unpack_from("<II", blob, s["off"] + i * es)
            if func_off <= r_off < func_off + size:
                off = RelocOffset(r_off - func_off)
                off.keep = KEEP_BITS.get(r_info & 0xff, 0)
                if off in out:      # two relocations on one word: only what both leave alone
                    old = next(o for o in out if o == off)
                    off.keep &= old.keep
                    out.discard(old)
                out.add(off)
    return out


def diff_words(a, b, skip=frozenset()):
    n = max(len(a), len(b)) // 4
    rows = []
    keep = {int(o): getattr(o, "keep", 0) for o in skip}
    for i in range(n):
        off = i * 4
        wa = struct.unpack_from("<I", a, off)[0] if off + 4 <= len(a) else None
        wb = struct.unpack_from("<I", b, off)[0] if off + 4 <= len(b) else None
        if off in keep and (wa is None or wb is None or not (wa ^ wb) & keep[off]):
            continue
        if wa != wb:
            rows.append((off,
                         f"{wa:08x}" if wa is not None else "----",
                         f"{wb:08x}" if wb is not None else "----"))
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source")
    ap.add_argument("--func", action="append", default=[])
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--flags", help="fixed flag string; skips the sweep")
    ap.add_argument("--show-diff", type=int, default=6)
    ap.add_argument("--sweep", action="store_true",
                    help="try each set in FLAG_SETS (the -G variants this "
                         "build actually uses) instead of one fixed --flags "
                         "string or the full 160-combination search")
    args = ap.parse_args()
    args.source = find_source(args.source)

    if not os.path.exists(CC):
        print("compiler not found:", CC, file=sys.stderr)
        sys.exit(1)

    orig = original_bytes()
    # On this disk, not in %TEMP% (C: is small), and gone when the program ends: it used to stay for good.
    scratch = os.path.join(CACHE_DIR, "tmp")
    os.makedirs(scratch, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="matchfn_", dir=scratch)
    atexit.register(shutil.rmtree, tmp, ignore_errors=True)

    if args.sweep:
        combos = [f.split() for f in FLAG_SETS]
    else:
        combos = ([args.flags.split()] if args.flags else
                  [[o, g] + e for o, g, e in itertools.product(OPT, GPS, EXTRA)])

    print(f"source: {args.source}")
    print(f"flag combinations to try: {len(combos)}\n")

    best = None
    first_error = None
    for idx, flags in enumerate(combos):
        obj = os.path.join(tmp, f"t{idx}.o")
        ok, err = compile_src(args.source, flags, obj)
        if not ok:
            # a source using the VU0 constraint "j" compiles under the last set only
            first_error = first_error or (flags, err)
            continue
        got = compiled_funcs(obj)
        targets = args.func or [k for k in got if k in orig]
        if not targets:
            continue
        res = []
        for fn in targets:
            if fn not in orig:
                res.append((fn, "no reference", 0, 0))
                continue
            a, aoff = got.get(fn, (b"", 0))
            b = orig[fn]
            skip = relocs(obj, aoff, len(b))
            d = diff_words(a, b, skip)
            if not d and len(a) == len(b):
                tag = "MATCH" if not skip else "MATCH*"
                res.append((fn, tag, 0, len(b) // 4))
            else:
                res.append((fn, "differ", len(d), len(b) // 4))
        nmatch = sum(1 for _, s, _, _ in res if s.startswith("MATCH"))
        score = (nmatch, -sum(d for _, s, d, _ in res if s == "differ"))
        if best is None or score > best[0]:
            best = (score, flags, res, obj)
        if nmatch == len(res):
            print(f"ALL MATCH with: {' '.join(flags)}")
            for fn, s, d, w in res:
                print(f"   {s:8s} {w:4d} words  {fn}")
            return

    if best is None and first_error:
        print("compile failed with", " ".join(first_error[0]))
        print(first_error[1][:1200])
        sys.exit(2)
    score, flags, res, obj = best
    print(f"best flags: {' '.join(flags)}   matched {score[0]}/{len(res)}\n")
    for fn, s, d, w in sorted(res, key=lambda x: x[2]):
        print(f"   {s:8s} diff={d:3d}/{w:<4d} words  {fn}")

    got = compiled_funcs(obj)
    for fn, s, d, w in res:
        if s == "differ" and args.show_diff:
            print(f"\n--- {fn}: first {args.show_diff} differing words "
                  f"(mine vs original) ---")
            mineb, moff = got.get(fn, (b"", 0))
            for off, mine, want in diff_words(
                    mineb, orig[fn], relocs(obj, moff, len(orig[fn])))[:args.show_diff]:
                print(f"   +{off:04x}   {mine}   {want}")


if __name__ == "__main__":
    main()
