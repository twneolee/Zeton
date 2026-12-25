# 靜態檢查：target 都存在、送出去的 event 有人收、每個 state 和 event 都有註解、註解數和 event 數相同
import sys,glob,re,os
import xml.etree.ElementTree as ET
N='{http://www.w3.org/2005/07/scxml}'; C={}
F={}
for f in sorted(glob.glob(sys.argv[1]+'/*.scxml'))+sorted(glob.glob(sys.argv[1]+'/next/*.scxml')): # next/ 是下一步要換上的新版，有就用它
    r=ET.parse(f).getroot(); n=r.get('name'); assert n==os.path.basename(f)[:-6]; C[n]=r; F[n]=f
HOST={'z-screen':'z-init','z-fix':'z-init','z-gdb':'z-debugd','z-target':'z-debugd','z-mailbox':'z-debugd','z-service':'z-init','z-disk':'z-fsd','z-volume':'z-fsd','z-link':'z-netd','z-tcp':'z-netd','z-session':'z-shell','z-login':'z-logind','z-keys':'z-inputd','z-tls':'z-tlsd','z-usbdev':'z-usbd','z-stick':'z-usbblkd'}
PEER={'z-target':['z-service'],'z-disk':['z-blkd','z-usbblkd'],'z-link':['z-nicd'],'z-session':['z-debugd','z-inputd','z-login'],'z-login':['z-debugd','z-inputd'],'z-keys':['z-usbd'],'z-stick':['z-usbd']}
match=lambda d,e: any(p=='*' or e==p.removesuffix('.*') or e.startswith(p.removesuffix('.*')+'.') for p in d.split())
ev={n:[t.get('event') for t in r.iter(N+'transition')] for n,r in C.items()}
bad=0
for n,r in C.items():
    ids={s.get('id') for t in('state','final','parallel') for s in r.iter(N+t)}
    for t in r.iter(N+'transition'):
        if t.get('target') and t.get('target') not in ids: print(n,'沒有這個 state',t.get('target'));bad+=1
    for s in r.iter(N+'send'):
        e,t=s.get('event'),s.get('target')[1:]
        to=PEER[n] if t=='_peer' else {'_terminal':['z-session','z-login'],'_session':['z-session'],'_service':['z-service'],'_fix':['z-fix'],'_asker':['z-watcher'],'z-yang':['z-watcher'],'z-yin':['z-watcher'],'z-init':['z-screen','z-fix']}[t] if t in('_terminal','_session','_service','_fix','_asker','z-yang','z-yin','z-init') else ['z-target'] if t=='_target' else ['z-gdb'] if t=='_watchers' else ['z-service'] if t=='_init' else [HOST[n]] if t=='_parent' else [t]
        if t=='z-init': to=[x for x in to if any(match(d,e) for d in ev[x])] or to
        for x in to:
            fam=[x]+[k for k,h in HOST.items() if h==x and {n,HOST.get(n,n)}&set(PEER.get(k,[]))]
            if not any(match(d,e) for y in fam for d in ev[y]): print(f'{n} 送 {e} 給 {x}，但沒人收');bad+=1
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
# zeton/messages.proto：跨服務的 event 都要列在裡面。格式由 messages.py 檢查
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import messages
try: ML,_=messages.load(sys.argv[1]+'/zeton/messages.proto')
except messages.Bad as e: print(e); sys.exit(1)
MS={m['event']:m for m in ML}
if len(MS)!=len(ML): print('messages.proto 有重複的 event');bad+=1
# 程式還在用舊的 messages.xml 時，兩份要一樣；xml 拿掉就不比了
if os.path.exists(sys.argv[1]+'/messages.xml'):
    Z=dict(u8=1,bool=1,u16=2,u32=4,i32=4,u64=8,i64=8)
    old={m.get('event'):[(f.get('name'),Z[f.get('type')],f.get('key')=='1') for f in m] for m in ET.parse(sys.argv[1]+'/messages.xml').getroot()}
    for e in sorted(old.keys()|MS.keys()):
        if old.get(e)!=(MS.get(e) and [(f['name'],f['size'],f['key']) for f in MS[e]['fields']]): print('messages.proto 和 messages.xml 不一樣：',e);bad+=1
SAME={'_parent','_target','_watchers','_service','_fix'} # 同一支服務裡面的，不經過通道
for n,r in C.items():
    for s in r.iter(N+'send'):
        if s.get('target')[1:] in SAME: continue
        if s.get('event') not in MS: print(n,'送',s.get('event'),'，messages.proto 沒有');bad+=1
# 2026-12-25 起新畫的圖：每個 state 都要對到函式（列在 board.py 的 FN）。以前畫的不查
OLD='z-taiji z-watcher z-init z-service z-debugd z-gdb z-target z-mailbox trap'.split()
B=open(os.path.dirname(os.path.abspath(__file__))+'/board.py').read()
for n,r in C.items():
    if n in OLD: continue
    m=re.search("'"+n+"':'([a-z_ ]+)'",B); fn=set(m[1].split()) if m else set()
    miss={s.get('id') for t in('state','final') for s in r.iter(N+t)}-fn
    if miss: print(n,'沒有對到函式：',' '.join(sorted(miss)));bad+=1
print(len(C),'張，',sum(len(list(r.iter(N+'state')))+len(list(r.iter(N+'final'))) for r in C.values()),'個 state，問題',bad)
sys.exit(1 if bad else 0)
