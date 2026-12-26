#!/usr/bin/env python3
"""磁碟和檔案系統（階段二 §13 的 P5）：用真的 GPT＋FAT32 映像從 virtio 磁碟開機
  scripts/test-disk.py [架構…] [--quick] [--update] [--release]     --quick：只測一種傳輸；--update：只測換版
每種傳輸：找得到、掛得上、ls／cat／find 對；讀的時候重設磁碟、弄死 z-blkd、z-fsd，內容還是對；換成另一顆磁碟，舊的檔案關掉、舊的寫入寫不進去
需要：build/<架構>/ 已經建好、QEMU、EDK2 韌體、node
"""
import binascii, importlib.util, json, os, re, shutil, socket, struct, subprocess, sys, time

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


def variant(arch, name, version=None, trap=None, entry=False):
    """一支服務的另一版：改版本字串；trap = 某個 class::state 一進去就當掉；entry = 一啟動就當掉（永遠不會準備好）"""
    b = bytearray(open(f'{ROOT}/build/{arch}/services/{name}.elf', 'rb').read())
    phoff, phnum = struct.unpack_from('<Q', b, 32)[0], struct.unpack_from('<H', b, 56)[0]
    where = lambda va: next(o + va - v for t, _, o, v, _, n in (struct.unpack_from('<IIQQQQ', b, phoff + 56 * i) for i in range(phnum)) if t == 1 and v <= va < v + n)
    bad = {'x86_64': b'\x0f\x0b', 'aarch64': bytes(4), 'riscv64': bytes(4)}[arch]
    if entry:
        at = where(struct.unpack_from('<Q', b, 24)[0])
        b[at:at + len(bad)] = bad
    if trap:
        s = open(f'{ROOT}/build/{arch}/symbols/{name}.elf', 'rb').read()
        shoff, n = struct.unpack_from('<Q', s, 40)[0], struct.unpack_from('<H', s, 60)[0]
        heads = [struct.unpack_from('<IIQQQQIIQQ', s, shoff + 64 * i) for i in range(n)]
        table = next(h for h in heads if h[1] == 2)
        names = heads[table[6]][4]
        found = []
        for at in range(table[4], table[4] + table[5], 24):
            st, _, _, _, value, _ = struct.unpack_from('<IBBHQQ', s, at)
            label = s[names + st:s.index(b'\0', names + st)].decode()
            if re.match(trap, label):
                found.append(value)
        if not found:
            raise Fail(f'{name} 裡找不到 {trap}')
        for v in found:
            b[where(v):where(v) + len(bad)] = bad
    if version:
        at = b.index(name.encode() + b'\0', b.index(b'\0' + name.encode() + b'\0') - 32)  # .zeton.service：名稱 32 bytes，後面是版本 16 bytes
        for m in re.finditer(name.encode() + b'\0+', bytes(b)):
            if re.match(rb'\d+\.\d+', b[m.start() + 32:m.start() + 40]):
                b[m.start() + 32:m.start() + 48] = version.encode().ljust(16, b'\0')
    return bytes(b)


def update(arch, out):  # 服務換版（§4.4）、從磁碟換狀態圖
    esp = f'{out}/{arch}-files'
    shutil.rmtree(esp, ignore_errors=True)
    shutil.copytree(f'{ROOT}/build/{arch}/esp', esp)
    os.makedirs(f'{esp}/new')
    write = lambda n, d: open(f'{esp}/new/{n}', 'wb').write(d)
    write('good.elf', variant(arch, 'z-gfx', '9.9'))
    write('crash.elf', variant(arch, 'z-gfx', '6.6', r'_ZN3gfx(11framebuffer|8headless|7showing)Ev'))
    write('dead.elf', variant(arch, 'z-gfx', '6.7', entry=True))
    write('cut.elf', variant(arch, 'z-gfx')[:30000])
    for n in ('z-fsd', 'z-blkd', 'z-shell'):
        write(f'{n}.elf', variant(arch, n, '9.8'))
    chart = open(f'{ROOT}/services/gfx/z-gfx.scxml', encoding='utf-8').read()
    log = '<onentry><log label="chart from the disk"/></onentry>'  # 有畫面的到 framebuffer，沒有的到 headless
    write('chart.scxml', chart.replace('<state id="framebuffer">', '<state id="framebuffer">' + log).replace('<state id="headless"/>', f'<state id="headless">{log}</state>').encode())
    write('bad.scxml', chart.replace('id="claiming"', 'id="other"').encode())
    image(esp, f'{out}/u.img', b'x' * 1000)
    vm = base.Vm(arch, out, image=f'{out}/u.img', device=KINDS[arch][0][1], extra=KINDS[arch][0][2])
    try:
        vm.wait(r'\[z-init\] (all ok|FAILED)', 120)
        vm.wait(r'/boot is mounted', 5, 0)
        vm.wait(r'zeton> $', 5)

        def cmd(line, want, seconds=15, prompt=True):
            at = len(vm.log)
            vm.send(line.encode() + b'\r')
            vm.wait(want, seconds, at)
            if prompt:
                vm.wait(r'zeton> $', seconds, at + len(line))
            return vm.log[at:].decode(errors='replace').replace('\r', '')

        def restarts():
            got = cmd('ps', r'z-peer ')
            return {m[0]: int(m[1]) for m in re.findall(r'^(z-\S+) +\d+ +\w+ +\d+ +(\d+) ', got, re.M)}

        def swap(line, version):
            cmd(line, r'要做的話打 yes> ', prompt=False)
            if version and f'→ {version}）' not in vm.log[-600:].decode(errors='replace'):
                raise Fail(f'{line} 沒有說新的版本')
            at = len(vm.log)
            vm.send(b'yes\r')
            return at

        for line, want in (('update z-gfx /boot/Zeton/services/z-demo.elf', '別支服務的檔案'), ('update z-gfx /boot/new/cut.elf', '這個檔案不能用'), ('update z-gfx /boot/new/none.elf', '沒有這個檔案'),
                           ('update z-gfy', '是不是要 z-gfx'), ('rollback z-gfx', '沒有上一版'), ('reload z-gfx /boot/new/bad.scxml', '這張圖不能用'), ('reload z-gfx', '沒有這個檔案')):
            cmd(line, want)
        cmd('update z-gfx /boot/new/good.elf', r'要做的話打 yes> ', prompt=False)
        vm.send(b'no\r')
        vm.wait(r'什麼都沒做', 5)
        vm.wait(r'zeton> $', 5)
        cmd('reload z-gfx /boot/new/chart.scxml', r'換好了，用新的圖')
        vm.wait(r'\[z-gfx\] chart from the disk', 5, 0)
        before = restarts()

        at = swap('update z-gfx /boot/new/dead.elf', '6.7')
        vm.wait(r'新版不能用，已經退回原來的', 15, at)
        at = swap('update z-gfx /boot/new/crash.elf', '6.6')
        vm.wait(r'換好了，現在是版本 6\.6|已經退回原來的', 15, at)
        vm.wait(r'update: z-gfx: back to the previous version', 15, at)
        n = len(re.findall(rb'z-gfx fault: illegal instruction', vm.log[at:]))
        if n != 3:
            raise Fail(f'當掉 {n} 次才退回，應該是 3 次')
        time.sleep(1)
        vm.wait(r'zeton> $', 5)
        cmd('state z-gfx', r'z-gfx：running')
        at = swap('update z-gfx /boot/new/good.elf', '9.9')
        vm.wait(r'換好了，現在是版本 9\.9[\s\S]*重開機就回到磁碟上的版本', 15, at)
        vm.wait(r'update: z-gfx: 30 s passed, keeping the new version', 45, at)
        # 換人接手以後還是新版；再退回去
        cmd('kill z-init', r'要做的話打 yes> ', prompt=False)
        at = len(vm.log)
        vm.send(b'yes\r')
        vm.wait(r'primary\.supervise', 10, at)
        vm.wait(r'zeton> $', 10, at)
        cmd('kill z-gfx', r'弄當掉 z-gfx')
        time.sleep(0.5)
        cmd('rollback z-gfx', r'做完了')
        cmd('rollback z-gfx', r'沒有上一版')
        after = restarts()
        for s in before:
            if s != 'z-gfx' and after[s] != before[s]:
                raise Fail(f'{s} 的重啟次數變了：{before[s]} → {after[s]}')
        # 讀檔用的那幾支、下命令的這一支自己也換得了；試用到一半 z-init 死掉，接著試
        time.sleep(1)
        for s in ('z-blkd', 'z-fsd', 'z-shell'):
            at = swap(f'update {s} /boot/new/{s}.elf', '9.8')
            vm.wait(r'換好了，現在是版本 9\.8' if s != 'z-shell' else r'update: z-shell: trying the new version', 15, at)
            vm.wait(r'zeton> $', 15, at + 10)
            cmd('ls /boot', r'new/')
            if s == 'z-fsd':
                cmd('kill z-init', r'要做的話打 yes> ', prompt=False)
                vm.send(b'yes\r')
            vm.wait(rf'update: {s}: 30 s passed', 70, at)
            time.sleep(0.5)
        if b'z-fsd fault' in vm.log or b'z-blkd fault' in vm.log:
            raise Fail('z-fsd、z-blkd 當掉過')
        return True
    except Fail as e:
        print(f'失敗 {arch} 換版：{e}')
        print(vm.log[-2500:].decode(errors='replace'))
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
        for kind in KINDS[arch][:0 if '--update' in sys.argv else 1 if quick else None]:
            t = time.time()
            ok = run(arch, out, kind, release)
            good &= ok
            print(f'  {arch} {kind[0]}：{"通過" if ok else "失敗"}（{time.time() - t:.0f} 秒）', flush=True)
        if not release:
            t = time.time()
            ok = update(arch, out)
            good &= ok
            print(f'  {arch} 換版：{"通過" if ok else "失敗"}（{time.time() - t:.0f} 秒）', flush=True)
    sys.exit(0 if good else 1)


main()
