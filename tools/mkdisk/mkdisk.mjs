#!/usr/bin/env node
// zeton-mkdisk — 把一個目錄做成可開機的磁碟映像：GPT ＋ 一個 FAT32 的 EFI 系統分割區（ESP）
//
//   node tools/mkdisk/mkdisk.mjs --esp <目錄> -o <輸出.img> [--size <MiB>] [--label ZETON]
//                                [--duet <目錄> [--duet-boot <檔案>]]
//
// --duet：裝上 OpenDuet（OpenCorePkg 的 Utilities/LegacyBoot），讓只有 BIOS 的機器也能開 UEFI 程式：
//   BIOS → MBR 的 boot0 → ESP 開機磁區的 boot1f32 → 根目錄的 boot（DUET：自己建出 UEFI 環境）→ BDS
//   → \EFI\OC\OpenCore.efi（DUET 的 BDS 先找這個）：放 Zeton 開機管理程式 \EFI\Zeton\bootmgr.efi（選單：Zeton／Windows／Linux），
//   ESP 上沒有開機管理程式時放 BOOTX64.EFI（直接開 Zeton loader）。
//   目錄可以是 OpenCore 發行包的 Utilities/LegacyBoot（boot0、boot1f32、bootx64），
//   或 Zeton 自己的 os/boot/duet（boot0.bin、boot1f32.bin；第三段 boot 檔用 --duet-boot 指定）。
//
// 零相依（Node ≥ 18），輸出可重現：GUID、序號、時間戳都是固定值。長檔名（LFN）、小寫 8.3 名稱都支援。
import { readFileSync, readdirSync, statSync, writeFileSync, existsSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const SECTOR = 512;
const ESP_TYPE = 'C12A7328-F81F-11D2-BA4B-00A0C93EC93B';
const DISK_GUID = '5A45544F-0000-4000-8000-4449534B0001';   // "ZETO" … "DISK"
const PART_GUID = '5A45544F-0000-4000-8000-455350000001';   // "ZETO" … "ESP"
const FIXED_DATE = { y: 2026, m: 1, d: 1 };

// ---------------- 小工具 ----------------
const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; ++n) {
    let c = n;
    for (let k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();
export function crc32(bytes) {
  let c = 0xffffffff;
  for (const b of bytes) c = CRC_TABLE[(c ^ b) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

// GUID 字串 → 16 bytes（前三段小端序，和 UEFI 一樣）
export function guidBytes(s) {
  const h = s.replace(/-/g, '');
  const b = new Uint8Array(16);
  const hex = (i, n) => parseInt(h.substr(i, n), 16);
  const d1 = hex(0, 8), d2 = hex(8, 4), d3 = hex(12, 4);
  b[0] = d1 & 255; b[1] = (d1 >>> 8) & 255; b[2] = (d1 >>> 16) & 255; b[3] = d1 >>> 24;
  b[4] = d2 & 255; b[5] = d2 >>> 8; b[6] = d3 & 255; b[7] = d3 >>> 8;
  for (let i = 0; i < 8; ++i) b[8 + i] = hex(16 + i * 2, 2);
  return b;
}

// ---------------- FAT32 ----------------
// 目錄樹：{ name, dir: true, children: [] } | { name, data: Uint8Array }
export function readTree(path, name = '') {
  const st = statSync(path);
  if (!st.isDirectory()) return { name, data: new Uint8Array(readFileSync(path)) };
  const children = readdirSync(path).sort().map((n) => readTree(join(path, n), n));
  return { name, dir: true, children };
}

const SHORT_OK = /^[A-Z0-9!#$%&'()\-@^_`{}~]+$/;
const LOWER_OK = /^[a-z0-9!#$%&'()\-@^_`{}~]+$/;

// 名稱 → { short: 11 bytes 字串, lfn: bool, ntres }
function shortName(name, taken) {
  const dot = name.lastIndexOf('.');
  const base = dot > 0 ? name.slice(0, dot) : name;
  const ext = dot > 0 ? name.slice(dot + 1) : '';
  const fits = base.length >= 1 && base.length <= 8 && ext.length <= 3 && !base.includes('.');
  if (fits) {
    const upB = SHORT_OK.test(base), upE = ext === '' || SHORT_OK.test(ext);
    const loB = LOWER_OK.test(base), loE = ext === '' || LOWER_OK.test(ext);
    if ((upB || loB) && (upE || loE)) {
      // 全大寫，或每段全小寫：用 NTRes 的小寫旗標（0x08 主檔名、0x10 副檔名），不需要 LFN
      const s = base.toUpperCase().padEnd(8) + ext.toUpperCase().padEnd(3);
      if (!taken.has(s)) return { short: s, lfn: false, ntres: (loB && !upB ? 0x08 : 0) | (ext && loE && !upE ? 0x10 : 0) };
    }
  }
  // 要長檔名：短名用 BASE~N.EXT
  const clean = (t) => t.toUpperCase().replace(/[^A-Z0-9!#$%&'()\-@^_`{}~]/g, '_');
  const b = clean(base.replace(/\./g, '')) || '_';
  const e = clean(ext).slice(0, 3);
  for (let n = 1; n < 1000000; ++n) {
    const tail = '~' + n;
    const s = (b.slice(0, 8 - tail.length) + tail).padEnd(8) + e.padEnd(3);
    if (!taken.has(s)) return { short: s, lfn: true, ntres: 0 };
  }
  throw new Error(`短檔名用完了：${name}`);
}

function lfnChecksum(short) {
  let sum = 0;
  for (let i = 0; i < 11; ++i) sum = (((sum & 1) << 7) | (sum >> 1)) + short.charCodeAt(i) & 0xff;
  return sum;
}

const fatDate = ({ y, m, d }) => ((y - 1980) << 9) | (m << 5) | d;

function dirEntry(short, attr, cluster, size, ntres = 0) {
  const e = new Uint8Array(32), v = new DataView(e.buffer);
  for (let i = 0; i < 11; ++i) e[i] = short.charCodeAt(i);
  e[11] = attr;
  e[12] = ntres;
  const date = fatDate(FIXED_DATE);
  v.setUint16(16, date, true); v.setUint16(18, date, true); v.setUint16(24, date, true);
  v.setUint16(20, cluster >>> 16, true);
  v.setUint16(26, cluster & 0xffff, true);
  v.setUint32(28, size, true);
  return e;
}

function lfnEntries(name, short) {
  const units = [...name].map((c) => c.charCodeAt(0));
  units.push(0);
  while (units.length % 13) units.push(0xffff);
  const n = units.length / 13, sum = lfnChecksum(short), out = [];
  for (let i = n; i >= 1; --i) {
    const e = new Uint8Array(32), v = new DataView(e.buffer);
    e[0] = i | (i === n ? 0x40 : 0);
    e[11] = 0x0f;
    e[13] = sum;
    const part = units.slice((i - 1) * 13, i * 13);
    const at = [1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30];
    part.forEach((u, k) => v.setUint16(at[k], u, true));
    out.push(e);
  }
  return out;
}

// 建 FAT32 檔案系統（回傳 Uint8Array，大小 = sectors × 512）
export function buildFat32(tree, sectors, { hiddenSectors = 0, label = 'ZETON', volumeId = 0x5a45544f } = {}) {
  const spc = sectors <= 532480 ? 1 : sectors <= 16777216 ? 8 : 16; // 260 MiB 以下 512 B 一簇
  const reserved = 32, nfats = 2;
  let fatSz = 1;
  for (;;) { // 解 FAT 大小
    const clusters = Math.floor((sectors - reserved - nfats * fatSz) / spc);
    const need = Math.ceil(((clusters + 2) * 4) / SECTOR);
    if (need <= fatSz) break;
    fatSz = need;
  }
  const clusters = Math.floor((sectors - reserved - nfats * fatSz) / spc);
  if (clusters < 65525) throw new Error(`分割區太小，FAT32 至少要 65525 簇（現在 ${clusters}）：加大 --size`);
  const dataStart = reserved + nfats * fatSz, clusterBytes = spc * SECTOR;
  const img = new Uint8Array(sectors * SECTOR);
  const fat = new Uint32Array(clusters + 2);
  fat[0] = 0x0ffffff8; fat[1] = 0x0fffffff;
  let next = 2;
  const alloc = (bytes) => {
    const n = Math.max(1, Math.ceil(bytes / clusterBytes));
    if (next + n > clusters + 2) throw new Error('映像空間不夠：加大 --size');
    const first = next;
    for (let i = 0; i < n; ++i) fat[first + i] = i === n - 1 ? 0x0fffffff : first + i + 1;
    next += n;
    return first;
  };
  const clusterOff = (c) => (dataStart + (c - 2) * spc) * SECTOR;

  // 先配置目錄自己的簇（大小要先算出項目數），再遞迴
  function layout(node, selfCluster, parentCluster, isRoot) {
    const taken = new Set();
    const entries = [];
    if (isRoot) entries.push(dirEntry(label.toUpperCase().padEnd(11).slice(0, 11), 0x08, 0, 0));
    else {
      entries.push(dirEntry('.'.padEnd(11), 0x10, selfCluster, 0));
      entries.push(dirEntry('..'.padEnd(11), 0x10, parentCluster, 0));
    }
    const kids = [];
    for (const ch of node.children) {
      const sn = shortName(ch.name, taken);
      taken.add(sn.short);
      kids.push({ ch, sn });
    }
    const count = entries.length + kids.reduce((a, k) => a + 1 + (k.sn.lfn ? Math.ceil((ch => [...ch].length + 1)(k.ch.name) / 13) : 0), 0) + 1;
    return { entries, kids, bytes: count * 32 };
  }
  function writeDir(node, selfCluster, parentCluster, isRoot) {
    const { entries, kids, bytes } = layout(node, selfCluster, parentCluster, isRoot);
    if (isRoot) { // 根目錄的簇在呼叫前只配了一簇：照需要延長
      const need = Math.max(1, Math.ceil(bytes / clusterBytes));
      if (need > 1) {
        if (next !== selfCluster + 1) throw new Error('internal: root');
        fat[selfCluster] = selfCluster + 1;
        alloc((need - 1) * clusterBytes);
      }
    }
    const recs = [...entries];
    for (const { ch, sn } of kids) {
      let cl, size = 0;
      if (ch.dir) {
        const probe = layout(ch, 0, 0, false);
        cl = alloc(probe.bytes);
      } else {
        size = ch.data.length;
        cl = size ? alloc(size) : 0;
        if (size) img.set(ch.data, clusterOff(cl));
      }
      if (sn.lfn) recs.push(...lfnEntries(ch.name, sn.short));
      recs.push(dirEntry(sn.short, ch.dir ? 0x10 : 0x20, cl, size, sn.ntres));
      if (ch.dir) ch.cluster = cl;
    }
    // 寫出目錄內容（簇鏈是連續的）
    const buf = new Uint8Array(recs.length * 32 + 32);
    recs.forEach((r, i) => buf.set(r, i * 32));
    img.set(buf.subarray(0, Math.min(buf.length, bytes)), clusterOff(selfCluster));
    for (const { ch } of kids) if (ch.dir) writeDir(ch, ch.cluster, isRoot ? 0 : selfCluster, false);
  }
  const root = alloc(clusterBytes);
  writeDir(tree, root, 0, true);

  // 開機磁區（BPB）、FSInfo、備份
  const bs = new Uint8Array(SECTOR), v = new DataView(bs.buffer);
  bs.set([0xeb, 0x58, 0x90], 0);
  [...'ZETON   '].forEach((c, i) => (bs[3 + i] = c.charCodeAt(0)));
  v.setUint16(11, SECTOR, true); bs[13] = spc; v.setUint16(14, reserved, true); bs[16] = nfats;
  bs[21] = 0xf8; v.setUint16(24, 63, true); v.setUint16(26, 255, true);
  v.setUint32(28, hiddenSectors, true); v.setUint32(32, sectors, true); v.setUint32(36, fatSz, true);
  v.setUint32(44, 2, true); v.setUint16(48, 1, true); v.setUint16(50, 6, true);
  bs[64] = 0x80; bs[66] = 0x29; v.setUint32(67, volumeId, true);
  [...label.toUpperCase().padEnd(11).slice(0, 11)].forEach((c, i) => (bs[71 + i] = c.charCodeAt(0)));
  [...'FAT32   '].forEach((c, i) => (bs[82 + i] = c.charCodeAt(0)));
  // 開機碼（沒裝 DUET 時）：印訊息、停住
  const msg = 'Zeton ESP: not a bootable BIOS disk (use UEFI, or mkdisk --duet)\r\n';
  const code = [0xfa, 0x31, 0xc0, 0x8e, 0xd8, 0xbe, 0x00, 0x00, 0xfc, 0xac, 0x84, 0xc0, 0x74, 0x06, 0xb4, 0x0e,
    0xcd, 0x10, 0xeb, 0xf5, 0xf4, 0xeb, 0xfd]; // cli; xor ax,ax; mov ds,ax; mov si,msg; cld; lodsb; test; jz; int10; jmp; hlt
  const msgAt = 90 + code.length;
  const msgAddr = 0x7c00 + msgAt;
  code[6] = msgAddr & 0xff; code[7] = msgAddr >> 8;
  bs.set(code, 90);
  [...msg].forEach((c, i) => (bs[msgAt + i] = c.charCodeAt(0)));
  bs[510] = 0x55; bs[511] = 0xaa;
  const fsinfo = new Uint8Array(SECTOR), fv = new DataView(fsinfo.buffer);
  fv.setUint32(0, 0x41615252, true); fv.setUint32(484, 0x61417272, true);
  fv.setUint32(488, clusters + 2 - next, true); fv.setUint32(492, next, true); fv.setUint32(508, 0xaa550000, true);
  img.set(bs, 0); img.set(fsinfo, SECTOR); img.set(bs, 6 * SECTOR); img.set(fsinfo, 7 * SECTOR);
  const fatBytes = new Uint8Array(fat.buffer);
  for (let i = 0; i < nfats; ++i) img.set(fatBytes, (reserved + i * fatSz) * SECTOR);
  return { img, info: { spc, reserved, fatSz, clusters, dataStart, usedClusters: next - 2 } };
}

// ---------------- GPT ----------------
export function buildDisk(tree, { sizeMiB = 64, label = 'ZETON', duet = null } = {}) {
  const total = sizeMiB * 2048;
  const first = 2048;
  const lastUsable = total - 34;
  const partEnd = Math.floor((lastUsable + 1) / 2048) * 2048 - 1; // 對齊 1 MiB
  const partSectors = partEnd - first + 1;
  const { img: fat, info } = buildFat32(tree, partSectors, { hiddenSectors: first, label });
  const disk = new Uint8Array(total * SECTOR);
  disk.set(fat, first * SECTOR);

  // 保護性 MBR
  const mbr = disk.subarray(0, SECTOR), mv = new DataView(mbr.buffer, mbr.byteOffset, SECTOR);
  mv.setUint32(440, 0x5a45544f, true); // 磁碟簽章
  mbr.set([0x00, 0x00, 0x02, 0x00, 0xee, 0xff, 0xff, 0xff], 446);
  mv.setUint32(446 + 8, 1, true);
  mv.setUint32(446 + 12, Math.min(total - 1, 0xffffffff), true);
  mbr[510] = 0x55; mbr[511] = 0xaa;

  // 分割表項目
  const entries = new Uint8Array(128 * 128), ev = new DataView(entries.buffer);
  entries.set(guidBytes(ESP_TYPE), 0);
  entries.set(guidBytes(PART_GUID), 16);
  ev.setBigUint64(32, BigInt(first), true);
  ev.setBigUint64(40, BigInt(partEnd), true);
  [...'EFI System'].forEach((c, i) => ev.setUint16(56 + i * 2, c.charCodeAt(0), true));
  const entriesCrc = crc32(entries);
  const header = (myLba, altLba, entriesLba) => {
    const h = new Uint8Array(SECTOR), hv = new DataView(h.buffer);
    [...'EFI PART'].forEach((c, i) => (h[i] = c.charCodeAt(0)));
    hv.setUint32(8, 0x00010000, true); hv.setUint32(12, 92, true);
    hv.setBigUint64(24, BigInt(myLba), true); hv.setBigUint64(32, BigInt(altLba), true);
    hv.setBigUint64(40, 34n, true); hv.setBigUint64(48, BigInt(lastUsable), true);
    h.set(guidBytes(DISK_GUID), 56);
    hv.setBigUint64(72, BigInt(entriesLba), true); hv.setUint32(80, 128, true); hv.setUint32(84, 128, true);
    hv.setUint32(88, entriesCrc, true);
    hv.setUint32(16, crc32(h.subarray(0, 92)), true);
    return h;
  };
  disk.set(header(1, total - 1, 2), SECTOR);
  disk.set(entries, 2 * SECTOR);
  disk.set(entries, (total - 33) * SECTOR);
  disk.set(header(total - 1, 1, total - 33), (total - 1) * SECTOR);

  if (duet) installDuet(disk, first, duet);
  return { disk, info: { ...info, totalSectors: total, partStart: first, partSectors } };
}

// OpenDuet：boot0 → MBR 的開機碼（保留磁碟簽章與分割表）；boot1f32 → ESP 的開機磁區（保留 BPB）
export function installDuet(disk, partStart, { boot0, boot1f32 }) {
  if (boot0.length < 440 || boot1f32.length !== 512) throw new Error('boot0 要 ≥ 440 bytes、boot1f32 要 512 bytes');
  if (boot1f32[510] !== 0x55 || boot1f32[511] !== 0xaa) throw new Error('boot1f32 沒有 55AA 簽章');
  disk.set(boot0.subarray(0, 440), 0);
  for (const sec of [0, 6]) { // 主開機磁區與備份
    const at = (partStart + sec) * SECTOR;
    const pbr = new Uint8Array(boot1f32);
    pbr.set(disk.subarray(at + 3, at + 90), 3); // BPB（含 FAT32 延伸）照我們的
    disk.set(pbr, at);
  }
}

// DUET 版的目錄樹：根目錄加 boot（bootx64），EFI\OC\OpenCore.efi = Zeton 開機管理程式（EFI\Zeton\bootmgr.efi；
// 沒有的話用 BOOTX64.EFI，直接開 Zeton loader）。回傳的 tree.ocFrom 記下用了哪一個
export function addDuetFiles(tree, bootx64) {
  const find = (node, name) => node.children?.find((c) => c.name.toLowerCase() === name.toLowerCase());
  const efi = find(tree, 'EFI'), boot = efi && find(efi, 'BOOT'), x64 = boot && find(boot, 'BOOTX64.EFI');
  if (!x64) throw new Error('ESP 裡沒有 EFI/BOOT/BOOTX64.EFI');
  if (find(tree, 'boot')) throw new Error('ESP 根目錄已經有 boot');
  tree.children.push({ name: 'boot', data: bootx64 });
  let oc = find(efi, 'OC');
  if (!oc) efi.children.push((oc = { name: 'OC', dir: true, children: [] }));
  const zeton = find(efi, 'Zeton'), bm = zeton && find(zeton, 'bootmgr.efi');
  if (!find(oc, 'OpenCore.efi')) {
    oc.children.push({ name: 'OpenCore.efi', data: (bm ?? x64).data });
    tree.ocFrom = bm ? 'EFI/Zeton/bootmgr.efi' : 'EFI/BOOT/BOOTX64.EFI';
  } else tree.ocFrom = 'EFI/OC/OpenCore.efi';
  return tree;
}

// ---------------- 命令列 ----------------
function main(argv) {
  const opt = { size: 64, label: 'ZETON' };
  for (let i = 0; i < argv.length; ++i) {
    const a = argv[i], next = () => argv[++i];
    if (a === '--esp') opt.esp = next();
    else if (a === '-o') opt.out = next();
    else if (a === '--size') opt.size = Number(next());
    else if (a === '--label') opt.label = next();
    else if (a === '--duet') opt.duet = next();
    else if (a === '--duet-boot') opt.duetBoot = next();
    else throw new Error(`不認得的參數 ${a}\n用法：mkdisk.mjs --esp <目錄> -o <輸出.img> [--size MiB] [--label ZETON] [--duet <目錄> [--duet-boot <檔案>]]`);
  }
  if (!opt.esp || !opt.out) throw new Error('用法：mkdisk.mjs --esp <目錄> -o <輸出.img> [--size MiB] [--label ZETON] [--duet <目錄> [--duet-boot <檔案>]]');
  const tree = readTree(opt.esp);
  let duet = null;
  if (opt.duet) {
    // OpenDuet（boot0、boot1f32、bootx64）或 Zeton DUET（os/boot/duet 的 boot0.bin、boot1f32.bin）
    const rd = (...names) => {
      for (const n of names) {
        const p = join(opt.duet, n);
        if (existsSync(p)) return new Uint8Array(readFileSync(p));
      }
      throw new Error(`--duet 目錄裡沒有 ${names.join(' 或 ')}（OpenCore 的 Utilities/LegacyBoot，或 os/boot/duet）`);
    };
    duet = { boot0: rd('boot0', 'boot0.bin'), boot1f32: rd('boot1f32', 'boot1f32.bin') };
    addDuetFiles(tree, opt.duetBoot ? new Uint8Array(readFileSync(opt.duetBoot)) : rd('bootx64', 'boot.bin'));
  }
  const { disk, info } = buildDisk(tree, { sizeMiB: opt.size, label: opt.label, duet });
  writeFileSync(opt.out, disk);
  console.log(`${opt.out}：${opt.size} MiB，GPT＋FAT32 ESP（LBA ${info.partStart}，${info.clusters} 簇，用了 ${info.usedClusters}）${duet ? `，已裝 DUET 開機碼（boot0、boot1f32、boot），EFI/OC/OpenCore.efi ← ${tree.ocFrom}` : ''}`);
}

if (process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1]) {
  try { main(process.argv.slice(2)); } catch (e) { console.error(`zeton-mkdisk：${e.message}`); process.exit(1); }
}
