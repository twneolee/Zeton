#!/usr/bin/env python3
# 把 docs/ 的 .md 轉成手機好讀的 PDF（A5、字大、有目錄和書籤，mermaid 圖直接畫出來）。
#   python3 docs/pdf.py [輸出資料夾] [檔案.md …]     沒給檔案就轉全部（不含原始對話紀錄和已結束的交接）
# 需要 python 的 playwright（含 chromium）和 npm。PDF 不進 git：正本是 .md，隨時可以重做。
import sys,os,glob,json,subprocess
from playwright.sync_api import sync_playwright
D=os.path.dirname(os.path.abspath(__file__))
out=os.path.abspath(sys.argv[1] if len(sys.argv)>1 else D+'/../build/pdf'); os.makedirs(out,exist_ok=True)
SKIP=('GoogleAI對話','交接-')
files=[os.path.abspath(f) for f in sys.argv[2:]] or [f for f in sorted(glob.glob(D+'/*.md')) if not any(s in f for s in SKIP)]
npm=os.path.expanduser('~/.cache/zeton-pdf'); os.makedirs(npm,exist_ok=True)
if not os.path.exists(npm+'/node_modules/mermaid'):
    subprocess.run(['npm','i','--silent','--prefix',npm,'mermaid@11','marked@15'],check=True)
JS=[npm+'/node_modules/marked/marked.min.js',npm+'/node_modules/mermaid/dist/mermaid.min.js']
CSS='''
body{font:10.5pt/1.65 "Noto Sans CJK TC","PingFang TC","Microsoft JhengHei",sans-serif;color:#1f2328;margin:0;overflow-wrap:anywhere}
h1{font-size:17pt;line-height:1.35;margin:0 0 8pt} h2{font-size:14pt;margin:18pt 0 6pt;border-bottom:1px solid #d0d7de;padding-bottom:3pt}
h3{font-size:12pt;margin:14pt 0 4pt} h4{font-size:11pt;margin:10pt 0 3pt} h1,h2,h3,h4{break-after:avoid}
p,ul,ol{margin:5pt 0} ul,ol{padding-left:16pt} li{margin:2pt 0}
blockquote{margin:6pt 0;padding:2pt 9pt;border-left:3px solid #afb8c1;color:#57606a}
code{font:9pt/1.5 "Noto Sans Mono CJK TC","Menlo","Consolas",monospace;background:#eff1f3;border-radius:3px;padding:0 2pt}
pre{background:#f6f8fa;border-radius:5px;padding:6pt;white-space:pre-wrap;margin:6pt 0} pre code{background:none;padding:0;font-size:8pt}
table{border-collapse:collapse;width:100%;margin:6pt 0;font-size:9pt;line-height:1.5} th,td{border:1px solid #d0d7de;padding:3pt 5pt;vertical-align:top;text-align:left}
th{background:#f6f8fa} tr{break-inside:avoid} thead{display:table-header-group} td code,th code{font-size:8pt}
.mermaid{break-inside:avoid;text-align:center;margin:8pt 0} .mermaid svg{max-width:100%!important;max-height:172mm;height:auto}
a{color:#0969da;text-decoration:none} nav{break-after:page} nav a{display:block;color:#1f2328;margin:3pt 0} nav .l3{padding-left:14pt;font-size:9.5pt;color:#57606a}
'''
RUN='''async src=>{
  marked.use({gfm:true}); document.body.innerHTML=marked.parse(src);
  document.querySelectorAll('code.language-mermaid').forEach(c=>{const d=document.createElement('div');d.className='mermaid';d.textContent=c.textContent;c.parentElement.replaceWith(d)});
  document.querySelectorAll('td code,th code').forEach(c=>{if(c.textContent.length<=16)c.style.whiteSpace='nowrap'});
  const H=[...document.querySelectorAll('h2,h3')]; H.forEach((h,i)=>h.id='s'+i);
  if(H.length>8){const n=document.createElement('nav');n.innerHTML='<h2>目錄</h2>';H.forEach(h=>{const a=document.createElement('a');a.href='#'+h.id;a.textContent=h.textContent;if(h.tagName=='H3')a.className='l3';n.append(a)});const t=document.querySelector('h1');t?t.after(n):document.body.prepend(n)}
  await document.fonts.ready;
  mermaid.initialize({startOnLoad:false,theme:'neutral',fontFamily:getComputedStyle(document.body).fontFamily});
  await mermaid.run(); return [document.querySelectorAll('.mermaid').length,document.querySelectorAll('.mermaid svg').length]}'''
with sync_playwright() as pw:
    b=pw.chromium.launch()
    for f in files:
        name=os.path.basename(f)[:-3]; p=b.new_page(viewport=dict(width=480,height=800))
        p.set_content(f'<!doctype html><html lang="zh-Hant"><head><meta charset="utf-8"><title>{name}</title><style>{CSS}</style></head><body></body></html>')
        for j in JS: p.add_script_tag(path=j)
        n=p.evaluate(RUN,open(f,encoding='utf-8').read())
        if n[0]!=n[1]: sys.exit(f'{name}：有 mermaid 圖畫不出來')
        p.pdf(path=f'{out}/{name}.pdf',width='148mm',height='210mm',print_background=True,outline=True,tagged=True,display_header_footer=True,header_template='<span></span>',
              footer_template=f'<div style="font-size:7px;width:100%;text-align:center;color:#8c959f;font-family:sans-serif">{name}　<span class="pageNumber"></span> / <span class="totalPages"></span></div>',
              margin=dict(top='10mm',bottom='13mm',left='9mm',right='9mm'))
        print(f'{name}.pdf',os.path.getsize(f'{out}/{name}.pdf')//1024,'KB','圖',n[0]); p.close()
    b.close()
