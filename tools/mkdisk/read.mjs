// zeton-mkdisk 的讀回工具（測試用，也可以手動看映像內容）：驗證 GPT（含 CRC）、讀 FAT32 目錄樹與檔案
//   node tools/mkdisk/read.mjs <映像.img>
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { crc32 } from './mkdisk.mjs';

const SECTOR = 512;

export function readDisk(disk) {
  const dv = new DataView(disk.buffer, disk.byteOffset, disk.byteLength);
  if (dv.getUint16(510, true) !== 0xaa55) throw new Error('MBR 沒有 55AA');
  if (disk[446 + 4] !== 0xee) throw new Error('不是保護性 MBR');
  const gpt = (lba) => {
    const at = lba * SECTOR, h = disk.subarray(at, at + 92);
    if (String.fromCharCode(...h.subarray(0, 8)) !== 'EFI PART') throw new Error(`LBA ${lba} 不是 GPT 標頭`);
    const copy = new Uint8Array(h); new DataView(copy.buffer).setUint32(16, 0, true);
    if (crc32(copy) !== dv.getUint32(at + 16, true)) throw new Error(`LBA ${lba} GPT 標頭 CRC 錯`);
    const entLba = Number(dv.getBigUint64(at + 72, true)), n = dv.getUint32(at + 80, true), sz = dv.getUint32(at + 84, true);
    const ents = disk.subarray(entLba * SECTOR, entLba * SECTOR + n * sz);
    if (crc32(ents) !== dv.getUint32(at + 88, true)) throw new Error(`LBA ${lba} 分割表 CRC 錯`);
    return { alt: Number(dv.getBigUint64(at + 32, true)), ents, entLba };
  };
  const total = disk.length / SECTOR;
  const p = gpt(1);
  if (p.alt !== total - 1) throw new Error('備份 GPT 位置不對');
  const b = gpt(total - 1);
  if (Buffer.compare(Buffer.from(p.ents), Buffer.from(b.ents)) !== 0) throw new Error('主／備分割表不一樣');
  const ev = new DataView(p.ents.buffer, p.ents.byteOffset);
  const start = Number(ev.getBigUint64(32, true)), end = Number(ev.getBigUint64(40, true));
  return { start, end, fs: readFat32(disk.subarray(start * SECTOR, (end + 1) * SECTOR), start) };
}

export function readFat32(part, hidden) {
  const v = new DataView(part.buffer, part.byteOffset, part.byteLength);
  if (v.getUint16(11, true) !== 512) throw new Error('每磁區不是 512');
  if (String.fromCharCode(...part.subarray(82, 90)) !== 'FAT32   ') throw new Error('不是 FAT32');
  if (v.getUint32(28, true) !== hidden) throw new Error('HiddSec 不等於分割區起點');
  const spc = part[13], rsv = v.getUint16(14, true), nf = part[16], fsz = v.getUint32(36, true), rootCl = v.getUint32(44, true);
  const fatAt = rsv * 512, data = (rsv + nf * fsz) * 512, cb = spc * 512;
  for (let i = 1; i < nf; ++i)
    if (Buffer.compare(Buffer.from(part.subarray(fatAt, fatAt + fsz * 512)), Buffer.from(part.subarray(fatAt + i * fsz * 512, fatAt + (i + 1) * fsz * 512))) !== 0) throw new Error('兩份 FAT 不一樣');
  const fat = (c) => v.getUint32(fatAt + c * 4, true) & 0x0fffffff;
  const chain = (c) => { const out = []; while (c >= 2 && c < 0x0ffffff8) { out.push(c); if (out.length > 1e6) throw new Error('FAT 迴圈'); c = fat(c); } return out; };
  const readChain = (c, size) => {
    const cl = chain(c), buf = new Uint8Array(cl.length * cb);
    cl.forEach((x, i) => buf.set(part.subarray(data + (x - 2) * cb, data + (x - 1) * cb), i * cb));
    return size == null ? buf : buf.subarray(0, size);
  };
  const readDir = (c) => {
    const raw = readChain(c), out = [];
    let lfn = [], lfnSum = -1;
    for (let o = 0; o < raw.length; o += 32) {
      const e = raw.subarray(o, o + 32), ed = new DataView(e.buffer, e.byteOffset, 32);
      if (e[0] === 0) break;
      if (e[0] === 0xe5) { lfn = []; continue; }
      if (e[11] === 0x0f) {
        const at = [1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30];
        let s = '';
        for (const a of at) { const u = ed.getUint16(a, true); if (u === 0 || u === 0xffff) break; s += String.fromCharCode(u); }
        lfn.unshift(s);
        lfnSum = e[13];
        continue;
      }
      if (e[11] & 0x08) { lfn = []; continue; } // 磁碟標籤
      let base = String.fromCharCode(...e.subarray(0, 8)).trimEnd(), ext = String.fromCharCode(...e.subarray(8, 11)).trimEnd();
      if (e[12] & 0x08) base = base.toLowerCase();
      if (e[12] & 0x10) ext = ext.toLowerCase();
      const short = ext ? `${base}.${ext}` : base;
      // 長檔名的檢查碼要對得上短名，否則和真的作業系統一樣忽略長檔名
      let sum = 0;
      for (let i = 0; i < 11; ++i) sum = ((((sum & 1) << 7) | (sum >> 1)) + e[i]) & 0xff;
      const name = lfn.length && sum === lfnSum ? lfn.join('') : short;
      lfn = [];
      if (short === '.' || short === '..') continue;
      const cl = (ed.getUint16(20, true) << 16) | ed.getUint16(26, true), size = ed.getUint32(28, true);
      out.push(e[11] & 0x10 ? { name, short, dir: true, children: readDir(cl) } : { name, short, data: cl ? readChain(cl, size) : new Uint8Array(0) });
    }
    return out;
  };
  return { spc, root: readDir(rootCl), bootSector: part.subarray(0, 512), backup: part.subarray(6 * 512, 7 * 512) };
}

export function walk(nodes, prefix = '') {
  const out = [];
  for (const n of nodes) {
    const p = prefix + n.name;
    out.push({ path: p, node: n });
    if (n.dir) out.push(...walk(n.children, p + '/'));
  }
  return out;
}

if (process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1]) {
  const r = readDisk(new Uint8Array(readFileSync(process.argv[2])));
  console.log(`ESP：LBA ${r.start}–${r.end}`);
  for (const { path, node } of walk(r.fs.root)) console.log(node.dir ? `${path}/` : `${path}  ${node.data.length}`);
}
