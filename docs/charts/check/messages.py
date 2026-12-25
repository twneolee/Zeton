#!/usr/bin/env python3
# 讀 zeton/msg/*.proto（只認得我們准用的那一小部分 proto3），給 lint.py、board.py、pdf.py 用
import glob,os,re
SIZE=dict(uint32=4,int32=4,uint64=8,int64=8,bool=1)
class Bad(Exception): pass
def load(root):
    """root 是放 zeton/ 的資料夾。回傳 (訊息, {package.enum: [(名稱, 值, 說明)]})"""
    out=[]; enums={}; files=sorted(glob.glob(root+'/zeton/msg/*.proto'),key=lambda f:(f.endswith('/test.proto'),f))
    if not files: raise Bad(root+'/zeton/msg 底下沒有 .proto')
    for f in files:
        M,E=load1(f); out+=M; enums.update(E)
    names=[m['event'] for m in out]
    for a in names:
        if names.count(a)>1: raise Bad(a+' 重複')
        for b in names:
            if b.startswith(a+'.'): raise Bad(f'{a} 是 event，就不能再有 {b}')
    return out,enums
def load1(path):
    """回傳 (訊息, enum)。訊息：[dict(group,event,name,desc,fields=[dict(id,name,type,size,at,key,desc)],size)]"""
    out=[]; enums={}; group=''; pkg=None; desc=''; cur=None; en=None; want=os.path.basename(path)[:-6]
    def bad(n,why): raise Bad(f'{os.path.basename(path)}:{n}: {why}')
    for n,l in enumerate(open(path,encoding='utf-8'),1):
        l=l.rstrip('\n'); s=l.strip()
        if en:
            if s=='}': en=None; continue
            m=re.fullmatch(r'([A-Z][A-Z0-9_]*) = (\d+);(?:\s*// (.*))?',s) or bad(n,'enum 這一行看不懂')
            if not enums[en] and (m[2]!='0' or not m[1].endswith('_UNSPECIFIED')): bad(n,'enum 的第一個要是 …_UNSPECIFIED = 0')
            if int(m[2])>255: bad(n,'enum 的值要在 255 以內')
            enums[en].append((m[1],int(m[2]),m[3] or '')); continue
        if n==1:
            if not s.startswith('// '): bad(n,'第一行要寫這一組是什麼')
            group=s[3:]; continue
        if cur:
            if s=='}':
                if cur['size']>40: bad(n,cur['event']+' 超過 40 bytes')
                out.append(cur); cur=None; desc=''; continue
            m=re.fullmatch(r'(\w+) ([a-z][a-z0-9_]*) = (\d+)(?: \[(.*)\])?;(?:\s*// (.*))?',s) or bad(n,'欄位看不懂，或用了不准用的寫法')
            t,name,i,opt,d=m.groups(); F=cur['fields']
            if t not in SIZE and t not in enums: bad(n,t+' 不能用')
            if int(i)!=len(F)+1: bad(n,'編號要從 1 開始、連續')
            if any(f['name']==name for f in F): bad(n,'欄位名稱重複')
            if not d: bad(n,'欄位後面要寫註解')
            size=0 if t in enums else SIZE[t]; key=False
            for o in filter(None,(opt or '').split(', ')):
                if o=='(zeton.key) = true': key=True
                elif o in('(zeton.bits) = 8','(zeton.bits) = 16') and (t=='uint32' or t in enums): size=int(o.split('= ')[1])//8
                else: bad(n,'選項看不懂：'+o)
            if not size: bad(n,'enum 一定要寫 (zeton.bits) = 8')
            if key and any(f['key'] for f in F): bad(n,'只能有一個 key')
            at=(cur['size']+size-1)//size*size; cur['size']=at+size
            F.append(dict(id=int(i),name=name,type=t,size=size,at=at,key=key,desc=d)); continue
        if m:=re.fullmatch(r'package ([a-z][a-z0-9_.]*);',s):
            pkg=m[1]
            if pkg!=want: bad(n,f'檔名要和 package 一樣：{pkg}.proto')
        elif s.startswith('//'): desc=s[2:].strip()
        elif m:=re.fullmatch(r'message ([a-z][a-z0-9_]*) \{(\})?',s):
            if not desc: bad(n,m[1]+' 上面要寫註解')
            if not pkg and want!='test': bad(n,'要先寫 package')
            cur=dict(group=group,name=m[1],event=(pkg+'.' if pkg else '')+m[1],desc=desc,fields=[],size=0)
            if m[2]: out.append(cur); cur=None; desc=''
        elif m:=re.fullmatch(r'enum (\w+) \{',s): en=m[1]; enums[en]=[]; desc=''
        elif s and not re.fullmatch(r'syntax = "proto3";|import "zeton/options\.proto";',s): bad(n,'看不懂')
    if cur or en: bad(n,'最後少了 }')
    return out,{(pkg+'.' if pkg else '')+a:v for a,v in enums.items()}
