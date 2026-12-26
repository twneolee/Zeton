#!/usr/bin/env python3
# 把動畫裡糊掉的印章換成正確的「無極」。用法：fix_video.py 原動畫 輸出.mp4
import sys,subprocess,numpy as np
from PIL import Image,ImageDraw,ImageFont
src,out=sys.argv[1:]; W,H,K=1280,720,8
def seal(w,h): # 和 gen_logo.py 同一個樣子，照這一格的大小畫
    im=Image.new('L',(w*K,h*K)); d=ImageDraw.Draw(im); s=h*K/54
    d.rounded_rectangle((s*.6,s*.6,w*K-s*.6,h*K-s*.6),int(5*s),outline=255,width=int(1.7*s)); f=ImageFont.truetype('/usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc',int(21*s),index=3)
    for c,cy in(('無',15.5),('極',38.5)): d.text((w*K/2,cy*s),c,font=f,fill=255,anchor='mm')
    return np.asarray(im.resize((w,h),Image.BOX)).astype(float)/255
r=subprocess.Popen(['ffmpeg','-v','error','-i',src,'-f','rawvideo','-pix_fmt','rgb24','-'],stdout=subprocess.PIPE)
o=subprocess.Popen(['ffmpeg','-v','error','-y','-f','rawvideo','-pix_fmt','rgb24','-s',f'{W}x{H}','-r','24','-i','-','-i',src,'-map','0:v','-map','1:a','-c:v','libx264','-crf','19','-preset','veryfast','-pix_fmt','yuv420p','-c:a','copy','-movflags','+faststart',out],stdin=subprocess.PIPE)
n=0; first=None; e=None
while len(b:=r.stdout.read(W*H*3))==W*H*3:
    a=np.frombuffer(b,'uint8').reshape(H,W,3).copy(); t=n/24
    if t>8.7:
        X,Y=760,500; z=a[Y:Y+110,X:X+110].astype(float); red=z[...,0]-z[...,1]; m=red>max(14,red.max()*.35)
        if red.max()>16 and m.sum()>60:
            ys,xs=np.where(m); x0,x1,y0,y1=np.percentile(xs,.5),np.percentile(xs,99.5),np.percentile(ys,.5),np.percentile(ys,99.5)
            if first is None: first=t
            v=np.array(((x0+x1)/2,(y0+y1)/2,min(60,max(48,y1-y0+2)))); e=v if e is None else e*.88+v*.12; cx,cy=e[:2]; h=int(round(e[2]/2))*2; w=int(round(h*30/54)); k=min(1,red.max()/130)
            px0,py0,px1,py1=[int(v) for v in(max(0,x0-9),max(0,y0-9),min(110,x1+10),min(110,y1+10))]
            L=z[py0:py1,px0].mean(0); R=z[py0:py1,px1-1].mean(0); g=np.linspace(0,1,px1-px0)[None,:,None]; z[py0:py1,px0:px1]=L*(1-g)+R*g
            s=seal(w,h)[...,None]*k; sx,sy=int(round(cx-w/2)),int(round(cy-h/2)); z[sy:sy+h,sx:sx+w]=z[sy:sy+h,sx:sx+w]*(1-s)+np.array((196,36,36))*s
            a[Y:Y+110,X:X+110]=np.clip(z,0,255).astype('uint8')
    o.stdin.write(a.tobytes()); n+=1
o.stdin.close(); o.wait(); print(n,'格，印章從',first,'秒開始')
