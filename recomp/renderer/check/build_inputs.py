"""What the program was really made of: asked of the build itself, not of the text of its files. The build runs it with the gate.

  python build_inputs.py --source DIR --build DIR
  python build_inputs.py --self-test

  - every file that a compile step took in, by the compiler's own list, is one that no_ps2.py reads, or was made by this build, or belongs to
    the compiler, to Windows or to Vulkan's headers;
  - every other step takes in only files of the source folder and things that this build made;
  - the linker gets only what this build compiled, and the system's libraries by name;
  - nothing is done to a program after it is linked.
"""
import argparse
import os
import re
import struct
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import no_ps2  # noqa: E402

SYSTEM_LIBRARIES = set("""kernel32 user32 gdi32 winspool shell32 ole32 oleaut32 uuid comdlg32 advapi32 oldnames dinput8 dxguid winmm
    d3d11 dxgi
    vulkan android log dl m atomic""".split())
NOT_OF_THE_PROGRAM = {"RERUN_CMAKE", "VERIFY_GLOBS", "CLEAN", "HELP"}
HEADER = b"# ninjadeps\n"


# ---- what the build wrote down -------------------------------------------------------------------------------------------------------

def read_taken(log):
    """{made file: [files it was made from]}, from ninja's list of what the compilers said."""
    if not log.startswith(HEADER) or struct.unpack_from("<i", log, len(HEADER))[0] != 4:
        raise ValueError("ninja's list of dependencies is of another kind")
    paths, taken, at = [], {}, len(HEADER) + 4
    while at + 4 <= len(log):
        size, = struct.unpack_from("<I", log, at)
        at += 4
        is_list, size = size >> 31, size & 0x7fffffff
        record = log[at:at + size]
        if len(record) < size:
            break                                                       # it is being written
        at += size
        if is_list:
            numbers = struct.unpack(f"<{size // 4}i", record)
            taken[numbers[0]] = numbers[3:]                             # 1, 2: a time
        else:
            paths.append(record[:-4].rstrip(b"\0").decode("utf-8"))     # after it a check number
    return {paths[made]: [paths[n] for n in numbers] for made, numbers in taken.items()}


def words_of(line):
    """The file names of a line of a build file: `$ ` is a blank, `$:` a colon."""
    return [re.sub(r"\$(.)", r"\1", w) for w in re.findall(r"(?:\$.|[^\s$])+", line)]


class Step:
    def __init__(self, made, rule, inputs, values):
        self.made, self.rule, self.inputs, self.values = made, rule, inputs, values


def read_steps(text):
    steps = []
    text = re.sub(r"\$\r?\n[ \t]*", "", text)
    for m in re.finditer(r"^build ((?:\$.|[^:$\n])+):[ ]*(\S+)([^\n]*)\n((?:[ ]+[^\n]*\n)*)", text, re.M):
        made = [w for w in words_of(m.group(1).replace("${cmake_ninja_workdir}", "")) if w != "|"]
        inputs = [w for w in words_of(m.group(3).split("||")[0]) if w != "|"]
        values = dict(re.findall(r"^[ ]+(\w+) = ([^\n]*)", m.group(4), re.M))
        steps.append(Step(made, m.group(2), inputs, values))
    return steps


# ---- the questions ---------------------------------------------------------------------------------------------------------------------

class Places:
    """Whose a file is. `read`: the files of the source folder that the gate reads."""

    def __init__(self, source, build, read, system):
        self.source, self.build = self.full(source), self.full(build)
        self.read = {self.full(os.path.join(source, p)) for p in read}
        self.system = [self.full(s) for s in system]

    @staticmethod
    def full(path):
        return os.path.normcase(os.path.realpath(path))

    def of(self, path):
        whole = self.full(os.path.join(self.build, path))
        if whole.startswith(self.build + os.sep):
            return "build"
        if whole in self.read:
            return "source"
        if any(whole.startswith(s + os.sep) for s in self.system):
            return "system"
        return None


def faults_of(steps, taken, places):
    made_here = {places.full(os.path.join(places.build, m)) for s in steps for m in s.made if s.rule != "phony"}
    compiled = {m for s in steps if "_COMPILER_" in s.rule or "STATIC_LIBRARY_LINKER" in s.rule for m in s.made}
    for step in steps:
        if step.rule in NOT_OF_THE_PROGRAM or step.rule == "phony":
            continue
        name = step.made[0]
        for path in step.inputs:
            if places.of(path) != "source" and places.full(os.path.join(places.build, path)) not in made_here:
                yield f"{name} is made from {path}"
        if "_LINKER_" in step.rule:
            for path in step.inputs:
                if path not in compiled:
                    yield f"{name} is linked with {path}, which no compiler of this build made"
            words = words_of(" ".join(step.values.get(k, "") for k in ("LINK_LIBRARIES", "LINK_FLAGS", "LINK_PATH", "FLAGS", "ARCH_FLAGS")))
            for word in words:
                library = re.fullmatch(r"-l(\w+?)(\.lib)?", word)
                if library and library.group(1).lower() in SYSTEM_LIBRARIES or word in step.inputs:
                    continue
                if library or re.search(r"(?i)\.(lib|obj|o|a|res|def|rsp)\b|^-L|libpath|wholearchive|defaultlib", word):
                    yield f"{name} is linked with {word}"
            if any(step.values.get(k, "cd .") not in ("cd .", ":") for k in ("PRE_LINK", "POST_BUILD")):
                yield f"{name}: something is done before or after it is linked"
        elif "CXX_COMPILER_" in step.rule or "C_COMPILER_" in step.rule and "RC_" not in step.rule or "DEP_FILE" in step.values and "RC_" not in step.rule:
            files = next((taken[m] for m in step.made if m in taken), None)
            if files is None:
                yield f"{name}: the compiler's list of its files is missing"
                continue
            for path in files:
                whose = places.of(path)
                if whose is None or whose == "build" and places.full(os.path.join(places.build, path)) not in made_here and "/generated/" not in path.replace("\\", "/"):
                    yield f"{name} takes in {path}"
    # the shaders' lists: steps of another kind that have one
    of_steps = {m for s in steps for m in s.made}
    for name, files in taken.items():
        if name in of_steps and name not in compiled:
            for path in files:
                if places.of(path) != "source":
                    yield f"{name} takes in {path}"


def settings_of(build):
    with open(os.path.join(build, "CMakeCache.txt"), encoding="utf-8") as f:
        return dict(re.findall(r"^(\w+):\w+=(.*)$", f.read(), re.M))


def system_folders(settings):
    if "CMAKE_TOOLCHAIN_FILE" in settings:                              # Android: <kit>/build/cmake/android.toolchain.cmake
        compiler = os.path.dirname(os.path.dirname(os.path.dirname(settings["CMAKE_TOOLCHAIN_FILE"]))) + "/toolchains/llvm"
    else:
        compiler = os.path.dirname(os.path.dirname(settings["CMAKE_CXX_COMPILER"]))
    vulkan = settings.get("SPEED2_VULKAN_HEADERS")
    return [compiler, "C:/Program Files/Microsoft Visual Studio", "C:/Program Files (x86)/Microsoft Visual Studio",
            "C:/Program Files (x86)/Windows Kits"] + ([vulkan + "/vulkan", vulkan + "/vk_video"] if vulkan else [])


# ---- the self-test ------------------------------------------------------------------------------------------------------------------

def made_up_log(lists):
    numbers, out = {}, HEADER + struct.pack("<i", 4)

    def number(path):
        nonlocal out
        if path not in numbers:
            numbers[path] = len(numbers)
            name = path.encode()
            name += bytes(-len(name) % 4)
            out += struct.pack("<I", len(name) + 4) + name + struct.pack("<I", ~numbers[path] & 0xffffffff)
        return numbers[path]

    for made, files in lists:
        ids = [number(made), 0, 0] + [number(f) for f in files]
        out += struct.pack("<I", 4 * len(ids) | 1 << 31) + struct.pack(f"<{len(ids)}i", *ids)
    return out


MADE_UP_STEPS = """
build one.dir/a.cpp.obj: CXX_COMPILER__one_unscanned_Release D$:/x/source/a.cpp || order
  DEP_FILE = one.dir/a.cpp.obj.d
  FLAGS = -O2
build generated/s.frag.inc | ${cmake_ninja_workdir}generated/s.frag.inc: CUSTOM_COMMAND D$:/x/source/s.frag
  COMMAND = glslc
build one.lib: CXX_STATIC_LIBRARY_LINKER__one_Release one.dir/a.cpp.obj
  LANGUAGE_COMPILE_FLAGS = -O2
build p.exe: CXX_EXECUTABLE_LINKER__p_Release one.dir/a.cpp.obj | one.lib || one.lib
  LINK_LIBRARIES = one.lib -luser32.lib -lkernel32
  POST_BUILD = cd .
build all: phony p.exe D$:/elsewhere/anything
"""


def self_test():
    wrong, tried = [], 0
    places = Places("D:/x/source", "D:/x/build", ["a.cpp", "a.h", "s.frag", "s.glsl"], ["C:/llvm"])
    lists = [("one.dir/a.cpp.obj", ["D:/x/source/a.cpp", "D:/x/source/old.h"]),
             ("one.dir/a.cpp.obj", ["D:/x/source/a.cpp", "D:/x/source/a.h", "C:/llvm/include/vector", "D:/x/build/generated/s.frag.inc"]),
             ("generated/s.frag.inc", ["D:/x/source/s.frag", "D:/x/source/s.glsl"]),
             ("gone.dir/b.cpp.obj", ["D:/old/b.cpp"])]

    def faults(steps=MADE_UP_STEPS, more=()):
        return list(faults_of(read_steps(steps), read_taken(made_up_log(lists + list(more))), places))

    def want(holds, what):
        nonlocal tried
        tried += 1
        if not holds:
            wrong.append(what)

    want(not faults(), f"an innocent build: {faults()}")
    planted = {
        "a header from outside": dict(more=[("one.dir/a.cpp.obj", ["D:/x/source/a.cpp", "D:/old/src/nfs.h"])]),
        "a header that the gate does not read": dict(more=[("one.dir/a.cpp.obj", ["D:/x/source/a.cpp", "D:/x/source/a.tpp"])]),
        "a shader's part from outside": dict(more=[("generated/s.frag.inc", ["D:/x/source/s.frag", "D:/old/s.glsl"])]),
        "a source file from outside": dict(steps=MADE_UP_STEPS.replace("D$:/x/source/a.cpp", "D$:/old/a.cpp")),
        "a source file through the folder above": dict(steps=MADE_UP_STEPS.replace("D$:/x/source/a.cpp", "D$:/x/source/../../old/a.cpp")),
        "a step that takes a file from outside": dict(steps=MADE_UP_STEPS.replace("D$:/x/source/s.frag", "D$:/old/s.bin")),
        "a library by its path": dict(steps=MADE_UP_STEPS.replace("-luser32.lib", "D$:/old/runtime.lib")),
        "a library by its name": dict(steps=MADE_UP_STEPS.replace("-luser32.lib", "-lruntime")),
        "a folder of libraries": dict(steps=MADE_UP_STEPS.replace("-luser32.lib", "-LD$:/old")),
        "an object of another step": dict(steps=MADE_UP_STEPS.replace("Release one.dir/a.cpp.obj |", "Release one.dir/a.cpp.obj generated/s.frag.inc |")),
        "a step after the linker": dict(steps=MADE_UP_STEPS.replace("POST_BUILD = cd .", "POST_BUILD = patch p.exe")),
        "no list of a compile step": dict(steps=MADE_UP_STEPS.replace("one.dir/a.cpp.obj", "one.dir/new.cpp.obj")),
    }
    for what, change in planted.items():
        want(faults(**change), f"not found: {what}")
    return wrong, tried


# ---- the run ------------------------------------------------------------------------------------------------------------------------

def of_the_game(step):
    """The game (game/) is made of the recompiled program too, and its saves' manager has nothing of the renderer: the gate is about the renderer
    and its libraries."""
    name = step.made[0].replace("\\", "/").replace("$:", ":")
    return name.startswith("game/") or re.search(r"(^|/)(speed|speed_pgo|savestransfer)\.(exe|pdb|map)$", name) is not None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source")
    parser.add_argument("--build")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--quiet", action="store_true", help="say something only if the self-test fails")
    asked = parser.parse_args()
    if not asked.self_test and not (asked.source and asked.build):
        parser.error("--source and --build, or --self-test")
    failed = False
    if asked.self_test:
        wrong, tried = self_test()
        for w in wrong:
            print("build inputs self-test:", w)
        failed = bool(wrong)
        if not asked.quiet or wrong:
            print(f"build inputs self-test: {tried} planted or innocent things, {len(wrong)} judged wrong")
    if asked.source and asked.build:
        with open(os.path.join(asked.build, "build.ninja"), encoding="utf-8") as f:
            steps = read_steps(f.read())
        # A step that never ran made nothing: for Android the tests are not built.
        steps = [s for s in steps if s.rule == "phony" or any(os.path.exists(os.path.join(asked.build, m)) for m in s.made)]
        with open(os.path.join(asked.build, ".ninja_deps"), "rb") as f:
            taken = {made: files for made, files in read_taken(f.read()).items() if not made.replace("\\", "/").startswith("game/")}
        steps = [s for s in steps if s.rule == "phony" or not of_the_game(s)]
        places = Places(asked.source, asked.build, no_ps2.read_tree(asked.source)[0], system_folders(settings_of(asked.build)))
        faults = sorted(set(faults_of(steps, taken, places)))
        for fault in faults:
            print("gate: build:", fault)
        files = {f for s in steps for m in s.made for f in taken.get(m, ())}
        print(f"gate: {len(steps)} steps of the build took in {len(files)} files, {len(faults)} from outside")
        failed = failed or bool(faults) or not files
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
