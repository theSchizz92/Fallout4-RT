// The census of distant-LOD shapes (F4RHI_LODCENSUS=1, default off; needs F4RHI_CASTERS=1). Part of f4rhi.cpp: included
// there after sun/casters.inl; RayViewBuild calls LodCensus once a frame, after CasterFeedLanded.
//
// What it is for. The ray tracing scene refuses distant LOD in two places (SceneGeometry: shader flags 33 "LOD
// landscape" and 34 "LOD objects"; the caster feed: the same flags), so nothing beyond the loaded cells casts a traced
// shadow. Before any of it is let in, this says what there is: how many LOD shapes are alive, of which kind, how large,
// whether our reader can take their meshes, and how the game cuts them by cell.
//
// What it reads, all of it on the frame thread, under the geometry life guard (LifeRead / LifeDead, sun\casters.inl),
// from the feed's list of live geometries (every BSGeometry the game has constructed and not destroyed):
//   - ReadGeometry, as the scene does: shader flags, type, triangle and vertex counts, vertex description, the CPU
//     pointers of the vertex and index data;
//   - the kind: flag 33 terrain LOD; flag 34 object LOD, "level 4" when shader flag 9 (cast shadows) is set, which
//     BGSDistantObjectBlock::Prepare (0x1407a8330) sets on blocks of level 4 only, otherwise "coarser"; tree LOD when
//     the shader property's class name (read from the executable's RTTI) holds "DistantTree";
//   - for a BSSubIndexTriShape (type 8), its BSGeometrySegmentData at +0x170: segments +0x18 (20 bytes each: start
//     index, triangles, parent, sub-segments, a byte that is non-zero while the segment is NOT drawn), the draw ranges
//     the game renders with +0x20 (8 bytes each: start index, triangles), their count +0x28, top-level segments +0x2c,
//     all segments +0x30. BGSTerrainNode::UpdateBlockVisibility (0x1407c65a0) turns the segment of each attached cell
//     off: "drawn" is what stands in for cells that are not loaded;
//   - the instanced distant objects (BSDistantObjectInstanceRenderer, the pointer at 0x146723068), which never pass
//     through an accumulator: object types, instance blocks, instances, triangles.
// Every offset above is from reading the game's source and has not been seen in the game: each pointer is asked of the
// memory manager before it is read (BadRead), each count is bounded, a segment table whose ranges do not fit the
// shape's triangle count is counted as "not understood" and left out, and every read sits in a fault guard.
// Nothing here changes what is drawn or traced. The index data of every LOD shape is walked once a census (a few
// million 16-bit reads): a millisecond or so on the frame thread every 600 frames, which is why this is a switch.

static bool RttiName(const void* vtable, char* out, size_t room)   // ".?AVBSSubIndexTriShape@@" for a vtable of the executable
{
    out[0] = 0;
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        if (!vtable || BadRead(static_cast<const char*>(vtable) - 8, 8)) return false;
        const char* loc = *(const char* const*)(static_cast<const char*>(vtable) - 8);   // RTTICompleteObjectLocator
        if (!loc || BadRead(loc, 0x18) || *(const UINT*)loc != 1) return false;          // signature 1: 64-bit, offsets from the image base
        const UINT td = *(const UINT*)(loc + 0xc); if (!td || td > 0x8000000) return false;
        const char* s = exe + td + 0x10; if (BadRead(s, 1)) return false;                // TypeDescriptor: the name follows two pointers
        size_t i = 0;
        for (; i + 1 < room && i < 96; ++i) { if (i && ((size_t)(s + i) & 0xfff) == 0 && BadRead(s + i, 1)) break; if (!s[i]) break; if ((unsigned char)s[i] < 32 || (unsigned char)s[i] > 126) return false; out[i] = s[i]; }
        out[i] = 0; return i > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
}
// The shader property's vtable and the three nodes above a geometry (null where there is none).
static bool LodAbove(const void* geometry, const void** propVtable, const void** above)
{
    *propVtable = nullptr; above[0] = above[1] = above[2] = nullptr;
    __try {
        const char* g = static_cast<const char*>(geometry);
        const char* prop = *(const char* const*)(g + 0x138); if (prop && !BadRead(prop, 8)) *propVtable = *(const void* const*)prop;
        const char* n = g;
        for (int k = 0; k < 3; ++k) { n = *(const char* const*)(n + 0x28); if (!n || BadRead(n, 0x130)) break; above[k] = n; }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); return false; }
}
// Can our reader take the mesh as the scene would (CopyMesh)? 0 yes, 1 no CPU pointers, 2 pointers to memory that cannot be read, 3 an index beyond the vertex count
static int LodProbe(const GeomRead* r, UINT stride)
{
    if (!r->vdata || !r->idata || !stride || !r->vertices || !r->triangles) return 1;
    if (BadRead(r->vdata, (size_t)r->vertices * stride) || BadRead(r->idata, (size_t)r->triangles * 6)) return 2;
    __try {
        const unsigned short* s = reinterpret_cast<const unsigned short*>(r->idata); const UINT n = r->triangles * 3;
        for (UINT i = 0; i < n; ++i) if (s[i] >= r->vertices) return 3;
        volatile unsigned char t = r->vdata[0]; t = r->vdata[(size_t)r->vertices * stride - 1]; (void)t;
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); return 2; }
}
struct LodSeg { UINT all, top, topOn, draws, perCount, segMin, segMax; UINT64 trisTop, trisOn, trisDrawn; UINT per[32]; unsigned char perOn[32]; };
// The segment table of a BSSubIndexTriShape. False: no table, or one this reading does not understand.
static bool LodSegRead(const void* geometry, UINT triangles, LodSeg* o)
{
    memset(o, 0, sizeof *o); o->segMin = ~0u;
    __try {
        const char* sd = *(const char* const*)(static_cast<const char*>(geometry) + 0x170); if (!sd || BadRead(sd, 0x40)) return false;
        const char* segs = *(const char* const*)(sd + 0x18); const char* draws = *(const char* const*)(sd + 0x20);
        const UINT nDraws = *(const UINT*)(sd + 0x28), nTop = *(const UINT*)(sd + 0x2c), nAll = *(const UINT*)(sd + 0x30);
        if (!segs || !nAll || nAll > 4096 || nTop > nAll || nDraws > nAll || BadRead(segs, (size_t)nAll * 0x14)) return false;
        if (nDraws && (!draws || BadRead(draws, (size_t)nDraws * 8))) return false;
        o->all = nAll; o->draws = nDraws;
        for (UINT i = 0; i < nAll; ++i) {
            const char* s = segs + (size_t)i * 0x14;
            const UINT start = *(const UINT*)s, tris = *(const UINT*)(s + 4), parent = *(const UINT*)(s + 8); const bool off = *(const unsigned char*)(s + 0x10) != 0;
            if (tris > triangles || start / 3 > triangles || start / 3 + tris > triangles) return false;   // not a range of this shape: the offsets are wrong
            if (parent != ~0u) { if (parent >= nAll) return false; continue; }                             // a sub-segment: its parent is counted
            ++o->top; o->trisTop += tris; if (!off) { ++o->topOn; o->trisOn += tris; }
            if (tris < o->segMin) o->segMin = tris; if (tris > o->segMax) o->segMax = tris;
            if (o->perCount < 32) { o->per[o->perCount] = tris; o->perOn[o->perCount] = off ? 0 : 1; ++o->perCount; }
        }
        for (UINT i = 0; i < nDraws; ++i) {
            const UINT start = *(const UINT*)(draws + (size_t)i * 8), tris = *(const UINT*)(draws + (size_t)i * 8 + 4);
            if (tris > triangles || start / 3 + tris > triangles) return false;
            o->trisDrawn += tris;
        }
        if (!o->top) return false;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); return false; }
}
struct LodInstanced { int state; UINT types, blocks, blocksCulled; UINT64 instances, shown, trisTypes, trisAll, trisShown; };   // state 0 no renderer, 1 read, 2 not understood
// BSDistantObjectInstanceRenderer: ObjectTypes (array: data +0, count +0x10) of { id, BSTriShape* +8, Blocks (array) +0x10 },
// 0x28 bytes each; a block is 0x30 bytes: instances +4, instances shown +8, state +0x28 (2: culled, not drawn).
static void LodInstancedRead(LodInstanced* o)
{
    memset(o, 0, sizeof *o);
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* r = GameNew() ? nullptr : *(const char* const*)(exe + 0x6723068); if (!r) return;
        o->state = 2; if (BadRead(r, 0x18)) return;
        const char* types = *(const char* const*)r; const UINT n = *(const UINT*)(r + 0x10);
        if (n > 4096 || (n && (!types || BadRead(types, (size_t)n * 0x28)))) return;
        for (UINT i = 0; i < n; ++i) {
            const char* t = types + (size_t)i * 0x28;
            const char* geom = *(const char* const*)(t + 8); const char* blocks = *(const char* const*)(t + 0x10); const UINT nb = *(const UINT*)(t + 0x20);
            if (!geom || BadRead(geom, 0x168)) return;
            const UINT tris = *(const UINT*)(geom + 0x160); if (tris > 4000000) return;
            if (nb > 65536 || (nb && (!blocks || BadRead(blocks, (size_t)nb * 0x30)))) return;
            ++o->types; o->trisTypes += tris;
            for (UINT b = 0; b < nb; ++b) {
                const char* k = blocks + (size_t)b * 0x30;
                const UINT count = *(const UINT*)(k + 4), shown = *(const UINT*)(k + 8), state = *(const UINT*)(k + 0x28);
                if (count > 4000000 || shown > count || state > 8) return;
                ++o->blocks; o->instances += count; o->trisAll += (UINT64)count * tris;
                if (state == 2) ++o->blocksCulled; else { o->shown += shown; o->trisShown += (UINT64)shown * tris; }
            }
        }
        o->state = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); o->state = 2; }
}

struct LodKind {
    UINT64 count, shown, hidden, detached, tris, verts, largest; char largestName[48];
    UINT64 types[16], readable[4], gpuPending, noGpuBuffer, radius[5], subIndex, segBad, segAll, segTop, segTopOn, segTrisTop, segTrisOn, segTrisDrawn, draws, withSubs;
    UINT segMin, segMax; float scaleMin, scaleMax, radiusMax, farthest, nearest;
    struct { UINT64 desc, count; } descs[4]; UINT64 descOther;
    struct { const void* node; UINT64 count, tris; double radius; } roots[6]; UINT64 rootOther;
};
struct LodBest { UINT64 tris; char name[48]; LodSeg seg; };
// Appends to a line being put together; a text that does not fit is cut, never an error (sprintf_s would end the process).
static void LodAppend(char* buf, size_t room, size_t* at, const char* fmt, ...)
{
    if (*at + 1 >= room) return;
    va_list a; va_start(a, fmt); const int n = _vsnprintf_s(buf + *at, room - *at, _TRUNCATE, fmt, a); va_end(a);
    *at = n < 0 ? room - 1 : *at + (size_t)n;
}

// ---- by level (what the game draws of object LOD, level by level) ------------------------------------------------------
// The terrain quad tree of the current world: BGSTerrainManager* at 0x145a54488, its root node +0x10. A BGSTerrainNode is
// 0x50 bytes: object block handle +0x10 (a resource entry: state bits 28..30 of +0xc, 3 or 4 = loaded; the
// BGSDistantObjectBlock* at +0x20), four children in one array +0x30, state +0x40 (cells a side: (state >> 21) & 0x3fc).
// A block: its NiNode +8, attached +0x29; the node's children (array +0x128, count +0x132) are fade nodes, each with one
// shape as child 0. Offsets from the decompiled source (f4blk_1407c0000_5_o2.cpp, f4blk_1407a0000_8_f4.cpp), not seen in
// the game: every pointer is asked of the memory manager first, and the walk gives up on anything out of bounds.
struct LodLevel { UINT64 nodes, blocks, attached, shapes, shown, tris, trisDrawn, ranges, segBad; };
struct LodLevels { LodLevel l[5]; UINT64 walked; bool bad; };   // 4, 8, 16, 32 cells a side, anything else
static bool LodNodeRead(const char* node, UINT* cells, const char** children, const char** blockNode, bool* attached)
{
    *cells = 0; *children = nullptr; *blockNode = nullptr; *attached = false;
    __try {
        if (BadRead(node, 0x50)) return false;
        *cells = (*(const UINT*)(node + 0x40) >> 21) & 0x3fc; *children = *(const char* const*)(node + 0x30);
        const char* entry = *(const char* const*)(node + 0x10); if (!entry || BadRead(entry, 0x28)) return true;
        const UINT state = *(const UINT*)(entry + 0xc) & 0x70000000; if (state != 0x30000000 && state != 0x40000000) return true;
        const char* block = *(const char* const*)(entry + 0x20); if (!block || BadRead(block, 0x30)) return true;
        *attached = *(const unsigned char*)(block + 0x29) != 0;
        const char* n = *(const char* const*)(block + 8); if (n && !BadRead(n, 0x140)) *blockNode = n;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); return false; }
}
// The shapes under a block's node: up to `room` geometries (child 0 of each child), with whether a node on the way is hidden.
static UINT LodBlockShapes(const char* blockNode, const void** out, bool* hidden, UINT room)
{
    __try {
        const char* const* kids = *(const char* const* const*)(blockNode + 0x128); const UINT n = *(const unsigned short*)(blockNode + 0x132);
        if (!kids || !n || n > 256 || BadRead(kids, (size_t)n * 8)) return 0;
        const bool rootHidden = (*(const UINT64*)(blockNode + 0x108) & 1) != 0; UINT got = 0;
        for (UINT i = 0; i < n && got < room; ++i) {
            const char* fade = kids[i]; if (!fade || BadRead(fade, 0x140)) continue;
            const char* const* sub = *(const char* const* const*)(fade + 0x128); if (!*(const unsigned short*)(fade + 0x132) || !sub || BadRead(sub, 8)) continue;
            const char* geo = sub[0]; if (!geo || BadRead(geo, 0x178)) continue;
            hidden[got] = rootHidden || (*(const UINT64*)(fade + 0x108) & 1) || (*(const UINT64*)(geo + 0x108) & 1); out[got++] = geo;
        }
        return got;
    } __except (EXCEPTION_EXECUTE_HANDLER) { LifeFault(); return 0; }
}
static void LodLevelsWalk(const char* node, int depth, LodLevels* o)   // (the caller holds the geometry life guard)
{
    if (!node || depth > 12 || o->walked > 200000 || o->bad) return;
    UINT cells; const char* children; const char* blockNode; bool attached;
    if (!LodNodeRead(node, &cells, &children, &blockNode, &attached)) { o->bad = true; return; }
    ++o->walked;
    LodLevel& l = o->l[cells == 4 ? 0 : cells == 8 ? 1 : cells == 16 ? 2 : cells == 32 ? 3 : 4];
    ++l.nodes;
    if (blockNode) {
        ++l.blocks; if (attached) ++l.attached;
        const void* shapes[64]; bool hidden[64]; const UINT n = attached ? LodBlockShapes(blockNode, shapes, hidden, 64) : 0;
        for (UINT i = 0; i < n; ++i) {
            if (cf.index.find(shapes[i]) == cf.index.end() || LifeDead(shapes[i])) continue;   // not a live geometry the feed knows: the reading is off, or it is going
            GeomRead r = {}; if (!ReadGeometry(static_cast<const char*>(shapes[i]), &r) || r.triangles > 4000000) continue;
            ++l.shapes; if (hidden[i]) continue;
            ++l.shown; l.tris += r.triangles;
            LodSeg s; if (r.type != 8) { l.trisDrawn += r.triangles; ++l.ranges; }
            else if (LodSegRead(shapes[i], r.triangles, &s)) { l.trisDrawn += s.trisOn; l.ranges += s.draws; }
            else { ++l.segBad; l.trisDrawn += r.triangles; ++l.ranges; }
        }
    }
    if (children) for (int c = 0; c < 4; ++c) LodLevelsWalk(children + (size_t)c * 0x50, depth + 1, o);
}
static void LodLevelsLog()
{
    const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const char* root = nullptr;
    __try { const char* mgr = *(const char* const*)(exe + RVA(0x5a54488)); if (mgr && !BadRead(mgr, 0x18)) root = *(const char* const*)(mgr + 0x10); } __except (EXCEPTION_EXECUTE_HANDLER) { root = nullptr; }
    if (!root) { Log("lod census: by level: no terrain manager or no root node (an interior, or the pointer at 0x145a54488 is not what the source says)"); return; }
    static LodLevels o; memset(&o, 0, sizeof o);
    if (LifeGuardOn()) AcquireSRWLockShared(&g_life.lock);
    LodLevelsWalk(root, 0, &o);
    if (LifeGuardOn()) ReleaseSRWLockShared(&g_life.lock);
    static const char* const name[5] = { "level 4", "level 8", "level 16", "level 32", "other sizes" };
    char line[1200] = ""; size_t at = 0; UINT64 tris = 0, drawn = 0, ranges = 0, shown = 0;
    for (int i = 0; i < 5; ++i) { const LodLevel& l = o.l[i]; tris += l.tris; drawn += l.trisDrawn; ranges += l.ranges; shown += l.shown;
        LodAppend(line, sizeof line, &at, "%s%s: %llu nodes, %llu object blocks loaded (%llu attached), %llu shapes (%llu shown) with %llu triangles, of them drawn (segments on) %llu in %llu draw ranges%s", i ? "; " : "", name[i], l.nodes, l.blocks, l.attached, l.shapes, l.shown, l.tris, l.trisDrawn, l.ranges, l.segBad ? " (some segment tables not understood: counted whole)" : ""); }
    Log("lod census: by level (object LOD of the terrain tree, %llu nodes walked%s): %s. All levels: %llu shapes shown, %llu triangles, %llu drawn, %llu draw ranges (the view frustum is not applied: what is attached and not hidden, wherever the camera looks)", o.walked, o.bad ? ", WALK GIVEN UP on a node that could not be read" : "", line, shown, tris, drawn, ranges);
}
// Frame thread, in RayViewBuild after CasterFeedLanded.
static void LodCensus()
{
    if (!LodCensusOn()) return;
    static UINT64 frames = 0, due = ~0ull, censuses = 0; static int cell[2] = { -0x7fffffff, -0x7fffffff }; static bool saidOff = false;
    if (!CasterFeedOn() || !scene.on.load(std::memory_order_relaxed)) {
        if (!CasterFeedOn() && !saidOff) { saidOff = true; Log("lod census: F4RHI_LODCENSUS=1 needs F4RHI_CASTERS=1 (the list of live geometries is the caster feed's): nothing is counted"); }
        return;
    }
    ++frames;
    // once per cell change (two seconds or so after it, when the game has switched its blocks), then every 600 frames
    const int cx = (int)floorf(g_cameraPos[0] / 4096.0f), cy = (int)floorf(g_cameraPos[1] / 4096.0f);
    const bool moved = cx != cell[0] || cy != cell[1]; if (moved) { cell[0] = cx; cell[1] = cy; due = frames + 120; }
    const bool forCell = frames == due;
    if (!forCell && frames % 600 != 450) return;
    const double t0 = NowMs();
    static const char* const kindName[4] = { "object LOD, level 4 (cast-shadows flag)", "object LOD, coarser levels (no cast-shadows flag)", "terrain LOD", "tree LOD" };
    static LodKind kinds[4]; memset(kinds, 0, sizeof kinds);
    for (LodKind& k : kinds) { k.segMin = ~0u; k.scaleMin = 1e30f; k.nearest = 1e30f; }
    static LodBest best[3]; memset(best, 0, sizeof best);
    static std::unordered_map<const void*, std::string> names;   // class names by vtable (the executable's own: they do not change)
    auto className = [&](const void* vtable) -> const std::string& {
        auto it = names.find(vtable); if (it != names.end()) return it->second;
        char n[100]; RttiName(vtable, n, sizeof n); return names.emplace(vtable, n).first->second;
    };
    UINT64 looked = 0, unread = 0, dead = 0; std::string geomClasses[4];
    {
        LifeRead life; UINT breath = 0; bool heavy = false;   // a waiting destructor is let through every 256 entries and after every mesh whose indices were walked
        for (const CasterEntry& e : cf.live) {
            if ((++breath & 255) == 0 || heavy) { life.Breath(); heavy = false; }
            if (LifeDead(e.geometry)) { ++dead; continue; }
            GeomRead r = {}; if (!ReadGeometry(static_cast<const char*>(e.geometry), &r)) { ++unread; continue; }
            ++looked;
            const void* propVtable = nullptr; const void* above[3] = {};
            const bool lodFlags = (r.flags & (3ull << 33)) != 0;
            // (a tree LOD shape carries neither flag: it is known by its shader property's class; asked only of the few
            // geometries that are not lit by the lighting shader and carry shader flag 36, which BGSDistantTreeBlock::Attach sets)
            bool tree = false;
            if (!lodFlags) {
                if (!(r.flags >> 36 & 1)) continue;
                if (!LodAbove(e.geometry, &propVtable, above) || !propVtable || propVtable == g_lightingPropertyVtable) continue;
                tree = className(propVtable).find("DistantTree") != std::string::npos; if (!tree) continue;
            } else if (!LodAbove(e.geometry, &propVtable, above)) { ++unread; continue; }
            const int kind = tree ? 3 : (r.flags >> 33 & 1) ? 2 : (r.flags >> 9 & 1) ? 0 : 1;
            LodKind& k = kinds[kind];
            ++k.count; ++k.types[r.type & 15];
            CasterLook look = {}; const bool read = CasterRead(e.geometry, &look);
            if (!read || !look.attached) { ++k.detached; continue; }   // loaded but not in the world (yet, or any more): not part of the sizes
            if (look.hidden) ++k.hidden; else ++k.shown;
            if (r.triangles > 4000000) { ++k.readable[2]; continue; }
            k.tris += r.triangles; k.verts += r.vertices;
            float wb[4] = {}; ReadWorldBound(e.geometry, wb);
            const float radius = wb[3] > 0 && wb[3] < 1e7f ? wb[3] : 0, scale = r.xf[15];
            if (scale < k.scaleMin) k.scaleMin = scale; if (scale > k.scaleMax) k.scaleMax = scale; if (radius > k.radiusMax) k.radiusMax = radius;
            ++k.radius[radius <= 3000 ? 0 : radius <= 12000 ? 1 : radius <= 24000 ? 2 : radius <= 47000 ? 3 : 4];
            { const float d[3] = { wb[0] - g_cameraPos[0], wb[1] - g_cameraPos[1], wb[2] - g_cameraPos[2] }; const float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
              if (dist < 1e7f) { if (dist > k.farthest) k.farthest = dist; if (dist < k.nearest) k.nearest = dist; } }
            char name[48] = "?"; ReadName(static_cast<const char*>(e.geometry), name, sizeof name);
            if (r.triangles > k.largest) { k.largest = r.triangles; strcpy_s(k.largestName, name); }
            { int d = 0; for (; d < 4; ++d) { if (k.descs[d].count && k.descs[d].desc == r.desc) break; if (!k.descs[d].count) { k.descs[d].desc = r.desc; break; } } if (d < 4) ++k.descs[d].count; else ++k.descOther; }
            { const void* root = kind == 2 ? above[1] : kind == 3 ? above[0] : above[2];   // expected: the node all blocks of one level hang under (geometry, fade node, block, level root; terrain: geometry, chunk, level root)
              int d = 0; for (; d < 6; ++d) { if (k.roots[d].count && k.roots[d].node == root) break; if (!k.roots[d].count) { k.roots[d].node = root; break; } }
              if (d < 6) { ++k.roots[d].count; k.roots[d].tris += r.triangles; k.roots[d].radius += radius; } else ++k.rootOther; }
            { const std::string& c = className(r.vtable); if (geomClasses[kind].find(c) == std::string::npos && geomClasses[kind].size() < 200) { geomClasses[kind] += c; geomClasses[kind] += ' '; } }
            if (r.gpuPending) ++k.gpuPending; if (!r.vbGpu || !r.ibGpu) ++k.noGpuBuffer;
            heavy = true; ++k.readable[LodProbe(&r, (UINT)(r.desc & 0xf) * 4)];
            if (r.type == 8) {
                ++k.subIndex; LodSeg s;
                if (!LodSegRead(e.geometry, r.triangles, &s)) ++k.segBad;
                else {
                    k.segAll += s.all; k.segTop += s.top; k.segTopOn += s.topOn; k.segTrisTop += s.trisTop; k.segTrisOn += s.trisOn; k.segTrisDrawn += s.trisDrawn; k.draws += s.draws;
                    if (s.all != s.top) ++k.withSubs; if (s.segMin < k.segMin) k.segMin = s.segMin; if (s.segMax > k.segMax) k.segMax = s.segMax;
                    if (kind == 0) for (int b = 0; b < 3; ++b) if (r.triangles > best[b].tris) { for (int m = 2; m > b; --m) best[m] = best[m - 1]; best[b].tris = r.triangles; strcpy_s(best[b].name, name); best[b].seg = s; break; }
                }
            }
        }
    }
    LodLevelsLog();
    LodInstanced inst; LodInstancedRead(&inst);
    ++censuses;
    Log("lod census %llu (%s; camera cell %d,%d; frame %llu): %llu live geometries looked at (%llu unreadable, %llu destroyed and left out); offsets read from source, each read checked", censuses, forCell ? "after a cell change" : "every 600 frames", cx, cy, scene.frame, looked, unread, dead);
    for (int i = 0; i < 4; ++i) {
        const LodKind& k = kinds[i];
        if (!k.count) { Log("lod census: %s: none", kindName[i]); continue; }
        char descs[200] = "", roots[420] = ""; size_t at = 0;
        for (int d = 0; d < 4 && k.descs[d].count; ++d) LodAppend(descs, sizeof descs, &at, "%s0x%llx (%u bytes a vertex, %s positions) x%llu", d ? ", " : "", k.descs[d].desc, (UINT)(k.descs[d].desc & 0xf) * 4, (k.descs[d].desc >> 54 & 1) ? "float" : "half", k.descs[d].count);
        at = 0;
        for (int d = 0; d < 6 && k.roots[d].count; ++d) { char n[40] = "?"; if (k.roots[d].node) ReadName(static_cast<const char*>(k.roots[d].node), n, sizeof n);
            LodAppend(roots, sizeof roots, &at, "%s'%s' %llu shapes %llu triangles mean radius %.0f", d ? "; " : "", n, k.roots[d].count, k.roots[d].tris, k.roots[d].radius / k.roots[d].count); }
        Log("lod census: %s: %llu alive, %llu attached and shown, %llu attached and hidden, %llu not attached; of the attached: %llu triangles, %llu vertices, largest %llu triangles ('%s'); classes %s; geometry types of all alive 3:%llu 5:%llu 8:%llu other:%llu; world scale %.2f to %.2f; bound radius up to 3000: %llu, to 12000: %llu, to 24000: %llu, to 47000: %llu, larger: %llu (largest %.0f); bound centres %.0f to %.0f units from the camera",
            kindName[i], k.count, k.shown, k.hidden, k.detached, k.tris, k.verts, k.largest, k.largestName, geomClasses[i].c_str(), k.types[3], k.types[5], k.types[8], k.count - k.types[3] - k.types[5] - k.types[8],
            k.scaleMin > 1e29f ? 0 : k.scaleMin, k.scaleMax, k.radius[0], k.radius[1], k.radius[2], k.radius[3], k.radius[4], k.radiusMax, k.nearest > 1e29f ? 0 : k.nearest, k.farthest);
        Log("lod census: %s: vertex formats %s%s; mesh readable by our reader (CPU copy, every index in range): %llu, no CPU pointers: %llu, pointers to unreadable memory or over 4M triangles: %llu, an index out of range: %llu; upload still pending: %llu; without a GPU buffer to read back from: %llu",
            kindName[i], descs, k.descOther ? " and others" : "", k.readable[0], k.readable[1], k.readable[2], k.readable[3], k.gpuPending, k.noGpuBuffer);
        Log("lod census: %s: by the node %s above the shape: %s%s", kindName[i], i == 2 ? "two" : i == 3 ? "one" : "three", roots, k.rootOther ? "; and more" : "");
        if (k.subIndex) Log("lod census: %s: sub-index shapes %llu (segment table not understood: %llu): %llu segments (%llu top-level, %llu shapes with sub-segments), drawn now %llu of the top-level ones; triangles in top-level segments %llu, in the ones drawn now %llu, in the game's draw ranges %llu (%llu ranges); triangles a segment %u to %u, mean %.0f",
            kindName[i], k.subIndex, k.segBad, k.segAll, k.segTop, k.withSubs, k.segTopOn, k.segTrisTop, k.segTrisOn, k.segTrisDrawn, k.draws, k.segMin == ~0u ? 0 : k.segMin, k.segMax, k.segTop ? (double)k.segTrisTop / k.segTop : 0.0);
    }
    for (int b = 0; b < 3 && best[b].tris; ++b) {
        char list[400] = ""; size_t at = 0; const LodSeg& s = best[b].seg;
        for (UINT i = 0; i < s.perCount; ++i) LodAppend(list, sizeof list, &at, "%s%u%s", i ? " " : "", s.per[i], s.perOn[i] ? "" : "-");
        Log("lod census: level-4 object shape %d by size: '%s', %llu triangles, %u top-level segments (%u drawn), triangles by segment (a minus: not drawn now): %s%s", b + 1, best[b].name, best[b].tris, s.top, s.topOn, list, s.top > s.perCount ? " ..." : "");
    }
    {   // what bottom-level structures of them would take, at 100 bytes a triangle (an assumption, not a measurement)
        const LodKind& a = kinds[0]; const double mb = 100.0 / 1048576.0;
        Log("lod census: estimate at 100 bytes a triangle: level-4 object shapes whole %.1f MB (%llu triangles); only their segments drawn now %.1f MB (%llu triangles; by the game's draw ranges %.1f MB); coarser object levels whole %.1f MB; terrain LOD whole %.1f MB (drawn now, where segmented, %.1f MB)",
            a.tris * mb, a.tris, a.segTrisOn * mb, a.segTrisOn, a.segTrisDrawn * mb, kinds[1].tris * mb, kinds[2].tris * mb, kinds[2].segTrisDrawn * mb);
    }
    if (inst.state == 0) Log("lod census: instanced distant objects: no renderer (the pointer at 0x146723068 is null)");
    else if (inst.state == 2) Log("lod census: instanced distant objects: the renderer's tables were not understood (offsets from source reading): not counted");
    else Log("lod census: instanced distant objects: %u object types (%llu triangles, one of each), %u instance blocks (%u culled), %llu instances (%llu shown now); triangles if every instance were a caster %llu (%.1f MB at 100 bytes a triangle, were each instance flattened; one structure a type and an instance record each: %.1f MB plus 64 bytes an instance), shown now %llu",
        inst.types, inst.trisTypes, inst.blocks, inst.blocksCulled, inst.instances, inst.shown, inst.trisAll, inst.trisAll * 100.0 / 1048576.0, inst.trisTypes * 100.0 / 1048576.0, inst.trisShown);
    {   // what the views of the game registered and the scene refused as LOD since the last census (SceneGeometry)
        long long v[2][2], t[2][2], c[2]; for (int s = 0; s < 2; ++s) { c[s] = g_lodSeenCast[s].exchange(0); for (int j = 0; j < 2; ++j) { v[s][j] = g_lodSeen[s][j].exchange(0); t[s][j] = g_lodSeenTris[s][j].exchange(0); } }
        Log("lod census: registrations refused as distant LOD since the last census: main view %lld terrain (%lld triangles) and %lld object (%lld triangles), %lld of them with the cast-shadows flag; shadow views %lld terrain (%lld triangles) and %lld object (%lld triangles), %lld with the cast-shadows flag; this census took %.2f ms",
            v[0][0], t[0][0], v[0][1], t[0][1], c[0], v[1][0], t[1][0], v[1][1], t[1][1], c[1], NowMs() - t0);
    }
}
