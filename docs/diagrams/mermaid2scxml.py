#!/usr/bin/env python3
"""把設計推演裡的 Mermaid 圖轉成 SCXML（W3C）。

用法：python3 mermaid2scxml.py <圖.mmd> <模式> > <圖.scxml>
  模式 process：流程圖（flowchart）。每個節點變一個 state，subgraph 變複合 state，箭頭變 transition。
               沒有人指向、只往外指的節點（例如「硬體中斷」「系統呼叫」）是事件，不是狀態：
               變成所在複合 state 上的 transition（event = evt.<節點>），任何子狀態收到都會跳過去。
  模式 arch：   架構圖。整張圖是 <parallel>（各層同時存在），subgraph 也是 <parallel>，元件是 state；
               箭頭（通訊管道）變成來源上的「不換狀態」transition（event = msg.<來源>.<目的>）。
  模式 seq：    循序圖（sequenceDiagram）。每則訊息一個 state（step01、step02…），event = next；
               alt/else 變成「選一條路」的複合 state（event = branch.1、branch.2…），opt 多一條 skip。

每個 state 的 <onentry><log> 印出原圖的文字，所以在 SCXML Studio／SCXML Editor／模擬器裡跑，日誌就是原來的流程。
只用標準 Python，沒有第三方套件。
"""
import re
import sys

NODE = r'(\w+)(?:\s*(\(\(|\[\(|\[\[|\[|\(|\{\{|\{)"(.*?)"(?:\)\)|\)\]|\]\]|\]|\)|\}\}|\}))?'
OP = r'\s*(<==>|<-->|<-\.->|==>|-\.->|-->|---|-->>|->>)(?:\|"(.*?)"\|)?\s*'


def esc_xml(s):
    return s.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;').replace('"', '&quot;')


def clean(s):
    return re.sub(r'<br\s*/?>', ' / ', s or '').strip()


def log(label, text, ind):
    js = "'" + clean(text).replace('\\', '\\\\').replace("'", "\\'") + "'"
    return f'{ind}<log label="{esc_xml(label)}" expr="{esc_xml(js)}"/>'


# ---------------------------------------------------------------- flowchart
def parse_flow(src):
    nodes, subs, edges = {}, {}, []
    order = []          # 宣告順序：('node', id) / ('sub', id)
    stack = [None]
    sub_ids = set(re.findall(r'subgraph\s+(\w+)', src))   # 先收齊：圖裡可能在 subgraph 宣告前就連到它
    for raw in src.split('\n')[1:]:
        line = raw.strip()
        if not line or line.startswith('%%') or line.startswith('direction'):
            continue
        m = re.match(r'subgraph\s+(\w+)\s*\["(.*)"\]', line)
        if m:
            sid = m.group(1)
            subs[sid] = {'label': m.group(2), 'parent': stack[-1], 'kids': []}
            order.append(('sub', sid))
            if stack[-1]:
                subs[stack[-1]]['kids'].append(('sub', sid))
            stack.append(sid)
            continue
        if line == 'end':
            stack.pop()
            continue
        pos, prev, pending = 0, None, None
        while pos < len(line):
            m = re.compile(NODE).match(line, pos)
            if not m:
                raise SystemExit(f'看不懂：{line}')
            nid, label = m.group(1), m.group(3)
            if nid not in nodes and nid not in sub_ids:
                nodes[nid] = {'label': label or nid, 'parent': stack[-1]}
                order.append(('node', nid))
                if stack[-1]:
                    subs[stack[-1]]['kids'].append(('node', nid))
            elif label and nid in nodes and nodes[nid]['label'] == nid:
                nodes[nid]['label'] = label
            if prev is not None:
                op, el = pending
                edges.append({'src': prev, 'dst': nid, 'label': el, 'dotted': '.' in op,
                              'both': op.startswith('<')})
            pos = m.end()
            mo = re.compile(OP).match(line, pos)
            if not mo:
                break
            prev, pending, pos = nid, (mo.group(1), mo.group(2)), mo.end()
    return nodes, subs, edges, order


def ancestors(x, nodes, subs):
    p = nodes[x]['parent'] if x in nodes else subs[x]['parent']
    out = []
    while p:
        out.append(p)
        p = subs[p]['parent']
    return out


def flow_process(name, src):
    nodes, subs, edges, order = parse_flow(src)
    incoming = {n: [e for e in edges if e['dst'] == n] for n in list(nodes) + list(subs)}
    outgoing = {n: [e for e in edges if e['src'] == n] for n in list(nodes) + list(subs)}
    first = next(i for k, i in order if k == 'node')
    events = {n for n in nodes if not incoming[n] and outgoing[n] and n != first}
    states = [n for n in nodes if n not in events]
    notes = []

    # 頂層 subgraph 若沒有線進來，照宣告順序接在前一個後面
    tops = [i for k, i in order if k == 'sub' and subs[i]['parent'] is None]
    implicit = []
    for a, b in zip(tops, tops[1:]):
        inside_b = {n for n in states if b in ancestors(n, nodes, subs)}
        entry = [e for e in edges if e['dst'] in inside_b and e['src'] not in inside_b and e['src'] not in events]
        if not entry:
            inside_a = [n for n in states if a in ancestors(n, nodes, subs)]
            for t in [n for n in inside_a if not outgoing[n]]:
                implicit.append({'src': t, 'dst': b, 'label': None, 'dotted': False, 'both': False, 'implicit': True})
    edges = edges + implicit
    outgoing = {n: [e for e in edges if e['src'] == n] for n in list(nodes) + list(subs)}

    idle = {}

    def initial_of(sid):
        inside = [n for n in states if sid in ancestors(n, nodes, subs)]
        direct = [i for k, i in subs[sid]['kids'] if (k == 'node' and i in states) or k == 'sub']
        entries = [e['dst'] for e in edges if e['dst'] in inside and e['src'] not in inside and e['src'] not in events]
        if entries:
            t = entries[0]
            par = lambda x: nodes[x]['parent'] if x in nodes else subs[x]['parent']
            while par(t) != sid:
                t = par(t)
            return t
        if any(e in events for e in (i for k, i in subs[sid]['kids'] if k == 'node')):
            idle[sid] = f'{sid}_idle'
            return idle[sid]
        return direct[0]

    has_events = bool(events)
    end_needed = []
    if not has_events:
        end_needed = [n for n in states if not outgoing[n]]

    def tr_lines(n, ind):
        out = []
        outs = outgoing[n]
        for e in outs:
            ev = 'next' if len(outs) == 1 else f'next.{e["dst"]}'
            tgt = e['dst']
            extra = []
            if e.get('implicit'):
                extra.append(f'{ind}  <!-- 原圖沒有畫這條線：照階段順序接到下一段 -->')
            if e['label'] or e['dotted']:
                extra.append(log('edge', (e['label'] or '') + ('（虛線）' if e['dotted'] else ''), ind + '  '))
            if extra:
                out.append(f'{ind}<transition event="{ev}" target="{tgt}">')
                out += extra
                out.append(f'{ind}</transition>')
            else:
                out.append(f'{ind}<transition event="{ev}" target="{tgt}"/>')
        if n in end_needed:
            out.append(f'{ind}<transition event="next" target="end"/>')
        return out

    def event_lines(sid, ind):
        out = []
        for ev in [n for n in events if nodes[n]['parent'] == sid]:
            for e in outgoing[ev]:
                out.append(f'{ind}<transition event="evt.{ev}" target="{e["dst"]}">')
                out.append(log('event', nodes[ev]['label'], ind + '  '))
                if e['label']:
                    out.append(log('edge', e['label'], ind + '  '))
                out.append(f'{ind}</transition>')
        return out

    def emit_node(n, ind):
        out = [f'{ind}<state id="{n}">', f'{ind}  <onentry>{log(n, nodes[n]["label"], "")}</onentry>']
        out += tr_lines(n, ind + '  ')
        out.append(f'{ind}</state>')
        return out

    def emit_sub(sid, ind):
        init = initial_of(sid)
        out = [f'{ind}<!-- {esc_xml(subs[sid]["label"])} -->',
               f'{ind}<state id="{sid}" initial="{init}">',
               f'{ind}  <onentry>{log(sid, subs[sid]["label"], "")}</onentry>']
        out += event_lines(sid, ind + '  ')
        out += tr_lines(sid, ind + '  ')
        if sid in idle:
            out += [f'{ind}  <state id="{idle[sid]}">',
                    f'{ind}    <onentry>{log(idle[sid], "等待事件", "")}</onentry>',
                    f'{ind}  </state>']
        for k, i in subs[sid]['kids']:
            if k == 'sub':
                out += emit_sub(i, ind + '  ')
            elif i in states:
                out += emit_node(i, ind + '  ')
        out.append(f'{ind}</state>')
        return out

    top_first = next(i for k, i in order if (k == 'sub' and subs[i]['parent'] is None) or (k == 'node' and nodes[i]['parent'] is None and i in states))
    body = []
    body += event_lines(None, '  ')
    for k, i in order:
        if k == 'sub' and subs[i]['parent'] is None:
            body += emit_sub(i, '  ')
        elif k == 'node' and nodes[i]['parent'] is None and i in states:
            body += emit_node(i, '  ')
    if end_needed:
        body.append('  <final id="end"/>')
    return f'initial="{top_first}"', body, notes


def flow_arch(name, src):
    nodes, subs, edges, order = parse_flow(src)
    outgoing = {}
    for e in edges:
        outgoing.setdefault(e['src'], []).append((e['dst'], e['label']))
        if e['both'] and e['dst'] != e['src']:
            outgoing.setdefault(e['dst'], []).append((e['src'], e['label']))

    def trs(x, ind):
        out = []
        for dst, lb in outgoing.get(x, []):
            out.append(f'{ind}<transition event="msg.{x}.{dst}">')
            out.append(log('msg', f'{x} → {dst}' + (f'：{lb}' if lb else ''), ind + '  '))
            out.append(f'{ind}</transition>')
        return out

    def emit_node(n, ind):
        return [f'{ind}<state id="{n}">', f'{ind}  <onentry>{log(n, nodes[n]["label"], "")}</onentry>'] + trs(n, ind + '  ') + [f'{ind}</state>']

    def emit_sub(sid, ind):
        tag = 'parallel' if len(subs[sid]['kids']) > 1 else 'state'   # 只有一個元件就不必 parallel
        out = [f'{ind}<!-- {esc_xml(subs[sid]["label"])} -->',
               f'{ind}<{tag} id="{sid}">',
               f'{ind}  <onentry>{log(sid, subs[sid]["label"], "")}</onentry>']
        out += trs(sid, ind + '  ')
        for k, i in subs[sid]['kids']:
            out += emit_sub(i, ind + '  ') if k == 'sub' else emit_node(i, ind + '  ')
        out.append(f'{ind}</{tag}>')
        return out

    body = ['  <parallel id="system">']
    for k, i in order:
        if k == 'sub' and subs[i]['parent'] is None:
            body += emit_sub(i, '    ')
        elif k == 'node' and nodes[i]['parent'] is None:
            body += emit_node(i, '    ')
    body.append('  </parallel>')
    return 'initial="system"', body, []


# ---------------------------------------------------------------- sequence
def seq(name, src):
    parts = {}
    items = []           # 巢狀：('msg', a, b, text) / ('note', text) / ('alt'|'opt', [(cond, items)])
    stack = [items]
    blocks = []
    for raw in src.split('\n')[1:]:
        line = raw.strip()
        if not line or line.startswith('%%') or line == 'autonumber':
            continue
        m = re.match(r'(?:participant|actor)\s+(\w+)\s+as\s+(.*)', line)
        if m:
            parts[m.group(1)] = clean(m.group(2))
            continue
        if line.startswith('box '):
            blocks.append('box')
            continue
        m = re.match(r'(alt|opt|loop)\s+(.*)', line)
        if m:
            blk = (m.group(1), [(m.group(2), [])])
            stack[-1].append(blk)
            blocks.append(blk)
            stack.append(blk[1][-1][1])
            continue
        m = re.match(r'else\s*(.*)', line)
        if m:
            stack.pop()
            blk = blocks[-1]
            blk[1].append((m.group(1), []))
            stack.append(blk[1][-1][1])
            continue
        if line == 'end':
            b = blocks.pop()
            if b != 'box':
                stack.pop()
            continue
        m = re.match(r'Note\s+over\s+([\w ,]+):\s*(.*)', line)
        if m:
            stack[-1].append(('note', f'[{m.group(1).strip()}] {clean(m.group(2))}'))
            continue
        m = re.match(r'(\w+)\s*(-->>|->>|-->|->|-x|--x)\s*(\w+)\s*:\s*(.*)', line)
        if m:
            stack[-1].append(('msg', m.group(1), m.group(3), clean(m.group(4))))
            continue
        raise SystemExit(f'看不懂：{line}')

    counter = [0]

    def emit(seq_items, ind, after):
        """回傳 (行, 第一個 state id)。after：最後一步 next 要去哪。"""
        # 先把每一步編號（note 併到下一步）
        steps, pend = [], []
        for it in seq_items:
            if it[0] == 'note':
                pend.append(it[1])
            else:
                steps.append((it, pend))
                pend = []
        if pend and steps:
            steps[-1][1].extend(pend)
        ids = []
        for it, _ in steps:
            counter[0] += 1
            ids.append(f'step{counter[0]:02d}' if it[0] == 'msg' else f'{it[0]}{counter[0]:02d}')
        out = []
        for idx, ((it, nts), sid) in enumerate(zip(steps, ids)):
            nxt = ids[idx + 1] if idx + 1 < len(ids) else after
            if it[0] == 'msg':
                _, a, b, text = it
                out.append(f'{ind}<state id="{sid}">')
                out.append(f'{ind}  <onentry>')
                for n in nts:
                    out.append(log('note', n, ind + '    '))
                out.append(log(f'{a} → {b}', text, ind + '    '))
                out.append(f'{ind}  </onentry>')
                out.append(f'{ind}  <transition event="next" target="{nxt}"/>')
                out.append(f'{ind}</state>')
            else:
                kind, branches = it
                out.append(f'{ind}<state id="{sid}" initial="{sid}_choose">')
                out.append(f'{ind}  <onentry>')
                for n in nts:
                    out.append(log('note', n, ind + '    '))
                out.append(log(kind, ' ｜ '.join(c for c, _ in branches), ind + '    '))
                out.append(f'{ind}  </onentry>')
                out.append(f'{ind}  <transition event="done.state.{sid}" target="{nxt}"/>')
                out.append(f'{ind}  <state id="{sid}_choose">')
                inner = []
                for bi, (cond, its) in enumerate(branches, 1):
                    bid = f'{sid}_b{bi}'
                    out.append(f'{ind}    <transition event="branch.{bi}" target="{bid}">{log("branch", cond, "")}</transition>')
                    lines, first = emit(its, ind + '    ', f'{sid}_end')
                    inner.append((bid, cond, lines, first))
                if kind == 'opt':
                    out.append(f'{ind}    <transition event="skip" target="{sid}_end"/>')
                out.append(f'{ind}  </state>')
                for bid, cond, lines, first in inner:
                    out.append(f'{ind}  <!-- {esc_xml(cond)} -->')
                    out.append(f'{ind}  <state id="{bid}" initial="{first}">')
                    out += ['  ' + l for l in lines]
                    out.append(f'{ind}  </state>')
                out.append(f'{ind}  <final id="{sid}_end"/>')
                out.append(f'{ind}</state>')
        return out, ids[0]

    lines, first = emit(items, '  ', 'end')
    head = ['  <!-- 參與者：']
    head += [f'       {k}：{esc_xml(v)}' for k, v in parts.items()]
    head.append('  -->')
    return f'initial="{first}"', head + lines + ['  <final id="end"/>'], []


def main():
    path, mode = sys.argv[1], sys.argv[2]
    src = open(path, encoding='utf-8').read().strip()
    name = re.sub(r'\.mmd$', '', path.split('/')[-1])
    fn = {'process': flow_process, 'arch': flow_arch, 'seq': seq}[mode]
    init, body, _ = fn(name, src)
    title = sys.argv[3] if len(sys.argv) > 3 else name
    out = ['<?xml version="1.0" encoding="UTF-8"?>',
           f'<!-- {esc_xml(title)}',
           f'     由 {name}.mmd（設計推演的 Mermaid 原圖）用 mermaid2scxml.py 以 {mode} 模式轉出。 -->',
           f'<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" name="{name}" {init}>']
    out += body
    out.append('</scxml>')
    print('\n'.join(out))


if __name__ == '__main__':
    main()
