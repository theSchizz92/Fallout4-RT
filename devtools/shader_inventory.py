#!/usr/bin/env python3
"""Inventory of the compiled shaders in Fallout 4's shader package (ShadersFX/Shaders011.fxp).

Usage:
    python -I devtools/shader_inventory.py <Shaders011.fxp> [out.tsv] [--summary-only]

The package is read the way the game reads it (check S1 Inventory; see docs/shader_inventory.md):

  package := block*                      (no file header, no directory, no padding)
  block   := u32 nVS, u32 nHS, u32 nDS, u32 nPS, u32 nCS, then the records, stage by stage in that order
  record  := u32 0x11223344, u32 size, u32 id,
             [u64 shaderDesc]            (every stage except the pixel stage)
             u8 constantTable[32], u8 constantGroupSize[3], u8 unread, u8 bytecode[size]
          |  u32 (anything else)         (a 4-byte placeholder: the loader makes no shader for it)

Loader sources: BSShader::Load 0x142891450 (five counts, five lists), the per-stage readers 0x141d10580 (vertex),
0x141d10880 (hull), 0x141d10a30 (domain), 0x141d10d40 (pixel), 0x141d10fb0 (compute), BSComputeShader's reader
0x1428dce00, the renderer's own reader 0x141d120f0, and the block order of BSShaderManager::Initialize 0x1427d4f90 and
the image-space set-up 0x1427db4d0.

The script writes one row per record (to out.tsv, or to the console) and then a summary: totals per family and stage,
the number of unique blobs, and a statement that every byte is accounted for, or which bytes are not. The exit code
is 0 only when the walk is exact and every check passes. It only reads the package; its output holds facts about
the shaders (ids, sizes, hashes, register numbers, semantic names), never bytecode.
"""
import hashlib
import re
import struct
import sys
from collections import Counter, OrderedDict, defaultdict

MAGIC = 0x11223344
STAGES = ("vs", "hs", "ds", "ps", "cs")
# The record header: magic (4) + size (4) + id (4) [+ shaderDesc (8)] + constantTable (32) + group sizes (4).
HEADER_BYTES = {"vs": 56, "hs": 56, "ds": 56, "ps": 48, "cs": 56}
# The program type in a DXBC shader chunk's version token.
PROGRAM_TYPE = {0: "ps", 1: "vs", 2: "gs", 3: "hs", 4: "ds", 5: "cs"}

# The blocks in the order the game reads them. (group, name, source of the name)
# The first twelve are the BSShader objects of BSShaderManager::Initialize, named by the string each constructor
# gives BSShader::BSShader.
MAIN_SHADERS = [
    ("BloodSplatter", "0x142832b20"), ("DistantTree", "0x142889380"), ("Particle", "0x1428bee80"),
    ("Sky", "0x14287abf0"), ("Effect", "0x142885410"), ("Lighting", "0x14289ccf0"),
    ("Utility", "0x1428ba060"), ("Water", "0x14288bc50"), ("DFPrepass", "0x142861e80"),
    ("DFLight", "0x1428c0130"), ("DFComposite", "0x1428761e0"), ("FaceCustomization", "0x1428839a0"),
]
# BSComputeShader objects read between the main shaders and the image-space set (name string, creating function).
COMPUTE_BEFORE = [
    ("DFTiledLighting", "0x14286dc90"), ("DFDecalsCS", "0x142860300"), ("MeshCombinerCompute", "0x14286df30"),
    ("VertexBufferCopyCS", "0x14286df30"), ("IndexBufferOffsetCS", "0x14286df30"),
    ("MergeInstancedVertexBufferCopyCS", "0x14286df30"),
]
# The BSImagespaceShader objects in the order 0x1427db4d0 constructs them (each constructor loads its own block),
# without the "BSImagespaceShader" prefix of the class name. The number is the slot in ImageSpaceManager's list.
IMAGESPACE = """GammaCorrectLUT:15 FXAA:17 Copy:72 CopyScaleBias:73 CopyVisAlpha:74 Refraction:80 DoubleVision:81 TextureMask:82
DepthOfField:86 BokehDepthOfFieldPass1:89 BokehDepthOfFieldPass2:90 BokehDepthOfFieldPass3:91
BokehDepthOfFieldPass4:92 BokehDepthOfFieldPass4Fogged:93 DistantBlur:94 FullScreenColor:205 Map:83 RadialBlur:96
RadialBlurMedium:97 RadialBlurHigh:98 GreyScale:75 DownsampleDepth:76 CopyStencil:77 CopyWaterMask:78
CopyShadowMapToArray:79 HDRTonemapBlendCinematic:99 HDRTonemapBlendCinematicFade:100 HDRDownSample16:101
HDRDownSample4:102 HDRDownSample16Lum:103 HDRDownSample4RGB2Lum:104 HDRDownSample4LightAdapt:106
HDRDownSample4LumClamp:105 HDRDownSample16LightAdapt:108 HDRDownSample16LumClamp:107 HDRDownSample4CS:109
HDRDownSample64RGB2LumCS:110 HDRDownSample4LumCS:111 HDRDownSample16LumCS:112 HDRDownSample2LightAdaptCS:113
Blur3:114 Blur5:115 Blur7:116 Blur9:117 Blur11:118 Blur13:119 Blur15:120 HDRBlurX15_320CS:121
HDRBlurX15_480CS:122 HDRBlurX15_1024CS:123 NonHDRBlur3:124 NonHDRBlur5:125 NonHDRBlur7:126 NonHDRBlur9:127
NonHDRBlur11:128 NonHDRBlur13:129 NonHDRBlur15:130 BrightPassBlur3:131 BrightPassBlur5:132 BrightPassBlur7:133
BrightPassBlur9:134 BrightPassBlur11:135 BrightPassBlur13:136 BrightPassBlur15:137 BrightPassHDRBlurY15_180CS:138
BrightPassHDRBlurY15_270CS:139 BrightPassHDRBlurY15_1024CS:140 WaterDisplacementClearSimulation:141
WaterDisplacementTexOffset:142 WaterDisplacementWadingRipple:143 WaterDisplacementRainRipple:144
WaterWadingHeightmap:145 WaterRainHeightmap:146 WaterBlendHeightmaps:147 WaterSmoothHeightmap:148
WaterDisplacementNormals:149 NoiseScrollAndBlend:150 NoiseNormalmap:151 LocalMap:152 LocalMapCompanion:153
AlphaBlend:154 PipboyScreen:155 HUDGlass:156 HUDGlassDropShadow:157 HUDGlassBlurY:158 HUDGlassBlurX:159
HUDGlassMarkers:160 HUDGlassClear:206 HUDGlassCopy:207 VatsTargetDebug:161 VatsTarget:162 ModMenuEffect:163
ModMenuGlowComposite:164 AmbientOcclusion:165 AmbientOcclusionBlur:166 VLSSpotLight:167 VLSApplication:168
VLSComposite:169 VLSSliceCoord:170 VLSSliceInterp:171 VLSSliceStencil:172 VLSSliceScatterRay:173
VLSSliceScatterInterp:174 VLSScatterAccum:175 SAOCameraZ:176 SAOMinify:177 SAORawAO:178 SAOBlurH:179 SAOBlurV:180
SAORawAOEditor:181 SAOCameraZCS:182 SAOMinifyCS:183 SAOCameraAndMipsZCS:184 SAOMipsZCS:185 SAORawAOCS:186
SAOBlurHCS:187 SAOBlurVCS:188 MotionBlur:189 TemporalAA:190 TemporalAAPipboy:191 TemporalAAPowerArmorPipboy:192
GammaCorrect:14 GammaLinearize:193 GammaCorrectResize:16 Sunbeams:194 SSLRRaytracing:196 SSLRBlurH:197
SSLRBlurV:198 SSLRPrepass:195 DepthOfFieldFogged:87 DepthOfFieldSplitScreen:88 DistantBlurFogged:95 LensFlare:199
RainSplash:200 RainSplashUpdate:201 RainSplashDraw:202 LensFlareVisibility:203 UpsampleDynamicResolution:204
BlurY3_270CS:208 BlurY5_270CS:209 BlurY7_270CS:210 BlurY9_270CS:211 BlurY11_270CS:212 BlurY13_270CS:213
BlurY15_270CS:214 BlurX3_480CS:216 BlurX5_480CS:217 BlurX7_480CS:218 BlurX9_480CS:219 BlurX11_480CS:220
BlurX13_480CS:221 BlurX15_480CS:222 BrightPassBlurY3_270CS:224 BrightPassBlurY5_270CS:225
BrightPassBlurY7_270CS:226 BrightPassBlurY9_270CS:227 BrightPassBlurY11_270CS:228 BrightPassBlurY13_270CS:229
BrightPassBlurY15_270CS:230""".split()
# The six blocks BSGraphics::Renderer reads for itself in 0x141d120f0; they have no names in the loader, so they are
# named by the globals that receive the shaders (vertex shader global / pixel shader global).
RENDERER_OWN = [
    "Renderer0_vs@0x1461ddbf0", "Renderer1_vs@0x1461ddbf8_ps@0x1461ddc00", "Renderer2_vs@0x1461ddc40",
    "Renderer3_vs@0x1461ddc48_ps@0x1461ddc50", "Renderer4_vs@0x1461ddc08", "Renderer5_vs@0x1461ddc10_ps@0x1461ddc18",
]
COMPUTE_AFTER = [("DismemberCS", "0x14283afd0"), ("SkinnedDecalCS", "0x1428604b0")]


def expected_blocks():
    blocks = [("BSShader", name, "constructor " + ctor) for name, ctor in MAIN_SHADERS]
    blocks += [("BSComputeShader", name, "created in " + fn) for name, fn in COMPUTE_BEFORE]
    for item in IMAGESPACE:
        name, slot = item.split(":")
        blocks.append(("ImageSpace", name, "0x1427db4d0" + ("" if slot == "?" else ", effect slot " + slot)))
    blocks += [("RendererOwn", name, "0x141d120f0") for name in RENDERER_OWN]
    blocks += [("BSComputeShader", name, "created in " + fn) for name, fn in COMPUTE_AFTER]
    return blocks


def expected_for(count):
    """The blocks of a package that has `count` of them. 1.11.240 has one image space block more than 1.10.163, before
    the cinematic tone map (found by Afterglow, https://github.com/local-ai-demon/afterglow, MIT)."""
    blocks = expected_blocks()
    if count == len(blocks) + 1:
        at = [b[1] for b in blocks].index("HDRTonemapBlendCinematic")
        blocks.insert(at, ("ImageSpace", "Added1_11", blocks[at][2]))
    return blocks


# Opcodes of the shader chunk's token stream (d3d11TokenizedProgramFormat.hpp numbering).
OP_CUSTOMDATA = 53
OP_DCL_RESOURCE, OP_DCL_CONSTANT_BUFFER, OP_DCL_SAMPLER = 88, 89, 90
OP_DCL_THREAD_GROUP = 155
OP_DCL_UAV_TYPED, OP_DCL_UAV_RAW, OP_DCL_UAV_STRUCTURED = 156, 157, 158
OP_DCL_RESOURCE_RAW, OP_DCL_RESOURCE_STRUCTURED = 161, 162
# Declarations and phase markers: not counted as instructions.
NOT_INSTRUCTIONS = set(range(88, 108)) | {OP_CUSTOMDATA, 113, 114, 115, 116} | set(range(143, 163))
DIMENSION = {1: "buffer", 2: "tex1d", 3: "tex2d", 4: "tex2dms", 5: "tex3d", 6: "texcube", 7: "tex1darray",
             8: "tex2darray", 9: "tex2dmsarray", 10: "texcubearray"}


def cstring(data, start):
    end = data.find(b"\0", start)
    return data[start:end].decode("ascii", "replace")


def parse_shader_chunk(body, info):
    """Walks the token stream: counts instructions and collects the resource declarations."""
    tokens = struct.unpack_from("<%dI" % (len(body) // 4), body, 0)
    version = tokens[0]
    info["stage"] = PROGRAM_TYPE.get(version >> 16, "?")
    info["model"] = "%d.%d" % ((version >> 4) & 15, version & 15)
    if tokens[1] != len(tokens):
        info["problems"].append("shader chunk length token differs from the chunk size")
        return
    position = 2
    instructions = 0
    while position < len(tokens):
        token = tokens[position]
        opcode = token & 0x7ff
        length = tokens[position + 1] if opcode == OP_CUSTOMDATA else (token >> 24) & 0x7f
        if length == 0 or position + length > len(tokens):
            info["problems"].append("token stream does not walk to the end of the shader chunk")
            return
        if opcode not in NOT_INSTRUCTIONS:
            instructions += 1
        elif opcode == OP_CUSTOMDATA:
            if token >> 11 == 3:
                info["resources"].append(("icb", None, "%d vec4" % ((length - 2) // 4)))
        elif opcode == OP_DCL_THREAD_GROUP:
            info["thread_group"] = tokens[position + 1:position + 4]
        elif opcode in (OP_DCL_RESOURCE, OP_DCL_CONSTANT_BUFFER, OP_DCL_SAMPLER, OP_DCL_UAV_TYPED, OP_DCL_UAV_RAW,
                        OP_DCL_UAV_STRUCTURED, OP_DCL_RESOURCE_RAW, OP_DCL_RESOURCE_STRUCTURED):
            # Shader model 5.0 form: opcode, operand token (no extension), register, then the opcode's own data.
            if token >> 31 or tokens[position + 1] >> 31:
                info["problems"].append("extended declaration token (not decoded)")
            else:
                register = tokens[position + 2]
                if opcode == OP_DCL_CONSTANT_BUFFER:
                    info["cbuffers"].append((register, tokens[position + 3], bool((token >> 11) & 1)))
                elif opcode == OP_DCL_SAMPLER:
                    info["resources"].append(("s", register, "comparison" if (token >> 11) & 15 == 1 else ""))
                elif opcode == OP_DCL_RESOURCE:
                    info["resources"].append(("t", register, DIMENSION.get((token >> 11) & 31, "?")))
                elif opcode == OP_DCL_RESOURCE_RAW:
                    info["resources"].append(("t", register, "bytebuffer"))
                elif opcode == OP_DCL_RESOURCE_STRUCTURED:
                    info["resources"].append(("t", register, "structured:%d" % tokens[position + 3]))
                elif opcode == OP_DCL_UAV_TYPED:
                    info["resources"].append(("u", register, "rw" + DIMENSION.get((token >> 11) & 31, "?")))
                elif opcode == OP_DCL_UAV_RAW:
                    info["resources"].append(("u", register, "rwbytebuffer"))
                elif opcode == OP_DCL_UAV_STRUCTURED:
                    info["resources"].append(("u", register, "rwstructured:%d" % tokens[position + 3]))
        position += length
    info["instructions"] = instructions


def parse_dxbc(blob):
    """Summary facts of one DXBC container.

    The shipped package is stripped: its containers have no RDEF (reflection) and no STAT chunk, so constant buffers
    and resources come from the declarations in the shader chunk (registers and sizes, no names) and the instruction
    count is counted from the token stream. RDEF and STAT are still read when a container has them.
    """
    info = {"ok": False, "model": "", "stage": "", "instructions": None, "stat": None, "cbuffers": [],
            "resources": [], "chunks": [], "inputs": [], "names": [], "problems": [], "thread_group": None}
    if len(blob) < 32 or blob[:4] != b"DXBC":
        return info
    total, count = struct.unpack_from("<II", blob, 24)
    info["ok"] = total == len(blob)
    for offset in struct.unpack_from("<%dI" % count, blob, 32):
        tag = blob[offset:offset + 4].decode("ascii", "replace")
        size = struct.unpack_from("<I", blob, offset + 4)[0]
        body = blob[offset + 8:offset + 8 + size]
        info["chunks"].append(tag)
        if tag in ("SHEX", "SHDR"):
            parse_shader_chunk(body, info)
        elif tag == "STAT":
            info["stat"] = struct.unpack_from("<I", body, 0)[0]
        elif tag == "ISGN":
            n = struct.unpack_from("<I", body, 0)[0]
            for i in range(n):
                name, semantic_index = struct.unpack_from("<II", body, 8 + 24 * i)
                info["inputs"].append("%s%d" % (cstring(body, name), semantic_index))
        elif tag == "RDEF":
            cb_count, cb_offset, bind_count, bind_offset = struct.unpack_from("<4I", body, 0)
            for i in range(cb_count):
                name, _vars, _var_offset, cb_size, _flags, _kind = struct.unpack_from("<6I", body, cb_offset + 24 * i)
                info["names"].append("%s:%d" % (cstring(body, name), cb_size))
            for i in range(bind_count):
                name, _kind, _ret, _dim, _samples, point, _n, _flags = struct.unpack_from(
                    "<8I", body, bind_offset + 32 * i)
                info["names"].append("%s@%d" % (cstring(body, name), point))
    return info


def walk(data):
    """Reads the package as the loader does. Returns (blocks, problem); problem is None when the end is exact."""
    blocks = []
    position = 0
    while position < len(data):
        if position + 20 > len(data):
            return blocks, "bytes 0x%x..0x%x: %d trailing bytes, too few for a block header" % (
                position, len(data), len(data) - position)
        counts = struct.unpack_from("<5I", data, position)
        block = {"offset": position, "counts": counts, "records": [], "placeholders": Counter(),
                 "placeholder_values": Counter()}
        start = position
        position += 20
        for stage, count in zip(STAGES, counts):
            for index in range(count):
                if position + 4 > len(data):
                    return blocks, "block at 0x%x runs past the end of the file (not a block header?)" % start
                magic = struct.unpack_from("<I", data, position)[0]
                if magic != MAGIC:
                    # The loader reads the four bytes, sees no magic and returns no shader.
                    block["placeholders"][stage] += 1
                    block["placeholder_values"][magic] += 1
                    position += 4
                    continue
                size, shader_id = struct.unpack_from("<II", data, position + 4)
                header = HEADER_BYTES[stage]
                if position + header + size > len(data):
                    return blocks, "record at 0x%x (block 0x%x) runs past the end of the file" % (position, start)
                cursor = position + 12
                desc = None
                if stage != "ps":
                    desc = struct.unpack_from("<Q", data, cursor)[0]
                    cursor += 8
                block["records"].append({
                    "stage": stage, "index": index, "offset": position, "id": shader_id, "desc": desc,
                    "table": data[cursor:cursor + 32], "groups": data[cursor + 32:cursor + 36],
                    "blob_offset": position + header, "size": size,
                })
                position += header + size
        block["end"] = position
        blocks.append(block)
    return blocks, None


def format_cbuffers(info):
    return ";".join("b%d[%d]%s" % (register, size, "dyn" if dynamic else "")
                    for register, size, dynamic in sorted(info["cbuffers"]))


def format_resources(info):
    parts = []
    for kind, register, note in sorted(info["resources"], key=lambda r: (r[0], -1 if r[1] is None else r[1])):
        text = kind if register is None else "%s%d" % (kind, register)
        parts.append(text + (":" + note if note else ""))
    if info["thread_group"]:
        parts.append("threads=%dx%dx%d" % tuple(info["thread_group"]))
    return ";".join(parts)


def spans(values):
    """The range of a collection of integers as text: '6' or '6..12'."""
    values = sorted(set(values))
    if not values:
        return "-"
    return str(values[0]) if len(values) == 1 else "%d..%d" % (values[0], values[-1])


def main(argv):
    arguments = [a for a in argv[1:] if not a.startswith("--")]
    summary_only = "--summary-only" in argv
    if not arguments:
        print(__doc__)
        return 2
    data = open(arguments[0], "rb").read()
    table_out = None
    if len(arguments) > 1:
        table_out = open(arguments[1], "w", encoding="ascii", errors="replace", newline="\n")
    blocks, problem = walk(data)

    expected = expected_blocks()
    named = len(blocks) == len(expected)
    for index, block in enumerate(blocks):
        if named:
            block["group"], block["name"], block["source"] = expected[index]
            shape = tuple(bool(c) for c in block["counts"])
            if block["group"] == "BSComputeShader" or block["name"].endswith("CS"):
                named = named and shape == (False, False, False, False, True)
        else:
            break
    if not named:
        for index, block in enumerate(blocks):
            block["group"], block["name"], block["source"] = "Unknown", "Block%03d" % index, "not the known layout"

    def emit(line):
        if table_out:
            table_out.write(line + "\n")
        elif not summary_only:
            print(line)

    emit("\t".join(["block", "group", "family", "nameSource", "stage", "index", "id", "shaderDesc",
                    "constantGroupSizes", "constantTable", "recordOffset", "blobSize", "md5", "model", "chunks",
                    "instructions", "cbuffers", "resources", "inputs", "reflectionNames"]))
    hashes = set()
    total_stage = Counter()
    group_stage = defaultdict(Counter)
    family = OrderedDict()
    checks = Counter()
    blob_bytes = header_bytes = placeholder_bytes = 0
    blob_offsets = set()
    models = Counter()
    chunk_sets = Counter()
    group_fit = Counter()
    with_reflection = with_stat = 0
    for index, block in enumerate(blocks):
        key = block["name"] if block["group"] != "ImageSpace" else "ImageSpace (all blocks)"
        entry = family.setdefault(key, {
            "group": block["group"], "stage": Counter(), "hashes": set(), "placeholders": Counter(), "bytes": 0,
            "blocks": 0, "instructions": defaultdict(list), "declared": defaultdict(Counter),
            "stored": defaultdict(lambda: [set(), set(), set()]), "resources": defaultdict(Counter),
            "ids": defaultdict(set), "descs": defaultdict(set), "table_used": defaultdict(set),
            "stage_hashes": defaultdict(set), "members": []})
        entry["blocks"] += 1
        entry["placeholders"].update(block["placeholders"])
        placeholder_bytes += 4 * sum(block["placeholders"].values())
        header_bytes += 20
        seen_ids = set()
        shape = "".join("%s%d" % (s, n) for s, n in zip(STAGES, block["counts"]) if n)
        entry["members"].append((block["name"], shape))
        for record in block["records"]:
            blob = data[record["blob_offset"]:record["blob_offset"] + record["size"]]
            info = parse_dxbc(blob)
            digest = hashlib.md5(blob).hexdigest()
            stage = record["stage"]
            hashes.add(digest)
            blob_offsets.add(record["blob_offset"])
            blob_bytes += record["size"]
            header_bytes += HEADER_BYTES[stage]
            total_stage[stage] += 1
            group_stage[block["group"]][stage] += 1
            entry["stage"][stage] += 1
            entry["hashes"].add(digest)
            entry["stage_hashes"][stage].add(digest)
            entry["bytes"] += record["size"]
            entry["ids"][stage].add(record["id"])
            if record["desc"] is not None:
                entry["descs"][stage].add(record["desc"])
            entry["table_used"][stage].add(sum(1 for b in record["table"] if b != 0xff))
            if info["instructions"] is not None:
                entry["instructions"][stage].append(info["instructions"])
            if (stage, record["id"]) in seen_ids:
                checks["a (stage, id) pair repeats inside one block"] += 1
            seen_ids.add((stage, record["id"]))
            models[info["model"]] += 1
            chunk_sets[(stage, " ".join(info["chunks"]))] += 1
            with_reflection += "RDEF" in info["chunks"]
            with_stat += info["stat"] is not None
            if not info["ok"]:
                checks["blob is not a DXBC container of the recorded size"] += 1
            if info["stage"] != stage:
                checks["DXBC program type differs from the list the record is in"] += 1
            for text in info["problems"]:
                checks[text] += 1
            declared = {}
            for register, size, _dynamic in info["cbuffers"]:
                entry["declared"][(stage, register)][size] += 1
                declared[register] = size
            for kind, register, note in info["resources"]:
                entry["resources"][stage][kind] = max(entry["resources"][stage][kind],
                                                      sum(1 for r in info["resources"] if r[0] == kind))
            for slot in range(3):
                stored = record["groups"][slot]
                entry["stored"][stage][slot].add(stored)
                size = declared.get(slot, 0)
                if stored == size:
                    group_fit["equal" if stored else "both absent"] += 1
                elif stored > size:
                    group_fit["stored larger than declared" if size else "stored, buffer not declared"] += 1
                else:
                    group_fit["%s: declared but stored %d" % (stage, stored)] += 1
            emit("\t".join([
                str(index), block["group"], block["name"], block["source"], stage, str(record["index"]),
                "0x%08x" % record["id"], "-" if record["desc"] is None else "0x%016x" % record["desc"],
                "%d/%d/%d" % tuple(record["groups"][:3]), record["table"].hex(), "0x%x" % record["offset"],
                str(record["size"]), digest[:8], info["model"], "+".join(info["chunks"]),
                "" if info["instructions"] is None else str(info["instructions"]),
                format_cbuffers(info), format_resources(info), ",".join(info["inputs"]), ";".join(info["names"])]))
    if table_out:
        table_out.close()

    out = []
    out.append("package: %d bytes, %d blocks, %s" % (
        len(data), len(blocks),
        "block order matches the loader's %d blocks" % len(expected) if named else
        "BLOCKS DIFFER from the loader's %d: families are not named" % len(expected)))
    out.append("")
    out.append("totals per family (records per stage; 'absent' are the 4-byte placeholders the loader skips)")
    out.append("%-16s %-33s %5s %4s %4s %5s %4s %7s %6s %6s %10s" % (
        "group", "family", "vs", "hs", "ds", "ps", "cs", "records", "unique", "absent", "blob bytes"))
    for name, entry in family.items():
        out.append("%-16s %-33s %5d %4d %4d %5d %4d %7d %6d %6d %10d" % (
            (entry["group"], name if entry["blocks"] == 1 else "(all %d blocks)" % entry["blocks"]) +
            tuple(entry["stage"][s] for s in STAGES) +
            (sum(entry["stage"].values()), len(entry["hashes"]), sum(entry["placeholders"].values()),
             entry["bytes"])))
    out.append("")
    out.append("totals per group and stage")
    for group, counter in group_stage.items():
        out.append("  %-16s %s  total %d" % (group, " ".join("%s=%d" % (s, counter[s]) for s in STAGES),
                                             sum(counter.values())))
    out.append("  %-16s %s  total %d" % ("ALL", " ".join("%s=%d" % (s, total_stage[s]) for s in STAGES),
                                         sum(total_stage.values())))
    out.append("")
    out.append("unique blobs (MD5 of the bytecode): %d of %d" % (len(hashes), sum(total_stage.values())))
    out.append("shader models: " + ", ".join("%s x%d" % (m or "none", n) for m, n in sorted(models.items())))
    out.append("container chunks: " + "; ".join("%s [%s] x%d" % (s, c, n) for (s, c), n in sorted(chunk_sets.items())))
    out.append("containers with reflection (RDEF): %d; with statistics (STAT): %d" % (with_reflection, with_stat))
    for name, entry in family.items():
        if entry["blocks"] > 1:
            out.append("")
            out.append("%s, in load order (a vs/ps pair unless marked)" % name)
            text = ", ".join(n if shape == "vs1ps1" else "%s[%s]" % (n, shape) for n, shape in entry["members"])
            while text:
                cut = text.rfind(", ", 0, 116) + 1 if len(text) > 116 else len(text)
                out.append("  " + text[:cut].strip())
                text = text[cut:].strip()
    out.append("")
    out.append("per family and stage: ids, descriptors, instructions, constant buffers, resources")
    out.append("  (declared = dcl_constantbuffer size in 16-byte rows, as 'rows xrecords'; stored = the record's three")
    out.append("   constant-group bytes; t/s/u = most textures, samplers, unordered-access views in one shader)")
    for name, entry in family.items():
        out.append("  " + name)
        for stage in STAGES:
            if not entry["stage"][stage]:
                continue
            ids = entry["ids"][stage]
            bits = 0
            for value in ids:
                bits |= value
            counted = entry["instructions"][stage]
            line = "    %s: %d records, %d unique blobs, %d distinct ids (OR of ids 0x%08x)" % (
                stage, entry["stage"][stage], len(entry["stage_hashes"][stage]), len(ids), bits)
            if stage != "ps":
                descs = entry["descs"][stage]
                line += ", %d distinct shaderDesc" % len(descs)
            out.append(line)
            out.append("        instructions %s (sum %d); constantTable bytes not 0xff %s; stored groups %s" % (
                spans(counted), sum(counted), spans(entry["table_used"][stage]),
                "/".join(spans(values) for values in entry["stored"][stage])))
            buffers = []
            for (cb_stage, register), sizes in sorted(entry["declared"].items()):
                if cb_stage == stage:
                    buffers.append("b%d %s rows x%d" % (register, spans(sizes), sum(sizes.values())))
            resources = entry["resources"][stage]
            out.append("        declared: %s; most t/s/u %d/%d/%d%s" % (
                ", ".join(buffers) or "no constant buffer", resources["t"], resources["s"], resources["u"],
                ", immediate constant buffer" if resources["icb"] else ""))
    out.append("")
    out.append("stored constant-group size against the dcl_constantbuffer size at registers b0..b2: " +
               ", ".join("%s %d" % kv for kv in sorted(group_fit.items())))
    out.append("")
    out.append("checks")
    scan = [m.start() for m in re.finditer(b"DXBC", data)]
    out.append("  cross-check, plain scan for 'DXBC': %d hits; %d are not the start of a walked blob; %d walked blobs "
               "were not hit" % (len(scan), len([o for o in scan if o not in blob_offsets]),
                                 len(blob_offsets - set(scan))))
    for text, n in sorted(checks.items()):
        out.append("  FAILED x%d: %s" % (n, text))
    if not checks:
        out.append("  every blob is a DXBC container whose size field equals the record's size and whose program type "
                   "is the stage of its list;")
        out.append("  every shader chunk's token stream walks exactly to its end; no (stage, id) repeats in a block")
    values = Counter()
    for block in blocks:
        values.update(block["placeholder_values"])
    out.append("  placeholder values: " + (", ".join("0x%08x x%d" % kv for kv in sorted(values.items())) or "none"))
    accounted = header_bytes + placeholder_bytes + blob_bytes
    out.append("  bytes: block and record headers %d + placeholders %d + bytecode %d = %d of %d" % (
        header_bytes, placeholder_bytes, blob_bytes, accounted, len(data)))
    if problem:
        out.append("  NOT UNDERSTOOD: " + problem)
    elif accounted == len(data):
        out.append("  every byte of the file is accounted for (the walk ends exactly at the end of the file)")
    else:
        out.append("  NOT UNDERSTOOD: %d bytes are outside the walked records" % (len(data) - accounted))
    print("\n".join(out))
    return 0 if not problem and not checks and accounted == len(data) and named else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
