# tools/scxml-check — zeton-scxml-check

建置每支服務時自動執行，比對狀態圖和程式的綁定。圖和綁定都從建好的 ELF 讀，所以檢查的就是真的會跑的那一份。

```
zeton-scxml-check build/x86_64/services/z-demo.elf
```

會讓建置失敗的：

- 圖讀不懂，或 `name` 和檔名不同
- `ZT_ENTER`／`ZT_EXIT`／`ZT_ON` 綁了圖上沒有的 state 或事件：那個動作永遠不會執行
- `<invoke type="scxml" src="…">` 的圖沒有用 `ZT_CHART` 放進程式
- `<send target="#z-x">` 或 `<invoke type="zeton:service" src="z-x">` 在 `services.xml` 沒有對應的 `<send to>`、`<invoke to>`

圖上有、程式沒綁的 state 不算錯，很多 state 本來就只是等事件。
