# os/docs — Zeton（無極）設計文件

| 文件 | 內容 |
|---|---|
| `Zeton-設計摘要.md` | 設計、建置、進度、路線圖（總覽，以這份為基準） |
| `Zeton-階段一-微核心原型設計.md` | 路線圖第 1 階段的詳細設計與實作步驟 S0–S9 |
| `Zeton-設計推演-2-Z-OS對話整理.md` | 後續對話整理出的需求（R1–R16）與取捨 |
| `Zeton-設計推演-GoogleAI對話.md` | 早期設計推演的對話紀錄（圖的 SCXML 版在 `docs/claude/diagrams/`） |
| `architecture.md` | 目前程式的架構摘要（只在這裡） |

`Zeton-*.md` 的正本在 `docs/claude/`，這裡是同步過來的，**不要直接改這裡的**。
改完正本後執行 `os/scripts/sync-docs.sh`，和正本一起 commit；`--check` 只檢查兩邊一不一致。
