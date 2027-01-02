#!/usr/bin/env python3
"""Forward-lit pixel shaders with a ray-traced sun (checks R8, L6; docs/port/rt_forward.md).

A scripted edit of the recovered HLSL (.local/shaders/hlsl, pipeline.py), never a hand edit: the game's shaders stay
out of git, this script and rhi/fwd/fwd_rt.hlsli are all that is kept.

    python -I devtools/shaders/fwd.py list      [--families Effect,Water]   which shaders, and why
    python -I devtools/shaders/fwd.py write     [--families ...]            fwd/hlsl/<md5>.hlsl
    python -I devtools/shaders/fwd.py compile   [--jobs 16]                 fwd/dxil (ray query), fwd/dxil_off (-DF4FWD_OFF)
    python -I devtools/shaders/fwd.py static                                signatures and space-0 bindings against the plain rebuild
    python -I devtools/shaders/fwd.py cases     [--seeds 1-10]              fwd/cases.txt: original, plain rebuild, F4FWD_OFF build
    python -I devtools/shaders/fwd.py run       --adapter WARP|NVIDIA [--bits]   harness; fwd/results_<adapter>.tsv
    python -I devtools/shaders/fwd.py report                                the round trip, per adapter
    python -I devtools/shaders/fwd.py pso       --adapter NVIDIA            each ray-query build as a pipeline with the
                                                                            layer's root signature (rhi/fwd/test, built first)

Then `package.py build --fwd fwd/dxil` puts the ray-query builds into the package in place of the plain ones, marked
(Entry::flags bit 0, Entry::extra) so that the layer uses them only with F4RHI_DXIL_RT=1.

What is edited, per family (the engine facts behind each rule are in the document):

  Effect    pixel constant 16 DLightColor (PerGeometry, b2): the sun light's ambient colour, the only term of
            BSEffectShader that comes from the sun. Every read of its row becomes F4FWD_SUN(row): rgb times the
            traced visibility, not below f4fwd_floorEffect. Shaders without the constant (unlit effects, particles
            that glow, interface effects) are not touched.
  Water     the sun's highlight and the fixed sparkle become one call (F4WaterSun), the light from the bed another
            (F4WaterBed); fwd_water.hlsli has both. The fog's sun tint, which reads the same constant, is left alone.
  Lighting  the cascade lookup: the one `if` of the shader body that samples t14 (the shadow-map array) and whose
            `else` sets the result to 1. With the ray tracer on the lookup is skipped and the result is the traced
            visibility. Not in the default set: see the document (these shaders draw with other cameras).

Each rule checks what it relies on and refuses a shader that does not fit (listed by `write`), rather than guess.
Vertex shaders are not touched (the plain -Od rebuilds are used: positions stay bit-identical).
"""
import concurrent.futures
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import dxbc  # noqa: E402
import pipeline  # noqa: E402
import verify  # noqa: E402

WORK = pipeline.WORK
OUT = os.path.join(WORK, "fwd")
INCLUDE = os.path.join(REPO, "rhi", "fwd")
FAMILY_CODE = {"Lighting": 0, "Effect": 1, "Water": 2}
DEFAULT_FAMILIES = "Effect,Water"
# family -> (pixel constant index, cbuffer register): a row holding a sun colour in xyz
SUN_ROW = {"Effect": (16, 2), "Water": (14, 0)}
SHADOW_SLOT = 14          # Lighting: the shadow-map array, BSLightingShader::GeometrySetupConstantDirectionalLight 0x14289eaf0


def selection(families):
    """{md5: {"family", "names", "row", "register"}} for the distinct pixel shaders the rules apply to."""
    records = json.load(open(os.path.join(WORK, "manifest.json")))["records"]
    out = {}
    for r in records:
        if r["stage"] != "ps" or r["family"] not in families:
            continue
        table = bytes.fromhex(r["constantTable"])
        row = register = None
        if r["family"] in SUN_ROW:
            index, register = SUN_ROW[r["family"]]
            if table[index] == 0xff:
                continue
            row = table[index] // 4
            if table[index] % 4:
                raise SystemExit("%s: constant %d does not start a row" % (r["name"], index))
        entry = out.setdefault(r["md5"], {"family": r["family"], "names": [], "row": row, "register": register})
        if (entry["family"], entry["row"]) != (r["family"], row):
            raise SystemExit("%s: one blob, two layouts" % r["name"])
        entry["names"].append(r["name"])
    return out


def matching_brace(text, at):
    """Index of the brace closing the one at text[at]."""
    depth = 0
    for i in range(at, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return i
    raise ValueError("unbalanced braces")


def edit_sun_row(source, register, row):
    """Every read of cb<register>[row] goes through F4FWD_SUN. (text, reads) or (None, reason)."""
    head, sep, body = source.partition("void shader_body()")
    if not sep:
        return None, "no shader_body"
    if re.search(r"\bcb%d\[[^\]\d]" % register, body):
        return None, "cb%d is read with a computed row" % register      # the row could be reached another way
    pattern = re.compile(r"\bcb%d\[%d\](?=\.[xyzw])" % (register, row))
    reads = len(pattern.findall(body))
    if not reads:
        return None, "the row is never read"
    if re.search(r"\bcb%d\[%d\](?!\.[xyzw])" % (register, row), body):
        return None, "the row is read whole"
    return head + sep + pattern.sub("F4FWD_SUN(cb%d[%d])" % (register, row), body), reads


def edit_water(source):
    """The sun's highlight, the fixed sparkle and the light from the bed (rhi/fwd/fwd_water.hlsli). (text, edits) or
    (None, reason). Statements are matched whole; a shader that has not exactly these is left alone."""
    head, sep, body = source.partition("void shader_body()")
    if not sep:
        return None, "no shader_body"
    edits = 0

    def one(pattern, new, what, count=1):
        nonlocal body, edits
        found = re.findall(pattern, body, re.M)
        if len(found) != count:
            raise LookupError("%s: %d matches" % (what, len(found)))
        body = re.sub(pattern, new, body, count=0, flags=re.M)
        edits += count
    try:
        # the normal, where it is turned into view space
        one(r"^(    )(\w+\.x = .*dot\(cb12\[0\]\.xyzw, (r\d+)\.xyzw\).*;)$", r"\1f4w_normal = \3.xyz;\n\1\2", "normal")
        m = re.findall(r"dot\(\(-(v\d)\.xyz\), \(-\1\.xyz\)\)", body)
        if len(m) != 1:
            raise LookupError("view vector: %d matches" % len(m))
        # highlight x its strength + sparkle: the one statement that ends the sun's part
        one(r"^(    )(r\d+u?)\.(xyz) = (asuint\()?(mad\(r\d+\.xyz, cb1\[1\]\.www, (?:asfloat\(r\d+u\.xyz\)|r\d+\.xyz)\))(\))?;$",
            lambda k: "%sf4w_view = %s.xyz;\n%s%s.%s = %sF4WaterSun(v0, %s)%s;" % (k.group(1), m[0], k.group(1), k.group(2), k.group(3), k.group(4) or "", k.group(5), k.group(6) or ""),
            "highlight")
        if "cb1[6].www" in body:         # near water: the bed shows through
            path = re.findall(r"^    (r\d+u?\.\w) = (?:asuint\()?\((asfloat\(r\d+u\.w\)) / cb1\[10\]\.w\)\)?;$", body, re.M)
            if len(path) != 1:
                raise LookupError("path: %d matches" % len(path))
            one(r"^(    )(r\d+u?\.\w = (?:asuint\()?\((asfloat\(r\d+u\.w\)) / cb1\[10\]\.w\)\)?;)$", r"\1f4w_path = \3;\n\1\2", "path")
            one(r"^(    r\d+u\.xyw = asuint\()(mad\(cb1\[6\]\.www, .*\))(\);)$", r"\1F4WaterBed(\2)\3", "bed")
            # the bent look at the bed: the game shifts it by a fixed share of the screen
            one(r"^(    r\d+u?\.\w = )\((r\d+)\.z \* 0\.0625\);$", r"\1(\2.z * 0.0625 * F4WaterBend(v0, v1.xyz, \2.xyz));", "bend")
            # waves: the point on the surface first, then its depth and its slope (fwd_waves.hlsli)
            uv = [re.findall(r"^    float\d? i(\d+) : TEXCOORD%d;" % k, head, re.M) for k in (1, 2)]   # (1.11.240 hands one value more on, in front of them)
            if [len(u) for u in uv] != [1, 1]:
                raise LookupError("texture coordinates: %s" % uv)
            one(r"^(    \w+\.x = dot\(v1\.xyz, v1\.xyz\);)$", r"    F4Wave(v0, v1, v%s, v%s, %s);\n\1" % (uv[0][0], uv[1][0], m[0]), "surface point")
            # what lies below, where the waves have carried it from
            one(r"\(v0\.xy \* cb0\[0\]\.xy\)", r"((v0.xy + f4wave_pixels) * cb0[0].xy)", "place")
            one(r"mad\(v0\.x, cb0\[0\]\.x,", r"mad((v0.x + f4wave_pixels.x), cb0[0].x,", "place x")
            one(r"mad\(v0\.y, cb0\[0\]\.y,", r"mad((v0.y + f4wave_pixels.y), cb0[0].y,", "place y")
            # algae mats over the finished water, before the fog
            one(r"^(    (r\d+)\.xyz = mad\(r\d+\.(?:xxx|yyy|zzz|www), asfloat\(r\d+u\.\w{3}\), \2\.xyz\);)$", r"\1\n    \2.xyz = F4WaterTop(v0, \2.xyz);", "top")
            one(r"\(cb2\[4\]\.w / (r\d+\.z)\)", r"((cb2[4].w + f4wave_drop) / \1)", "depth")
            n = re.findall(r"dot\(cb12\[0\]\.xyzw, (r\d+)\.xyzw\)", body)
            one(r"^(    (%s)\.xyz = \(r\d+\.www \* \2\.xyz\);)$" % n[0], r"\1\n    \2.xyz = F4WaveNormal(\2.xyz);", "slope")
    except LookupError as error:
        return None, str(error)
    return head + sep + body, edits


def edit_cascade_lookup(source):
    """The `if` that samples the shadow-map array: skipped when the ray tracer is on, its result times the traced
    visibility. (text, 1) or (None, reason)."""
    head, sep, body = source.partition("void shader_body()")
    samples = [m.start() for m in re.finditer(r"\bt%d\.Sample" % SHADOW_SLOT, body)]
    if len(samples) != 1:
        return None, "%d samples of t%d" % (len(samples), SHADOW_SLOT)
    # the outermost `if` around the sample, inside the function's own braces
    open_at = body.index("{")
    depth, stack = 0, []
    for i in range(open_at, samples[0]):
        if body[i] == "{":
            stack.append(i)
        elif body[i] == "}":
            stack.pop()
    if len(stack) < 2:
        return None, "the sample is not inside a block"
    block = stack[1]
    brace_line = body.rfind("\n", 0, block)                 # the brace stands on a line of its own, the `if` on the one before
    line_start = body.rfind("\n", 0, brace_line) + 1
    m = re.match(r"([ \t]*)if \((.+)\)$", body[line_start:block].rstrip())
    if not m:
        return None, "the block around the sample is not an if"
    close = matching_brace(body, block)
    rest = re.match(r"\s*else\s*\{\s*([\w.]+) = (asuint\(1\.0\)|1\.0);\s*\}", body[close + 1:])
    if not rest:
        return None, "no else branch that sets the result to 1"
    target, one = rest.group(1), rest.group(2)
    end = close + 1 + rest.end()
    indent = m.group(1)
    after = "%s = asuint(asfloat(%s) * F4FwdSunScalar(v0));" % (target, target) if one.startswith("asuint") else \
            "%s = %s * F4FwdSunScalar(v0);" % (target, target)
    new = (body[:line_start] + "%sif ((%s) && !F4FwdActive())\n" % (indent, m.group(2)) + body[brace_line + 1:end] + "\n" + indent + after
           + body[end:])
    return head + sep + new, 1


def transform(md5, entry):
    source = open(os.path.join(WORK, "hlsl", md5 + ".hlsl"), encoding="ascii").read()
    if "v0.xyzw = input.i0;" not in source or "float4 i0 : SV_POSITION;" not in source:
        return None, "SV_Position is not the first input, or is not copied to v0"
    if entry["family"] == "Lighting":
        text, n = edit_cascade_lookup(source)
    elif entry["family"] == "Water":
        text, n = edit_water(source)
    else:
        text, n = edit_sun_row(source, entry["register"], entry["row"])
    if text is None:
        return None, n
    marker = "struct F4Input"
    if text.count(marker) != 1:
        return None, "no input struct"
    include = ""
    if entry["family"] == "Water":       # the row of the sun's direction: 1, in 1.11.240 2
        rows = set(re.findall(r"dot\([^;]*, cb0\[(\d+)\]\.xyz\)", source))
        if len(rows) != 1:
            return None, "the sun's row: %s" % sorted(rows)
        include = "#define F4FWD_WATER_SUN %s\n" % rows.pop()
    include += "#define F4FWD_FAMILY %d\n#include \"fwd_rt.hlsli\"\n" % FAMILY_CODE[entry["family"]]
    if entry["family"] == "Water":
        if "F4WaterBend(" in text:
            include += "#define F4FWD_WATER_BED\n#include \"fwd_waves.hlsli\"\n"
        include += "#include \"fwd_water.hlsli\"\n"
    return text.replace(marker, include + marker), n


def step_list(sel):
    by = {}
    for md5, e in sel.items():
        by.setdefault(e["family"], []).append(e)
    for family in sorted(by):
        rows = by[family]
        print("%s: %d distinct pixel shaders, %d records" % (family, len(rows), sum(len(e["names"]) for e in rows)))
        if family in SUN_ROW:
            print("   rule: reads of cb%d[%s] (pixel constant %d) times the sun's visibility" % (
                SUN_ROW[family][1], "/".join(sorted({str(e["row"]) for e in rows})), SUN_ROW[family][0]))
        else:
            print("   rule: the cascade lookup (t%d) replaced" % SHADOW_SLOT)


def step_write(sel):
    os.makedirs(os.path.join(OUT, "hlsl"), exist_ok=True)
    done, refused, reads = {}, {}, 0
    for md5, e in sorted(sel.items()):
        text, n = transform(md5, e)
        if text is None:
            refused.setdefault(n, []).append(e["names"][0])
            continue
        with open(os.path.join(OUT, "hlsl", md5 + ".hlsl"), "w", encoding="ascii", newline="\n") as handle:
            handle.write(text)
        done[md5] = {"family": e["family"], "names": e["names"], "edits": n}
        reads += n
    with open(os.path.join(OUT, "written.json"), "w", encoding="ascii", newline="\n") as handle:
        json.dump(done, handle, indent=0, sort_keys=True)
    for folder in ("hlsl", "dxil", "dxil_off"):                 # what an earlier, larger selection left behind
        for name in os.listdir(os.path.join(OUT, folder)) if os.path.isdir(os.path.join(OUT, folder)) else []:
            if name.split(".")[0] not in done:
                os.remove(os.path.join(OUT, folder, name))
    print("%d shaders written to %s (%d edits)" % (len(done), os.path.join(OUT, "hlsl"), reads))
    for reason in sorted(refused):
        print("not edited, %s: %d (%s)" % (reason, len(refused[reason]), ", ".join(refused[reason][:6])))
    return 0


def written():
    path = os.path.join(OUT, "written.json")
    if not os.path.exists(path):
        raise SystemExit("run `fwd.py write` first")
    return json.load(open(path))


def compile_one(job):
    md5, folder, defines = job
    source = os.path.join(OUT, "hlsl", md5 + ".hlsl")
    target = os.path.join(OUT, folder, md5 + ".dxil")
    command = [pipeline.sdk_tool("dxc.exe"), "-nologo", "-T", "ps_" + pipeline.DXC_MODEL, "-E", "main", "-Od", "-I", INCLUDE] + defines + [
        "-Fo", target, "-Fc", target[:-5] + ".txt", source]
    if os.path.exists(target):
        os.remove(target)
    run = subprocess.run(command, capture_output=True, text=True, errors="replace")
    if run.returncode != 0 or not os.path.exists(target):
        return md5, folder, "failed: " + pipeline.first_error(run.stdout + "\n" + run.stderr)
    return md5, folder, "ok"


def step_compile(jobs):
    done = written()
    for folder in ("dxil", "dxil_off"):
        os.makedirs(os.path.join(OUT, folder), exist_ok=True)
    work = [(md5, "dxil", []) for md5 in done] + [(md5, "dxil_off", ["-DF4FWD_OFF"]) for md5 in done]
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for md5, folder, result in pool.map(compile_one, work):
            if result != "ok":
                bad += 1
                if bad <= 10:
                    print("%s %s (%s): %s" % (folder, md5, done[md5]["names"][0], result))
    print("%d of %d compiles ok (dxc -Od, ps_%s)" % (len(work) - bad, len(work), pipeline.DXC_MODEL))
    return 1 if bad else 0


def step_static():
    """The edited builds against the plain rebuild: same signatures; space 0 bindings equal (off build) or equal
    plus the three of space 1 (ray-query build)."""
    done = written()
    bad = 0
    extra_seen = {}
    for md5 in sorted(done):
        plain = os.path.join(WORK, "dxil", md5 + ".dxil")
        a = dxbc.Shader(open(plain, "rb").read())
        base = verify.listing_bindings(open(plain[:-5] + ".txt", encoding="utf-8", errors="replace").read())
        for folder in ("dxil", "dxil_off"):
            path = os.path.join(OUT, folder, md5 + ".dxil")
            raw = open(path, "rb").read()
            b = dxbc.Shader(raw)
            problems = []
            for label, x, y in (("input", a.inputs, b.inputs), ("output", a.outputs, b.outputs)):
                if verify.signature_key(x, True) != verify.signature_key(y, True):
                    problems.append(label + " signature")
            listing = open(path[:-5] + ".txt", encoding="utf-8", errors="replace").read()
            zero = "\n".join(l for l in listing.splitlines() if "space1" not in l)
            if verify.listing_bindings(zero) != base:
                problems.append("space 0 bindings")
            ones = sorted(l.lstrip("; ").split()[5] for l in listing.split("; Resource Bindings:")[-1].splitlines() if "space1" in l)
            if folder == "dxil_off" and ones:
                problems.append("space 1 bindings in the off build")
            if folder == "dxil":
                extra_seen[tuple(ones)] = extra_seen.get(tuple(ones), 0) + 1
                if not ones:
                    problems.append("no space 1 binding in the ray-query build")
            if raw[4:20] == bytes(16):
                problems.append("not signed")
            if problems:
                bad += 1
                if bad <= 10:
                    print("%s %s: %s" % (folder, done[md5]["names"][0], ", ".join(problems)))
    print("static: %d shaders, %d builds with a difference; space 1 bindings of the ray-query builds: %s" % (
        len(done), bad, {" ".join(k): v for k, v in extra_seen.items()}))
    return 1 if bad else 0


def step_cases(seeds):
    done = written()
    unique = {u["md5"]: u for u in pipeline.load_unique()}
    os.makedirs(os.path.join(WORK, "feeder"), exist_ok=True)
    cases, feeders, none = [], [], {}
    for md5 in sorted(done):
        for seed in seeds:
            text, reason, feeder = verify.build_case(unique[md5], seed)
            if text is None:
                none[reason] = none.get(reason, 0) + 1
                break
            off = os.path.join(OUT, "dxil_off", md5 + ".dxil")
            text = text.replace("\nvariant dxc ", "\nvariant fwdoff %s\nvariant dxc " % off, 1)
            cases.append(text)
        else:
            with open(os.path.join(WORK, "feeder", md5 + ".hlsl"), "w", encoding="ascii", newline="\n") as h:
                h.write(feeder)
            feeders.append(md5)
    with concurrent.futures.ThreadPoolExecutor(16) as pool:
        failed = [md5 for md5, ok in pool.map(verify.compile_feeder, feeders) if not ok]
    if failed:
        print("feeder vertex shader did not compile: %d" % len(failed))
    with open(os.path.join(OUT, "cases.txt"), "w", encoding="ascii", newline="\n") as handle:
        handle.write("".join(c for c in cases if c.split()[1].split("_s")[0] not in failed))
    print("%d cases for %d shaders (seeds %s); without a case: %s" % (len(cases), len(feeders), ",".join(map(str, seeds)), none or "none"))
    return 0


def step_pso(adapter):
    """Every ray-query build as a pipeline with the layer's root signature (rhi/fwd/test/fwd_test.exe --pso)."""
    done = written()
    unique = {u["md5"]: u for u in pipeline.load_unique()}
    exe = os.path.join(REPO, ".local", "fwd_test", "fwd_test.exe")
    if not os.path.exists(exe):
        raise SystemExit("build rhi/fwd/test first (build.ps1)")
    lines = []
    for md5 in sorted(done):
        text, reason, _feeder = verify.build_case(unique[md5], 1)
        if text is None:
            raise SystemExit("%s: %s" % (md5, reason))
        if not os.path.exists(os.path.join(WORK, "feeder", md5 + ".dxil")):
            raise SystemExit("run `fwd.py cases` first (the feeder vertex shaders)")
        ia = [l[3:] for l in text.splitlines() if l.startswith("ia ")]
        targets = [l[7:] for l in text.splitlines() if l.startswith("target ")]
        lines.append("|".join([done[md5]["names"][0], os.path.join(OUT, "dxil", md5 + ".dxil"), os.path.join(WORK, "feeder", md5 + ".dxil"),
                               ";".join(ia), ";".join(targets)]))
    path = os.path.join(OUT, "pso_list.txt")
    with open(path, "w", encoding="ascii", newline="\n") as handle:
        handle.write("\n".join(lines) + "\n")
    env = dict(os.environ, N11_TEST_ADAPTER=adapter)
    return subprocess.run([exe, "--pso", path], env=env).returncode


def results_path(adapter, bits):
    return os.path.join(OUT, "results_%s%s.tsv" % (adapter, "-bits" if bits else ""))


def step_run(adapter, bits, extra):
    out = results_path(adapter, bits)
    command = [verify.HARNESS, "--cases", os.path.join(OUT, "cases.txt"), "--out", out, "--adapter", adapter] + (
        ["--abs", "0", "--rel", "0"] if bits else []) + extra
    code = subprocess.run(command, stdout=subprocess.DEVNULL).returncode
    restarts = 0
    while code not in (0, 2, 4) and restarts < 50:
        restarts += 1
        code = subprocess.run(command + ["--resume"], stdout=subprocess.DEVNULL).returncode
    print("harness exit code %d (%d restarts), results in %s" % (code, restarts, out))
    return code


def step_report():
    import glob
    done = written()
    worst = 0
    for path in sorted(glob.glob(os.path.join(OUT, "results_*.tsv"))):
        rows = {}
        for line in open(path, encoding="utf-8", errors="replace").read().splitlines()[1:]:
            p = line.split("\t")
            if len(p) >= 12 and p[3] == "summary":
                rows.setdefault(p[0], {})[p[1]] = (p[11].split(";")[0].strip(), p[5], p[6], int(float(p[10] or 0)))
        cases = len(rows)
        both_ok = same = differ = 0
        classes, weak, by_family = {}, 0, {}
        shaders_bad = set()
        for case, v in rows.items():
            md5 = case.partition("_s")[0]
            off, plain = v.get("fwdoff"), v.get("dxc")
            if off is None or plain is None:
                differ += 1
                shaders_bad.add(md5)
                continue
            family = done.get(md5, {}).get("family", "?")
            f = by_family.setdefault(family, [0, 0, 0])
            f[0] += 1
            if v.get("original", ("", "", "", 0))[3] < 2:
                weak += 1
            if off[0] == "ok" and plain[0] == "ok":
                both_ok += 1
                f[1] += 1
            elif off[:3] == plain[:3]:
                same += 1                   # differs from the original exactly as the plain rebuild does
                f[2] += 1
                classes[plain[0]] = classes.get(plain[0], 0) + 1
            else:
                differ += 1
                shaders_bad.add(md5)
        print("%s: %d cases, %d shaders" % (os.path.basename(path), cases, len({c.partition('_s')[0] for c in rows})))
        print("   the F4FWD_OFF build and the plain rebuild both match the original: %d" % both_ok)
        print("   both differ from the original in the same way (same class, mismatch count and largest difference): %d %s" % (same, classes or ""))
        print("   the F4FWD_OFF build behaves differently from the plain rebuild: %d cases, %d shaders %s" % (
            differ, len(shaders_bad), [done.get(m, {}).get("names", [m])[0] for m in sorted(shaders_bad)][:8]))
        print("   by family (cases, both ok, same difference): %s; cases where the original's output has one value: %d" % (
            {k: tuple(v) for k, v in sorted(by_family.items())}, weak))
        worst = max(worst, differ)
    return 1 if worst else 0


def main(argv):
    args = argv[1:]
    if not args:
        print(__doc__)
        return 2
    step = args.pop(0)
    options = {"--families": DEFAULT_FAMILIES, "--seeds": "1-10", "--adapter": "WARP", "--jobs": "16"}
    bits = "--bits" in args
    args = [a for a in args if a != "--bits"]
    extra = []
    while args:
        a = args.pop(0)
        if a in options:
            options[a] = args.pop(0)
        else:
            extra.append(a)
    if step in ("list", "write"):
        families = set(options["--families"].split(","))
        unknown = families - set(FAMILY_CODE)
        if unknown:
            raise SystemExit("families: %s (known: %s)" % (", ".join(sorted(unknown)), ", ".join(FAMILY_CODE)))
        sel = selection(families)
        return step_list(sel) or 0 if step == "list" else step_write(sel)
    if step == "compile":
        return step_compile(int(options["--jobs"]))
    if step == "static":
        return step_static()
    if step == "cases":
        first, _, last = options["--seeds"].partition("-")
        return step_cases(list(range(int(first), int(last or first) + 1)))
    if step == "run":
        return step_run(options["--adapter"], bits, extra)
    if step == "report":
        return step_report()
    if step == "pso":
        return step_pso(options["--adapter"])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
