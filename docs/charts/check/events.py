#!/usr/bin/env python3
# 從 .proto 和 .scxml 產生 event 一覽表。圖或 .proto 改了就重跑：python3 docs/charts/check/events.py
import glob,os,re,sys
import xml.etree.ElementTree as ET
here=os.path.dirname(os.path.abspath(__file__)); C=os.path.dirname(here); sys.path.insert(0,here); import messages
N='{http://www.w3.org/2005/07/scxml}'
F={os.path.basename(f)[:-6]:f for f in sorted(glob.glob(C+'/*.scxml'))+sorted(glob.glob(C+'/next/*.scxml'))}
for n in('kernel','bdm'): F[n]=C+'/../../kernel/'+n+'.scxml'
send={}; recv={}; inner={}
def desc(line): m=re.search(r'<!-- (.*?) -->\s*$',line); return m[1] if m else ''
R={n:ET.parse(f).getroot() for n,f in F.items()}
for n,r in R.items():
    for s in r.iter(N+'send'): send.setdefault(s.get('event'),set()).add(n)
    for t in r.iter(N+'transition'):
        for e in t.get('event','').split(): recv.setdefault(e,set()).add(n)
    for l in open(F[n],encoding='utf-8'):
        if m:=re.search(r'<transition (?:type="internal" )?event="([^"]+)"',l):
            ev=m[1].split(); d=desc(l).split('／'); d=d if len(d)==len(ev) else [desc(l)]+['']*(len(ev)-1)
            for e,x in zip(ev,d):
                q=inner.setdefault(n,{}).setdefault(e,[]); x=x.strip()
                if x and x not in q: q.append(x)
ML,EN=messages.load(C); known={m['event'] for m in ML}
def takers(e): return sorted({n for p,q in recv.items() for n in q if p==e or p.endswith('.*') and e.startswith(p[:-1])})
j=lambda s:'、'.join(f'`{x}`' for x in sorted(s))
cell=lambda s:s.replace('|','\\|').replace('\n',' ')
o=['# Zeton：event 一覽表','','> 由 `docs/charts/check/events.py` 從 `include/zeton/msg/*.proto` 和 `.scxml` 自動產生，**不要手改**。圖或 `.proto` 改了就重跑。','>','> - **什麼時候**、**帶什麼**來自 `.proto`；**誰送、誰收**來自流程圖。寫「程式裡」的，是由程式直接送或收，圖上看不到。','> - 0 代表「沒說」，編號和次數都從 1 算起。一個 event 最多 40 bytes。','> - 規則在 `Zeton-階段二-服務骨架與除錯網設計.md` §4.2。','']
P=[m for m in ML if '.' in m['event']]; T=[m for m in ML if '.' not in m['event'] or m['event'].split('.')[0]=='echo']; P=[m for m in P if m not in T]
o+=['## 1. 服務之間的 event',f'','共 %d 個。'%len(P),'']
g=None
for m in P:
    if m['event'].split('.')[0]!=g:
        g=m['event'].split('.')[0]; o+=['',f"**`{g}`**：{m['group']}",'','| event | 什麼時候 | 帶什麼 | 誰送 | 誰收 |','|---|---|---|---|---|']
    e=m['event']; fs='<br>'.join(f"`{f['name']}`：{f['desc']}" for f in m['fields']) or '—'
    o.append(f"| `{e}` | {cell(m['desc'])} | {cell(fs)} | {j(send.get(e,())) or '程式裡'} | {j(takers(e)) or '程式裡'} |")
if EN:
    o+=['','**代號的意思**','','| 代號 | 值 |','|---|---|']
    for k,v in EN.items(): o.append(f"| `{k}` | "+'、'.join(f"{i} `{a}`"+(f'（{d}）' if d else '') for a,i,d in v)+' |')
o+=['','## 2. 每張圖都可能收到的','','| event | 什麼時候 | 誰送的 |','|---|---|---|',
'| `done` | 這個 state 的動作做完了 | 自己的函式 |','| `error.*` | 動作失敗，後面是原因 | 自己的函式 |','| `timeout` | 這個 state 設的時間到了；多久看那個 state | 框架 |','| `limit` | 30 秒內重試超過 3 次 | 自己的函式 |',
'| `peer.up.*`、`peer.down.*` | 有往來的服務起來了、不在了 | 框架，別人假冒不了 |','| `error.communication` | 送不出去：對方來不及收 | 框架 |','| `done.invoke.*`、`error.invoke.*` | 用 `<invoke>` 叫起的結束了、起不來或放棄了 | 框架 |','',
'## 3. 每張圖自己用的 event','','只在那張圖或同一支服務裡面用，不跨服務。`done` 和上面兩節列過的不重複。說明照抄圖上的註解。','']
cnt=0
for n in sorted(inner):
    L=[(e,d) for e,d in inner[n].items() if e not in known and e not in('done','timeout','limit') and not e.startswith(('peer.','done.','error.invoke')) and e!='error.*']
    if not L: continue
    o+=['',f'**`{n}`**','','| event | 什麼時候 |','|---|---|']+[f"| `{e}` | {cell('；'.join(d)) or '—'} |" for e,d in L]; cnt+=len(L)
o+=['','## 4. 測試用的','','| event | 什麼時候 | 帶什麼 |','|---|---|---|']+[f"| `{m['event']}` | {cell(m['desc'])} | "+('<br>'.join(f"`{f['name']}`：{cell(f['desc'])}" for f in m['fields']) or '—')+' |' for m in T]+['']
out=C+'/../Zeton-event一覽表.md'; open(out,'w',encoding='utf-8').write('\n'.join(o).replace('\n\n\n','\n\n'))
print('跨服務',len(P),'個、圖裡自己用的',cnt,'個、測試用',len(T),'個')
