#!/usr/bin/env python3
# 讀 zeton/messages.proto（只認得我們准用的那一小部分 proto3），給 lint.py、board.py、pdf.py 用
import os,re
SIZE=dict(uint32=4,int32=4,uint64=8,int64=8,bool=1)
class Bad(Exception): pass
def camel(e): return ''.join(w.capitalize() for w in re.split(r'[.\-]',e))
def load(path):
    """回傳 (訊息, enum)。訊息：[dict(group,event,desc,fields=[dict(id,name,type,size,at,key,desc)],size)]"""
    out=[]; enums={}; group=''; desc=''; cur=None; en=None
    def bad(n,why): raise Bad(f'{os.path.basename(path)}:{n}: {why}')
    for n,l in enumerate(open(path,encoding='utf-8'),1):
        l=l.rstrip('\n'); s=l.strip()
        if en:
            if s=='}': en=None; continue
            m=re.fullmatch(r'([A-Z][A-Z0-9_]*) = (\d+);(?:\s*// (.*))?',s) or bad(n,'enum 這一行看不懂')
            if not enums[en] and (m[2]!='0' or not m[1].endswith('_UNSPECIFIED')): bad(n,'enum 的第一個要是 …_UNSPECIFIED = 0')
            if int(m[2])>255: bad(n,'enum 的值要在 255 以內')
            enums[en].append((m[1],int(m[2]),m[3] or '')); continue
        if cur:
            if s=='}':
                if not cur['event']: bad(n,cur['name']+' 沒有寫 (zeton.event)')
                if cur['size']>40: bad(n,cur['event']+' 超過 40 bytes')
                out.append(cur); cur=None; desc=''; continue
            if m:=re.fullmatch(r'option \(zeton\.event\) = "([a-z][a-z0-9.\-]*)";',s):
                cur['event']=m[1]
                if camel(m[1])!=cur['name']: bad(n,f"{m[1]} 的訊息要叫 {camel(m[1])}")
                continue
            m=re.fullmatch(r'(\w+) ([a-z][a-z0-9_]*) = (\d+)(?: \[(.*)\])?;(?:\s*// (.*))?',s) or bad(n,'欄位看不懂，或用了不准用的寫法')
            t,name,i,opt,d=m.groups(); F=cur['fields']
            if t not in SIZE and t not in enums: bad(n,t+' 不能用')
            if int(i)!=len(F)+1: bad(n,'編號要從 1 開始、連續')
            if any(f['name']==name for f in F): bad(n,'欄位名稱重複')
            if not d: bad(n,'欄位後面要寫註解')
            size=1 if t in enums else SIZE[t]; key=False
            for o in filter(None,(opt or '').split(', ')):
                if o=='(zeton.key) = true': key=True
                elif o in('(zeton.bits) = 8','(zeton.bits) = 16') and (t=='uint32' or t in enums): size=int(o.split('= ')[1])//8
                else: bad(n,'選項看不懂：'+o)
            if key and any(f['key'] for f in F): bad(n,'只能有一個 key')
            at=(cur['size']+size-1)//size*size; cur['size']=at+size
            F.append(dict(id=int(i),name=name,type=t,size=size,at=at,key=key,desc=d)); continue
        if m:=re.fullmatch(r'// ==== (.*) ====',s): group=m[1]; desc=''
        elif s.startswith('//'): desc=s[2:].strip()
        elif m:=re.fullmatch(r'message (\w+) \{',s):
            if not desc: bad(n,m[1]+' 上面要寫註解')
            if any(x['name']==m[1] for x in out): bad(n,m[1]+' 重複')
            cur=dict(group=group,name=m[1],event='',desc=desc,fields=[],size=0)
        elif m:=re.fullmatch(r'enum (\w+) \{',s): en=m[1]; enums[en]=[]; desc=''
        elif s and not re.fullmatch(r'syntax = "proto3";|package zeton\.msg;|import "zeton/options\.proto";',s): bad(n,'看不懂')
    if cur or en: bad(n,'最後少了 }')
    return out,enums
