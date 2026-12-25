# 從 docs/charts/*.scxml 產生白板的 UML 狀態圖（元件存成 board.json）。在 docs/charts 底下執行
import json,re,sys,glob,os
import xml.etree.ElementTree as ET
D='./'; N='{http://www.w3.org/2005/07/scxml}'
els={}; cnt=[0]
def add(e): cnt[0]+=1; i=f'u{cnt[0]}'; els[i]=e; return i
width=lambda s,f=16: sum(f if ord(c)>0x2000 else f*.56 for c in s)
class P(ET.TreeBuilder): pass
def load(n):
    p=ET.XMLParser(target=ET.TreeBuilder(insert_comments=True)); return ET.fromstring(open(D+n+'.scxml').read(),p)
def parse(n):
    root=load(n); S=[];C={};T=[]
    def walk(el,par):
        k=list(el)
        for i,c in enumerate(k):
            if c.tag in(N+'state',N+'final'):
                # 說明：state 開始標籤後第一個註解（在裡面）或緊接在後（自我結束）
                inner=[x for x in c]; com=None
                iv=[x for x in c if x.tag==N+'invoke']
                if inner and inner[0].tag is ET.Comment: com=inner[0].text
                elif i+1<len(k) and k[i+1].tag is ET.Comment: com=k[i+1].text
                ch=[x for x in c if x.tag in(N+'state',N+'final')]
                s=dict(id=c.get('id'),com=(com or '').strip(),par=par,final=c.tag==N+'final',kids=[x.get('id') for x in ch],init=c.get('initial'),entry=[],exit=[],internal=[],act=False)
                for x in iv: s['entry'].append('叫起 '+x.get('src').replace('.scxml','')+'，離開就收掉')
                S.append(s);C[s['id']]=s
                q=list(c)
                for j,t in enumerate(q):
                    if t.tag in(N+'onentry',N+'onexit'):
                        for x in t: s['entry' if t.tag==N+'onentry' else 'exit'].append(f"送 {x.get('event')} 給 {who(x.get('target'))}")
                    if t.tag==N+'transition':
                        cm=q[j+1].text.strip() if j+1<len(q) and q[j+1].tag is ET.Comment else ''
                        ev=t.get('event').split(); cs=cm.split('／') if cm else ['']*len(ev)
                        if len(cs)!=len(ev): cs=[cm]+['']*(len(ev)-1)
                        lab='、'.join(e+(f'（{c}）' if c else '') for e,c in zip(ev,cs))
                        if any(e=='done' or e.startswith('error') or e in('limit','console.ok','scan.finished') or e.startswith('dhcp.') for e in ev): s['act']=True
                        snd=[f"送 {x.get('event')} 給 {who(x.get('target'))}" for x in t if x.tag==N+'send']
                        tg=t.get('target')
                        if tg and snd: lab+=' / '+'、'.join(snd)
                        if not tg: s['internal'].append(f"{ev[0]} / "+(snd[0] if snd else cs[0]))
                        elif tg in s['kids']: s['internal'].append('、'.join(ev)+(f'（{cm}）' if cm else '')+' → '+tg)
                        elif tg==s['id']: s['internal'].append('、'.join(ev)+' / 重新進來')
                        else: T.append((s['id'],tg,lab))
                walk(c,s['id'])
    walk(root,None)
    if n in FN:
        for s in S: s['act']=s['id'] in FN[n].split()
    return root,S,C,T
def who(t): return {'#_peer':'它的驅動','#_parent':'主圖','#_target':'z-target','#_watchers':'看的人','#_init':'z-init','#_service':'z-service','#_asker':'提案的 AI','#_fix':'z-fix'}.get(t,t[1:])
# 有函式的 state：沒列的圖用猜的（會自己送 done、error.* 的才有）
FN={'z-gfx':'claiming showing','z-screen':'adopt own lent recalling none','z-taiji':'choosing yang_monitors yin_monitors','z-watcher':'monitoring diagnosing proposing','z-fix':'checking trial reverting','trap':'syscall timer irq fault leaving','z-init':'suspend check reclaim backup services alone','z-service':'adopt waiting starting running inspecting held stopping retiring quarantined gave_up',
 'z-debugd':'attach gdb flushing','z-gdb':'halted session_on_target_gone','z-target':'noting skipping joining holding halted resuming releasing watched_on_watch_off','z-mailbox':'sending arming clearing continuing reloading answering'}
cls=lambda n:n[2:].replace('-','_')
def chart(n,page,y0):
    root,S,C,T=parse(n); leaf=[s for s in S if not s['kids']]
    W=270; raw=lambda s:[f"**{s['id']}**",s['com']]+body(s); nl=lambda s:sum(len(wrap(l,W-56)) for l in raw(s) if l)
    def wrap(t,w):
        t=t.split('：')[0] if False else t; out=[];cur=''
        for ch in t:
            if width(cur+ch,14)>w: out.append(cur);cur=''
            cur+=ch
        return out+[cur] if cur else out
    def body(s):
        b=[]
        if s['act']: b.append(f"entry / {s['id']}()")
        for x in s['entry']: b.append('entry / '+x)
        for x in s['internal']: b.append(x)
        for x in s['exit']: b.append('exit / '+x)
        if not s['act'] and not s['kids'] and not s['entry']: b.append('沒有函式，只等 event' if any(a in(s['id'],s['par']) for a,_,_ in T) else '沒有函式')
        return b
    H=max(nl(s) for s in leaf)*20+28
    idx={s['id']:i for i,s in enumerate(leaf)}
    pos=lambda i: idx[i] if i in idx else sum(idx[k] for k in C[i]['kids'])/len(C[i]['kids'])
    comp=[s for s in S if s['kids']]
    M={}
    for a,b,l in T: M.setdefault((a,b),[]).append(l)
    E=[(a,b,'、'.join(l)) for (a,b),l in M.items()]
    GAP=170; pitch=W+GAP
    straight=[];arcs=[]
    for a,b,l in E:
        if a in idx and b in idx and pos(b)-pos(a)==1 and width(l,14)<GAP-24 and C[a]['par']==C[b]['par']: straight.append((a,b,l))
        else: arcs.append((a,b,l))
    for a,b,l in arcs: pitch=max(pitch,min(470,(width(l,14)+50)/max(.5,abs(pos(b)-pos(a)))))
    pitch=round(pitch)
    inn=lambda a,b:a in idx and b in idx and C[a]['par'] and C[a]['par']==C[b]['par']
    nin=0
    for c in comp:
        for f in(1,-1): nin=max(nin,sum(1 for a,b,l in arcs if inn(a,b) and C[a]['par']==c['id'] and (pos(b)-pos(a))*f>0))
    half=H/2+(34+(nin-1)*38+30 if nin else 30)
    base=(half+66) if comp else H/2+34
    up=[];dn=[]
    def level(L,x0,x1):
        for k,row in enumerate(L):
            if all(x1<=a or x0>=b for a,b in row): row.append((x0,x1)); return k
        L.append([(x0,x1)]); return len(L)-1
    plan=[];INN={}
    for a,b,l in sorted(arcs,key=lambda e:abs(pos(e[1])-pos(e[0]))):
        pa,pb=pos(a),pos(b); L=up if pb>pa else dn
        if inn(a,b):
            q=INN.setdefault((C[a]['par'],pb>pa),[]); q.append(1); plan.append((a,b,l,(-1 if pb>pa else 1)*(H/2+34+(len(q)-1)*38))); continue
        mid=(pa+pb)/2; hw=width(l,14)/2/pitch+.03
        k=level(L,min(pa,pb,mid-hw),max(pa,pb,mid+hw)); plan.append((a,b,l,(-1 if L is up else 1)*(base+k*38)))
    top=base+len(up)*38+30; bot=base+len(dn)*38+20
    yc=y0+top+60; X=300
    x=lambda p:round(X+p*pitch)
    tot=x(len(leaf)-1)+W+(66 if comp else 30)
    ttl=root.get('name')
    head=next((l for l in open(D+n+'.scxml')),'').strip('<!- >\n')
    fn=[s+'()' for s in FN[n].split()] if n in FN else [s['id']+'()' for s in leaf if s['act']]
    box=[f"**class {cls(n)}**",f"{n}.scxml","────────","資料：之後補","────────"]+(fn or ['（還沒有函式）'])
    bh=len(box)*21+26
    bh=max(bh,120)
    ytop=y0+28; hh=max(top+bot+60,bh+60)
    yc=round(ytop+30+top)
    if bh+48>top+bot+60: yc=round(ytop+hh/2)
    out=add(dict(page=page,type='container',x=-24,y=ytop,w=tot+24,h=round(hh),text=head.replace('（階段',' （階段')[:90]))
    add(dict(page=page,type='shape',kind='rect',x=0,y=round(ytop+28),w=210,h=bh,color='gray',size='small',textAlign='left',text='\n'.join(box)))
    ids={}
    for s in comp:
        ks=[idx[k] for k in s['kids']]; ex=[*body(s)]
        c=dict(page=page,type='container',x=x(min(ks))-36,y=round(yc-half),w=(max(ks)-min(ks))*pitch+W+72,h=round(half*2),text='　'.join([s['id'],s['com']]))
        ids[s['id']]=add(c)
        if ex: add(dict(page=page,type='text',x=x(min(ks))-24,y=round(yc+half-25),size='small',text='　'.join(ex)))
    for s in leaf:
        i=x(idx[s['id']]); col='blue' if any(a==s['id'] or a==s['par'] for a,_,_ in T) else 'gray'
        if n=='z-debugd' and s['id'] in('attach','text','quiet'): col='green'
        L=[l for l in raw(s) if l]; ids[s['id']]=add(dict(page=page,type='shape',kind='rounded',x=i,y=round(yc-H/2),w=W,h=H,color=col,size='small',text='\n'.join(L)))
        if s['final']: add(dict(page=page,type='shape',kind='ellipse',x=i+W-34,y=round(yc-H/2+10),w=22,h=22,color='#1f2328',size='small',text=''))
    ini=root.get('initial'); 
    def dot(sid):
        d=add(dict(page=page,type='shape',kind='ellipse',x=x(idx[sid])-64 if sid in idx else x(min(idx[k] for k in C[sid]['kids']))-100,y=round(yc-11),w=22,h=22,color='#1f2328',size='small',text=''))
        add(dict(page=page,type='arrow',**{'from':d},to=ids[sid],fromSide='right',toSide='left'))
    dot(ini)
    for a,b,l in straight: add(dict(page=page,type='arrow',**{'from':ids[a]},to=ids[b],fromSide='right',toSide='left',label=l))
    for a,b,l,d in plan: add(dict(page=page,type='arrow',**{'from':ids[a]},to=ids[b],label=l,bends=['v',round(d)]))
    return ytop+round(hh),tot
SV=[('z-devd',['z-devd'],'P5','找裝置，回報給 z-init'),('z-blkd',['z-blkd'],'P5','磁碟驅動'),('z-fsd',['z-fsd','z-disk','z-volume'],'P5、P12','檔案系統、掛載、卸載'),('z-inputd',['z-inputd'],'P6','鍵盤驅動'),('z-gfx',['z-gfx','z-screen'],'P3、P6','畫面'),('z-shell',['z-shell'],'P4','命令列'),('z-nicd',['z-nicd'],'P7','網路卡驅動，一張卡一份'),('z-netd',['z-netd','z-link'],'P7','網路協定，每張卡一份 z-link'),('z-tlsd',['z-tlsd'],'P11','TLS 加密連線'),('z-tensor-pool',['z-tensor-pool'],'P8','共用大塊記憶體'),('z-usbd',['z-usbd'],'P13','USB 控制器'),('z-usbblkd',['z-usbblkd'],'P13','隨身碟'),('z-debugd',['z-debugd','z-gdb'],'P2','序列埠給誰用、GDB 連線'),
('z-target',['z-target'],'P2','被除錯的一支服務（z-debugd 的圖）'),('z-mailbox',['z-mailbox'],'P2','面板的命令（z-debugd 的圖）'),
('AI 診斷',['z-taiji','z-watcher','z-fix'],'P3','太極、陽、陰，和 z-init 的提案檢查')]
if __name__=='__main__':
    pages={'p12':dict(at=12,name='基本服務（流程骨架）',parent=None)}
    T=lambda pg,y,t,**k: add(dict(page=pg,type='text',x=-24,y=y,text=t,**k))
    T('p12',-166,'基本服務：先畫流程，再寫程式',size='title')
    T('p12',-88,'14 組、23 張圖，每組一個子頁，一支一支補。圖從 .scxml 自動產生，畫法照 UML 狀態圖。都用直譯器放在一起跑過，隨機當機、裝置出錯後能回到正常；驗的是流程，不是程式。z-debugd 做完了；P3 要用的 z-gfx 和 AI 診斷補完了，可以開始寫。下一支補 z-shell。',wrap=1000)
    rows={'r0':dict(at=0,a='服務',b='做什麼',c='圖（一張圖一個 class）',d='哪一步做',e='進度')}
    ds=[x for x in SV if x[0] not in('z-target','z-mailbox')]
    for k,(s,cs,p,t) in enumerate(ds,1): rows[f'r{k}']=dict(at=k,a=s,b='序列埠、日誌、GDB、停點' if s=='z-debugd' else t,c='z-debugd、z-gdb、z-target、z-mailbox' if s=='z-debugd' else '、'.join(cs),d=p,e={'z-debugd':'做完了（P2）','z-gfx':'流程補完了','AI 診斷':'流程補完了'}.get(s,'骨架'))
    add(dict(page='p12',type='table',x=-24,y=20,cols={'a':dict(at=1,w=150),'b':dict(at=2,w=280),'c':dict(at=3,w=330),'d':dict(at=4,w=110),'e':dict(at=5,w=240)},rows=rows))
    add(dict(page='p12',type='text',x=1130,y=20,wrap=400,text='**怎麼看圖**\n- 黑點：從這裡開始\n- 圓角方塊：state，第二行是中文說明\n- entry / 進來時執行；exit / 離開時執行\n- 事件 / 動作：不換 state，只做這件事\n- 箭頭：收到這個 event 就走過去，括號是說明\n- 大框裡面還有 state：在裡面任何一格都適用\n- 灰色：終點，不再自己動作\n- 灰色方框：這張圖的 class'))
    add(dict(page='p12',type='text',x=1130,y=330,wrap=400,text='**畫圖時就抓到的錯**\n- z-usbd 正在認裝置時，z-usbblkd 重啟後來問會被漏掉，永遠等不到隨身碟\n- 兩顆磁碟共用一張圖：拔隨身碟會連累硬碟。改成每顆磁碟一份 z-disk\n- 兩張網路卡一樣，改成每張一份 z-link\n- z-inputd 送了沒有人收的 event，拿掉\n- 太極互換時不看對方在不在，會沒有人值班\n- 服務重啟時通道還留著舊的 event，兩邊會同時畫。改成先清通道'))
    for k,(s,cs,p,t) in enumerate(SV):
        pg=f'p{13+k}'; pages[pg]=dict(at=13+k,name=s,parent='p25' if s in('z-target','z-mailbox') else 'p12')
        T(pg,-150,s+'：'+t,size='title'); T(pg,-76,({'z-debugd':'P2 已經做完。綠色已經在跑，灰色是終點。','z-target':'P2 已經做完。綠色已經在跑。','z-mailbox':'P2 已經做完。','z-gfx':'流程補完了，P3 做。z-screen 由 z-init 跑，決定畫面歸誰，任何時候只有一邊在畫。','AI 診斷':'流程補完了，P3 做。重啟由 z-init 立刻做；AI 只找原因、提案，換不換由 z-init 決定。z-yang、z-yin 都跑 z-watcher。'}.get(s) or f'骨架，{p} 做。藍色是還沒做的，灰色是終點。之後補完整流程時先改 .scxml，再更新這一頁。'),wrap=1100)
        y=0
        for c in cs: y,_=chart(c,pg,y); y+=50
    json.dump(dict(pages=pages,els=els),open('board.json','w'),ensure_ascii=False)
    print(len(els),'元件'); 
    for pg in pages:
        e=[x for x in els.values() if x['page']==pg and x['type'] in('shape','container')]
        if e: print(pg,pages[pg]['name'],'寬',max(x['x']+x['w'] for x in e),'高',max(x['y']+x['h'] for x in e))
