# 1. 編譯時自動產出執行檔與動作符號表 (npud.actions.json)
cargo build --release -p z-npud

# 2. 當你修改了實驗性流程圖 exp_flow.scxml，用獨立轉換器轉出載入期熱替換檔：
zeron-scxmlc compile \
    --input exp_flow.scxml \
    --symbols target/x86_64-unknown-none/release/npud.actions.json \
    --output exp_flow.scbin

# 3. 啟動 ZeroN OS 時掛載 exp_flow.scbin，z-npud 載入期就會自動套用新流程！
