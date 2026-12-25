"""Builds the game and its renderer, or a part of them.

  python build.py                     everything, the tests, the gate; the game goes into recompwin/, the viewer stays in the build folder
  python build.py render              one library, its test (built and run) and the gate over its folder
  python build.py import_car app      several
  python build.py --game              the game alone: recompwin/speed.exe (game/README.md)
  python build.py --count             the game that counts what it runs: recompwin/speed_pgo.exe, for new counts in recomp/pgo/
  python build.py --android           the libraries for arm64 Android (there is no window and no program for it yet)
  python build.py --no-tests          everything but the tests

The build folder is work/recomp2/build, for Android work/recomp2/build_android, for the counting game work/recomp2/build_count.
"""
import glob
import os
import re
import shutil
import subprocess
import sys

SOURCE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(os.path.dirname(SOURCE))


def newest(pattern):
    """The path with the highest version in it, or none."""
    return max(glob.glob(pattern), key=lambda p: [int(n) for n in re.findall(r"\d+", p)], default="").replace("\\", "/")


def program(name, *places):
    """A tool: in one of the places it is usually installed to, else by PATH."""
    for place in places:
        if place and os.path.exists(f"{place}/{name}.exe"):
            return f"{place}/{name}.exe".replace("\\", "/")
    found = shutil.which(name)
    if not found:
        sys.exit(f"{name} is not found: install it or put it on PATH")
    return found.replace("\\", "/")


VULKAN = os.environ.get("VULKAN_SDK", "").replace("\\", "/").rstrip("/") or newest("C:/VulkanSDK/*")       # headers, glslc, spirv-cross
WINDOWS_KIT = newest("C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64")                               # fxc
NDK = (os.environ.get("ANDROID_NDK_HOME", "").replace("\\", "/") or newest("D:/Android_SDK/ndk/*")        # for --android alone
       or newest(os.path.expandvars("%LOCALAPPDATA%/Android/Sdk/ndk/*")))
JOBS = "6"
LIBRARIES = {
    "core": "core", "world": "world", "import_common": "import/common", "import_world": "import/world", "import_car": "import/car",
    "import_screens": "import/screens", "import_sound": "import/sound", "render": "render", "audio": "audio", "platform": "platform", "app": "app",
}


def run(*command, cwd=None):
    code = subprocess.call(command, cwd=cwd)
    if code:
        sys.exit(code)


def configure(folder, android, count, cmake, ninja):
    glslc = program("glslc", f"{VULKAN}/Bin")
    headers = f"{VULKAN or os.path.dirname(os.path.dirname(glslc))}/Include"
    words = [cmake, "--fresh", "-S", SOURCE, "-B", folder, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={ninja}", "-DCMAKE_BUILD_TYPE=Release",
             f"-DSPEED2_VULKAN_HEADERS={headers}", f"-DGLSLC={glslc}",
             f"-DSPEED2_DATA={PROJECT}/recompwin/data".replace("\\", "/"), f"-DSPEED2_COUNT={'ON' if count else 'OFF'}"]
    if android:
        words += [f"-DCMAKE_TOOLCHAIN_FILE={NDK}/build/cmake/android.toolchain.cmake", "-DANDROID_ABI=arm64-v8a", "-DANDROID_PLATFORM=android-29",
                  "-DANDROID_STL=c++_static"]
    else:
        llvm = [f"-D{word}={program(name, 'C:/Program Files/LLVM/bin')}" for word, name in
                (("CMAKE_C_COMPILER", "clang"), ("CMAKE_CXX_COMPILER", "clang++"), ("CMAKE_RC_COMPILER", "llvm-rc"))]
        words += llvm + ["-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded", f"-DSPIRV_CROSS={program('spirv-cross', f'{VULKAN}/Bin')}", f"-DFXC={program('fxc', WINDOWS_KIT)}"]
    run(*words, "--log-level=WARNING")


def configured(folder, android):
    """Whether the folder was made ready for this source, where it lies now."""
    if not os.path.exists(folder + "/build.ninja") or not os.path.exists(folder + "/CMakeCache.txt"):
        return False
    with open(folder + "/CMakeCache.txt", encoding="utf-8") as f:
        cache = f.read()
    home = re.search(r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$", cache, re.M)
    return bool(home) and os.path.normcase(os.path.normpath(home.group(1))) == os.path.normcase(SOURCE) and (android or "FXC:" in cache)


def main():
    parts = [w for w in sys.argv[1:] if not w.startswith("--")]
    switches = {w for w in sys.argv[1:] if w.startswith("--")}
    if switches - {"--android", "--no-tests", "--game", "--count"} or any(p not in LIBRARIES for p in parts):
        sys.exit(__doc__ + f"\nlibraries: {' '.join(LIBRARIES)}")
    android = "--android" in switches
    count = "--count" in switches
    folder = os.path.join(PROJECT, "work", "recomp2", "build_android" if android else "build_count" if count else "build").replace("\\", "/")
    os.makedirs(folder, exist_ok=True)
    cmake = program("cmake", "C:/Program Files/CMake/bin")
    ninja = program("ninja", newest(os.path.expandvars("%LOCALAPPDATA%/Microsoft/WinGet/Packages/Ninja-build.Ninja_*")))
    if not configured(folder, android):
        configure(folder, android, count, cmake, ninja)
    ninja = [ninja, "-C", folder, "-j", JOBS, "--quiet"]
    if android:
        run(*ninja, *(parts or LIBRARIES))
        if not parts:
            run(sys.executable, "-I", os.path.join(SOURCE, "check", "build_inputs.py"), "--source", SOURCE, "--build", folder)
        print("built for arm64")
    elif "--game" in switches or count:
        run(*ninja, "speed")
    elif not parts:
        run(*ninja, "all", "speed")                     # the game is not in "all"
        if "--no-tests" not in switches:
            run(program("ctest", os.path.dirname(cmake)), "--test-dir", folder, "--output-on-failure", "-j", JOBS)
    else:
        for part in parts:
            has_test = os.path.isdir(os.path.join(SOURCE, LIBRARIES[part], "test"))
            run(*ninja, part, *([f"test_{part}"] if has_test else []))
            if has_test and "--no-tests" not in switches:
                run(f"{folder}/test_{part}.exe")
            run(sys.executable, "-I", os.path.join(SOURCE, "check", "no_ps2.py"), "--source", SOURCE, "--folder", LIBRARIES[part])


if __name__ == "__main__":
    main()
