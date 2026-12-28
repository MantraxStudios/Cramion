# Carretera de la isla: corta el relieve, pinta sus capas y genera las mallas (asfalto, cuneta, barrera, hitos, senales, pretil del mirador).
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import numpy as np, sys, math
from scipy import ndimage as nd
from scipy.spatial import cKDTree
import ver_terreno as vt; from glb import Glb, normales
T,ALTO,MAR=2600.0,420.0,0.16; D=TRABAJO + 'terreno/'; SAL=ASSETS
R=np.load(D+'ruta.npz'); P,Z,K,L=R['p'],R['z'],R['k'],float(R['L']); N=len(P); PASO=L/N; S=np.arange(N)*PASO
tg=(np.roll(P,-1,0)-np.roll(P,1,0)); tg/=np.linalg.norm(tg,axis=1,keepdims=True); DE=np.stack([-tg[:,1],tg[:,0]],1)   # derecha = monte; izquierda = mar
def filtro(a,Lm): f=np.fft.rfftfreq(len(a),PASO); return np.fft.irfft(np.fft.rfft(a)*np.exp(-2*(np.pi*f*Lm)**2),len(a))
# --- mirador: donde el mar queda al oeste, curva suave
IM=int(np.argmin(np.abs(S-2620))); MS=S[IM]
def bulto(ds,a,b): x=np.clip((np.abs(ds)-a)/(b-a),0,1); return 1-x*x*(3-2*x)
WS=4.0+8.5*bulto(S-MS,24,52); WM=np.full(N,4.0); BERMA=2.8   # del borde de la calzada al pie del monte: cuneta y una franja de grava
PER=np.clip(filtro(K,18)*4.6,-0.065,0.065)       # peralte: K > 0 gira a la derecha -> baja la derecha
def superficie(i,u):
    """altura de la calzada a u metros del eje (u > 0 = monte)"""
    b=PER[i]; plano=np.clip(1-np.abs(b)/0.02,0,1); return Z[i]-b*np.clip(u,-13,6)-plano*0.02*np.abs(np.clip(u,-13,6))*np.where(np.abs(u)<4.2,1,0.6)
# --- relieve
h,s0,s1=vt.lee(D+'base.bin'); n=h.shape[0]; px=T/(n-1); z=(h.astype(np.float64)-MAR)*ALTO; x=np.arange(n)*px-T/2; X,Y=np.meshgrid(x,x); arb=cKDTree(P); q=np.stack([X.ravel(),Y.ravel()],1)
d,i=arb.query(q,distance_upper_bound=70); cerca=np.isfinite(d); qi=i[cerca]; u=((q[cerca]-P[qi])*DE[qi]).sum(1)
def ruido(s,sem): r=np.random.default_rng(sem).standard_normal((n,n)); r=nd.gaussian_filter(r,s/px,mode='wrap'); return r/r.std()
rz=(ruido(2.4,1)*0.35+ruido(6,2)*0.5+ruido(14,3)*0.5).ravel()[cerca]; z0=z.ravel()[cerca]; bm,bs=WM[qi]+BERMA,WS[qi]+1.25; lado=u>0; fuera=np.where(lado,u-bm,-u-bs); base=superficie(qi,np.where(lado,bm,-bs))-0.03
sube=np.maximum(fuera,0); banqueta=np.clip((sube-0.5)/2.5,0,1); PIE=3.6; corte=base+np.where(sube<PIE,sube**2/(2*PIE),sube-PIE/2)*math.tan(math.radians(63))+rz*banqueta*2.1;  # (al pie, lo que se ha ido cayendo: sin el, un escalon que la malla del terreno no sabe hacer)
relleno=base-sube*math.tan(math.radians(34))-np.abs(rz)*banqueta*0.35
def smin(a,b,k): e=np.clip(0.5+0.5*(b-a)/k,0,1); return b+(a-b)*e-k*e*(1-e)
hn=smin(z0,corte,1.2); hn=-smin(-hn,-relleno,1.0); dentro=fuera<=0; hond=np.clip(-fuera/1.3,0,1); baja=np.where(lado,np.interp(u-WM[qi],[-1.3,0.0,0.75,1.70],[-0.25,-0.30,-0.30,-0.03]),-0.03-0.22*hond); hn=np.where(dentro,superficie(qi,u)+baja,np.where(sube<0.6,base+(hn-base)*(sube/0.6),hn)); mez=np.clip((sube-38)/20,0,1); hn=hn*(1-mez)+z0*mez
zz=z.copy().ravel(); zz[cerca]=hn; zz=zz.reshape(n,n); alt=np.clip(zz/ALTO+MAR,0,1).astype(np.float32); np.save(D+'alturas.npy',alt)
# --- capas (0 hierba seca, 1 matorral, 2 tierra, 3 roca, 4 arena, 5 grava, 6 nieve, 7 barro)
m=s0.shape[0]; W=np.concatenate([s0,s1],-1).astype(np.float32)/255; W/=np.maximum(W.sum(-1,keepdims=True),1e-6); c=(np.arange(m)+0.5)/m*T-T/2; CX,CY=np.meshgrid(c,c); q2=np.stack([CX.ravel(),CY.ravel()],1); d2,i2=arb.query(q2,distance_upper_bound=60); ok=np.isfinite(d2); j=i2[ok]; u2=((q2[ok]-P[j])*DE[j]).sum(1); f2=np.where(u2>0,u2-WM[j]-BERMA,-u2-WS[j]-1.25)
gy,gx=np.gradient(nd.gaussian_filter(zz,0.7),px); pen=np.degrees(np.arctan(np.hypot(gx,gy))); pm=nd.map_coordinates(pen,[(q2[ok,1]+T/2)/px,(q2[ok,0]+T/2)/px],order=1,mode='nearest'); zm=nd.map_coordinates(zz,[(CY.ravel()+T/2)/px,(CX.ravel()+T/2)/px],order=1,mode='nearest').reshape(m,m)
rn=np.random.default_rng(9).standard_normal((m,m)); rn=nd.gaussian_filter(rn,2.2); rn=(rn/rn.std()).ravel()[ok]; w=W.reshape(-1,8)[ok].copy()
def pon(capa,a): global w; a=np.clip(a,0,1)[:,None]; e=np.zeros(8); e[capa]=1; w=w*(1-a)+a*e
pon(2,(1-(f2-2.5)/5+rn*0.25)*0.9); pon(3,np.clip((pm-36)/9,0,1)*np.clip(1-(f2-45)/12,0,1)); pon(5,1-(f2-0.6)/1.4+rn*0.35)
monte=u2>0; pelado=1-np.clip((f2-np.where(monte,8.0,0.6))/np.where(monte,4.0,0.8),0,1); quita=w[:,:2]*pelado[:,None]; w[:,:2]-=quita; w[:,2]+=quita.sum(1)   # ni una brizna suelta en el corte ni en la grava
Wf=W.reshape(-1,8); Wf[ok]=w; Wf=Wf.reshape(m,m,8)
Wf[...,6]=0; Wf/=np.maximum(Wf.sum(-1,keepdims=True),1e-6); B=np.clip(np.round(Wf*255),0,255).astype(np.uint8)
with open(D+'final.bin','wb') as f: f.write(np.array([n,m],np.uint32).tobytes()); f.write(alt.tobytes()); f.write(B[...,:4].tobytes()); f.write(B[...,4:].tobytes())
# --- mallas
G=Glb(); TR=64   # tramos: menos de 256 objetos en total, el tope del importador para no juntarlos por material
bloques=[(a,min(a+TR,N)) for a in range(0,N,TR)]
def punto(i,u,dy=0.0): i=i%N; return np.stack([P[i,0]+DE[i,0]*u,superficie(i,u)+dy,P[i,1]+DE[i,1]*u],-1)
def barrido(idx,us,dys,uv0,origen,vs=None):
    """tira: idx (M) x estaciones (Q): us y dys pueden depender de la fila"""
    M=len(idx); us=np.broadcast_to(us,(M,len(us[0]) if np.ndim(us)>1 else len(us))); Q=us.shape[1]; dys=np.broadcast_to(dys,(M,Q)); v=np.stack([punto(idx,us[:,k],dys[:,k]) for k in range(Q)],1)
    s=(np.arange(M)*PASO+uv0)[:,None]; uv=np.stack([us,np.broadcast_to(s,(M,Q))],-1); a=(np.arange(M-1)[:,None]*Q+np.arange(Q-1)[None]).ravel(); t=np.concatenate([np.stack([a,a+Q+1,a+1],1),np.stack([a,a+Q,a+Q+1],1)]); v=v.reshape(-1,3)-origen; f=np.cross(v[t[:,1]]-v[t[:,0]],v[t[:,2]]-v[t[:,0]])
    if f[:,1].sum()<0: t=t[:,::-1]
    return v,t,uv.reshape(-1,2)
sol=np.clip((np.abs(filtro(K,25))-0.0045)/0.0015,0,1)       # curvas: linea central continua
for b,(a,e) in enumerate(bloques):
    idx=np.arange(a,e+1); o=punto(np.array([(a+e)//2]),np.array([0.0]))[0]; j=idx%N; ws=WS[j][:,None]; uv0=(a*PASO)%24.0
    us=np.concatenate([-ws-1.25,-ws-0.85,-ws-0.25,-ws+0.25,-ws*0.5-1.8,np.full((len(idx),1),-3.6),np.full((len(idx),1),-1.8),np.zeros((len(idx),1)),np.full((len(idx),1),1.8),np.full((len(idx),1),3.6),np.full((len(idx),1),4.0)],1); us[:,4]=np.minimum(us[:,4],-3.62)
    us=np.sort(us,1); dy=np.zeros_like(us); dy[:,0]=-0.16; dy[:,1]=-0.035; dy[:,2]=-0.02
    v,t,uv=barrido(idx,us,dy,uv0,o); nn=normales(v,t); col=np.stack([np.repeat(bulto(S[j]-MS,24,52)[:,None],us.shape[1],1),np.repeat(sol[j][:,None],us.shape[1],1),np.repeat((us[:,:1]),us.shape[1],1)*0+ws/16.0,np.full_like(us,((b*97)%255)/255.0)],-1).reshape(-1,4)
    uc=np.array([4.0,4.32,4.50,4.80,4.94,4.96]); v2,t2,uvc=barrido(idx,np.tile(uc,(len(idx),1)),np.tile([0.0,-0.16,-0.16,0.02,0.02,-0.46],(len(idx),1)),uv0,o); q=v2[t2].reshape(-1,3); n2=np.repeat(np.cross(v2[t2[:,1]]-v2[t2[:,0]],v2[t2[:,2]]-v2[t2[:,0]]),3,0); n2/=np.linalg.norm(n2,axis=1,keepdims=True)
    G.nodo(f'Calzada {b+1:03d}',G.malla([(v,t,nn,uv,'Asfalto',col),(q,np.arange(len(q)).reshape(-1,3),n2,uvc[t2].reshape(-1,2),'Hormigon',None)]),o)
# barrera metalica (perfil en W) del lado del mar, salvo en el mirador y en los tramos donde el terreno no cae
caida=np.array([Z[k]-nd.map_coordinates(zz,[[(P[k,1]-DE[k,1]*16+T/2)/px],[(P[k,0]-DE[k,0]*16+T/2)/px]],order=1)[0] for k in range(N)]); pide=(filtro((caida>2.0).astype(float),20)>0.35)&(np.abs(S-MS)>54); pide=nd.binary_opening(pide,iterations=20)
W2=np.array([(0.000,0.155),(0.022,0.150),(0.040,0.125),(0.080,0.105),(0.083,0.075),(0.080,0.050),(0.036,0.020),(0.030,0.000),(0.036,-0.020),(0.080,-0.050),(0.083,-0.075),(0.080,-0.105),(0.040,-0.125),(0.022,-0.150),(0.000,-0.155)])
def caja(c,ex,ey,ez,s):
    v=np.array([[a,b,c_] for a in (-1,1) for b in (-1,1) for c_ in (-1,1)],float)*np.array(s)/2; v=c+v[:,:1]*ex+v[:,1:2]*ey+v[:,2:]*ez; f=np.array([(0,1,3),(0,3,2),(4,6,7),(4,7,5),(0,4,5),(0,5,1),(2,3,7),(2,7,6),(0,2,6),(0,6,4),(1,5,7),(1,7,3)]); q=v[f].reshape(-1,3); nn=np.repeat(np.cross(q[1::3]-q[0::3],q[2::3]-q[0::3]),3,0); m_=((q-c)*nn).sum(1).mean()
    if m_<0: q=q.reshape(-1,3,3)[:,::-1].reshape(-1,3); nn=-nn
    return q,np.arange(36).reshape(-1,3),nn/np.linalg.norm(nn,axis=1,keepdims=True)
def junta(l):
    b=0; V,T_,N_,U=[],[],[],[]
    for v,t,nn,uv in l: V.append(v); T_.append(t+b); N_.append(nn); U.append(uv); b+=len(v)
    return np.concatenate(V),np.concatenate(T_),np.concatenate(N_),np.concatenate(U)
UP=np.array([0.0,1.0,0.0]); lab,nl=nd.label(pide)
if nl>1 and pide[0] and pide[-1]: lab[lab==nl]=1; nl-=1
totb=0
for b,(a,e) in enumerate(bloques):
    idx=np.arange(a,e+1); act=pide[idx%N]
    if act.sum()<4: continue
    o=punto(np.array([(a+e)//2]),np.array([0.0]))[0]; run=np.flatnonzero(act); idx=idx[run[0]:run[-1]+1]; ub=-(WS[idx%N]+0.62); j=idx%N; c0=punto(idx,ub,0.0); der=np.stack([DE[j,0],0*ub,DE[j,1]],-1); Q=len(W2)
    # extremos: se abaten hasta el suelo (terminal enterrado)
    fin=np.ones(len(idx))
    if not pide[(idx[0]-1)%N]: fin*=np.clip(np.arange(len(idx))/5.0,0,1)
    if not pide[(idx[-1]+1)%N]: fin*=np.clip(np.arange(len(idx))[::-1]/5.0,0,1)
    hb=(-0.12+0.70*fin)[:,None]; v=c0[:,None]+der[:,None]*W2[None,:,:1]+UP*(hb[...,None]+W2[None,:,1:]); a_=(np.arange(len(idx)-1)[:,None]*Q+np.arange(Q-1)[None]).ravel(); t=np.concatenate([np.stack([a_,a_+1,a_+Q+1],1),np.stack([a_,a_+Q+1,a_+Q],1)]); vv=v.reshape(-1,3)-o; f=np.cross(vv[t[:,1]]-vv[t[:,0]],vv[t[:,2]]-vv[t[:,0]])
    if (f*np.repeat(der[:-1],Q-1,0)[np.concatenate([np.arange(len(a_))]*2)]).sum()<0: t=t[:,::-1]
    nn=normales(vv,t); uv=np.stack([np.broadcast_to(np.arange(Q)*0.03,(len(idx),Q)),np.broadcast_to((np.arange(len(idx))*PASO)[:,None],(len(idx),Q))],-1).reshape(-1,2); l=[(vv,t,nn,uv),(vv-np.repeat(der,Q,0)*0.004,t[:,::-1],-nn,uv)]; cat=[]
    for k in range(len(idx)):
        if (idx[k]%2) or fin[k]<0.99: continue
        jj=j[k]; ez=np.array([tg[jj,0],0,tg[jj,1]]); p0=c0[k]-o; q,t3,n3=caja(p0-der[k]*0.055+UP*0.02,der[k],UP,ez,(0.10,1.42,0.055)); l.append((q,t3,n3,q[:,:2]))
        if (idx[k]//2)%4==0: q,t3,n3=caja(p0+der[k]*0.045+UP*0.58,der[k],UP,ez,(0.02,0.055,0.09)); cat.append((q,t3,n3,q[:,:2]))
    v,t,nn,uv=junta(l); tr=[(v,t,nn,uv,'Galvanizado',None)]
    if cat: v,t,nn,uv=junta(cat); tr.append((v,t,nn,uv,'Reflectante',None))
    G.nodo(f'Barrera {b+1:03d}',G.malla(tr),o); totb+=len(idx)*PASO
    # colision: un muro simple
    w0=np.stack([c0+UP*-0.3,c0+UP*1.0],1)-o; w1=w0-der[:,None]*0.25; M=len(idx); vv=np.concatenate([w0.reshape(-1,3),w1.reshape(-1,3)]); a_=np.arange(M-1)*2; t=np.concatenate([np.stack([a_,a_+1,a_+3],1),np.stack([a_,a_+3,a_+2],1),np.stack([a_+2*M,a_+2*M+3,a_+2*M+1],1),np.stack([a_+2*M,a_+2*M+2,a_+2*M+3],1),np.stack([a_+1,a_+1+2*M,a_+3+2*M],1),np.stack([a_+1,a_+3+2*M,a_+3],1)]); f=np.cross(vv[t[0,1]]-vv[t[0,0]],vv[t[0,2]]-vv[t[0,0]])
    if (f*der[0]).sum()<0: t=t[:,::-1]
    G.nodo(f'BarreraChoque {b+1:03d}',G.malla([(vv,t,normales(vv,t),vv[:,:2],'Galvanizado',None)]),o)
# pretil de piedra del mirador
idx=np.arange(IM-int(46/PASO),IM+int(46/PASO)+1); j=idx%N; o=punto(np.array([IM]),np.array([0.0]))[0]; ub=-(WS[j]+0.55); per=np.array([(0.24,-0.45),(0.22,0.62),(0.27,0.62),(0.27,0.74),(-0.27,0.74),(-0.27,0.62),(-0.22,0.62),(-0.26,-1.2)]); c0=punto(idx,ub,0.0)-o; der=np.stack([DE[j,0],0*ub,DE[j,1]],-1); l=[]; tapa=[]   # la albardilla, de hormigon
for k in range(len(per)-1):
    A=c0+der*per[k,0]+UP*per[k,1]; B_=c0+der*per[k+1,0]+UP*per[k+1,1]; vv=np.stack([A,B_],1).reshape(-1,3); a_=np.arange(len(idx)-1)*2; t=np.concatenate([np.stack([a_,a_+1,a_+3],1),np.stack([a_,a_+3,a_+2],1)]); f=np.cross(vv[t[:,1]]-vv[t[:,0]],vv[t[:,2]]-vv[t[:,0]]); eje=(c0+UP*0.3).mean(0)
    med=vv[t].mean(1)-np.repeat((c0+UP*0.3)[:-1][None],2,0).reshape(-1,3)
    if (f*med).sum()<0: t=t[:,::-1]
    lg=np.r_[0,np.cumsum(np.linalg.norm(np.diff(A,axis=0),axis=1))]; h0=per[:k+1]; w0=np.linalg.norm(np.diff(per[:k+1],axis=0),axis=1).sum(); w1=w0+np.linalg.norm(per[k+1]-per[k]); uv=np.stack([np.stack([lg,lg*0+w0],-1),np.stack([lg,lg*0+w1],-1)],1).reshape(-1,2); (tapa if 1<=k<=5 else l).append((vv,t,normales(vv,t),uv))
for s_ in (0,-1):
    q,t3,n3=caja(c0[s_]+UP*0.13,der[s_],UP,np.array([tg[j[s_],0],0,tg[j[s_],1]]),(0.60,1.30,0.62)); l.append((q,t3,n3,np.stack([q[:,0]+q[:,2],q[:,1]],1)))
G.nodo('Pretil',G.malla([(*junta(l),'Piedra',None),(*junta(tapa),'Hormigon',None)]),o)
# hitos de arista cada 40 m (lado del monte y, donde no hay barrera, el del mar)
def hito(c,der,ez):
    a=[]
    for y0,y1,m_ in ((0.0,0.72,'Blanco'),(0.72,0.90,'NegroSenal'),(0.90,1.02,'Blanco')): q,t3,n3=caja(c+UP*(y0+y1)/2,der,UP,ez,(0.12,y1-y0,0.045)); a.append((q,t3,n3,q[:,:2],m_))
    q,t3,n3=caja(c+UP*0.81,der,UP,ez,(0.05,0.13,0.055)); a.append((q,t3,n3,q[:,:2],'Reflectante')); return a
def agrupa(l,o):
    r={}; [r.setdefault(m_,[]).append((q-o,t,n_,uv)) for q,t,n_,uv,m_ in l]; return [(*junta(x),m_,None) for m_,x in r.items()]
for b,(a,e) in enumerate(bloques):
    l=[]
    for k in range(a,e):
        if k%20: continue
        jj=k%N; der=np.array([DE[jj,0],0,DE[jj,1]]); ez=np.array([tg[jj,0],0,tg[jj,1]]); l+=hito(punto(jj,5.62,-0.05),der,ez)
        if not pide[jj] and abs(S[jj]-MS)>50: l+=hito(punto(jj,-(WS[jj]+0.75),-0.05),der,ez)
    if l: o=punto(np.array([(a+e)//2]),np.array([0.0]))[0]; G.nodo(f'Hitos {b+1:03d}',G.malla(agrupa(l,o)),o)
# paneles de curva: en el exterior de las curvas de menos de 125 m de radio
kk=filtro(K,10); r=0; pz=[]
for k in range(0,N,8):
    if abs(kk[k])<1/125: continue
    lado=-1 if kk[k]>0 else 1; uu=(WS[k]+1.15) if lado<0 else 6.1; der=np.array([DE[k,0],0,DE[k,1]]); ez=np.array([tg[k,0],0,tg[k,1]])
    pz.append((k,lado,punto(k,lado*uu,0.0),der,ez))
for b,(a,e) in enumerate(bloques):
    l=[]
    for k,lado,c,der,ez in pz:
        if not (a<=k<e): continue
        cen=c+UP*1.05
        for cara in (1,-1):    # visto desde cada sentido: la flecha apunta hacia el interior de la curva
            vx=der*cara; vz=-ez*cara; hw,hh=0.40,0.40; q=np.array([cen-vx*hw-UP*hh+vz*0.012,cen+vx*hw-UP*hh+vz*0.012,cen+vx*hw+UP*hh+vz*0.012,cen-vx*hw+UP*hh+vz*0.012]); inv=(lado*cara>0); uv=np.array([[0,1],[1,1],[1,0],[0,0]],float)
            if not inv: uv[:,0]=1-uv[:,0]
            t=np.array([[0,1,2],[0,2,3]]); f=np.cross(q[1]-q[0],q[2]-q[0])
            if (f*vz).sum()<0: t=t[:,::-1]
            l.append((q,t,np.tile(vz,(4,1)),uv,'PanelCurva'))
        q,t3,n3=caja(cen,der,UP,ez,(0.82,0.82,0.02)); l.append((q,t3,n3,q[:,:2],'Galvanizado')); q,t3,n3=caja(c+UP*0.45-ez*0.0,der,UP,ez,(0.06,1.5,0.018)); l.append((q,t3,n3,q[:,:2],'Galvanizado'))
    if l: o=punto(np.array([(a+e)//2]),np.array([0.0]))[0]; G.nodo(f'Paneles {b+1:03d}',G.malla(agrupa(l,o)),o)
G.guarda(SAL+'Modelos/Carretera.glb')
# puntos del trazado para la escena (centro, cada 10 m) y datos del mirador
cam=[f'{P[k,0]:.2f} {Z[k]:.3f} {P[k,1]:.2f}' for k in range(0,N,5)]; import os; os.makedirs(SAL+'Terreno',exist_ok=True); open(SAL+'Terreno/Trazado.txt','w').write('\n'.join(cam)+'\n')
a=math.degrees(math.atan2(-tg[IM,0],-tg[IM,1])); c=punto(IM,-8.0); print('mirador',np.round(c,2).tolist(),'giro',round(a,1),'mar hacia',np.round(-DE[IM],2).tolist(),'barrera',int(totb),'m paneles',len(pz),'N',N)
