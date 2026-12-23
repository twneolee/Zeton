#![no_std]

pub trait ArchVSpace {
    unsafe fn create_process_vspace(
        stack_pa: usize,
        shm_pa: usize,
        telem_pa: usize,
        shm_writable: bool,
    ) -> usize;

    unsafe fn map_user_page(root_pa: usize, va: usize, pa: usize, writable: bool);
    unsafe fn unmap_user_page(root_pa: usize, va: usize) -> Option<usize>;
    unsafe fn switch_vspace(root_pa: usize);
}

pub trait ArchConsole {
    fn putchar(ch: u8);
    fn try_getchar() -> Option<u8>;
}

pub struct CurrentArch;
