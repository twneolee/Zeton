from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")

# 排除編譯產物 target/，避免壓縮包膨脹到幾百 MB
EXCLUDE_DIRS = {"target", ".git"}

with zipfile.ZipFile(ZIP_NAME, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    for p in ROOT.rglob("*"):
        if any(part in EXCLUDE_DIRS for part in p.parts):
            continue
        if p.is_file():
            zf.write(p, p.as_posix())

print(f"已更新壓縮包：{ZIP_NAME} ({ZIP_NAME.stat().st_size / 1024:.1f} KB)")
