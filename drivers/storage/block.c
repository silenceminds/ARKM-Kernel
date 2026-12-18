#include "arkm/kernel.h"

volatile hba_port_t* sata_port = NULL;

spinlock_t arkm_ahci_io_lock = 0;

uint8_t arkm_ahci_read_error_reported = 0U;

uint8_t arkm_ahci_write_error_reported = 0U;

uint8_t arkm_ramdisk_active = 0U;

uint8_t arkm_storage_error_reported = 0U;

spinlock_t arkm_storage_bounce_lock = 0;

spinlock_t arkm_storage_io_lock = 0;

uint8_t* nvme_admin_sq = NULL;

uint8_t* nvme_admin_cq = NULL;

uint8_t* nvme_identify_buf = NULL;

uint8_t* nvme_io_sq = NULL;

uint8_t* nvme_io_cq = NULL;

uint8_t arkm_nvme_pci_bus = 0U;

uint8_t arkm_nvme_pci_slot = 0U;

uint8_t arkm_nvme_pci_func = 0U;

uint64_t nvme_bar_base = 0;

uint16_t nvme_admin_tail = 0;

uint16_t nvme_admin_phase = 1;

uint16_t nvme_io_tail = 0;

uint16_t nvme_io_cq_head = 0;

uint16_t nvme_io_phase = 1;

uint16_t nvme_next_cid = 1;

uint32_t nvme_doorbell_stride = 4;

uint32_t nvme_namespace_id = 1;

uint32_t nvme_block_size = 512;

volatile uint8_t nvme_ready = 0;

spinlock_t nvme_lock = 0;

volatile uint32_t nvme_msi_irq_count = 0;

volatile uint8_t nvme_msi_pending = 0;

advanced_cache_entry_t advanced_page_cache[ADV_PAGE_CACHE];

spinlock_t advanced_cache_lock = 0;

void ahci_port_start(volatile hba_port_t *port) {
    if (!port) return;
    uint32_t spin = 0U;
    while ((port->cmd & 0x8000U) && spin++ < 1000000U)
        __asm__ volatile("pause");
    if (port->cmd & 0x8000U) return;
    port->cmd |= 0x0010U;
    port->cmd |= 0x0001U;
}

void ahci_port_stop(volatile hba_port_t *port) {
    if (!port) return;
    port->cmd &= ~0x0001U;
    port->cmd &= ~0x0010U;
    for (uint32_t spin = 0U; spin < 1000000U &&
         (port->cmd & (0x4000U | 0x8000U)); ++spin)
        __asm__ volatile("pause");
}

int ahci_port_rebase(volatile hba_port_t *port, int port_no, uint8_t bus, uint8_t slot, uint8_t func) {
    (void)port_no;
    if (!port) return 0;

    void *clb_page = NULL;
    void *fb_page = NULL;
    void *cmd_pages[32] = {0};
    ahci_port_stop(port);

    clb_page = pmm_alloc_page();
    fb_page = pmm_alloc_page();
    if (!clb_page || !fb_page) goto fail;
    for (uint32_t i = 0; i < 32U; ++i) {
        cmd_pages[i] = pmm_alloc_page();
        if (!cmd_pages[i]) goto fail;
    }

    memset(clb_page, 0, PAGE_SIZE);
    memset(fb_page, 0, PAGE_SIZE);
    port->clb = (uint32_t)(uintptr_t)clb_page;
    port->clbu = 0U;
    port->fb = (uint32_t)(uintptr_t)fb_page;
    port->fbu = 0U;

    ahci_cmd_header_t *cmdheader = (ahci_cmd_header_t *)clb_page;
    for (uint32_t i = 0; i < 32U; ++i) {
        cmdheader[i].prdtl = 1U;
        cmdheader[i].ctba = (uint32_t)(uintptr_t)cmd_pages[i];
        cmdheader[i].ctbau = 0U;
        memset(cmd_pages[i], 0, PAGE_SIZE);
    }

    if (!arkm_iommu_prepare_dma(bus, slot, func, (uint64_t)clb_page,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(bus, slot, func, (uint64_t)fb_page,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(bus, slot, func,
                                (uint64_t)arkm_ahci_dma_sector,
                                sizeof(arkm_ahci_dma_sector), 3U, NULL)) goto fail;
    for (uint32_t i = 0U; i < 32U; ++i) {
        if (!arkm_iommu_prepare_dma(bus, slot, func,
                                    (uint64_t)cmd_pages[i], PAGE_SIZE,
                                    3U, NULL)) goto fail;
    }
    uint16_t pci_cmd = pci_config_read_word(bus, slot, func, 0x04U);
    pci_config_write_word(bus, slot, func, 0x04U,
                          (uint16_t)(pci_cmd | 0x0006U));

    ahci_port_start(port);
    if ((port->cmd & (0x0010U | 0x0001U)) != (0x0010U | 0x0001U))
        goto fail;
    return 1;

fail:
    ahci_port_stop(port);
    port->clb = 0U; port->clbu = 0U;
    port->fb = 0U; port->fbu = 0U;
    for (uint32_t i = 0; i < 32U; ++i)
        if (cmd_pages[i]) pmm_free_page(cmd_pages[i]);
    if (fb_page) pmm_free_page(fb_page);
    if (clb_page) pmm_free_page(clb_page);
    return 0;
}

int ahci_read_sector_unlocked(uint32_t startlba, uint8_t *buffer) {
    if (!sata_port || !buffer) return 0;

    const uint32_t slot = 0U;
    uint32_t spin = 0U;
    ahci_cmd_header_t *cmdheader =
        (ahci_cmd_header_t *)(uintptr_t)sata_port->clb;
    if (!cmdheader || !cmdheader[slot].ctba ||
        (uint64_t)(uintptr_t)arkm_ahci_dma_sector > 0xFFFFFFFFULL)
        return 0;

    /* The command engine must be ready and slot zero must be idle. */
    while ((sata_port->tfd & (0x80U | 0x08U)) != 0U ||
           (sata_port->ci & (1U << slot)) != 0U) {
        if (++spin > 10000000U) {
            if (!arkm_ahci_read_error_reported) {
                qemu_serial_write("[AHCI] read timed out waiting for command slot/device readiness\n");
                arkm_ahci_read_error_reported = 1U;
            }
            return 0;
        }
        __asm__ volatile("pause" ::: "memory");
    }

    sata_port->is = 0xFFFFFFFFU;   /* write-one-to-clear stale interrupt status */
    sata_port->serr = 0xFFFFFFFFU;

    cmdheader[slot].cfl = (uint8_t)(sizeof(fis_reg_h2d_t) / sizeof(uint32_t));
    cmdheader[slot].a = 0U;
    cmdheader[slot].c = 0U;       /* READ: command-header W bit is clear. */
    cmdheader[slot].prdtl = 1U;
    cmdheader[slot].prdbc = 0U;

    ahci_cmd_tbl_t *cmdtbl =
        (ahci_cmd_tbl_t *)(uintptr_t)cmdheader[slot].ctba;
    memset(cmdtbl, 0, sizeof(ahci_cmd_tbl_t));
    cmdtbl->prdt_entry[0].dba =
        (uint32_t)(uintptr_t)arkm_ahci_dma_sector;
    cmdtbl->prdt_entry[0].dbau = 0U;
    cmdtbl->prdt_entry[0].reserved = 0U;
    cmdtbl->prdt_entry[0].dbc_ioc = 511U | 0x80000000U;

    fis_reg_h2d_t *cmdfis = (fis_reg_h2d_t *)&cmdtbl->cfis;
    cmdfis->fis_type = FIS_TYPE_REG_H2D;
    cmdfis->c = 1U;
    cmdfis->command = 0x25U;      /* READ DMA EXT (0x24 is READ SECTORS EXT/PIO). */
    cmdfis->lba0 = (uint8_t)startlba;
    cmdfis->lba1 = (uint8_t)(startlba >> 8);
    cmdfis->lba2 = (uint8_t)(startlba >> 16);
    cmdfis->device = (uint8_t)(1U << 6);
    cmdfis->lba3 = (uint8_t)(startlba >> 24);
    cmdfis->lba4 = 0U;
    cmdfis->lba5 = 0U;
    cmdfis->countl = 1U;
    cmdfis->counth = 0U;

    __asm__ volatile("mfence" ::: "memory");
    sata_port->ci = (1U << slot);

    spin = 0U;
    while ((sata_port->ci & (1U << slot)) != 0U) {
        if ((sata_port->is & (1U << 30)) != 0U) {
            if (!arkm_ahci_read_error_reported) {
                qemu_serial_write("[AHCI] READ DMA EXT task-file error\n");
                arkm_ahci_read_error_reported = 1U;
            }
            sata_port->is = 0xFFFFFFFFU;
            return 0;
        }
        if (++spin > 10000000U) {
            if (!arkm_ahci_read_error_reported) {
                qemu_serial_write("[AHCI] READ DMA EXT completion timeout\n");
                arkm_ahci_read_error_reported = 1U;
            }
            return 0;
        }
        __asm__ volatile("pause" ::: "memory");
    }

    if ((sata_port->is & (1U << 30)) != 0U ||
        (sata_port->tfd & (0x01U | 0x20U)) != 0U) {
        if (!arkm_ahci_read_error_reported) {
            qemu_serial_write("[AHCI] READ DMA EXT finished with device error\n");
            arkm_ahci_read_error_reported = 1U;
        }
        sata_port->is = 0xFFFFFFFFU;
        return 0;
    }

    __asm__ volatile("mfence" ::: "memory");
    memcpy(buffer, arkm_ahci_dma_sector, 512U);
    return 1;
}

int ahci_read_sector(uint32_t startlba, uint8_t *buffer) {
    if (!sata_port || !buffer) return 0;
    log_telemetry(3U, startlba);
    uint64_t flags = 0U;
    arkm_lock_irqsave(&arkm_ahci_io_lock, &flags);
    int ok = ahci_read_sector_unlocked(startlba, buffer);
    arkm_unlock_irqrestore(&arkm_ahci_io_lock, flags);
    return ok;
}

int ahci_write_sector_unlocked(uint32_t startlba, const uint8_t *buffer) {
    if (!sata_port || !buffer) return 0;

    sata_port->is = 0xFFFFFFFFU;
    sata_port->serr = 0xFFFFFFFFU;

    const uint32_t slot = 0U;
    uint32_t spin = 0U;
    ahci_cmd_header_t *cmdheader =
        (ahci_cmd_header_t *)(uint64_t)sata_port->clb;
    if (!cmdheader || !cmdheader[slot].ctba) return 0;

    cmdheader[slot].cfl = (uint8_t)(sizeof(fis_reg_h2d_t) / sizeof(uint32_t));
    cmdheader[slot].a = 0;
    cmdheader[slot].c = 1; /* AHCI command-header W bit (bit 6). */
    cmdheader[slot].prdtl = 1U;
    cmdheader[slot].prdbc = 0U;
    if ((uint64_t)(uintptr_t)arkm_ahci_dma_sector > 0xFFFFFFFFULL) return 0;
    memcpy(arkm_ahci_dma_sector, buffer, 512U);

    ahci_cmd_tbl_t *cmdtbl =
        (ahci_cmd_tbl_t *)(uintptr_t)cmdheader[slot].ctba;
    memset(cmdtbl, 0, sizeof(ahci_cmd_tbl_t));
    cmdtbl->prdt_entry[0].dba = (uint32_t)(uintptr_t)arkm_ahci_dma_sector;
    cmdtbl->prdt_entry[0].dbau = 0U;
    cmdtbl->prdt_entry[0].reserved = 0U;
    cmdtbl->prdt_entry[0].dbc_ioc = 511U | 0x80000000U;

    fis_reg_h2d_t *cmdfis = (fis_reg_h2d_t *)&cmdtbl->cfis;
    cmdfis->fis_type = FIS_TYPE_REG_H2D;
    cmdfis->c = 1;
    cmdfis->command = 0x35U; /* WRITE DMA EXT */
    cmdfis->lba0 = (uint8_t)startlba;
    cmdfis->lba1 = (uint8_t)(startlba >> 8);
    cmdfis->lba2 = (uint8_t)(startlba >> 16);
    cmdfis->device = (uint8_t)(1U << 6);
    cmdfis->lba3 = (uint8_t)(startlba >> 24);
    cmdfis->lba4 = 0;
    cmdfis->lba5 = 0;
    cmdfis->countl = 1;
    cmdfis->counth = 0;

    /* Do not reuse command slot 0 while hardware still owns it. */
    while ((sata_port->tfd & (0x80U | 0x08U)) != 0U ||
           (sata_port->ci & (1U << slot)) != 0U) {
        if (++spin > 10000000U) {
            if (!arkm_ahci_write_error_reported) {
                qemu_serial_write("[AHCI] write timed out waiting for command slot/device readiness\n");
                arkm_ahci_write_error_reported = 1U;
            }
            return 0;
        }
        __asm__ volatile("pause" ::: "memory");
    }
    __asm__ volatile("mfence" ::: "memory");
    sata_port->ci = (1U << slot);

    spin = 0U;
    while ((sata_port->ci & (1U << slot)) != 0U) {
        if ((sata_port->is & (1U << 30)) != 0U) {
            if (!arkm_ahci_write_error_reported) {
                qemu_serial_write("[AHCI] WRITE DMA EXT task-file error\n");
                arkm_ahci_write_error_reported = 1U;
            }
            sata_port->is = 0xFFFFFFFFU;
            return 0;
        }
        if (++spin > 10000000U) {
            if (!arkm_ahci_write_error_reported) {
                qemu_serial_write("[AHCI] WRITE DMA EXT completion timeout\n");
                arkm_ahci_write_error_reported = 1U;
            }
            return 0;
        }
        __asm__ volatile("pause" ::: "memory");
    }

    if ((sata_port->is & (1U << 30)) != 0U ||
        (sata_port->tfd & (0x01U | 0x20U)) != 0U) {
        if (!arkm_ahci_write_error_reported) {
            qemu_serial_write("[AHCI] WRITE DMA EXT finished with device error\n");
            arkm_ahci_write_error_reported = 1U;
        }
        sata_port->is = 0xFFFFFFFFU;
        return 0;
    }
    return 1;
}

int ahci_flush_cache_unlocked(void) {
    static uint8_t flush_error_reported = 0U;
    if (!sata_port) return 0;
    ahci_cmd_header_t *cmdheader =
        (ahci_cmd_header_t *)(uint64_t)sata_port->clb;
    if (!cmdheader || !cmdheader[0].ctba) return 0;
    uint32_t spin = 0U;
    while ((sata_port->tfd & (0x80U | 0x08U)) != 0U ||
           (sata_port->ci & 1U) != 0U) {
        if (++spin > 10000000U) {
            if (!flush_error_reported) {
                flush_error_reported = 1U;
                qemu_serial_write("[AHCI] FLUSH timed out waiting for readiness\n");
                arkm_efi_debug_hex64("[AHCI] flush tfd=", sata_port->tfd);
                arkm_efi_debug_hex64("[AHCI] flush ci=", sata_port->ci);
            }
            return 0;
        }
        __asm__ volatile("pause" ::: "memory");
    }
    cmdheader[0].cfl = (uint8_t)(sizeof(fis_reg_h2d_t) / sizeof(uint32_t));
    cmdheader[0].a = 0U;
    cmdheader[0].c = 0U; /* AHCI W bit: FLUSH is a device command, not a write. */
    cmdheader[0].p = 0U;
    cmdheader[0].r = 0U;
    cmdheader[0].b = 0U;
    cmdheader[0].c_clear = 0U;
    cmdheader[0].rsv0 = 0U;
    cmdheader[0].pmp = 0U;
    cmdheader[0].prdtl = 0U;
    cmdheader[0].prdbc = 0U;
    ahci_cmd_tbl_t *cmdtbl =
        (ahci_cmd_tbl_t *)(uintptr_t)cmdheader[0].ctba;
    memset(cmdtbl, 0, sizeof(ahci_cmd_tbl_t));
    fis_reg_h2d_t *cmdfis = (fis_reg_h2d_t *)&cmdtbl->cfis;
    cmdfis->fis_type = FIS_TYPE_REG_H2D;
    cmdfis->c = 1U;
    cmdfis->command = 0xEAU; /* ATA FLUSH CACHE EXT: persistence barrier. */
    __asm__ volatile("mfence" ::: "memory");
    sata_port->ci = 1U;
    spin = 0U;
    while ((sata_port->ci & 1U) != 0U) {
        if ((sata_port->is & (1U << 30)) != 0U || ++spin > 10000000U) {
            if (!flush_error_reported) {
                flush_error_reported = 1U;
                qemu_serial_write("[AHCI] FLUSH CACHE EXT failed or timed out\n");
                arkm_efi_debug_hex64("[AHCI] flush tfd=", sata_port->tfd);
                arkm_efi_debug_hex64("[AHCI] flush is=", sata_port->is);
                arkm_efi_debug_hex64("[AHCI] flush ci=", sata_port->ci);
            }
            sata_port->is = 0xFFFFFFFFU;
            return 0;
        }
        __asm__ volatile("pause" ::: "memory");
    }
    if ((sata_port->is & (1U << 30)) != 0U ||
        (sata_port->tfd & (0x01U | 0x20U)) != 0U) {
        if (!flush_error_reported) {
            flush_error_reported = 1U;
            qemu_serial_write("[AHCI] FLUSH CACHE EXT finished with device error\n");
            arkm_efi_debug_hex64("[AHCI] flush tfd=", sata_port->tfd);
            arkm_efi_debug_hex64("[AHCI] flush is=", sata_port->is);
        }
        sata_port->is = 0xFFFFFFFFU;
        return 0;
    }
    __asm__ volatile("mfence" ::: "memory");
    return 1;
}

int ata_flush_cache(void) {
    if (arkm_ramdisk_active || (!nvme_ready && !sata_port)) return 0;
    int ok = 1;
    /* Sector writes prefer NVMe and may fall back to AHCI, so flush every
     * initialized backend to cover a mixed-success sequence. RAMDisk is not
     * a persistence backend and is deliberately rejected above. */
    if (nvme_ready && !nvme_flush_namespace()) ok = 0;
    if (sata_port) {
        uint64_t flags = 0U;
        arkm_lock_irqsave(&arkm_ahci_io_lock, &flags);
        int sata_ok = ahci_flush_cache_unlocked();
        arkm_unlock_irqrestore(&arkm_ahci_io_lock, flags);
        if (!sata_ok) ok = 0;
    }
    return ok;
}

int ahci_write_sector(uint32_t startlba, const uint8_t *buffer) {
    if (!sata_port || !buffer) return 0;
    log_telemetry(3U, startlba);
    uint64_t flags = 0U;
    arkm_lock_irqsave(&arkm_ahci_io_lock, &flags);
    int ok = ahci_write_sector_unlocked(startlba, buffer);
    arkm_unlock_irqrestore(&arkm_ahci_io_lock, flags);
    return ok;
}

int ata_is_busy(void) {
    /* The primary ATA status port is not a valid modern q35/UEFI fallback. */
    if (sata_port) return (sata_port->tfd & (0x80U | 0x08U)) != 0U;
    return 0;
}

int arkm_storage_nvme_read_sector(uint32_t lba, uint8_t *buffer) {
    if (!buffer || !nvme_ready) return 0;
    if (((uintptr_t)buffer & 0xFFFU) == 0U)
        return nvme_read_blocks((uint64_t)lba, 1U, buffer);
    uint64_t flags;
    arkm_lock_irqsave(&arkm_storage_bounce_lock, &flags);
    int ok = nvme_read_blocks((uint64_t)lba, 1U, arkm_storage_bounce);
    if (ok) memcpy(buffer, arkm_storage_bounce, 512U);
    arkm_unlock_irqrestore(&arkm_storage_bounce_lock, flags);
    return ok;
}

int arkm_storage_nvme_write_sector(uint32_t lba, const uint8_t *buffer) {
    if (!buffer || !nvme_ready) return 0;
    if (((uintptr_t)buffer & 0xFFFU) == 0U)
        return nvme_write_blocks((uint64_t)lba, 1U, (void*)buffer);
    uint64_t flags;
    arkm_lock_irqsave(&arkm_storage_bounce_lock, &flags);
    memcpy(arkm_storage_bounce, buffer, 512U);
    int ok = nvme_write_blocks((uint64_t)lba, 1U, arkm_storage_bounce);
    arkm_unlock_irqrestore(&arkm_storage_bounce_lock, flags);
    return ok;
}

int arkm_storage_read_sector_raw(uint32_t lba, uint8_t* buffer) {
    if (!buffer) return 0;
    if (!arkm_ramdisk_active) {
        if (nvme_ready && arkm_storage_nvme_read_sector(lba, buffer)) return 1;
        if (sata_port && ahci_read_sector(lba, buffer)) return 1;

        /* Use RAMDisk only when no hardware backend was discovered. A live
         * device I/O error must not silently switch to another disk image. */
        if (!nvme_ready && !sata_port) arkm_ramdisk_active = 1U;
        else {
            memset(buffer, 0, 512U);
            if (__atomic_exchange_n(&arkm_storage_error_reported, 1U,
                                    __ATOMIC_ACQ_REL) == 0U)
                qemu_serial_write("[STORAGE] sector read failed; hardware backend retained\n");
            log_telemetry(9U, ((uint64_t)lba << 1) | 1U);
            return 0;
        }
    }

    if (lba < ARKM_RAMDISK_SECTORS) {
        memcpy(buffer, &arkm_ramdisk[(size_t)lba * 512U], 512U);
        return 1;
    }
    memset(buffer, 0, 512U);
    return 0;
}

int arkm_storage_write_sector_raw(uint32_t lba, const uint8_t* buffer) {
    if (!buffer) return 0;
    if (!arkm_ramdisk_active) {
        if (nvme_ready && arkm_storage_nvme_write_sector(lba, buffer)) return 1;
        if (sata_port && ahci_write_sector(lba, buffer)) return 1;

        /* Never mask a real hardware write failure by persisting to RAMDisk. */
        if (!nvme_ready && !sata_port) arkm_ramdisk_active = 1U;
        else {
            if (__atomic_exchange_n(&arkm_storage_error_reported, 1U,
                                    __ATOMIC_ACQ_REL) == 0U)
                qemu_serial_write("[STORAGE] sector write failed; hardware backend retained\n");
            log_telemetry(9U, ((uint64_t)lba << 1) | 2U);
            return 0;
        }
    }

    if (lba < ARKM_RAMDISK_SECTORS) {
        memcpy(&arkm_ramdisk[(size_t)lba * 512U], buffer, 512U);
        return 1;
    }
    return 0;
}

int ata_read_sector(uint32_t lba, uint8_t* buffer) {
    if (!buffer) return 0;
    /* Keep cache state and the backing-sector image ordered across CPUs. */
    uint64_t io_irq;
    arkm_lock_irqsave(&arkm_storage_io_lock, &io_irq);
    if (advanced_cache_lookup((uint64_t)lba, buffer)) {
        arkm_unlock_irqrestore(&arkm_storage_io_lock, io_irq);
        return 1;
    }
    int ok = arkm_storage_read_sector_raw(lba, buffer);
    if (ok) (void)advanced_cache_store((uint64_t)lba, buffer, 0U);
    arkm_unlock_irqrestore(&arkm_storage_io_lock, io_irq);
    return ok;
}

int ata_write_sector(uint32_t lba, const uint8_t* buffer) {
    if (!buffer) return 0;
    uint64_t io_irq;
    arkm_lock_irqsave(&arkm_storage_io_lock, &io_irq);

    /* Reserve a non-evictable after-image before I/O. Success marks it clean;
     * failure leaves it pinned until an explicit journal-aware retry. */
    if (!advanced_cache_store((uint64_t)lba, buffer, 1U)) {
        /* All cache slots may be pinned dirty after earlier device failures.
         * Do not issue a write that cannot preserve its after-image on error. */
        arkm_unlock_irqrestore(&arkm_storage_io_lock, io_irq);
        return 0;
    }
    int ok = arkm_storage_write_sector_raw(lba, buffer);
    if (ok) (void)advanced_cache_store((uint64_t)lba, buffer, 0U);

    arkm_unlock_irqrestore(&arkm_storage_io_lock, io_irq);
    return ok;
}

uint64_t nvme_virt_to_phys(uint64_t virt) {
    uint64_t p = e1000_virt_to_phys(virt);
    return p;
}

volatile uint32_t* nvme_reg32(uint32_t off) {
    return (volatile uint32_t*)(nvme_bar_base + off);
}

volatile uint64_t* nvme_reg64(uint32_t off) {
    return (volatile uint64_t*)(nvme_bar_base + off);
}

void nvme_disable_controller(void) {
    uint32_t cc = *nvme_reg32(NVME_REG_CC);
    *nvme_reg32(NVME_REG_CC) = cc & ~NVME_CC_EN;
    for (uint32_t i = 0; i < 1000000U; i++) {
        if (!(*nvme_reg32(NVME_REG_CSTS) & NVME_CSTS_RDY)) return;
        __asm__ volatile("pause");
    }
}

int nvme_wait_ready(int ready) {
    for (uint32_t i = 0; i < 1000000U; i++) {
        uint32_t csts = *nvme_reg32(NVME_REG_CSTS);
        if (csts & NVME_CSTS_CFS) return 0;
        if (!!(csts & NVME_CSTS_RDY) == !!ready) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

int nvme_submit_admin(nvme_cmd_t* cmd, void* data, uint32_t* status_out) {
    if (!nvme_ready && !nvme_admin_sq) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&nvme_lock, &flags);
    nvme_cmd_t* sq = (nvme_cmd_t*)nvme_admin_sq;
    nvme_cqe_t* cq = (nvme_cqe_t*)nvme_admin_cq;
    uint16_t cid = nvme_next_cid++;
    cmd->cid = cid;
    if (data) {
        uint64_t dma_data = 0ULL;
        if (!arkm_iommu_prepare_dma(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                                    arkm_nvme_pci_func, nvme_virt_to_phys((uint64_t)data),
                                    PAGE_SIZE, 3U, &dma_data)) {
            arkm_unlock_irqrestore(&nvme_lock, flags);
            return 0;
        }
        cmd->prp1 = dma_data;
    }
    sq[nvme_admin_tail] = *cmd;
    nvme_admin_tail = (uint16_t)((nvme_admin_tail + 1) % NVME_ADMIN_Q_DEPTH);
    *(volatile uint32_t*)(nvme_bar_base + 0x1000U + nvme_doorbell_stride * 0U) = nvme_admin_tail;
    for (uint32_t spin = 0; spin < 1000000U; spin++) {
        nvme_cqe_t c = cq[0];
        uint16_t phase = c.status & 1U;
        if (c.cid == cid && phase == nvme_admin_phase) {
            if (status_out) *status_out = (uint32_t)c.status;
            arkm_unlock_irqrestore(&nvme_lock, flags);
            return ((c.status >> 1) & 0x7FFU) == 0;
        }
        __asm__ volatile("pause");
    }
    arkm_unlock_irqrestore(&nvme_lock, flags);
    return 0;
}

void nvme_msi_handler_c(void) {
    nvme_msi_irq_count++;
    nvme_msi_pending = 1;
    advanced_trace(0x31, NVME_MSI_VECTOR, nvme_msi_irq_count);

    // EOI to the Local APIC. ACPI supplies the architectural APIC base.
    volatile uint32_t* eoi = (volatile uint32_t*)((uint64_t)(local_apic_base ? local_apic_base : 0xFEE00000U) + 0xB0U);
    *eoi = 0;
}

void nvme_init(uint32_t bar0) {
    nvme_ready = 0;
    if (!bar0) return;
    nvme_bar_base = (uint64_t)(bar0 & 0xFFFFFFF0U);
    if (!nvme_bar_base) return;
    uint64_t cap = *nvme_reg64(NVME_REG_CAP);
    nvme_doorbell_stride = 4U << ((uint32_t)((cap >> 32) & 0x0FU));

    // Enable PCI memory-space and bus-mastering before touching controller MMIO.
    // The PCI probe performs this as well; this is deliberately idempotent.
    nvme_admin_sq = (uint8_t*)pmm_alloc_page();
    nvme_admin_cq = (uint8_t*)pmm_alloc_page();
    nvme_identify_buf = (uint8_t*)pmm_alloc_page();
    nvme_io_sq = (uint8_t*)pmm_alloc_page();
    nvme_io_cq = (uint8_t*)pmm_alloc_page();
    if (!nvme_admin_sq || !nvme_admin_cq || !nvme_identify_buf || !nvme_io_sq || !nvme_io_cq) return;

    memset(nvme_admin_sq, 0, PAGE_SIZE);
    memset(nvme_admin_cq, 0, PAGE_SIZE);
    memset(nvme_identify_buf, 0, PAGE_SIZE);
    memset(nvme_io_sq, 0, PAGE_SIZE);
    memset(nvme_io_cq, 0, PAGE_SIZE);

    /* Stage the five persistent DMA pages in this controller's private
     * requester domain before publishing queue addresses to hardware. */
    if (!arkm_iommu_prepare_dma(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                                arkm_nvme_pci_func, (uint64_t)nvme_admin_sq,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                                arkm_nvme_pci_func, (uint64_t)nvme_admin_cq,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                                arkm_nvme_pci_func, (uint64_t)nvme_identify_buf,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                                arkm_nvme_pci_func, (uint64_t)nvme_io_sq,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                                arkm_nvme_pci_func, (uint64_t)nvme_io_cq,
                                PAGE_SIZE, 3U, NULL)) return;
    /* First stop any firmware-owned queue context while bus mastering remains
     * disabled.  Only then may this driver publish its staged queues and grant
     * the controller DMA permission. */
    nvme_disable_controller();
    uint16_t pci_cmd = pci_config_read_word(arkm_nvme_pci_bus,
                                             arkm_nvme_pci_slot,
                                             arkm_nvme_pci_func, 0x04U);
    pci_config_write_word(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                          arkm_nvme_pci_func, 0x04U,
                          (uint16_t)(pci_cmd | 0x0006U));
    uint64_t asq = nvme_virt_to_phys((uint64_t)nvme_admin_sq);
    uint64_t acq = nvme_virt_to_phys((uint64_t)nvme_admin_cq);
    uint64_t iosq = nvme_virt_to_phys((uint64_t)nvme_io_sq);
    uint64_t iocq = nvme_virt_to_phys((uint64_t)nvme_io_cq);
    if (!asq || !acq || !iosq || !iocq) return;

    *nvme_reg32(NVME_REG_AQA) = ((NVME_ADMIN_Q_DEPTH - 1) << 16) | (NVME_ADMIN_Q_DEPTH - 1);
    *nvme_reg64(NVME_REG_ASQ) = asq;
    *nvme_reg64(NVME_REG_ACQ) = acq;

    uint32_t cc = *nvme_reg32(NVME_REG_CC);
    cc &= ~0x00FF00FFU;
    cc |= (0 << 4);      // CSS NVM
    cc |= (6 << 16);     // MPS=4KiB
    *nvme_reg32(NVME_REG_CC) = cc | NVME_CC_EN;
    if (!nvme_wait_ready(1)) return;

    // MSI replaces legacy INTx notification; clear the controller interrupt mask.
    if (nvme_msi_enabled) {
        *nvme_reg32(NVME_REG_INTMC) = 0x00000001U;
    }

    nvme_cmd_t identify;
    memset(&identify, 0, sizeof(identify));
    identify.opcode = NVME_ADMIN_IDENTIFY;
    identify.nsid = 0;
    identify.cdw10 = 1; // Identify Controller
    nvme_identify_buf[0] = 0;
    uint32_t status = 0;
    (void)nvme_submit_admin(&identify, nvme_identify_buf, &status);

    // Standard Identify Namespace geometry is used when namespace 1 is present.
    nvme_namespace_id = 1;
    uint8_t flbas = nvme_identify_buf[26];
    uint32_t lbaf_index = flbas & 0x0FU;
    uint32_t lbaf_off = 128U + lbaf_index * 4U;
    uint8_t lbads = nvme_identify_buf[lbaf_off + 2];
    if (lbads < 9 || lbads > 16) lbads = 9;
    nvme_block_size = 1U << lbads;

    // Create I/O completion queue then submission queue using the physical pages above.
    memset(&identify, 0, sizeof(identify));
    identify.opcode = NVME_ADMIN_CREATE_IO_CQ;
    identify.prp1 = iocq;
    identify.cdw10 = ((NVME_IO_Q_DEPTH - 1) << 16) | 1;
    identify.cdw11 = 1;
    (void)nvme_submit_admin(&identify, NULL, NULL);

    memset(&identify, 0, sizeof(identify));
    identify.opcode = NVME_ADMIN_CREATE_IO_SQ;
    identify.prp1 = iosq;
    identify.cdw10 = ((NVME_IO_Q_DEPTH - 1) << 16) | 1;
    identify.cdw11 = (1 << 16) | 1;
    (void)nvme_submit_admin(&identify, NULL, NULL);

    nvme_admin_tail = 0;
    nvme_io_tail = 0;
    nvme_io_cq_head = 0;
    nvme_io_phase = 1;
    nvme_ready = 1;
}

int nvme_read_blocks(uint64_t lba, uint32_t count, void* buffer) {
    if (!nvme_ready || !buffer || count == 0 || nvme_block_size != 512) return 0;
    if (((uint64_t)buffer & 0xFFFULL) != 0) return 0;
    if (count * nvme_block_size > PAGE_SIZE) return 0;
    if (!arkm_iommu_prepare_dma(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                                arkm_nvme_pci_func, (uint64_t)buffer,
                                (uint64_t)count * nvme_block_size, 3U, NULL)) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&nvme_lock, &flags);
    nvme_cmd_t* sq = (nvme_cmd_t*)nvme_io_sq;
    nvme_cqe_t* cq = (nvme_cqe_t*)nvme_io_cq;
    uint16_t cid = nvme_next_cid++;
    nvme_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.opcode = NVME_NVM_READ;
    cmd.cid = cid;
    cmd.nsid = nvme_namespace_id;
    cmd.prp1 = nvme_virt_to_phys((uint64_t)buffer);
    cmd.cdw10 = (uint32_t)lba;
    cmd.cdw11 = (uint32_t)(lba >> 32);
    cmd.cdw12 = count - 1;
    sq[nvme_io_tail] = cmd;
    nvme_io_tail = (uint16_t)((nvme_io_tail + 1) % NVME_IO_Q_DEPTH);
    *(volatile uint32_t*)(nvme_bar_base + 0x1000U + nvme_doorbell_stride * 2U) = nvme_io_tail;
    for (uint32_t spin = 0; spin < 1000000U; spin++) {
        nvme_cqe_t c = cq[nvme_io_cq_head];
        uint16_t phase = c.status & 1U;
        if (c.cid == cid && phase == nvme_io_phase) {
            nvme_io_cq_head = (uint16_t)((nvme_io_cq_head + 1) % NVME_IO_Q_DEPTH);
            if (nvme_io_cq_head == 0) nvme_io_phase ^= 1;
            arkm_unlock_irqrestore(&nvme_lock, flags);
            return ((c.status >> 1) & 0x7FFU) == 0;
        }
        __asm__ volatile("pause");
    }
    arkm_unlock_irqrestore(&nvme_lock, flags);
    return 0;
}

int nvme_write_blocks(uint64_t lba, uint32_t count, const void* buffer) {
    if (!nvme_ready || !buffer || count == 0 || nvme_block_size != 512) return 0;
    if (((uint64_t)buffer & 0xFFFULL) != 0) return 0;
    if (count * nvme_block_size > PAGE_SIZE) return 0;
    if (!arkm_iommu_prepare_dma(arkm_nvme_pci_bus, arkm_nvme_pci_slot,
                                arkm_nvme_pci_func, (uint64_t)buffer,
                                (uint64_t)count * nvme_block_size, 3U, NULL)) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&nvme_lock, &flags);
    nvme_cmd_t* sq = (nvme_cmd_t*)nvme_io_sq;
    nvme_cqe_t* cq = (nvme_cqe_t*)nvme_io_cq;
    uint16_t cid = nvme_next_cid++;
    nvme_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.opcode = NVME_NVM_WRITE;
    cmd.cid = cid;
    cmd.nsid = nvme_namespace_id;
    cmd.prp1 = nvme_virt_to_phys((uint64_t)buffer);
    cmd.cdw10 = (uint32_t)lba;
    cmd.cdw11 = (uint32_t)(lba >> 32);
    cmd.cdw12 = count - 1;
    sq[nvme_io_tail] = cmd;
    nvme_io_tail = (uint16_t)((nvme_io_tail + 1) % NVME_IO_Q_DEPTH);
    *(volatile uint32_t*)(nvme_bar_base + 0x1000U + nvme_doorbell_stride * 2U) = nvme_io_tail;
    for (uint32_t spin = 0; spin < 1000000U; spin++) {
        nvme_cqe_t c = cq[nvme_io_cq_head];
        uint16_t phase = c.status & 1U;
        if (c.cid == cid && phase == nvme_io_phase) {
            nvme_io_cq_head = (uint16_t)((nvme_io_cq_head + 1) % NVME_IO_Q_DEPTH);
            if (nvme_io_cq_head == 0) nvme_io_phase ^= 1;
            arkm_unlock_irqrestore(&nvme_lock, flags);
            return ((c.status >> 1) & 0x7FFU) == 0;
        }
        __asm__ volatile("pause");
    }
    arkm_unlock_irqrestore(&nvme_lock, flags);
    return 0;
}

int nvme_flush_namespace(void) {
    if (!nvme_ready) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&nvme_lock, &flags);
    nvme_cmd_t* sq = (nvme_cmd_t*)nvme_io_sq;
    nvme_cqe_t* cq = (nvme_cqe_t*)nvme_io_cq;
    uint16_t cid = nvme_next_cid++;
    nvme_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.opcode = 0x00U; /* NVMe NVM Flush */
    cmd.cid = cid;
    cmd.nsid = nvme_namespace_id;
    sq[nvme_io_tail] = cmd;
    nvme_io_tail = (uint16_t)((nvme_io_tail + 1U) % NVME_IO_Q_DEPTH);
    *(volatile uint32_t*)(nvme_bar_base + 0x1000U + nvme_doorbell_stride * 2U) = nvme_io_tail;
    for (uint32_t spin = 0U; spin < 1000000U; ++spin) {
        nvme_cqe_t c = cq[nvme_io_cq_head];
        uint16_t phase = c.status & 1U;
        if (c.cid == cid && phase == nvme_io_phase) {
            nvme_io_cq_head = (uint16_t)((nvme_io_cq_head + 1U) % NVME_IO_Q_DEPTH);
            if (nvme_io_cq_head == 0U) nvme_io_phase ^= 1U;
            arkm_unlock_irqrestore(&nvme_lock, flags);
            return ((c.status >> 1) & 0x7FFU) == 0U;
        }
        __asm__ volatile("pause" ::: "memory");
    }
    arkm_unlock_irqrestore(&nvme_lock, flags);
    return 0;
}

uint32_t luna_data_lba(uint32_t block) {
    if (block >= luna_superblock.total_sectors - LUNA_DATA_SECTOR) return 0;
    return LUNA_DATA_SECTOR + block;
}

int luna_mark_metadata_dirty(void) {
    luna_fs_dirty = 1U;
    luna_superblock.clean_shutdown = 0U;
    luna_superblock.generation++;
    return luna_flush_super();
}

int advanced_cache_lookup(uint64_t lba, uint8_t* out) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_cache_lock, &flags);
    for (uint32_t i = 0; i < ADV_PAGE_CACHE; i++) if (advanced_page_cache[i].valid && advanced_page_cache[i].lba == lba) {
        memcpy(out, advanced_page_cache[i].data, 512);
        advanced_page_cache[i].age = timer_ticks;
        arkm_unlock_irqrestore(&advanced_cache_lock, flags);
        return 1;
    }
    arkm_unlock_irqrestore(&advanced_cache_lock, flags);
    return 0;
}

int advanced_cache_store(uint64_t lba, const uint8_t* data, uint8_t dirty) {
    if (!data) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_cache_lock, &flags);
    uint32_t victim = ADV_PAGE_CACHE;
    uint32_t oldest = 0xFFFFFFFFU;
    for (uint32_t i = 0; i < ADV_PAGE_CACHE; i++) {
        if (advanced_page_cache[i].valid && advanced_page_cache[i].lba == lba) {
            victim = i;
            break;
        }
        if (!advanced_page_cache[i].valid) {
            victim = i;
            break;
        }
        /* dirty==2 is a writeback reservation; dirty==1 is unsaved data.
         * Neither may be evicted to make room for a clean cache fill. */
        if (advanced_page_cache[i].dirty != 0U) continue;
        if (advanced_page_cache[i].age < oldest) {
            oldest = advanced_page_cache[i].age;
            victim = i;
        }
    }
    if (victim == ADV_PAGE_CACHE) {
        arkm_unlock_irqrestore(&advanced_cache_lock, flags);
        return 0; /* Cache pressure never drops a dirty sector. */
    }
    advanced_page_cache[victim].lba = lba;
    memcpy(advanced_page_cache[victim].data, data, 512U);
    advanced_page_cache[victim].age = timer_ticks;
    advanced_page_cache[victim].valid = 1U;
    advanced_page_cache[victim].dirty = dirty;
    arkm_unlock_irqrestore(&advanced_cache_lock, flags);
    return 1;
}

void advanced_cache_invalidate_clean(uint64_t lba) {
    uint64_t flags = 0U;
    arkm_lock_irqsave(&advanced_cache_lock, &flags);
    for (uint32_t i = 0U; i < ADV_PAGE_CACHE; ++i) {
        if (advanced_page_cache[i].valid && advanced_page_cache[i].lba == lba &&
            advanced_page_cache[i].dirty == 0U) {
            memset(&advanced_page_cache[i], 0, sizeof(advanced_page_cache[i]));
            break;
        }
    }
    arkm_unlock_irqrestore(&advanced_cache_lock, flags);
}

uint32_t advanced_cache_retry_dirty(uint32_t limit) {
    uint32_t completed = 0U;
    while (completed < limit) {
        uint8_t image[512] __attribute__((aligned(16)));
        uint64_t lba = 0ULL;
        uint32_t slot = ADV_PAGE_CACHE;
        uint64_t io_irq = 0U;
        arkm_lock_irqsave(&arkm_storage_io_lock, &io_irq);
        uint64_t cache_irq = 0U;
        arkm_lock_irqsave(&advanced_cache_lock, &cache_irq);
        for (uint32_t i = 0U; i < ADV_PAGE_CACHE; ++i) {
            if (!advanced_page_cache[i].valid ||
                advanced_page_cache[i].dirty != 1U ||
                arkm_lba_is_luna_volume(advanced_page_cache[i].lba))
                continue;
            slot = i;
            lba = advanced_page_cache[i].lba;
            memcpy(image, advanced_page_cache[i].data, sizeof(image));
            advanced_page_cache[i].dirty = 2U; /* exclusive writeback lease */
            break;
        }
        arkm_unlock_irqrestore(&advanced_cache_lock, cache_irq);
        if (slot == ADV_PAGE_CACHE) {
            arkm_unlock_irqrestore(&arkm_storage_io_lock, io_irq);
            break;
        }
        int ok = lba <= UINT32_MAX &&
                 arkm_storage_write_sector_raw((uint32_t)lba, image);
        if (ok) ok = ata_flush_cache();
        arkm_lock_irqsave(&advanced_cache_lock, &cache_irq);
        if (slot < ADV_PAGE_CACHE && advanced_page_cache[slot].valid &&
            advanced_page_cache[slot].lba == lba &&
            advanced_page_cache[slot].dirty == 2U) {
            if (ok) {
                advanced_page_cache[slot].dirty = 0U;
                advanced_page_cache[slot].age = timer_ticks;
            } else {
                advanced_page_cache[slot].dirty = 1U; /* retain after-image */
            }
        }
        arkm_unlock_irqrestore(&advanced_cache_lock, cache_irq);
        arkm_unlock_irqrestore(&arkm_storage_io_lock, io_irq);
        if (!ok) break;
        completed++;
    }
    return completed;
}

uint32_t advanced_cache_reclaim_clean(uint32_t limit) {
    uint32_t released = 0U;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_cache_lock, &flags);
    for (uint32_t i = 0U; i < ADV_PAGE_CACHE && released < limit; ++i) {
        if (advanced_page_cache[i].valid && !advanced_page_cache[i].dirty) {
            advanced_page_cache[i].valid = 0U;
            advanced_page_cache[i].lba = 0U;
            released++;
        }
    }
    arkm_unlock_irqrestore(&advanced_cache_lock, flags);
    return released;
}
