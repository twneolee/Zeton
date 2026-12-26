#!/usr/bin/env python3
"""磁碟和檔案系統（階段二 §13 的 P5）：用真的 GPT＋FAT32 映像從 virtio 磁碟開機
  scripts/test-disk.py [架構…] [--quick] [--release]     --quick：只測一種傳輸
每種傳輸：找得到、掛得上、ls／cat／find 對；讀的時候重設磁碟、弄死 z-blkd、z-fsd，內容還是對；換成另一顆磁碟，舊的檔案關掉、舊的寫入寫不進去
需要：build/<架構>/ 已經建好、QEMU、EDK2 韌體、node
"""
import binascii, importlib.util, json, os, re, shutil, socket, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location('test_gdb', f'{ROOT}/scripts/test-gdb.py')
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
Fail = base.Fail
PCI, MMIO = 'virtio-blk-pci', 'virtio-blk-device'
KINDS = { # 傳輸 → (名稱, 裝置, 另外的參數)
    'x86_64': [('PCI 新版', PCI, []), ('PCI 舊版', PCI + ',disable-modern=on,disable-legacy=off', []), ('PCI 沒有 MSI-X（輪詢）', PCI + ',vectors=0', [])],
    'aarch64': [('PCI 新版', PCI, []), ('MMIO 舊版', MMIO, []), ('MMIO 新版', MMIO, ['-global', 'virtio-mmio.force-legacy=false'])],
    'riscv64': [('MMIO 新版', MMIO, ['-global', 'virtio-mmio.force-legacy=false']), ('MMIO 舊版', MMIO, []), ('PCI 新版', PCI, [])],
}


def image(esp, path, data, guid=None):
    with open(f'{esp}/test.bin', 'wb') as f:
        f.write(data)
    subprocess.run(['node', f'{ROOT}/tools/mkdisk/mkdisk.mjs', '--esp', esp, '-o', path, '--size', '64'], check=True, stdout=subprocess.DEVNULL)
    if guid:  # 換一顆：磁碟的 GUID 不一樣，兩份表頭的 CRC 都要重算
        b = bytearray(open(path, 'rb').read())
        for at in (512, len(b) - 512):
            b[at + 56:at + 72] = guid
            b[at + 16:at + 20] = bytes(4)
            b[at + 16:at + 20] = binascii.crc32(b[at:at + 92]).to_bytes(4, 'little')
        open(path, 'wb').write(b)


class Qmp:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(path)
        self.f = self.s.makefile('rw')
        self.f.readline()
        self('qmp_capabilities')

    def __call__(self, cmd, **args):
        self.f.write(json.dumps({'execute': cmd, 'arguments': args}) + '\n')
        self.f.flush()
        while True:
            r = json.loads(self.f.readline())
            if 'error' in r:
                raise Fail(f'QMP {cmd}：{r["error"]["desc"]}')
            if 'return' in r:
                return


def run(arch, out, kind, release):
    name, device, extra = kind
    tree = ('release-' if release else '') + arch
    esp = f'{out}/{arch}-files'
    shutil.rmtree(esp, ignore_errors=True)
    shutil.copytree(f'{ROOT}/build/{tree}/esp', esp)
    data = os.urandom(3_000_123)
    crc = f'{binascii.crc32(data):08x}'
    image(esp, f'{out}/a.img', data)
    image(esp, f'{out}/b.img', os.urandom(1_000_000), b'ANOTHER-DISK-GUI')
    qmp = f'{out}/qmp'
    if os.path.exists(qmp):
        os.unlink(qmp)
    vm = base.Vm(tree, out, image=f'{out}/a.img', device=device, extra=[*extra, '-qmp', f'unix:{qmp},server=on,wait=off'])
    try:
        vm.wait(r'\[z-init\] (all ok|FAILED)', 120)
        if b'not ok' in vm.log:
            raise Fail('z-init 的自我檢查沒過')
        vm.wait(r'/boot is mounted, read only: EFI System', 5, 0)

        def cmd(line, want, seconds=15, prompt=True):
            at = len(vm.log)
            vm.send(line.encode() + b'\r')
            vm.wait(want, seconds, at)
            if prompt:
                vm.wait(r'zeton> $', seconds, at + len(line))
            return vm.log[at:].decode(errors='replace').replace('\r', '')

        cmd('dev', r'virtio:2')
        cmd('ls', r'資料夾  boot/')
        cmd('ls /boot/Zeton', r'services\.xml')
        cmd('ls /boot', r'2930 KB  test\.bin')
        cmd('ls /boot/nothing', r'沒有這個檔案或資料夾')
        cmd('cat /boot/test.bin', r'這不是文字檔|\?')
        vm.send(b'\x03')
        vm.wait(r'zeton> $', 10)
        got = cmd('cat /boot/Zeton/services.xml', r'</services>')
        want = open(f'{esp}/Zeton/services.xml', encoding='utf-8').read().split('\n')
        missing = [x for x in want if x not in got]
        if missing:
            raise Fail(f'cat 印的和檔案不一樣，少了：{missing[:3]}')
        cmd('cat /boot', r'這是資料夾')
        cmd('find Services.XML', r'/boot/Zeton/services\.xml[\s\S]*找到 1 個')
        cmd('find 2026-01-01', r'找到 \d\d')
        cmd('find nothing-like-this', r'沒有找到。看過 \d+ 個檔案')
        if release:
            return True

        def passes():
            return [m.decode() for m in re.findall(rb'file\.check pass \d+ crc=(\w{8})', vm.log)]

        def more(n, what, seconds=40):
            end = time.time() + seconds
            had = len(passes())
            while len(passes()) < had + n:
                if b'file.check cannot' in vm.log or time.time() > end:
                    raise Fail(f'{what}：讀不下去\n' + vm.log[-1500:].decode(errors='replace'))
                vm.read(0.3)
            if set(passes()) != {crc}:
                raise Fail(f'{what}：讀到的內容不對：{set(passes())}，應該是 {crc}')

        cmd('send z-demo file.check', r'送出去了')
        more(2, '平常')
        at = len(vm.log)
        for _ in range(3): # 開著的檔案不斷：同一次開檔一直讀
            cmd('send z-blkd device.error', r'送出去了')
            more(1, '重設磁碟')
        cmd('kill z-blkd', r'弄當掉 z-blkd')
        vm.wait(r'z-blkd fault', 5, at)
        more(2, '弄死 z-blkd')
        cmd('restart z-devd', r'做完了')  # 重找一次，不會動到正在用的磁碟
        more(1, '重找裝置')
        cmd('send z-demo file.stop', r'送出去了')

        # 換一顆：舊的檔案不能再用，舊的寫入不會寫到新的那顆
        cmd('send z-demo file.check', r'送出去了')
        more(1, '重開')
        cmd('send z-demo file.stop', r'送出去了')
        cmd('send z-demo disk.write', r'送出去了')
        time.sleep(1)
        cmd('send z-blkd device.error', r'disk\.write refused after [1-9]\d* code=0000000[1]')
        q = Qmp(qmp)
        q('stop')
        q('blockdev-add', driver='file', filename=f'{out}/b.img', **{'node-name': 'file1'})
        q('blockdev-reopen', options=[{'driver': 'raw', 'node-name': 'disk0', 'file': 'file1'}])
        before = open(f'{out}/b.img', 'rb').read()
        q('cont')
        cmd('restart z-blkd', r'this is another disk, files on the old one are closed[\s\S]*/boot is mounted')
        cmd('send z-demo disk.stale', r'disk\.write refused after 0 code=00000001')
        cmd('ls /boot', r'977 KB  test\.bin')
        if open(f'{out}/b.img', 'rb').read() != before:
            raise Fail('換上去的磁碟被寫過')
        a = open(f'{out}/a.img', 'rb').read()
        if a[-40 * 512:-39 * 512] != bytes(0xA5 ^ i & 0xFF for i in range(512)):
            raise Fail('寫進舊磁碟的不見了')

        # 一直壞：放棄、說清楚，重新啟動就好
        for _ in range(4):
            cmd('send z-blkd device.error', r'送出去了')
            time.sleep(0.3)
        cmd('state z-blkd', r'在 broken')
        cmd('ls', r'沒有掛載的磁碟')
        cmd('restart z-blkd', r'/boot is mounted')
        cmd('kill z-fsd', r'弄當掉 z-fsd')
        time.sleep(1)
        cmd('ls /boot', r'test\.bin')
        if b'z-fsd fault' in vm.log[:at]:
            raise Fail('z-fsd 自己當掉過')
        return True
    except Fail as e:
        print(f'失敗 {arch} {name}：{e}')
        print(vm.log[-1500:].decode(errors='replace'))
        return False
    finally:
        vm.p.kill()
        vm.p.wait()


def main():
    archs = [a for a in sys.argv[1:] if not a.startswith('-')] or list(KINDS)
    release, quick = '--release' in sys.argv, '--quick' in sys.argv
    out = f'{ROOT}/build/disk-test' + ('-release' if release else '')
    os.makedirs(out, exist_ok=True)
    good = True
    for arch in archs:
        for kind in KINDS[arch][:1 if quick else None]:
            t = time.time()
            ok = run(arch, out, kind, release)
            good &= ok
            print(f'  {arch} {kind[0]}：{"通過" if ok else "失敗"}（{time.time() - t:.0f} 秒）', flush=True)
    sys.exit(0 if good else 1)


main()
