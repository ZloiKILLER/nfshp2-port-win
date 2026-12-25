"""The shaders for render/d3d11: the same GLSL as Vulkan's, made into Direct3D 11's own code for every pipe of render/pipes.inc.

  python direct3d_shaders.py --shaders <render/shaders> --pipes <render/pipes.inc> --out <header> --depfile <file> --cache <folder>
                             --glslc <exe> --spirv-cross <exe> --fxc <exe>

glslc -> SPIR-V, spirv-cross -> HLSL, fxc -> DXBC. All of them with PAGES (textures.glsl); meshes and compute shaders with MERGED
(mesh_words.glsl). What is changed on the way:
  - where things are bound. Direct3D 11 has flat rows of slots instead of sets:
      pictures of the texture table          t0-t11, s0-s11
      the set a pipe sees, binding b         t(16+b); its samplers s(12 + b % 4); its uniform block b1; what is written u by WRITTEN below
      a merged mesh's vertices and records   t40, t41
      constants                              b0;  the first instance, where a shader asks for the instance's number: b2
  - a fragment shader takes in exactly the structure its vertex shader gives: the two are joined by registers, and fxc packs a
    structure with fewer members differently. So it is compiled once for each vertex shader it is used with.
  - the fragment shader's constants 0 and 1 are fixed for each pipe: Direct3D 11 has none of its own.
"""
import argparse
import concurrent.futures
import hashlib
import os
import re
import subprocess
import sys
import tempfile

WRITTEN = {"cull": {6: 0, 8: 1, 9: 2, 10: 3, 13: 4, 15: 5, 16: 6, 5: 7}, "image": {2: 0}, "skin": {3: 0}, "gather": {2: 0}}
VERSION = "2"                           # of this script's changes: a new one makes everything anew
MEMBER = re.compile(r"^\s*((?:\w+\s+)*?)(\w+)\s+(\w+)(\[\d+\])?\s*:\s*(\w+)\s*;\s*$")


def fail(text):
    sys.exit("direct3d_shaders.py: " + text)


def run(name, *command):
    done = subprocess.run(command, capture_output=True, text=True)
    if done.returncode:
        fail(f"{name}: {os.path.basename(command[0])} failed\n{done.stdout}{done.stderr}")
    return done.stdout


def pipes(path):
    graphics, compute = [], []
    for line in open(path, encoding="utf-8"):
        found = re.match(r"(COMPUTE_)?PIPE\((.*)\)\s*$", line)
        if not found:
            continue
        name = re.search(r'"[^"]*"', found.group(2)).group(0)
        parts = [p.strip() for p in found.group(2).replace(name, "name").split(",")]
        if found.group(1):
            compute.append((parts[0], parts[2], parts[3]))
        else:
            if len(parts) != 14:
                fail(f"{path}: {parts[0]} has {len(parts)} parts")
            graphics.append({"id": parts[0], "vert": parts[2], "frag": parts[3], "vertices": parts[4], "choices": (int(parts[9]), int(parts[10])), "sees": parts[13]})
    return graphics, compute


class Maker:
    def __init__(self, a):
        self.a = a
        self.read = set()

    def hlsl(self, shader, sees, defines):
        """shader: lit_vert. Its HLSL with the slots settled."""
        file = re.sub(r"_(vert|frag|comp)$", r".\1", shader)
        path = os.path.join(self.a.shaders, file)
        with tempfile.TemporaryDirectory() as folder:
            spv, dep = os.path.join(folder, "s.spv"), os.path.join(folder, "s.d")
            run(shader, self.a.glslc, "--target-env=vulkan1.1", "-O", "-Werror", "-I", self.a.shaders, *["-D" + d for d in defines], "-MD", "-MF", dep, "-o", spv, path)
            used = open(dep, encoding="utf-8").read().replace("\\\n", " ").split(": ", 1)[1]
            self.read.update(f.replace("\\ ", " ") for f in re.split(r"(?<!\\)\s+", used.strip()))
            text = run(shader, self.a.spirv_cross, "--hlsl", "--shader-model", "51", "--flip-vert-y", spv)

        paged = sees in ("view", "cast", "quads")
        slots = set()

        def slot(m):
            kind, n, space = m.group(1), int(m.group(2)), int(m.group(3))
            if paged and space == 0:
                to = n
            elif space == 2:
                to = 40 + n
            elif space != (1 if paged else 0):
                fail(f"{shader}: set {space}")
            elif kind == "t":
                to = 16 + n
            elif kind == "s":
                to = 12 + n % 4
            elif kind == "b":
                to = 1
            elif n in WRITTEN.get(sees, {}):
                to = WRITTEN[sees][n]
            else:
                fail(f"{shader}: writes binding {n} of '{sees}', which is not in WRITTEN")
            if (kind, to) in slots:
                fail(f"{shader}: two things in {kind}{to}")
            slots.add((kind, to))
            if kind == "t" and space == (1 if paged else 0) and n in WRITTEN.get(sees, {}):
                fail(f"{shader}: only reads binding {n} of '{sees}', which is written elsewhere")
            return f"register({kind}{to})"

        text = re.sub(r"register\(([tsbu])(\d+), space(\d+)\)", slot, text)
        text = re.sub(r"^(cbuffer \w+)\s*$", r"\1 : register(b0)", text, flags=re.M)
        if ": SV_InstanceID;" in text:
            take = "gl_InstanceIndex = int(stage_input.gl_InstanceIndex);"
            if text.count(take) != 1:
                fail(f"{shader}: no '{take}'")
            text = "cbuffer FirstInstance : register(b2) { uint first_instance; };\n" + text.replace(take, take.replace("Index);", "Index + first_instance);"))
        return text

    @staticmethod
    def slots(text):
        """slots.h: ShaderSlots of what the text names, an array of pictures by its first ones."""
        masks = dict.fromkeys("tsbu", 0)
        for m in re.finditer(r"(?:\[(\d+)\])? : register\(([tsbu])(\d+)\)", text):
            masks[m.group(2)] |= ((1 << int(m.group(1) or 1)) - 1) << int(m.group(3))
        return f"{{{masks['t']:#x}, {masks['s']:#x}, {masks['b']:#x}, {masks['u']:#x}}}"

    @staticmethod
    def members(text, struct):
        m = re.search(r"^struct %s\n\{\n(.*?)^\};" % struct, text, re.M | re.S)
        return m, [MEMBER.match(line).groups() for line in m.group(1).splitlines() if line.strip()] if m else []

    def joined(self, name, frag, vert):
        """The fragment shader with its input in the shape of the vertex shader's output."""
        m, wanted = self.members(frag, "SPIRV_Cross_Input")
        if not m:
            return frag
        _, given = self.members(vert, "SPIRV_Cross_Output")
        by_semantic = {w[4]: w for w in wanted}
        lines, place = [], None
        for quals, kind, member, array, semantic in given:
            if semantic == "SV_Position":
                place = by_semantic.pop(semantic, None)
                continue
            if semantic in by_semantic:
                q, k, member, a, _ = by_semantic.pop(semantic)
                if (k, a, "nointerpolation" in q) != (kind, array, "nointerpolation" in quals):
                    fail(f"{name}: {semantic} is not the same in both shaders")
            else:
                member = "unused_" + member
            quals = " ".join(q for q in quals.split() if q != "precise")
            lines.append(f"    {quals + ' ' if quals else ''}{kind} {member}{array or ''} : {semantic};")
        if place:
            lines.append(f"    float4 {place[2]} : SV_Position;")           # last, as spirv-cross has it on the other side
        if by_semantic:
            fail(f"{name}: the vertex shader does not give {', '.join(by_semantic)}")
        return frag[:m.start(1)] + "\n".join(lines) + "\n" + frag[m.end(1):]

    def dxbc(self, name, text, target, choices=()):
        key = hashlib.sha256("\0".join([VERSION, self.a.fxc, target, repr(choices), text]).encode()).hexdigest()
        kept = os.path.join(self.a.cache, key + ".dxbc")
        if not os.path.exists(kept):
            with tempfile.TemporaryDirectory() as folder:
                source, made = os.path.join(folder, "s.hlsl"), os.path.join(folder, "s.dxbc")
                open(source, "w", encoding="utf-8").write(text)
                defines = [w for i, on in enumerate(choices) for w in ("/D", f"SPIRV_CROSS_CONSTANT_ID_{i}={'true' if on else 'false'}")]
                run(name, self.a.fxc, "/nologo", "/T", target, "/E", "main", "/O3", "/Qstrip_debug", *defines, "/Fo", made, source)
                code = open(made, "rb").read()
            part = f"{kept}.{os.getpid()}.{name}"
            open(part, "wb").write(code)
            os.replace(part, kept)
        return key, open(kept, "rb").read()


def main():
    p = argparse.ArgumentParser()
    for word in ("shaders", "pipes", "out", "depfile", "cache", "glslc", "spirv-cross", "fxc"):
        p.add_argument("--" + word, required=True)
    a = p.parse_args()
    os.makedirs(a.cache, exist_ok=True)
    maker = Maker(a)
    graphics, compute = pipes(a.pipes)
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        def once(function, wanted):
            wanted = list(dict.fromkeys(wanted))
            return dict(zip(wanted, pool.map(lambda w: function(*w), wanted)))

        def defines(g):
            return ("PAGES", "MERGED") if g["vertices"].startswith("mesh") else ("PAGES",)

        texts = once(maker.hlsl, [(g[k], g["sees"], defines(g)) for g in graphics for k in ("vert", "frag")] + [(s, sees, ("MERGED",)) for _, s, sees in compute])
        jobs = {}
        for g in graphics:
            vert, frag = (texts[(g[k], g["sees"], defines(g))] for k in ("vert", "frag"))
            jobs[g["id"], "vs"] = (g["vert"], vert, "vs_5_0", ())
            jobs[g["id"], "ps"] = (g["frag"], maker.joined(g["id"], frag, vert), "ps_5_0", g["choices"])
        # not a pipe: Commands::smaller_levels, with the vertex shader of `compose`
        smaller = maker.joined("smaller", maker.hlsl("smaller_frag", "screen", ("PAGES",)), texts[("full_screen_vert", "screen", ("PAGES",))])
        jobs["smaller", "ps"] = ("smaller_frag", smaller, "ps_5_0", ())
        for ident, shader, sees in compute:
            jobs[ident, "cs"] = (shader, texts[(shader, sees, ("MERGED",))], "cs_5_0", ())
        codes = once(maker.dxbc, jobs.values())

    names, out = {}, []
    out.append("// Made by the build: tools/direct3d_shaders.py out of render/shaders and render/pipes.inc.\n#pragma once\n#include <cstdint>\n#include <span>\n\n"
               '#include "render/card/commands.h"\n#include "render/d3d11/slots.h"\n#include "render/pipes.h"\n\nnamespace render::d3d11::shaders {\n')
    for job in jobs.values():
        key, code = codes[job]
        if key in names:
            continue
        names[key] = f"{job[0]}_{key[:8]}"
        words = [str(b) for b in code]
        out.append(f"inline constexpr std::uint8_t {names[key]}[] = {{")
        out += [",".join(words[i:i + 64]) + "," for i in range(0, len(words), 64)]
        out.append("};")
    name = {of: names[codes[job][0]] for of, job in jobs.items()}
    slots = {of: Maker.slots(job[1]) for of, job in jobs.items()}
    asks = {g["id"] for g in graphics if "first_instance" in texts[(g["vert"], g["sees"], defines(g))]}
    out.append("\nstruct Codes {\n    std::span<const std::uint8_t> vertex, fragment;\n    ShaderSlots vertex_slots, fragment_slots;\n    bool asks_first_instance = false;\n};\nstruct ComputeCodes {\n    std::span<const std::uint8_t> code;\n    ShaderSlots slots;\n};\ninline Codes codes_of(Pipe pipe)\n{\n    switch (pipe) {")
    out += [f"    case Pipe::{g['id']}: return {{{name[g['id'], 'vs']}, {name[g['id'], 'ps']}, {slots[g['id'], 'vs']}, {slots[g['id'], 'ps']}, {'true' if g['id'] in asks else 'false'}}};" for g in graphics]
    out.append("    case Pipe::count: break;\n    }\n    return {};\n}\ninline Codes smaller() { return {{}, " + name["smaller", "ps"] + ", {}, " + slots["smaller", "ps"] + "}; }\ninline ComputeCodes code_of(ComputePipe pipe)\n{\n    switch (pipe) {")
    out += [f"    case ComputePipe::{ident}: return {{{name[ident, 'cs']}, {slots[ident, 'cs']}}};" for ident, _, _ in compute]
    out.append("    case ComputePipe::count: break;\n    }\n    return {};\n}\n")
    out.append("inline constexpr int kReadOnly = -1;\n// The slot of what compute shaders write: by the set and the binding in it.\ninline int written_slot(SetKind kind, std::uint32_t binding)\n{")
    for sees, slots in WRITTEN.items():
        out.append(f"    if (kind == SetKind::{sees}) {{\n        switch (binding) {{")
        out += [f"        case {b}: return {u};" for b, u in slots.items()]
        out.append("        default: return kReadOnly;\n        }\n    }")
    out.append("    return kReadOnly;\n}\n\n} // namespace render::d3d11::shaders\n")
    text = "\n".join(out)
    if not os.path.exists(a.out) or open(a.out, encoding="utf-8").read() != text:
        open(a.out, "w", encoding="utf-8", newline="\n").write(text)
    used = {key + ".dxbc" for key, _ in codes.values()}
    for old in os.listdir(a.cache):
        if old not in used:
            os.remove(os.path.join(a.cache, old))
    with open(a.depfile, "w", encoding="utf-8") as f:
        f.write(a.out.replace("\\", "/") + ": " + " ".join(sorted(r.replace("\\", "/").replace(" ", "\\ ") for r in maker.read)) + "\n")
    os.utime(a.out)
    print(f"{len(names)} shaders for Direct3D 11, {sum(len(c) for _, c in codes.values()) // 1024} KB")


main()
