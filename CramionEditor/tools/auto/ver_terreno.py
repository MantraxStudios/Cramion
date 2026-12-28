import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import numpy as np, sys, glob, os
from PIL import Image, ImageDraw
def lee(p):
    d=open(p,'rb').read(); n,m=np.frombuffer(d[:8],np.uint32); n=int(n); m=int(m); h=np.frombuffer(d,np.float32,n*n,8).reshape(n,n); return h,np.frombuffer(d,np.uint8,m*m*4,8+n*n*4).reshape(m,m,4),np.frombuffer(d,np.uint8,m*m*4,8+n*n*4+m*m*4).reshape(m,m,4)
def imagen(h,tam,alto,mar):
    n=h.shape[0]; z=h*alto-mar*alto; px=tam/(n-1); gy,gx=np.gradient(z,px); nz=1/np.sqrt(1+gx**2+gy**2); l=np.clip((-gx*0.6+-gy*0.5+0.62)*nz,0,1)
    c=np.stack([0.55+z/500,0.53+z/600,0.42+z/500],-1)*l[...,None]*1.3; c=np.where((z<0)[...,None],np.stack([0.05+0*z,0.2+0*z+np.clip(z,-30,0)/300,0.35+np.clip(z,-60,0)/300],-1),c)
    for k in range(50,400,50): c[np.abs(z-k)<px*np.hypot(gx,gy)*0.6]*=0.6
    return Image.fromarray((np.clip(c,0,1)*255).astype(np.uint8)),z
if __name__=='__main__':
    f=sorted(glob.glob(sys.argv[1])); s=Image.new('RGB',(3*640,2*640))
    for i,p in enumerate(f[:6]):
        h,a,b=lee(p); im,z=imagen(h,2600,420,0.16); im=im.resize((640,640)); ImageDraw.Draw(im).text((5,5),f'{os.path.basename(p)} max {z.max():.0f} m tierra {np.mean(z>0)*100:.0f}%',fill=(255,255,0)); s.paste(im,((i%3)*640,(i//3)*640))
    s.save(TRABAJO + 'terreno/hoja.jpg',quality=88)
