# The triangles of the models that the places use, for the pictures of objplan_test.cpp and for finer shapes than a box. Reads the game's own archives; what it writes is
# game data and stays out of git.   python objplan_mesh.py <Data folder> <out folder> <place>     (after objplan_data.py)
import struct, zlib, sys, os, array, time
data, out = sys.argv[1:3]; want = {}
for n in sys.argv[3:]:
    d = open(os.path.join(out, n + '.bin'), 'rb').read(); h = struct.unpack_from('<8I', d); o = 48 + 92*h[1]
    for i in range(h[2]): s = d[o+160*i:o+160*i+160].rstrip(b'\0').decode('latin1').split('|')[-1].lower().replace('/', '\\'); want['meshes\\' + s] = s
def mul(a, b): return [sum(a[i*3+k]*b[k*3+j] for k in range(3)) for i in range(3) for j in range(3)]
def nif(d):
    i = d.index(b'\n') + 1 + 4 + 1 + 4; nb, bs = struct.unpack_from('<II', d, i); i += 8
    for _ in range(3 if bs < 130 else 4): i += 1 + d[i]
    nt = struct.unpack_from('<H', d, i)[0]; i += 2; types = []
    for _ in range(nt): l = struct.unpack_from('<I', d, i)[0]; types.append(d[i+4:i+4+l].decode()); i += 4 + l
    kind = struct.unpack_from('<%dH' % nb, d, i); i += 2*nb; size = struct.unpack_from('<%dI' % nb, d, i); i += 4*nb; ns = struct.unpack_from('<I', d, i)[0]; i += 8; strs = []
    for _ in range(ns): l = struct.unpack_from('<I', d, i)[0]; strs.append(d[i+4:i+4+l]); i += 4 + l
    i += 4 + 4*struct.unpack_from('<I', d, i)[0]; at = []
    for s in size: at.append(i); i += s
    V = []; T = []
    def go(b, r, t, s, deep):
        if b < 0 or b >= nb or deep > 20: return
        ty = types[kind[b] & 0x7fff]; i = at[b]
        if 'Node' not in ty and 'TriShape' not in ty: return
        nm = struct.unpack_from('<i', d, i)[0]; 
        if 0 <= nm < ns and strs[nm].startswith(b'EditorMarker'): return
        i += 4; i += 4 + 4*struct.unpack_from('<I', d, i)[0] + 4; fl = struct.unpack_from('<I', d, i)[0]; i += 4; v = struct.unpack_from('<13f', d, i); i += 52 + 4
        if fl & 1: return   # hidden
        lt = v[0:3]; lr = [v[3+k] for k in range(9)]; ls = v[12]; t2 = [t[k] + s*sum(r[k*3+j]*lt[j] for j in range(3)) for k in range(3)]; r2 = mul(r, lr); s2 = s*ls
        if 'Node' in ty:
            n = struct.unpack_from('<I', d, i)[0]; ch = struct.unpack_from('<%di' % n, d, i+4)
            for c in (ch[:1] if 'Switch' in ty else ch): go(c, r2, t2, s2, deep+1)
            return
        i += 16 + 12; desc, ntri, nv, ds = struct.unpack_from('<QIHI', d, i); i += 18
        if not ds or not nv: return
        st = (desc & 15)*4; full = desc >> 54 & 1; base = len(V)//3; f = struct.Struct('<3f' if full else '<3e')
        a, b_, c = [[r2[k*3+j]*s2 for j in range(3)] for k in range(3)]
        for k in range(nv): x, y, z = f.unpack_from(d, i + st*k); V.extend((a[0]*x+a[1]*y+a[2]*z+t2[0], b_[0]*x+b_[1]*y+b_[2]*z+t2[1], c[0]*x+c[1]*y+c[2]*z+t2[2]))
        i += st*nv; tr = struct.unpack_from('<%dH' % (3*ntri), d, i); T.extend(q + base for q in tr)
    go(0, [1,0,0,0,1,0,0,0,1], [0,0,0], 1.0, 0); return V, T
got = {}; bad = 0; t0 = time.time()
for ba in ('Fallout4 - Meshes.ba2', 'Fallout4 - MeshesExtra.ba2'):
    f = open(os.path.join(data, ba), 'rb'); h = f.read(24); n = struct.unpack_from('<I', h, 12)[0]; no = struct.unpack_from('<Q', h, 16)[0]; rec = f.read(36*n); f.seek(no); nm = f.read(); i = 0
    for k in range(n):
        l = struct.unpack_from('<H', nm, i)[0]; s = nm[i+2:i+2+l].decode('latin1').lower().replace('/', '\\'); i += 2 + l
        if s not in want or want[s] in got: continue
        off, pk, un = struct.unpack_from('<QII', rec, 36*k+16); f.seek(off); d = f.read(pk or un); d = zlib.decompress(d) if pk else d
        try: got[want[s]] = nif(d)
        except Exception as e:
            bad += 1
            if bad < 6: print(s, repr(e))
with open(os.path.join(out, sys.argv[3] + '.mesh'), 'wb') as o:
    o.write(struct.pack('<2I', 0x314d424f, len(got)))
    for s, (V, T) in got.items(): o.write(s.encode('latin1')[:127].ljust(128, b'\0') + struct.pack('<2I', len(V)//3, len(T)//3)); array.array('f', V).tofile(o); array.array('I', T).tofile(o)
print(len(want), 'wanted', len(got), 'got', bad, 'unreadable', sum(len(t)//3 for v, t in got.values()), 'triangles', round(time.time()-t0, 1), 's')
