# GLB minimo desde numpy: nodos con sus piezas (posicion, normal, uv, color) y materiales por nombre.
import json, struct, numpy as np
class Glb:
    def __init__(s): s.nodos=[]; s.mallas=[]; s.mats=[]; s.acc=[]; s.views=[]; s.bin=bytearray()
    def mat(s,n):
        if n not in s.mats: s.mats.append(n)
        return s.mats.index(n)
    def _dato(s,a,tipo,comp,destino,rango=False):
        while len(s.bin)%4: s.bin.append(0)
        b=a.tobytes(); s.views.append({'buffer':0,'byteOffset':len(s.bin),'byteLength':len(b),'target':destino}); s.bin+=b; q={'bufferView':len(s.views)-1,'componentType':comp,'count':len(a),'type':tipo}
        if rango: q['min']=[float(x) for x in a.min(0)]; q['max']=[float(x) for x in a.max(0)]
        s.acc.append(q); return len(s.acc)-1
    def malla(s,trozos):
        """trozos: [(v, t, n, uv, material, color o None)] -> indice de malla"""
        pr=[]
        for v,t,n,uv,m,c in trozos:
            at={'POSITION':s._dato(np.asarray(v,np.float32),'VEC3',5126,34962,True),'NORMAL':s._dato(np.asarray(n,np.float32),'VEC3',5126,34962),'TEXCOORD_0':s._dato(np.asarray(uv,np.float32),'VEC2',5126,34962)}
            if c is not None: at['COLOR_0']=s._dato(np.asarray(c,np.float32),'VEC4',5126,34962)
            pr.append({'attributes':at,'indices':s._dato(np.asarray(t,np.uint32).reshape(-1),'SCALAR',5125,34963),'material':s.mat(m)})
        s.mallas.append({'primitives':pr}); return len(s.mallas)-1
    def nodo(s,nombre,malla,pos=(0,0,0),giro=None):
        q={'name':nombre,'mesh':malla,'translation':[float(x) for x in pos]}
        if giro is not None: q['rotation']=[0.0,float(np.sin(giro/2)),0.0,float(np.cos(giro/2))]
        s.nodos.append(q)
    def guarda(s,ruta):
        j={'asset':{'version':'2.0','generator':'plantilla auto'},'scene':0,'scenes':[{'nodes':list(range(len(s.nodos)))}],'nodes':s.nodos,'meshes':[dict(m,name=f'malla{i}') for i,m in enumerate(s.mallas)],'materials':[{'name':n,'pbrMetallicRoughness':{}} for n in s.mats],'accessors':s.acc,'bufferViews':s.views,'buffers':[{'byteLength':len(s.bin)}]}
        b=json.dumps(j).encode(); b+=b' '*(-len(b)%4)
        while len(s.bin)%4: s.bin.append(0)
        with open(ruta,'wb') as f: f.write(struct.pack('<III',0x46546C67,2,12+8+len(b)+8+len(s.bin))+struct.pack('<II',len(b),0x4E4F534A)+b+struct.pack('<II',len(s.bin),0x004E4942)+bytes(s.bin))
        print(ruta,len(s.nodos),'nodos',sum(s.acc[p['indices']]['count']//3 for m in s.mallas for p in m['primitives']),'triangulos',len(s.bin)//1024,'KB')
def normales(v,t):
    f=np.cross(v[t[:,1]]-v[t[:,0]],v[t[:,2]]-v[t[:,0]]); n=np.zeros_like(v)
    for k in range(3): np.add.at(n,t[:,k],f)
    return n/np.maximum(np.linalg.norm(n,axis=1,keepdims=True),1e-12)
