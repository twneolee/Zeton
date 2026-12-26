# 產生 docs/logo 的預覽圖；彗星的形狀和顏色以這裡的算式為準。在有 out/（gen_logo.py 的輸出）的目錄執行
import numpy as np
from PIL import Image,ImageDraw,ImageFont
B=(11,11,12); O='out/'
S=np.asarray(Image.open(O+'symbol.png')).astype(int); WM=Image.open(O+'wordmark.png'); SE=Image.open(O+'seal.png')
def base(W,H): return Image.new('RGB',(W,H),B)
def add(im,cx,top,k=1.0):
    s=Image.fromarray(S.astype('uint8')); s=s.resize((int(s.width*k),int(s.height*k)),Image.LANCZOS if k<1 else Image.BICUBIC)
    a=np.asarray(im).astype(int).copy(); v=np.asarray(s).astype(int); x=cx-s.width//2; a[top:top+s.height,x:x+s.width]=np.minimum(255,a[top:top+s.height,x:x+s.width]+v[...,None]); return Image.fromarray(a.astype('uint8')),top+s.height
def words(im,cx,y):
    im.paste((238,240,244),(cx-WM.width//2,y),WM); im.paste((196,36,36),(cx+WM.width//2+16,y+WM.height//2-SE.height//2),SE); return y+WM.height
def normal(W=1920,H=1080):
    im=base(W,H); im,y=add(im,W//2,H//2-300); y=words(im,W//2,y+4); K=4; r=Image.new('L',(80*K,80*K)); d=ImageDraw.Draw(r)
    for i in range(270): d.arc((8*K,8*K,72*K,72*K),i-90,i-88,fill=int(255*i/270),width=3*K)
    r=r.resize((60,60),Image.LANCZOS); im.paste((235,238,242),(W//2-30,y+34),r); return im
M=lambda s:ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf',s)
MSG=['Zeton loader 0.2','framebuffer 1920x1080','reading ACPI tables','loading kernel.elf','loading services','loading files','leaving the firmware','starting kernel']
def boot(at=4,fail=False,W=1920,H=1080):
    im=base(W,H); im,y=add(im,W//2,40); y=words(im,W//2,y+2); d=ImageDraw.Draw(im); d.text((W//2,y+34),'AI-CORE MICROKERNEL OS',font=M(22),fill=(125,128,134),anchor='mm'); y+=130
    n='banner graphics hardware kernel services files exit handoff'.split(); x0=W//2-600; st=1200//7
    if fail: at=round(at)
    hx=x0+at*st; a=np.asarray(im).astype(float).copy(); yy,xx=np.mgrid[y-70:y+71,x0-160:W-1]
    L=max(260,hx-x0+120); t=np.clip((hx-xx)/L,0,1); on=(xx<=hx)                     # 尾巴：越後面越細、越暗，散成三束
    v=np.zeros(xx.shape)
    for k,(sl,wd,br) in enumerate(((0,5.5,1.0),(-.030,3.2,.42),(.022,2.6,.34))):
        w=wd*(1-t)**.8+.7; c=y+sl*(hx-xx)*(1-t*.35); v=np.maximum(v,on*br*(1-t)**1.7*np.exp(-((yy-c)/w)**2))
    v=np.maximum(v,on*.16*(1-t)**2.2*np.exp(-((yy-y)/(15*(1-t)+3))**2))
    r=np.hypot(xx-hx,yy-y); hd=np.clip(1.25*np.exp(-(r/7.5)**2)+.55*np.exp(-(r/17)**2)+.20*np.exp(-(r/38)**2),0,1)
    col=np.array((255,96,84) if fail else (238,243,250)); box=a[y-70:y+71,x0-160:W-1]; m=np.maximum(v,hd)[...,None]; box[:]=box*(1-m)+col*m
    im=Image.fromarray(np.clip(a,0,255).astype('uint8')); d=ImageDraw.Draw(im)
    for i in range(8):                                                           # 還沒到的：小星點；走過的留在尾巴裡
        x=x0+i*st
        if x>hx+24: d.ellipse((x-3,y-3,x+3,y+3),fill=(92,95,102))
        elif x<hx-24: d.ellipse((x-2,y-2,x+2,y+2),fill=(200,204,212))
    cur=min(7,int(at+.5))
    d.text((x0+cur*st,y+46),n[cur],font=M(26),fill=(238,240,244),anchor='mm'); d.text((W//2,y+92),'services.xml: line 12: unknown tag' if fail else MSG[cur],font=M(22),fill=(255,96,84) if fail else (125,128,134),anchor='mm')
    for i,t in enumerate(['[loader] framebuffer 1920x1080','[loader] kernel.elf loaded','[loader] services.xml loaded']): d.text((24,H-130+i*36),t,font=M(22),fill=(95,98,104))
    d.text((W-24,H-58),'loader 0.2  x86_64',font=M(22),fill=(125,128,134),anchor='ra'); return im
normal().save('normal.png'); boot().save('boot.png')
boot(5,True).save('boot-fail.png')
F=[]
for i in range(8):
    if i:
        for q in range(1,7): e=q/6; F.append((boot(i-1+e*e*(3-2*e)),50))
    F.append((boot(i),420 if i<7 else 1100))
ims=[f.crop((260,0,1660,1000)).resize((840,600),Image.LANCZOS).quantize(48,dither=Image.Dither.NONE) for f,_ in F]
ims[0].save('comet.gif',save_all=True,append_images=ims[1:],duration=[t for _,t in F],loop=0,optimize=True)
c=Image.new('RGB',(1400,560)); c.paste(boot(4).crop((260,470,1660,740)),(0,0)); c.paste(boot(5,True).crop((260,470,1660,740)),(0,290)); c.save('comet2.png')
