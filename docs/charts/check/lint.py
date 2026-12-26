# 靜態檢查：target 都存在、送出去的 event 有人收、每個 state 和 event 都有註解、註解數和 event 數相同
import sys,glob,re,os
import xml.etree.ElementTree as ET
N='{http://www.w3.org/2005/07/scxml}'; C={}
F={}
for f in sorted(glob.glob(sys.argv[1]+'/*.scxml'))+sorted(glob.glob(sys.argv[1]+'/next/*.scxml')): # next/ 是下一步要換上的新版，有就用它
    r=ET.parse(f).getroot(); n=r.get('name'); assert n==os.path.basename(f)[:-6]; C[n]=r; F[n]=f
HOST={'z-plan':'z-pland','z-work':'z-pland','z-talk':'z-assistd','z-errand':'z-shell','z-review':'z-taiji','z-prompt':'z-desk','z-report':'z-desk','z-compose':'z-imed','z-engine':'z-imed','z-import-table':'z-imed','z-power':'z-init','z-window':'z-win','z-ask':'z-win','z-app':'z-appd','z-notice':'z-noticed','z-courier':'z-noticed','z-visit':'z-webd','z-gate':'z-tlsd','z-drain':'z-init','z-mapping':'z-memd','z-memcheck':'z-memd','z-paging':'z-init','z-splash':'z-gfx','z-wire':'z-debugd','z-dbgnet':'z-wire','z-handover':'z-init','z-screen':'z-init','z-fix':'z-init','z-update':'z-init','z-add':'z-init','z-gdb':'z-debugd','z-target':'z-debugd','z-mailbox':'z-debugd','z-service':'z-init','z-disk':'z-fsd','z-volume':'z-fsd','z-link':'z-netd','z-tcp':'z-netd','z-session':'z-shell','z-chart':'z-session','z-login':'z-logind','z-keys':'z-inputd','z-tls':'z-tlsd','z-usbdev':'z-usbd','z-stick':'z-usbblkd'}
PEER={'z-work':['z-shell','z-assistd'],'z-talk':['z-desk','chat','z-shell','z-pland'],'z-errand':['z-assistd','z-win','z-taiji','z-pland'],'z-review':['z-shell'],'z-prompt':['z-assistd','z-desk'],'z-report':['z-assistd'],'z-window':['chat'],'z-engine':['z-ime'],'z-import-table':['z-ime'],'z-ask':['z-app','z-shell'],'z-app':['z-window','z-ask','chat'],'z-gate':['z-webd'],'z-visit':['z-login'],'z-mapping':['z-init'],'z-memcheck':['z-init'],'z-target':['z-service'],'z-disk':['z-blkd','z-usbblkd'],'z-link':['z-nicd'],'z-session':['z-debugd','z-inputd','z-login','z-dbgnet'],'z-login':['z-debugd','z-inputd','z-webd','z-win'],'z-keys':['z-usbd'],'z-stick':['z-usbd']}
match=lambda d,e: any(p=='*' or e==p.removesuffix('.*') or e.startswith(p.removesuffix('.*')+'.') for p in d.split())
ev={n:[t.get('event') for t in r.iter(N+'transition')] for n,r in C.items()}
bad=0
for n,r in C.items():
    ids={s.get('id') for t in('state','final','parallel') for s in r.iter(N+t)}
    for t in r.iter(N+'transition'):
        if t.get('target') and t.get('target') not in ids: print(n,'沒有這個 state',t.get('target'));bad+=1
    for s in r.iter(N+'send'):
        e,t=s.get('event'),s.get('target')[1:]
        to=['z-service'] if t=='_services' else ['z-'+t[1:]] if t in('_compose','_engine','_prompt') else ['z-prompt','chat'] if t=='_window' else ['z-talk','z-work'] if t=='_owner' else PEER[n] if t=='_peer' else {'_client':[],'_requester':['z-app','z-errand'],'_terminal':['z-login']}[t] if n in('z-win','z-window','z-ask','z-desk','z-app') and t in('_client','_requester','_terminal') else ['z-tlsd'] if n=='z-drain' and t in('_old','_new') else {'_terminal':['z-session','z-login'],'_session':['z-session','z-desk'],'_service':['z-service'],'_fix':['z-fix'],'_asker':['z-agent'],'_waiters':['z-paging'],'_users':[],'_courier':['z-courier'],'_update':['z-update'],'_drain':['z-drain'],'_chart':['z-chart'],'_old':['z-turn'],'_new':['z-turn'],'_handover':['z-handover'],'_splash':['z-splash'],'z-yang':['z-agent'],'z-yin':['z-agent'],'z-init':['z-screen','z-fix','z-handover','z-power']}[t] if t in('_terminal','_session','_service','_fix','_asker','_waiters','_users','_courier','_update','_drain','_chart','_old','_new','_handover','_splash','z-yang','z-yin','z-init') else ['z-target'] if t=='_target' else ['z-gdb'] if t=='_watchers' else ['z-service'] if t=='_init' else [HOST[n]] if t=='_parent' else [t]
        if t=='z-init': to=[x for x in to if any(match(d,e) for d in ev[x])] or to
        for x in to:
            fam=[x]+[k for k,h in HOST.items() if h==x and {n,HOST.get(n,n)}&set(PEER.get(k,[]))]
            if not any(match(d,e) for y in fam for d in ev[y]): print(f'{n} 送 {e} 給 {x}，但沒人收');bad+=1
    # 從大框指向裡面的，會先離開再重進大框；大框進出時會送 event 的，一定要寫 type="internal"
    for s in r.iter(N+'state'):
        if s.find(N+'onentry') is None and s.find(N+'onexit') is None: continue
        kids={k.get('id') for k in s.iter(N+'state')}-{s.get('id')}
        for t in s.findall(N+'transition'):
            if t.get('target') in kids and t.get('type')!='internal': print(n,s.get('id'),t.get('event'),'要寫 type="internal"');bad+=1
    for l in open(F[n]):
        if '<state id' in l and '<!--' not in l or ('<transition' in l and 'event="done"' not in l and '<!--' not in l): print(n,'少註解',l.strip());bad+=1
        m=re.search(r'event="([^"]+)".*<!-- (.*) -->',l)
        if m and '<transition' in l and len(m[1].split())!=len(re.split('／',m[2])): print(n,'註解數不對',l.strip());bad+=1
# event 名稱照點分段比對：寫 drain 也會收到 drain.cancel，兩個意思不同就不能這樣取名
for n,d in ev.items():
    s={e for x in d for e in (x or '').split() if '*' not in e and not e.startswith('done')}
    for a in s:
        for b in s:
            if b.startswith(a+'.'): print(n,f'{b} 也會被 {a} 收走，要改名');bad+=1
# zeton/msg/*.proto：跨服務的 event 都要列在裡面。格式由 messages.py 檢查
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import messages
try: ML,_=messages.load(sys.argv[1])
except messages.Bad as e: print(e); sys.exit(1)
MS={m['event']:m for m in ML}
SHARED={'cmd','mem','disk','term','question','client'}; RELAY={('z-taiji','service.fault')} # 共同名稱；原樣轉送的
SAME={'_prompt','_compose','_engine','_services','_courier','_update','_drain','_splash','_handover','_parent','_target','_watchers','_service','_fix'} # 同一支服務裡面的，不經過通道
for n,r in C.items():
    for s in r.iter(N+'send'):
        if s.get('target')[1:] in SAME and (n,s.get('target')) not in (('z-chart','#_parent'),('z-dbgnet','#_parent')): continue # z-chart 是另一支服務，它的父圖在 z-shell
        if s.get('event') not in MS: print(n,'送',s.get('event'),'，zeton/msg 沒有');bad+=1
        # 前綴是送出它的那張圖的 class，看名稱就知道誰送的。好幾支都能送同一種的才用共同名稱
        p=s.get('event').rpartition('.')[0]; own=(n[2:] if n.startswith('z-') else n).replace('-','_')
        if p!=own and p not in SHARED and (n,s.get('event')) not in RELAY: print(n,'送',s.get('event'),'，前綴要是',own);bad+=1
# 2026-12-25 起新畫的圖：每個 state 都要對到函式（列在 board.py 的 FN）。以前畫的不查
OLD='z-taiji z-agent z-init z-service z-debugd z-gdb z-target z-mailbox trap'.split()
B=open(os.path.dirname(os.path.abspath(__file__))+'/board.py').read()
for n,r in C.items():
    if n in OLD: continue
    m=re.search("'"+n+"':'([a-z_ ]+)'",B); fn=set(m[1].split()) if m else set()
    miss={s.get('id') for t in('state','final') for s in r.iter(N+t)}-fn
    if miss: print(n,'沒有對到函式：',' '.join(sorted(miss)));bad+=1
print(len(C),'張，',sum(len(list(r.iter(N+'state')))+len(list(r.iter(N+'final'))) for r in C.values()),'個 state，問題',bad)
sys.exit(1 if bad else 0)
