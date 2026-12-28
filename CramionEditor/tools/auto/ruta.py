# Traza la carretera (vuelta a la isla) sobre el relieve y lo corta: desmonte hacia el monte, terraplen hacia el mar.
#   python ruta.py -> trabajo/terreno/{ruta.npz, alturas.npy, capas0.npy, capas1.npy, mapa.jpg}
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import numpy as np, sys
from scipy import ndimage as nd
from scipy.spatial import cKDTree
from PIL import Image, ImageDraw
import ver_terreno as vt
T,ALTO,MAR=2600.0,420.0,0.16; D=TRABAJO + 'terreno/'
h,s0,s1=vt.lee(D+'base.bin'); n=h.shape[0]; px=T/(n-1); z=(h.astype(np.float64)-MAR)*ALTO           # metros sobre el mar; fila = z del mundo, columna = x
suave=nd.gaussian_filter(z,14/px); gy,gx=np.gradient(suave,px)
def muestra(a,p): return nd.map_coordinates(a,[(p[:,1]+T/2)/px,(p[:,0]+T/2)/px],order=1,mode='nearest')
def remuestrea(p,paso):
    q=np.r_[p,p[:1]]; s=np.r_[0,np.cumsum(np.hypot(*np.diff(q,axis=0).T))]; m=int(round(s[-1]/paso)); t=np.arange(m)*s[-1]/m; return np.stack([np.interp(t,s,q[:,0]),np.interp(t,s,q[:,1])],1),s[-1]
def filtro(a,L,paso):
    """paso bajo gaussiano periodico (L = desviacion en metros)"""
    f=np.fft.rfftfreq(len(a),paso); k=np.exp(-2*(np.pi*f*L)**2); return np.fft.irfft(np.fft.rfft(a,axis=0)*(k[:,None] if a.ndim>1 else k),len(a),axis=0)
# --- salida: el contorno de 34 m alrededor de la isla, muy suavizado
c=np.array([0.0,0.0]); an=np.linspace(0,2*np.pi,720,endpoint=False); r=[]
for a in an:
    q=np.arange(1290,100,-2.0); p=np.stack([np.cos(a)*q,np.sin(a)*q],1); v=muestra(suave,p); i=np.argmax(v>30); r.append(q[i])
p=np.stack([np.cos(an)*r,np.sin(an)*r],1); PASO=4.0; p,_=remuestrea(p,PASO); p=filtro(p,45,PASO)
for it in range(900):
    p,L=remuestrea(p,PASO); t=muestra(suave,p); obj=filtro(t,140,PASO); obj=np.clip(obj,18,62); g=np.stack([muestra(gx,p),muestra(gy,p)],1); g2=(g**2).sum(1)+0.05
    paso=np.clip((obj-t)/g2,-3,3)[:,None]*g*0.22; p=p+filtro(paso,16,PASO); p=filtro(p,11 if it<800 else 9,PASO)
p,L=remuestrea(p,2.0); PASO=L/len(p)
def curv(p,paso): d=(np.roll(p,-1,0)-np.roll(p,1,0))/(2*paso); dd=(np.roll(p,-1,0)-2*p+np.roll(p,1,0))/paso**2; return (d[:,0]*dd[:,1]-d[:,1]*dd[:,0])/np.hypot(*d.T)**3
k=filtro(curv(p,PASO),6,PASO); t=muestra(nd.gaussian_filter(z,4/px),p); zr=filtro(t,60,PASO); zr=np.maximum(zr,12)
pend=(np.roll(zr,-1)-np.roll(zr,1))/(2*PASO); print(f'largo {L:.0f} m  radio min {1/np.abs(k).max():.0f} m  p5 {1/np.percentile(np.abs(k),95):.0f}  altura {zr.min():.0f}..{zr.max():.0f}  pendiente max {np.abs(pend).max()*100:.1f} %  desmonte p95 {np.percentile(t-zr,95):.1f}  terraplen p5 {np.percentile(t-zr,5):.1f}')
np.savez(D+'ruta.npz',p=p,z=zr,k=k,L=L)
im,_=vt.imagen(h,T,ALTO,MAR); im=im.resize((1100,1100)); d=ImageDraw.Draw(im); q=[((a+T/2)/T*1100,(b+T/2)/T*1100) for a,b in p]; d.line(q+q[:1],fill=(230,40,30),width=2)
for i in range(0,len(p),int(250/PASO)): d.ellipse([q[i][0]-3,q[i][1]-3,q[i][0]+3,q[i][1]+3],fill=(255,255,0)); d.text((q[i][0]+5,q[i][1]-5),f'{i*PASO:.0f} z{zr[i]:.0f}',fill=(255,255,255))
im.save(D+'mapa.jpg',quality=90)
