#!/usr/bin/env python3
"""用真的 gdb 接上 z-debugd，除錯 z-demo（階段二 §13 的 P2）
  scripts/test-gdb.py [架構…] [--quick]      預設三個架構；--quick 不等那一分鐘
需要：build/<架構>/ 已經建好、QEMU、EDK2 韌體、gdb-multiarch（Mac：brew install gdb）
"""
import os, re, select, shutil, signal, socket, subprocess, sys, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BREW = '/opt/homebrew/share/qemu/'
FW = {
    'x86_64': (['/usr/share/OVMF/OVMF_CODE_4M.fd', BREW + 'edk2-x86_64-code.fd'], ['/usr/share/OVMF/OVMF_VARS_4M.fd', BREW + 'edk2-i386-vars.fd']),
    'aarch64': (['/usr/share/AAVMF/AAVMF_CODE.no-secboot.fd', '/usr/share/AAVMF/AAVMF_CODE.fd', BREW + 'edk2-aarch64-code.fd'], ['/usr/share/AAVMF/AAVMF_VARS.fd', BREW + 'edk2-arm-vars.fd']),
    'riscv64': (['/usr/share/qemu-efi-riscv64/RISCV_VIRT_CODE.fd', BREW + 'edk2-riscv-code.fd'], ['/usr/share/qemu-efi-riscv64/RISCV_VIRT_VARS.fd', BREW + 'edk2-riscv-vars.fd']),
}


class Fail(Exception):
    pass


class Vm:
    def __init__(self, arch, out, image=None, device='virtio-blk-pci', extra=()):  # image：用這個映像（virtio 磁碟）開機，不用 vvfat
        tree, arch = arch, arch.removeprefix('release-') # build/release-<架構>：出貨版
        self.sock_path, self.log, self.sock = f'{out}/{arch}.sock', b'', None
        esp, vars_fd = f'{out}/{arch}-esp', f'{out}/{arch}-vars.fd'
        shutil.rmtree(esp, ignore_errors=True)
        shutil.copytree(f'{ROOT}/build/{tree}/esp', esp)
        code, vars_ = (next((p for p in c if os.path.exists(p)), None) for c in FW[arch])
        if not code or not vars_:
            raise Fail('找不到 EDK2 韌體')
        shutil.copyfile(vars_, vars_fd)
        disk = f'format=raw,file=fat:rw:{esp}'
        if image:
            # 名稱固定（disk0、vd0）：測試中途用 QMP 換掉底下的檔案
            block = ['-blockdev', f'node-name=file0,driver=file,filename={image}', '-blockdev', 'node-name=disk0,driver=raw,file=file0', '-device', f'{device},id=vd0,drive=disk0,serial=ZETON-TEST,bootindex=0']
            a = {'x86_64': ['-machine', 'q35'], 'aarch64': ['-machine', 'virt,acpi=off,gic-version=3', '-cpu', 'cortex-a72', '-device', 'ramfb'],
                 'riscv64': ['-machine', 'virt,acpi=off,pflash0=fwc,pflash1=fwv', '-device', 'ramfb', '-blockdev', f'node-name=fwc,driver=file,filename={code},read-only=on',
                             '-blockdev', f'node-name=fwv,driver=file,filename={vars_fd}']}[arch] + block + list(extra)
        elif arch == 'x86_64':
            a = ['-machine', 'q35', '-drive', disk, *extra]
        elif arch == 'aarch64':
            a = ['-machine', 'virt,gic-version=3', '-cpu', 'cortex-a72', '-device', 'ramfb', '-drive', 'if=none,id=esp,' + disk, '-device', 'virtio-blk-pci,drive=esp']
        else:  # acpi=off：韌體的表格才有 UART，SBI 主控台不能交給 z-debugd
            a = ['-machine', 'virt,acpi=off,pflash0=fwc,pflash1=fwv', '-device', 'ramfb', '-drive', 'if=none,id=esp,' + disk, '-device', 'virtio-blk-pci,drive=esp',
                 '-blockdev', f'node-name=fwc,driver=file,filename={code},read-only=on', '-blockdev', f'node-name=fwv,driver=file,filename={vars_fd}']
        if arch != 'riscv64':
            a += ['-drive', f'if=pflash,format=raw,readonly=on,file={code}', '-drive', f'if=pflash,format=raw,file={vars_fd}']
        if os.path.exists(self.sock_path):
            os.unlink(self.sock_path)
        self.p = subprocess.Popen([f'qemu-system-{arch}', *a, '-m', '512M', '-display', 'none', '-monitor', 'none', '-net', 'none', '-no-reboot',
                                   '-chardev', f'socket,id=ser,path={self.sock_path},server=on,wait=off', '-serial', 'chardev:ser'], stderr=subprocess.DEVNULL)
        for _ in range(100):
            if os.path.exists(self.sock_path):
                break
            time.sleep(0.05)
        self.connect()

    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.connect(self.sock_path)

    def lend(self):
        """把序列埠借給 gdb：開一個自己的 socket，中間轉送。gdb 走了以後 z-debugd 印的字才不會漏掉"""
        path = self.sock_path + '.gdb'
        if os.path.exists(path):
            os.unlink(path)
        door = socket.socket(socket.AF_UNIX)
        door.bind(path)
        door.listen(1)
        self.packets = b''

        def relay():
            peer, _ = door.accept()
            door.close()
            while True:
                for r in select.select([peer, self.sock], [], [])[0]:
                    try:
                        d = r.recv(65536)
                    except ConnectionError:
                        d = b''
                    if r is peer:
                        if not d:
                            peer.close()
                            return
                        self.sock.sendall(d)
                    else:
                        self.packets += d
                        try:
                            peer.sendall(d)
                        except OSError:
                            pass
                        if self.keep:
                            self.log += d
        self.keep = False
        self.relay = threading.Thread(target=relay, daemon=True)
        self.relay.start()
        return path

    def take_back(self):
        self.relay.join(10)

    def read(self, seconds):
        end = time.time() + seconds
        while (left := end - time.time()) > 0:
            if select.select([self.sock], [], [], left)[0]:
                d = self.sock.recv(65536)
                if not d:
                    raise Fail('QEMU 不見了')
                self.log += d
                return True
        return False

    def wait(self, pattern, seconds=60, since=0):
        end = time.time() + seconds
        while True:
            m = re.search(pattern.encode(), self.log[since:])
            if m:
                return m
            if time.time() > end:
                raise Fail(f'等不到 {pattern!r}，最後看到：\n' + self.log[-1500:].decode(errors='replace'))
            self.read(0.5)

    def send(self, data):
        self.sock.sendall(data)

    def stop(self):
        self.p.kill()
        self.p.wait()


class Gdb:
    def __init__(self, arch, sock):
        exe = shutil.which('gdb-multiarch') or shutil.which('gdb')
        if not exe:
            raise Fail('沒有 gdb')
        self.p = subprocess.Popen([exe, '-q', '-nx', '-iex', 'set interactive-mode on', '-iex', 'set pagination off', '-iex', 'set confirm off', '-iex', 'set debuginfod enabled off', '-iex', 'set width 0',
                                   f'{ROOT}/build/{arch}/symbols/z-demo.elf'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
        self.all = b''
        self.until()
        self.cmd('set remotetimeout 10')
        self.cmd(f'target remote {sock}', want='Remote debugging using')

    def until(self, seconds=60):
        buf, end = b'', time.time() + seconds
        while not buf.endswith(b'(gdb) '):
            if time.time() > end:
                raise Fail(f'gdb 沒有回答：{buf.decode(errors="replace")[-800:]}')
            if select.select([self.p.stdout], [], [], 0.5)[0]:
                d = os.read(self.p.stdout.fileno(), 65536)
                if not d:
                    raise Fail('gdb 結束了：' + buf.decode(errors='replace')[-800:])
                buf += d
                self.all += d
        return buf[:-6].decode(errors='replace')

    def start(self, text):
        self.all += text.encode() + b'\n'
        self.p.stdin.write(text.encode() + b'\n')
        self.p.stdin.flush()

    def cmd(self, text, want=None, seconds=60):
        self.start(text)
        out = self.until(seconds)
        if want and not re.search(want, out):
            raise Fail(f'gdb「{text}」應該有 {want!r}，實際：\n{out}')
        return out

    def interrupt(self, seconds=20):
        os.kill(self.p.pid, signal.SIGINT)
        return self.until(seconds)

    def close(self, kill=False):
        if kill:
            self.p.kill()  # 沒有說再見
        else:
            self.p.stdin.close()
        self.p.wait()


def run(arch, out, quick):
    vm, g = Vm(arch, out), None
    try:
        vm.wait(r'\[z-init\] (all ok|FAILED)', 120)
        if b'\nnot ok' in vm.log:
            raise Fail('z-init 的自我檢查沒過')

        def attach():
            at = len(vm.log)
            vm.send(b'gdb z-demo\r')
            vm.wait(r'gdb: connect now', 10, at)
            while vm.read(0.5):
                pass
            return Gdb(arch, vm.lend())

        def back(note):  # 回到文字模式：z-shell 又收得到字了
            vm.take_back()
            at = len(vm.log)
            while vm.read(1):
                pass
            vm.send(b'state z-demo\r')
            vm.wait(r'z-demo：\w+，在 ', 10, at)
            print(f'  {note}')

        def post(event):  # 請停著的 z-demo 自己送一個事件給自己
            g.cmd(f'set var {{char[{len(event) + 1}]}}&g_names[40] = "{event}"')
            g.cmd('call (void)zt::post(&g_names[40][0])')

        g = attach()
        g.cmd('monitor state', 'z-demo: state idle')
        g.cmd('break demo::work', r'Breakpoint 1 at .*demo\.cpp, line \d+')
        post('work')
        g.cmd('continue', r'Breakpoint 1, demo::work \(this=.*demo\.cpp:\d+')
        g.cmd('set $me = this')
        entered = lambda: int(re.search(r'= (\d+)', g.cmd('print $me->entered'))[1])
        was = entered()
        line = int(re.search(r'Line (\d+)', g.cmd('info line'))[1])
        pc = g.cmd('print/x $pc')
        g.cmd('stepi')
        if g.cmd('print/x $pc') == pc:
            raise Fail('stepi 沒有前進')
        for _ in range(12):
            g.cmd('next')
            if 'zt_call_work' in g.cmd('frame') or entered() != was:
                break
        now = entered()
        if now != was + 1:
            raise Fail(f'單步走過 demo::work，entered 應該從 {was} 變 {was + 1}，是 {now}')
        g.cmd('backtrace', r'on_enter|each_action|zt_call')
        g.cmd('monitor state', 'z-demo: state work, event work')
        g.cmd('delete')
        g.start('continue')
        time.sleep(1)
        out_ = g.interrupt()
        if 'SIGINT' not in out_:
            raise Fail('Ctrl-C 沒有停住：' + out_)
        print(f'  停在 demo.cpp 第 {line} 行、單步、讀變數、Ctrl-C')

        # 日誌超過一個環（32 KB），而且開著一分鐘：連線不能斷，z-debugd 不能被當成卡住
        g.cmd('set $i = 0')
        g.cmd('set var {char[140]}&g_names[41] = "' + 'z' * 139 + '"')
        g.start('while $i < 260')
        g.start('call (void)zt::log(&g_names[41][0])')
        g.start('set $i = $i + 1')
        g.start('end')
        g.until(200)
        if g.cmd('print $i').find('260') < 0:
            raise Fail('印日誌的迴圈沒跑完')
        if not quick:
            time.sleep(60)
        g.cmd('monitor state', 'z-demo: state work')
        vm.keep = True
        g.cmd('detach', 'detached')
        g.close()
        back('日誌超過一個環' + ('' if quick else '、開著一分鐘') + '，連線沒斷；離開後補印')
        vm.wait(r'\[z-debugd\] \d+ characters of the log were lost', 5)
        if b'z-debugd fault' in vm.log[vm.log.rindex(b'all ok'):]:
            raise Fail('z-debugd 被重啟了')

        # 故障：gdb 看得到停在哪裡；離開後照常重啟
        g = attach()
        post('back')
        g.start('continue')
        time.sleep(0.5)
        g.interrupt()
        post('crash')
        g.cmd('continue', r'SIGSEGV[\s\S]*demo::crash')
        g.cmd('kill')
        g.close()
        back('故障停在 demo::crash；gdb 說不要了，服務重啟')

        # gdb 沒說再見就不見了：停著、跑著各一次
        for running in (False, True):
            g = attach()
            g.cmd('monitor state', 'z-demo: state idle')
            if running:
                g.start('continue')
                time.sleep(0.5)
            g.close(kill=True)
            vm.take_back()
            if running:
                vm.send(b'\x03')
                time.sleep(0.5)
            for _ in range(3):
                vm.send(b'\x03')
                time.sleep(0.1)
            back('gdb 直接關掉（' + ('跑著' if running else '停著') + '），連按 Ctrl-C 回到文字模式')

        g = attach()  # 還接得上，z-demo 沒有停在半路
        post('work')
        g.start('continue')
        time.sleep(0.5)
        g.interrupt()
        g.cmd('monitor state', 'z-demo: state work')
        g.cmd('detach')
        g.close()
        back('再接一次，照常')
        return True
    except Fail as e:
        print(f'失敗 {arch}：{e}')
        if g:
            print('---- gdb ----\n' + g.all.decode(errors='replace')[-3000:])
        return False
    finally:
        if g and g.p.poll() is None:
            g.p.kill()
        vm.stop()
        with open(f'{out}/{arch}.log', 'wb') as f:
            f.write(vm.log)


if __name__ == '__main__':
    names = [a for a in sys.argv[1:] if not a.startswith('-')] or list(FW)
    out = f'{ROOT}/build/gdb-test'
    os.makedirs(out, exist_ok=True)
    bad = 0
    for arch in names:
        print(f'{arch}：')
        t = time.time()
        ok = run(arch, out, '--quick' in sys.argv)
        bad += not ok
        print(('通過' if ok else '失敗') + f' {arch}（{time.time() - t:.0f} 秒）')
    sys.exit(bad != 0)
