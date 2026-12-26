#!/usr/bin/env python3
"""鍵盤和螢幕上的 z-shell（階段二 §8.6、§9.1、§13 的 P6），只有 x86_64
  scripts/test-keyboard.py [--release]
按鍵從 QEMU 送進去（virtio 和 PS/2），螢幕截下來認字，所以測的是真的看得到的樣子。
QEMU 只把按鍵給一個鍵盤：virtio 的驅動準備好時給它，不然給 PS/2。
需要：build/x86_64/ 已經建好、QEMU、EDK2 韌體、numpy
"""
import importlib.util, os, re, subprocess, sys, time
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def load(name):
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), f'{ROOT}/scripts/{name}.py')
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m
base = load('test-gdb')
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


KEYS = {' ': 'spc', '-': 'minus', '.': 'dot', '/': 'slash', '\n': 'ret', '\b': 'backspace'}


class Machine:
    def __init__(self, tree, out, extra):
        path = f'{out}/qmp'
        if os.path.exists(path):
            os.unlink(path)
        self.out = out
        self.vm = base.Vm(tree, out, extra=[*extra, '-qmp', f'unix:{path},server=on,wait=off'])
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

    def screen(self):
        self.q('screendump', filename=f'{self.out}/screen.ppm')
        b = open(f'{self.out}/screen.ppm', 'rb').read()
        m = re.match(rb'P6\s+(\d+)\s+(\d+)\s+255\s', b)
        w, h = int(m[1]), int(m[2])
        g = np.frombuffer(b, np.uint8, offset=m.end()).reshape(h, w, 3).max(axis=2).astype(np.float32)
        rows, cols = (h - 16) // H, min((w - 16) // W, 100)
        g = g[8:8 + rows * H, 8:8 + cols * W].reshape(rows, H, cols, W).transpose(0, 2, 1, 3).reshape(rows * cols, H * W) - 0x18
        g = np.maximum(g, 0)
        n = np.linalg.norm(g, axis=1)
        score = g @ font.T
        best = score.argmax(axis=1)
        good = score.max(axis=1) > 0.93 * n
        s = ''.join(' ' if e < 40 else chr(32 + c) if k else '#' for e, c, k in zip(n, best, good))  # 中文是 ##
        return [s[i * cols:(i + 1) * cols].rstrip() for i in range(rows)]

    def see(self, pattern, seconds=5):
        end = time.time() + seconds
        while True:
            s = '\n'.join(self.screen())
            if re.search(pattern, s, re.M):
                return s
            if time.time() > end:
                raise Fail(f'螢幕上等不到 {pattern!r}，現在是：\n{s}')
            self.vm.read(0.2)


def run(tree, out, release):
    m = Machine(tree, out, ['-device', 'virtio-keyboard-pci'])
    vm = m.vm
    try:
        vm.wait(r'\[z-init\] (all ok|FAILED)', 120)
        if b'not ok' in vm.log:
            raise Fail('z-init 的自我檢查沒過')
        m.see(r'^zeton> _$', 10)
        m.see(r'^Zeton$[\s\S]*^service .*\(\d/\d\)$')  # 看板在上半，放不下就分頁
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
            if line.startswith(('kill', 'restart')):  # 會斷掉終端機：先問
                vm.wait(r'yes> $', 5, at)
                vm.send(b'yes\r')
            vm.wait(want, seconds, at)
            vm.wait(r'zeton> $', seconds, at + len(line))
            return at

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
