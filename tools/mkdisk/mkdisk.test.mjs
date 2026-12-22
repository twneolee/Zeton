// zeton-mkdisk 測試：node --test tools/mkdisk/
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { buildDisk, addDuetFiles } from './mkdisk.mjs';
import { readDisk, walk } from './read.mjs';

const bytes = (n, seed) => Uint8Array.from({ length: n }, (_, i) => (i * 31 + seed) & 255);
const file = (name, data) => ({ name, data });
const dir = (name, children) => ({ name, dir: true, children });

function sampleTree() {
  const many = Array.from({ length: 40 }, (_, i) => file(`module-number-${String(i).padStart(2, '0')}.scxml`, bytes(100 + i, i)));
  return dir('', [
    dir('EFI', [dir('BOOT', [file('BOOTX64.EFI', bytes(83456, 1))])]),
    dir('Zeton', [
      file('kernel.elf', bytes(49960, 2)),
      file('kernel.statemap', bytes(744, 3)),
      file('empty.txt', new Uint8Array(0)),
      file('longname1.txt', bytes(10, 4)),
      file('longname2.txt', bytes(11, 5)),
      dir('modules', many),
    ]),
    ...Array.from({ length: 30 }, (_, i) => file(`Root File ${i}.bin`, bytes(600, 9 + i))), // 根目錄超過一簇
  ]);
}

const flat = (nodes) => Object.fromEntries(walk(nodes).map(({ path, node }) => [path, node.dir ? 'dir' : Buffer.from(node.data).toString('hex')]));

test('GPT＋FAT32：寫進去的目錄樹讀得回來（長檔名、小寫 8.3、空檔、多簇目錄、根目錄超過一簇）', () => {
  const tree = sampleTree();
  const { disk, info } = buildDisk(structuredClone(tree), { sizeMiB: 64 });
  assert.equal(disk.length, 64 * 1024 * 1024);
  assert.ok(info.clusters >= 65525);
  const r = readDisk(disk);
  assert.equal(r.start, 2048);
  assert.deepEqual(flat(r.fs.root), flat(tree.children));
  const all = walk(r.fs.root);
  // kernel.elf 是小寫 8.3：短名 KERNEL.ELF 加小寫旗標，不用長檔名
  assert.equal(all.find((x) => x.path === 'Zeton/kernel.elf').node.short, 'kernel.elf');
  // 長檔名的短名不重複
  const shorts = all.filter((x) => x.path.startsWith('Zeton/longname')).map((x) => x.node.short);
  assert.equal(new Set(shorts).size, 2);
  assert.match(shorts[0], /~\d/);
});

test('輸出可重現：同樣的輸入 → 一模一樣的映像', () => {
  const a = buildDisk(sampleTree(), { sizeMiB: 40 }).disk, b = buildDisk(sampleTree(), { sizeMiB: 40 }).disk;
  assert.equal(Buffer.compare(Buffer.from(a), Buffer.from(b)), 0);
});

test('分割區太小（FAT32 不夠 65525 簇）→ 錯誤', () => {
  assert.throws(() => buildDisk(sampleTree(), { sizeMiB: 16 }), /65525/);
});

test('--duet：boot0 進 MBR（保留分割表）、boot1f32 進 ESP 開機磁區（保留 BPB）、根目錄 boot、EFI/OC/OpenCore.efi', () => {
  const boot0 = bytes(512, 0x40), boot1f32 = bytes(512, 0x80);
  boot1f32[510] = 0x55; boot1f32[511] = 0xaa;
  const bootx64 = bytes(300000, 7);
  const tree = addDuetFiles(sampleTree(), bootx64);
  const plain = buildDisk(structuredClone(tree), { sizeMiB: 64 }).disk;
  const { disk } = buildDisk(tree, { sizeMiB: 64, duet: { boot0, boot1f32 } });
  assert.deepEqual(disk.subarray(0, 440), boot0.subarray(0, 440));
  assert.deepEqual(disk.subarray(440, 512), plain.subarray(440, 512), '磁碟簽章、分割表、55AA 不變');
  const r = readDisk(disk); // GPT、FAT32 還是讀得懂（BPB 沒被蓋掉）
  const pbr = r.fs.bootSector;
  assert.deepEqual(pbr.subarray(0, 3), boot1f32.subarray(0, 3));
  assert.deepEqual(pbr.subarray(90), boot1f32.subarray(90));
  assert.deepEqual(pbr.subarray(3, 90), plain.subarray(2048 * 512 + 3, 2048 * 512 + 90));
  assert.deepEqual(r.fs.backup, pbr, '備份開機磁區一樣');
  const all = walk(r.fs.root);
  const boot = all.find((x) => x.path === 'boot');
  assert.equal(boot.node.short, 'boot');
  assert.deepEqual(boot.node.data, bootx64);
  const oc = all.find((x) => x.path === 'EFI/OC/OpenCore.efi');
  assert.deepEqual(oc.node.data, all.find((x) => x.path === 'EFI/BOOT/BOOTX64.EFI').node.data);
});

test('--duet：ESP 上有 EFI/Zeton/bootmgr.efi → OpenCore.efi 放開機管理程式（DUET 開起來先出選單）', () => {
  const t = sampleTree(), bm = bytes(5000, 3);
  t.children.find((c) => c.name === 'EFI').children.push(dir('Zeton', [{ name: 'bootmgr.efi', data: bm }]));
  const tree = addDuetFiles(t, bytes(100, 1));
  assert.equal(tree.ocFrom, 'EFI/Zeton/bootmgr.efi');
  const all = walk(readDisk(buildDisk(tree, { sizeMiB: 64 }).disk).fs.root);
  assert.deepEqual(all.find((x) => x.path === 'EFI/OC/OpenCore.efi').node.data, bm);
  assert.equal(addDuetFiles(sampleTree(), bytes(100, 1)).ocFrom, 'EFI/BOOT/BOOTX64.EFI');
});

test('--duet：沒有 BOOTX64.EFI → 錯誤', () => {
  assert.throws(() => addDuetFiles(dir('', [dir('Zeton', [])]), bytes(10, 1)), /BOOTX64/);
});
