#!/usr/bin/env python3
# 從使用者給的原圖做出開機畫面要用的素材。用法：gen_logo.py 原圖 Montserrat.woff2 輸出目錄
#   symbol.png    8 字環，8 位元灰階，底是 0；畫的時候「底色＋這個值」，所以放在哪種深色底都接得起來
#   symbol-small.png  同上，小的一份，給核心的日誌畫面
#   wordmark.png  ZETON OS，8 位元透明度
#   seal.png      印章「無極」，8 位元透明度。原圖裡的字糊掉了，用真的字重做
import os,sys,numpy as np
from PIL import Image,ImageDraw,ImageFont,ImageFilter
from fontTools.ttLib import TTFont
src,mont,out=sys.argv[1:]
a=np.asarray(Image.open(src).convert('L')).astype(float)
X0,Y0,X1,Y1=368,712,712,1092; s=np.clip(a[Y0:Y1,X0:X1]-15,0,255)*255/240
h,w=s.shape; y,x=np.mgrid[0:h,0:w]
edge=np.clip(np.minimum.reduce([x,y,w-1-x,h-1-y])/26,0,1); s*=edge*edge*(3-2*edge)       # 光暈到邊緣收成 0，看不出方框
Image.fromarray(np.clip(s,0,255).round().astype('uint8')).save(out+'/symbol.png',optimize=True)
Image.open(out+'/symbol.png').resize((116,128),Image.LANCZOS).save(out+'/symbol-small.png',optimize=True)
f=TTFont(mont); f.flavor=None; f.save(out+'/m.ttf')
K=8; F=ImageFont.truetype(out+'/m.ttf',45*K); t='ZETON OS'; sp=2.2*K
W=int(sum(F.getlength(c) for c in t)+sp*(len(t)-1)); im=Image.new('L',(W+4*K,48*K)); d=ImageDraw.Draw(im); p=2*K
for c in t: d.text((p,40*K),c,font=F,fill=255,anchor='ls'); p+=F.getlength(c)+sp
im=im.crop((0,im.getbbox()[1]-2*K,im.width,im.getbbox()[3]+2*K)); im=im.crop((0,0,im.width//K*K,im.height//K*K))
im.resize((im.width//K,im.height//K),Image.BOX).save(out+'/wordmark.png',optimize=True)
SW,SH=30,54; im=Image.new('L',(SW*K,SH*K)); d=ImageDraw.Draw(im); d.rounded_rectangle((K,K,SW*K-K,SH*K-K),5*K,outline=255,width=int(1.7*K))
N=ImageFont.truetype('/usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc',21*K,index=3)
for c,cy in(('無',15.5),('極',38.5)): d.text((SW*K/2,cy*K),c,font=N,fill=255,anchor='mm')
im.resize((SW,SH),Image.BOX).save(out+'/seal.png',optimize=True)
os.remove(out+'/m.ttf')
