"""Independent check of translated .hkx files.
  check_hkx.py [--data dir] original.hkx translated.hkx   every value of the result must come from the original
  check_hkx.py --same a.hkx b.hkx                         both Fallout 4 files: list the differences
With --data (a copy of Data in lower case, holding the original), the directions of the rebuilt
walk, jog and run blends are checked against the movement of their animations.
Only the class table is shared with the loader."""
import struct,sys,os,re,collections,math
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from check_havok import Tag
T={1:'B',2:'b',3:'b',4:'B',5:'h',6:'H',7:'i',8:'I',9:'q',10:'Q',11:'f',12:'4f',13:'4f',14:'12f',15:'12f',16:'12f',17:'16f',18:'16f',30:'Q',32:'H'}
POINTER,ARRAY,ENUM,STRUCT,CSTRING,FLAGS,STRINGPTR=20,22,24,25,29,31,33
def table():
  s=open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'../core/HavokClasses.inc')).read()
  a,b=s.split('kClassTable')
  M=[(n,)+tuple(int(x) for x in r.split(',')) for n,r in re.findall(r'\{ "(\w+)", ([-\d, ]+) \}',a)]
  return [(n,int(g,16),int(p),int(z),M[int(f):int(f)+int(k)]) for n,g,p,z,f,k in re.findall(r'\{ "(\w+)", (0x\w+), (-?\d+), (\d+), (\d+), (\d+) \}',b)]
C=table();BY={c[0]:c for c in C}
def members(c):return (members(C[c[2]]) if c[2]>=0 else [])+c[4]
class Pack:
  def __init__(s,d):
    s.d=d;assert d[:8]==bytes.fromhex('57e0e05710c0c010');p=0x40+struct.unpack_from('<h',d,0x3e)[0]
    h=[struct.unpack_from('<19sB7I',d,p+0x40*i) for i in range(3)];cn=h[0][2];s.b=h[2][2];l,g,v,e=h[2][3:7];s.len=l
    s.loc={};s.glo={};s.obj={};s.sig={}
    for o in range(s.b+l,s.b+g-7,8):
      a,b=struct.unpack_from('<2I',d,o)
      if a!=0xffffffff:s.loc[a]=b
    for o in range(s.b+g,s.b+v-11,12):
      a,_,b=struct.unpack_from('<3I',d,o)
      if a!=0xffffffff:s.glo[a]=b
    for o in range(s.b+v,s.b+e-11,12):
      a,_,b=struct.unpack_from('<3I',d,o)
      if a!=0xffffffff:s.obj[a]=d[cn+b:d.index(b'\0',cn+b)].decode();s.sig[s.obj[a]]=struct.unpack_from('<I',d,cn+b-5)[0]
  def size(s,t,sub,c):
    return 8 if t in(POINTER,CSTRING,STRINGPTR) else 4 if t==34 else 16 if t==ARRAY else C[c][3] if t==STRUCT else s.size(sub,0,c) if t in(ENUM,FLAGS) else struct.calcsize('<'+T[t])
  def text(s,o):
    a=s.b+s.loc[o];return s.d[a:s.d.index(b'\0',a)].decode('latin1')
  def value(s,t,sub,c,o):
    if t in(ENUM,FLAGS):t=sub
    if t in T:
      r=struct.unpack_from('<'+T[t],s.d,s.b+o);return r[0] if len(r)==1 else r
    if t==STRUCT:return s.struct(C[c],o)
    if t==POINTER:
      if o in s.glo:return('->',s.obj[s.glo[o]],s.glo[o])
      assert o not in s.loc;return None
    if t in(CSTRING,STRINGPTR):return s.text(o) if o in s.loc else None
    if t==34:  # hkRelArray: the entries follow the object
      n,f=struct.unpack_from('<2H',s.d,s.b+o);z=s.size(sub,0,c);return [s.value(sub,0,c,o+f+i*z) for i in range(n)]
    assert t==ARRAY,t
    n,cap=struct.unpack_from('<2I',s.d,s.b+o+8);assert cap&0x80000000 and cap&0x7fffffff>=n or not cap and not n,(n,cap)
    if not n:return []
    a=s.loc[o];assert sub,'void array'
    z=s.size(sub,0,c);assert s.b+a+n*z<=s.b+s.len
    if sub in T and len(T[sub])==1:return list(struct.unpack_from('<%d%s'%(n,T[sub]),s.d,s.b+a))
    return [s.value(sub,0,c,a+i*z) for i in range(n)]
  def struct(s,c,o):
    r={}
    for n,t,sub,k,q,x in members(c):
      z=s.size(t,sub,x) if k else 0
      r[n]=[s.value(t,sub,x,o+q+i*z) for i in range(k)] if k else s.value(t,sub,x,o+q)
    return r
  def at(s,o):return s.struct(BY[s.obj[o]],o)
PHYSICS=('hknp','hkp')
# ---------------------------------------------------------------- original against translation
def plain(v):
  """hkAssetRefPtr, hkEnum, ...: structures around one value"""
  while isinstance(v,dict) and len(v)==1:v=next(iter(v.values()))
  return v
# ---------------------------------------------------------------- movement of animations
def movement(data):
  """(direction in degrees clockwise from forward, units per second) of an animation, or None"""
  t=Tag(data)
  for i in t.items:
    if i[0] and t.t[i[0]].name=='hkaDefaultAnimatedReferenceFrame':
      v=t.rd(i[0],i[2]);x,y=v['referenceFrameSamples'][-1][:2]
      assert v['up'][:3]==(0,0,1),'axes'  # forward is +y, also where 'forward' says +x
      if math.hypot(x,y)/v['duration']<=1:return None
      return math.degrees(math.atan2(x,y))%360,math.hypot(x,y)/v['duration']
def animation(graph,name):
  """file of an animation a graph plays, below Data"""
  p=os.path.normpath(graph.replace('\\','/').lower().rsplit('/behaviors/',1)[0]+'/'+name.replace('\\','/').lower())
  return p[:-4]+'.hkx' if p.endswith('.hkt') else p
def check(a,b,data=None,graph=None):
  t=Tag(a);p=Pack(b);bad=[];seen={};todo=[(1,0,'/')];notes=collections.Counter()
  def moves(clip):
    if not(data and graph and clip):return None
    f=os.path.join(data,animation(graph,clip))
    return movement(open(f,'rb').read()) if os.path.exists(f) else None
  # BSLocomotionBlendGenerator becomes a blend over speed of its walk, jog and run blends,
  # which become cyclic blends over direction.
  speedvar={};dirvar={};modes={};dirchild={};loco=[]
  for k,it in enumerate(t.items):
    if it[0] and t.t[it[0]].name=='BSLocomotionBlendGenerator':
      x=t.rd(it[0],it[2]);q=t.items[x['variableBindingSet'][2]]
      v={m['memberPath']:m['variableIndex'] for m in t.rd(q[0],q[2])['bindings']}
      speedvar[k]=v['fSpeedParameter'];modes[k]=[x[m][2] for m in('pWalkBlendGenerator','pJogBlendGenerator','pRunBlendGenerator') if x[m]]
      for m in modes[k]:
        dirvar[m]=v['fDirectionParameter'];q=t.items[m]
        for c in t.rd(q[0],q[2])['children']:dirchild[c[2]]=None
  def binding(y,var,w):
    bs=p.at(y['variableBindingSet'][2]) if y['variableBindingSet'] else None
    want={'memberPath':'blendParameter','variableIndex':var,'bitIndex':-1,'bindingType':0}
    if not bs or bs['indexOfBindingToEnable']!=-1 or [dict((k,b[k]) for k in want) for b in bs['bindings']]!=[want]:E(w+' binding',bs,want)
  def first(k):
    q=t.items[k];return t.rd(q[0],q[2])
  def speedblend(i,o,w):
    x=first(i);y=p.at(o);notes['locomotion']+=1
    for k,v in (('name',x['name']),('flags',17),('indexOfSyncMasterChild',-1),('subtractLastChild',0),('userData',x['userData'])):
      if y[k]!=v:E(w+'.'+k,v,y[k])
    binding(y,speedvar[i],w)
    kids=[p.at(c[2]) for c in y['children']];ws=[c['weight'] for c in kids]
    if not kids or ws!=sorted(set(ws)) or ws[0]<=0:E(w+' speeds',None,ws)
    names=collections.defaultdict(list)
    for m in modes[i]:names[first(m)['name']].append(m)
    for c,s in zip(y['children'],kids):
      if s['worldFromModelWeight']!=1.0 or s['boneWeights'] is not None or not s['generator'] or s['generator'][1]!='hkbBlenderGenerator':E(w+' child',None,s);continue
      g=s['generator'][2];n=p.at(g)['name'];m=[k for k in names.get(n,[]) if seen.get(k,g)==g]
      if not m:E(w+' child',n,None);continue
      seen[m[0]]=g;todo.append((m[0],g,w+'>'+n))
      gs=[first(c[2])['generator'] for c in first(m[0])['children']]
      sp=[moves(first(g[2])['animationName']) for g in gs if g and g[1]=='hkbClipGenerator']
      sp=[v for v in sp if v]
      if sp:
        fw=min(sp,key=lambda v:min(v[0],360-v[0]))[1]
        if abs(fw-s['weight'])>0.01*fw:E(w+' speed of '+n,fw,s['weight'])
      else:notes['speed guessed']+=1
  def directionblend(i,x,y,w):
    for k,v in (('name',x['name']),('flags',49),('blendParameter',0.0),('minCyclicBlendParameter',0.0),('maxCyclicBlendParameter',1.0),('indexOfSyncMasterChild',-1),('subtractLastChild',0),('referencePoseWeightThreshold',x['referencePoseWeightThreshold']),('userData',x['userData'])):
      if y[k]!=v:E(w+'.'+k,v,y[k])
    binding(y,dirvar[i],w)
    if len(x['children'])!=len(y['children']):return E(w+' children',len(x['children']),len(y['children']))
    def key(g,at):return g and at(g[2])['name']
    left=collections.defaultdict(list)
    for c in x['children']:left[key(first(c[2])['generator'],first)].append(c[2])
    last=-1
    for c in y['children']:
      k=key(p.at(c[2])['generator'],p.at)
      if not left[k]:E(w+' child',None,k);continue
      j=left[k].pop(0);seen[j]=c[2];dirchild[j]=w;todo.append((j,c[2],w+'[]'))
      v=p.at(c[2])['weight']
      if not last<v<1:E(w+' directions',last,v)
      last=v;g=first(j)['generator']
      m=moves(first(g[2])['animationName']) if g and g[1]=='hkbClipGenerator' else None
      if m and min(abs(m[0]-v*360),360-abs(m[0]-v*360))>12:E(w+' direction of '+k,m[0],v*360)
      notes['direction '+('checked' if m else 'not checked')]+=1
  for n,g in p.sig.items():
    if n in BY and BY[n][1]!=g:bad.append('signature '+n)
  def E(w,x,y):
    if len(bad)<20:bad.append('%s: %s | %s'%(w,str(x)[:90],str(y)[:90]))
  def name(i):return t.t[t.items[i][0]].name.replace('::','')
  def text(x):return None if x is None else x
  def same(x,y,w):
    x=plain(x) if not isinstance(y,dict) else x
    if isinstance(y,tuple) and y[:1]==('->',):
      if not(isinstance(x,tuple) and x[:1]==('->',)):return E(w,x,y)
      i=x[2]
      if i in seen:
        if seen[i]!=y[2]:E(w,'other object',y)
        return
      seen[i]=y[2];n=name(i)
      if n!=y[1]:
        if y[1]=='hkbModifierList' and n in('BSAssignBoneWeightsModifier','BSLookAtModifier'):notes[n]+=1;return
        if y[1]=='hkbBlenderGenerator' and n=='BSLocomotionBlendGenerator':loco.append((i,y[2],w));return
        return E(w,n,y[1])
      if not n.startswith(PHYSICS):todo.append((i,y[2],w+'>'+n))
    elif isinstance(y,dict):
      if not isinstance(x,dict):return E(w,x,y)
      obj(x,y,w)
    elif isinstance(y,list):
      if not isinstance(x,(list,tuple)) or len(x)!=len(y):return E(w,'list',len(y))
      for k,(m,n) in enumerate(zip(x,y)):
        same(m,n,w+'[%d]'%k)
    elif isinstance(y,tuple):
      if isinstance(x,dict):x=[z for v in x.values() for z in(v if isinstance(v,(tuple,list)) else [v])]
      if struct.pack('%df'%len(y),*y)!=struct.pack('%df'%len(x),*x):E(w,x,y)
    elif isinstance(y,float):
      if not isinstance(x,float) or struct.pack('f',x)!=struct.pack('f',y):E(w,x,y)
    elif isinstance(y,int):
      if not isinstance(x,int) or x!=y and(min(x,y)>=0 or (x-y)%256):E(w,x,y)  # signed or not
    elif x!=y:E(w,x,y)
  def obj(x,y,w):
    for k,v in y.items():
      if k in x and not(w.endswith('hkbVariableBindingSet') and k in('bindings','indexOfBindingToEnable')) and k!='namedVariants':
        if k=='behaviorName' and x[k]:same(x[k]+'.hkx',v,w+'.'+k)
        elif k=='animationName' and x[k] is None:same('',v,w+'.'+k)
        elif k=='memberPath' and x[k] and x[k].startswith('blendingControlData/'):same(x[k][20:],v,w+'.'+k)
        else:same(x[k],v,w+'.'+k)
      elif k=='namedVariants':same([q for q in x[k] if not q['className'].startswith('hcl')],v,w+'.'+k)
      elif k=='bindings':same([q for q in x[k] if q['memberPath']!='DataSetVariable'],v,w+'.'+k)
      elif k=='indexOfBindingToEnable':
        g=lambda z,l:l[z]['memberPath'] if z>=0 else None
        if g(v,y['bindings'])!=g(x[k],x['bindings']):E(w+k,x[k],v)
      elif 'blendingControlData' in x:same(x['blendingControlData'][k],v,w+'.'+k)
      elif 'dataSets' in x:same(x['dataSets'][0][k],v,w+'.'+k)
      else:notes[w.split('>')[-1].split('[')[0]+'.'+k+'='+str(v)[:80]]+=1
  while todo or loco:
    if not todo:speedblend(*loco.pop());continue
    i,o,w=todo.pop();it=t.items[i];seen.setdefault(i,o)
    if len(w)>300:w=w[-300:]
    x,y=t.rd(it[0],it[2]),p.at(o)
    if i in dirvar:directionblend(i,x,y,w);continue
    if i in dirchild:
      if dirchild[i] is None:E(w,'outside its blend',None)
      y=dict(y);del y['weight']
    obj(x,y,w)
  return bad,notes
# ---------------------------------------------------------------- two Fallout 4 files
def differ(a,b):
  p,q=Pack(a),Pack(b);R=[];seen=set();todo=[(0,0)]
  def cmp(x,y,w):
    if isinstance(x,tuple) and x[:1]==('->',) and isinstance(y,tuple) and y[:1]==('->',):
      if x[1]!=y[1]:R.append((w,x[1],y[1]))
      elif (x[2],y[2]) not in seen:seen.add((x[2],y[2]));todo.append((x[2],y[2]))
    elif isinstance(x,dict):
      for k in x:cmp(x[k],y[k],w+'.'+k)
    elif isinstance(x,list):
      if w.endswith('namedVariants'):  # by class, the order is not the same
        n={}
        for m in y:n.setdefault(m['className'],[]).append(m)
        for m in x:
          if n.get(m['className']):cmp(m,n[m['className']].pop(0),w+'[]')
          else:R.append((w,m['className'],None))
        for l in n.values():R.extend((w,None,m['className']) for m in l)
      elif len(x)!=len(y):R.append((w+'#',len(x),len(y)))
      elif x!=y or (x and isinstance(x[0],(tuple,dict))):
        for m,n in zip(x,y):cmp(m,n,w+'[]')
    elif x!=y and not(isinstance(x,float) and abs(x-y)<1e-5*max(1,abs(x))) and not(isinstance(x,tuple) and isinstance(y,tuple) and all(abs(m-n)<1e-4*max(1,abs(m)) for m,n in zip(x,y))):R.append((w,x,y))
  while todo:
    x,y=todo.pop()
    if p.obj[x] in BY:cmp(p.at(x),q.at(y),p.obj[x])
  return R
if __name__=='__main__':
  if sys.argv[1]=='--same':
    for r in differ(*(open(f,'rb').read() for f in sys.argv[2:4])):print(*r)
  else:
    a=sys.argv[1:];data=graph=None
    if a[0]=='--data':data=a[1];a=a[2:];graph=os.path.relpath(os.path.abspath(a[0]),os.path.abspath(data))
    bad,notes=check(*(open(f,'rb').read() for f in a[:2]),data=data,graph=graph);print(*bad,sep='\n');print(dict(notes));sys.exit(bool(bad))
