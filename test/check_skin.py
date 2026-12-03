#!/usr/bin/env python3
"""Skinned models. No original Fallout 76 actor was available, so this
 a) turns Fallout 4 format models (130) into Fallout 76 format (155), lets the core translate them
    back and compares geometry, bones, bone data, segments and the skinned flag with the source;
 b) with --155: takes real stream 155 files and only strips blocks the core does not know.
usage: check_skin.py <cli> <work dir> [--155] <folder with .nif> [limit]"""
import sys, os, struct, subprocess, collections, random
U = struct.unpack_from
NODE = {'NiNode', 'BSFadeNode', 'BSLeafAnimNode'}; SHAPE = {'BSTriShape', 'BSSubIndexTriShape'}
COPY = {'NiAlphaProperty', 'BSXFlags', 'NiStringExtraData', 'BSConnectPoint::Parents', 'BSConnectPoint::Children', 'BSBound',
        'BSBoneLODExtraData', 'BSEyeCenterExtraData', 'BSClothExtraData'}
KEEP = NODE | SHAPE | COPY | {'BSLightingShaderProperty', 'BSShaderTextureSet', 'BSSkin::Instance', 'BSSkin::BoneData'}

def read(b):
    p = 39 + 4 + 1 + 4; nb, bs = U('<II', b, p); p += 8
    def ss():
        nonlocal p
        n = b[p]; s = b[p+1:p+1+n]; p += 1 + n; return s
    a = ss()
    if bs > 130: p += 4
    else: ss()
    ss(); ss()
    nt, = U('<H', b, p); p += 2; T = []
    for _ in range(nt): n, = U('<I', b, p); T.append(b[p+4:p+4+n].decode()); p += 4 + n
    ix = U('<%dH' % nb, b, p); p += 2 * nb; sz = U('<%dI' % nb, b, p); p += 4 * nb
    ns, _ = U('<2I', b, p); p += 8; S = []
    for _ in range(ns): n, = U('<I', b, p); S.append(b[p+4:p+4+n]); p += 4 + n
    ng, = U('<I', b, p); p += 4 + 4 * ng; B = []
    for i, s in zip(ix, sz): B.append((T[i & 0x7fff], b[p:p+s])); p += s
    nr, = U('<I', b, p); return bs, B, S, U('<%di' % nr, b, p + 4)

def avo(d, o, m):  # NiAVObject with mapped refs
    n, = U('<I', d, 4); e = [m(x) for x in U('<%di' % n, d, 8)]; e = [x for x in e if x >= 0]; p = 8 + 4 * n
    return d[:4] + struct.pack('<I%di' % len(e), len(e), *e) + struct.pack('<i', m(U('<i', d, p)[0])) + d[p+4:p+60] + struct.pack('<i', m(U('<i', d, p + 60)[0])), p + 64

def to155(b):
    bs, B, S, R = read(b); ok = [t in KEEP for t, _ in B]; k = 0; M = []
    for x in ok: M.append(k if x else -1); k += x
    m = lambda r: -1 if r < 0 else M[r]; out = []
    for i, (t, d) in enumerate(B):
        if not ok[i]: continue
        if t in NODE:
            a, p = avo(d, 0, m); n, = U('<I', d, p); d = a + struct.pack('<I%di' % n, n, *map(m, U('<%di' % n, d, p + 4)))
        elif t in SHAPE:
            a, p = avo(d, 0, m); box = d[p+16:p+40] if bs == 155 else bytes(24); q = p + (40 if bs == 155 else 16)
            sk, sh, al = map(m, U('<3i', d, q))
            if sh < 0: return None
            d = a + d[p:p+16] + box + struct.pack('<3i', sk, sh, al) + d[q+12:]
        elif t == 'BSLightingShaderProperty':
            q = 0 if bs == 155 else 4; nm, = U('<i', d, q)
            if nm < 0 or not S[nm].lower().replace(b'/', b'\\').rstrip(b'\0').endswith(b'.bgsm'): return None
            d = struct.pack('<iIi', nm, 0, -1)
        elif t == 'BSShaderTextureSet' and bs == 130: d = struct.pack('<I', 13) + d[4:] + bytes(12)
        elif t == 'BSSkin::Instance':
            r, bd, n = U('<iiI', d); bn = [m(x) for x in U('<%di' % n, d, 12)]
            if min(bn + [m(r)]) < 0: return None
            d = struct.pack('<iiI%di' % n, m(r), m(bd), n, *bn) + d[12+4*n:]
        elif t == 'NiAlphaProperty': d = d[:4] + struct.pack('<Ii', 0, -1) + d[12+4*U('<I', d, 4)[0]:]
        out.append((t, d))
    if not any(t == 'BSSkin::Instance' for t, _ in out) or not any(t == 'BSShaderTextureSet' for t, _ in out) or any(m(r) < 0 for r in R): return None
    T = sorted({t for t, _ in out}); w = b[:48] + struct.pack('<II', len(out), 155) + b'\1\0' + bytes(4) + b'\1\0\1\0' + struct.pack('<H', len(T))
    for t in T: w += struct.pack('<I', len(t)) + t.encode()
    w += struct.pack('<%dH' % len(out), *[T.index(t) for t, _ in out]) + struct.pack('<%dI' % len(out), *[len(d) for _, d in out])
    w += struct.pack('<2I', len(S), max(map(len, S), default=0)) + b''.join(struct.pack('<I', len(s)) + s for s in S) + bytes(4)
    return w + b''.join(d for _, d in out) + struct.pack('<I%di' % len(R), len(R), *map(m, R))

def shapes(b):  # everything that matters for skinning, names instead of block numbers
    bs, B, S, R = read(b); r = []
    nm = lambda i: S[U('<i', B[i][1])[0]] if U('<i', B[i][1])[0] >= 0 else None
    for t, d in B:
        if t not in SHAPE: continue
        n, = U('<I', d, 4); p = 8 + 4 * n + 64; q = p + (40 if bs == 155 else 16); sk, sh, al = U('<3i', d, q)
        x = [t, d[p-60:p-4], d[p:p+16], d[q+12:]]; flag = None
        if sk >= 0:
            assert B[sk][0] == 'BSSkin::Instance'; s = B[sk][1]; ro, bd, k = U('<iiI', s)
            assert B[ro][0] in NODE and B[bd][0] == 'BSSkin::BoneData'
            bn = U('<%di' % k, s, 12); assert all(B[i][0] in NODE for i in bn)
            x += [nm(ro), [nm(i) for i in bn], s[12+4*k:], B[bd][1], [B[i][1][8+4*U('<I', B[i][1], 4)[0]+4:][:56] for i in bn]]
        if bs == 130:
            s = B[sh][1]; assert B[sh][0] == 'BSLightingShaderProperty'; e, = U('<I', s, 8); flag = bool(U('<I', s, 16 + 4 * e)[0] & 2)
            assert flag == (sk >= 0), 'skinned flag'
        r.append(x)
    return r

def same(a, b):
    assert len(a) == len(b)
    for x, y in zip(a, b):
        assert len(x) == len(y)
        for i, (u, v) in enumerate(zip(x, y)): assert u == v, 'field %d differs' % i

if __name__ == '__main__':
    cli, work = sys.argv[1:3]; real = '--155' in sys.argv; a = [x for x in sys.argv[3:] if x != '--155']; os.makedirs(work, exist_ok=True)
    F = sorted(os.path.join(d, f) for d, _, fs in os.walk(a[0]) for f in fs if f.lower().endswith('.nif'))
    if len(a) > 1: random.seed(1); F = random.sample(F, min(int(a[1]), len(F)))
    J = []; skip = 0
    for f in F:
        try: s = to155(open(f, 'rb').read())
        except (struct.error, IndexError, UnicodeDecodeError): s = None
        if s is None: skip += 1; continue
        i = '%s/%05d' % (work, len(J)); open(i + '.in', 'wb').write(s)
        if os.path.exists(i + '.out'): os.remove(i + '.out')
        J.append((f, i + '.in', i + '.out', s))
    why = collections.Counter()
    for i in range(0, len(J), 200):
        r = subprocess.run([cli] + [x for j in J[i:i+200] for x in j[1:3]], capture_output=True, text=True)
        if r.returncode not in (0, 1) or r.stderr: sys.exit('CRASH\n' + r.stderr[:3000])
        for l in r.stdout.splitlines(): why[l.split('\t')[0]] += 1
    ok = n = 0; bad = []
    for f, _, o, s in J:
        if not os.path.exists(o): continue
        try: x = shapes(s); same(x, shapes(open(o, 'rb').read())); ok += 1; n += sum(len(i) > 4 for i in x)
        except AssertionError as e: bad.append((f, str(e)))
    print('files', len(F), 'not usable here', skip, 'translated and equal', ok, 'skinned shapes', n, 'BAD', len(bad)); print(*bad[:8], sep='\n'); print(*why.most_common(), sep='\n')
