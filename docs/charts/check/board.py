# 從 docs/charts/*.scxml 產生白板的 UML 狀態圖（元件存成 board.json）。在 docs/charts 底下執行
import json,re,sys,glob,os,random
import xml.etree.ElementTree as ET
D='./'; N='{http://www.w3.org/2005/07/scxml}'
els={}; cnt=[0]
def add(e): cnt[0]+=1; i=f'u{cnt[0]}'; els[i]=e; return i
width=lambda s,f=16: sum(f if ord(c)>0x2000 else f*.56 for c in s)
class P(ET.TreeBuilder): pass
CUR=['']
def path(n):
    for q in(D+'next/'+n,D+n,D+'../../kernel/'+n):
        if os.path.exists(q+'.scxml'): return q+'.scxml'   # next/ 有新版就畫新版
def load(n):
    p=ET.XMLParser(target=ET.TreeBuilder(insert_comments=True)); return ET.fromstring(open(path(n)).read(),p)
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
                        lab=[e+(f'（{c}）' if c else '') for e,c in zip(ev,cs)]
                        if any(e=='done' or e.startswith('error') or e in('limit','console.ok','scan.finished') or e.startswith('dhcp.') for e in ev): s['act']=True
                        snd=[f"送 {x.get('event')} 給 {who(x.get('target'))}" for x in t if x.tag==N+'send']
                        tg=t.get('target')
                        if tg and snd: lab+=['/ '+x for x in snd]
                        if not tg: s['internal'].append(f"{ev[0]} / "+(snd[0] if snd else cs[0]))
                        elif tg in s['kids']: s['internal'].append('、'.join(ev)+(f'（{cm}）' if cm else '')+' → '+tg)
                        elif tg==s['id']: s['internal'].append('、'.join(ev)+' / 重新進來')
                        else: T.append((s['id'],tg,lab))
                walk(c,s['id'])
    walk(root,None)
    if n in FN:
        for s in S: s['act']=s['id'] in FN[n].split()
    return root,S,C,T
def who(t): return '送字的那支' if t=='#_peer' and CUR[0]=='z-session' else {'#_peer':'它的驅動','#_parent':'主圖','#_target':'z-target','#_watchers':'看的人','#_init':'z-init','#_service':'z-service','#_asker':'提案的 AI','#_fix':'z-fix'}.get(t,t[1:])
# 有函式的 state：沒列的圖用猜的（會自己送 done、error.* 的才有）
FN={'z-shell':'waiting serving','z-session':'offline online prompt parsing confirming running working cancelling printing absent','kernel':'console memory traps framebuffer ipc modules statemap root degraded panic','z-gfx':'claiming showing framebuffer probing native headless','z-screen':'adopt own lent recalling none','z-taiji':'choosing yang_monitors yin_monitors','z-watcher':'monitoring diagnosing proposing','z-fix':'checking trial reverting','trap':'syscall timer irq fault leaving','z-init':'suspend check reclaim backup services alone rebooting','z-service':'adopt waiting starting running inspecting held stopping retiring quarantined gave_up',
 'z-debugd':'attach gdb flushing','z-gdb':'halted session_on_target_gone','z-target':'noting skipping joining holding halted resuming releasing watched_on_watch_off','z-mailbox':'sending arming clearing continuing reloading answering'}
cls=lambda n:(n[2:] if n.startswith('z-') else n).replace('-','_')
def chart(n,page,x0,y0,done=(),title=None,todo=()):
    # 直列：state 由上往下排。往下走的線在右邊，往回走的在左邊；文字擺在線旁邊、一個 event 一行
    CUR[0]=n; root,S,C,T=parse(n); leaf=[s for s in S if not s['kids']]
    W=300; LH=20
    def wrap(t,w):
        out=[];cur=''
        for ch in re.findall(r'[A-Za-z0-9_.*#\-]+|.',t):
            if cur and width(cur+ch,14)>w and ch not in '）)，；、。': out.append(cur);cur='';ch=ch.strip()
            cur+=ch
        return out+[cur] if cur else out
    def body(s):
        b=[]
        if s['act']: b.append(f"entry / {s['id']}()")
        b+=['entry / '+x for x in s['entry']]+s['internal']+['exit / '+x for x in s['exit']]
        if not s['act'] and not s['kids'] and not s['entry']: b.append('沒有函式，只等 event' if any(a in(s['id'],s['par']) for a,_,_ in T) else '沒有函式')
        return b
    raw=lambda s:[l for l in [f"**{s['id']}**",s['com']]+body(s) if l]
    idx={s['id']:i for i,s in enumerate(leaf)}
    comp=[s for s in S if s['kids']]
    M={}
    for a,b,l in T: M.setdefault((a,b),[]).extend(l)
    def lab(L):
        o=[]
        for l in L: o+=wrap(l,250)
        return o
    E=[(a,b,lab(l)) for (a,b),l in M.items()]
    straight={a:(b,l) for a,b,l in E if a in idx and b in idx and idx[b]==idx[a]+1 and C[a]['par']==C[b]['par']}
    # 直的位置
    R={}; y=64; box={}
    for i,s in enumerate(leaf):
        p=s['par']; first=p and (i==0 or leaf[i-1]['par']!=p)
        if first: box[p]=[y+26,0]; y+=60
        h=sum(len(wrap(l,W-44)) for l in raw(s))*LH+26
        R[s['id']]=(y,h); y+=h
        last=p and (i==len(leaf)-1 or leaf[i+1]['par']!=p)
        if last:
            y+=30+len(body(C[p]))*LH; box[p][1]=y; y+=44
        elif s['id'] in straight: y+=len(straight[s['id']][1])*LH+(48 if len(straight[s['id']][1])==1 else 34)
        else: y+=46
    bot=y
    cy=lambda k: R[k][0]+R[k][1]/2 if k in R else sum(box[k])/2
    arcs=[(a,b,l,1 if cy(b)>cy(a) else -1) for a,b,l in E if not(a in straight and straight[a][0]==b)]
    SB=[(8,max(width(t,14) for t in l)+16,R[a][0]+R[a][1]+8,R[a][0]+R[a][1]+20+len(l)*LH) for a,(b,l) in straight.items()]   # 直線旁邊的字
    ext={}                                   # 大框左右各多寬
    inner=lambda a,b:C[a]['par'] and a in idx and b in idx and C[a]['par']==C[b]['par']
    placed={}
    nst={}
    for a,b,l,d in arcs:
        for k in(a,b): nst[(k,d)]=nst.get((k,d),0)+1
    ov=lambda a,b,c,d:a<d and c<b
    sp=lambda k,d: min(12*nst[(k,d)],(R[k][1] if k in R else 400)/2-6)
    def edge(k,d): return ext[k][0 if d<0 else 1] if k in box else W/2
    def items(o):                             # 一條線佔的地方：直段、兩段橫線、文字
        a,b,l,d,x,ly,w,h=o
        st=[(min(edge(k,d),x),max(edge(k,d),x),cy(k)-sp(k,d),cy(k)+sp(k,d)) for k in(a,b)]
        return x,min(cy(a),cy(b)),max(cy(a),cy(b)),st,(x+8,x+12+w,ly,ly+h)
    def place(a,b,l,d,base,lim):
        w=max(width(t,14) for t in l); h=len(l)*LH; ya,yb=sorted((cy(a),cy(b))); best=None
        oth=[items(o) for k,o in placed.items() if o[3]==d and k!=(a,b)]
        if d>0: oth=oth+[(-99,0,0,[],b_) for b_ in SB]
        x=base
        while x<base+1100:
            c0=(x-base)*1.0
            if best and c0>=best[0]: break
            o=(a,b,l,d,x,0,w,h); vx,v0,v1,st,_=items(o)
            for ox,o0,o1,ost,ob in oth:
                if abs(ox-x)<24 and ov(v0-14,v1+14,o0,o1): c0+=1500
                if ob[0]-10<x<ob[1]+10 and ov(v0,v1,ob[2],ob[3]): c0+=2000
                for s in ost:
                    if s[0]<x<s[1] and ov(v0,v1,s[2],s[3]): c0+=25
                for s in st:
                    if s[0]<ox<s[1] and ov(s[2],s[3],o0,o1): c0+=25
                    if ov(s[0],s[1],ob[0],ob[1]) and ov(s[2],s[3],ob[2],ob[3]): c0+=2000
            ly=ya+4; 
            while ly<=max(ya+4,yb-h-4):
                bx=(x+8,x+12+w,ly,ly+h); c=c0+abs(ly+h/2-cy(a))*.25+sum(200 for k in(a,b) if nst[(k,d)]>1 and ov(ly,ly+h,cy(k)-sp(k,d),cy(k)+sp(k,d)))
                if not best or c<best[0]:
                    for ox,o0,o1,ost,ob in oth:
                        if bx[0]-10<ox<bx[1]+10 and ov(o0-4,o1+4,bx[2],bx[3]): c+=2000
                        if ov(bx[0]-8,bx[1]+8,ob[0],ob[1]) and ov(bx[2]-6,bx[3]+6,ob[2],ob[3]): c+=2000
                        for s in ost:
                            if ov(bx[0],bx[1],s[0],s[1]) and ov(bx[2]-3,bx[3]+3,s[2],s[3]): c+=2000
                    for s in st:
                        if ov(bx[2]-3,bx[3]+3,s[2],s[3]) and bx[0]<s[1]-1: c+=2000
                    for k in lim:
                        if ov(bx[2]-8,bx[3]+8,*box[k]) and bx[0]<ext[k][0 if d<0 else 1]+6: c+=3000
                    if not best or c<best[0]: best=(c,x,ly)
                ly+=10
            x+=12
        placed[(a,b)]=(a,b,l,d,best[1],best[2],w,h); return best[0]
    order=sorted(arcs,key=lambda e:abs(cy(e[1])-cy(e[0])))
    for c in comp: ext[c['id']]=[W/2+34,W/2+34]
    inn=[e for e in order if inner(e[0],e[1])]; outr=[e for e in order if not inner(e[0],e[1])]
    rnd=random.Random(1)
    def solve(L,arg):                         # 換幾種順序試，留最不擠的
        best=None
        for t in range(12):
            placed.clear(); Q=list(L)
            if t: rnd.shuffle(Q)
            for r in range(4): cost=[place(*e,*arg(e)) for e in Q]
            if best is None or sum(cost)<best[0]: best=(sum(cost),dict(placed),sum(c>1500 for c in cost))
            if t>3 and not best[2]: break
        placed.clear(); placed.update(best[1]); return best[2]
    solve(inn,lambda e:(W/2+30,[]))
    for (a,b),o in placed.items():
        p=C[a]['par']; k=0 if o[3]<0 else 1; ext[p][k]=max(ext[p][k],o[4]+12+o[6]+22)
    for a,(b,l) in straight.items():
        if C[a]['par']: ext[C[a]['par']][1]=max(ext[C[a]['par']][1],34+max(width(t,14) for t in l))
    keep=dict(placed); placed.clear()
    def out_(e):
        ya,yb=sorted((cy(e[0]),cy(e[1]))); lim=[k for k in box if ov(ya-20,yb+20,*box[k])]
        return max([W/2+30]+[ext[k][0 if e[3]<0 else 1]+26 for k in lim]),lim
    bad=solve(outr,out_)
    placed.update(keep)
    if bad: print('  !!',n,'有',bad,'條線擠在一起')
    # 橫的範圍，左上角放 class
    fn=[s+'()' for s in FN[n].split()] if n in FN else [s['id']+'()' for s in leaf if s['act']]
    cb=[f"**class {cls(n)}**",f"{n}.scxml","────────",*DATA.get(n,'資料：之後補').split('\n'),"────────"]+(fn or ['（還沒有函式）'])
    bh=len(cb)*21+26; cbw=230
    L=[(W/2+20,0,bot)]+[(o[4]+12+o[6],min(cy(o[0]),cy(o[1]))-30,max(cy(o[0]),cy(o[1]))) for o in placed.values() if o[3]<0]+[(ext[k][0],*box[k]) for k in box]
    rt=max([W/2+20]+[b_[1]+10 for b_ in SB]+[o[4]+12+o[6] for o in placed.values() if o[3]>0]+[ext[k][1] for k in box])
    left=max(max(v for v,_,_ in L)+24,max(v for v,t,_ in L if t<bh+60)+cbw+60)
    head=title or next((l for l in open(path(n))),'').strip('<!- >\n').replace('（階段',' （階段')
    fw=max(round(left+rt+30),620); cx=x0+left; H=max(bot+6,bh+60)
    X=lambda d,v:round(cx+d*v)
    add(dict(page=page,type='container',x=x0,y=y0,w=fw,h=round(H),text=head[:int(fw/15)]))
    add(dict(page=page,type='shape',kind='rect',x=x0+24,y=y0+28,w=cbw,h=bh,color='gray',size='small',textAlign='left',text='\n'.join(cb)))
    ids={}; mid={}
    for s in comp:
        k=s['id']; l,r=X(-1,ext[k][0]),X(1,ext[k][1]); t,b=box[k]; mid[k]=(l+r)/2
        ids[k]=add(dict(page=page,type='container',x=l,y=round(y0+t),w=r-l,h=round(b-t),text='　'.join([k,s['com']])))
        if body(s): add(dict(page=page,type='text',x=l+16,y=round(y0+b-len(body(s))*LH-12),size='small',text='\n'.join(body(s))))
    for s in leaf:
        k=s['id']; t,h=R[k]; mid[k]=cx
        col='blue' if any(a in(k,s['par']) for a,_,_ in T) else 'gray'
        if done==1: col='blue' if k in todo else 'green'
        ids[k]=add(dict(page=page,type='shape',kind='rounded',x=round(cx-W/2),y=round(y0+t),w=W,h=h,color=col,size='small',text='\n'.join(raw(s))))
        if s['final']: add(dict(page=page,type='shape',kind='ellipse',x=round(cx+W/2-34),y=round(y0+t+10),w=22,h=22,color='#1f2328',size='small',text=''))
    def dot(k):
        if k in box:                          # 大框上面有名稱，黑點放左邊
            yy=round(y0+sum(box[k])/2-11); d=add(dict(page=page,type='shape',kind='ellipse',x=X(-1,ext[k][0])-64,y=yy,w=22,h=22,color='#1f2328',size='small',text=''))
            return add(dict(page=page,type='arrow',**{'from':d},to=ids[k],fromSide='right',toSide='left'))
        t=R[k][0] if k in R else box[k][0]
        d=add(dict(page=page,type='shape',kind='ellipse',x=round(mid[k]-11),y=round(y0+t-58),w=22,h=22,color='#1f2328',size='small',text=''))
        add(dict(page=page,type='arrow',**{'from':d},to=ids[k],fromSide='bottom',toSide='top'))
    dot(root.get('initial'))
    txt=lambda x,y,l:add(dict(page=page,type='text',x=round(x),y=round(y),size='small',text='\n'.join(l)))
    for a,(b,l) in straight.items():
        add(dict(page=page,type='arrow',**{'from':ids[a]},to=ids[b],fromSide='bottom',toSide='top',**(dict(label=l[0]) if len(l)==1 else {})))
        if len(l)>1: txt(cx+12,y0+R[a][0]+R[a][1]+14,l)
    for a,b,l,d,x,ly,w,h in placed.values():
        add(dict(page=page,type='arrow',**{'from':ids[a]},to=ids[b],bends=['h',round(X(d,x)-mid[a])]))
        txt(X(1,x)+8 if d>0 else X(-1,x)-8-w,y0+ly,l)
    return x0+fw,round(y0+H)
DATA={'z-shell':'終端機清單','z-session':'打到一半的字、按著的鍵\n這次的命令、工作編號\n輸出排隊的字','z-gfx':'文字頁（唯讀）、上次畫的字\n畫面位址、現在畫到哪裡','z-screen':'文字頁、畫面位址\nz-gfx 上次畫到第幾版'}
DONE={'z-debugd':1,'z-gdb':1,'z-target':1,'z-mailbox':1}
SV=[('z-devd',['z-devd'],'P5','找裝置，回報給 z-init'),('z-blkd',['z-blkd'],'P5','磁碟驅動'),('z-fsd',['z-fsd','z-disk','z-volume'],'P5、P12','檔案系統、掛載、卸載'),('z-inputd',['z-inputd'],'P6','鍵盤驅動'),('z-gfx',['z-gfx','z-screen'],'P3、P6','畫面'),('z-shell',['z-shell','z-session'],'P4','命令列'),('z-nicd',['z-nicd'],'P7','網路卡驅動，一張卡一份'),('z-netd',['z-netd','z-link'],'P7','網路協定，每張卡一份 z-link'),('z-tlsd',['z-tlsd'],'P11','TLS 加密連線'),('z-tensor-pool',['z-tensor-pool'],'P8','共用大塊記憶體'),('z-usbd',['z-usbd'],'P13','USB 控制器'),('z-usbblkd',['z-usbblkd'],'P13','隨身碟'),('z-debugd',['z-debugd','z-gdb'],'P2','序列埠給誰用、GDB 連線'),
('z-target',['z-target'],'P2','被除錯的一支服務（z-debugd 的圖）'),('z-mailbox',['z-mailbox'],'P2','面板的命令（z-debugd 的圖）'),
('AI 診斷',['z-taiji','z-watcher','z-fix'],'P3','太極、陽、陰，和 z-init 的提案檢查')]
def steps(page,x0,y0,title,L,loop=False):
    # 不是狀態圖，只是一步接一步：一樣直列
    W=300;y=64;ids=[]; lx=100 if loop else 40
    f=dict(page=page,type='container',x=x0,y=y0,w=W+lx+40,h=0,text=title); add(f)
    for t in L:
        h=(t.count('\n')+1)*20+26
        ids.append(add(dict(page=page,type='shape',kind='rounded',x=x0+lx,y=y0+y,w=W,h=h,color='green',size='small',text=t))); y+=h+44
    for a,b in zip(ids,ids[1:]): add(dict(page=page,type='arrow',**{'from':a},to=b,fromSide='bottom',toSide='top'))
    if loop: add(dict(page=page,type='arrow',**{'from':ids[-1]},to=ids[0],bends=['h',-(W//2+50)]))
    f['h']=y; return x0+f['w']
if __name__=='__main__':
    pages={'p12':dict(at=12,name='基本服務（流程骨架）',parent=None)}
    T=lambda pg,y,t,**k: add(dict(page=pg,type='text',x=-24,y=y,text=t,**k))
    T('p12',-166,'基本服務：先畫流程，再寫程式',size='title')
    T('p12',-88,'14 組、24 張圖，每組一個子頁，一支一支補。圖從 .scxml 自動產生，畫法照 UML 狀態圖。都用直譯器放在一起跑過，隨機當機、裝置出錯後能回到正常；驗的是流程，不是程式。z-debugd 做完了；P3 要用的 z-gfx 和 AI 診斷補完了，可以開始寫；P4 的 z-shell 也補完了。下一批補 P5 的 z-devd、z-blkd、z-fsd。',wrap=1000)
    rows={'r0':dict(at=0,a='服務',b='做什麼',c='圖（一張圖一個 class）',d='哪一步做',e='進度')}
    ds=[x for x in SV if x[0] not in('z-target','z-mailbox')]
    for k,(s,cs,p,t) in enumerate(ds,1): rows[f'r{k}']=dict(at=k,a=s,b='序列埠、日誌、GDB、停點' if s=='z-debugd' else t,c='z-debugd、z-gdb、z-target、z-mailbox' if s=='z-debugd' else '、'.join(cs),d=p,e={'z-debugd':'做完了（P2）','z-gfx':'流程補完了','z-shell':'流程補完了','AI 診斷':'流程補完了'}.get(s,'骨架'))
    add(dict(page='p12',type='table',x=-24,y=20,cols={'a':dict(at=1,w=150),'b':dict(at=2,w=280),'c':dict(at=3,w=330),'d':dict(at=4,w=110),'e':dict(at=5,w=240)},rows=rows))
    add(dict(page='p12',type='text',x=1130,y=20,wrap=400,text='**怎麼看圖**\n- 黑點：從這裡開始\n- 圓角方塊：state，第二行是中文說明\n- entry / 進來時執行；exit / 離開時執行\n- 事件 / 動作：不換 state，只做這件事\n- 箭頭：收到這個 event 就走過去，括號是說明\n- 大框裡面還有 state：在裡面任何一格都適用\n- 灰色：終點，不再自己動作\n- 灰色方框：這張圖的 class'))
    add(dict(page='p12',type='text',x=1130,y=330,wrap=400,text='**畫圖時就抓到的錯**\n- z-usbd 正在認裝置時，z-usbblkd 重啟後來問會被漏掉，永遠等不到隨身碟\n- 兩顆磁碟共用一張圖：拔隨身碟會連累硬碟。改成每顆磁碟一份 z-disk\n- 兩張網路卡一樣，改成每張一份 z-link\n- z-inputd 送了沒有人收的 event，拿掉\n- 太極互換時不看對方在不在，會沒有人值班\n- 服務重啟時通道還留著舊的 event，兩邊會同時畫。改成先清通道'))
    for k,(s,cs,p,t) in enumerate(SV):
        pg=f'p{13+k}'; pages[pg]=dict(at=13+k,name=s,parent='p25' if s in('z-target','z-mailbox') else 'p12')
        T(pg,-150,s+'：'+t,size='title'); T(pg,-76,({'z-debugd':'P2 已經做完，綠色已經在跑。term.ready、term.gone、term.none、term.query 是 P4 要加的：告訴 z-shell 序列埠能不能打字。','z-target':'P2 已經做完。綠色已經在跑。','z-mailbox':'P2 已經做完。','z-shell':'流程補完了，P4 做。每個終端機一份 z-session：序列埠一份、鍵盤一份，互相不等。走網路時，配對碼由 z-dbgnet 管。','z-gfx':'流程補完了，P3 做。z-screen 由 z-init 跑，決定畫面歸誰，任何時候只有一邊在畫。','AI 診斷':'流程補完了，P3 做。重啟由 z-init 立刻做；AI 只找原因、提案，換不換由 z-init 決定。z-yang、z-yin 都跑 z-watcher。'}.get(s) or f'骨架，{p} 做。藍色是還沒做的，灰色是終點。之後補完整流程時先改 .scxml，再更新這一頁。'),wrap=1100)
        x=-24
        for c in cs: x,_=chart(c,pg,x,28,DONE.get(c,())); x+=60
    # 核心和 z-init 的四頁
    def P(pg,title,t,y=-76):
        T(pg,-150,title,size='title'); T(pg,y,t,wrap=1100)
    P('p4','z-init 流程','z-init 有兩隻：一隻當主的，一隻待命。待命的發現主的當掉、卡住或交棒就接手，其他服務不用重啟。綠色已經在跑；藍色和 reboot.due 是 P3 要加的。')
    chart('z-init','p4',-24,28,1,todo=('rebooting',))
    P('p5','每支服務的一生','每支服務各一份，由 z-init 跑。當掉先自動重啟，30 秒內超過 3 次才放棄。已經在跑；P3 再加通知 z-taiji、z-fix，P5 補「回收前先停裝置」。')
    chart('z-service','p5',-24,28,1)
    P('p6','kernel.scxml 流程圖','左邊是狀態圖載入前的流程，寫在程式裡；中間是 kernel.scxml；右邊是開機完一直重複的 bdm。P3 以後 bdm 只留在開發版，z-init 準備好就停用。')
    x=steps('p6',-24,28,'狀態圖載入前：箭頭是執行順序',['**韌體** UEFI\n從 USB 找到 loader\n（韌體自己的程式）','**loader** 跑 loader.scxml\n讀核心、服務、硬體資訊\nefi_main → act_*','**進入核心** entry.S\n暫時頁表，跳到高位址\n_start → zeton_early_map','**設好 CPU**\n檢查 loader 交來的資料\nkmain → arch::cpu_init','**正式頁表**\n拿掉低位址的對映\nmm::init','**畫面、state 對照表**\n之後停機看得到原因\nfb::init、statemap::init','**讀狀態圖**\n核心模組的 .scxml\nmodule::load_all','**開始跑圖**\n沒有圖就照內建順序\nChart::start'])
    x,_=chart('kernel','p6',x+60,28,1,title='kernel.scxml：由 bdm 這條執行緒執行')
    steps('p6',x+60,28,'bdm：開機完一直重複，箭頭是執行順序',['**收主機命令**\n送事件、熱重載模組\nbdm::host_command()','**看 z-init 還在不在**\n都死了就送 root.lost\nbdm::check_init()','**看有沒有按鍵**\n印出每個模組的 state\nbdm::check_keys()','**收日誌的開機**\n滿 20 秒就重開機\nbdm::finish_log()','**沒事就睡**\n有中斷醒來，從頭再做\nbdm::sleep()'],True)
    P('p7','kernel 平常在做什麼','開機完成後 kernel.scxml 停在 idle，每次進核心都走一趟 trap.scxml。這張圖是規格，用來對答案，不由直譯器跑：一次 IPC 整趟約 221 條指令，光是走圖就要約 2,700 條。')
    x,_=chart('trap','p7',-24,28,1,title='trap.scxml：kernel.scxml 停在 idle 時，每次進核心都走一趟')
    T('p7',28,'**另外三件事**\n- 進核心時先關中斷，把暫存器存進這條執行緒（entry.S），才看是哪一種 event\n- bdm 現在還跑核心裡的模組；P3 以後只在開發版管開機\n- 多核還沒做（P9），現在只用一顆 CPU',wrap=380); list(els.values())[-1]['x']=x+50
    json.dump(dict(pages=pages,els=els),open('board.json','w'),ensure_ascii=False)
    print(len(els),'元件'); 
    for pg in ['p4','p5','p6','p7']+list(pages):
        e=[x for x in els.values() if x['page']==pg and x['type'] in('shape','container')]
        if e: print(pg,'寬',max(x['x']+x['w'] for x in e),'高',max(x['y']+x['h'] for x in e))
