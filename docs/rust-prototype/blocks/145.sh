python -c "open('target/zeron-bios.img','wb').write((open('target/bios_stage1.bin','rb').read() + open('target/zeron-kernel-bios.bin','rb').read()).ljust(10*1024*1024, b'\x00'))"
