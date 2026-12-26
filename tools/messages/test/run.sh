#!/usr/bin/env bash
# event 內容的主機端測試：通道亂寫 20 萬次；定義改錯、少寫 fill()、送沒列出來的 event，建置都要失敗
#   需求和建置一樣（clang、cmake、ninja），有 protoc 會多查一項。約十秒
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/src" "$T/gen/zeton"
tar -C "$ROOT" --exclude=./build --exclude=./.git -cf - . | tar -C "$T/src" -xf -
S="$T/src"; X="$S/include/zeton/msg"; L="$S/include/zeton/messages.lock"; BAD=0
fail() { echo "失敗：$*"; BAD=1; }

clang++ -std=c++20 -O1 -I"$S/include" "$S/tools/messages/main.cpp" -o "$T/messages" || exit 1
"$T/messages" "$X" --lock "$L" -o "$T/gen/zeton/messages.h" || exit 1
cmp -s "$L" "$ROOT/include/zeton/messages.lock" || fail "messages.lock 沒有跟著 zeton/msg 更新：建置一次，再一起 commit"
CXX=clang++; echo 'int main(){}' | clang++ -x c++ -fsanitize=address - -o "$T/probe" 2>/dev/null || CXX=g++ # 有些環境的 clang 沒有附 ASan 執行庫
$CXX -std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$S/include" -I"$T/gen" "$S/tools/messages/test/ring.cpp" -o "$T/ring" && "$T/ring" || fail 通道
# 每支服務帶的那張表（.zeton.messages）：讀得回來；隨便改壞，讀的一邊都不能讀到外面
"$T/messages" "$X" --extend "$S/services/extra/newer" --table "$S"/services/*/*.scxml "$S"/services/*/*.cpp "$S"/services/*/*.h -o "$T/all.messages" || fail "產生全部服務的表"
$CXX -std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$S/include" -I"$T/gen" "$S/tools/messages/test/table.cpp" -o "$T/table" && "$T/table" "$T/all.messages" || fail 執行檔帶的定義
# 有官方的 protoc 就也讀一次（pip install grpcio-tools）：網頁面板、Python 工具以後要用同一份
if PC=$(command -v protoc) || python3 -c 'import grpc_tools' 2>/dev/null; then
  mkdir "$T/py"; ${PC:-python3 -m grpc_tools.protoc} -I"$S/include" ${PC:+} $([ -n "$PC" ] || python3 -c 'import grpc_tools,os;print("-I"+os.path.dirname(grpc_tools.__file__)+"/_proto")') --python_out="$T/py" "$S"/include/zeton/options.proto "$X"/*.proto && echo "官方 protoc 讀得過" || fail "官方 protoc 讀不過"
else echo "略過：沒有 protoc"; fi

# 定義：expect <要不要過> <說明> <檔名> <python 改法（s 是那個檔）> [錯誤訊息裡要有的字]
expect() {
  rm -rf "$T/msg"; cp -r "$X" "$T/msg"; cp "$L" "$T/x.lock"
  python3 - "$T/msg/$3.proto" "$4" <<'PY'
import os, sys
s = open(sys.argv[1]).read() if os.path.exists(sys.argv[1]) else ''; before = s
s = eval(sys.argv[2]); assert s != before, '改法沒有改到東西'
open(sys.argv[1], 'w').write(s)
PY
  local out; out=$("$T/messages" "$T/msg" --lock "$T/x.lock" -o "$T/x.h" 2>&1); local r=$?
  if [ "$1" = ok ]; then [ $r = 0 ] || fail "$2：應該要過（$out）"; else { [ $r != 0 ] && grep -q "$5" <<<"$out"; } || fail "$2：應該要失敗（$out）"; cmp -s "$L" "$T/x.lock" || fail "$2：失敗了還改 lock"; fi
}
F='  uint32 times = 2;  // 第幾次準備好；之後每個讀寫都要帶著它'
expect no "改型別" disk "s.replace('$F','  uint64 times = 2;')" "was u32, now u64"
expect no "刪欄位" disk "s.replace('$F','')" "was removed"
expect no "插在中間" disk "s.replace('$F','  bool new_one = 2;\n  uint32 times = 3;')" "was u32, now bool"
expect no "編號不連續" disk "s.replace('$F','  uint32 times = 3;')" "in order"
expect no "太大" disk "s.replace('$F','$F'+''.join('\n  uint64 x%d = %d;'%(i,i) for i in range(3,8)))" "at most 40"
expect no "兩個 key" disk "s.replace('$F','  uint32 times = 2 [(zeton.key) = true];')" "only one"
expect no "bits 不對" disk "s.replace('$F','  uint32 times = 2 [(zeton.bits) = 12];')" "8 or 16"
expect no "保留的名稱" disk "s + 'message new_one {} extra'" "not allowed here"
expect no "檔名不對" disk "s.replace('package disk;','package disc;')" "belongs in disc.proto"
expect no "結果類的名稱" peer "'syntax = \"proto3\";\npackage peer;\nmessage down {}\n'" "reserved"
expect no "C++ 保留字" disk "s + 'message delete {}'" "C++ keyword"
expect no "又是 event 又是 package" number "'syntax = \"proto3\";\npackage number;\nmessage back {}\n'" "cannot be a package"
expect no "enum 沒有 0" service "s.replace('  FAULT_KIND_UNSPECIFIED = 0;','')" "UNSPECIFIED"
for w in string bytes float double sint32 fixed32 fault_kind; do expect no "用 $w" disk "s.replace('$F','  $w times = 2;')" "cannot be used"; done
for w in "repeated uint32" "optional uint32" "map<uint32, uint32>"; do expect no "用 $w" disk "s.replace('$F','  $w times = 2;')" "cannot be used"; done
expect no "用 oneof" disk "s.replace('$F','  oneof times { uint32 a = 2; }')" "cannot be used"
expect no "import 別的" disk "s.replace('zeton/options.proto','google/protobuf/any.proto')" "options.proto"
expect ok "在最後面加" disk "s.replace('$F','$F\n  bool more = 3;')"
expect ok "改欄位名稱" disk "s.replace('$F','  uint32 count = 2;')"

# 請求和回覆（zeton/rpc）
rpc() { # 要不要過 說明 python 改法 [字]
  rm -rf "$T/rpc"; cp -r "$S/include/zeton/rpc" "$T/rpc"; cp "$S/include/zeton/rpc.lock" "$T/r.lock"
  python3 - "$T/rpc/fsd.proto" "$3" <<'PY'
import sys
s = open(sys.argv[1]).read(); before = s; s = eval(sys.argv[2]); assert s != before or sys.argv[2] == 's', '改法沒有改到東西'
open(sys.argv[1], 'w').write(s)
PY
  local out; out=$("$T/messages" --rpc "$T/rpc" --lock "$T/r.lock" -o "$T/r.h" 2>&1); local r=$?
  if [ "$1" = ok ]; then { [ $r = 0 ] && printf '#include "r.h"\nint main(){}' | clang++ -std=c++20 -I"$T" -x c++ -fsyntax-only -; } || fail "rpc $2：應該要過（$out）"; else { [ $r != 0 ] && grep -q "$4" <<<"$out"; } || fail "rpc $2：應該要失敗（$out）"; fi
}
rpc ok "原樣" "s"; cmp -s "$S/include/zeton/rpc.lock" "$T/r.lock" || fail "rpc.lock 沒有跟著 zeton/rpc 更新"
rpc ok "repeated、optional" "s.replace('service fsd','message more_reply { repeated uint32 parts = 1 [(zeton.max) = 8]; optional uint64 x = 2; bool y = 3; }\nservice fsd')"
rpc no "string 沒寫上限" "s.replace('string path = 1 [(zeton.max) = 255];','string path = 1;',1)" "needs (zeton.max)"
rpc no "超過一頁" "s.replace('string name = 5 [(zeton.max) = 255];','string name = 5 [(zeton.max) = 255]; string b = 6 [(zeton.max) = 4000];')" "one page"
rpc no "改上限" "s.replace('string name = 5 [(zeton.max) = 255];','string name = 5 [(zeton.max) = 100];')" "was str255"
rpc no "rpc 換順序" "s.replace('  rpc open(open_request) returns (open_reply);\n','').replace('returns (list_reply);','returns (list_reply);\n  rpc open(open_request) returns (open_reply);')" "changed order"
rpc no "沒有這個 message" "s.replace('returns (list_reply)','returns (nothing)')" "not a message"

# 真的建置一支服務
cmake -S "$S" -B "$T/b" -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang -DZETON_ARCH=x86_64 > "$T/log" 2>&1 || { cat "$T/log"; exit 1; }
build() { cmake --build "$T/b" --target "$1" > "$T/log" 2>&1; }
refuse() { build "$2" && fail "$1：應該要建置失敗"; grep -q "$3" "$T/log" || { fail "$1：不是因為這個失敗的"; tail -5 "$T/log"; }; }
build z_yang_map || { fail "原樣就建不起來"; tail -5 "$T/log"; }
W="$S/services/agent/agent.cpp"; cp "$W" "$T/keep"
sed -i '/void fill(msg::agent::propose/d' "$W"; refuse "少寫 fill()" z_yang_map 'needs a public void fill(msg::agent::propose& m)'; cp "$T/keep" "$W"
C="$S/services/agent/z-agent.scxml"; cp "$C" "$T/keep2"
sed -i 's/event="agent.propose" target="#z-init"/event="agent.propsoe" target="#z-init"/' "$C"; refuse "圖上送沒列出來的" z_yang_map 'does not define it'; cp "$T/keep2" "$C"
sed -i 's/event="agent.propose" target="#z-init"/event="fix.accepted" target="#z-init"/' "$C"; refuse "前綴不是自己的 class" z_yang_map 'prefix must be the class'; cp "$T/keep2" "$C"
sed -i 's/zt::log(line);/zt::log(line); zt::send("z-taiji", msg::no_such_event{});/' "$W"; refuse "程式裡送沒列出來的" z_yang_map 'no_such_event'; cp "$T/keep" "$W"
build z_yang_map || fail "改回來建不起來"
[ $BAD = 0 ] && echo "event 內容：都對"
exit $BAD
