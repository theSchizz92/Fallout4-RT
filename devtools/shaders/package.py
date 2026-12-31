"""Builds the shader package the native layer loads (rhi/native/n11_dxil.h, docs/port/shaders_dxc_stage1.md 2.2).

    python -I devtools/shaders/package.py build [options]      write the package
    python -I devtools/shaders/package.py check <file>          read a package back the way the layer does

The package pairs each original shader (the game's DXBC, .local/shaders/blobs) with its dxc rebuild (DXIL,
.local/shaders/<dxil folder>). It is game data: the default output is .local/shaders/package/f4rhi_shaders.bin,
and an output inside the repository that git does not ignore is refused. To use it, copy it beside Fallout4.exe
(F4RHI_DXIL=1 looks for f4rhi_shaders.bin there) or name it with F4RHI_DXIL_PACKAGE.

build options:
  --work DIR          the shader work folder (default: F4SHADER_WORK, else <repository>/.local/shaders)
  --dxil NAME         folder of the dxc build under the work folder (default dxil)
  --build TEXT        the dxc flags of that build, recorded in the header (default "-Od" for dxil, required otherwise)
  --out FILE          the package (default <work>/package/f4rhi_shaders.bin); FILE.txt lists the entries
  --stages LIST       stages taken (default vs,ps,cs: hull and domain shaders are left out in stage 1)
  --families LIST     only these families or groups (names of unique.json, e.g. ImageSpace,Utility); default all
  --results LABEL     only shaders whose dxc build matched the original in the harness results of this label
                      (results_<LABEL>_*.tsv in the work folder); may be given several times, all must hold
  --require WHICH     with --results: all (default: every seed matched), nonnegative (every seed without negative
                      inputs), benign (every seed with inputs in 0.05..0.95)
  --strict            also leave out shaders whose only static difference is "soft" (a system-generated pixel input
                      in another register)
  --fwd NAME          folder under the work folder with edited builds (fwd.py compile: fwd/dxil). A pixel shader that
                      has one there is packaged from it instead of the plain rebuild, marked as declaring bindings
                      in register space 1 (Entry::flags bit 0, Entry::extra: bit 0 t0, bit 1 t1, bit 2 b0): the layer
                      uses such an entry only with F4RHI_DXIL_RT=1 (docs/port/rt_forward.md)
  --mv NAME           folder under the work folder with motion-vector edits (mv.py compile: mv/dxil). A vertex or
                      pixel shader that has one there is packaged from it instead of the plain rebuild. Such a build
                      may have more signature elements than the original, after the original's (two interpolants,
                      SV_Target5); it declares no register the original does not. Leaving the option out is the
                      switch: the package then holds the plain rebuilds (docs/port/motion_vectors.md)

A shader is taken only when: both files exist; the rebuild is a signed DXIL container; its signatures equal the
original's (verify.py's static comparison); and every register it declares is one the original declares (the
layer fills resource tables from the original, and refuses an entry that declares more). The build fails if two
different originals have the same key.

Family bits (Entry::family, for F4RHI_DXIL_FAMILY=<hex mask>) are defined here, in FAMILY_BITS.
"""
import argparse
import json
import os
import re
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import dxbc  # noqa: E402
import pipeline  # noqa: E402
import verify  # noqa: E402

MAGIC = b"N11SHD\0\0"
VERSION = 1
SHADER_MODEL = 0x65
STAGE_CODE = {"vs": 0, "ps": 1, "hs": 2, "ds": 3, "gs": 4, "cs": 5}     # n11::Stage
# One bit per family for the bisect switch. A family not named here takes the bit of its group, else bit 31.
FAMILY_BITS = {
    "ImageSpace": 0,        # group: every image-space effect
    "Utility": 1, "Effect": 2, "Lighting": 3, "DFPrepass": 4, "DFLight": 5, "DFComposite": 6, "Water": 7, "Sky": 8,
    "Particle": 9, "BloodSplatter": 10, "DistantTree": 11, "FaceCustomization": 12,
    "BSComputeShader": 13,  # group: tiled lighting, decals, mesh combiner and the buffer copies
    "RendererOwn": 14,      # group
}
MASK64 = (1 << 64) - 1


def hash_bytes(data):
    """n11::HashBytes: FNV-1a, 64 bits."""
    h = 1469598103934665603
    for b in data:
        h = ((h ^ b) * 1099511628211) & MASK64
    return h


def hash_words(data):
    """n11::HashWords over little-endian 8-byte words."""
    h = 0x9e3779b97f4a7c15
    for (w,) in struct.iter_unpack("<Q", data):
        h = ((h ^ w) * 0xff51afd7ed558ccd) & MASK64
        h ^= h >> 32
    return h


def git_ignored(path):
    git = r"C:\Program Files\Git\cmd\git.exe"
    if not os.path.exists(git):
        git = "git"
    try:
        return subprocess.run([git, "-C", REPO, "check-ignore", "-q", path]).returncode == 0
    except OSError:
        return False


def safe_output(path):
    path = os.path.abspath(path)
    try:
        inside = os.path.commonpath([path.lower(), REPO.lower()]) == REPO.lower()
    except ValueError:
        inside = False
    if inside and not git_ignored(path):
        raise SystemExit("%s is inside the repository and not ignored by git; the package is game data" % path)
    return path


def masks_of(bindings):
    """(cbMask, srvMask, samplerMask, uavMask) of a list of binding tuples; None for a register out of range."""
    limit = {"cb": 14, "t": 64, "s": 16, "u": 8}
    out = {"cb": 0, "t": 0, "s": 0, "u": 0}
    for b in bindings:
        if b[1] >= limit[b[0]]:
            return None
        out[b[0]] |= 1 << b[1]
    return out["cb"], out["t"], out["s"], out["u"]


EXTRA_BITS = {("t", 0): 1, ("t", 1): 2, ("cb", 0): 4}      # register space 1: what the layer has root parameters for


def listing_registers(text, extra=None):
    """Every register the dxc listing's resource table names, arrays expanded: [(kind, register)]; None when the
    table cannot be read (then nothing is known about the rebuild and it is not taken). extra: a list that takes
    the registers of space 1 (without one, any other space than 0 makes the table unreadable)."""
    block = text.split("; Resource Bindings:")
    if len(block) < 2:
        return []
    out = []
    for line in block[1].splitlines()[4:]:
        parts = line.lstrip("; ").split()
        if len(parts) < 7:
            break
        kind, bind, count = parts[1], parts[5], parts[6]
        m = re.match(r"([a-z]+)(\d+)$", bind)
        space1 =extra is not None and bind.endswith(",space1")
        if space1:
            bind = bind[:-7]
            m = re.match(r"([a-z]+)(\d+)$", bind)
        if not m:
            return None
        if ("space" in bind) or ("space" in line and not space1) or not count.isdigit():
            return None                                      # another register space, or an unbounded array
        cls = "cb" if kind == "cbuffer" else "s" if kind.startswith("sampler") else "u" if kind == "UAV" else "t"
        if space1:
            if cls != m.group(1) or count != "1":
                return None
            extra.append((cls, int(m.group(2))))
            continue
        if {"cb": "cb", "s": "s", "u": "u", "t": "t"}[cls] != m.group(1):
            return None
        for i in range(int(count)):
            out.append((cls, int(m.group(2)) + i))
    return out


def family_mask(entry):
    mask = 0
    for name in {entry["family"], entry["group"]}:
        if name in FAMILY_BITS:
            mask |= 1 << FAMILY_BITS[name]
    return mask or 1 << 31


def examine(work, dxil_dir, u, fwd_dir=None, mv_dir=None):
    """(row, None) for a shader that can go into the package, else (None, reason)."""
    md5 = u["md5"]
    original_path = os.path.join(work, "blobs", md5 + ".dxbc")
    dxil_path = os.path.join(work, dxil_dir, md5 + ".dxil")
    edited = bool(fwd_dir) and u["stage"] == "ps" and os.path.exists(os.path.join(work, fwd_dir, md5 + ".dxil"))
    if edited:
        dxil_path = os.path.join(work, fwd_dir, md5 + ".dxil")
    moved = bool(mv_dir) and u["stage"] in ("vs", "ps") and os.path.exists(os.path.join(work, mv_dir, md5 + ".dxil"))
    if moved and edited:
        return None, "edited by both --fwd and --mv"
    if moved:
        dxil_path = os.path.join(work, mv_dir, md5 + ".dxil")
    if not os.path.exists(original_path):
        return None, "no original blob"
    if not os.path.exists(dxil_path) or not os.path.exists(dxil_path[:-5] + ".txt"):
        return None, "no dxc build (or no listing)"
    original, dxil = open(original_path, "rb").read(), open(dxil_path, "rb").read()
    try:
        a, b = dxbc.Shader(original), dxbc.Shader(dxil)
    except (ValueError, struct.error, IndexError) as error:
        return None, "unreadable container (%s)" % error
    if not b.is_dxil:
        return None, "the rebuild is not DXIL"
    if dxil[4:20] == bytes(16):
        return None, "the rebuild is not signed (Direct3D 12 would refuse it)"
    soft = False
    for label, x, y in (("input", a.inputs, b.inputs), ("output", a.outputs, b.outputs), ("patch", a.patch, b.patch)):
        kx, ky = verify.signature_key(x), verify.signature_key(y)
        if moved and label != "patch":
            # an --mv build may add elements after the original's (mv.py static checks which); none may move
            ky = ky[:len(kx)]
        if kx != ky:
            return None, label + " signature differs"
        if verify.signature_key(x, True) != verify.signature_key(y, True):
            soft = True
    listing = open(dxil_path[:-5] + ".txt", encoding="utf-8", errors="replace").read()
    # the rebuild may declare fewer resources than the original (a subset at the same registers), never more
    have = masks_of([(x[0], x[1]) for x in a.bindings()])
    extra = [] if edited else None
    registers = listing_registers(listing, extra)
    want = masks_of(registers) if registers is not None else None
    extra_mask = 0
    for x in extra or []:
        if x not in EXTRA_BITS:
            return None, "a space-1 register the layer has no parameter for (%s%d)" % x
        extra_mask |= EXTRA_BITS[x]
    if have is None or want is None:
        return None, "a register outside space 0 or the root signature's ranges"
    if any(w & ~h for w, h in zip(want, have)):
        return None, "the rebuild declares a register the original does not"
    kinds = {(x[0], x[1]): x[2:] for x in verify.loose(a.bindings())}
    for x in verify.listing_bindings("\n".join(l for l in listing.splitlines() if "space1" not in l)):
        if (x[0], x[1]) in kinds and x[0] != "cb" and kinds[(x[0], x[1])] != x[2:]:
            return None, "a resource differs in kind at %s%d" % (x[0], x[1])
    row = {"md5": md5, "name": u["name"], "stage": u["stage"], "family": family_mask(u), "key": hash_bytes(original),
           "original_size": len(original), "sum": original[4:20], "dxil": dxil, "masks": want, "soft": soft,
           "original": original, "extra": extra_mask, "flags": 1 if extra_mask else 0, "moved": moved}
    return row, None


def build(args):
    work = os.path.abspath(args.work)
    pipeline.WORK = verify.WORK = work
    if args.build is None:
        if args.dxil != "dxil":
            raise SystemExit("--build is required with --dxil %s: the dxc flags that folder was built with" % args.dxil)
        args.build = "-Od"
    if len(args.build.encode("ascii")) > 31:
        raise SystemExit("--build: at most 31 characters")
    out = safe_output(args.out or os.path.join(work, "package", "f4rhi_shaders.bin"))
    unique = json.load(open(os.path.join(work, "unique.json")))
    stages = set(args.stages.split(","))
    families = set(args.families.split(",")) if args.families else None
    results = {label: verify.read_results(label) for label in args.results}
    for label, table in results.items():
        if not table:
            raise SystemExit("--results %s: no results_%s_*.tsv in %s" % (label, label, work))
    started = time.time()
    rows, skipped = [], {}

    def skip(reason, u):
        skipped.setdefault(reason, []).append(u["name"])

    for u in unique:
        if u["stage"] not in stages:
            skip("stage not taken (%s)" % u["stage"], u)
            continue
        if families is not None and u["family"] not in families and u["group"] not in families:
            skip("family not asked for", u)
            continue
        bad = None
        for label, table in results.items():
            r = table.get(u["md5"], {}).get("dxc")
            if r is None:
                bad = "no harness result under %s" % label
            elif args.require == "all" and r["result"] != "ok":
                bad = "harness: differs from the original under %s (%s)" % (label, r["result"])
            elif args.require == "nonnegative" and not r["nonnegative_ok"]:
                bad = "harness: differs on inputs without negative values under %s" % label
            elif args.require == "benign" and not r["benign_ok"]:
                bad = "harness: differs on benign inputs under %s" % label
            if bad:
                break
        if bad:
            skip(bad, u)
            continue
        row, reason = examine(work, args.dxil, u, args.fwd, args.mv)
        if row is None:
            skip(reason, u)
            continue
        if row["soft"] and args.strict:
            skip("system-generated pixel input in another register (--strict)", u)
            continue
        rows.append(row)
    rows.sort(key=lambda r: r["key"])
    for a, b in zip(rows, rows[1:]):
        if a["key"] == b["key"]:
            raise SystemExit("two different originals have the key %016x: %s and %s" % (a["key"], a["name"], b["name"]))
    blobs = bytearray()
    first = 64 + 64 * len(rows)
    entries = bytearray()
    for r in rows:
        offset = first + len(blobs)
        blobs += r["dxil"] + bytes(-len(r["dxil"]) % 8)
        cb, srv, sampler, uav = r["masks"]
        entries += struct.pack("<QIIII16sQIIIBBH", r["key"], r["original_size"], offset, len(r["dxil"]), r["family"], r["sum"],
                               srv, cb, sampler, uav, STAGE_CODE[r["stage"]], r["extra"], r["flags"])
    body = bytes(entries) + bytes(blobs)
    header = struct.pack("<8sIIQII32s", MAGIC, VERSION, len(rows), hash_words(body), SHADER_MODEL, 0, args.build.encode("ascii"))
    assert len(header) == 64 and len(entries) == 64 * len(rows) and len(body) % 8 == 0
    if len(header) + len(body) >= 1 << 30:
        raise SystemExit("the package would be larger than the layer reads (1 GB)")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out + ".tmp", "wb") as handle:
        handle.write(header + body)
    os.replace(out + ".tmp", out)
    with open(out + ".txt", "w", encoding="ascii", newline="\n") as handle:
        handle.write("# index (for F4RHI_DXIL_RANGE)\tkey\tstage\tfamily mask\toriginal bytes\tDXIL bytes\tname\n")
        for i, r in enumerate(rows):
            handle.write("%d\t%016x\t%s\t%08x\t%d\t%d\t%s%s\n" % (i, r["key"], r["stage"], r["family"], r["original_size"], len(r["dxil"]), r["name"],
                                                               "\tspace1:%x" % r["extra"] if r["flags"] else ""))
        for reason in sorted(skipped):
            handle.write("# left out, %s: %d\n" % (reason, len(skipped[reason])))
            if not reason.startswith(("stage not taken", "family not asked")):
                for name in skipped[reason]:
                    handle.write("#   %s\n" % name)
    by_stage = {}
    for r in rows:
        by_stage[r["stage"]] = by_stage.get(r["stage"], 0) + 1
    print("%s: %d entries (%s), %.1f MB, built with \"%s\", content %016x, %.1f s" % (
        out, len(rows), ", ".join("%s %d" % kv for kv in sorted(by_stage.items())), (64 + len(body)) / 1048576.0, args.build,
        hash_words(body), time.time() - started))
    print("with a system-generated pixel input in another register: %d" % sum(r["soft"] for r in rows))
    if args.fwd:
        print("with bindings in register space 1 (from %s; used only with F4RHI_DXIL_RT=1): %d" % (args.fwd, sum(1 for r in rows if r["flags"])))
    if args.mv:
        print("with motion-vector edits (from %s): %d (%s)" % (args.mv, sum(1 for r in rows if r["moved"]),
                                                           ", ".join(r["name"] for r in rows if r["moved"])[:200]))
    for reason in sorted(skipped):
        print("left out, %s: %d" % (reason, len(skipped[reason])))
    if not results:
        print("note: no --results given: the entries were not required to have matched the original in the harness")
    print("entry list: %s.txt" % out)
    return check(out, quiet=True)


def check(path, quiet=False):
    """The checks ShaderTable::Load makes (n11_dxil.h), plus the DXIL part and the signature of each blob."""
    data = open(path, "rb").read()
    problems = []
    if len(data) < 64 or len(data) % 8:
        raise SystemExit("%s: not a package (size)" % path)
    magic, version, count, content, model, _reserved, build_text = struct.unpack_from("<8sIIQII32s", data, 0)
    if magic != MAGIC:
        problems.append("magic")
    if version != VERSION:
        problems.append("version %d" % version)
    if 64 + 64 * count > len(data):
        raise SystemExit("%s: entry table past the end" % path)
    if hash_words(data[64:]) != content:
        problems.append("content hash does not match")
    last = -1
    stages = {}
    marked = 0
    for i in range(count):
        key, original_size, offset, size, family, _sum, srv, cb, sampler, uav, stage, extra, flags = struct.unpack_from("<QIIII16sQIIIBBH", data, 64 + 64 * i)
        if key <= last:
            problems.append("entry %d: keys not strictly ascending" % i)
        last = key
        if offset < 64 + 64 * count or not size or offset + size > len(data) or stage > 5:
            problems.append("entry %d: points outside the file" % i)
            continue
        blob = data[offset:offset + size]
        if size < 32 or blob[:4] != b"DXBC":
            problems.append("entry %d: not a container" % i)
            continue
        try:
            if "DXIL" not in dxbc.parse_container(blob)["chunks"]:
                problems.append("entry %d: no DXIL part" % i)
        except ValueError as error:
            problems.append("entry %d: %s" % (i, error))
        if blob[4:20] == bytes(16):
            problems.append("entry %d: not signed" % i)
        if flags & ~1 or cb >> 14 or sampler >> 16 or uav >> 8:
            problems.append("entry %d: flags or masks out of range" % i)
        if (flags & 1 and (not extra or extra & ~7 or stage != 1)) or (not flags & 1 and extra):
            problems.append("entry %d: space-1 bindings the layer does not have" % i)
        marked += flags & 1
        stages[stage] = stages.get(stage, 0) + 1
    if not quiet or problems:
        print("%s: %d entries, %d bytes, shader model %d.%d, built with \"%s\", content %016x; by stage %s" % (
            path, count, len(data), model >> 4, model & 15, build_text.split(b"\0")[0].decode("ascii", "replace"), content,
            dict(sorted(stages.items()))))
    for p in problems[:20]:
        print("PROBLEM: " + p)
    if not problems:
        print("package check: ok (%d entries%s)" % (count, ", %d with bindings in register space 1" % marked if marked else ""))
    return 1 if problems else 0


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    b = sub.add_parser("build")
    b.add_argument("--work", default=pipeline.WORK)
    b.add_argument("--dxil", default="dxil")
    b.add_argument("--build", default=None)
    b.add_argument("--out", default=None)
    b.add_argument("--stages", default="vs,ps,cs")
    b.add_argument("--families", default=None)
    b.add_argument("--results", action="append", default=[])
    b.add_argument("--require", choices=("all", "nonnegative", "benign"), default="all")
    b.add_argument("--strict", action="store_true")
    b.add_argument("--fwd", default=None)
    b.add_argument("--mv", default=None)
    c = sub.add_parser("check")
    c.add_argument("file")
    args = parser.parse_args(argv)
    return build(args) if args.command == "build" else check(args.file)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
