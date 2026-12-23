#!/usr/bin/env bash
set -euo pipefail

echo "=========================================================="
echo "  ZeroN OS (jarvis) — Cargo Workspace 一鍵建置與測試腳本"
echo "=========================================================="

# 1. 檢查並安裝 x86_64 裸機編譯目標
if ! rustup target list --installed | grep -q "x86_64-unknown-none"; then
    echo "[1/5] 正在安裝 Rust 裸機目標 x86_64-unknown-none..."
    rustup target add x86_64-unknown-none
else
    echo "[1/5] 確認已安裝 x86_64-unknown-none 目標。"
fi

# 2. 建立完整 Workspace 資料夾結構
echo "[2/5] 檢查並建立專案資料夾結構..."
mkdir -p kernel/src/arch/x86_64
mkdir -p libs/zeron-syscall/src
mkdir -p libs/zeron-scxml/src
mkdir -p libs/zeron-tensor-ring/src
mkdir -p servers/z-init/src
mkdir -p tools/zeron-scxmlc/src
mkdir -p tools/zeron-scdb/src
mkdir -p tools/zeron-scxml-editor

# 3. 編譯 Host 工具鏈並測試 SCXML 轉換與驗證管線
echo "[3/5] 編譯開發機工具鏈 (zeron-scxmlc & zeron-scdb)..."
cargo build --release -p zeron-scxmlc -p zeron-scdb

if [ -f "servers/z-init/z_init.scxml" ] && [ -f "servers/z-init/z_init.actions.json" ]; then
    echo "[4/5] 執行 SCXML-to-SCBIN 獨立轉換與 CRC32 完整性驗證..."
    ./target/release/zeron-scxmlc compile \
        --input servers/z-init/z_init.scxml \
        --symbols servers/z-init/z_init.actions.json \
        --output target/z_init_override.scbin
    ./target/release/zeron-scxmlc inspect target/z_init_override.scbin
else
    echo "[4/5] 跳過 SCXML 轉換測試（請先放入 z_init.scxml 與 z_init.actions.json）。"
fi

# 4. 編譯所有 no_std 共用庫與 x86_64 微核心 / z-init
echo "[5/5] 編譯 x86_64 裸機共用庫、ZeroN 微核心與 z-init 總管..."
cargo check --release --target x86_64-unknown-none \
    -p zeron-syscall \
    -p zeron-scxml \
    -p zeron-tensor-ring

RUSTFLAGS="-C link-arg=-Tkernel/src/linker_x86_64.ld" \
    cargo build --release --target x86_64-unknown-none -p zeron-kernel

cargo build --release --target x86_64-unknown-none -p z-init

echo "=========================================================="
echo "  ✅ 全部模組編譯與整合驗證通過！"
echo "  👉 執行 'make run-qemu' 即可在 QEMU x86_64 啟動 ZeroN OS"
echo "  👉 用瀏覽器開啟 tools/zeron-scxml-editor/index.html 即可畫狀態圖"
echo "=========================================================="
