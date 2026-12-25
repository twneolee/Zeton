#!/usr/bin/env python3
# test-qemu.sh 的 x86_64-usblog 用：照 MacBook Air 2014 的韌體做一次，再按 B 看平常的開機
#   test-usblog.py <放 mon、gdb 兩個 socket 的目錄> <序列埠日誌> <秒>
# 1. 日誌開始分頁顯示時，把 logbox 最前面 4 bytes 寫成 0xA5A5A5A5：重開機後 loader 還是要認得
# 2. 存好日誌以後按 B：這次不收日誌，看板由 z-gfx 畫（截圖 board.ppm），不會自己重開
import socket, sys, time
D, LOG, LIMIT = sys.argv[1], sys.argv[2], time.time() + int(sys.argv[3])
BOX = 0x10000000


def text():
    try: return open(LOG, 'rb').read().decode('latin1')
    except FileNotFoundError: return ''


def wait(ok, what):
    while not ok():
        if time.time() > LIMIT: sys.exit('等不到：' + what)
        time.sleep(0.2)


def connect(name):
    s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(D + '/' + name); return s


wait(lambda: 'showing the whole log' in text(), '分頁顯示')
time.sleep(1)
g = connect('gdb')
def gdb(cmd, answer=True):
    g.sendall(b'$%s#%02x' % (cmd, sum(cmd) & 255))
    got = b''
    while answer and b'#' not in got: got += g.recv(4096)
    if answer: g.sendall(b'+')
    return got
gdb(b'Qqemu.PhyMemMode:1')
if b'OK' not in gdb(b'M%x,4:a5a5a5a5' % BOX): sys.exit('寫不進 RAM')
if b'a5a5a5a547424f58' not in gdb(b'm%x,8' % BOX): sys.exit('logbox 不在那裡')
gdb(b'D')
g.close()

wait(lambda: 'log saved to' in text() and 'B for the normal screen, or' in text(), '蓋掉開頭以後還是存得到日誌')
time.sleep(2)
at = len(text())
m = connect('mon')
m.sendall(b'sendkey b\n')
wait(lambda: 'B pressed, this boot is not recorded' in text()[at:], '按 B')
wait(lambda: '[z-init] all ok' in text()[at:], '平常的開機驗收')
time.sleep(25)  # 收日誌的開機 20 秒就會重開；這次不可以
new = text()[at:]
if 'showing the whole log' in new or 'Zeton UEFI Loader' in new: sys.exit('按了 B 還是自己重開')
if 'not ok' in new: sys.exit('平常的開機驗收沒有全過')
m.sendall(('screendump %s/board.ppm\n' % D).encode()); time.sleep(2)
print('ok')
