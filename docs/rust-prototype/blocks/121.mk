# 共用 User Space 服務套件清單 (全部內建 SCXML 狀態機)
USER_CRATES = -p z-init -p z-npud -p z-agentd -p z-linux-shim

# 打包進 x86_64 InitRD 映像（ARM64 與 RISC-V 64 同理加入對應 ELF 路徑）
pack-initrd-x86: build-x86
	python3 tools/pack_initrd.py $(INITRD_X86_IMG) \
		z-init:$(BUILD_DIR)/$(TARGET_X86)/release/z-init \
		z-npud:$(BUILD_DIR)/$(TARGET_X86)/release/z-npud \
		z-agentd:$(BUILD_DIR)/$(TARGET_X86)/release/z-agentd \
		z-linux-shim:$(BUILD_DIR)/$(TARGET_X86)/release/z-linux-shim
