#![no_std]

/// 跨三架構統一的 Linux 常用系統呼叫編號對照表
pub mod linux_nr {
    #[cfg(target_arch = "x86_64")]
    pub const READ: usize    = 0;
    #[cfg(target_arch = "x86_64")]
    pub const WRITE: usize   = 1;
    #[cfg(target_arch = "x86_64")]
    pub const OPENAT: usize  = 257;
    #[cfg(target_arch = "x86_64")]
    pub const CLOSE: usize   = 3;
    #[cfg(target_arch = "x86_64")]
    pub const MMAP: usize    = 9;
    #[cfg(target_arch = "x86_64")]
    pub const IOCTL: usize   = 16;
    #[cfg(target_arch = "x86_64")]
    pub const EXIT_GROUP: usize = 231;

    // ARM64 與 RISC-V 64 皆採用 Linux asm-generic 標準編號表
    #[cfg(any(target_arch = "aarch64", target_arch = "riscv64"))]
    pub const READ: usize    = 63;
    #[cfg(any(target_arch = "aarch64", target_arch = "riscv64"))]
    pub const WRITE: usize   = 64;
    #[cfg(any(target_arch = "aarch64", target_arch = "riscv64"))]
    pub const OPENAT: usize  = 56;
    #[cfg(any(target_arch = "aarch64", target_arch = "riscv64"))]
    pub const CLOSE: usize   = 57;
    #[cfg(any(target_arch = "aarch64", target_arch = "riscv64"))]
    pub const MMAP: usize    = 222;
    #[cfg(any(target_arch = "aarch64", target_arch = "riscv64"))]
    pub const IOCTL: usize   = 29;
    #[cfg(any(target_arch = "aarch64", target_arch = "riscv64"))]
    pub const EXIT_GROUP: usize = 94;
}

/// 檔案描述符虛擬映射類型（將 Linux FD 橋接到 ZeroN 原生服務）
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum VirtualFdKind {
    Unused,
    StdConsole,      // fd 0/1/2 -> 轉發至 ZeroN 螢幕看板或 UART
    NeuralNpuDevice, // open("/dev/npu0") -> 自動重導向至 Neural Translator (/ai/llm/reasoner)！
    TensorPoolShm,   // 映射至 z-tensor-pool 零拷貝共享記憶體
}

pub struct LinuxSandboxEnv {
    pub guest_tcb_cap: usize,
    pub guest_vspace_cap: usize,
    pub fd_table: [VirtualFdKind; 32],
    pub next_mmap_va: usize,
    pub exit_code: Option<isize>,
}

impl LinuxSandboxEnv {
    pub fn new(tcb_cap: usize, vspace_cap: usize) -> Self {
        let mut fd_table = [VirtualFdKind::Unused; 32];
        fd_table[0] = VirtualFdKind::StdConsole; // stdin
        fd_table[1] = VirtualFdKind::StdConsole; // stdout
        fd_table[2] = VirtualFdKind::StdConsole; // stderr

        Self {
            guest_tcb_cap: tcb_cap,
            guest_vspace_cap: vspace_cap,
            fd_table,
            next_mmap_va: 0x0000_2000_0000, // 預設從 512MB 處開始配置匿名記憶體
            exit_code: None,
        }
    }

    /// 核心翻譯函式：將 Linux Syscall 與 6 個參數翻譯為 ZeroN 原生操作，回傳 Linux 格式結果 (負數代表 -errno)
    pub fn dispatch_linux_syscall(&mut self, nr: usize, args: [usize; 6]) -> isize {
        match nr {
            linux_nr::WRITE => self.sys_write(args[0], args[1], args[2]),
            linux_nr::OPENAT => self.sys_openat(args[0] as isize, args[1], args[2]),
            linux_nr::MMAP => self.sys_mmap(args[0], args[1], args[2], args[3], args[4] as isize, args[5]),
            linux_nr::IOCTL => self.sys_ioctl(args[0], args[1], args[2]),
            linux_nr::CLOSE => self.sys_close(args[0]),
            linux_nr::EXIT_GROUP => {
                self.exit_code = Some(args[0] as isize);
                0
            }
            _ => -38, // -ENOSYS (Function not implemented)
        }
    }

    /// 1. 轉譯 Linux `write(fd, buf_va, count)`
    fn sys_write(&self, fd: usize, _buf_va: usize, count: usize) -> isize {
        if fd >= self.fd_table.len() {
            return -9; // -EBADF
        }
        match self.fd_table[fd] {
            VirtualFdKind::StdConsole => {
                // 透過 Fastpath IPC 將字串緩衝區指標傳給 z-init 螢幕看板或早期序列埠輸出
                // unsafe { sys_ipc_send(CONSOLE_EP_CAP, &[fd, buf_va, count, 0, 0, 0, 0]); }
                count as isize
            }
            VirtualFdKind::NeuralNpuDevice => {
                // 若 Linux 程式直接對 /dev/npu0 寫入 Prompt 或張量，直接送進 z-npud！
                count as isize
            }
            _ => -9,
        }
    }

    /// 2. 轉譯 Linux `openat(dirfd, pathname_va, flags)` — 攔截 AI 裝置路徑！
    fn sys_openat(&mut self, _dirfd: isize, pathname_va: usize, _flags: usize) -> isize {
        // 讀取 Guest 記憶體中的路徑字串（實際實作會透過共享頁框安全讀取）
        let path_bytes = unsafe { core::slice::from_raw_parts(pathname_va as *const u8, 16) };

        let kind = if path_bytes.starts_with(b"/dev/npu") {
            // 魔法橋接：未修改的 Linux 程式以為自己在開 /dev/npu0，實際上直接連通 ZeroN AI 服務！
            VirtualFdKind::NeuralNpuDevice
        } else {
            return -2; // -ENOENT
        };

        for (fd, slot) in self.fd_table.iter_mut().enumerate() {
            if *slot == VirtualFdKind::Unused {
                *slot = kind;
                return fd as isize;
            }
        }
        -24 // -EMFILE
    }

    /// 3. 轉譯 Linux `mmap(addr, len, prot, flags, fd, offset)` — 直通 z-tensor-pool 零拷貝！
    fn sys_mmap(
        &mut self,
        addr: usize,
        len: usize,
        _prot: usize,
        _flags: usize,
        fd: isize,
        _offset: usize,
    ) -> isize {
        let aligned_len = (len + 4095) & !4095;
        let target_va = if addr == 0 {
            let va = self.next_mmap_va;
            self.next_mmap_va += aligned_len;
            va
        } else {
            addr
        };

        if fd >= 0 && (fd as usize) < self.fd_table.len()
            && self.fd_table[fd as usize] == VirtualFdKind::NeuralNpuDevice
        {
            // 若 Linux 程式對 /dev/npu0 呼叫 mmap，直接把 z-tensor-pool 的實體連續頁框映射進來！
            // unsafe { sys_vspace_map(self.guest_vspace_cap, target_va, TENSOR_POOL_FRAME_CAP); }
        } else {
            // 一般匿名記憶體配置 (malloc 底層呼叫)：向 z-init 申請實體頁框並映射進 Guest VSpace
        }

        target_va as isize
    }

    /// 4. 轉譯 Linux `ioctl(fd, request, argp)` — 將 NPU 推論控制指令轉為 Fastpath IPC！
    fn sys_ioctl(&self, fd: usize, _request: usize, argp: usize) -> isize {
        if fd < self.fd_table.len() && self.fd_table[fd] == VirtualFdKind::NeuralNpuDevice {
            // 直接把 argp 指向的張量槽位編號透過 64-Byte Fastpath IPC 送給 z-npud 執行推論！
            // unsafe { sys_ipc_call(NPUD_EP_CAP, &[argp, 0, 0, 0, 0, 0, 0]); }
            return 0;
        }
        -25 // -ENOTTY
    }

    fn sys_close(&mut self, fd: usize) -> isize {
        if fd < self.fd_table.len() && self.fd_table[fd] != VirtualFdKind::Unused {
            self.fd_table[fd] = VirtualFdKind::Unused;
            0
        } else {
            -9
        }
    }
}
