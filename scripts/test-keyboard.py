#!/usr/bin/env python3
"""鍵盤和螢幕上的 z-shell（階段二 §8.6、§9.1、§13 的 P6），只有 x86_64
  scripts/test-keyboard.py [--release]
按鍵從 QEMU 送進去（virtio 和 PS/2），螢幕截下來認字，所以測的是真的看得到的樣子。
QEMU 只把按鍵給一個鍵盤：virtio 的驅動準備好時給它，不然給 PS/2。
需要：build/x86_64/ 已經建好、QEMU、EDK2 韌體、numpy
"""
import importlib.util, os, re, shutil, subprocess, sys, time
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def load(name):
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), f'{ROOT}/scripts/{name}.py')
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m
base, disk = load('test-gdb'), load('test-disk')
Fail = base.Fail

W, H = 9, 18
text = open(f'{ROOT}/boot/uefi/font.h', encoding='utf-8').read()
font = np.array([int(x) for x in re.findall(r'\d+', text[text.index('kAscii[15390] = {') + 17:text.index('};', text.index('kAscii['))])], np.float32).reshape(-1, H * W)
font /= np.maximum(np.linalg.norm(font, axis=1, keepdims=True), 1)


class Qmp:
    def __init__(self, path):
        import json, socket
        self.json, self.s = json, socket.socket(socket.AF_UNIX)
        self.s.connect(path)
        self.f = self.s.makefile('rw')
        self.f.readline()
        self('qmp_capabilities')

    def __call__(self, cmd, **args):
        self.f.write(self.json.dumps({'execute': cmd, 'arguments': args}) + '\n')
        self.f.flush()
        while True:
            r = self.json.loads(self.f.readline())
            if 'error' in r:
                raise Fail(f'QMP {cmd}：{r["error"]["desc"]}')
            if 'return' in r:
                return


KEYS = {'\t': 'tab', ' ': 'spc', '-': 'minus', '.': 'dot', '/': 'slash', '\n': 'ret', '\b': 'backspace'}


class Machine:
    def __init__(self, tree, out, extra, image=None):
        path = f'{out}/qmp'
        if os.path.exists(path):
            os.unlink(path)
        self.out = out
        self.vm = base.Vm(tree, out, image=image, extra=[*extra, '-qmp', f'unix:{path},server=on,wait=off'])
        self.q = Qmp(path)

    def key(self, name, down=None):
        for d in (True, False) if down is None else (down,):
            self.q('input-send-event', events=[{'type': 'key', 'data': {'down': d, 'key': {'type': 'qcode', 'data': name}}}])

    def wait(self, seconds):  # 真的等這麼久：Vm.read 一有字就回來
        end = time.time() + seconds
        while time.time() < end:
            self.vm.read(0.05)

    def type(self, s):
        for c in s:
            up = c.isupper()
            if up:
                self.key('shift', True)
            self.key(KEYS.get(c, c.lower()))
            if up:
                self.key('shift', False)
            self.vm.read(0.02)

    def pixels(self):
        self.q('screendump', filename=f'{self.out}/screen.ppm')
        b = open(f'{self.out}/screen.ppm', 'rb').read()
        m = re.match(rb'P6\s+(\d+)\s+(\d+)\s+255\s', b)
        w, h = int(m[1]), int(m[2])
        rgb = np.frombuffer(b, np.uint8, offset=m.end()).reshape(h, w, 3)
        return rgb

    def read(self, x, y, rows, cols, back=0x18):
        g = self.pixels()[y:y + rows * H, x:x + cols * W].max(axis=2).astype(np.float32).reshape(rows, H, cols, W).transpose(0, 2, 1, 3).reshape(rows * cols, H * W) - back
        g = np.maximum(g, 0)
        n = np.linalg.norm(g, axis=1)
        score = g @ font.T
        best = score.argmax(axis=1)
        good = score.max(axis=1) > 0.93 * n
        s = ''.join(' ' if e < 40 else chr(32 + c) if k else '#' for e, c, k in zip(n, best, good))  # 中文是 ##
        return [s[i * cols:(i + 1) * cols].rstrip() for i in range(rows)]

    def screen(self):
        h, w, _ = self.pixels().shape
        return self.read(8, 8, (h - 16) // H, min((w - 16) // W, 100))

    def lit(self):  # 流程圖上亮著的那一格：（名稱、在畫面上的哪裡）；沒有 = None
        on = np.argwhere((self.pixels() == (0x1E, 0x3A, 0x28)).all(axis=2))
        if len(on) < 500:
            return None
        y, x = on.min(axis=0)
        return self.read(x + 6, y + 4, 1, 30, 0x3C)[0], int(y)

    def lights(self, name, seconds=5):
        end = time.time() + seconds
        while True:
            got = self.lit()
            if got and got[0] == name:
                return got[1]
            if time.time() > end:
                raise Fail(f'流程圖上亮著的應該是 {name}，現在是 {got}')
            self.vm.read(0.1)

    def title(self, pattern, seconds=5):  # 流程圖最上面那一行
        end = time.time() + seconds
        while not re.search(pattern, got := self.read(8, 4, 1, 60, 0x2C)[0]):
            if time.time() > end:
                raise Fail(f'流程圖的標題等不到 {pattern!r}，現在是 {got}')
            self.vm.read(0.1)

    def see(self, pattern, seconds=5):
        end = time.time() + seconds
        while True:
            s = '\n'.join(self.screen())
            if re.search(pattern, s, re.M):
                return s
            if time.time() > end:
                raise Fail(f'螢幕上等不到 {pattern!r}，現在是：\n{s}')
            self.vm.read(0.2)


def cmd_text(vm, line):  # ps
    at = len(vm.log)
    vm.send(line.encode() + b'\r')
    vm.wait(r'z-peer +\d+[\s\S]*zeton> $', 10, at)
    return vm.log[at:].decode(errors='replace').replace('\r', '')


def run(tree, out, release):
    # 磁碟上多放：換掉的 z-demo 圖、可以加入的 z-extra（一份帶著排好的流程圖，一份沒有）
    files = f'{out}/files'
    shutil.rmtree(files, ignore_errors=True)
    shutil.copytree(f'{ROOT}/build/{tree}/esp', files)
    os.makedirs(f'{files}/new')
    chart = open(f'{ROOT}/services/demo/z-demo.scxml', encoding='utf-8').read()
    open(f'{files}/new/demo.scxml', 'w', encoding='utf-8').write(chart.replace('<state id="work">', '<state id="work"><onentry><log label="changed"/></onentry>'))
    open(f'{files}/new/same.scxml', 'w', encoding='utf-8').write(chart)
    if not release:
        for n in ('elf', 'layout'):
            shutil.copyfile(f'{ROOT}/build/{tree}/services/z-extra.{n}', f'{files}/new/extra.{n}')
        shutil.copyfile(f'{ROOT}/build/{tree}/services/z-extra.elf', f'{files}/new/bare.elf')
    disk.image(files, f'{out}/disk.img', b'x' * 1000)
    m = Machine(tree, out, ['-device', 'virtio-keyboard-pci'], f'{out}/disk.img')
    vm = m.vm
    try:
        vm.wait(r'\[z-init\] (all ok|FAILED)', 120)
        if b'not ok' in vm.log:
            raise Fail('z-init 的自我檢查沒過')
        m.see(r'^zeton> _$', 10)
        m.see(r'^Zeton  \(page \d/\d\)$[\s\S]*^service ')  # 看板在上半，放不下就分頁
        # 打字、退格、大小寫、Enter；結果在螢幕上，不在序列埠
        at = len(vm.log)
        m.type('stateX')
        m.see(r'^zeton> stateX_$')
        m.type('\b z-peer\n')
        m.see(r'^z-peer.*running[\s\S]*^zeton> _$')
        m.type('help restart\n')
        m.see(r'^restart <####>$[\s\S]*zeton> restart z-gfx$')
        if b'state z-peer' in vm.log[at:]:
            raise Fail('鍵盤打的命令印到序列埠去了')
        # 兩個終端機互不影響
        m.type('ps')
        vm.send(b'restart z-peer\r')
        vm.wait(r'zeton> $', 10, at)
        m.see(r'^zeton> ps_$')
        m.type('\n')
        m.see(r'^z-peer +\d+ +running[\s\S]*^zeton> _$')
        # 按住會重複；Ctrl+C 清掉
        m.key('a', True)
        m.wait(1.2)
        m.key('a', False)
        m.wait(0.5)  # 已經打的要一下子才會到畫面上
        s = m.see(r'^zeton> a{5,60}_$')
        m.wait(0.5)
        if not re.search(r'^zeton> a{5,60}_$', '\n'.join(m.screen()), re.M) or s.split('zeton> a')[-1] != '\n'.join(m.screen()).split('zeton> a')[-1]:
            raise Fail('放開以後還在重複')
        m.key('ctrl', True)
        m.key('c')
        m.key('ctrl', False)
        m.see(r'^zeton> _$')
        print('  打字、退格、大寫、重複、Ctrl+C；結果在螢幕下半；和序列埠互不影響')
        if release:
            return True

        def cmd(line, want, seconds=10):
            at = len(vm.log)
            vm.send(line.encode() + b'\r')
            if line in ('kill z-inputd', 'restart z-inputd', 'kill z-shell'):  # 會斷掉終端機：先問
                vm.wait(r'yes> $', 5, at)
                vm.send(b'yes\r')
            vm.wait(want, seconds, at)
            vm.wait(r'zeton> $', seconds, at + len(line))
            return at

        def yes(line, want, seconds=45):
            at = len(vm.log)
            vm.send(line.encode() + b'\r')
            vm.wait(r'yes> $', 10, at)
            vm.send(b'yes\r')
            vm.wait(want, seconds, at)

        # 流程圖：現在的 state 會亮，換了跟著變；圖佔看板的位置，最後 4 行還是命令列
        m.type('chart z-demo\n')
        m.lights('idle')
        m.wait(0.3)
        low = '\n'.join(m.read(8, m.pixels().shape[0] - 80, 4, 90))
        if not re.search(r'^zeton> chart z-demo\n[^\n]*Tab[^\n]*_$', low, re.M) or any(x.startswith('service   ') for x in m.screen()):
            raise Fail('看圖的時候，最下面應該是命令列，看板應該不在：\n' + low)
        cmd('send z-demo work', r'送出去了')
        m.lights('work')
        cmd('send z-demo back', r'送出去了')
        at = m.lights('idle')
        # 捲動、Home 回到現在的 state
        m.key('pgdn')
        end = time.time() + 5
        while (got := m.lit()) and got[1] >= at:
            if time.time() > end:
                raise Fail(f'按了 PageDown 沒有捲：{got}')
            vm.read(0.1)
        m.key('down')
        m.key('home')
        m.wait(0.5)
        if m.lights('idle') != at:
            raise Fail('Home 沒有捲回現在的 state')
        # Tab：同一支服務的另一份圖（z-init 替它跑的 z-service）；→ 換下一支，← 換回來
        m.type('\t')
        m.lights('running')
        m.type('\t')
        m.lights('idle')
        m.key('right')
        m.title(r'^z-echo')
        m.key('left')
        m.title(r'^z-demo')
        m.lights('idle')
        # z-chart、z-gfx 死掉都回到同一張
        cmd('kill z-chart', r'弄當掉 z-chart')
        cmd('send z-demo watch', r'送出去了')
        m.lights('watching')
        cmd('kill z-gfx', r'弄當掉 z-gfx')
        m.lights('watching')
        cmd('send z-demo back', r'送出去了')
        m.lights('idle')
        # 換了圖：不拿舊的位置畫，改列 state 的名稱；換回來就又有了
        yes('reload z-demo /boot/new/demo.scxml', r'zeton> $')
        end = time.time() + 10
        while m.lit() or not re.search(r'^> +idle$', '\n'.join(m.read(8, 30, 30, 90)) + '\n' + '\n'.join(m.read(8, 34, 30, 90)), re.M):
            if time.time() > end:
                raise Fail('換了圖以後沒有改列 state 的名稱：\n' + '\n'.join(m.read(8, 34, 30, 90)))
            vm.read(0.2)
        yes('reload z-demo /boot/new/same.scxml', r'zeton> $')
        m.lights('idle', 10)
        # 另一個終端機要看：說有人在看
        cmd('chart z-gfx', r'另一個終端機正在看')
        m.lights('idle')
        m.key('q')
        m.see(r'^zeton> _$')
        m.see(r'^service ')
        # 自己這一份 z-session：看圖的時候 charting 會亮；Esc 離開
        m.type('chart z-shell\n')
        m.lights('serving')
        m.type('\t\t')
        m.lights('charting')
        m.key('esc')
        m.see(r'^zeton> _$')
        # 不寫名稱：最近當掉的那支。z-init 自己的圖也看得到
        m.type('chart\n')
        m.title(r'^z-gfx')
        m.key('q')
        m.see(r'^zeton> _$')
        m.type('chart z-init\n')
        m.lights('supervise')
        m.key('q')
        m.see(r'^zeton> _$')
        # 執行中加入的服務：帶著 .layout 就看得到圖，沒有就列名稱
        yes('add /boot/new/extra.elf', r'keeping it')
        m.type('chart z-extra\n')
        m.lights('idle')
        yes('remove z-extra', r'zeton> $')
        m.key('q')
        m.see(r'^zeton> _$')
        yes('add /boot/new/bare.elf', r'keeping it')
        m.type('chart z-extra\n')
        end = time.time() + 5
        while not re.search(r'^> +idle$', '\n'.join(m.read(8, 34, 30, 90)), re.M):
            if time.time() > end:
                raise Fail('沒有 .layout 的服務沒有列出 state 的名稱')
            vm.read(0.2)
        # 拔掉終端機（鍵盤那支死掉）：圖收掉，看板回來
        cmd('kill z-inputd', r'弄當掉 z-inputd')
        m.see(r'^service ', 10)
        m.see(r'^zeton> _$', 10)
        # 命令列死了，圖也要收掉
        m.type('chart z-demo\n')
        m.lights('idle')
        cmd('kill z-shell', r'z-shell fault')
        m.see(r'^zeton> _$', 10)
        if not re.search(r'^z-chart +\d+ +off', cmd_text(vm, 'ps'), re.M):
            raise Fail('z-shell 死了，z-chart 沒有收掉')
        print('  流程圖：現在的 state 會亮、跟著換；捲動、換服務、換另一份圖；換過的圖、後來加入的服務；z-chart、z-gfx、z-inputd、z-shell 死掉都對')

        # 按著 shift 時弄死 z-inputd：回來以後不會卡在大寫
        m.key('shift', True)
        cmd('kill z-inputd', r'弄當掉 z-inputd')
        m.key('shift', False)
        m.see(r'^zeton> _$', 10)
        m.wait(1)
        m.type('abc')
        m.see(r'^zeton> abc_$')
        m.key('ctrl', True); m.key('c'); m.key('ctrl', False)
        print('  按著 shift 時弄死 z-inputd：沒有鍵卡住')

        # 按著 a 時 virtio 出錯：補送放開；壞到放棄以後，PS/2 照常
        m.key('a', True)
        m.wait(0.3)
        cmd('send z-inputd virtio.error', r'送出去了')
        m.key('a', False)
        m.wait(0.5)
        before = m.screen()
        m.wait(0.6)
        if [x for x in before if 'zeton>' in x][-1:] != [x for x in m.screen() if 'zeton>' in x][-1:]:
            raise Fail('鍵盤出錯以後，按著的鍵還在重複')
        for _ in range(3):
            cmd('send z-inputd virtio.error', r'送出去了')
            m.wait(0.3)
        vm.wait(r'the virtio keyboard is given up', 5, 0)
        m.wait(0.5)
        m.key('ctrl', True); m.key('c'); m.key('ctrl', False)
        m.type('state z-devd\n')
        m.see(r'^z-devd.*running[\s\S]*^zeton> _$')
        print('  virtio 鍵盤壞了、放棄：PS/2 照常')
        # 兩個都壞：下半讓出來；重新啟動就好
        for _ in range(4):
            cmd('send z-inputd ps2.error', r'送出去了')
            m.wait(0.6)
        vm.wait(r'the PS/2 keyboard is given up', 5, 0)
        end = time.time() + 5
        while any('zeton>' in x for x in m.screen()):
            if time.time() > end:
                raise Fail('沒有鍵盤了，下半沒有讓出來')
            vm.read(0.2)
        m.see(r'^z-shell +running')
        m.see(r'^z-extra: idle, last event[^\n]*\n> idle', 120)  # 看板輪流列出每一支的 state：後來加入的也有
        cmd('restart z-inputd', r'做完了')
        m.see(r'^zeton> ', 10)
        # z-gfx、z-shell、z-init 死掉，螢幕上的命令列都回得來
        for who in ('z-gfx', 'z-shell', 'z-init'):
            vm.send(f'kill {who}\r'.encode())
            if who != 'z-gfx':
                vm.wait(r'yes> $', 5)
                vm.send(b'yes\r')
            m.wait(2)
            m.key('ctrl', True); m.key('c'); m.key('ctrl', False)
            m.type('ps\n')
            m.see(r'^z-shell +\d+ +running[\s\S]*^zeton> _$', 10)
        print('  兩個都壞時下半讓出來；弄死 z-gfx、z-shell、z-init 以後螢幕上照樣能下命令')
        return True
    except Fail as e:
        print(f'失敗：{e}')
        print(vm.log[-1500:].decode(errors='replace'))
        return False
    finally:
        vm.p.kill()
        vm.p.wait()


def main():
    release = '--release' in sys.argv
    out = f'{ROOT}/build/keyboard-test' + ('-release' if release else '')
    os.makedirs(out, exist_ok=True)
    t = time.time()
    good = run(('release-' if release else '') + 'x86_64', out, release)
    print(f'  鍵盤：{"通過" if good else "失敗"}（{time.time() - t:.0f} 秒）')
    sys.exit(0 if good else 1)


main()
