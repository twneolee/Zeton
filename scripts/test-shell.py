#!/usr/bin/env python3
"""從序列埠用 z-shell（階段二 §7、§13 的 P4）
  scripts/test-shell.py [架構…] [--quick] [--release]     --quick：gdb 只進出 5 次
需要：build/<架構>/ 已經建好、QEMU、EDK2 韌體
"""
import importlib.util, os, re, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location('test_gdb', f'{ROOT}/scripts/test-gdb.py')
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
Fail = base.Fail
SERVICES = ['z-debugd', 'z-devd', 'z-blkd', 'z-fsd', 'z-gfx', 'z-chart', 'z-inputd', 'z-shell', 'z-taiji', 'z-yang', 'z-yin', 'z-demo', 'z-echo', 'z-old', 'z-peer']


def screen(raw):  # 終端機上看到的樣子：\r 加 ESC[K 是把那一行清掉
    return re.sub(r'[^\n]*\r\x1b\[K', '', raw.decode(errors='replace')).replace('\r', '')


def run(arch, out, quick, release):
    vm = base.Vm(('release-' if release else '') + arch, out)
    try:
        vm.wait(r'\[z-init\] (all ok|FAILED)', 120)
        if b'not ok' in vm.log:
            raise Fail('z-init 的自我檢查沒過')
        vm.wait(r'zeton> $', 10)

        def cmd(line, want=None, seconds=10, refuse=None, prompt=True):
            at = len(vm.log)
            vm.send(line.encode() + b'\r')
            if want:
                vm.wait(want, seconds, at)
            if prompt:
                end = time.time() + seconds
                while not re.search(r'zeton> $', screen(vm.log[at:])) or screen(vm.log[at:]).count('zeton> ') < 2:
                    if time.time() > end:
                        raise Fail(f'「{line}」以後沒有回到提示字：\n' + screen(vm.log[at:])[-1500:])
                    vm.read(0.2)
            got = screen(vm.log[at:])
            if refuse and re.search(refuse, got):
                raise Fail(f'「{line}」不該有 {refuse!r}：\n{got}')
            return got

        def quiet(seconds=0.6):
            while vm.read(seconds):
                pass

        def row(name):  # ps 的一列
            return re.search(rf'^{name} +\d+ +(\w+) +(\d+) +(\d+) +(\d+)K +(\S+)', cmd('ps'), re.M)

        got = cmd('ps')
        for s in SERVICES:
            if not re.search(rf'^{s} +\d+ +\w+ +\d+ +\d+ +\d+K ', got, re.M):
                raise Fail(f'ps 沒有 {s}：\n{got}')
        got = cmd('help', r'restart <服務>')
        if not got.index('看現在怎樣') < got.index('出問題的時候') < got.index('測試'):
            raise Fail(f'help 沒有分類：\n{got}')
        # 找到的裝置：x86 有 PCI；ARM 這裡只給 ACPI，本來就找不到；RISC-V 給的是 DTB
        cmd('dev', r'PCI 00:00\.0 +pci:8086:' if arch.endswith('x86_64') else r'沒有找到裝置' if arch.endswith('aarch64') else r'virtio:2 ')
        cmd('help restart', r'例如：zeton> restart z-gfx')
        # 打錯的命令：提示最像的，不替人執行
        for typo, right in (('resart z-demo', 'restart'), ('sned', 'send'), ('PS', 'ps'), ('hlep', 'help'), ('stat z-demo', 'state'), ('help kil', 'kill')):
            if f'是不是要 {right}？' not in cmd(typo):
                raise Fail(f'{typo} 沒有提示 {right}')
        cmd('state z-dmeo', r'沒有叫「z-dmeo」的服務，是不是要 z-demo？')
        cmd('state demo', r'是不是要 z-demo？')
        cmd('state z-demo', r'z-demo：running，在 idle')
        cmd('state z-taiji', r'> yang_monitors|> yin_monitors')
        cmd('fly z-demo', r'沒有「fly」這個命令。打 help')
        cmd('state', r'state 後面要說要看哪一支服務。例如：state z-gfx')
        cmd('ps now', r'ps 後面不用再打別的')
        cmd('state z-nobody', r'沒有叫「z-nobody」的服務。打 ps')
        cmd('restart z-echo', r'要由別的服務叫起來')
        cmd('')
        got = cmd('sttate\x7f\x7f\x7f\x7f\x7fps')  # 退格
        if 'z-shell' in got and 'unknown' in got:
            raise Fail('退格沒有作用')
        # 中文打得進去；退格一次一個字，不會剩半個；方向鍵不會變成怪字；不成字的 byte 不要
        cmd('看看 z-demo 怎麼了', r'沒有「看看」這個命令')
        at = len(vm.log)
        vm.send('ps中文字'.encode() + b'\x7f\x7f\x7f\x1b[A\x1b[1;5D\x1bOP\xe4\xb8\xff\xc0')
        quiet()
        if not screen(vm.log[at:]).endswith('zeton> ps'):
            raise Fail(f'中文退格以後不對：{screen(vm.log[at:])!r}')
        cmd('', r'z-debugd +1 +running')
        at = len(vm.log)
        vm.send('中'.encode() * 60)  # 一行放得下就好，不能折行
        quiet()
        long = screen(vm.log[at:])
        vm.send(b'\x15')  # Ctrl+U 整行清掉
        quiet()
        if not long.endswith('zeton> ' + '中' * 35) or not screen(vm.log[at:]).endswith('zeton> '):
            raise Fail(f'太長的一行，或 Ctrl+U 清不掉：{long!r}')
        cmd('state 中文', r'沒有叫「中文」的服務')
        print('  打錯提示最像的、中文、退格')
        if release:
            for c in ('kill z-demo', 'send z-demo ping', 'gdb z-demo'):
                cmd(c, r'只有開發版才有')
            cmd('restart z-demo', r'做完了，現在是第')
            print('  出貨版：kill、send、gdb 都拒絕，其他照常')
            return True
        cmd('send z-demo ping', r'\[z-demo\] pong')
        cmd('send z-demo done', r'不能當 event 送')
        print('  ps、state、send、help、打錯的命令')

        was = int(row('z-demo')[3])
        cmd('kill z-demo', r'弄當掉 z-demo')
        vm.wait(r'z-demo fault: page fault exec 0x8', 5)
        quiet()
        if int(row('z-demo')[3]) != was + 1:
            raise Fail('kill 以後重啟次數沒有加一')
        cmd('restart z-demo', r'重新啟動 z-demo：做完了，現在是第 \d+ 代')
        for _ in range(4):
            cmd('kill z-demo', r'弄當掉 z-demo')
            quiet()
        if row('z-demo')[1] != 'gave_up':
            raise Fail('當掉四次應該放棄')
        cmd('restart z-demo', r'重新啟動 z-demo：做完了')
        if row('z-demo')[1] != 'running':
            raise Fail('restart 應該救得回來')
        print('  kill、restart，救回放棄的服務')

        at = len(vm.log)
        cmd('log', r'z-demo fault', prompt=False)
        time.sleep(1)
        vm.send(b'ps\r')  # 正在印日誌：先打的留著
        time.sleep(0.5)
        since = len(vm.log)
        vm.send(b'\x03')
        vm.wait(r'zeton> $', 3, since)
        cmd('state z-demo', r'z-demo：running')
        print('  log 按 Ctrl+C 停得下來')

        # 打到一半時日誌一直印：命令不能被切斷，日誌每一行也要完整
        for _ in range(5):
            at = len(vm.log)
            vm.send(b'kill z-peer\r')
            for c in b'state z-de':
                vm.send(bytes([c]))
                vm.read(0.05)
            quiet(0.8)
            if not screen(vm.log[at:]).endswith('zeton> state z-de'):
                raise Fail('日誌印完以後，打到一半的字沒有畫回來：\n' + screen(vm.log[at:])[-800:])
            cmd('mo', r'z-demo：running')
            cmd('restart z-peer', r'做完了，現在是第')
            text = screen(vm.log[at:])
            for line in text.split('\n')[1:-1]:
                if re.search(r'.\[z-\w+\]|.zeton> ', line):
                    raise Fail(f'日誌和打的字混在同一行：{line!r}')
            if 'z-peer fault: page fault exec 0x8' not in text:
                raise Fail('少了日誌')
        print('  日誌一直印時打字不會被切斷')

        # 危險的命令要先問
        gen = lambda s: int(re.search(rf'{s}：.*第 (\d+) 代', cmd(f'state {s}'))[1])
        for answer in ('no', '', '\x03'):
            g = gen('z-shell')
            cmd('kill z-shell', r'要做的話打 yes> ', prompt=False)
            at = len(vm.log)
            vm.send(answer.encode() + (b'' if answer == '\x03' else b'\r'))
            vm.wait(r'什麼都沒做[\s\S]*zeton> ', 5, at)
            quiet()
            if gen('z-shell') != g:
                raise Fail(f'回答 {answer!r} 還是做了')
        print('  kill z-shell 先問；不是 yes 就不做')

        def dies(line, sign):  # 同意以後終端機會斷一下，之後還能下命令
            cmd(line, r'要做的話打 yes> ', prompt=False)
            at = len(vm.log)
            vm.send(b'yes\r')
            vm.wait(sign, 10, at)
            vm.wait(r'zeton> $', 15, at)
            quiet()
            cmd('state z-demo', r'z-demo：running')

        dies('kill z-shell', r'z-shell fault: page fault exec 0x8')
        dies('kill z-debugd', r'z-debugd fault: page fault exec 0x8')
        dies('kill z-init', r'#\d takeover\.reclaim[\s\S]*primary\.supervise')
        dies('restart z-shell', r'zeton> ')  # 工作做到一半，問結果的那支自己被重啟
        dies('restart z-debugd', r'')
        if b'jobs' in vm.log[-3000:] or re.search(r'^工作 \d+', cmd('ps'), re.M):
            raise Fail('還有工作沒做完')
        print('  弄死 z-shell、z-debugd、主 z-init，重啟 z-shell、z-debugd：之後都能再下命令')

        for i in range(5 if quick else 100):
            cmd('gdb z-demo', r'gdb: connect now', prompt=False)
            quiet(0.1)
            at = len(vm.log)
            vm.send(b'+$D#44')
            vm.wait(r'\$OK#9a', 10, at)
            vm.send(b'+')
            vm.wait(r'zeton> $', 10, at)
        cmd('gdb z-debugd', r'看不了自己')
        if row('z-demo')[1] != 'running':
            raise Fail('gdb 進出以後 z-demo 沒有在跑')
        print(f'  gdb 進出 {5 if quick else 100} 次，z-shell 都回來')
        if b'z-shell fault' in vm.log[vm.log.rindex(b'gdb: connect now'):]:
            raise Fail('z-shell 當掉過')
        return True
    except Fail as e:
        print(f'失敗 {arch}：{e}')
        return False
    finally:
        vm.stop()
        with open(f'{out}/{arch}.log', 'wb') as f:
            f.write(vm.log)


if __name__ == '__main__':
    names = [a for a in sys.argv[1:] if not a.startswith('-')] or list(base.FW)
    out = f'{ROOT}/build/shell-test'
    os.makedirs(out, exist_ok=True)
    bad = 0
    for arch in names:
        print(f'{arch}：')
        t = time.time()
        ok = run(arch, out, '--quick' in sys.argv, '--release' in sys.argv)
        bad += not ok
        print(('通過' if ok else '失敗') + f' {arch}（{time.time() - t:.0f} 秒）')
    sys.exit(bad != 0)
