# One shader of the Vulkan renderer for the D3D11 one (runtime/vk_d3d11.cpp): the SPIR-V glslc wrote as a C array (.spv.h)
# becomes HLSL by SPIRV-Cross and DXBC by fxc, written as a header with the SPIR-V's hash, the DXBC and the HLSL text.
# vkCreateShaderModule of the D3D11 layer finds the shader by the hash; the text is for the specialization constants'
# variants, compiled when the game first asks for one (D3DCompile, the constants as macros).
#
#   spv2d3d.py <in.spv.h> <out.d3d.h> <spirv-cross> <fxc> [<vertex shader's .spv.h>]
#
# What is changed in SPIRV-Cross's HLSL (shader model 5.1 spaces, then folded into 5.0's flat slots):
#   register(Xn, spaceS) -> register(X(S*4+n)): a set has at most 4 bindings in the game's layouts (checked here); set 3, the
#   w_ shaders' window of 16 textures (native.frag's TEXWIN), -> t32-t47 and s0-s15
#   the push constants' cbuffer -> register(b0) (the layer keeps them in constant buffer 0)
#   gl_InstanceIndex = SV_InstanceID + hp2_base: the draw's first instance from constant buffer 12, which the D3D11 layer binds,
#   as gl_InstanceIndex counts it and D3D11's SV_InstanceID does not (2026-12-03; before, an instanced attribute HP2INST, which
#   Intel's vertex cache does not keep)
#   a fragment shader given its vertex shader: its input struct becomes the vertex shader's output struct, member by member
#   (D3D11 joins the two stages by registers, and fxc packs a struct that reads fewer values differently: native.frag's
#   TEXCOORD7 was register 2 where native.vert writes it to 5)
import os, re, subprocess, sys, tempfile


def fnv64(data):
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h


def spirv(path):
    words = [int(w, 16) for w in re.findall(r'0x[0-9a-fA-F]+', open(path).read())]
    return b''.join(w.to_bytes(4, 'little') for w in words)


def cross_hlsl(cross, spv, tmp):
    spv_path = os.path.join(tmp, 's.spv')
    open(spv_path, 'wb').write(spv)
    return subprocess.run([cross, '--hlsl', '--shader-model', '51', '--flip-vert-y', spv_path], check=True, capture_output=True,
                          text=True).stdout


MEMBER = re.compile(r'^\s*((?:\w+\s+)*?)(\w+)\s+(\w+)(\[\d+\])?\s*:\s*(\w+)\s*;\s*$')


def struct_members(hlsl, name):
    m = re.search(r'^struct %s\n\{\n(.*?)^\};' % name, hlsl, re.M | re.S)
    if not m:
        return None, []
    return m, [MEMBER.match(l).groups() for l in m.group(1).splitlines() if l.strip()]


def take_vs_outputs(name, hlsl, vs_hlsl):
    m, ps = struct_members(hlsl, 'SPIRV_Cross_Input')
    if not m:
        return hlsl
    _, vs = struct_members(vs_hlsl, 'SPIRV_Cross_Output')
    by_sem = {sem: (quals, typ, var, arr) for quals, typ, var, arr, sem in ps}
    lines = []
    for quals, typ, var, arr, sem in vs:
        if sem.startswith('SV_ClipDistance'):
            continue
        if sem == 'SV_Position':
            if sem in by_sem:
                lines.append('    float4 %s : SV_Position;' % by_sem.pop(sem)[2])
            continue
        if sem in by_sem:
            pq, pt, pv, pa = by_sem.pop(sem)
            if (pt, pa, 'nointerpolation' in pq) != (typ, arr, 'nointerpolation' in quals):
                sys.exit('%s: %s is %s%s in the fragment shader, %s%s in the vertex shader' % (name, sem, pt, pa or '', typ, arr or ''))
            var = pv
        else:
            var = 'unused_' + var
        quals = ' '.join(q for q in quals.split() if q != 'precise')
        lines.append('    %s%s %s%s : %s;' % (quals + ' ' if quals else '', typ, var, arr or '', sem))
    if by_sem:
        sys.exit('%s: the vertex shader does not write %s' % (name, ', '.join(by_sem)))
    return hlsl[:m.start(1)] + '\n'.join(lines) + '\n' + hlsl[m.end(1):]


def main():
    src, out, cross, fxc = sys.argv[1:5]
    vs_src = sys.argv[5] if len(sys.argv) > 5 else None
    spv = spirv(src)
    name = os.path.basename(src).replace('.spv.h', '')
    ident = re.sub(r'\W', '_', name)
    stage = 'vs_5_0' if name.endswith('.vert') else 'ps_5_0'
    with tempfile.TemporaryDirectory() as tmp:
        hlsl = cross_hlsl(cross, spv, tmp)
        if vs_src:
            hlsl = take_vs_outputs(name, hlsl, cross_hlsl(cross, spirv(vs_src), tmp))

        def slot(m):
            n, space = int(m.group(2)), int(m.group(3))
            if n >= 4:
                sys.exit('%s: binding %d of set %d does not fit the D3D11 slots' % (name, n, space))
            # set 3 is the window of 16 textures (native.frag's TEXWIN, the w_ shaders): t32-t47 with the samplers s0-s15,
            # where the window's shaders have no other sampler that samples (set 2's depth is only fetched). Only theirs: another
            # shader's set 3 is t12 / s12 as the layer's bind_sets binds it (2026-12-04: native_shadow.frag's occ read t32, nothing,
            # and the dynamic shadows were gone on D3D11)
            if space == 3 and name.startswith('w_'):
                return 'register(%s%d)' % (m.group(1), 32 + n if m.group(1) == 't' else n)
            return 'register(%s%d)' % (m.group(1), space * 4 + n)
        hlsl = re.sub(r'register\(([tsbu])(\d+), space(\d+)\)', slot, hlsl)
        hlsl = re.sub(r'^(cbuffer \w+)\s*$', r'\1 : register(b0)', hlsl, flags=re.M)
        if ': SV_InstanceID;' in hlsl:
            take = 'gl_InstanceIndex = int(stage_input.gl_InstanceIndex);'
            if hlsl.count(take) != 1:
                sys.exit('%s: no "%s" to add the first instance to' % (name, take))
            hlsl = hlsl.replace(take, 'gl_InstanceIndex = int(stage_input.gl_InstanceIndex + hp2_base);')
            hlsl = 'cbuffer hp2_inst : register(b12) { uint hp2_base; };' + chr(10) + hlsl
        hlsl_path = os.path.join(tmp, 's.hlsl')
        open(hlsl_path, 'w').write(hlsl)
        dxbc_path = os.path.join(tmp, 's.dxbc')
        r = subprocess.run([fxc, '/nologo', '/T', stage, '/E', 'main', '/O3', '/Fo', dxbc_path, hlsl_path], capture_output=True, text=True)
        if r.returncode:
            sys.exit('%s: fxc failed\n%s%s' % (name, r.stdout, r.stderr))
        dxbc = open(dxbc_path, 'rb').read()
    text = hlsl.encode() + b'\0'
    lines = ['// generated by tools/recomp/spv2d3d.py from %s' % os.path.basename(src),
             '#define D3D_%s_HASH 0x%016xull' % (ident, fnv64(spv)),
             '#define D3D_%s_PS %d' % (ident, stage == 'ps_5_0')]
    for what, data in (('dxbc', dxbc), ('hlsl', text)):
        lines.append('static const unsigned char D3D_%s_%s[] = {' % (ident, what))
        for i in range(0, len(data), 32):
            lines.append(','.join(str(b) for b in data[i:i + 32]) + ',')
        lines.append('};')
    open(out, 'w').write('\n'.join(lines) + '\n')


main()
