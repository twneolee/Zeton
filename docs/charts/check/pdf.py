#!/usr/bin/env python3
# 把所有流程圖做成一份 PDF（手機看）：一張圖一頁，內容和白板相同，都由 board.py 從 .scxml 產生。
#   python3 docs/charts/check/pdf.py [輸出.pdf]      需要 playwright（含 chromium）和 pypdf
import json,os,sys,subprocess,html,io,re
from playwright.sync_api import sync_playwright
from pypdf import PdfWriter,PdfReader
C=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out=os.path.abspath(sys.argv[1] if len(sys.argv)>1 else C+'/../../build/pdf/Zeton-流程圖.pdf'); os.makedirs(os.path.dirname(out),exist_ok=True)
subprocess.run([sys.executable,'check/board.py'],cwd=C,check=True,stdout=subprocess.DEVNULL)
B=json.load(open(C+'/board.json')); os.remove(C+'/board.json'); E=B['els']
COL=dict(blue='#a9cdfb',green='#a6e3a8',gray='#dcdfe3',yellow='#fbe28a'); esc=html.escape
def rich(l): return re.sub(r'\*\*(.+?)\*\*',r'<b>\1</b>',esc(l))
def lines(t,x,y,anchor='start',lh=20):
    return ''.join(f'<text x="{x}" y="{y+k*lh}" text-anchor="{anchor}">'+rich(l).replace('<b>','<tspan font-weight="700">').replace('</b>','</tspan>')+'</text>' for k,l in enumerate(t.split('\n')))
def svg(G,F):
    N={k:e for k,e in G.items() if e['type'] in('shape','container')}; A=[(k,e) for k,e in G.items() if e['type']=='arrow']
    mx=lambda e:e['x']+e['w']/2; my=lambda e:e['y']+e['h']/2
    ends={}                                   # 同一邊有好幾條線時錯開，順序排成不交叉
    for k,e in A:
        if 'bends' not in e: continue
        a,b=N[e['from']],N[e['to']]; X=mx(a)+e['bends'][1]; s=1 if X>mx(a) else -1
        for me,ot,i in((e['from'],b,0),(e['to'],a,1)):
            up=my(ot)<my(N[me]); ends.setdefault((me,s),[]).append(((0,abs(X-mx(a))) if up else (1,-abs(X-mx(a))),k,i))
    Y={}
    for (n,s),L in ends.items():
        L.sort(); st=min(24,(N[n]['h']-16)/len(L))
        for j,(_,k,i) in enumerate(L): Y[(k,i)]=my(N[n])+(j-(len(L)-1)/2)*st
    o=[]; T=[]
    for k,e in sorted(N.items(),key=lambda x:-x[1]['w']*x[1]['h'] if x[1]['type']=='container' else 1):
        if e['type']=='container':
            o.append(f'<rect x="{e["x"]}" y="{e["y"]}" width="{e["w"]}" height="{e["h"]}" rx="10" fill="#fff" stroke="#8a9099" stroke-width="2"/>')
            if e is not F: T.append(f'<g fill="#57606a">{lines(e["text"],e["x"]+6,e["y"]-9)}</g>')
        elif e['kind']=='ellipse': T.append(f'<circle cx="{mx(e)}" cy="{my(e)}" r="{e["w"]/2}" fill="#1f2328"/>')
        else:
            left=e.get('textAlign')=='left'; L=[]
            for l in e['text'].split('\n'):    # 和白板一樣自動換行
                L+=wrap(l,e['w']-(28 if left else 36))
            y0=my(e)-(len(L)-1)*10+5
            o.append(f'<rect x="{e["x"]}" y="{e["y"]}" width="{e["w"]}" height="{e["h"]}" rx="{4 if e["kind"]=="rect" else 10}" fill="{COL.get(e["color"],"#dcdfe3")}" stroke="#0002"/>')
            T.append(lines('\n'.join(L),e['x']+14 if left else mx(e),y0,'start' if left else 'middle'))
    for k,e in A:
        a,b=N[e['from']],N[e['to']]
        if 'bends' in e:
            X=mx(a)+e['bends'][1]; s=1 if X>mx(a) else -1; y1,y2=Y[(k,0)],Y[(k,1)]
            x1=mx(a)+s*a['w']/2; x2=mx(b)+s*b['w']/2+s*3; v=1 if y2>y1 else -1; r=min(10,abs(y2-y1)/2,abs(X-x1))
            d=f'M{x1} {y1}H{X-s*r}Q{X} {y1} {X} {y1+v*r}V{y2-v*r}Q{X} {y2} {X-s*r} {y2}H{x2}'
        elif e['fromSide']=='bottom': d=f'M{mx(a)} {a["y"]+a["h"]+2}V{b["y"]-3}'
        else: d=f'M{a["x"]+a["w"]+2} {my(a)}H{b["x"]-3}'
        o.append(f'<path d="{d}" fill="none" stroke="#1f2328" stroke-width="2" marker-end="url(#h)"/>')
        if e.get('label'): T.append(lines(e['label'],mx(a)+10,(a['y']+a['h']+b['y'])/2+5))
    for e in G.values():
        if e['type']=='text': T.append(lines(e['text'],e['x'],e['y']+15))
    return ''.join(o+T)
W=lambda s: sum(14 if ord(c)>0x2000 else 7.8 for c in s.replace('**',''))
def wrap(t,w):
    r=[];cur=''
    for ch in re.findall(r'\*\*|[A-Za-z0-9_.*#\-()]+|.',t):
        if cur and W(cur+ch)>w and ch not in '）)，；、。**': r.append(cur);cur='';ch=ch.strip()
        cur+=ch
    return r+[cur]
P=[]                                          # (頁, 標題, svg, 寬, 高)
order=['p4','p5','p6','p7']+sorted((p for p in B['pages'] if p not in('p12','p32')),key=lambda p:int(p[1:]))
for pg in order:
    G={k:e for k,e in E.items() if e['page']==pg}; H=[e for e in G.values() if e['type']=='text' and e['y']<0]
    title,note=H[0]['text'],H[1]['text']
    fr=[e for e in G.values() if e['type']=='container' and e['y']==28]
    for F in sorted(fr,key=lambda e:e['x']):
        inside=lambda e:F['x']<=e['x']<F['x']+F['w'] and e['y']>=28
        S={k:e for k,e in G.items() if e['type']!='arrow' and 'x' in e and inside(e)}
        S.update({k:e for k,e in G.items() if e['type']=='arrow' and e['from'] in S})
        c=next((re.search(r'(\S+)\.scxml',e['text'])[1] for e in S.values() if e['type']=='shape' and e['text'].startswith('**class ')),None)
        d=re.split(r'（階段|。',F['text'].split('：',1)[-1])[0].strip()
        if c=='z-service': d='一支服務的一生'
        P.append((title,F['text'],note,svg(S,F),F,f'{c}：{d}' if c else F['text']))
FONT='"Noto Sans CJK TC","PingFang TC","Microsoft JhengHei",sans-serif'
pdf=PdfWriter()
with sync_playwright() as pw:
    b=pw.chromium.launch(); p=b.new_page()
    def page(body,w,h):
        p.set_content(f'<!doctype html><meta charset="utf-8"><style>@page{{margin:0}}body{{margin:0;font:14px {FONT};color:#1f2328}}</style>{body}')
        r=PdfReader(io.BytesIO(p.pdf(width=f'{w}px',height=f'{h}px',print_background=True,page_ranges='1'))); pdf.add_page(r.pages[0])
    H=170+len(P)*34
    page('<div style="padding:28px"><h1 style="font-size:26px;margin:0 0 6px">Zeton 流程圖</h1><p style="margin:0 0 14px;color:#57606a">state 由上往下。綠色：已經在跑；藍色：還沒做；灰色：終點。往下走的線在右邊，往回走的在左邊。</p>'
         +''.join(f'<div class="t" style="font-size:17px;line-height:34px;white-space:nowrap;overflow:hidden">{i+2}　{esc(x[5])}</div>' for i,x in enumerate(P))+'</div>',620,H)
    Q=p.evaluate("[...document.querySelectorAll('.t')].map(e=>{const r=e.getBoundingClientRect();return [r.left,r.top,r.right,r.bottom]})")
    pdf.add_outline_item('目錄',0)
    for i,(t,f,note,s,F,nm) in enumerate(P):
        w=F['w']+40; N=wrap(note,w-50); top=62+len(N)*20+34; h=F['h']+top+24
        page(f'<svg width="{w}" height="{h-1}" font-size="14" font-family=\'{FONT}\' fill="#1f2328" style="display:block"><defs><marker id="h" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="6" markerHeight="6" orient="auto"><path d="M1 1L9 5L1 9" fill="none" stroke="#1f2328" stroke-width="1.8"/></marker></defs>'
             f'<text x="22" y="42" font-size="24" font-weight="700">{esc(t)}</text><g fill="#57606a">{lines(chr(10).join(N),22,70)}</g><text x="24" y="{top-10}" font-weight="700">{esc(f)}</text><g transform="translate({20-F["x"]},{top-F["y"]})">{s}</g></svg>',w,h)
        pdf.add_outline_item(nm,i+1)
        from pypdf.annotations import Link
        from pypdf.generic import Fit
        ph=float(pdf.pages[0].mediabox.height); k=.75; q=Q[i]
        pdf.add_annotation(0,Link(rect=(q[0]*k,ph-q[3]*k,q[2]*k,ph-q[1]*k),target_page_index=i+1,fit=Fit('/Fit')))
    # 最後一頁：event 帶的資料（zeton/msg/*.proto）
    sys.argv=['x']; sys.path.insert(0,C+'/check'); os.chdir(C); import board
    g0=None; rows=''; n=0
    for g,e,d,F in board.msgs():
        if g!=g0: rows+=f'<tr><th colspan=3 style="background:#eef1f4">{esc(g)}</th></tr>'; g0=g; n+=34
        rows+=f'<tr><td>{esc(e)}</td><td>{esc(d)}</td><td>'+('<br>'.join(f'<b>{esc(a)}</b>：{esc(x)}' for a,_,x,_ in F) or '—')+'</td></tr>'; n+=14+22*max(1,len(F),-(-len(d)//11))
    page(f'<div style="padding:24px"><h1 style="font-size:24px;margin:0 0 6px">event 帶的資料</h1><p style="margin:0 0 12px;color:#57606a">正本是 zeton/msg/ 底下的 .proto（proto3）：package disk 裡的 message ready，就是 disk.ready。只能加新欄位，舊的不能改。0 是「沒說」。</p><style>td,th{{border:1px solid #ccd1d7;padding:6px 8px;text-align:left;vertical-align:top;line-height:20px}}table{{border-collapse:collapse;width:100%}}</style><table>{rows}</table></div>',760,n+150)
    pdf.add_outline_item('event 帶的資料',len(P)+1)
    b.close()
pdf.compress_identical_objects(); pdf.write(out); print(out,len(pdf.pages),'頁',os.path.getsize(out)//1024,'KB')
