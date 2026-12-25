#!/usr/bin/env bash
# event 內容的主機端測試：通道亂寫 20 萬次；定義改錯、少寫 fill()、送沒列出來的 event，建置都要失敗
#   需求和建置一樣（clang、cmake、ninja）。約十秒
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/src" "$T/gen/zeton"
tar -C "$ROOT" --exclude=./build --exclude=./.git -cf - . | tar -C "$T/src" -xf -
S="$T/src"; X="$S/include/zeton/messages.xml"; L="$S/include/zeton/messages.lock"; BAD=0
fail() { echo "失敗：$*"; BAD=1; }

clang++ -std=c++20 -O1 -I"$S/include" -I"$S/libs/scxml/include" "$S/tools/messages/main.cpp" "$S/libs/scxml/src/xml.cpp" -o "$T/messages" || exit 1
"$T/messages" "$X" --lock "$L" -o "$T/gen/zeton/messages.h" || exit 1
cmp -s "$L" "$ROOT/include/zeton/messages.lock" || fail "messages.lock 沒有跟著 messages.xml 更新：建置一次，再一起 commit"
CXX=clang++; echo 'int main(){}' | clang++ -x c++ -fsanitize=address - -o "$T/probe" 2>/dev/null || CXX=g++ # 有些環境的 clang 沒有附 ASan 執行庫
$CXX -std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$S/include" -I"$T/gen" "$S/tools/messages/test/ring.cpp" -o "$T/ring" && "$T/ring" || fail 通道

# 定義：expect <要不要過> <說明> <python 改法（s 是 xml）> [錯誤訊息裡要有的字]
expect() {
  cp "$X" "$T/x.xml"; cp "$L" "$T/x.lock"
  python3 - "$T/x.xml" "$3" <<'PY'
import sys
s = open(sys.argv[1]).read(); before = s
s = eval(sys.argv[2]); assert s != before, '改法沒有改到東西'
open(sys.argv[1], 'w').write(s)
PY
  local out; out=$("$T/messages" "$T/x.xml" --lock "$T/x.lock" -o "$T/x.h" 2>&1); local r=$?
  if [ "$1" = ok ]; then [ $r = 0 ] || fail "$2：應該要過（$out）"; else { [ $r != 0 ] && grep -q "$4" <<<"$out"; } || fail "$2：應該要失敗（$out）"; cmp -s "$L" "$T/x.lock" || fail "$2：失敗了還改 lock"; fi
}
F='<field id="2" name="times" type="u32"/> <!-- 第幾次準備好；之後每個讀寫都要帶著它 -->'
expect no "改型別" "s.replace('$F','<field id=\"2\" name=\"times\" type=\"u64\"/>')" "was u32, now u64"
expect no "刪欄位" "s.replace('$F','')" "was removed"
expect no "插在中間" "s.replace('$F','<field id=\"2\" name=\"new\" type=\"u8\"/><field id=\"3\" name=\"times\" type=\"u32\"/>')" "was u32, now u8"
expect no "編號不連續" "s.replace('$F','<field id=\"3\" name=\"times\" type=\"u32\"/>')" "in order"
expect no "太大" "s.replace('$F','$F'+''.join('<field id=\"%d\" name=\"x%d\" type=\"u64\"/>'%(i,i) for i in range(3,8)))" "at most 40"
expect no "保留的名稱" "s.replace('</messages>','<message event=\"done.x\"/></messages>')" "reserved"
expect no "兩個 key" "s.replace('$F','<field id=\"2\" name=\"times\" type=\"u32\" key=\"1\"/>')" "only one"
expect ok "在最後面加" "s.replace('$F','$F<field id=\"3\" name=\"more\" type=\"bool\"/>')"
expect ok "改欄位名稱" "s.replace('$F','<field id=\"2\" name=\"count\" type=\"u32\"/>')"

# 真的建置一支服務
cmake -S "$S" -B "$T/b" -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang -DZETON_ARCH=x86_64 > "$T/log" 2>&1 || { cat "$T/log"; exit 1; }
build() { cmake --build "$T/b" --target "$1" > "$T/log" 2>&1; }
refuse() { build "$2" && fail "$1：應該要建置失敗"; grep -q "$3" "$T/log" || { fail "$1：不是因為這個失敗的"; tail -5 "$T/log"; }; }
build z_yang_map || { fail "原樣就建不起來"; tail -5 "$T/log"; }
W="$S/services/watcher/watcher.cpp"; cp "$W" "$T/keep"
sed -i '/void fill(msg::fix_propose/d' "$W"; refuse "少寫 fill()" z_yang_map 'needs a public void fill(msg::fix_propose& m)'; cp "$T/keep" "$W"
C="$S/services/watcher/z-watcher.scxml"; cp "$C" "$T/keep2"
sed -i 's/event="fix.propose" target="#z-init"/event="fix.propsoe" target="#z-init"/' "$C"; refuse "圖上送沒列出來的" z_yang_map 'messages.xml does not list it'; cp "$T/keep2" "$C"
sed -i 's/zt::log(line);/zt::log(line); zt::send("z-taiji", msg::no_such_event{});/' "$W"; refuse "程式裡送沒列出來的" z_yang_map 'no_such_event'; cp "$T/keep" "$W"
build z_yang_map || fail "改回來建不起來"
[ $BAD = 0 ] && echo "event 內容：都對"
exit $BAD
