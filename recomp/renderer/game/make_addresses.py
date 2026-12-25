"""Writes addresses.h: where the game's functions and variables lie, from the decomp's table (src/reference/retail/symbols.json).

  python make_addresses.py        the names are in addresses.txt, a line each: <symbol> [<name in the header>]
"""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))


def main():
    table = json.load(open(os.path.join(PROJECT, "src", "reference", "retail", "symbols.json"), encoding="utf-8"))
    places = {}
    for s in table["symbols"]:
        if s.get("addr"):
            places.setdefault(s["name"], (s["addr"], s.get("kind") == "func"))
    lines, missing = {True: [], False: []}, []
    for line in open(os.path.join(HERE, "addresses.txt"), encoding="utf-8"):
        words = line.split("#")[0].split()
        if not words:
            continue
        symbol = words[0]
        name = words[1] if len(words) > 1 else re.sub(r"__.*$", "", symbol)
        if symbol not in places:
            missing.append(symbol)
            continue
        address, is_function = places[symbol]
        lines[is_function].append(f"inline constexpr u32 {name} = {address:#x};")
    if missing:
        sys.exit("not in the table: " + ", ".join(missing))
    text = ("// Made by make_addresses.py from addresses.txt: do not edit.\n#pragma once\n#include \"ps2.h\"\n\n"
            f"inline constexpr u32 kGp = {table['retail_gp']:#x};\n\nnamespace fn {{\n" + "\n".join(lines[True]) +
            "\n}\nnamespace var {\n" + "\n".join(lines[False]) + "\n}\n")
    open(os.path.join(HERE, "addresses.h"), "w", encoding="utf-8", newline="\n").write(text)


main()
