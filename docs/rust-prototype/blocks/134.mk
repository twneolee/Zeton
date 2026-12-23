# 完整納編的 User Space 核心隔離服務群
USER_CRATES = -p z-init -p z-hald -p z-npud -p z-agentd -p z-actd -p z-linux-shim

# x86_64 InitRD 完整打包清單（ARM64 與 RISC-V 64 同步對應）
pack-initrd-x86: build-x86
	python3 tools/pack_initrd.py $(INITRD_X86_IMG) \
		z-init:$(BUILD_DIR)/$(TARGET_X86)/release/z-init \
		z-hald:$(BUILD_DIR)/$(TARGET_X86)/release/z-hald \
		z-npud:$(BUILD_DIR)/$(TARGET_X86)/release/z-npud \
		z-agentd:$(BUILD_DIR)/$(TARGET_X86)/release/z-agentd \
		z-actd:$(BUILD_DIR)/$(TARGET_X86)/release/z-actd \
		z-linux-shim:$(BUILD_DIR)/$(TARGET_X86)/release/z-linux-shim
