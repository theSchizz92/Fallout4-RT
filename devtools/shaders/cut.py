#!/usr/bin/env python3
"""A shader package whose world shaders can be cut open (docs/classic/DESIGN.md; rhi/classic/cut.hlsli).

    python -I devtools/shaders/cut.py --base <package> --work <shader work folder> [--also <folder with edited hlsl>]... --out <package>

Takes a package that is in use, and for every pixel shader in it that draws the world puts one test at the start of the
recovered HLSL, compiles that, and writes a second package with those in place of the plain ones. The game's shaders stay out of
git: this script and cut.hlsli are all that is kept, and an output that git would see is refused (package.safe_output).

Which source a shader of the package was built from is not guessed: each candidate (--also folders first, then
<work>/hlsl) is compiled as it is, and the one that gives the package's own bytes is taken. If none does, the first
candidate is taken and the shader is listed.

The g-buffer shaders are in the package twice. The second one, under the original's key xor TOPS, is for materials that are
drawn without their back faces: the layer then draws those too, and the shader keeps what lies just under the cut, black:
the solid top of a wall that is hollow in the game (cut.hlsli, F4CutBack: not where it would hang in the air). A third one, under the original's key xor TINT, is for a mesh of which
parts are lit (the aimed shot; rhi/classic/tint.hlsli): it knows its triangle and mixes in the colour of that part.
"""
import argparse
import concurrent.futures
import json
import os
import re
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import package  # noqa: E402
import pipeline  # noqa: E402

FAMILIES = {"DFPrepass", "Effect", "Lighting", "Water", "Particle", "BloodSplatter", "DistantTree", "Utility", "RendererOwn"}
CUT_BIT = 8
OBJ_BIT = 16
TINT = 0xc2b2ae3d27d4eb4f   # rhi/native/n11_objects.h kTint
TOPS = 0x9e3779b97f4a7c15   # rhi/native/n11_dxil.h kTops
INCLUDES = [os.path.join(REPO, "rhi", "fwd"), os.path.join(REPO, "rhi", "classic")]
BODY = "void shader_body()\n{\n"


def compile_file(source, target):
    command = [pipeline.sdk_tool("dxc.exe"), "-nologo", "-T", "ps_" + pipeline.DXC_MODEL, "-E", "main", "-Od"]
    for i in INCLUDES:
        command += ["-I", i]
    run = subprocess.run(command + ["-Fo", target, "-Fc", target[:-5] + ".txt", source], capture_output=True, text=True, errors="replace")
    return None if run.returncode == 0 and os.path.exists(target) else pipeline.first_error(run.stdout + "\n" + run.stderr)


def is_land(u):
    """The ground: bit 0x20 of the technique (docs/port/shader_names.md)."""
    return u["family"] == "DFPrepass" and any(int(n.rsplit("_", 1)[1], 16) & 0x20 for n in u.get("records") or [u["name"]])


def one(job):
    md5, name, blob, candidates, temp, land = job
    if not candidates:
        return md5, name, None, "no source", False
    chosen, same = candidates[0], False
    for n, c in enumerate(candidates):
        plain = os.path.join(temp, "%s_%d.dxil" % (md5, n))
        if compile_file(c, plain) is None and open(plain, "rb").read() == blob:
            chosen, same = c, True
            break
    text = open(chosen, encoding="ascii").read()
    if "float4 i0 : SV_POSITION;" not in text or "v0.xyzw = input.i0;" not in text or text.count(BODY) != 1:
        return md5, name, None, "SV_Position is not its first input", same
    at = text.index(BODY)
    test = "F4CutLit(v0, cb2[1].xyz)" if "o4.xyz = cb2[1].xyz" in text else "F4CutLit(v0, 1.0)" if name.startswith("Effect") else "F4Cut(v0)"   # the emissive colour of the material; effects (the bright sheets behind windows are one) always
    if name.split("_")[0] in ("Effect", "Particle", "BloodSplatter"):   # nothing glows or smokes inside a house that is shown solid
        test += " || F4Hidden()"
    if name.startswith("Effect") and "SV_IsFrontFace" not in text and text.count("F4Output main(F4Input input)\n{\n") == 1:   # the sheets behind the windows, from outside a room: nothing there hides them
        text = text.replace("F4Output main(F4Input input)\n{\n", "F4Output main(F4Input input, bool f4facing : SV_IsFrontFace)\n{\n    f4front = f4facing;\n")
        body = "static bool f4front = true;\n" + BODY + "    if (" + test + " || (!f4front && (f4cut_flags & 4u) != 0u)) { discard; return; }\n"
    else:
        body = BODY + "    if (" + test + ") { discard; return; }\n"
    if name.startswith("Water"):   # the water he is in is never cut; far over him it is thin (cut.hlsli, F4CutWater)
        picture = "Texture2D<float4> t1 :" in text and "SV_Target1" not in text and text.count("    output.o0 = o0.xyzw;\n") == 1   # the surface itself, drawn over a copy of the picture (t1); the others write marks, normals, or (t7 alone) the bed's tint
        test = "F4CutWater(v0)"
        if "Texture2D<float4> t7 :" in text and "SV_Target1" not in text:   # t7: the depth of what is under it
            test += " || F4WaterVoid(t7.Load(int3(v0.xy, 0)).x)" + ("" if picture else " || f4water_share < 0.5")
        body = BODY + "    if (" + test + ") { discard; return; }\n"
        if picture:
            text = text.replace("    output.o0 = o0.xyzw;\n", "    output.o0 = o0.xyzw;\n    if (f4water_share < 1.0) output.o0.xyz = lerp(t1.Load(int3(v0.xy, 0)).xyz, output.o0.xyz, f4water_share);\n")
    plain = text[:at] + ('#define F4LAND 1\n' if land else '#define F4WATER 1\n' if name.startswith("Water") else '') + '#include "cut.hlsli"\n' + body + text[at + len(BODY):]
    if name.startswith("DFPrepass") and "output.o4 = o4" in text and plain.count("\n    shader_body();\n") == 1:   # a little light in opened rooms and on people
        plain = plain.replace("\n    shader_body();\n", "\n    shader_body();\n    F4Ground(o0, o3, o4);\n    F4Fill(o1.xy, o0, o4);\n    if (F4Dark()) { o0.xyz = 0.0; o3.xy = 0.0; o4.xyz = 0.0; }\n")   # and black inside an empty shell
    made, why = build(plain, os.path.join(temp, md5 + "_cut"))
    if made is None:
        return md5, name, None, why, same
    facing = re.search(r"^    (v\d+\.x) = F4_SEL\((input\.i\d+), 0xffffffffu, 0u\);$", text, re.M)
    if name.startswith("DFPrepass") and "SV_Target5" in text and facing and text.count("\n    shader_body();\n") == 1:
        back = "!f4facing"
        tops = plain.replace("    if (" + test + ") { discard; return; }\n", "    if (" + test + " || (" + back + " && !F4CutBack())) { discard; return; }\n")
        tops = tops.replace('#include "cut.hlsli"\n', '#define F4BACK 1\n#include "cut.hlsli"\nstatic bool f4facing = true;\n').replace(facing.group(0), "    f4facing = %s; %s = F4_SEL(f4facing || (f4cut_flags & 70u) == 6u, 0xffffffffu, 0u);" % (facing.group(2), facing.group(1)))   # (indoors its normal stays that of the front: a low rest shows the light of the room it belongs to)
        tops = tops.replace("\n    shader_body();\n", "\n    shader_body();\n    if (" + back + ") { o0.xyz = F4BackColour(o0.xyz); o3.xy = 0.0; o4.xyz = 0.0; }\n")
        second, why = build(tops, os.path.join(temp, md5 + "_tops"))
        if second is None:
            return md5, name, None, "with solid tops: " + why, same
        made += ((TOPS,) + second,)
    if name.startswith("DFPrepass") and "output.o4 = o4" in text and "SV_PrimitiveID" not in text and plain.count("\n    shader_body();\n") == 1 and plain.count("F4Output main(F4Input input") == 1:
        lit = plain.replace('#include "cut.hlsli"\n', '#include "cut.hlsli"\n#include "tint.hlsli"\n').replace("F4Output main(F4Input input", "F4Output main(F4Input input, uint f4triangle : SV_PrimitiveID").replace("\n    shader_body();\n", "\n    shader_body();\n    F4Tint(v0, f4triangle, o1.xy, o0, o4);\n")
        second, why = build(lit, os.path.join(temp, md5 + "_tint"))
        if second is None:
            return md5, name, None, "with lit parts: " + why, same
        made += ((TINT,) + second,)
    return md5, name, made, None, same


def build(text, path):
    """((dxil, registers of space 1), None), or (None, why)."""
    source, target = path + ".hlsl", path + ".dxil"
    with open(source, "w", encoding="ascii", newline="\n") as handle:
        handle.write(text)
    error = compile_file(source, target)
    if error:
        return None, "does not compile: " + error
    dxil, extra = open(target, "rb").read(), []
    if dxil[4:20] == bytes(16):
        return None, "not signed"
    if package.listing_registers(open(target[:-5] + ".txt", encoding="utf-8", errors="replace").read(), extra) is None or ("cb", 1) not in extra:
        return None, "unexpected registers"
    return (dxil, extra), None


def main():
    p = argparse.ArgumentParser(); p.add_argument("--base", required=True); p.add_argument("--work", required=True); p.add_argument("--also", action="append", default=[])
    p.add_argument("--out", required=True); p.add_argument("--temp", help="where the sources and results go (<work>/cut)"); p.add_argument("--jobs", type=int, default=14); args = p.parse_args()
    data = open(args.base, "rb").read(); magic, version, count, _content, model, reserved, build = struct.unpack_from("<8sIIQII32s", data, 0)
    if magic != package.MAGIC or version != package.VERSION:
        raise SystemExit("not a package")
    out = package.safe_output(args.out); temp = args.temp or os.path.join(args.work, "cut"); os.makedirs(temp, exist_ok=True)
    by_key = {}
    for u in json.load(open(os.path.join(args.work, "unique.json"))):
        blob = os.path.join(args.work, "blobs", u["md5"] + ".dxbc")
        if u["stage"] == "ps" and os.path.exists(blob):
            by_key[package.hash_bytes(open(blob, "rb").read())] = u
    entries, jobs = [], []
    for i in range(count):
        e = list(struct.unpack_from("<QIIII16sQIIIBBH", data, 64 + 64 * i)); blob = data[e[2]:e[2] + e[3]]; entries.append([e, blob]); u = by_key.get(e[0])
        if e[10] == 1 and u and (u["family"] in FAMILIES or u["group"] in FAMILIES):
            c = [os.path.join(d, u["md5"] + ".hlsl") for d in args.also + [os.path.join(args.work, "hlsl")]]
            jobs.append((u["md5"], u["name"], blob, [x for x in c if os.path.exists(x)], temp, is_land(u), i))
    print("%d entries, %d pixel shaders draw the world" % (count, len(jobs)))
    done, refused, other, tops, tints = 0, {}, [], [], []
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for job, (md5, name, result, why, same) in zip(jobs, pool.map(one, [j[:6] for j in jobs])):
            if not same:
                other.append(name)
            if result is None:
                refused.setdefault(why, []).append(name)
                continue
            e = entries[job[6]]; done += 1
            parts = [(e, result[0], result[1])]
            for key, dxil, extra in result[2:]:
                more = [list(e[0]), None]; more[0][0] ^= key; (tops if key == TOPS else tints).append(more); parts.append((more, dxil, extra))
            for entry, dxil, extra in parts:
                mask = CUT_BIT
                for x in extra:
                    if x == ("cb", 3):   # what the drawn piece's object does (cut.hlsli, flag 256)
                        mask |= OBJ_BIT
                    elif x not in (("cb", 1), ("cb", 2)):
                        mask |= package.EXTRA_BITS[x]
                entry[1] = dxil; entry[0][11], entry[0][12] = mask, entry[0][12] | 1
    entries += tops + tints; entries.sort(key=lambda x: x[0][0]); count = len(entries)
    at, head, blobs = 64 + 64 * count, bytearray(), bytearray()
    for e, blob in entries:
        e[2], e[3] = at + len(blobs), len(blob); blobs += blob + bytes(-len(blob) % 8); head += struct.pack("<QIIII16sQIIIBBH", *e)
    body = bytes(head) + bytes(blobs)
    with open(out, "wb") as handle:
        handle.write(struct.pack("<8sIIQII32s", magic, version, count, package.hash_words(body), model, reserved, build) + body)
    print("%d can be cut, %d of them with solid tops, %d with lit parts; %d sources gave the base package's own bytes; written %s, %.1f MB" % (done, len(tops), len(tints), len(jobs) - len(other), out, (64 + len(body)) / 1048576))
    if other:
        print("built from a source that does not give the base's bytes: %d (%s)" % (len(other), ", ".join(other[:12])))
    for why in sorted(refused):
        print("left as they are, %s: %d (%s)" % (why, len(refused[why]), ", ".join(refused[why][:8])))


if __name__ == "__main__":
    main()
