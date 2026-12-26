# 從 docs/charts/*.scxml 產生白板的 UML 狀態圖（元件存成 board.json）。在 docs/charts 底下執行
import json,re,sys,glob,os,random
import xml.etree.ElementTree as ET
D='./'; N='{http://www.w3.org/2005/07/scxml}'
els={}; cnt=[0]
def add(e): cnt[0]+=1; i=f'u{cnt[0]}'; els[i]=e; return i
width=lambda s,f=16: sum(f if ord(c)>0x2000 else f*.56 for c in s)
class P(ET.TreeBuilder): pass
CUR=['']; PG=['']
def path(n):
    if (n,PG[0]) in (('z-fsd','p15'),): return D+n+'.scxml'
    if n in('z-shell','z-taiji'): return D+n+'.scxml'   # p18、p28 畫正在跑的；新版只多兩行，寫在 p68 的說明
    if n=='z-inputd' and PG[0]!='p59': return D+n+'.scxml'   # p16 畫正在跑的，新版畫在 z-win 那頁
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
                        if not tg: s['internal'].append(f"{ev[0]} / "+('、'.join(snd) if snd else cs[0]))
                        elif tg in s['kids']: s['internal'].append('、'.join(ev)+(f'（{cm}）' if cm else '')+' → '+tg)
                        elif tg==s['id']: s['internal'].append('、'.join(ev)+' / 重新進來')
                        else: T.append((s['id'],tg,lab))
                walk(c,s['id'])
    walk(root,None)
    if n in FN:
        for s in S: s['act']=s['id'] in FN[n].split()
    return root,S,C,T
def who(t): return {'#_window':'說話的那一邊','#_prompt':'z-prompt','#_owner':'交代的那支'}[t] if t in('#_window','#_prompt','#_owner') else '要停的那幾支服務' if t=='#_services' else {'#_client':'那支程式','#_requester':'要問的那支','#_terminal':'z-login'}[t] if CUR[0] in('z-win','z-window','z-ask','z-desk','z-app') and t in('#_client','#_requester','#_terminal') else 'z-webd' if t=='#_peer' and CUR[0]=='z-gate' else 'z-logind' if t=='#_terminal' and CUR[0] in('z-visit','z-webd') else 'z-wire' if t=='#_parent' and CUR[0]=='z-dbgnet' else {'#_courier':'z-courier','#_update':'z-update','#_drain':'z-drain','#_splash':'z-splash','#_old':'舊版','#_new':'新版','#_handover':'z-handover'}[t] if t in('#_courier','#_update','#_drain','#_splash','#_old','#_new','#_handover') else '叫它的 z-session' if t=='#_parent' and CUR[0]=='z-chart' else 'z-chart' if t=='#_chart' else '送字的那支' if t=='#_peer' and CUR[0] in('z-session','z-login') else {'#_peer':'它的驅動','#_parent':'主圖','#_target':'z-target','#_watchers':'看的人','#_init':'z-init','#_service':'z-service','#_asker':'提案的 AI','#_waiters':'停著等的','#_users':'用記憶體的程式','#_fix':'z-fix','#_terminal':'接終端機的那支','#_session':'他的 z-shell'}.get(t,t[1:])
# 有函式的 state：沒列的圖用猜的（會自己送 done、error.* 的才有）
FN={'z-pland':'loading serving unsaved saving','z-plan':'adopt aiming unsure waiting paused firing ringing starting ended','z-work':'adopt queued stepping doing judging checking asking stopping parking paused reporting ended','z-assistd':'loading serving closing off','z-talk':'loading idle busy thinking doing stopping writing answered failed sorting saving end','z-errand':'checking reviewing asking verifying running stopping answered end','z-review':'weighing passed refused end','z-prompt':'looking idle asking falling showing','z-report':'here looking quiet timing holding writing showing away','chat':'connecting ready asking confirming offline closing end','z-imed':'loading serving saving','z-compose':'looking away direct waiting active empty composing picking committing settling failed','z-engine':'off on starting ready failed','z-ime':'loading ready saving broken','z-import-table':'reading trying previewing saving adding refused end','z-power':'adopt idle checking asking stopping unmounting parking powering halted','z-win':'connecting restoring running adopt locked using secure locking blind headless','z-window':'opening shown front back hidden closing saving stuck closed','z-ask':'idle held showing listening checking accepted refused','z-desk':'waiting loading active desktop finding leaving end','z-appd':'loading serving closing','z-app':'checking asking starting running busy quitting saving unresponsive failed ending ended','z-fontd':'loading serving waiting broken','z-noticed':'loading serving unsaved saving','z-notice':'adopt judging quiet waiting checking acting watching filed','z-courier':'off on idle sending retrying resting broken','z-webd':'off on opening serving waiting failed closing','z-visit':'reading answering linked guest member closing closed','z-gate':'shut certifying listening open waiting failed retired','z-drain':'adopt preparing switching trial draining removing returning leaving discarding restarting end','z-memd':'restoring serving measuring plenty evicting tight critical asking collecting rebuilding broken','z-mapping':'ready loading starved reopening retrying complete lost checking answering releasing released','z-memcheck':'resting auditing reporting testing yielding marking','z-paging':'asking resuming failing end','loader':'banner graphics acpi save_log bad_list check_memory save_bad load_kernel load_modules exit_boot_services handoff failed',
 'z-logind':'waiting serving','z-login':'offline online asking checking denied creating starting using resuming absent','z-userd':'loading waiting empty ready saving broken','bdm':'serving',
 'z-devd':'tables pci reporting idle',
 'z-blkd':'probing queueing ready resetting broken absent',
 'z-fsd':'empty serving closing closed',
 'z-disk':'waiting scanning attached serving paused verifying unusable absent',
 'z-volume':'absent checking repairing mounted unmounting unmounted rejected',
 'z-dbgnet':'checking offline opening waiting pairing paired locked','z-wire':'off open waiting ready gdb failed',
 'z-turn':'deciding checking standby restoring working settling frozen unfit','z-handover':'adopt preparing freezing switching starting trial keeping returning undoing restarting end',
 'z-splash':'choosing playing holding fading finished messages',
 'z-chart':'asking loading showing blank refused',
 'z-inputd':'waiting ready typing desktop absent',
 'z-keys':'probing ready resetting broken absent',
 'z-nicd':'taking probing queueing unplugged linked resetting broken absent',
 'z-netd':'offline online',
 'z-link':'waiting address choosing discover request probing conflicted up leased renewing absent',
 'z-tcp':'choosing offered resolving connecting open receiving_done closing lingering closed',
 'z-tlsd':'preparing offline serving draining refusing',
 'z-tls':'choosing accepting dialing shaking open closing closed',
 'z-tensor-pool':'restoring serving reclaiming rebuilding broken',
 'z-usbd':'taking setup ready resetting broken absent',
 'z-usbdev':'settling addressing retrying choosing storage keyboard hub ignored gone',
 'z-usbblkd':'waiting serving',
 'z-stick':'identifying ready rejected gone',
 'z-shell':'waiting serving','z-session':'offline online prompt parsing confirming running working cancelling charting printing absent','kernel':'console memory traps framebuffer ipc statemap root degraded panic','z-gfx':'claiming showing framebuffer probing native headless','z-screen':'adopt own lent recalling none','z-taiji':'choosing yang_monitors yin_monitors','z-agent':'monitoring diagnosing proposing','z-fix':'adopt idle checking applying trial reverting','z-update':'adopt idle check swap trial keep rollback handing sharing','z-add':'adopt idle checking installing trial keeping detaching erasing','trap':'syscall timer irq fault leaving','z-init':'suspend check reclaim backup services alone rebooting','z-service':'adopt waiting starting running inspecting held stopping retiring quarantined gave_up',
 'z-debugd':'attach gdb flushing','z-gdb':'halted session_on_target_gone','z-target':'noting skipping joining holding halted resuming releasing watched_on_watch_off','z-mailbox':'sending arming clearing continuing reloading answering'}
def msgs():                                # zeton/msg/*.proto：(分組, event, 說明, [(欄位, 型別, 說明, key)])
    sys.path.insert(0,os.path.abspath(D+'check')); import messages
    return [(m['group'],m['event'],m['desc'],[(f['name'],f['type'],f['desc'],f['key']) for f in m['fields']]) for m in messages.load(D)[0]]
MSG={e:F for _,e,_,F in msgs()}
cls=lambda n:(n[2:] if n.startswith('z-') else n).replace('-','_')
def chart(n,page,x0,y0,done=(),title=None,todo=()):
    # 直列：state 由上往下排。往下走的線在右邊，往回走的在左邊；文字擺在線旁邊、一個 event 一行
    CUR[0]=n; PG[0]=page; root,S,C,T=parse(n); leaf=[s for s in S if not s['kids']]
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
    use=[]                                 # 這張圖收的、送的 event 帶什麼
    for x in root.iter():
        if x.tag in(N+'send',N+'transition'):
            for e in (x.get('event') or '').split():
                if MSG.get(e) and e not in use: use.append(e)
    if use: cb+=['────────','**event 帶的資料**']+[y for e in sorted(use) for y in(e,'　'+'、'.join(f[0] for f in MSG[e]))]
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
        elif k in done: col='green'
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
DATA={'z-pland':'有哪些提醒、排程、工作\n存好了沒','z-plan':'下一次、多久一次\n處理到哪一次\n提醒還是工作','z-work':'每一步做了沒\n現在哪一步、什麼號碼\n同意過的是哪一份','z-assistd':'AI 開還是關\n有哪些對話','z-talk':'以前說過的\n第幾題、做到第幾步\n交出去的是哪一件','chat':'哪一個對話、第幾題\n打到一半的字','z-prompt':'桌面的對話、第幾題\n卡片的內容','z-report':'正在報告哪一則\n報告過的','z-errand':'哪一件、真正的命令\n太極看的是哪一份\n你同意的是哪一份\n做到第幾步','z-review':'誰、要做什麼、為什麼\n哪一條不行','z-imed':'裝了哪些、順序、切換鍵\n按鍵的佇列（z-win 寫）\n送出字的佇列（z-win 讀）','z-compose':'哪一格、用哪一種\n組到一半的、已成字的\n送出第幾次','z-engine':'哪一支服務\n多久沒人用','z-ime':'詞庫或字碼表（唯讀）\n學到的詞\n跳過幾行、第一個在哪','z-import-table':'檔案、開頭的說明\n幾筆、跳過幾行\n同名的舊表','z-power':'要關機還是重開、第幾次、誰說的\n做到哪一步（服務表）\n還沒停的有哪幾支','z-win':'視窗清單、誰在最前面（服務外面）\n整張畫面那一頁\n鍵盤排列、登入頁（唯讀）','z-window':'哪一支、第幾個、名稱\n位置、大小\n它的畫面（共用記憶體）','z-ask':'排隊的那幾件\n畫面上寫的內容、檢查碼\n上次的答案','z-desk':'設定、固定在 Dock 的\n桌面資料夾\n第幾次登出（round）','z-appd':'程式清單\n同意過的權限\n開著哪幾支','z-app':'哪一支、第幾次開\n要的權限、那件要問的編號\n它的記憶體、視窗','z-fontd':'字型檔、正在開哪一個\n畫過的字（共用記憶體）','z-noticed':'每件事的紀錄\n每支服務的出事頁（唯讀）\n案例，最多 1 萬筆','z-notice':'哪一種事、哪一支、幾次\n能選什麼、選了什麼、誰選的\n工作編號','z-courier':'網址（存在設定）\n排著的、這一小時送了幾則','z-webd':'開不開、給誰用（存在設定）\n固定的那幾個網頁檔\n連線清單','z-visit':'這條加密連線\n第幾個終端機、字的佇列\n什麼時候連進來的','z-gate':'哪個埠、給誰用\n憑證和私鑰（只有 z-tlsd 有）\n上次說要開是什麼時候','z-drain':'哪一支、做到哪一步\n入口現在給哪一版\n兩版各剩幾條連線\n說到第幾句（round）','z-memd':'帳本：誰的第幾代拿哪些\n保證多少、最多多少\n每分鐘的用量，留 24 小時','z-mapping':'哪個檔案、多大\n哪幾塊載好了\n誰在用、誰停著等','z-memcheck':'測到哪裡、可疑的那幾段\n壞掉的清單\n上一次的帳','z-paging':'哪一支程式、哪一塊\n第幾次停住（ticket）','loader':'選到的畫面、記憶體地圖\n壞掉的清單\n核心和服務放在哪裡','z-splash':'動畫檔、播到第幾格\n開機選項、z-gfx 第幾次啟動','z-dbgnet':'配對碼、猜錯幾次（在服務外面）\n對方的位址\n兩個 UDP 埠','z-wire':'哪一種介面\n收、送兩條佇列','z-handover':'哪一支、做到哪一步\n第幾次交接\n兩版的權能','z-turn':'交接區\n每張圖現在的 state、計時','z-chart':'要看哪支、哪一份、第幾行\n排好的位置（唯讀）\n狀態頁（唯讀）、圖形頁','z-add':'哪一支、做到哪一步\n它的清單、給了哪些權限\n試用中當掉幾次','z-update':'換哪一支、做到哪一步\n舊檔、新檔各是哪一份\n試用中當掉幾次','z-logind':'終端機清單','z-login':'現在是誰（沒登入就沒有）\n打到一半的名稱、錯幾次\n字的佇列','z-userd':'帳號：編號、名稱、身分\n密碼的雜湊，不存密碼\n錯了幾次','bdm':'收到的命令','kernel':'開機資訊（loader 交來的）\\nz-init 用的東西','z-fix':'服務表：哪一支、做到哪一步\n誰提案的、什麼時候到期','z-taiji':'現在用哪一支','z-agent':'正在看哪一支\n忙的時候記下來的','z-devd':'表、設定空間的位址\n報到第幾個','z-blkd':'裝置、佇列記憶體\n等著的請求和時間\n第幾次準備好、重設次數','z-fsd':'掛載表\n誰開了哪個檔案','z-disk':'磁碟識別碼、分區表\n第幾次準備好\n等著的讀寫','z-volume':'格式、掛載點\n能不能寫\n開著的檔案','z-inputd':'有哪些鍵盤','z-keys':'哪一種、第幾次插上\n按著的鍵、重設次數','z-nicd':'裝置、收送佇列\n第幾次接上、重設次數','z-netd':'路由、優先的那張\n開著的連線','z-link':'位址、路由、DNS\n租期、固定或 DHCP\n第幾次接上','z-tcp':'兩邊的位址和號碼\n序號、收送緩衝\n結束的原因','z-tlsd':'亂數、時間、憑證清單\n開著的連線','z-tls':'金鑰、對方的名稱\n用哪條 TCP\n結束的原因','z-tensor-pool':'帳本：誰的第幾代拿哪塊\n還沒收的、世代','z-usbd':'控制器、命令佇列\n每個孔的狀態、重設次數','z-usbdev':'位置、第幾次插上\n說明、試了幾次\n集線器：它的孔','z-usbblkd':'有哪幾支','z-stick':'大小、第幾次插上\n這個裝置的佇列\n等著的請求','z-shell':'終端機清單','z-session':'打到一半的字、按著的鍵\n這次的命令、工作編號\n輸出排隊的字','z-gfx':'文字頁（唯讀）、上次畫的字\n畫面位址、現在畫到哪裡','z-screen':'文字頁、畫面位址\nz-gfx 上次畫到第幾版'}
NOTE={'z-pland':'流程畫好了，不需要 AI（要靠判斷的那一步才問助手）。每個提醒或排程一份 z-plan，每件背景工作一份 z-work；一步一步交給 z-shell 的 z-errand 做，超出你同意的範圍它會擋。','z-assistd':'流程畫好了，要等 AI 模型才寫程式。z-assistd 一份；每個對話一份 z-talk。chat 是一般的視窗程式，一個視窗一個對話。助手只會想和說，要做事都交給 z-errand。','z-prompt':'流程畫好了，兩張都由 z-desk 跑。助手關著、卡住、當掉，桌面照樣有結果；緊急的通知最多等 5 秒，寫不好就顯示原文。','z-errand':'流程畫好了，要等 AI 模型才寫程式。z-errand 由 z-shell 跑，z-review 由 z-taiji 跑，兩個主圖各多「開一份、收掉一份」那一行。會改東西的：太極看過，而且你同意，才做；任何一個不在就不做。','z-imed':'流程畫好了，不需要 AI。z-imed 一份；正在打字的那一格 z-compose；裝了的每種輸入法一份 z-engine，用到才載入。密碼、登入、要你同意不會到這裡。','z-ime':'流程畫好了，不需要 AI。注音、大易共用 z-ime 這張，不一樣的是裡面怎麼查。匯入 Linux 的 .cin 由 z-imed 跑 z-import-table：先在沒有權限的地方試讀、試打，按「加入」才算。','z-power':'流程畫好了。先請桌面登出，還沒存的程式會自己問；存完才開始停服務，之後就不能反悔。磁碟卸載乾淨才關電源；關不了電源就停住，畫面寫「可以關掉電源了」。右邊是 z-fsd 的新版，多了關機前卸載。','z-win':'流程畫好了，不需要 AI。登入用現有的 z-login。最右邊是 z-inputd 的新版：有視窗時鍵盤和滑鼠給 z-win，它當掉就還給文字的終端機。','z-desk':'流程畫好了，不需要 AI。登入成功才開，登出就收掉。它當掉，視窗都還在，幾秒內 Dock 回來；它看不到視窗裡的內容。','z-appd':'流程畫好了，不需要 AI。每支程式一份 z-app。沒同意過的不會開；還沒存的不會自動殺掉；沒有回應時由人決定要不要強制結束。','z-fontd':'流程畫好了，不需要 AI。只讀得到字型檔。字型壞了或它當掉，z-win 先用點陣字，登入和同意照樣看得懂。','z-noticed':'流程畫好了。每件事一份 z-notice；往外送的 z-courier 預設關著。它自己沒有權限動任何服務，決定由登入的管理者做，執行的是 z-init。','z-webd':'流程畫好了，預設關著。z-webd 一份；每條瀏覽器連線一份 z-visit；z-gate 由 z-tlsd 跑，管那扇門：憑證、聽哪個埠、給誰用。登入照舊由 z-logind 管，這裡碰不到帳號和檔案。','z-drain':'流程畫好了，換 z-tlsd 時用。新的連線給新版，舊版做完手上的才移除，進行中的下載不會斷。試用 30 秒就有結果，之後它自己等，不擋別的服務換版。','z-memd':'流程畫好了。z-memd 一份；每個用到才載入的檔案一份 z-mapping；z-memcheck 管對帳和測記憶體；z-paging 由 z-init 跑，一支程式停住時才開。要記憶體、還記憶體不經過圖，答不答應只看帳本。','loader':'綠色已經在跑。藍色三格是開機時檢查記憶體：之前測到壞的先占住；開機時按住 M 才完整測一次。','z-splash':'流程畫好了。中途出錯就切到訊息模式。別的地方出錯也會切：loader 走到 failed、核心走到 degraded 或 panic，自己印訊息；z-gfx 當掉時由 z-init 畫看板。','z-dbgnet':'流程畫好了，只有開發版。平常關著，打 netdebug on 才開。配對碼只顯示在本機螢幕上，猜錯 5 次就鎖住。','z-handover':'流程畫好了。舊版停、新版接手，連線不斷。z-turn 由共用的框架跑，所以各服務自己的圖都不用改。接不起來就還給舊版；狀態不能信時才從頭啟動。','z-chart':'P6 已經做完，綠色已經在跑。下 chart 命令時由 z-session 叫起，不看就收掉。它只看得到各服務的狀態頁，不能動別的服務；畫的時候 z-gfx 照舊跑，看完看板自己回來。','z-add':'已經做完，綠色已經在跑。z-init 跑一份，一次處理一支。先看它要哪些權限，同意才裝；試用 30 秒，不行就整支移除，別的服務不受影響。裝到一半 z-init 換人，接手的也整支移除。','z-update':'已經做完，綠色已經在跑。z-init 跑一份，一次換一支。新版先試用 30 秒，不行就退回舊檔，別的服務不受影響；換到一半 z-init 換人，接手的用舊檔；試用中換人就重新試 30 秒。','z-logind':'流程畫好了。每個終端機一份 z-login：序列埠、鍵盤、網路。登入後把終端機交給那個人自己的 z-shell；斷線、鎖定、換人都要重新登入。',
'z-userd':'流程畫好了。只有它碰得到帳號檔，密碼只存雜湊。帳號檔壞了誰都不能登入，不會當成「還沒有帳號」。',
'z-devd':'P5 已經做完，綠色已經在跑。一個一個回報給 z-init，每個都說清楚怎麼讓它停下來；找完就睡著。',
'z-blkd':'P5 已經做完，綠色已經在跑。讀寫不經過圖。重設以前的請求不會在重設以後才寫進去。',
'z-fsd':'P5 已經做完，綠色已經在跑。寫入、卸載等 P12。每顆磁碟一份 z-disk，每個分區一份 z-volume，壞一個不影響別的。磁碟重設時開著的檔案不斷；換了一顆就當成拔掉。',
'z-inputd':'virtio 和 PS/2 做完了，綠色已經在跑；USB 鍵盤等 P13。每個鍵盤各一份 z-keys，可以同時用，一個壞了別的照常。',
'z-nicd':'流程補完了。每張網路卡一份。z-netd 來問線接上了沒，一定回答。',
'z-netd':'流程補完了。每張網路卡一份 z-link，每條連線一份 z-tcp。可以用固定位址；位址重複時不搶，看板說出是誰。',
'z-tlsd':'流程補完了。每條加密連線一份 z-tls。對方沒說再見就斷線，標成「資料可能不完整」。',
'z-tensor-pool':'流程補完了。使用者當掉時只收那一代拿著的，它重啟後新拿的不動。',
'z-usbd':'流程補完了。每個插著的裝置一份 z-usbdev，集線器也是，最多 5 層。認不出來的關掉那個孔，不影響別的。',
'z-usbblkd':'流程補完了。每支隨身碟一份 z-stick，可以同時插好幾支。對 z-fsd 來說和 z-blkd 一樣。'}
TODO={'z-gfx':('probing','native')}
DONE={'loader':'banner graphics acpi save_log load_kernel load_modules exit_boot_services handoff failed'.split(),'z-inputd':1,'z-keys':1,'z-taiji':1,'z-agent':1,'z-fix':1,'z-gfx':1,'z-screen':1,'z-debugd':1,'z-gdb':1,'z-target':1,'z-mailbox':1,'z-update':'adopt idle check swap trial keep rollback'.split(),'z-add':1,'z-devd':1,'z-blkd':1,'z-fsd':1,'z-disk':1,'z-volume':'absent checking repairing mounted rejected'.split(),'z-shell':1,'z-chart':1,'z-session':'offline online prompt parsing confirming running working cancelling charting printing absent'.split()}
SV=[('z-devd',['z-devd'],'P5','找裝置，回報給 z-init'),('z-blkd',['z-blkd'],'P5','磁碟驅動'),('z-fsd',['z-fsd','z-disk','z-volume'],'P5、P12','檔案系統、掛載、卸載'),('z-inputd',['z-inputd','z-keys'],'P6','鍵盤驅動'),('z-gfx',['z-gfx','z-screen'],'P3、P6','畫面'),('z-shell',['z-shell','z-session'],'P4','命令列'),('z-nicd',['z-nicd'],'P7','網路卡驅動，一張卡一份'),('z-netd',['z-netd','z-link','z-tcp'],'P7、P11、P16','網路協定、TCP'),('z-tlsd',['z-tlsd','z-tls'],'P11、P16','TLS 加密連線'),('z-tensor-pool',['z-tensor-pool'],'P8','共用大塊記憶體'),('z-usbd',['z-usbd','z-usbdev'],'P13','USB 控制器'),('z-usbblkd',['z-usbblkd','z-stick'],'P13','隨身碟'),('z-debugd',['z-debugd','z-gdb'],'P2','序列埠給誰用、GDB 連線'),
('z-target',['z-target'],'P2','被除錯的一支服務（z-debugd 的圖）'),('z-mailbox',['z-mailbox'],'P2','面板的命令（z-debugd 的圖）'),
('AI 診斷',['z-taiji','z-agent','z-fix'],'P3','太極、陽、陰，和 z-init 的提案檢查'),
('z-logind',['z-logind','z-login'],'P15','登入'),('z-userd',['z-userd'],'P15','帳號和密碼'),('z-update',['z-update'],'P5','服務換版（z-init 的圖）'),('z-add',['z-add'],'P5b','執行中加入、移除服務（z-init 的圖）'),('z-chart',['z-chart'],'P6','在螢幕上看流程圖'),('z-dbgnet',['z-dbgnet','z-wire'],'P7','用網路除錯'),('z-handover',['z-handover','z-turn'],'P7b','新舊交接，換版不中斷'),('z-splash',['z-splash'],'之後','正常開機畫面'),('z-memd',['z-memd','z-mapping','z-memcheck','z-paging'],'P8b','記憶體：要、還、用到才載入、檢查'),('loader',['loader'],'P8b','開機時檢查記憶體'),('z-drain',['z-drain'],'P11','新舊並存，換版不斷線'),('z-webd',['z-webd','z-visit','z-gate'],'P16','用瀏覽器從手機、別台電腦連回來'),('z-noticed',['z-noticed','z-notice','z-courier'],'P16b','出問題時通知管理者'),('z-win',['z-win','z-window','z-ask','z-inputd'],'A11a','視窗、登入畫面、要你同意'),('z-desk',['z-desk'],'A11a','桌面、Dock、選單'),('z-appd',['z-appd','z-app'],'A11a','開程式、收程式'),('z-fontd',['z-fontd'],'A11a','畫字'),('z-power',['z-power','z-fsd'],'P12b','關機、重開機（z-init 的圖）'),('z-imed',['z-imed','z-compose','z-engine'],'A5b','輸入法'),('z-ime',['z-ime','z-import-table'],'A5b、A5g','注音、大易，和匯入字碼表'),('z-assistd',['z-assistd','z-talk','chat'],'A5、A11b','助手、對話和 chat'),('z-prompt',['z-prompt','z-report'],'A11b','桌面上問助手、報告通知（z-desk 的圖）'),('z-errand',['z-errand','z-review'],'A4b、A5','替助手做事：太極看過，你同意才做'),('z-pland',['z-pland','z-plan','z-work'],'A12a、A13','提醒、排程、背景工作')]
def steps(page,x0,y0,title,L,loop=False,color='green'):
    # 不是狀態圖，只是一步接一步：一樣直列
    W=300;y=64;ids=[]; lx=100 if loop else 40
    f=dict(page=page,type='container',x=x0,y=y0,w=W+lx+40,h=0,text=title); add(f)
    for t in L:
        h=(t.count('\n')+1)*20+26
        ids.append(add(dict(page=page,type='shape',kind='rounded',x=x0+lx,y=y0+y,w=W,h=h,color=color,size='small',text=t))); y+=h+44
    for a,b in zip(ids,ids[1:]): add(dict(page=page,type='arrow',**{'from':a},to=b,fromSide='bottom',toSide='top'))
    if loop: add(dict(page=page,type='arrow',**{'from':ids[-1]},to=ids[0],bends=['h',-(W//2+50)]))
    f['h']=y; return x0+f['w']
if __name__=='__main__':
    pages={'p12':dict(at=12,name='基本服務',parent=None)}
    T=lambda pg,y,t,**k: add(dict(page=pg,type='text',x=-24,y=y,text=t,**k))
    T('p12',-166,'基本服務：先畫流程，再寫程式',size='title')
    T('p12',-88,'38 組、75 張圖，每組一個子頁。階段二的流程都補完了，階段三的桌面（A11a）、輸入法（A5b）、問助手（A11b）、提醒和背景工作（A12a、A13）也先畫好了：「做完了」的已經在跑，其他照步驟寫程式。圖從 .scxml 自動產生，畫法照 UML 狀態圖。都用直譯器放在一起跑過，隨機當掉、裝置出錯、拔插、漏掉 event 之後都能回到正常；驗的是流程，不是程式。',wrap=1000)
    rows={'r0':dict(at=0,a='服務',b='做什麼',c='圖（一張圖一個 class）',d='哪一步做',e='進度')}
    ds=[x for x in SV if x[0] not in('z-target','z-mailbox')]
    for k,(s,cs,p,t) in enumerate(ds,1): rows[f'r{k}']=dict(at=k,a=s,b='序列埠、日誌、GDB、停點' if s=='z-debugd' else t,c='z-debugd、z-gdb、z-target、z-mailbox' if s=='z-debugd' else '、'.join(cs),d=p,e={'z-debugd':'做完了（P2）','z-gfx':'做完了（P3）','AI 診斷':'做完了（P3）','z-shell':'做完了（P4、P6）','z-devd':'做完了（P5）','z-blkd':'做完了（P5）','z-fsd':'能讀了（P5）；卸載等 P12','z-update':'做完了（P5）','z-add':'做完了（P5b）','z-inputd':'做完了（P6-1）；USB 等 P13','z-chart':'做完了（P6-2）'}.get(s,'流程補完了'))
    add(dict(page='p12',type='table',x=-24,y=20,cols={'a':dict(at=1,w=150),'b':dict(at=2,w=280),'c':dict(at=3,w=330),'d':dict(at=4,w=110),'e':dict(at=5,w=240)},rows=rows))
    add(dict(page='p12',type='text',x=1130,y=20,wrap=400,text='**怎麼看圖**\n- 黑點：從這裡開始\n- 圓角方塊：state，第二行是中文說明\n- entry / 進來時執行；exit / 離開時執行\n- 事件 / 動作：不換 state，只做這件事\n- 箭頭：收到這個 event 就走過去，括號是說明\n- 大框裡面還有 state：在裡面任何一格都適用\n- 灰色：終點，不再自己動作\n- 灰色方框：這張圖的 class'))
    add(dict(page='p12',type='text',x=1130,y=330,wrap=400,text='**畫圖時就抓到的錯**（最近的）\n- 反悔叫 drain.cancel，會被當成又一次收尾。改成 drain.start、drain.undo\n- 漏聽「網路線拔掉了」，會一直以為有網路。改成每 30 秒問一次\n- 驅動當掉前說的「沒有卡」留在通道裡，好了還以為沒有\n- 漏聽「拔掉了」又插上另一支，會寫錯隨身碟。改成先核對\n- 張量池收到一半又有一支當掉，緩衝收不回來。改成先記下來\n- 所有鍵盤、所有隨身碟各共用一張圖，一個壞了全部不能用。改成每個一份'))
    for k,(s,cs,p,t) in enumerate(SV):
        no={'z-update':43,'z-add':48,'z-chart':49,'z-dbgnet':50,'z-handover':51,'z-splash':52,'z-memd':53,'loader':54,'z-drain':55,'z-webd':56,'z-noticed':57,'z-win':59,'z-desk':60,'z-appd':61,'z-fontd':62,'z-power':63,'z-imed':64,'z-ime':65,'z-assistd':66,'z-prompt':67,'z-errand':68,'z-pland':70}[s] if s in('z-update','z-add','z-chart','z-dbgnet','z-handover','z-splash','z-memd','loader','z-drain','z-webd','z-noticed','z-win','z-desk','z-appd','z-fontd','z-power','z-imed','z-ime','z-assistd','z-prompt','z-errand','z-pland') else 13+k+(k>15); pg=f'p{no}'; pages[pg]=dict(at=no,name=s,parent='p25' if s in('z-target','z-mailbox') else 'p12')
        T(pg,-150,s+'：'+t,size='title'); T(pg,-76,({'z-debugd':'P2 已經做完，綠色已經在跑。term.ready、term.gone、term.none、term.query 是 P4 要加的：告訴 z-shell 序列埠能不能打字。','z-target':'P2 已經做完。綠色已經在跑。','z-mailbox':'P2 已經做完。','z-shell':'序列埠、鍵盤兩份都做完了，也能看流程圖（P6）。每個終端機一份 z-session：序列埠一份、鍵盤一份，互相不等。走網路時，配對碼由 z-dbgnet 管。','z-gfx':'P3 已經做完，綠色已經在跑；藍色是顯示卡驅動，之後做；splash、booted、trouble 那幾行是開機畫面，也還沒做。z-screen 由 z-init 跑，決定畫面歸誰，任何時候只有一邊在畫。','AI 診斷':'綠色已經在跑。z-init 在試用中換人，接手的會接著做完。重啟由 z-init 立刻做；AI 只找原因、提案，換不換由 z-init 決定。z-yang、z-yin 都跑 z-agent。'}.get(s) or NOTE[s]+('' if s in('z-chart','z-devd','z-blkd','z-fsd','z-update','z-add') else f'　{p} 做。')),wrap=1100)
        x=-24
        for c in cs: x,_=chart(c,pg,x,28,('waiting','absent') if (c,pg)==('z-inputd','p59') else ('empty','serving') if (c,pg)==('z-fsd','p63') else DONE.get(c,()),todo=TODO.get(c,())); x+=60
    # event 帶的資料：從 zeton/msg/*.proto 產生
    pages['p29']=dict(at=29,name='event 帶的資料',parent='p12')
    T('p29',-150,'event 帶的資料',size='title'); T('p29',-76,'正本是 zeton/msg/ 底下的 .proto（proto3），一組一個檔：package disk 裡的 message ready，就是 disk.ready。前綴是送出它的那張圖的 class，一看就知道從哪裡來；cmd、disk、term 好幾支都能送，是共同名稱。送的和收的都用它產生的程式。只能在最後面加新欄位，舊的不能改；0 是「沒說」，編號和次數都從 1 算起。一個 event 最多 40 bytes，大的資料放共用記憶體。',wrap=1100)
    L=msgs(); G=[]
    for g,*_ in L:
        if g not in G: G.append(g)
    y=[28,28]
    for g in G:
        q=[x for x in L if x[0]==g]; c=0 if y[0]<=y[1] else 1; x0=-24+c*900
        rs={'r0':dict(at=0,a='event',b='什麼時候',c='帶什麼')}
        for j,(_,e,d,F) in enumerate(q,1): rs[f'r{j}']=dict(at=j,a=e,b=d,c='\n'.join(f'{n}：{x}' for n,_,x,_ in F) or '—')
        add(dict(page='p29',type='text',x=x0,y=y[c],text='**'+g+'**')); add(dict(page='p29',type='table',x=x0,y=y[c]+34,cols={'a':dict(at=1,w=150),'b':dict(at=2,w=250),'c':dict(at=3,w=440)},rows=rs))
        y[c]+=34+40+sum(max(1,len(F))*24+16 for *_,F in q)+56
    # 每支服務用到哪些圖：直接讀流程圖文件 §3.1 的表，只在那裡改
    pages['p58']=dict(at=58,name='每支服務的圖',parent='p12')
    doc=open(D+'../Zeton-階段二-服務流程圖.md').read(); doc=doc[doc.index('### 3.1'):doc.index('### 3.2')]
    tb=[[[c.strip().replace('`','') for c in l.strip('|').split('|')] for l in b.split('\n') if l and not l.startswith('|---')] for b in re.findall(r'(?:^\|.*\n)+',doc,re.M)]
    T('p58',-150,'每支服務用到哪些圖',size='title'); T('p58',-76,'階段二做完共 24 支服務、53 張圖，一張圖一個 class。括號裡是跑幾份或做什麼。z-init 管的最多，因為啟動、重啟、換版、加入服務、關機都是它的事。',wrap=1100)
    tab58=lambda y,w,R:add(dict(page='p58',type='table',x=-24,y=y,cols={k:dict(at=i+1,w=v) for i,(k,v) in enumerate(zip('abcde',w))},rows={f'r{i}':dict(at=i,**dict(zip('abcde',q))) for i,q in enumerate(R)}))
    tab58(20,(150,170,420,420,190),tb[0]); T('p58',1130,'**不屬於任何一支服務的**'); tab58(1170,(150,560,120),tb[1])
    # 多人使用
    pages['p32']=dict(at=32,name='多人使用',parent=None)
    T('p32',-150,'多人使用',size='title'); T('p32',-76,'**多人同時使用移到最後（階段五）**，在那以前都是一個人操作。三種都要：輪流用一台、同時從網路連進來、多人共用 AI。做法只有一套：先登入，再給每個人自己的一份程式，只拿得到他自己的東西。核心不用懂「使用者」。',wrap=1100)
    def tab(x,y,title,w,R):
        add(dict(page='p32',type='text',x=x,y=y,text='**'+title+'**'))
        add(dict(page='p32',type='table',x=x,y=y+34,cols={k:dict(at=i+1,w=v) for i,(k,v) in enumerate(zip('abcd',w))},rows={f'r{i}':dict(at=i,**dict(zip('abcd',q))) for i,q in enumerate(R)}))
    x1=steps('p32',-24,28,'登入到使用：箭頭是順序',['**終端機**\n鍵盤、序列埠、網頁','**z-logind**\n問名稱和密碼','**z-userd**\n核對；只有它碰得到帳號檔','**z-init**\n開他自己的 z-shell，只給他的權限','**他的 z-shell**\n看得到自己的檔案、自己的工作'],color='blue')+60
    tab(x1,28,'誰能做什麼',(330,150,150),[('','管理者','一般人'),('看服務狀態','可以','可以'),('自己的檔案、共用資料夾','可以','可以'),('用 AI','可以','可以'),('別人的檔案','不行，要取回才行，會留紀錄','不行'),('日誌、別人的工作','可以','不行'),('重啟、換版、掛載、加服務','可以','不行'),('加人、刪人','可以','不行；可以改自己的密碼')])
    tab(x1,520,'什麼時候做',(90,560,150),[('步驟','內容','要先完成'),('P4','先留位置：每個命令都帶著「是誰」，由 z-init 檢查。先只有一個管理者','P3c'),('P15','管理者登入，先只有一個帳號','P6、P12'),('P16','管理者從手機、別台電腦連回來，全程加密','P11、P15'),('M1–M3','**移到最後（階段五）**：第二個以上的帳號、多人同時使用、AI 協助管理多人','P16、A5')])
    add(dict(page='p32',type='text',x=x1+860,y=28,wrap=420,text='**規則**\n- 沒有預設密碼。第一次開機在本機建第一個帳號，它就是管理者\n- 斷線、鎖定、換人之後都要重新登入；原本的工作照做\n- 一個人的程式當掉、用滿記憶體，不影響別人\n- 預設只准本機用，網路要管理者打開，先只給區域網路\n- AI 只能做叫它的那個人能做的事\n\n**擋不住的**\n- 隨身碟拔去別台電腦，裡面的檔案都看得到（FAT32 沒有權限）。之後再做加密'))
    # 核心和 z-init 的四頁
    def P(pg,title,t,y=-76):
        T(pg,-150,title,size='title'); T(pg,y,t,wrap=1100)
    P('p4','z-init 流程','z-init 有兩隻：一隻當主的，一隻待命。待命的發現主的當掉、卡住或交棒就接手，其他服務不用重啟。綠色已經在跑。重開機只有收日誌的開機才會用到。')
    chart('z-init','p4',-24,28,1)
    P('p5','每支服務的一生','每支服務各一份，由 z-init 跑。當掉先自動重啟，30 秒內超過 3 次才放棄。已經在跑；P5 補「回收前先停裝置」。')
    chart('z-service','p5',-24,28,1)
    P('p6','kernel.scxml 流程圖','左邊是狀態圖載入前的流程，寫在程式裡；中間是 kernel.scxml，開到 idle 就不再走；右邊是 bdm：只有開發版有，開機時收主機命令，z-init 開始跑就收掉。')
    x=steps('p6',-24,28,'狀態圖載入前：箭頭是執行順序',['**韌體** UEFI\n從 USB 找到 loader\n（韌體自己的程式）','**loader** 跑 loader.scxml\n讀核心、服務、硬體資訊\nefi_main → act_*','**進入核心** entry.S\n暫時頁表，跳到高位址\n_start → zeton_early_map','**設好 CPU**\n檢查 loader 交來的資料\nkmain → arch::cpu_init','**正式頁表**\n拿掉低位址的對映\nmm::init','**畫面、state 對照表**\n之後停機看得到原因\nfb::init、statemap::init','**讀狀態圖**\nkernel 和 bdm 的 .scxml\nmodule::load_all','**開始跑圖**\n沒有圖就照內建順序\nChart::start'])
    x,_=chart('kernel','p6',x+60,28,1,title='kernel.scxml：開機')
    chart('bdm','p6',x+60,28,1)
    P('p7','kernel 平常在做什麼','開機完成後 kernel.scxml 停在 idle，每次進核心都走一趟 trap.scxml。這張圖是規格，用來對答案，不由直譯器跑：一次 IPC 整趟約 221 條指令，光是走圖就要約 2,700 條。')
    x,_=chart('trap','p7',-24,28,1,title='trap.scxml：kernel.scxml 停在 idle 時，每次進核心都走一趟')
    T('p7',28,'**另外三件事**\n- 進核心時先關中斷，把暫存器存進這條執行緒（entry.S），才看是哪一種 event\n- 核心裡已經沒有模組；bdm 只有開發版有，開完機就收掉\n- 多核還沒做（P9），現在只用一顆 CPU',wrap=380); list(els.values())[-1]['x']=x+50
    json.dump(dict(pages=pages,els=els),open('board.json','w'),ensure_ascii=False)
    print(len(els),'元件'); 
    for pg in ['p4','p5','p6','p7']+list(pages):
        e=[x for x in els.values() if x['page']==pg and x['type'] in('shape','container')]
        if e: print(pg,'寬',max(x['x']+x['w'] for x in e),'高',max(x['y']+x['h'] for x in e))
