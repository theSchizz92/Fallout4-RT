#!/usr/bin/env python3
"""Extracts every compiled shader of Fallout 4's shader package, with a manifest (check S1).

Usage:
    python -I devtools/shaders/extract.py --game "<your Fallout 4 folder>" [--out .local/shaders]

Reads <game>/Data/Fallout4 - Shaders.ba2 (a BTDX "GNRL" archive holding one file, ShadersFX/Shaders011.fxp), walks
the package exactly as the game's loader does (devtools/shader_inventory.py: BSShader::Load 0x142891450 and the
per-stage record readers 0x141d10580 / 0x141d10880 / 0x141d10a30 / 0x141d10d40 / 0x141d10fb0; layout in
docs/shader_inventory.md) and writes

    <out>/blobs/<md5>.dxbc     one file per DISTINCT bytecode container (2,027 on the shipped package)
    <out>/manifest.json        one entry per record (3,932): block, group, family, stage, id, shaderDesc,
                               constantTable, constantGroups, size, md5, and the stable name
                               <family>_<stage>_<id as 8 hex digits>
    <out>/unique.json          one entry per distinct blob: md5, stage, size, the first record name using it,
                               and all record names using it

The output is game data. It must stay out of git: the default output folder .local/ is ignored, and the script
refuses an output folder inside the repository that git does not ignore.
"""
import hashlib
import importlib.util
import json
import os
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read_ba2_general(path):
    """Files of a BTDX GNRL archive as {name: bytes}."""
    data = open(path, "rb").read()
    magic, version, kind, count, names_at = struct.unpack_from("<4sI4sIQ", data, 0)
    if magic != b"BTDX" or kind != b"GNRL":
        raise SystemExit("%s: not a BTDX GNRL archive" % path)
    names = []
    at = names_at
    for _ in range(count):
        length = struct.unpack_from("<H", data, at)[0]
        names.append(data[at + 2:at + 2 + length].decode("ascii", "replace"))
        at += 2 + length
    files = {}
    for index in range(count):
        _hash, _ext, _dir, _flags, offset, packed, unpacked, _pad = struct.unpack_from("<I4sIIQIII", data, 24 + 36 * index)
        raw = data[offset:offset + (packed or unpacked)]
        if packed:
            raw = zlib.decompress(raw)
        if len(raw) != unpacked:
            raise SystemExit("%s: %s has %d bytes, expected %d" % (path, names[index], len(raw), unpacked))
        files[names[index]] = raw
    return files


def git_ignored(path):
    git = r"C:\Program Files\Git\cmd\git.exe"
    if not os.path.exists(git):
        git = "git"
    try:
        return subprocess.run([git, "-C", REPO, "check-ignore", "-q", path]).returncode == 0
    except OSError:
        return False


def in_repo(path):
    """Also for a path on another drive, where os.path.commonpath raises."""
    return (os.path.normcase(path) + os.sep).startswith(os.path.normcase(REPO).rstrip(os.sep) + os.sep)


def safe_output(path):
    path = os.path.abspath(path)
    if in_repo(path) and not git_ignored(path):
        raise SystemExit("%s is inside the repository and not ignored by git; shader output is game data" % path)
    return path


def load_package(game):
    archive = os.path.join(game, "Data", "Fallout4 - Shaders.ba2")
    files = read_ba2_general(archive)
    packages = [n for n in files if n.lower().endswith(".fxp")]
    if len(packages) != 1:
        raise SystemExit("expected one .fxp in the archive, found %r" % list(files))
    return packages[0], files[packages[0]]


def main(argv):
    game = None
    out = os.environ.get("F4SHADER_WORK") or os.path.join(REPO, ".local", "shaders")
    args = argv[1:]
    while args:
        a = args.pop(0)
        if a == "--game":
            game = args.pop(0)
        elif a == "--out":
            out = args.pop(0)
        else:
            print(__doc__)
            return 2
    if not game:
        raise SystemExit("--game is needed: the folder of your Fallout 4, version 1.10.163 or 1.11.240")
    out = safe_output(out)
    inventory = load_module("shader_inventory", os.path.join(os.path.dirname(HERE), "shader_inventory.py"))
    other = False   # the archive is whole, but of a version of the game that is not known here
    try:
        name, data = load_package(game)
        blocks, problem = inventory.walk(data)
        if problem:
            raise SystemExit("package walk failed: " + problem)
        expected = inventory.expected_for(len(blocks))
        if len(expected) != len(blocks):
            other = True
            raise SystemExit("the package has %d blocks, the loader reads %d" % (len(blocks), len(expected)))
    except (Exception, SystemExit) as error:   # code 3: it is the game's archive, nothing else; 4: that of another version (rhi/setup/setup.ps1 tells the player so)
        print("the game's shader archive cannot be used: %s: %s" % (type(error).__name__, error), file=sys.stderr)
        return 4 if other else 3
    os.makedirs(os.path.join(out, "blobs"), exist_ok=True)
    records = []
    unique = {}
    for index, block in enumerate(blocks):
        group, family, _source = expected[index]
        family = family.split("@")[0].replace("_vs", "").replace("_ps", "")
        for record in block["records"]:
            blob = data[record["blob_offset"]:record["blob_offset"] + record["size"]]
            digest = hashlib.md5(blob).hexdigest()
            stable = "%s_%s_%08x" % (family, record["stage"], record["id"])
            records.append({
                "name": stable, "block": index, "group": group, "family": family, "stage": record["stage"],
                "index": record["index"], "id": record["id"],
                "shaderDesc": None if record["desc"] is None else "0x%016x" % record["desc"],
                "constantTable": record["table"].hex(), "constantGroups": list(record["groups"][:3]),
                "size": record["size"], "md5": digest, "sha256": hashlib.sha256(blob).hexdigest()})
            if digest not in unique:
                unique[digest] = {"md5": digest, "stage": record["stage"], "size": record["size"], "name": stable,
                                  "family": family, "group": group, "records": []}
                with open(os.path.join(out, "blobs", digest + ".dxbc"), "wb") as handle:
                    handle.write(blob)
            unique[digest]["records"].append(stable)
    names = [r["name"] for r in records]
    if len(set(names)) != len(names):
        raise SystemExit("record names are not unique")
    with open(os.path.join(out, "manifest.json"), "w", encoding="ascii", newline="\n") as handle:
        json.dump({"package": name, "bytes": len(data), "md5": hashlib.md5(data).hexdigest(), "records": records},
                  handle, indent=0)
    with open(os.path.join(out, "unique.json"), "w", encoding="ascii", newline="\n") as handle:
        json.dump(list(unique.values()), handle, indent=0)
    print("%s: %d bytes, %d blocks, %d records, %d distinct blobs -> %s" % (
        name, len(data), len(blocks), len(records), len(unique), out))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
