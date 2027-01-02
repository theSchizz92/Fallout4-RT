"""The game's shader package (ShadersFX\\Shaders011.fxp inside "Fallout4 - Shaders.ba2") and the layer's replacement
package (f4rhi_shaders.bin, rhi/native/n11_dxil.h), as tables the generators use.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import shader_inventory as inv  # noqa: E402

from . import ba2
from .cachefile import fnv, ShaderSum, shader_key


class Shader:
    __slots__ = ("family", "group", "block", "stage", "id", "desc", "fnv", "size", "inputs", "orig", "dxil", "key_orig", "key_dxil", "offset")

    def __repr__(self):
        return "%s.%s.%x" % (self.family, self.stage, self.id)


def load_fxp(data_dir=None, fxp_path=None):
    """The bytes of the package: a loose file wins over the archive, as in the game."""
    if fxp_path:
        return open(fxp_path, "rb").read()
    loose = os.path.join(data_dir, "ShadersFX", "Shaders011.fxp")
    if os.path.isfile(loose):
        return open(loose, "rb").read()
    found = None
    for path in ba2.archives(data_dir):
        for name, read in ba2.files(path, ("shaders011.fxp",)):
            found = read()   # a later archive overrides an earlier one
    if found is None:
        raise SystemExit("no ShadersFX\\Shaders011.fxp under " + data_dir)
    return found


class Package:
    """Every shader of the game's package, by family and by the hash of its bytecode."""

    def __init__(self, data):
        self.data = data
        blocks, problem = inv.walk(data)
        self.problem = problem
        expected = inv.expected_for(len(blocks))
        self.named = len(blocks) == len(expected)
        self.shaders = []
        self.by_fnv = {}
        self.families = {}
        for number, block in enumerate(blocks):
            group, name = (expected[number][0], expected[number][1]) if self.named else ("Unknown", "Block%03d" % number)
            fam = self.families.setdefault(name, {"group": group, "block": number, "vs": {}, "ps": {}, "hs": {}, "ds": {}, "cs": {}})
            for r in block["records"]:
                s = Shader()
                s.family, s.group, s.block, s.stage, s.id, s.desc = name, group, number, r["stage"], r["id"], r["desc"]
                s.offset, s.size = r["blob_offset"], r["size"]
                blob = data[s.offset:s.offset + s.size]
                s.fnv = fnv(blob)
                s.orig = ShaderSum(blob)
                s.key_orig = shader_key(blob)
                s.dxil = None
                s.key_dxil = None
                s.inputs = None
                self.shaders.append(s)
                self.by_fnv.setdefault(s.fnv, []).append(s)
                fam[s.stage].setdefault(s.id, s)

    def blob(self, s):
        return self.data[s.offset:s.offset + s.size]

    def inputs(self, s):
        """The vertex shader's input signature: [(semantic, index, register, mask, component type)]."""
        if s.inputs is None:
            s.inputs = input_signature(self.blob(s))
        return s.inputs

    def attach_replacements(self, path, rt=False):
        """Reads f4rhi_shaders.bin: a shader with an entry gets the sums of its DXIL form. Returns (entries, used, tag)."""
        data = open(path, "rb").read()
        magic, version, entries, content, model, _r, build = struct.unpack_from("<8sIIQII32s", data, 0)
        if magic[:6] != b"N11SHD":
            raise SystemExit(path + " is not a shader package of the layer")
        used = 0
        extra = 0
        for i in range(entries):
            key, osize, off, size, family, osum, srv, cb, smp, uav, stage, ext, flags = struct.unpack_from("<QIIII16sQIIIBBH", data, 64 + 64 * i)
            if flags & 1:
                extra += 1
                if not rt:
                    continue
            for s in self.by_fnv.get(key, ()):
                if s.size == osize:
                    blob = data[off:off + size]
                    s.dxil = ShaderSum(blob)
                    s.key_dxil = shader_key(blob)
                    used += 1
        tag = ((content ^ content >> 32) & 0xFFFFFFFF) ^ (0x52540000 if (rt and extra) else 0) | 1
        return entries, used, tag, content


def input_signature(blob):
    out = []
    total, count = struct.unpack_from("<II", blob, 24)
    for offset in struct.unpack_from("<%dI" % count, blob, 32):
        if blob[offset:offset + 4] in (b"ISGN", b"ISG1"):
            body = blob[offset + 8:offset + 8 + struct.unpack_from("<I", blob, offset + 4)[0]]
            n = struct.unpack_from("<I", body, 0)[0]
            for i in range(n):
                name, index, sysval, ctype, reg, mask, rw = struct.unpack_from("<IIIIIBB", body, 8 + 24 * i)
                end = body.find(b"\0", name)
                out.append((body[name:end].decode("ascii"), index, reg, mask, ctype, sysval))
    return out
