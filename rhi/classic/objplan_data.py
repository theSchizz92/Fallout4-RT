# Takes the placed objects round a place of the open world from the game's own master file, for objplan_test.cpp. Only reads the game's files; what it writes is
# game data and stays out of git.   python objplan_data.py <Fallout4.esm> <out folder> <name> <x> <y> <z> <reach>
import struct, zlib, sys, mmap, math, os, pickle, collections, array
esm, out, name = sys.argv[1:4]; X, Y, Z, REACH = map(float, sys.argv[4:8]); WORLD = 0x3c
f = open(esm, 'rb'); m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
def subs(d):
    i = 0; big = 0
    while i + 6 <= len(d):
        t = d[i:i+4]; n = struct.unpack_from('<H', d, i+4)[0]; i += 6
        if t == b'XXXX': big = struct.unpack_from('<I', d, i)[0]; i += n; continue
        if big: n = big; big = 0
        yield t, d[i:i+n]; i += n
def body(p, n, fl): d = m[p+24:p+24+n]; return zlib.decompress(d[4:]) if fl & 0x40000 else d
def records(p, e):
    while p < e:
        t = m[p:p+4]; n = struct.unpack_from('<I', m, p+4)[0]
        if t == b'GRUP': yield t, p, n, 0, 0; p += n
        else: fl, fid = struct.unpack_from('<II', m, p+8); yield t, p, n, fl, fid; p += 24+n
KINDS = [b'STAT', b'SCOL', b'MSTT', b'FURN', b'ACTI', b'CONT', b'DOOR', b'LIGH', b'TREE', b'FLOR', b'TERM', b'MISC', b'ASPC', b'BNDS', b'TACT']
top = {}; tops = collections.defaultdict(list); p = 24 + struct.unpack_from('<I', m, 4)[0]   # tops: the game's master has some kinds twice (furniture, people, weapons ...)
while p < len(m): top[m[p+8:p+12]] = (p, struct.unpack_from('<I', m, p+4)[0]); tops[m[p+8:p+12]].append(top[m[p+8:p+12]]); p += struct.unpack_from('<I', m, p+4)[0]
cache = os.path.join(out, 'bases2.pickle')
if os.path.exists(cache): bases = pickle.load(open(cache, 'rb'))
else:
    bases = {}   # form: (kind, name, bounds, model, parts, flags)
    for k in KINDS:
        for t, p, sz, fl, fid in (r for g, n in tops[k] for r in records(g+24, g+n)):
            if t != k: continue
            ed = ''; ob = None; mod = ''; parts = []; on = None
            for s, v in subs(body(p, sz, fl)):
                if s == b'EDID': ed = v[:-1].decode('latin1')
                elif s == b'OBND': ob = struct.unpack('<6h', v[:12])
                elif s == b'MODL' and not mod: mod = v.rstrip(b'\0').decode('latin1')
                elif s == b'ONAM' and k == b'SCOL': on = struct.unpack('<I', v[:4])[0]
                elif s == b'DATA' and k == b'SCOL' and on: parts += [(on,) + struct.unpack_from('<7f', v, i) for i in range(0, len(v) - 27, 28)]
            bases[fid] = (k.decode(), ed, ob, mod, parts, fl)
    pickle.dump(bases, open(cache, 'wb'))
refs = []; lands = []; navs = []
def cell(p, n, grid):
    for t, q, sz, fl, fid in records(p+24, p+n):
        if t == b'GRUP': cell(q, sz, grid); continue
        if fl & 0x20 or (fl & 0x800 and t != b'NAVM'): continue   # deleted; switched off at the start
        if t == b'REFR':
            d = dict(); 
            for s, v in subs(body(q, sz, fl)):
                if s not in d: d[s] = v
            if b'NAME' not in d or b'DATA' not in d: continue
            base = struct.unpack('<I', d[b'NAME'])[0]; at = struct.unpack('<6f', d[b'DATA'][:24]); sc = struct.unpack('<f', d[b'XSCL'])[0] if b'XSCL' in d else 1.0
            if abs(at[0]-X) > REACH or abs(at[1]-Y) > REACH or base not in bases: continue
            refs.append((fid, base, at, sc, struct.unpack_from('<3f', d[b'XPRM']) if b'XPRM' in d else None, b'XESP' in d))
        elif t == b'LAND' and grid:
            for s, v in subs(body(q, sz, fl)):
                if s == b'VHGT': lands.append((grid, v))
        elif t == b'NAVM':
            for s, v in subs(body(q, sz, fl)):
                if s == b'NVNM': navs.append(v)
g, n = top[b'WRLD']; reachc = int(REACH // 4096) + 1; cx, cy = math.floor(X/4096), math.floor(Y/4096); is_ = False
for t, p, sz, fl, fid in records(g+24, g+n):
    if t == b'WRLD': is_ = fid == WORLD; continue
    if t != b'GRUP' or not is_ or struct.unpack_from('<i', m, p+12)[0] != 1: continue
    for t2, p2, sz2, fl2, fid2 in records(p+24, p+sz):
        if t2 != b'GRUP': continue
        k = struct.unpack_from('<i', m, p2+12)[0]
        if k == 6: cell(p2, sz2, None); continue      # what is always loaded
        if k != 4: continue
        for t3, p3, sz3, _, _ in records(p2+24, p2+sz2):
            if t3 != b'GRUP': continue
            sy, sx = struct.unpack_from('<hh', m, p3+8)
            if sx*8+7 < cx-reachc or sx*8 > cx+reachc or sy*8+7 < cy-reachc or sy*8 > cy+reachc: continue
            grid = None
            for t4, p4, sz4, fl4, fid4 in records(p3+24, p3+sz3):
                if t4 == b'CELL':
                    grid = next((struct.unpack('<ii', v[:8]) for s, v in subs(body(p4, sz4, fl4)) if s == b'XCLC'), None)
                elif t4 == b'GRUP' and grid and abs(grid[0]-cx) <= reachc and abs(grid[1]-cy) <= reachc: cell(p4, sz4, grid)
# ---- turns: the first about z, then y, then x, all the other way round ----
def rot(rx, ry, rz):
    a, b, c = math.cos(rx), math.cos(ry), math.cos(rz); d, e, f_ = -math.sin(rx), -math.sin(ry), -math.sin(rz)
    RX = ((1,0,0),(0,a,-d),(0,d,a)); RY = ((b,0,e),(0,1,0),(-e,0,b)); RZ = ((c,-f_,0),(f_,c,0),(0,0,1)); return mul(ORDER(RX, RY, RZ)[0], mul(ORDER(RX, RY, RZ)[1], ORDER(RX, RY, RZ)[2]))
def mul(p, q): return tuple(tuple(sum(p[i][k]*q[k][j] for k in range(3)) for j in range(3)) for i in range(3))
def app(r, v): return tuple(sum(r[i][k]*v[k] for k in range(3)) for i in range(3))
ORDER = lambda x, y, z: (x, y, z)
if name == 'check':   # which order of turns is right: a collection's own bounds against those of its parts
    for nm, o in (('xyz', lambda x,y,z:(x,y,z)), ('zyx', lambda x,y,z:(z,y,x)), ('yxz', lambda x,y,z:(y,x,z)), ('xzy', lambda x,y,z:(x,z,y))):
        ORDER = o; err = 0; cnt = 0
        for fid, b in bases.items():
            if b[0] != 'SCOL' or not b[2] or not b[4] or len(b[4]) > 60: continue
            if not any(sum(abs(math.sin(a)) > 0.2 for a in q[4:7]) >= 2 for q in b[4]) or not all(min(abs(a) % (math.pi/2), math.pi/2 - abs(a) % (math.pi/2)) < 0.02 for q in b[4] for a in q[4:7]): continue
            lo = [1e9]*3; hi = [-1e9]*3; ok = True
            for q in b[4]:
                bb = bases.get(q[0]); 
                if not bb or not bb[2]: ok = False; break
                r = rot(*q[4:7])
                for i in range(8):
                    v = app(r, [bb[2][k + 3*(i >> k & 1)]*q[7] for k in range(3)])
                    for k in range(3): lo[k] = min(lo[k], v[k]+q[1+k]); hi[k] = max(hi[k], v[k]+q[1+k])
            if ok: err += sum(abs(lo[k]-b[2][k]) + abs(hi[k]-b[2][k+3]) for k in range(3)); cnt += 1
            if cnt > 1500: break
        print(nm, cnt, err/max(cnt,1)/6)
    sys.exit()
objs = []; names = {}; boxes = []; kinds = collections.Counter()
def add(fid, b, at, r, sc, extra):
    k, ed, ob, mod, parts, fl = bases[b]
    if not ob or not mod or ob == (0,)*6: return
    if any(s in mod.lower() for s in ('marker', 'effects\\', 'fxfog', 'fxmist', 'skybox', 'sky\\', 'cloud')) or fl & 0x800000: kinds['left out'] += 1; return   # markers, mist, light beams
    lo = [ob[i]*sc for i in range(3)]; hi = [ob[i+3]*sc for i in range(3)]; mid = app(r, [(lo[i]+hi[i])/2 for i in range(3)]); half = [max((hi[i]-lo[i])/2, 0.5) for i in range(3)]
    names.setdefault(b, (len(names), k, ed, mod)); kinds[k] += 1
    objs.append(tuple(at[i]+mid[i] for i in range(3)) + tuple(r[i][j] for j in range(3) for i in range(3)) + tuple(half) + (fid, b, names[b][0], extra) + tuple(at) + (sc,))
for fid, b, at, sc, prim, esp in refs:
    k = bases[b][0]; r = rot(*at[3:6])
    if k == 'ASPC':
        if prim: boxes.append((fid,) + tuple(at[:3]) + prim + (at[5],))
        continue
    fl = 32 if k == 'LIGH' else 4 if k == 'DOOR' else 0
    if k == 'MISC': continue
    if k == 'SCOL':
        for q in bases[b][4]:
            if q[0] in bases: v = app(r, [c*sc for c in q[1:4]]); add(fid, q[0], [at[i]+v[i] for i in range(3)], mul(r, rot(*q[4:7])), sc*q[7], fl)
    else: add(fid, b, at[:3], r, sc, fl)
# ---- the ground and the floors ----
ground = []   # (x, y, z) triangles
for (gx, gy), v in lands:
    base = struct.unpack_from('<f', v)[0]; h = struct.unpack_from('<1089b', v, 4); rows = []; left = base
    for y in range(33):
        left += h[y*33]; c = left; row = [c*8]
        for x in range(1, 33): c += h[y*33+x]; row.append(c*8)
        rows.append(row)
    ground.append((gx*4096.0, gy*4096.0, rows))
floors = []
for v in navs:
    ver = struct.unpack_from('<I', v)[0]; w = struct.unpack_from('<I', v, 8)[0]; nv = struct.unpack_from('<I', v, 16)[0]; vs = [struct.unpack_from('<3f', v, 20+12*i) for i in range(nv)]; q = 20+12*nv; nt = struct.unpack_from('<I', v, q)[0]
    for i in range(nt):
        a = struct.unpack_from('<3h', v, q+4+21*i)
        if max(a) >= nv or min(a) < 0: continue
        t = [vs[j] for j in a]
        if abs(t[0][0]-X) < 3000 and abs(t[0][1]-Y) < 3000: floors.append(t[0]+t[1]+t[2])
with open(os.path.join(out, name + '.bin'), 'wb') as o:
    o.write(struct.pack('<8I', 0x314a424f, len(objs), len(names), len(ground), len(floors), len(boxes), 0, 0) + struct.pack('<4f', X, Y, Z, REACH))
    for q in objs: o.write(struct.pack('<15f4I4f', *q))
    for b, (i, k, ed, mod) in names.items(): o.write((k + ' ' + ed + '|' + mod).encode('latin1')[:159].ljust(160, b'\0'))
    for gx, gy, rows in ground: o.write(struct.pack('<2f', gx, gy)); [o.write(struct.pack('<33f', *r)) for r in rows]
    for t in floors: o.write(struct.pack('<9f', *t))
    for b in boxes: o.write(struct.pack('<I7f', *b))
print(name, len(refs), 'references', len(objs), 'objects', dict(kinds), len(ground), 'pieces of ground', len(floors), 'floor triangles', len(boxes), 'insides')
