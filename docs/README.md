# docs — Zeton（無極）設計文件

| 文件 | 內容 |
|---|---|
| `Zeton-設計摘要.md` | 設計、建置、進度、路線圖（總覽，以這份為基準） |
| `Zeton-階段一-微核心原型設計.md` | 路線圖第 1 階段的詳細設計與實作步驟 S0–S9 |
| `Zeton-階段二-服務骨架與除錯網設計.md` | 路線圖第 2 階段的詳細設計與實作步驟：前段（P0–P6b、P12、P13）、後段（其他到 P16）；P0–P5b 完成，P6 進行中 |
| `Zeton-階段二-服務流程圖.md` | 服務的狀態圖（先畫再寫程式）：共同規則、圖的清單、怎麼檢查 |
| `Zeton-event一覽表.md` | 全部的 event：什麼時候、帶什麼、誰送誰收。由 `charts/check/events.py` 自動產生，不要手改 |
| `charts/` | 上面那些圖的 `.scxml`，和檢查它們的 `check/run.sh` |
| `Zeton-階段三-AI層設計.md` | 路線圖第 3 階段：跑模型、自我修復、助手、`/ai/`，步驟 A0–A8（大綱） |
| `Zeton-多人使用設計.md` | 帳號、登入、每人自己的程式和檔案、從網路進來、AI 分人（P4 留位置，P15、P16 先做一個人用的，多人在階段五 M1–M3） |
| `Zeton-系統熱更新設計.md` | 服務、z-init、核心怎麼在執行中更換而不重開機，以及怎麼存進磁碟（A/B 只在開發版），步驟 H0–H8（草稿） |
| `Zeton-交接-程式改名-z前綴.md` | 給開發對話的交接單：程式名稱加 `z-` 要改哪些地方 |
| `Zeton-設計推演-2-Z-OS對話整理.md` | 後續對話整理出的需求（R1–R16）與取捨 |
| `Zeton-設計推演-GoogleAI對話.md` | 早期設計推演的對話紀錄（圖的 SCXML 版在 `docs/diagrams/`） |
| `實機測試.md` | 用 USB 在真的 PC 上開機、把日誌收回來 |
| `architecture.md` | 目前程式的架構摘要 |
| `開發回報.md` | 開發對話回報進度和差異的地方，由討論對話併進設計文件 |
| `logo/` | logo 的原圖、做好的素材、兩種開機畫面的預覽、開機動畫 `boot.mp4`；`gen_logo.py` 從原圖產生 |
| `rust-prototype/` | Google AI 對話裡的 Rust 原型，照對話的檔案結構匯出；只供對照（只在這裡） |
| `diagrams/` | 推演時的流程圖、架構圖（原圖 `.mmd`＋轉成的 `.scxml`） |

這裡就是正本，**只由「Zeton 作業系統討論」對話修改**（規則見根目錄 `CLAUDE.md`）。claude.ai 專案文件跟著這裡更新：`Zeton-*.md` 同名，`實機測試.md`、`architecture.md`、`開發回報.md` 在專案裡叫 `claude/Zeton-實機測試.md`、`claude/Zeton-程式架構摘要.md`、`claude/Zeton-開發回報.md`。

**手機看**：`python3 docs/pdf.py [輸出資料夾] [檔案.md …]` 把文件轉成 PDF（A5、有目錄）。流程圖用 `python3 docs/charts/check/pdf.py [輸出.pdf]`，一張圖一頁。PDF 不進 git，隨時可以重做。
