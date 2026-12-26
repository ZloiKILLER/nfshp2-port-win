"""Fails if our code calls the game at an address where none of its functions begins: such a call ends the game ("indirect call to non-function"),
and only when it comes to it.

  python tools/recomp/check_calls.py [--code FOLDER]          FOLDER: the generated code, work/recomp/gen_nr2

Read are recomp/runtime and recomp/renderer/game: the addresses in pc_call(0x... and ps2_call(c, 0x..., and those of the names used there (const u32 Name = 0x...).
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CALL = re.compile(r"\b(?:pc_call\(|ps2_call\(\s*\w+\s*,)\s*([^,)]+)")
ADDRESS = re.compile(r"\b0x[0-9a-fA-F]+\b")
NAME = re.compile(r"\b[A-Za-z_]\w*\b(?!\s*\()")
NAMED = re.compile(r"\b([A-Za-z_]\w*)\s*=\s*(0x[0-9a-fA-F]+)\s*[,;]")


def functions(folder):
    """Where the game's functions begin, by the table that a call goes through."""
    with open(os.path.join(folder, "functable.cpp"), encoding="utf-8") as f:
        return {int(a, 16) for a in re.findall(r"^\s*\{(0x[0-9a-f]+), F_", f.read(), re.M)}


def called(text):
    """[(line, what is written there, the address)] of a source."""
    code = re.sub(r"//[^\n]*", "", text)
    named = {}
    for name, at in NAMED.findall(code):
        if int(at, 16) >= 0x100000:                                     # (less is a number, not a place in the game)
            named.setdefault(name, set()).add(int(at, 16))
    found = []
    for call in CALL.finditer(code):
        line, what = code.count("\n", 0, call.start()) + 1, call.group(1).strip()
        found += [(line, what, int(a, 16)) for a in ADDRESS.findall(what)]
        found += [(line, f"{n} = {at:#x}", at) for n in NAME.findall(what) for at in sorted(named.get(n, ()))]
    return found


def main():
    folder = sys.argv[sys.argv.index("--code") + 1] if "--code" in sys.argv else os.path.join(ROOT, "work", "recomp", "gen_nr2")
    begins = functions(folder)
    files = sorted(glob.glob(f"{ROOT}/recomp/runtime/*.cpp") + glob.glob(f"{ROOT}/recomp/renderer/game/*.cpp"))
    calls = wrong = 0
    for path in files:
        with open(path, encoding="utf-8", errors="replace") as f:
            for line, what, at in called(f.read()):
                calls += 1
                if at not in begins:
                    wrong += 1
                    print(f"{os.path.relpath(path, ROOT)}:{line}: no function of the game begins at {at:#x} ({what})")
    if len(begins) < 1000 or calls < 100:
        sys.exit(f"check_calls: too little to go by, {len(begins)} functions and {calls} calls")
    if wrong:
        sys.exit(1)
    print(f"check_calls: {calls} calls of the game's functions, every address is one's beginning")


if __name__ == "__main__":
    main()
