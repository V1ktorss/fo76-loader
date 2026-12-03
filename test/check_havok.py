"""Independent readers for Havok 2015 tagfiles (Fallout 76) and 2014.1 packfiles
(Fallout 4, class layouts from BACUP's classxml), and a field by field comparison."""
import struct,glob,os,collections,xml.etree.ElementTree as X
D=os.path.join(os.path.dirname(os.path.abspath(__file__)),'../../BACUP/resource/havok/resources/classxml/')
SZ={'hknpMaterial':80,'hknpMotionProperties':64,'hknpMotionCinfo':112,'hknpBodyCinfo':96,'hkcdStaticMeshTreeBaseSection':96,'hkcdStaticMeshTreeBasePrimitive':4,'hkcdSimdTreeNode':112,'hkRefCountedPropertiesEntry':16,'hknpBSMaterial':24,'hknpConvexPolytopeShapeFace':4,'hknpShapeInstance':128,'hkcdStaticTreeCodec3Axis5':5,'hkcdStaticTreeCodec3Axis4':4,'hknpCompressedMeshShapeTreeDataRun':4,'hkcdDynamicTreeCodec18':18,'hkcdDynamicTreeCodec32':32,'hknpConstraintCinfo':24,'hkaBone':16}
C={}
def cls(n):
  if n not in C:
    fs=glob.glob(D+n+'_[0-9]*.xml');fs=[f for f in fs if f[len(D)+len(n)+1:-4].isdigit()]
    if not fs:C[n]=None;return None
    r=X.parse(sorted(fs)[-1]).getroot();m=r.find('members');C[n]=(r.get('parent'),[] if m is None else [dict(q.attrib) for q in m])
  return C[n]
def mem(n):
  c=cls(n)
  if not c:return []
  return (mem(c[0]) if c[0] else [])+c[1]
P={'UINT8':'B','INT8':'b','CHAR':'b','BOOL':'B','UINT16':'H','INT16':'h','HALF':'H','UINT32':'I','INT32':'i','REAL':'f','UINT64':'Q','ULONG':'Q','INT64':'q'}
V={'VECTOR4':4,'QUATERNION':4,'TRANSFORM':16,'MATRIX3':12,'ROTATION':12,'QSTRANSFORM':12}
class Pack:
  def __init__(s,d):
    s.d=d;assert d[:8]==bytes.fromhex('57e0e05710c0c010')
    h=[struct.unpack_from('<19sB7I',d,0x40+0x40*i) for i in range(3)];s.h=h
    cn=h[0][2];dt=h[2][2];s.b=dt;l,g,v,e,i,z=h[2][3:9];s.len=l
    s.loc={};s.glo={};s.obj={}
    for o in range(dt+l,dt+g,8):
      a,b=struct.unpack_from('<2I',d,o)
      if a!=0xffffffff:s.loc[a]=b
    for o in range(dt+g,dt+v-11,12):
      a,_,b=struct.unpack_from('<3I',d,o)
      if a!=0xffffffff:s.glo[a]=b
    for o in range(dt+v,dt+e-11,12):
      a,_,b=struct.unpack_from('<3I',d,o)
      if a!=0xffffffff:s.obj[a]=d[cn+b:d.index(b'\0',cn+b)].decode()
  def u(s,f,o):
    r=struct.unpack_from('<'+f,s.d,s.b+o);return r[0] if len(r)==1 else r
  def val(s,vt,m,o):
    if vt in P:return s.u(P[vt],o)
    if vt in V:return s.u('%df'%V[vt],o)
    if vt in('ENUM','FLAGS'):return s.u(P[m['vsubtype'][5:]],o)
    if vt=='STRUCT':return s.st(m['ctype'],o)
    if vt=='POINTER':return ('->',s.obj.get(s.glo.get(o)),s.glo.get(o)) if o in s.glo else ('LOC',s.loc[o]) if o in s.loc else None
    if vt=='STRINGPTR':
      if o not in s.loc:return None
      a=s.b+s.loc[o];return s.d[a:s.d.index(b'\0',a)].decode('latin1')
    if vt in('ARRAY','RELARRAY'):
      sub=m['vsubtype'][5:]
      if vt=='RELARRAY':n,r=s.u('2H',o);a=o+r
      else:
        n=s.u('I',o+8);a=s.loc.get(o)
        if not n:return []
      sz=8 if sub in('POINTER','STRINGPTR') else SZ.get(m.get('ctype')) if sub=='STRUCT' else struct.calcsize(P[sub]) if sub in P else 4*V[sub]
      if a is None or not sz:return('??',n,m.get('ctype'),a)
      return [s.val(sub,m,a+i*sz) for i in range(n)]
    return '?'+vt
  def st(s,n,o):
    r={}
    if cls(n) is None:return '?'+n
    for m in mem(n):
      vt=m['vtype'][5:];k=int(m['arrsize']);q=o+int(m['offset'])
      r[m['name']]=s.val(vt,m,q) if not k else [s.val(vt,m,q+i*(8 if vt=='POINTER' else struct.calcsize(P[vt]))) for i in range(k)]
    return r
def secs(d,a,z,dep=0,out=None):
  while a<z:
    n=struct.unpack_from('>I',d,a)[0];f=n>>30;n&=0x3fffffff;t=d[a+4:a+8]
    if n<8:break
    out.append((dep,t,a+8,n-8,f))
    if not f&1 and t in(b'TAG0',b'TYPE',b'INDX',b'TCRF'): secs(d,a+8,a+n,dep+1,out)
    a+=n
  return out
class Var:
  def __init__(s,d):s.d=d;s.p=0
  def i(s):
    d=s.d;b=d[s.p];s.p+=1
    if b<0x80:return b
    if b<0xc0:s.p+=1;return (b&0x3f)<<8|d[s.p-1]
    if b<0xe0:s.p+=2;return (b&0x1f)<<16|d[s.p-2]<<8|d[s.p-1]
    if b<0xe8:s.p+=3;return (b&7)<<24|int.from_bytes(d[s.p-3:s.p],'big')
    if b<0xf0:s.p+=4;return (b&7)<<32|int.from_bytes(d[s.p-4:s.p],'big')
    raise Exception('vle %x'%b)
class Ty:pass
class Tag:
  def __init__(s,d):
    x={k:(a,n) for _,k,a,n,_ in secs(d,0,len(d),0,[])};g=lambda k:d[x[k][0]:x[k][0]+x[k][1]]
    s.data=g(b'DATA');ts=[z.decode('latin1') for z in g(b'TSTR').split(b'\0')];fs=[z.decode('latin1') for z in g(b'FSTR').split(b'\0')]
    v=Var(g(b'TNAM'));n=v.i();s.t=[None]
    for k in range(1,n):
      t=Ty();t.name=ts[v.i()];t.tp=[(ts[v.i()],v.i()) for _ in range(v.i())];t.parent=0;t.fmt=t.sub=t.ver=t.size=t.align=t.fl=0;t.m=[];s.t.append(t)
    v=Var(g(b'TBOD'))
    while v.p<len(v.d):
      i=v.i()
      if i==0:continue
      t=s.t[i];t.parent=v.i();o=v.i()
      if o&1:t.fmt=v.i()
      if o&2:t.sub=v.i()
      if o&4:t.ver=v.i()
      if o&8:t.size=v.i();t.align=v.i()
      if o&16:t.fl=v.i()
      if o&32:t.m=[(fs[v.i()],v.i(),v.i(),v.i()) for _ in range(v.i())]
      if o&64:[(v.i(),v.i()) for _ in range(v.i())]
    it=g(b'ITEM');s.items=[(a&0xffffff,a>>24,o,c) for a,o,c in struct.iter_unpack('<3I',it)]
  def full(s,i):
    t=s.t[i]
    if t.tp: return t.name+'<'+','.join(s.full(b) if a[0]=='t' else str(b) for a,b in t.tp)+'>'
    return t.name
  def members(s,i):
    r=[]
    while i:r=s.t[i].m+r;i=s.t[i].parent
    return r
  def fmt(s,i):
    while i and not s.t[i].fmt:i=s.t[i].parent
    return s.t[i].fmt if i else 0
  def size(s,i):
    while i and not s.t[i].size:i=s.t[i].parent
    return s.t[i].size if i else 0
  def sub(s,i):
    while i and not s.t[i].sub:i=s.t[i].parent
    return s.t[i].sub if i else 0

  def rd(s,i,o,dep=0):
    t=s.t[i];f=s.fmt(i);k=f&0x1f;d=s.data;n=t.name
    z=s.size(i)
    if n in('hkVector4','hkQuaternion','hkVector4f','hkQuaternionf'):return struct.unpack_from('<4f',d,o)
    if n in('hkTransform','hkTransformf'):return struct.unpack_from('<16f',d,o)
    if k==2:return d[o]
    if k==4:return int.from_bytes(d[o:o+z],'little',signed=bool(f&0x200))
    if k==5:return struct.unpack_from('<f',d,o)[0] if z==4 else struct.unpack_from('<H',d,o)[0]
    if k==3:
      x=struct.unpack_from('<I',d,o)[0]
      if not x:return None
      t_,_,a,c=s.items[x];return d[a:a+c-1].decode('latin1')
    if k==6:
      x=struct.unpack_from('<I',d,o)[0];return ('->',s.t[s.items[x][0]].name,x) if x else None
    if k==8:
      if f&0x20:
        e=s.sub(i);q=s.size(e);c=f>>8;return [s.rd(e,o+j*q) for j in range(c)]
      x=struct.unpack_from('<I',d,o)[0]
      if not x:return []
      a=s.items[x];q=s.size(a[0]);return [s.rd(a[0],a[2]+j*q) for j in range(a[3])]
    if k==7:return {m[0]:s.rd(m[3],o+m[2]) for m in s.members(i)}
    return '?fmt%x %s'%(f,n)

KEYS={'reservedBodyId','reservedMotionId','motionId','memSizeAndFlags','refCount','memSizeAndRefCount','spuFlags','motionType','mass',
 'massDistribution','motionPropertiesId','linearVelocity','angularVelocity','attachedBody','collisionCntrl','motionCinfos','type','materialTable',
 'primitiveStoresIsFlatConvex','connectivity','edgeWeldingMap','estimatedNumShapeKeys','isMutable','quadIsFlat','mutationSignals','numTriangles','numConvexShapes','localFrame','padding','desiredConstraintId','angularLimitsDampFactor','cosineAxis','memOffsetToAngleOffset'}
NAME={'hknpCompoundShape':'hknpDynamicCompoundShape'}
def norm(v):
  if isinstance(v,float):return struct.pack('<f',v)
  if isinstance(v,(list,tuple)):return [norm(x) for x in v]
  return v
def same(a,b,g,p,seen,path=''):
  """a from the tagfile, b from the packfile; every shared field must match"""
  if isinstance(a,dict) and isinstance(b,dict):
    if set(a)=={'storage'}!=set(b):a=a['storage']
    if 'values' in a and len(a)==1:a=a['values']
    for k in (set(a)&set(b))-KEYS:
      x,y=a[k],b[k]
      if k=='flags' and 'numShapeKeyBits' in a:y&=~512
      if k=='dispatchType':y+=1
      if isinstance(x,dict) and set(x)=={'values'}:x=x['values']
      if k=='vertices' and len(x)==1:assert len(y)==4 and all(v==y[0] for v in y);y=y[:1]
      if isinstance(x,dict) and set(x)<={'serialAndIndex','value'} and not isinstance(y,dict):
        x=next(iter(x.values()))
        if k=='bodyB' and x==0xffffff:x=0x7fffffff
      if k=='planes':
        assert len(y)%4==0 and len(y)-len(x)<4;y=y[:len(x)]
      same(x,y,g,p,seen,path+'.'+k)
    lost={k for k in set(a)-set(b)-KEYS if k!='name' or a[k]};assert not lost,(path,lost)
  elif isinstance(a,dict) and set(a)=={'translation','rotation','scale'}:assert norm([x for k in('translation','rotation','scale') for x in a[k]])==norm(list(b)),path
  elif isinstance(a,tuple) and a and a[0]=='->':
    n,i=a[1:];assert b and b[0]=='->',(path,a,b);assert NAME.get(n,n)==b[1],(path,a,b)
    if (i,b[2]) in seen:return
    seen.add((i,b[2]));it=g.items[i];seen.count[n]+=1
    assert b[2]%16==0
    same(g.rd(it[0],it[2]),p.st(b[1],b[2]),g,p,seen,path+'>'+n)
    if n=='hknpCompressedMeshShape':flat(g.rd(it[0],it[2]),p.st(b[1],b[2]),g)
  elif isinstance(a,list) and a and (isinstance(a[0],(dict,tuple))):
    assert isinstance(b,list) and len(a)==len(b),(path,len(a),b if isinstance(b,tuple) else len(b))
    for x,y in zip(a,b):same(x,y,g,p,seen,path+'[]')
  else:assert norm(a)==norm(b),(path,a,b)
def flat(s,q,g):
  i=g.items[s['data'][2]];t=g.rd(i[0],i[2])['meshTree'];w=q['quadIsFlat']['storage'];assert w['numBits']==(t['maxKeyValue']>>1)+1
  want=0
  for si,c in enumerate(t['sections']):
    d=c['primitives']['data']
    for k,x in enumerate(t['primitives'][d>>8:(d>>8)+(d&255)]):
      x=x['indices']
      if x[2]!=x[3] and x[1]>x[3]:want|=1<<(si*128+k)
  assert want==sum(x<<32*i for i,x in enumerate(w['words'])),'flat bits'
class Seen(set):pass
def compare(tag,pack):
  g=Tag(tag);p=Pack(pack);seen=Seen();seen.count=collections.Counter()
  a=g.rd(g.items[1][0],0);b=p.st(g.t[g.items[1][0]].name,0);assert p.obj[0]==g.t[g.items[1][0]].name;same(a,b,g,p,seen)
  m=0
  for x,y in zip(a['bodyCinfos'],b['bodyCinfos']):
    seen.count['body type %d'%x['motionType']]+=1
    if not x['motionType']:assert y['motionId']==0x7fffffff;continue
    assert y['motionId']==m;c=b['motionCinfos'][m];m+=1
    if x['motionType']==2:
      i=g.items[x['massDistribution'][2]];d=g.rd(i[0],i[2])['massDistribution']
      assert abs(c['inverseMass']*x['mass']-1)<1e-5
      for k in range(3):assert abs(c['inverseInertiaLocal'][k]*d['inertiaTensor'][k]*x['mass']-1)<.05 or d['inertiaTensor'][k]<.001
    else:assert c['inverseMass']==0
  assert m==len(b['motionCinfos'])
  return seen.count
