#include "arkm/kernel.h"

arkm_x7_ac97_t arkm_x7_ac97 = {0};

spinlock_t arkm_x7_ac97_lock = 0;

typedef struct {
    uint32_t addr;
    uint32_t ctl_len;
} arkm_x7_ac97_bdle_t;

static uint16_t arkm_x7_ac97_mix_read(uint16_t reg) {
    return inw((uint16_t)(arkm_x7_ac97.mix_base + reg));
}

static void arkm_x7_ac97_mix_write(uint16_t reg, uint16_t value) {
    outw((uint16_t)(arkm_x7_ac97.mix_base + reg), value);
}

static uint8_t arkm_x7_ac97_bm_read8(uint16_t reg) {
    return inb((uint16_t)(arkm_x7_ac97.bm_base + reg));
}

static void arkm_x7_ac97_bm_write8(uint16_t reg, uint8_t value) {
    outb((uint16_t)(arkm_x7_ac97.bm_base + reg), value);
}

static uint16_t arkm_x7_ac97_bm_read16(uint16_t reg) {
    return inw((uint16_t)(arkm_x7_ac97.bm_base + reg));
}

static void arkm_x7_ac97_bm_write32(uint16_t reg, uint32_t value) {
    outd((uint16_t)(arkm_x7_ac97.bm_base + reg), value);
}

static void arkm_x7_ac97_snapshot_bm(void) {
    arkm_x7_ac97.last_sr = arkm_x7_ac97_bm_read16(ARKM_XAC97_BM_PO_SR);
    arkm_x7_ac97.last_picb = arkm_x7_ac97_bm_read16(ARKM_XAC97_BM_PO_PICB);
    arkm_x7_ac97.last_civ = arkm_x7_ac97_bm_read8(ARKM_XAC97_BM_PO_CIV);
    arkm_x7_ac97.last_lvi = arkm_x7_ac97_bm_read8(ARKM_XAC97_BM_PO_LVI);
    arkm_x7_ac97.last_cr = arkm_x7_ac97_bm_read8(ARKM_XAC97_BM_PO_CR);
}

static void arkm_x7_ac97_apply_volume(uint8_t percent) {
    if (percent > 100U) percent = 100U;
    uint32_t attenuation = ((uint32_t)(100U - percent) * 31U + 50U) / 100U;
    uint16_t value = (uint16_t)((attenuation << 8) | attenuation);
    /* Volume fields are attenuation values: 0 is 0 dB maximum, 31 is the
     * quietest unmuted step.  Bit 15 stays clear so both paths are unmuted. */
    arkm_x7_ac97_mix_write(ARKM_XAC97_MIX_MASTER_VOL, value);
    arkm_x7_ac97_mix_write(ARKM_XAC97_MIX_PCM_OUT_VOL, value);
    arkm_x7_ac97.master_vol = value;
    arkm_x7_ac97.pcm_vol = value;
}

static int arkm_x7_ac97_find_pci(uint8_t* bus_out, uint8_t* slot_out, uint8_t* func_out,
                                 uint16_t* vendor_out, uint16_t* device_out,
                                 uint16_t* mix_out, uint16_t* bm_out) {
    for (uint32_t bus = 0U; bus < 256U; bus++) {
        for (uint32_t slot = 0U; slot < 32U; slot++) {
            uint16_t v0 = pci_config_read_word((uint8_t)bus, (uint8_t)slot, 0U, 0x00U);
            if (v0 == 0xFFFFU) continue;
            uint16_t header = pci_config_read_word((uint8_t)bus, (uint8_t)slot, 0U, 0x0EU);
            uint32_t funcs = (header & 0x80U) ? 8U : 1U;
            for (uint32_t func = 0U; func < funcs; func++) {
                uint8_t b = (uint8_t)bus, s = (uint8_t)slot, f = (uint8_t)func;
                uint16_t vendor = pci_config_read_word(b, s, f, 0x00U);
                if (vendor == 0xFFFFU) continue;
                uint32_t cls = pci_config_read_dword(b, s, f, 0x08U);
                if (((cls >> 24) & 0xFFU) != ARKM_XAC97_PCI_CLASS ||
                    ((cls >> 16) & 0xFFU) != ARKM_XAC97_PCI_SUBCLASS) continue;
                uint32_t bar0 = pci_config_read_dword(b, s, f, ARKM_XAC97_PCI_BAR0);
                uint32_t bar1 = pci_config_read_dword(b, s, f, ARKM_XAC97_PCI_BAR1);
                if ((bar0 & 1U) == 0U || (bar1 & 1U) == 0U) continue;
                uint32_t mix_full = bar0 & ~3U;
                uint32_t bm_full = bar1 & ~3U;
                if (!mix_full || !bm_full ||
                    mix_full > 0xFFFFU || bm_full > 0xFFFFU) continue;
                *bus_out = b;
                *slot_out = s;
                *func_out = f;
                *vendor_out = vendor;
                *device_out = pci_config_read_word(b, s, f, 0x02U);
                *mix_out = (uint16_t)mix_full;
                *bm_out = (uint16_t)bm_full;
                return 1;
            }
        }
    }
    return 0;
}

int arkm_x7_ac97_configure(void) {
    /* Reuse a configured controller and its DMA buffers. Stop is not unload. */
    if (arkm_x7_ac97.active) return 1;
    arkm_x7_ac97_free();
    arkm_x7_ac97.fail_stage = 1U;

    uint8_t b = 0U, s = 0U, f = 0U;
    uint16_t vendor = 0U, device = 0U, mix = 0U, bm = 0U;
    if (!arkm_x7_ac97_find_pci(&b, &s, &f, &vendor, &device, &mix, &bm)) {
        arkm_x7_ac97.fail_stage = 1U;
        return 0;
    }
    arkm_x7_ac97.bus = b;
    arkm_x7_ac97.slot = s;
    arkm_x7_ac97.func = f;
    arkm_x7_ac97.vendor = vendor;
    arkm_x7_ac97.device = device;
    arkm_x7_ac97.mix_base = mix;
    arkm_x7_ac97.bm_base = bm;

    /* AC'97 uses two I/O BARs (mixer and bus master), not an MMIO BAR. */
    arkm_x7_ac97.fail_stage = 2U;
    uint16_t cmd = pci_config_read_word(b, s, f, 0x04U);
    uint16_t io_cmd = (uint16_t)(cmd | ARKM_XAC97_PCI_CMD_IO);
    if (io_cmd != cmd) pci_config_write_word(b, s, f, 0x04U, io_cmd);
    cmd = pci_config_read_word(b, s, f, 0x04U);
    if ((cmd & ARKM_XAC97_PCI_CMD_IO) == 0U) return 0;
    arkm_x7_ac97.command = cmd;

    arkm_x7_ac97.fail_stage = 3U;
    arkm_x7_ac97_mix_write(ARKM_XAC97_MIX_RESET, 0U);
    (void)arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_VENDOR_ID1);
    arkm_x7_ac97.vendor_id1 = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_VENDOR_ID1);
    arkm_x7_ac97.vendor_id2 = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_VENDOR_ID2);
    arkm_x7_ac97.ext_audio_id = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_EXT_AUDIO_ID);
    arkm_x7_ac97.fail_stage = 4U;
    if (arkm_x7_ac97.vendor_id1 == 0xFFFFU || arkm_x7_ac97.vendor_id1 == 0U)
        return 0;

    arkm_x7_ac97.fail_stage = 5U;
    uint16_t eacs = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_EXT_AUDIO_CTL);
    eacs = (uint16_t)(eacs | ARKM_XAC97_EXT_VRA | ARKM_XAC97_EXT_VRM);
    arkm_x7_ac97_mix_write(ARKM_XAC97_MIX_EXT_AUDIO_CTL, eacs);
    arkm_x7_ac97_mix_write(ARKM_XAC97_MIX_FRONT_DAC_RATE, ARKM_XAC97_RATE_48000);
    arkm_x7_ac97.ext_audio_ctrl = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_EXT_AUDIO_CTL);
    arkm_x7_ac97.sample_rate = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_FRONT_DAC_RATE);
    if (arkm_x7_ac97.sample_rate == 0U)
        arkm_x7_ac97.sample_rate = ARKM_XAC97_RATE_48000;

    arkm_x7_ac97.fail_stage = 6U;
    arkm_x7_ac97_mix_write(ARKM_XAC97_MIX_POWERDOWN, 0U);
    arkm_x7_ac97.powerdown = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_POWERDOWN);
    arkm_x7_ac97_apply_volume(100U);

    arkm_x7_ac97.fail_stage = 7U;
    arkm_x7_ac97.bdl = pmm_alloc_page();
    for (uint32_t pg = 0U; pg < ARKM_X7_AC97_PAGES; pg++)
        arkm_x7_ac97.audio_pages[pg] = pmm_alloc_page();
    int alloc_failed = (arkm_x7_ac97.bdl == NULL);
    for (uint32_t pg = 0U; pg < ARKM_X7_AC97_PAGES; pg++)
        if (arkm_x7_ac97.audio_pages[pg] == NULL) alloc_failed = 1;
    if (alloc_failed) {
        arkm_x7_ac97_free();
        arkm_x7_ac97.fail_stage = 7U;
        return 0;
    }

    memset(arkm_x7_ac97.bdl, 0, PAGE_SIZE);
    arkm_x7_ac97.fail_stage = 8U;
    uint64_t dma = 0ULL;
    if (!arkm_iommu_prepare_dma(b, s, f, (uint64_t)arkm_x7_ac97.bdl,
                                PAGE_SIZE, 3U, &dma) ||
        dma == 0ULL || dma > 0xFFFFFFFFULL) {
        arkm_x7_ac97_free();
        arkm_x7_ac97.fail_stage = 8U;
        return 0;
    }
    arkm_x7_ac97.bdl_dma = (uint32_t)dma;
    for (uint32_t pg = 0U; pg < ARKM_X7_AC97_PAGES; pg++) {
        dma = 0ULL;
        if (!arkm_iommu_prepare_dma(b, s, f,
                                    (uint64_t)arkm_x7_ac97.audio_pages[pg],
                                    PAGE_SIZE, 3U, &dma) ||
            dma == 0ULL || dma > 0xFFFFFFFFULL) {
            arkm_x7_ac97_free();
            arkm_x7_ac97.fail_stage = 8U;
            return 0;
        }
        arkm_x7_ac97.page_dma[pg] = (uint32_t)dma;
    }

    /* Fill each page with the same 48 kHz stereo 16-bit test tone used by
     * the HDA path. The final frame is silent so the AC'97 last-sample
     * buffer-underrun policy holds silence after the BDL is consumed. */
    uint32_t phase = 0U;
    for (uint32_t pg = 0U; pg < ARKM_X7_AC97_PAGES; pg++) {
        int16_t* samples = (int16_t*)arkm_x7_ac97.audio_pages[pg];
        for (uint32_t i = 0U; i < PAGE_SIZE / 4U; i++) {
            phase += 600U;
            uint8_t top = (uint8_t)(phase >> 8);
            int16_t sm = (int16_t)(((int32_t)top - 128) * 180);
            samples[i * 2U] = sm;
            samples[i * 2U + 1U] = sm;
        }
    }
    int16_t* tail = (int16_t*)arkm_x7_ac97.audio_pages[ARKM_X7_AC97_PAGES - 1U];
    tail[PAGE_SIZE / 2U - 2U] = 0;
    tail[PAGE_SIZE / 2U - 1U] = 0;

    /* QEMU/Ich AC'97 BDL entries: 32-bit DMA address followed by a control
     * word whose low 16 bits are the buffer length in 16-bit samples. */
    arkm_x7_ac97_bdle_t* bdl = (arkm_x7_ac97_bdle_t*)arkm_x7_ac97.bdl;
    for (uint32_t pg = 0U; pg < ARKM_X7_AC97_PAGES; pg++) {
        bdl[pg].addr = arkm_x7_ac97.page_dma[pg];
        uint32_t flags = (pg == ARKM_X7_AC97_PAGES - 1U) ?
            (ARKM_XAC97_BD_IOC | ARKM_XAC97_BD_BUP) : 0U;
        bdl[pg].ctl_len = flags | (uint32_t)(PAGE_SIZE / 2U);
    }
    __asm__ volatile("mfence" ::: "memory");

    /* DMA pages are mapped before bus mastering is enabled. */
    arkm_x7_ac97.fail_stage = 9U;
    cmd = pci_config_read_word(b, s, f, 0x04U);
    uint16_t bm_cmd = (uint16_t)(cmd | ARKM_XAC97_PCI_CMD_IO | ARKM_XAC97_PCI_CMD_BM);
    if (bm_cmd != cmd) pci_config_write_word(b, s, f, 0x04U, bm_cmd);
    cmd = pci_config_read_word(b, s, f, 0x04U);
    if ((cmd & (ARKM_XAC97_PCI_CMD_IO | ARKM_XAC97_PCI_CMD_BM)) !=
        (ARKM_XAC97_PCI_CMD_IO | ARKM_XAC97_PCI_CMD_BM)) {
        arkm_x7_ac97_free();
        arkm_x7_ac97.fail_stage = 9U;
        return 0;
    }
    arkm_x7_ac97.command = cmd;

    arkm_x7_ac97.fail_stage = 10U;
    arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_CR, 0U);
    arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_CR, (uint8_t)ARKM_XAC97_BM_CR_RR);
    arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_SR, (uint8_t)ARKM_XAC97_BM_SR_CLEAR);
    arkm_x7_ac97_snapshot_bm();

    arkm_x7_ac97.playing = 0U;
    arkm_x7_ac97.fail_stage = 0U;
    arkm_x7_ac97.active = 1U;
    return 1;
}

int arkm_x7_ac97_play(uint8_t play) {
    uint64_t flags;
    arkm_lock_irqsave(&arkm_x7_ac97_lock, &flags);
    if (!arkm_x7_ac97.active) {
        arkm_unlock_irqrestore(&arkm_x7_ac97_lock, flags);
        return 0;
    }
    if (play) {
        /* Quiesce and reset the PO bus-master channel before loading the BDL. */
        arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_CR, 0U);
        arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_CR, (uint8_t)ARKM_XAC97_BM_CR_RR);
        arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_SR, (uint8_t)ARKM_XAC97_BM_SR_CLEAR);
        arkm_x7_ac97_bm_write32(ARKM_XAC97_BM_PO_BDBAR, arkm_x7_ac97.bdl_dma);
        arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_LVI,
                               (uint8_t)(ARKM_X7_AC97_PAGES - 1U));
        __asm__ volatile("mfence" ::: "memory");
        arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_CR,
                               (uint8_t)ARKM_XAC97_BM_CR_RPBM);
        for (uint32_t i = 0U; i < 10000U; i++) {
            uint16_t sr = arkm_x7_ac97_bm_read16(ARKM_XAC97_BM_PO_SR);
            if ((sr & ARKM_XAC97_BM_SR_DCH) == 0U) break;
            __asm__ volatile("pause");
        }
        arkm_x7_ac97.playing =
            ((arkm_x7_ac97_bm_read8(ARKM_XAC97_BM_PO_CR) & ARKM_XAC97_BM_CR_RPBM) != 0U) ? 1U : 0U;
        arkm_x7_ac97_snapshot_bm();
        int ok = arkm_x7_ac97.playing ? 1 : 0;
        arkm_unlock_irqrestore(&arkm_x7_ac97_lock, flags);
        return ok;
    }
    arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_CR, 0U);
    arkm_x7_ac97_bm_write8(ARKM_XAC97_BM_PO_SR, (uint8_t)ARKM_XAC97_BM_SR_CLEAR);
    arkm_x7_ac97.playing = 0U;
    arkm_x7_ac97_snapshot_bm();
    arkm_unlock_irqrestore(&arkm_x7_ac97_lock, flags);
    return 1;
}

int arkm_x7_ac97_set_volume(uint8_t percent) {
    uint64_t flags;
    arkm_lock_irqsave(&arkm_x7_ac97_lock, &flags);
    if (!arkm_x7_ac97.active) {
        arkm_unlock_irqrestore(&arkm_x7_ac97_lock, flags);
        return 0;
    }
    arkm_x7_ac97_apply_volume(percent);
    arkm_unlock_irqrestore(&arkm_x7_ac97_lock, flags);
    return 1;
}

void arkm_x7_ac97_refresh(void) {
    uint64_t flags;
    arkm_lock_irqsave(&arkm_x7_ac97_lock, &flags);
    if (arkm_x7_ac97.active) {
        arkm_x7_ac97.master_vol = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_MASTER_VOL);
        arkm_x7_ac97.pcm_vol = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_PCM_OUT_VOL);
        arkm_x7_ac97.ext_audio_ctrl = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_EXT_AUDIO_CTL);
        arkm_x7_ac97.sample_rate = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_FRONT_DAC_RATE);
        arkm_x7_ac97.powerdown = arkm_x7_ac97_mix_read(ARKM_XAC97_MIX_POWERDOWN);
        arkm_x7_ac97_snapshot_bm();
    }
    arkm_unlock_irqrestore(&arkm_x7_ac97_lock, flags);
}

void arkm_x7_ac97_free(void) {
    if (arkm_x7_ac97.bdl) pmm_free_page(arkm_x7_ac97.bdl);
    for (uint32_t pg = 0U; pg < ARKM_X7_AC97_PAGES; pg++)
        if (arkm_x7_ac97.audio_pages[pg]) pmm_free_page(arkm_x7_ac97.audio_pages[pg]);
    memset(&arkm_x7_ac97, 0, sizeof(arkm_x7_ac97));
}

const char* arkm_x7_ac97_status_name(void) {
    if (arkm_x7_ac97.active) return arkm_x7_ac97.playing ? "PLAYING" : "READY";
    if (arkm_x7_ac97.fail_stage) return "X7 AC97 PROBE FAILED";
    return "NOT INITIALIZED";
}
