#!/usr/bin/env python3
"""Run the core over a folder of original Fallout 76 files and check the results
with code that is independent of it. usage: check_all.py <cli> <fo76 data dir> <out dir>"""
import os, struct, subprocess, sys, collections
from check_havok import compare

cli, src, out = sys.argv[1:4]

def nif(b):
    p = b.index(b'\n') + 1
    ver, end, uv, nb, bs = struct.unpack_from('<IBIII', b, p); p += 17
    def ss():
        nonlocal p
        n = b[p]; s = b[p+1:p+1+n]; p += 1 + n; return s
    ss()
    if bs > 130: p += 4
    else: ss()
    ss(); ss()
    nt, = struct.unpack_from('<H', b, p); p += 2; T = []
    for _ in range(nt):
        n, = struct.unpack_from('<I', b, p); T.append(b[p+4:p+4+n].decode()); p += 4 + n
    ix = struct.unpack_from('<%dH' % nb, b, p); p += 2 * nb
    sz = struct.unpack_from('<%dI' % nb, b, p); p += 4 * nb
    ns, mx = struct.unpack_from('<2I', b, p); p += 8; S = []
    for _ in range(ns):
        n, = struct.unpack_from('<I', b, p); S.append(b[p+4:p+4+n].decode('latin1')); p += 4 + n
    ng, = struct.unpack_from('<I', b, p); p += 4 + 4 * ng
    B = []
    for i, s in zip(ix, sz): B.append((T[i & 0x7fff], b[p:p+s])); p += s
    nr, = struct.unpack_from('<I', b, p); R = struct.unpack_from('<%di' % nr, b, p + 4); p += 4 + 4 * nr
    assert p == len(b), 'file length'
    return bs, B, S, R

def av(d):  # -> refs dict, offset after the collision ref
    n, = struct.unpack_from('<I', d, 4); p = 8 + 4 * n + 4 + 56
    return struct.unpack_from('<%di' % n, d, 8), struct.unpack_from('<i', d, p)[0], p + 4

def geometry(B, bs):
    g = []
    for t, d in B:
        if t != 'BSTriShape': continue
        p = av(d)[2] + 16 + (24 if bs == 155 else 0)
        g.append((d[av(d)[2]-60:av(d)[2]-4], d[p-16-(24 if bs == 155 else 0):p-(24 if bs == 155 else 0)], d[p+12:]))
    return g

files = [os.path.join(d, f) for d, _, fs in os.walk(src) for f in fs if f.lower().endswith(('.nif', '.bgsm'))]
args, pairs = [], []
for f in files:
    o = os.path.join(out, os.path.relpath(f, src)); os.makedirs(os.path.dirname(o), exist_ok=True)
    if os.path.exists(o): os.remove(o)
    pairs.append((f, o))
why = collections.Counter()
for i in range(0, len(pairs), 200):
    r = subprocess.run([cli] + [x for p in pairs[i:i+200] for x in p], capture_output=True, text=True)
    if r.returncode not in (0, 1) or r.stderr: sys.exit('CRASH\n' + r.stderr[:3000])
    for l in r.stdout.splitlines(): why[l.split('\t')[0]] += 1
good = collections.Counter(); bad = []; shapes = collections.Counter()
for f, o in pairs:
    if not os.path.exists(o): continue
    if f.lower().endswith('.bgsm'): good['bgsm'] += 1; continue
    try:
        sb, SB, SS, SR = nif(open(f, 'rb').read()); db, DB, DS, DR = nif(open(o, 'rb').read())
        assert sb == 155 and db == 130
        assert geometry(SB, 155) == geometry(DB, 130), 'geometry changed'
        n = len(DB); T = [t for t, _ in DB]
        P = [d for t, d in DB if t == 'bhkPhysicsSystem']; Q = [d for t, d in SB if t == 'bhkPhysicsSystem']
        assert len(P) == len(Q), 'collision lost'
        for a, b in zip(Q, P):
            assert struct.unpack_from('<I', b)[0] == len(b) - 4
            for k, v in compare(a[4:], b[4:]).items(): shapes[k] += v
        for t, d in DB:
            if t == 'bhkNPCollisionObject':
                node, fl, ph, body = struct.unpack('<iHiI', d)
                assert T[ph] == 'bhkPhysicsSystem' and T[node] in ('NiNode', 'BSFadeNode', 'BSLeafAnimNode')
                assert T[av(DB[node][1])[1]] == t, 'node link'
        assert all(T[r] in ('NiNode', 'BSFadeNode', 'BSLeafAnimNode', 'BSTriShape') for r in DR)
        for t, d in DB:
            if t in ('NiNode', 'BSFadeNode', 'BSLeafAnimNode'):
                ex, co, p = av(d); k, = struct.unpack_from('<I', d, p); ch = struct.unpack_from('<%di' % k, d, p + 4)
                assert (co == -1 or T[co] == 'bhkNPCollisionObject') and p + 4 + 4 * k == len(d)
                assert all(c == -1 or T[c] in ('NiNode', 'BSFadeNode', 'BSLeafAnimNode', 'BSTriShape') for c in ch), 'child'
            if t == 'BSTriShape':
                p = av(d)[2] + 16; sk, sh, al = struct.unpack_from('<3i', d, p)
                assert sk == -1 and T[sh] == 'BSLightingShaderProperty' and (al == -1 or T[al] == 'NiAlphaProperty'), 'shape refs'
            if t == 'BSLightingShaderProperty':
                ne, = struct.unpack_from('<I', d, 8); assert len(d) == 140 + 4 * ne, 'shader size'
                ts, = struct.unpack_from('<i', d, 40 + 4 * ne)
                assert T[ts] == 'BSShaderTextureSet', 'texture set'
                assert DS[struct.unpack_from('<i', d, 4)[0]].lower().startswith('materials'), DS
        good['nif'] += 1
    except Exception as e: bad.append((f, repr(e)))
print('files', len(files), 'ok', dict(good), 'bad', len(bad)); print(*bad[:8], sep='\n')
print('collision:', dict(shapes)); print('refused:'); print(*why.most_common(), sep='\n')
