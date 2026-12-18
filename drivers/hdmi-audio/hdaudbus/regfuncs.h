static inline UINT8 read8(PVOID addr) {
	return READ_REGISTER_UCHAR((PUCHAR)addr);
}

static inline void write8(PVOID addr, UINT8 data) {
	WRITE_REGISTER_UCHAR((PUCHAR)addr, (UCHAR)data);
}

static inline UINT16 read16(PVOID addr) {
	return READ_REGISTER_USHORT((PUSHORT)addr);
}

static inline void write16(PVOID addr, UINT16 data) {
	WRITE_REGISTER_USHORT((PUSHORT)addr, (USHORT)data);
}

static inline UINT32 read32(PVOID addr) {
	return READ_REGISTER_ULONG((PULONG)addr);
}

static inline void write32(PVOID addr, UINT32 data) {
	WRITE_REGISTER_ULONG((PULONG)addr, (ULONG)data);
}

static inline void pci_read_cfg_byte(PBUS_INTERFACE_STANDARD pciInterface, UINT reg, BYTE* data) {
	pciInterface->GetBusData(pciInterface->Context, PCI_WHICHSPACE_CONFIG, data, reg, sizeof(BYTE));
}

static inline void pci_read_cfg_word(PBUS_INTERFACE_STANDARD pciInterface, UINT reg, UINT16* data) {
	pciInterface->GetBusData(pciInterface->Context, PCI_WHICHSPACE_CONFIG, data, reg, sizeof(UINT16));
}

static inline void pci_read_cfg_dword(PBUS_INTERFACE_STANDARD pciInterface, UINT reg, UINT32* data) {
	pciInterface->GetBusData(pciInterface->Context, PCI_WHICHSPACE_CONFIG, data, reg, sizeof(UINT32));
}

static inline void pci_write_cfg_byte(PBUS_INTERFACE_STANDARD pciInterface, UINT reg, BYTE data) {
	pciInterface->SetBusData(pciInterface->Context, PCI_WHICHSPACE_CONFIG, &data, reg, sizeof(BYTE));
}

static inline void pci_write_cfg_word(PBUS_INTERFACE_STANDARD pciInterface, UINT reg, UINT16 data) {
	pciInterface->SetBusData(pciInterface->Context, PCI_WHICHSPACE_CONFIG, &data, reg, sizeof(UINT16));
}

static inline void pci_write_cfg_dword(PBUS_INTERFACE_STANDARD pciInterface, UINT reg, UINT32 data) {
	pciInterface->SetBusData(pciInterface->Context, PCI_WHICHSPACE_CONFIG, &data, reg, sizeof(UINT32));
}

static inline void update_pci_byte(PBUS_INTERFACE_STANDARD pciInterface, UINT reg, BYTE mask, BYTE val) {
	BYTE data;
	pci_read_cfg_byte(pciInterface, reg, &data);
	data &= ~mask;
	data |= (val & mask);
	pci_write_cfg_byte(pciInterface, reg, data);
}

/*
 * ATI SB450/600/700/800/900 and AMD Hudson/FCH southbridges need snoop enabled
 * via PCI config register 0x42 (AZX_SNOOP_TYPE_ATI). AMD/ATI GPU HDMI HDA
 * controllers (e.g. Liverpool2 1002:9921) must NOT touch 0x42.
 */
static inline BOOLEAN hda_is_amd_sb_snoop(UINT16 venId, UINT16 devId) {
	if (venId == VEN_ATI && (devId == 0x437B || devId == 0x4383))
		return TRUE;
	if (venId == VEN_AMD && (devId == 0x780D || devId == 0x157A))
		return TRUE;
	return FALSE;
}

static inline BOOLEAN hda_is_amd_hdmi(UINT16 venId, UINT16 devId) {
	return (venId == VEN_ATI || venId == VEN_AMD) && !hda_is_amd_sb_snoop(venId, devId);
}

/*
 * AMD/ATI HDA controllers only support 40-bit DMA addressing even when GCAP.64OK
 * is set (matches Linux sound/hda/controllers/intel.c).
 */
static inline PHYSICAL_ADDRESS hda_max_dma_addr(const FDO_CONTEXT* fdoCtx) {
	PHYSICAL_ADDRESS maxAddr;
	if (!fdoCtx->is64BitOK) {
		maxAddr.QuadPart = MAXULONG32;
	}
	else if (fdoCtx->venId == VEN_ATI || fdoCtx->venId == VEN_AMD) {
		maxAddr.QuadPart = 0xFFFFFFFFFFULL;
	}
	else {
		maxAddr.QuadPart = MAXULONG64;
	}
	return maxAddr;
}

#define HDA_RATE(base, mult, div) \
	(AC_FMT_BASE_##base##K | (((mult) - 1) << AC_FMT_MULT_SHIFT) | \
	 (((div) - 1) << AC_FMT_DIV_SHIFT))

#define hda_read8(ctx, reg) read8((ctx)->m_BAR0.Base.baseptr + HDA_REG_##reg)
#define hda_write8(ctx, reg, data) write8((ctx)->m_BAR0.Base.baseptr + HDA_REG_##reg, data)
#define hda_update8(ctx, reg, mask, val) hda_write8(ctx, reg, (hda_read8(ctx, reg) & ~(mask)) | (val))
#define hda_read16(ctx, reg) read16((ctx)->m_BAR0.Base.baseptr + HDA_REG_##reg)
#define hda_write16(ctx, reg, data) write16((ctx)->m_BAR0.Base.baseptr + HDA_REG_##reg, data)
#define hda_update16(ctx, reg, mask, val) hda_write16(ctx, reg, (hda_read16(ctx, reg) & ~(mask)) | (val))
#define hda_read32(ctx, reg) read32((ctx)->m_BAR0.Base.baseptr + HDA_REG_##reg)
#define hda_write32(ctx, reg, data) write32((ctx)->m_BAR0.Base.baseptr + HDA_REG_##reg, data)
#define hda_update32(ctx, reg, mask, val) hda_write32(ctx, reg, (hda_read32(ctx, reg) & ~(mask)) | (val))

#define stream_read8(ctx, reg) read8((ctx)->sdAddr + HDA_REG_##reg)
#define stream_write8(ctx, reg, data) write8((ctx)->sdAddr + HDA_REG_##reg, data)
#define stream_update8(ctx, reg, mask, val) stream_write8(ctx, reg, (stream_read8(ctx, reg) & ~(mask)) | (val))
#define stream_read16(ctx, reg) read16((ctx)->sdAddr + HDA_REG_##reg)
#define stream_write16(ctx, reg, data) write16((ctx)->sdAddr + HDA_REG_##reg, data)
#define stream_update16(ctx, reg, mask, val) stream_write16(ctx, reg, (stream_read16(ctx, reg) & ~(mask)) | (val))
#define stream_read32(ctx, reg) read32((ctx)->sdAddr + HDA_REG_##reg)
#define stream_write32(ctx, reg, data) write32((ctx)->sdAddr + HDA_REG_##reg, data)
#define stream_update32(ctx, reg, mask, val) stream_write32(ctx, reg, (stream_read32(ctx, reg) & ~(mask)) | (val))

/* update register macro */
#define hdac_update32(addr, reg, mask, val)		\
	write32(addr + reg, ((read32(addr + reg) & ~(mask)) | (val)))

#define hdac_update16(addr, reg, mask, val)		\
	write16(addr + reg,((read16(addr + reg) & ~(mask)) | (val)))
