#include "arkm/kernel.h"

uint32_t ahci_abar = 0;         

amp_hardware_device_t amp_hardware_devices[AMP_MAX_HARDWARE_DEVICES];

spinlock_t hybrid_amp_lock = 0;

spinlock_t pci_config_lock = 0;

arkm_pci_ecam_region_t arkm_pci_ecam_regions[ARKM_PCI_MCFG_MAX_REGIONS];

uint32_t arkm_pci_ecam_region_count = 0;

volatile uint8_t arkm_pci_ecam_ready = 0;

void* ecam_base = NULL;

uint8_t hw_ahci_detected = 0;

uint8_t hw_ahci_port_online = 0;

uint8_t hw_nvme_detected = 0;

uint8_t hw_nvme_msi_enabled = 0;

uint8_t hw_e1000_detected = 0;

uint8_t hw_e1000_msi_enabled = 0;

uint8_t hw_vga_detected = 0;

volatile uint8_t nvme_msi_enabled = 0;

volatile uint8_t e1000_msi_enabled = 0;

advanced_driver_t advanced_drivers[ADV_MAX_DRIVERS];

uint32_t advanced_driver_count = 0;

spinlock_t advanced_driver_lock = 0;

advanced_hotplug_event_t advanced_hotplug_queue[ADV_MAX_HOTPLUG_EVENTS];

uint32_t advanced_hotplug_head = 0, advanced_hotplug_tail = 0;

spinlock_t advanced_hotplug_lock = 0;

volatile uint32_t advanced_hotplug_overflow_count = 0U;

volatile uint32_t advanced_hotplug_coalesced_count = 0U;

uint32_t arkm_x_hotplug_tests = 0;

arkm_iommu_discovery_t arkm_iommu_discovery;

arkm_iommu_domain_t arkm_iommu_domains[ARKM_IOMMU_MAX_DOMAINS];

spinlock_t arkm_iommu_domains_lock = 0;

arkm_iommu_128_t *arkm_iommu_vtd_root = NULL;

uint64_t *arkm_iommu_vtd_context[256];

arkm_iommu_amd_dte_t *arkm_iommu_amd_dte_table = NULL;

uint64_t *arkm_iommu_amd_deny_root = NULL;

uint8_t arkm_iommu_amd_all_devices = 0U;

uint8_t arkm_iommu_amd_device_coverage[ARKM_IOMMU_DTE_ENTRIES / 8U];

uint16_t arkm_iommu_next_domain_id = 1U;

uint32_t arkm_iommu_domain_generation = 1U;

uint8_t arkm_iommu_tables_ready = 0U;

uint8_t arkm_iommu_translation_active = 0U;

int arkm_pci_ecam_region_for_bus(uint8_t bus, uint32_t* out_index) {
    for (uint32_t i = 0; i < arkm_pci_ecam_region_count; i++) {
        arkm_pci_ecam_region_t* r = &arkm_pci_ecam_regions[i];
        if (!r->valid) continue;
        if (r->segment_group != 0U) continue; /* public API is segment-0 */
        if (bus >= r->start_bus && bus <= r->end_bus) {
            if (out_index) *out_index = i;
            return 1;
        }
    }
    return 0;
}

int arkm_pci_ecam_map_2m(uint64_t virt, uint64_t phys) {
    const uint64_t pml4_idx = (virt >> 39) & 0x1FFULL;
    const uint64_t pdp_idx  = (virt >> 30) & 0x1FFULL;
    const uint64_t pd_idx   = (virt >> 21) & 0x1FFULL;

    if ((virt & 0x1FFFFFULL) || (phys & 0x1FFFFFULL)) return 0;
    /* This mapper owns only PML4[0]/PDP[4] (virtual 4-5 GiB). */
    if (pml4_idx != 0ULL || pdp_idx != 4ULL) return 0;
    /* A 2-MiB leaf must fit the architectural address field without truncation. */
    if (phys > 0x000FFFFFFFE00000ULL) return 0;

    uint64_t* pml4 = p4_table;
    if (!(pml4[pml4_idx] & 1ULL)) {
        uint64_t* new_pdp = (uint64_t*)pmm_alloc_page();
        if (!new_pdp) return 0;
        memset(new_pdp, 0, PAGE_SIZE);
        pml4[pml4_idx] = (uint64_t)new_pdp | 0x03ULL;
    }

    uint64_t* pdp = (uint64_t*)(pml4[pml4_idx] & ~0xFFFULL);
    if (pdp[pdp_idx] & (1ULL << 7)) return 0; /* 1-GiB leaf conflict */
    if (!(pdp[pdp_idx] & 1ULL)) {
        uint64_t* new_pd = (uint64_t*)pmm_alloc_page();
        if (!new_pd) return 0;
        memset(new_pd, 0, PAGE_SIZE);
        pdp[pdp_idx] = (uint64_t)new_pd | 0x03ULL;
    }

    uint64_t* pd = (uint64_t*)(pdp[pdp_idx] & ~0xFFFULL);
    uint64_t existing = pd[pd_idx];
    uint64_t wanted = (phys & 0x000FFFFFFFE00000ULL) | ARKM_PCI_ECAM_PDE_FLAGS;

    if (existing & 1ULL) {
        const uint64_t cache_mask = (1ULL << 3) | (1ULL << 4) | (1ULL << 12);
        if ((existing & 0x000FFFFFFFE00000ULL) !=
            (phys & 0x000FFFFFFFE00000ULL) || !(existing & (1ULL << 7)) ||
            (existing & cache_mask) != (wanted & cache_mask)) return 0;
        return 1;
    }

    pd[pd_idx] = wanted;
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    return 1;
}

int arkm_pci_ecam_map_region(uint32_t index) {
    if (index >= arkm_pci_ecam_region_count) return 0;
    arkm_pci_ecam_region_t* r = &arkm_pci_ecam_regions[index];
    if (!r->valid) return 0;

    const uint64_t bytes =
        ((uint64_t)r->end_bus - (uint64_t)r->start_bus + 1ULL) << 20;
    if (!bytes || bytes > ARKM_PCI_ECAM_WINDOW_BYTES ||
        r->phys_base > UINT64_MAX - bytes) return 0;

    const uint64_t phys_start = r->phys_base & ~0x1FFFFFULL;
    const uint64_t phys_offset = r->phys_base - phys_start;
    if (bytes > UINT64_MAX - phys_offset - 0x1FFFFFULL) return 0;
    const uint64_t map_size =
        (bytes + phys_offset + 0x1FFFFFULL) & ~0x1FFFFFULL;
    if (!map_size || map_size > ARKM_PCI_ECAM_WINDOW_BYTES ||
        phys_start > UINT64_MAX - map_size) return 0;
    const uint64_t virt_offset =
        (uint64_t)index * ARKM_PCI_ECAM_WINDOW_BYTES;
    const uint64_t virt_start = ARKM_PCI_ECAM_WINDOW_BASE + virt_offset;

    if (virt_start < ARKM_PCI_ECAM_WINDOW_BASE ||
        virt_start >= ARKM_PCI_ECAM_WINDOW_END ||
        map_size > ARKM_PCI_ECAM_WINDOW_END - virt_start) return 0;

    for (uint64_t off = 0; off < map_size; off += 0x200000ULL) {
        if (!arkm_pci_ecam_map_2m(virt_start + off, phys_start + off)) return 0;
    }

    r->phys_map_base = phys_start;
    r->virt_base = virt_start;
    r->map_size = map_size;
    return 1;
}

volatile uint32_t* arkm_pci_ecam_ptr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t index = 0;
    if (!arkm_pci_ecam_ready || !arkm_pci_ecam_region_for_bus(bus, &index)) return NULL;
    arkm_pci_ecam_region_t* r = &arkm_pci_ecam_regions[index];
    uint64_t phys = r->phys_base + (((uint64_t)bus - r->start_bus) << 20) +
                    ((uint64_t)slot << 15) + ((uint64_t)func << 12) + (offset & 0xFFCULL);
    if (phys < r->phys_map_base || phys + 4ULL > r->phys_map_base + r->map_size) return NULL;
    return (volatile uint32_t*)(r->virt_base + (phys - r->phys_map_base));
}

uint16_t pci_config_read_word(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint64_t flags;
    arkm_lock_irqsave(&pci_config_lock, &flags);
    volatile uint32_t* ecam = arkm_pci_ecam_ptr(bus, slot, func, offset);
    uint32_t data = ecam ? *ecam : 0xFFFFFFFFU;
    arkm_unlock_irqrestore(&pci_config_lock, flags);
    if (!ecam) return 0xFFFFU;
    return (uint16_t)((data >> ((offset & 2U) * 8U)) & 0xFFFFU);
}

void pci_config_write_word(uint8_t bus, uint8_t slot, uint8_t func,
                           uint8_t offset, uint16_t value) {
    if (offset == 0x04U && !arkm_iommu_pci_command_allowed(bus, slot, func, value))
        return;
    uint64_t flags;
    arkm_lock_irqsave(&pci_config_lock, &flags);
    volatile uint32_t* ecam = arkm_pci_ecam_ptr(bus, slot, func, offset);
    if (ecam) {
        uint32_t old = *ecam;
        uint32_t shift = (offset & 2U) * 8U;
        *ecam = (old & ~(0xFFFFU << shift)) | ((uint32_t)value << shift);
    }
    arkm_unlock_irqrestore(&pci_config_lock, flags);
}

void pci_config_write_dword(uint8_t bus, uint8_t slot, uint8_t func,
                            uint8_t offset, uint32_t value) {
    if (offset == 0x04U && (value & 0x0004U) &&
        !arkm_iommu_pci_command_allowed(bus, slot, func, (uint16_t)value))
        return;
    uint64_t flags;
    arkm_lock_irqsave(&pci_config_lock, &flags);
    volatile uint32_t* ecam = arkm_pci_ecam_ptr(bus, slot, func, offset);
    if (ecam) *ecam = value;
    arkm_unlock_irqrestore(&pci_config_lock, flags);
}

uint32_t pci_config_read_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint64_t flags;
    arkm_lock_irqsave(&pci_config_lock, &flags);
    volatile uint32_t* ecam = arkm_pci_ecam_ptr(bus, slot, func, offset);
    uint32_t data = ecam ? *ecam : 0xFFFFFFFFU;
    arkm_unlock_irqrestore(&pci_config_lock, flags);
    return data;
}

void arkm_pci_ecam_diag_hex(const char* label, uint64_t value) {
    char text[19];
    itoa_hex(value, text);
    qemu_serial_write(label);
    qemu_serial_write(text);
    qemu_serial_write("\n");
}

int ecam_init(void) {
    memset(arkm_pci_ecam_regions, 0, sizeof(arkm_pci_ecam_regions));
    arkm_pci_ecam_region_count = 0;
    arkm_pci_ecam_ready = 0;
    ecam_base = NULL;
    qemu_serial_write("[PCI-ECAM] MCFG discovery begin\n");

    struct ACPISDTHeader* hdr = arkm_x_acpi_table("MCFG");
    if (!hdr || hdr->Length < sizeof(arkm_pci_mcfg_header_t)) {
        qemu_serial_write("[PCI-ECAM] MCFG missing or invalid\n");
        return 0;
    }

    const uint32_t entries_bytes =
        hdr->Length - (uint32_t)sizeof(arkm_pci_mcfg_header_t);
    if ((entries_bytes % (uint32_t)sizeof(arkm_pci_mcfg_entry_t)) != 0U) {
        qemu_serial_write("[PCI-ECAM] malformed MCFG allocation table length\n");
        return 0;
    }

    arkm_pci_mcfg_header_t* mcfg = (arkm_pci_mcfg_header_t*)hdr;
    uint32_t count = entries_bytes / (uint32_t)sizeof(arkm_pci_mcfg_entry_t);
    if (count > ARKM_PCI_MCFG_MAX_REGIONS) count = ARKM_PCI_MCFG_MAX_REGIONS;
    arkm_pci_ecam_diag_hex("[PCI-ECAM] MCFG length=", hdr->Length);
    arkm_pci_ecam_diag_hex("[PCI-ECAM] MCFG allocation count=", count);

    arkm_pci_mcfg_entry_t* entries =
        (arkm_pci_mcfg_entry_t*)((uint8_t*)mcfg + sizeof(arkm_pci_mcfg_header_t));

    for (uint32_t i = 0; i < count; i++) {
        arkm_pci_mcfg_entry_t* e = &entries[i];
        if (e->start_bus > e->end_bus || !e->base_address ||
            e->segment_group != 0U) continue;
        if (arkm_pci_ecam_region_count >= ARKM_PCI_MCFG_MAX_REGIONS) break;

        const uint32_t region_index = arkm_pci_ecam_region_count;
        arkm_pci_ecam_region_t* r = &arkm_pci_ecam_regions[region_index];
        r->phys_base = e->base_address;
        r->segment_group = e->segment_group;
        r->start_bus = e->start_bus;
        r->end_bus = e->end_bus;
        r->valid = 1U;
        arkm_pci_ecam_region_count++;
        arkm_pci_ecam_diag_hex("[PCI-ECAM] region physical base=", r->phys_base);
        arkm_pci_ecam_diag_hex("[PCI-ECAM] region bus start/end=",
                               ((uint64_t)r->start_bus << 8) | r->end_bus);
    }

    for (uint32_t i = 0; i < arkm_pci_ecam_region_count; i++) {
        arkm_pci_ecam_region_t* r = &arkm_pci_ecam_regions[i];
        if (!arkm_pci_ecam_map_region(i)) {
            qemu_serial_write("[PCI-ECAM] region mapping FAILED\n");
            r->valid = 0U;
            continue;
        }
        arkm_pci_ecam_diag_hex("[PCI-ECAM] region virtual base=", r->virt_base);
        arkm_pci_ecam_diag_hex("[PCI-ECAM] region mapped bytes=", r->map_size);
        if (!ecam_base) ecam_base = (void*)r->virt_base;
    }

    for (uint32_t i = 0; i < arkm_pci_ecam_region_count; i++) {
        if (arkm_pci_ecam_regions[i].valid) {
            arkm_pci_ecam_ready = 1U;
            break;
        }
    }

    if (arkm_pci_ecam_ready) {
        qemu_serial_write("[PCI-ECAM] READY: dedicated 4-5 GiB virtual aperture\n");
        arkm_pci_ecam_diag_hex("[PCI-ECAM] bus0 slot5 config ID=",
                               pci_ecam_read_dword(0U, 5U, 0U, 0x00U));
        return 1;
    }
    qemu_serial_write("[PCI-ECAM] FAILED: no usable segment-0 MCFG region\n");
    return 0;
}

uint32_t pci_ecam_read_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint64_t flags;
    arkm_lock_irqsave(&pci_config_lock, &flags);
    volatile uint32_t* ecam = arkm_pci_ecam_ptr(bus, slot, func, offset);
    uint32_t data = ecam ? *ecam : 0xFFFFFFFFU;
    arkm_unlock_irqrestore(&pci_config_lock, flags);
    return data;
}

int pci_enable_msi(uint8_t bus, uint8_t slot, uint8_t func, uint8_t vector) {
    uint16_t status = pci_config_read_word(bus, slot, func, 0x06);
    if (!(status & 0x0010U)) return 0; // PCI status: capabilities list

    uint8_t cap_ptr = (uint8_t)(pci_config_read_word(bus, slot, func, 0x34) & 0xFFU);
    for (uint32_t guard = 0; guard < 48 && cap_ptr >= 0x40; guard++) {
        uint16_t cap = pci_config_read_word(bus, slot, func, cap_ptr);
        uint8_t cap_id = (uint8_t)(cap & 0xFFU);
        uint8_t next = (uint8_t)(cap >> 8);
        if (cap_id == 0x05) { // MSI capability
            uint16_t ctrl = pci_config_read_word(bus, slot, func, (uint8_t)(cap_ptr + 2));
            uint16_t new_ctrl = (uint16_t)(ctrl & ~(1U << 7)); // disable MSI while programming
            pci_config_write_word(bus, slot, func, (uint8_t)(cap_ptr + 2), new_ctrl);

            uint32_t msi_addr_lo = 0xFEE00000U;
            uint8_t apic_dest = (total_cpu_cores > 0) ? local_apic_ids[0] : (uint8_t)get_core_id();
            msi_addr_lo |= ((uint32_t)apic_dest << 12);
            pci_config_write_dword(bus, slot, func, (uint8_t)(cap_ptr + 4), msi_addr_lo);

            if (ctrl & (1U << 7)) {
                // 64-bit capable MSI: write the high half of the message address.
                pci_config_write_dword(bus, slot, func, (uint8_t)(cap_ptr + 8), 0);
                pci_config_write_word(bus, slot, func, (uint8_t)(cap_ptr + 12), vector);
            } else {
                pci_config_write_word(bus, slot, func, (uint8_t)(cap_ptr + 8), vector);
            }

            // Enable MSI and request exactly one message.
            new_ctrl = (uint16_t)((ctrl & ~0x0070U) | (ctrl & 0x0070U) | (1U << 7));
            // Multiple Message Enable = 0 (one vector); clear mask bit if present.
            new_ctrl &= ~(1U << 8);
            pci_config_write_word(bus, slot, func, (uint8_t)(cap_ptr + 2), new_ctrl);
            return 1;
        }
        if (next == 0 || next == cap_ptr) break;
        cap_ptr = next;
    }
    return 0;
}

void pci_probe() {
    hw_ahci_detected = 0;
    hw_ahci_port_online = 0;
    hw_nvme_detected = 0;
    hw_nvme_msi_enabled = 0;
    hw_e1000_detected = 0;
    hw_e1000_msi_enabled = 0;
    hw_vga_detected = 0;
    hw_xhci_ready = 0U;

    for(uint16_t bus = 0; bus < 4; bus++) {
        for(uint8_t slot = 0; slot < 32; slot++) {
            for(uint8_t func = 0; func < 8; func++) {
                uint16_t vendor = pci_config_read_word(bus, slot, func, 0);
                if(vendor != 0xFFFF) {
                    uint16_t class_sub = pci_config_read_word(bus, slot, func, 10);
                    uint8_t class_code = (class_sub >> 8) & 0xFF;
                    uint8_t subclass = class_sub & 0xFF;
                    uint32_t amp_bar0_probe = pci_config_read_dword(bus, slot, func, 0x10) & 0xFFFFFFF0U;
                    amp_note_pci_device(bus, slot, func, vendor, pci_config_read_word(bus, slot, func, 2), class_code, subclass, amp_bar0_probe);

                    /* Q35 exposes storage through its ICH9 AHCI controller.
                     * Do not probe or initialize a legacy PCI IDE/BMDMA path. */
                    if (class_code == 0x01 && subclass == 0x06) {
                        hw_ahci_detected = 1U;
                        uint16_t pci_cmd = pci_config_read_word(bus, slot, func, 0x04);
                        pci_config_write_word(bus, slot, func, 0x04,
                                              (uint16_t)((pci_cmd | 0x0002U) & ~0x0004U));
                        uint32_t bar5 = pci_config_read_dword(bus, slot, func, 0x24);
                        ahci_abar = bar5 & 0xFFFFFFF0U;
                        if (!ahci_abar ||
                            !arkm_x_map_mmio_identity((uint64_t)ahci_abar, 0x2000ULL)) {
                            qemu_serial_write("[STORAGE] AHCI BAR mapping failed\n");
                            ahci_abar = 0U;
                        } else {
                            hba_mem_t *hba_mem = (hba_mem_t *)(uintptr_t)ahci_abar;
                            uint32_t implemented = hba_mem->pi;
                            for (int p = 0; p < 32; p++) {
                                if ((implemented & (1U << (uint32_t)p)) == 0U) continue;
                                volatile hba_port_t *candidate = &hba_mem->ports[p];
                                uint32_t ssts = candidate->ssts;
                                uint32_t det = ssts & 0x0FU;
                                uint32_t ipm = (ssts >> 8) & 0x0FU;
                                uint32_t sig = candidate->sig;
                                /* LUNA's sector backend supports ATA disks. Never
                                 * bind to an implemented-but-empty port or ATAPI device. */
                                if (det != 3U || ipm != 1U || sig != 0x00000101U)
                                    continue;
                                if (ahci_port_rebase(candidate, p, (uint8_t)bus, slot, func)) {
                                    sata_port = candidate;
                                    hw_ahci_port_online = 1U;
                                    qemu_serial_write("[STORAGE] AHCI ATA disk port online\n");
                                    break;
                                }
                                qemu_serial_write("[STORAGE] AHCI disk port rebase failed\n");
                            }
                            if (!hw_ahci_port_online)
                                qemu_serial_write("[STORAGE] AHCI controller found; no active ATA disk port\n");
                        }
                    }
                    else if (class_code == 0x01 && subclass == 0x08) {
                        hw_nvme_detected = 1;
                        uint16_t nvme_cmd = pci_config_read_word(bus, slot, func, 0x04);
                        pci_config_write_word(bus, slot, func, 0x04,
                                              (uint16_t)((nvme_cmd | 0x0002U) & ~0x0004U));
                        arkm_nvme_pci_bus = bus;
                        arkm_nvme_pci_slot = slot;
                        arkm_nvme_pci_func = func;
                        uint32_t bar_lo = pci_config_read_dword(bus, slot, func, 0x10);
                        uint64_t bar0 = (uint64_t)(bar_lo & 0xFFFFFFF0U);
                        if ((bar_lo & 0x6U) == 0x4U) {
                            uint32_t bar_hi = pci_config_read_dword(bus, slot, func, 0x14);
                            bar0 |= ((uint64_t)bar_hi << 32);
                        }
                        if (bar0 && bar0 < 0x100000000ULL) {
                            for (int m = 0; m < 16; m++)
                                vmm_map_page((uint64_t*)user_pml4, bar0 + (m * 4096ULL), bar0 + (m * 4096ULL), 0x07);
                        }
                        int msi_ok = pci_enable_msi(bus, slot, func, NVME_MSI_VECTOR);
                        nvme_msi_enabled = (uint8_t)msi_ok;
                        hw_nvme_msi_enabled = (uint8_t)msi_ok;
                        nvme_init((uint32_t)(bar0 & 0xFFFFFFFFU));
                    }
                    else if (vendor == 0x8086 && pci_config_read_word(bus, slot, func, 2) == 0x100E) {
                        hw_e1000_detected = 1;
                        uint16_t cmd_reg = pci_config_read_word(bus, slot, func, 0x04);
                        pci_config_write_word(bus, slot, func, 0x04,
                                              (uint16_t)((cmd_reg | 0x0002U) & ~0x0004U));

                        uint32_t bar0 = pci_config_read_dword(bus, slot, func, 0x10);
                        e1000_mmio_base = bar0 & 0xFFFFFFF0U;
                        if (!e1000_mmio_base ||
                            !arkm_x_map_mmio_identity((uint64_t)e1000_mmio_base, 0x20000ULL)) {
                            qemu_serial_write("[PCI] E1000 BAR mapping failed; NIC disabled\n");
                            e1000_mmio_base = 0U;
                            hw_e1000_detected = 0U;
                        } else {
                            if (!arkm_iommu_prepare_dma(bus, slot, func,
                                    (uint64_t)&rx_descs[0], sizeof(rx_descs), 3U, NULL) ||
                                !arkm_iommu_prepare_dma(bus, slot, func,
                                    (uint64_t)&tx_descs[0], sizeof(tx_descs), 3U, NULL) ||
                                !arkm_iommu_prepare_dma(bus, slot, func,
                                    (uint64_t)&rx_buffers[0][0], sizeof(rx_buffers), 3U, NULL) ||
                                !arkm_iommu_prepare_dma(bus, slot, func,
                                    (uint64_t)&tx_buffers[0][0], sizeof(tx_buffers), 3U, NULL)) {
                                qemu_serial_write("[PCI] E1000 DMA domain preparation failed; NIC held offline\n");
                                e1000_mmio_base = 0U;
                                hw_e1000_detected = 0U;
                                continue;
                            }
                            /* Firmware may have left RX/TX enabled.  Bus mastering
                             * was cleared above; stop both engines before restoring it. */
                            e1000_write_reg(E1000_REG_RCTRL, 0U);
                            e1000_write_reg(E1000_REG_TCTRL, 0U);
                            cmd_reg = pci_config_read_word(bus, slot, func, 0x04);
                            pci_config_write_word(bus, slot, func, 0x04,
                                                  (uint16_t)(cmd_reg | 0x0004U));
                            e1000_init();
                            int e1000_msi_ok = pci_enable_msi(bus, slot, func, E1000_MSI_VECTOR);
                            e1000_msi_enabled = (uint8_t)e1000_msi_ok;
                            hw_e1000_msi_enabled = (uint8_t)e1000_msi_ok;
                            if (e1000_msi_ok) e1000_write_reg(E1000_REG_IMS, (1U << 0) | (1U << 7));
                        }
                    }
                    else if (class_code == 0x03 && func == 0) {
                        hw_vga_detected = 1;
                    }
                }
            }
        }
    }
}

amp_role_t amp_pci_role(uint8_t class_code, uint8_t subclass) {
    if (class_code == 0x12) return AMP_ROLE_ACCELERATOR;
    if (class_code == 0x02) return AMP_ROLE_NETWORK;
    if (class_code == 0x01) return AMP_ROLE_STORAGE;
    if (class_code == 0x03) return AMP_ROLE_GRAPHICS;
    if (class_code == 0x0C) return AMP_ROLE_IO;
    if (class_code == 0x04) return AMP_ROLE_IO;
    (void)subclass;
    return AMP_ROLE_GENERAL;
}

void amp_note_pci_device(uint8_t bus, uint8_t slot, uint8_t func, uint16_t vendor, uint16_t device, uint8_t class_code, uint8_t subclass, uint32_t bar0) {
    amp_role_t role = amp_pci_role(class_code, subclass);
    if (role != AMP_ROLE_ACCELERATOR) return;

    uint64_t flags;
    arkm_lock_irqsave(&hybrid_amp_lock, &flags);
    for (uint32_t i = 0; i < AMP_MAX_HARDWARE_DEVICES; i++) {
        amp_hardware_device_t* d = &amp_hardware_devices[i];
        if (d->active && d->bus == bus && d->slot == slot && d->func == func) {
            arkm_unlock_irqrestore(&hybrid_amp_lock, flags);
            return;
        }
    }
    for (uint32_t i = 0; i < AMP_MAX_HARDWARE_DEVICES; i++) {
        amp_hardware_device_t* d = &amp_hardware_devices[i];
        if (!d->active) {
            memset(d, 0, sizeof(*d));
            d->active = 1;
            d->claimed = 0;
            d->bus = bus; d->slot = slot; d->func = func;
            d->vendor = vendor; d->device = device;
            d->class_code = class_code; d->subclass = subclass;
            d->amp_role = (uint8_t)role;
            d->bar0 = bar0 & 0xFFFFFFF0U;
            d->preferred_core_mask = amp_all_core_mask();
            hybrid_amp_state.hardware_accelerator_count++;
            hybrid_amp_state.hardware_accelerator_present = 1;
            break;
        }
    }
    arkm_unlock_irqrestore(&hybrid_amp_lock, flags);
}

void amp_mark_pci_device_active(uint8_t bus, uint8_t slot, uint8_t func) {
    uint64_t flags;
    arkm_lock_irqsave(&hybrid_amp_lock, &flags);
    for (uint32_t i = 0; i < AMP_MAX_HARDWARE_DEVICES; i++) {
        amp_hardware_device_t* d = &amp_hardware_devices[i];
        if (d->active && d->bus == bus && d->slot == slot && d->func == func) {
            d->claimed = 1;
            break;
        }
    }
    arkm_unlock_irqrestore(&hybrid_amp_lock, flags);
}

int arkm_x_map_mmio_identity(uint64_t phys_base, uint64_t length) {
    const uint64_t identity_limit = 0x100000000ULL;
    if (!phys_base || !length || phys_base >= identity_limit ||
        length > identity_limit - phys_base) return 0;

    uint64_t first = phys_base & ~(uint64_t)(PAGE_SIZE - 1U);
    uint64_t end_addr = phys_base + length;
    uint64_t end = (end_addr + (PAGE_SIZE - 1U)) & ~(uint64_t)(PAGE_SIZE - 1U);
    if (end < end_addr || end > identity_limit) return 0;

    uint64_t active_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(active_cr3));
    uint64_t* active_root = (uint64_t*)(active_cr3 & ~0xFFFULL);
    uint64_t* roots[2] = { active_root, (uint64_t*)user_pml4 };
    uint64_t flags = 0x1BULL; /* P|RW|PWT|PCD; U/S remains clear in the leaf. */
    if (aegis_nxe_enabled) flags |= (1ULL << 63);

    for (uint32_t r = 0; r < 2U; r++) {
        if (!roots[r] || (r == 1U && roots[r] == roots[0])) continue;
        for (uint64_t page = first; page < end; page += PAGE_SIZE) {
            vmm_map_page(roots[r], page, page, flags);
            if (!vmm_is_mapped(roots[r], page)) return 0;
        }
    }

    /* The hierarchy may be shared by roots with different CR3 values. */
    __asm__ volatile("mov %0, %%cr3" : : "r"(active_cr3 & ~0xFFFULL) : "memory");
    return 1;
}

uint64_t arkm_x_map_mmio_alias(uint64_t phys_base, uint64_t length,
                                      uint64_t virt_base) {
    const uint64_t page_mask = (uint64_t)PAGE_SIZE - 1ULL;
    const uint64_t max_phys_page = 0x000FFFFFFFFFF000ULL;
    if (!phys_base || !length || (virt_base & page_mask) != 0ULL ||
        virt_base >= 0x0000800000000000ULL) return 0ULL;

    uint64_t phys_first = phys_base & ~page_mask;
    uint64_t offset = phys_base - phys_first;
    if (length > UINT64_MAX - offset) return 0ULL;
    uint64_t span = length + offset;
    if (span > UINT64_MAX - page_mask) return 0ULL;
    uint64_t map_bytes = (span + page_mask) & ~page_mask;
    if (!map_bytes || phys_first > max_phys_page ||
        map_bytes - PAGE_SIZE > max_phys_page - phys_first ||
        virt_base > 0x00007FFFFFFFFFFFULL - (map_bytes - 1ULL)) return 0ULL;

    uint64_t active_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(active_cr3));
    uint64_t* active_root = (uint64_t*)(active_cr3 & ~0xFFFULL);
    uint64_t* roots[2] = { active_root, (uint64_t*)user_pml4 };
    uint64_t flags = 0x1BULL; /* P|RW|PWT|PCD: supervisor-only UC MMIO. */
    if (aegis_nxe_enabled) flags |= (1ULL << 63);
    const uint64_t required_leaf_flags =
        (1ULL << 0) | (1ULL << 1) | (1ULL << 2) |
        (1ULL << 3) | (1ULL << 4) | (1ULL << 63);

    for (uint32_t r = 0U; r < 2U; ++r) {
        uint64_t* root = roots[r];
        if (!root || (r == 1U && root == roots[0])) continue;
        for (uint64_t delta = 0ULL; delta < map_bytes; delta += PAGE_SIZE) {
            uint64_t va = virt_base + delta;
            uint64_t expected = phys_first + delta;
            uint64_t actual = 0ULL;
            uint64_t leaf = 0ULL;
            uint8_t large_page = 0U;
            if (arkm_x_mmio_translate(root, va, &actual, &leaf, &large_page)) {
                uint64_t pat_mask = large_page ? (1ULL << 12) : (1ULL << 7);
                if ((actual & ~page_mask) != expected ||
                    (leaf & required_leaf_flags) != (flags & required_leaf_flags) ||
                    (leaf & pat_mask) != 0ULL) return 0ULL;
                continue;
            }
            vmm_map_page(root, va, expected, flags);
            if (!arkm_x_mmio_translate(root, va, &actual, &leaf, &large_page))
                return 0ULL;
            uint64_t pat_mask = large_page ? (1ULL << 12) : (1ULL << 7);
            if ((actual & ~page_mask) != expected ||
                (leaf & required_leaf_flags) != (flags & required_leaf_flags) ||
                (leaf & pat_mask) != 0ULL) return 0ULL;
        }
    }

    /* Page-table branches can be shared between the active and user roots. */
    __asm__ volatile("mov %0, %%cr3" : : "r"(active_cr3 & ~0xFFFULL) : "memory");
    return virt_base + offset;
}

uint16_t arkm_iommu_read_u16(const uint8_t *p) {
    uint16_t v = 0U;
    if (p) memcpy(&v, p, sizeof(v));
    return v;
}

uint64_t arkm_iommu_read_u64(const uint8_t *p) {
    uint64_t v = 0ULL;
    if (p) memcpy(&v, p, sizeof(v));
    return v;
}

int arkm_iommu_alloc_page(uint64_t **out) {
    if (!out) return 0;
    void *page = pmm_alloc_page();
    if (!page || (((uint64_t)(uintptr_t)page) & (PAGE_SIZE - 1ULL))) return 0;
    memset(page, 0, PAGE_SIZE);
    *out = (uint64_t *)page;
    return 1;
}

uint64_t arkm_iommu_nonleaf_flags(uint8_t backend) {
    if (backend == ARKM_IOMMU_BACKEND_AMDVI)
        return 1ULL | (1ULL << 61) | (1ULL << 62); /* P | IR | IW */
    return 0x3ULL; /* Intel second-level P | R | W */
}

uint64_t *arkm_iommu_next_table(uint64_t *parent, uint32_t index,
                                      uint8_t backend) {
    if (!parent || index >= 512U) return NULL;
    uint64_t entry = parent[index];
    if (entry & 1ULL) return (uint64_t *)(uintptr_t)(entry & ARKM_IOMMU_PAGE_MASK);
    uint64_t *child = NULL;
    if (!arkm_iommu_alloc_page(&child)) return NULL;
    parent[index] = ((uint64_t)(uintptr_t)child & ARKM_IOMMU_PAGE_MASK) |
                    arkm_iommu_nonleaf_flags(backend);
    __asm__ volatile("mfence" ::: "memory");
    return child;
}

int arkm_iommu_map_one(arkm_iommu_domain_t *domain,
                              uint64_t iova, uint64_t phys,
                              uint32_t permissions) {
    if (!domain || !domain->active || !domain->pml4 ||
        (iova & (PAGE_SIZE - 1ULL)) || (phys & (PAGE_SIZE - 1ULL)) ||
        iova >= ARKM_IOMMU_ADDR_LIMIT || phys >= ARKM_IOMMU_ADDR_LIMIT ||
        (permissions & ~(ARKM_IOMMU_PERM_READ | ARKM_IOMMU_PERM_WRITE)) ||
        !(permissions & (ARKM_IOMMU_PERM_READ | ARKM_IOMMU_PERM_WRITE)))
        return 0;

    uint32_t pml4_i = (uint32_t)((iova >> 39) & 0x1FFULL);
    uint32_t pdpt_i = (uint32_t)((iova >> 30) & 0x1FFULL);
    uint32_t pd_i = (uint32_t)((iova >> 21) & 0x1FFULL);
    uint32_t pt_i = (uint32_t)((iova >> 12) & 0x1FFULL);
    uint64_t *pdpt = arkm_iommu_next_table(domain->pml4, pml4_i, domain->backend);
    if (!pdpt) return 0;
    uint64_t *pd = arkm_iommu_next_table(pdpt, pdpt_i, domain->backend);
    if (!pd) return 0;
    uint64_t *pt = arkm_iommu_next_table(pd, pd_i, domain->backend);
    if (!pt) return 0;

    uint64_t old = pt[pt_i];
    uint64_t perm;
    if (domain->backend == ARKM_IOMMU_BACKEND_AMDVI) {
        perm = 1ULL;
        if (permissions & ARKM_IOMMU_PERM_READ) perm |= 1ULL << 61;
        if (permissions & ARKM_IOMMU_PERM_WRITE) perm |= 1ULL << 62;
    } else {
        perm = 1ULL;
        if (permissions & ARKM_IOMMU_PERM_READ) perm |= 1ULL << 0;
        if (permissions & ARKM_IOMMU_PERM_WRITE) perm |= 1ULL << 1;
    }
    uint64_t wanted = (phys & ARKM_IOMMU_PAGE_MASK) | perm;
    if (old & 1ULL) {
        uint64_t permission_mask = (domain->backend == ARKM_IOMMU_BACKEND_AMDVI)
            ? ((1ULL << 61) | (1ULL << 62)) : 0x3ULL;
        if ((old & ARKM_IOMMU_PAGE_MASK) != (wanted & ARKM_IOMMU_PAGE_MASK) ||
            (old & permission_mask) != (wanted & permission_mask)) return 0;
        return 1; /* Exact mapping already exists. */
    }
    pt[pt_i] = wanted;
    __asm__ volatile("mfence" ::: "memory");
    domain->mapped_pages++;
    return 1;
}

arkm_iommu_domain_t *arkm_iommu_domain_get(uint8_t bus,
                                                   uint8_t slot,
                                                   uint8_t func,
                                                   int create) {
    if (slot >= 32U || func >= 8U) return NULL;
    uint16_t requester_id = (uint16_t)(((uint16_t)bus << 8) |
                                       ((uint16_t)slot << 3) | func);
    if (arkm_iommu_discovery.amdvi_eligible &&
        !arkm_iommu_discovery.vtd_eligible &&
        !arkm_iommu_amd_device_is_covered(requester_id)) return NULL;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&arkm_iommu_domains_lock, &irq);
    for (uint32_t i = 0U; i < ARKM_IOMMU_MAX_DOMAINS; ++i) {
        arkm_iommu_domain_t *d = &arkm_iommu_domains[i];
        if (d->active && d->bus == bus && d->slot == slot && d->func == func) {
            arkm_unlock_irqrestore(&arkm_iommu_domains_lock, irq);
            return d;
        }
    }
    if (!create || !arkm_iommu_tables_ready || arkm_iommu_next_domain_id == 0U) {
        arkm_unlock_irqrestore(&arkm_iommu_domains_lock, irq);
        return NULL;
    }
    for (uint32_t i = 0U; i < ARKM_IOMMU_MAX_DOMAINS; ++i) {
        arkm_iommu_domain_t *d = &arkm_iommu_domains[i];
        if (d->active) continue;
        uint64_t *root = NULL;
        if (!arkm_iommu_alloc_page(&root)) {
            arkm_unlock_irqrestore(&arkm_iommu_domains_lock, irq);
            return NULL;
        }
        memset(d, 0, sizeof(*d));
        d->active = 1U;
        d->backend = arkm_iommu_discovery.vtd_eligible ? ARKM_IOMMU_BACKEND_VTD :
                     (arkm_iommu_discovery.amdvi_eligible ? ARKM_IOMMU_BACKEND_AMDVI :
                      ARKM_IOMMU_BACKEND_SOFTWARE);
        d->bus = bus; d->slot = slot; d->func = func;
        d->domain_id = arkm_iommu_next_domain_id++;
        d->generation = arkm_iommu_domain_generation++;
        d->next_iova = 0x0000800000000000ULL; /* Separate high IOVA aperture. */
        d->pml4 = root;
        d->pml4_phys = (uint64_t)(uintptr_t)root;
        d->lock = 0;

        /* Publish Intel legacy root/context entries.  The hardware tables are
         * prepared now; activation is a separate, guarded operation. */
        if (d->backend == ARKM_IOMMU_BACKEND_VTD) {
            if (!arkm_iommu_vtd_context[bus]) {
                uint64_t *ctx = NULL;
                if (!arkm_iommu_alloc_page(&ctx)) {
                    memset(d, 0, sizeof(*d));
                    arkm_unlock_irqrestore(&arkm_iommu_domains_lock, irq);
                    return NULL;
                }
                arkm_iommu_vtd_context[bus] = ctx;
                arkm_iommu_vtd_root[bus].lo =
                    ((uint64_t)(uintptr_t)ctx & ARKM_IOMMU_PAGE_MASK) |
                    ARKM_IOMMU_CONTEXT_PRESENT;
                arkm_iommu_vtd_root[bus].hi = 0ULL;
            }
            uint32_t devfn = ((uint32_t)slot << 3) | func;
            uint64_t *ctx = arkm_iommu_vtd_context[bus];
            arkm_iommu_128_t *ce = (arkm_iommu_128_t *)(void *)&ctx[devfn * 2U];
            ce->lo = (d->pml4_phys & ARKM_IOMMU_PAGE_MASK) | 1ULL; /* P=1, TT=00b (multi-level) */
            ce->hi = 2ULL | ((uint64_t)d->domain_id << 8); /* AW=4-level */
        } else if (d->backend == ARKM_IOMMU_BACKEND_AMDVI) {
            /* AMD DTE: valid + translation-valid, 4-level host page table,
             * read/write permission, and DomainID at DTE bits 95:80. */
            if (!arkm_iommu_amd_dte_table) {
                memset(d, 0, sizeof(*d));
                arkm_unlock_irqrestore(&arkm_iommu_domains_lock, irq);
                return NULL;
            }
            arkm_iommu_amd_dte_t *dte = &arkm_iommu_amd_dte_table[requester_id];
            dte->qword[0] = (d->pml4_phys & ARKM_IOMMU_PAGE_MASK) |
                            (4ULL << 9) | (1ULL << 62) | (1ULL << 61) |
                            (1ULL << 1) | 1ULL;
            dte->qword[1] = (uint64_t)d->domain_id; /* DomainID occupies DTE bits 79:64. */
        }
        arkm_unlock_irqrestore(&arkm_iommu_domains_lock, irq);
        return d;
    }
    arkm_unlock_irqrestore(&arkm_iommu_domains_lock, irq);
    return NULL;
}

int arkm_iommu_map_iova(uint8_t bus, uint8_t slot, uint8_t func,
                               uint64_t iova, uint64_t phys, uint64_t length,
                               uint32_t permissions) {
    /* No live IOTLB invalidation path exists yet.  Never mutate page tables
     * once translation is active; the current implementation is pre-map only. */
    if (arkm_iommu_translation_active) return 0;
    if (!length || length > (16ULL * 1024ULL * 1024ULL) ||
        (iova & (PAGE_SIZE - 1ULL)) || (phys & (PAGE_SIZE - 1ULL)) ||
        (length & (PAGE_SIZE - 1ULL)) ||
        iova >= ARKM_IOMMU_ADDR_LIMIT || phys >= ARKM_IOMMU_ADDR_LIMIT ||
        length > ARKM_IOMMU_ADDR_LIMIT - iova ||
        length > ARKM_IOMMU_ADDR_LIMIT - phys) return 0;
    arkm_iommu_domain_t *d = arkm_iommu_domain_get(bus, slot, func, 1);
    if (!d || d->poisoned) return 0;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&d->lock, &irq);
    for (uint64_t off = 0ULL; off < length; off += PAGE_SIZE) {
        if (!arkm_iommu_map_one(d, iova + off, phys + off, permissions)) {
            /* Keep the domain non-activatable after a partial install. */
            d->poisoned = 1U;
            arkm_unlock_irqrestore(&d->lock, irq);
            return 0;
        }
    }
    arkm_unlock_irqrestore(&d->lock, irq);
    return 1;
}

int arkm_iommu_map_dma_alloc(uint8_t bus, uint8_t slot, uint8_t func,
                             uint64_t phys, uint64_t length,
                             uint32_t permissions, uint64_t *dma_address) {
    if (!dma_address || !length || phys > UINT64_MAX - length ||
        arkm_iommu_translation_active) return 0;
    if (!arkm_iommu_tables_ready) return 0;
    uint64_t offset = phys & (PAGE_SIZE - 1ULL);
    uint64_t page_phys = phys & ~(PAGE_SIZE - 1ULL);
    uint64_t span = offset + length;
    if (span > UINT64_MAX - (PAGE_SIZE - 1ULL)) return 0;
    uint64_t rounded = (span + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    if (!rounded || rounded > (16ULL * 1024ULL * 1024ULL) ||
        page_phys >= ARKM_IOMMU_ADDR_LIMIT ||
        rounded > ARKM_IOMMU_ADDR_LIMIT - page_phys) return 0;

    arkm_iommu_domain_t *d = arkm_iommu_domain_get(bus, slot, func, 1);
    if (!d || d->poisoned) return 0;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&d->lock, &irq);
    uint64_t iova = (d->next_iova + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    if (iova < d->next_iova || iova >= ARKM_IOMMU_ADDR_LIMIT ||
        rounded > ARKM_IOMMU_ADDR_LIMIT - iova) {
        arkm_unlock_irqrestore(&d->lock, irq);
        return 0;
    }
    for (uint64_t off = 0ULL; off < rounded; off += PAGE_SIZE) {
        if (!arkm_iommu_map_one(d, iova + off, page_phys + off, permissions)) {
            d->poisoned = 1U;
            arkm_unlock_irqrestore(&d->lock, irq);
            return 0;
        }
    }
    d->next_iova = iova + rounded;
    *dma_address = iova + offset;
    arkm_unlock_irqrestore(&d->lock, irq);
    return 1;
}

int arkm_iommu_prepare_dma(uint8_t bus, uint8_t slot, uint8_t func,
                                  uint64_t phys, uint64_t length,
                                  uint32_t permissions, uint64_t *dma_address) {
    if (!length || phys > UINT64_MAX - length) return 0;
    if (dma_address) *dma_address = phys;
    if (!arkm_iommu_tables_ready) return 1; /* Legacy physical-DMA fallback. */
    uint64_t page_phys = phys & ~(PAGE_SIZE - 1ULL);
    uint64_t end_phys = phys + length;
    if (end_phys > UINT64_MAX - (PAGE_SIZE - 1ULL)) return 0;
    uint64_t page_end = (end_phys + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    if (page_end < page_phys || page_end > ARKM_IOMMU_ADDR_LIMIT ||
        page_end - page_phys > (16ULL * 1024ULL * 1024ULL)) return 0;
    if (!arkm_iommu_map_iova(bus, slot, func, page_phys, page_phys,
                             page_end - page_phys, permissions)) return 0;
    if (dma_address) *dma_address = phys; /* Identity IOVA for existing drivers. */
    return 1;
}

int arkm_iommu_domain_has_dma(uint8_t bus, uint8_t slot, uint8_t func) {
    arkm_iommu_domain_t *d = arkm_iommu_domain_get(bus, slot, func, 0);
    return d && !d->poisoned && d->mapped_pages != 0U;
}

int arkm_iommu_pci_command_allowed(uint8_t bus, uint8_t slot,
                                           uint8_t func, uint16_t command) {
    if (!(command & 0x0004U) || !arkm_iommu_translation_active) return 1;
    return arkm_iommu_domain_has_dma(bus, slot, func);
}

int arkm_iommu_dmar_parse(struct ACPISDTHeader *table) {
    if (!table || table->Length < sizeof(arkm_dmar_header_t)) return 0;
    arkm_dmar_header_t *dh = (arkm_dmar_header_t *)table;
    arkm_iommu_discovery.host_address_width = (uint8_t)(dh->host_address_width + 1U);
    uint8_t *p = (uint8_t *)table + sizeof(*dh);
    uint8_t *end = (uint8_t *)table + table->Length;
    uint32_t drhd_total = 0U;
    uint32_t include_all = 0U;
    uint32_t scope_bytes = 0U;
    uint32_t unsupported = 0U;
    while (p < end) {
        if ((uint64_t)(end - p) < sizeof(arkm_dmar_subheader_t)) return 0;
        uint16_t type = arkm_iommu_read_u16(p);
        uint16_t length = arkm_iommu_read_u16(p + 2U);
        if (length < sizeof(arkm_dmar_subheader_t) ||
            (uint64_t)(end - p) < length) return 0;
        if (type == 0U) { /* DRHD */
            if (length < sizeof(arkm_dmar_drhd_t)) return 0;
            arkm_dmar_drhd_t *drhd = (arkm_dmar_drhd_t *)(void *)p;
            drhd_total++;
            arkm_iommu_discovery.drhd_count++;
            if (drhd->segment != 0U || !drhd->register_base ||
                (drhd->register_base & (PAGE_SIZE - 1ULL))) unsupported++;
            if (drhd->flags & 1U) {
                include_all++;
                arkm_iommu_discovery.include_all_count++;
                if (!arkm_iommu_discovery.first_drhd_base)
                    arkm_iommu_discovery.first_drhd_base = drhd->register_base;
                arkm_iommu_discovery.segment = drhd->segment;
            }
            /* Device scopes are currently not resolved through PCI bridge
             * ancestry. A non-empty scope therefore blocks enablement. */
            scope_bytes += (uint32_t)length - (uint32_t)sizeof(*drhd);
            if (length > sizeof(*drhd)) unsupported++;
        } else if (type == 1U) { /* RMRR */
            if (length < sizeof(arkm_dmar_rmrr_t)) return 0;
            arkm_dmar_rmrr_t *rmrr = (arkm_dmar_rmrr_t *)(void *)p;
            if (rmrr->base_address > rmrr->limit_address ||
                (rmrr->base_address & (PAGE_SIZE - 1ULL)) ||
                ((rmrr->limit_address + 1ULL) & (PAGE_SIZE - 1ULL))) unsupported++;
            arkm_iommu_discovery.rmrr_count++;
            unsupported++;
        } else if (type == 2U) { /* ATSR */
            arkm_iommu_discovery.ats_scope_count++;
            unsupported++;
        } else if (type == 3U || type == 4U || type == 5U) {
            /* RHSA, ANDD, SATC: not required by this narrow legacy-mode path. */
            unsupported++;
        } else {
            unsupported++;
        }
        p += length;
    }
    if (p != end || drhd_total != 1U || include_all != 1U ||
        scope_bytes != 0U || unsupported != 0U ||
        arkm_iommu_discovery.host_address_width < 48U ||
        arkm_iommu_discovery.host_address_width > 52U) return 0;
    return 1;
}

void arkm_iommu_amd_mark_device(uint16_t devid) {
    arkm_iommu_amd_device_coverage[devid >> 3] |= (uint8_t)(1U << (devid & 7U));
}

int arkm_iommu_amd_device_is_covered(uint16_t devid) {
    if (arkm_iommu_amd_all_devices) return 1;
    return (arkm_iommu_amd_device_coverage[devid >> 3] &
            (uint8_t)(1U << (devid & 7U))) != 0U;
}

int arkm_iommu_ivhd_entries_parse(uint8_t *p, uint8_t *end) {
    uint16_t range_start = 0U;
    int range_open = 0;
    while (p < end) {
        uint8_t type = p[0];
        uint32_t entry_length;
        if (type < 0x80U) entry_length = 4U << (type >> 6);
        else if (type == 0xF0U) {
            if ((uint64_t)(end - p) < 22ULL) return 0;
            entry_length = 22U + p[21];
        } else return 0; /* Unsupported variable/special entry: fail closed. */
        if (entry_length == 0U || (uint64_t)(end - p) < entry_length) return 0;
        if ((type & 0xC0U) != 0U || entry_length != 4U) return 0;

        uint16_t devid = arkm_iommu_read_u16(p + 1U);
        switch (type) {
            case 0x00U: /* PAD4 */
                if (range_open) return 0;
                break;
            case 0x01U: /* ALL */
                if (range_open) return 0;
                arkm_iommu_amd_all_devices = 1U;
                break;
            case 0x02U: /* SELECT */
                if (range_open) return 0;
                arkm_iommu_amd_mark_device(devid);
                break;
            case 0x03U: /* SELECT_RANGE_START */
                if (range_open) return 0;
                range_start = devid;
                range_open = 1;
                break;
            case 0x04U: /* RANGE_END */
                if (!range_open || devid < range_start) return 0;
                for (uint32_t id = range_start; id <= (uint32_t)devid; ++id)
                    arkm_iommu_amd_mark_device((uint16_t)id);
                range_open = 0;
                break;
            default:
                return 0;
        }
        p += entry_length;
    }
    return p == end && !range_open;
}

int arkm_iommu_ivrs_parse(struct ACPISDTHeader *table) {
    if (!table || table->Length < sizeof(arkm_ivrs_header_t)) return 0;
    arkm_ivrs_header_t *ivrs_header = (arkm_ivrs_header_t *)(void *)table;
    /* The page-table builder currently implements AMD Mode=4 (48-bit IOVA).
     * Reject firmware that advertises narrower physical or virtual widths. */
    uint32_t physical_width = (ivrs_header->iv_info & 0x00007F00U) >> 8;
    uint32_t virtual_width = (ivrs_header->iv_info & 0x003F8000U) >> 15;
    if (physical_width < 48U || physical_width > 52U || virtual_width < 48U)
        return 0;
    arkm_iommu_discovery.host_address_width = (uint8_t)physical_width;
    uint8_t *p = (uint8_t *)table + sizeof(arkm_ivrs_header_t);
    uint8_t *end = (uint8_t *)table + table->Length;
    uint32_t ivhd_total = 0U;
    uint32_t ivmd_total = 0U;
    uint32_t unsupported = 0U;

    while (p < end) {
        if ((uint64_t)(end - p) < 4ULL) return 0;
        uint8_t type = p[0];
        uint16_t length = arkm_iommu_read_u16(p + 2U);
        if (length < 4U || (uint64_t)(end - p) < length) return 0;

        if (type == 0x10U || type == 0x11U || type == 0x40U) {
            uint32_t header_length = (type == 0x10U) ? 24U : 40U;
            if (length < header_length) return 0;
            arkm_ivrs_ivhd_t *ivhd = (arkm_ivrs_ivhd_t *)(void *)p;
            ivhd_total++;
            if (ivhd_total > ARKM_IOMMU_MAX_IVHD) unsupported++;
            arkm_iommu_discovery.ivhd_count++;
            if (!arkm_iommu_discovery.first_ivhd_base)
                arkm_iommu_discovery.first_ivhd_base = ivhd->register_base;
            if (!ivhd->register_base || (ivhd->register_base & (PAGE_SIZE - 1ULL)) ||
                ivhd->segment != 0U) unsupported++;
            if (!arkm_iommu_ivhd_entries_parse(p + header_length, p + length))
                unsupported++;
        } else if (type == 0x20U || type == 0x21U || type == 0x22U) {
            /* IVMD records carry unity-map/exclusion semantics. Their fixed
             * fields are range-checked, but this backend does not yet install
             * those firmware mappings, so any IVMD blocks activation. */
            if (length < 32U) return 0;
            uint16_t segment = arkm_iommu_read_u16(p + 8U);
            uint64_t range_start = arkm_iommu_read_u64(p + 16U);
            uint64_t range_length = arkm_iommu_read_u64(p + 24U);
            if (segment != 0U || range_length == 0ULL ||
                range_start > UINT64_MAX - range_length) return 0;
            ivmd_total++;
            arkm_iommu_discovery.ivmd_count++;
            unsupported++;
        } else {
            unsupported++;
        }
        p += length;
    }

    if (p != end || ivhd_total != 1U || ivmd_total != 0U || unsupported != 0U)
        return 0;
    if (!arkm_iommu_amd_all_devices) {
        uint32_t any = 0U;
        for (uint32_t i = 0U; i < sizeof(arkm_iommu_amd_device_coverage); ++i)
            any |= arkm_iommu_amd_device_coverage[i];
        if (!any) return 0;
    }
    return 1;
}

void arkm_iommu_discover(void) {
    memset(&arkm_iommu_discovery, 0, sizeof(arkm_iommu_discovery));
    memset(arkm_iommu_domains, 0, sizeof(arkm_iommu_domains));
    memset(arkm_iommu_vtd_context, 0, sizeof(arkm_iommu_vtd_context));
    arkm_iommu_amd_dte_table = NULL;
    arkm_iommu_amd_deny_root = NULL;
    arkm_iommu_amd_all_devices = 0U;
    memset(arkm_iommu_amd_device_coverage, 0, sizeof(arkm_iommu_amd_device_coverage));
    arkm_iommu_vtd_root = NULL;
    arkm_iommu_tables_ready = 0U;
    arkm_iommu_translation_active = 0U;
    arkm_iommu_next_domain_id = 1U;

    struct ACPISDTHeader *dmar = arkm_x_acpi_table("DMAR");
    if (dmar) {
        arkm_iommu_discovery.dmar_present = 1U;
        arkm_iommu_discovery.dmar_valid =
            (uint8_t)arkm_iommu_dmar_parse(dmar);
        if (arkm_iommu_discovery.dmar_valid) {
            arkm_iommu_discovery.vtd_eligible = 1U;
        } else {
            arkm_iommu_discovery.unsupported_topology = 1U;
        }
    }

    struct ACPISDTHeader *ivrs = arkm_x_acpi_table("IVRS");
    if (ivrs) {
        arkm_iommu_discovery.ivrs_present = 1U;
        arkm_iommu_discovery.ivrs_valid =
            (uint8_t)arkm_iommu_ivrs_parse(ivrs);
        if (arkm_iommu_discovery.ivrs_valid) {
            /* AMD DTE and four-level page-table domains are staged in RAM.
             * Hardware register/command-buffer initialization is not enabled
             * by this Phase 9 boot path. */
            arkm_iommu_discovery.amdvi_eligible = 1U;
        } else {
            arkm_iommu_discovery.unsupported_topology = 1U;
        }
    }

    if (arkm_iommu_discovery.vtd_eligible) {
        uint64_t *root_page = NULL;
        if (arkm_iommu_alloc_page(&root_page)) {
            arkm_iommu_vtd_root = (arkm_iommu_128_t *)(void *)root_page;
            arkm_iommu_tables_ready = 1U;
        } else {
            arkm_iommu_discovery.vtd_eligible = 0U;
        }
    } else if (arkm_iommu_discovery.amdvi_eligible) {
        arkm_iommu_amd_deny_root = NULL;
        void *dte_memory = pmm_alloc_contiguous_pages(ARKM_IOMMU_DTE_PAGES);
        if (dte_memory && arkm_iommu_alloc_page(&arkm_iommu_amd_deny_root)) {
            arkm_iommu_amd_dte_table =
                (arkm_iommu_amd_dte_t *)(void *)dte_memory;
            /* A V=1, TV=1 entry rooted at an empty page table denies any
             * requester not subsequently assigned a mapped per-device root. */
            uint64_t deny_qword0 =
                ((uint64_t)(uintptr_t)arkm_iommu_amd_deny_root & ARKM_IOMMU_PAGE_MASK) |
                (4ULL << 9) | (1ULL << 1) | 1ULL;
            for (uint32_t id = 0U; id < ARKM_IOMMU_DTE_ENTRIES; ++id) {
                arkm_iommu_amd_dte_table[id].qword[0] = deny_qword0;
                arkm_iommu_amd_dte_table[id].qword[1] = 0ULL;
            }
            __asm__ volatile("mfence" ::: "memory");
            arkm_iommu_tables_ready = 1U;
        } else {
            if (dte_memory)
                pmm_free_contiguous_pages(dte_memory, ARKM_IOMMU_DTE_PAGES);
            if (arkm_iommu_amd_deny_root) {
                pmm_free_page(arkm_iommu_amd_deny_root);
                arkm_iommu_amd_deny_root = NULL;
            }
            arkm_iommu_discovery.amdvi_eligible = 0U;
        }
    }

    arkm_iommu_discovery.present =
        (uint8_t)(arkm_iommu_discovery.dmar_present || arkm_iommu_discovery.ivrs_present);
    arkm_iommu_discovery.valid =
        (uint8_t)(arkm_iommu_discovery.vtd_eligible || arkm_iommu_discovery.amdvi_eligible);
    arkm_iommu_discovery.translation_active = 0U;
    qemu_serial_write("[IOMMU] DMAR=");
    qemu_serial_write(arkm_iommu_discovery.dmar_valid ? "VALID" :
                      (arkm_iommu_discovery.dmar_present ? "INVALID" : "ABSENT"));
    qemu_serial_write(" IVRS=");
    qemu_serial_write(arkm_iommu_discovery.ivrs_valid ? "STRUCTURE-VALID/STAGED" :
                      (arkm_iommu_discovery.ivrs_present ? "UNSUPPORTED/INVALID" : "ABSENT"));
    qemu_serial_write(arkm_iommu_tables_ready ?
        " domains=READY hardware-translation=OFF (quiesce gate pending)\n" :
        " domains=UNAVAILABLE hardware-translation=OFF (legacy DMA retained)\n");
}

int arkm_iommu_verify_busmaster_coverage(void) {
    if (!arkm_iommu_tables_ready || !arkm_pci_ecam_ready ||
        arkm_pci_ecam_region_count == 0U) return 0;
    /* Do not claim segment-wide coverage when the MCFG map exposes only a
     * subset of buses. Every bus in segment 0 must be reachable via ECAM. */
    for (uint32_t bus = 0U; bus < 256U; ++bus) {
        int covered = 0;
        for (uint32_t region = 0U; region < arkm_pci_ecam_region_count; ++region) {
            arkm_pci_ecam_region_t *r = &arkm_pci_ecam_regions[region];
            if (r->valid && r->segment_group == 0U &&
                bus >= r->start_bus && bus <= r->end_bus) {
                covered = 1;
                break;
            }
        }
        if (!covered) return 0;
    }
    uint32_t scanned = 0U;
    for (uint32_t region = 0U; region < arkm_pci_ecam_region_count; ++region) {
        arkm_pci_ecam_region_t *r = &arkm_pci_ecam_regions[region];
        if (!r->valid || r->segment_group != 0U) continue;
        for (uint32_t bus = r->start_bus; bus <= r->end_bus; ++bus) {
            for (uint32_t slot = 0U; slot < 32U; ++slot) {
                uint16_t vendor0 = pci_config_read_word((uint8_t)bus,
                                                         (uint8_t)slot, 0U, 0U);
                if (vendor0 == 0xFFFFU) continue;
                uint16_t header = pci_config_read_word((uint8_t)bus,
                    (uint8_t)slot, 0U, 0x0EU);
                uint32_t functions = (header & 0x80U) ? 8U : 1U;
                for (uint32_t func = 0U; func < functions; ++func) {
                    uint16_t vendor = pci_config_read_word((uint8_t)bus,
                        (uint8_t)slot, (uint8_t)func, 0U);
                    if (vendor == 0xFFFFU) continue;
                    uint16_t cmd = pci_config_read_word((uint8_t)bus,
                        (uint8_t)slot, (uint8_t)func, 0x04U);
                    scanned++;
                    if ((cmd & 0x0004U) &&
                        !arkm_iommu_domain_has_dma((uint8_t)bus, (uint8_t)slot,
                                                   (uint8_t)func)) return 0;
                }
            }
        }
    }
    return scanned != 0U;
}

void arkm_iommu_report_busmaster_coverage(void) {
    if (!arkm_iommu_tables_ready) return;
    qemu_serial_write(arkm_iommu_verify_busmaster_coverage()
        ? "[IOMMU] staged DMA mappings cover every active PCI bus master\n"
        : "[IOMMU] DMA coverage incomplete; hardware translation remains disabled\n");
}

void arkm_x_pci_enable_memory_only(uint8_t bus,uint8_t slot,uint8_t func) {
    uint16_t cmd=pci_config_read_word(bus,slot,func,0x04);
    uint16_t want=(uint16_t)((cmd | (1U<<1)) & ~(1U<<2)); /* Quiesce DMA; memory-space only. */
    if(want!=cmd) pci_config_write_word(bus,slot,func,0x04,want);
}

void arkm_x_pci_enable_mem_busmaster(uint8_t bus,uint8_t slot,uint8_t func) {
    uint16_t cmd=pci_config_read_word(bus,slot,func,0x04);
    uint16_t want=(uint16_t)(cmd | (1U<<1) | (1U<<2)); /* Memory Space + Bus Master */
    if(want!=cmd) pci_config_write_word(bus,slot,func,0x04,want);
}

uint64_t arkm_x_pci_bar64(uint8_t bus,uint8_t slot,uint8_t func) {
    return arkm_x_pci_find_mmio_bar(bus,slot,func);
}

uint64_t arkm_x_pci_find_mmio_bar(uint8_t bus,uint8_t slot,uint8_t func) {
    /* Prefer BAR0 but accept any non-I/O memory BAR. This is useful for
     * QEMU/device-model variations and avoids assuming the controller's
     * firmware-assigned register window must live in BAR0. */
    for(uint8_t off=0x10; off<=0x24; off=(uint8_t)(off+4U)) {
        uint32_t lo=pci_config_read_dword(bus,slot,func,off);
        if(lo==0U || lo==0xFFFFFFFFU || (lo&1U)) continue;
        uint64_t base=(uint64_t)(lo & 0xFFFFFFF0U);
        uint8_t type=(uint8_t)((lo>>1)&3U);
        if(type==2U && off<0x24U) {
            uint32_t hi=pci_config_read_dword(bus,slot,func,(uint8_t)(off+4U));
            if(hi==0xFFFFFFFFU) continue;
            base|=((uint64_t)hi<<32);
            off=(uint8_t)(off+4U);
        }
        if(base) return base;
    }
    return 0;
}

int arkm_x8_find_pci_relaxed(uint8_t class_code,uint8_t subclass,int prog_if,
                                        uint8_t* bus,uint8_t* slot,uint8_t* func,uint64_t* bar0,
                                        uint16_t* vendor,uint16_t* device,uint8_t* command_low) {
    for(uint16_t b=0;b<256U;b++) for(uint16_t sl=0;sl<32U;sl++){
        uint16_t vend0=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0); if(vend0==0xFFFFU) continue;
        uint16_t ht=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0x0E); uint16_t funcs=(ht&0x80U)?8U:1U;
        for(uint16_t f=0;f<funcs;f++){
            uint8_t bb=(uint8_t)b,ss=(uint8_t)sl,ff=(uint8_t)f;
            uint16_t vend=pci_config_read_word(bb,ss,ff,0); if(vend==0xFFFFU) continue;
            uint32_t cr=pci_config_read_dword(bb,ss,ff,0x08);
            if(((cr>>24)&0xFFU)!=class_code || ((cr>>16)&0xFFU)!=subclass) continue;
            if(prog_if>=0 && (int)((cr>>8)&0xFFU)!=prog_if) continue;
            if (bus) *bus = bb;
            if (slot) *slot = ss;
            if (func) *func = ff;
            if (bar0) *bar0 = arkm_x_pci_bar64(bb, ss, ff);
            if (vendor) *vendor = vend;
            if (device) *device = pci_config_read_word(bb, ss, ff, 0x02);
            if (command_low) *command_low = (uint8_t)pci_config_read_word(bb, ss, ff, 0x04);
            return 1;
        }
    }
    return 0;
}

uint32_t arkm_x8_pci_cf8_read32_raw(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    /* Historical private name retained to preserve diagnostic call sites;
     * the implementation now reads the ECAM aperture only. */
    return pci_config_read_dword(bus, slot, func, offset);
}

void arkm_x8_pci_raw_diag(void) {
    static const uint8_t slots[] = { 3U, 5U, 6U };
    for (uint32_t i = 0; i < sizeof(slots); i++) {
        uint8_t slot = slots[i];
        uint32_t wrap_id = pci_config_read_dword(0, slot, 0, 0x00);
        uint32_t raw_id  = arkm_x8_pci_cf8_read32_raw(0, slot, 0, 0x00);
        uint32_t wrap_cl = pci_config_read_dword(0, slot, 0, 0x08);
        uint32_t raw_cl  = arkm_x8_pci_cf8_read32_raw(0, slot, 0, 0x08);
        uint32_t wrap_b0 = pci_config_read_dword(0, slot, 0, 0x10);
        uint32_t raw_b0  = arkm_x8_pci_cf8_read32_raw(0, slot, 0, 0x10);

        arkm_x_write_dec_line("PCI ECAM SLOT: ", slot);
        arkm_x_write_hex_line("PCI ECAM ID: ", wrap_id);
        arkm_x_write_hex_line("PCI ECAM ID CHECK: ", raw_id);
        arkm_x_write_hex_line("PCI ECAM CLASS: ", wrap_cl);
        arkm_x_write_hex_line("PCI ECAM CLASS CHECK: ", raw_cl);
        arkm_x_write_hex_line("PCI ECAM BAR0: ", wrap_b0);
        arkm_x_write_hex_line("PCI ECAM BAR0 CHECK: ", raw_b0);
    }
}

void arkm_x8_pci_bus0_raw_enum(void) {
    /*
     * Read-only diagnostic: enumerate every function on PCI bus 0 directly
     * through the ECAM config-space mapping. No BAR probing and no PCI command-register writes.
     */
    uint32_t count = 0;
    arkm6_luna_shell_line("PCI BUS0 ECAM ENUM:", "BEGIN");

    for (uint16_t slot = 0; slot < 32U; slot++) {
        for (uint16_t func = 0; func < 8U; func++) {
            uint32_t id = arkm_x8_pci_cf8_read32_raw(
                0, (uint8_t)slot, (uint8_t)func, 0x00);
            uint16_t vendor = (uint16_t)(id & 0xFFFFU);
            if (vendor == 0xFFFFU) continue;

            uint32_t classreg = arkm_x8_pci_cf8_read32_raw(
                0, (uint8_t)slot, (uint8_t)func, 0x08);
            uint8_t class_code = (uint8_t)(classreg >> 24);
            uint8_t subclass = (uint8_t)(classreg >> 16);
            uint8_t prog_if = (uint8_t)(classreg >> 8);

            arkm_x_write_dec_line("PCI BUS0 SLOT: ", slot);
            arkm_x_write_dec_line("PCI BUS0 FUNC: ", func);
            arkm_x_write_hex_line("PCI BUS0 VID:DID: ", id);
            arkm_x_write_hex_line("PCI BUS0 CLASS: ",
                                  ((uint32_t)class_code << 16) |
                                  ((uint32_t)subclass << 8) |
                                  prog_if);
            count++;
        }
    }

    arkm_x_write_dec_line("PCI BUS0 ECAM DEVICES: ", count);
    arkm6_luna_shell_line("PCI BUS0 ECAM ENUM:", count ? "END" : "NONE");
}

void arkm_x8_pci_bus0_target_diag(void) {
    /*
     * Compact, read-only target test. Five lines only, so shell output
     * cannot hide the result in the hardware drawer/scroll area.
     */
    static const uint8_t slots[] = { 2U, 3U, 4U, 5U, 6U };

    arkm6_luna_shell_line("PCI ECAM TARGETS:", "BEGIN");

    for (uint32_t i = 0; i < sizeof(slots); i++) {
        uint8_t slot = slots[i];
        uint32_t id = arkm_x8_pci_cf8_read32_raw(0, slot, 0, 0x00);
        uint32_t cls = arkm_x8_pci_cf8_read32_raw(0, slot, 0, 0x08);

        arkm_x_write_dec_line("TARGET SLOT: ", slot);
        arkm_x_write_hex_line("TARGET ID: ", id);
        arkm_x_write_hex_line("TARGET CLASS: ", cls);
    }

    arkm6_luna_shell_line("PCI ECAM TARGETS:", "END");
}

void arkm_x8_pci_debug(void) {
    uint32_t hits=0;
    for(uint16_t b=0;b<256U && hits<8U;b++) for(uint16_t sl=0;sl<32U && hits<8U;sl++){
        uint16_t vend0=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0); if(vend0==0xFFFFU) continue;
        uint16_t ht=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0x0E); uint16_t funcs=(ht&0x80U)?8U:1U;
        for(uint16_t f=0;f<funcs && hits<8U;f++){
            uint8_t bb=(uint8_t)b,ss=(uint8_t)sl,ff=(uint8_t)f; uint16_t vend=pci_config_read_word(bb,ss,ff,0); if(vend==0xFFFFU) continue;
            uint32_t cr=pci_config_read_dword(bb,ss,ff,0x08); uint8_t cls=(uint8_t)(cr>>24),sub=(uint8_t)(cr>>16),pi=(uint8_t)(cr>>8);
            if((cls==0x0CU&&sub==0x03U)|| (cls==0x04U&&sub==0x03U)){
                uint64_t bar=arkm_x_pci_bar64(bb,ss,ff); uint16_t dev=pci_config_read_word(bb,ss,ff,0x02); uint16_t cmd=pci_config_read_word(bb,ss,ff,0x04);
                arkm_x_write_dec_line("PCI BUS: ", b);
                arkm_x_write_dec_line("PCI SLOT: ", sl);
                arkm_x_write_dec_line("PCI FUNC: ", f);
                arkm_x_write_hex_line("PCI VENDOR: ", vend);
                arkm_x_write_hex_line("PCI DEVICE: ", dev);
                arkm_x_write_hex_line("PCI CLASS: ", ((uint32_t)cls << 16) | ((uint32_t)sub << 8) | pi);
                arkm_x_write_hex_line("PCI BAR0: ", bar);
                arkm_x_write_hex_line("PCI CMD: ", cmd);
                hits++;
            }
        }
    }
    arkm_x_write_dec_line("PCI MEDIA HITS: ",hits);
}

int advanced_register_driver(const char* name, uint8_t bus, uint8_t slot, uint8_t func, uint16_t vendor, uint16_t device, uint32_t bar0, uint8_t hotplug) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_driver_lock, &flags);
    if (advanced_driver_count >= ADV_MAX_DRIVERS) { arkm_unlock_irqrestore(&advanced_driver_lock, flags); return -1; }
    uint32_t i = advanced_driver_count++;
    strcpy(advanced_drivers[i].name, name);
    advanced_drivers[i].bus = bus; advanced_drivers[i].slot = slot; advanced_drivers[i].func = func;
    advanced_drivers[i].vendor = vendor; advanced_drivers[i].device = device; advanced_drivers[i].bar0 = bar0;
    advanced_drivers[i].hotpluggable = hotplug; advanced_drivers[i].active = 1;
    advanced_drivers[i].health = ADV_DRIVER_HEALTH_OK;
    advanced_drivers[i].error_count = 0;
    advanced_drivers[i].last_heartbeat = timer_ticks;
    arkm_unlock_irqrestore(&advanced_driver_lock, flags);
    advanced_trace(0x300, ((uint64_t)vendor << 16) | device, bar0);
    return (int)i;
}

int advanced_hotplug_push(uint16_t type, uint8_t bus, uint8_t slot, uint8_t func, uint32_t data) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_hotplug_lock, &flags);
    uint32_t next = (advanced_hotplug_head + 1U) % ADV_MAX_HOTPLUG_EVENTS;
    if (next == advanced_hotplug_tail) {
        /* The queue is bounded. When full, coalesce an already queued record
         * for the same PCI function to its newest state instead of losing a
         * repeated connect/disconnect notification for that function. */
        for (uint32_t i=advanced_hotplug_tail; i!=advanced_hotplug_head;
             i=(i+1U)%ADV_MAX_HOTPLUG_EVENTS) {
            advanced_hotplug_event_t* queued=&advanced_hotplug_queue[i];
            if (queued->bus==bus && queued->slot==slot && queued->func==func) {
                queued->type=type;
                queued->data=data;
                __atomic_fetch_add(&advanced_hotplug_coalesced_count,1U,__ATOMIC_RELAXED);
                arkm_unlock_irqrestore(&advanced_hotplug_lock, flags);
                return 1;
            }
        }
        __atomic_fetch_add(&advanced_hotplug_overflow_count,1U,__ATOMIC_RELAXED);
        arkm_unlock_irqrestore(&advanced_hotplug_lock, flags);
        return 0;
    }
    advanced_hotplug_queue[advanced_hotplug_head].type = type;
    advanced_hotplug_queue[advanced_hotplug_head].bus = bus;
    advanced_hotplug_queue[advanced_hotplug_head].slot = slot;
    advanced_hotplug_queue[advanced_hotplug_head].func = func;
    advanced_hotplug_queue[advanced_hotplug_head].data = data;
    advanced_hotplug_head = next;
    arkm_unlock_irqrestore(&advanced_hotplug_lock, flags);
    return 1;
}

void advanced_driver_heartbeat(uint32_t driver_id) {
    if (driver_id >= advanced_driver_count) return;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_driver_lock, &flags);
    if (advanced_drivers[driver_id].active) {
        advanced_drivers[driver_id].last_heartbeat = timer_ticks;
        advanced_drivers[driver_id].health = ADV_DRIVER_HEALTH_OK;
    }
    arkm_unlock_irqrestore(&advanced_driver_lock, flags);
}

void advanced_driver_health_tick(void) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_driver_lock, &flags);
    for (uint32_t i = 0; i < advanced_driver_count; i++) {
        advanced_driver_t* d = &advanced_drivers[i];
        if (!d->active) continue;
        uint32_t age = timer_ticks - d->last_heartbeat;
        if (age > 5000U && d->health == ADV_DRIVER_HEALTH_OK) {
            d->health = ADV_DRIVER_HEALTH_DEGRADED;
            d->error_count++;
            arkm_prod_state.driver_errors++;
            advanced_trace(0x3F1, i, age);
        }
        if (age > 18000U && d->hotpluggable) {
            d->health = ADV_DRIVER_HEALTH_DEGRADED;
            advanced_trace(0x3F2, i, age);
        }
    }
    arkm_unlock_irqrestore(&advanced_driver_lock, flags);
}

int arkm_xdriver_hotplug_poll(void) {
    int changed=0;
    for (;;) {
        uint64_t irq; arkm_lock_irqsave(&advanced_hotplug_lock,&irq);
        if (advanced_hotplug_tail == advanced_hotplug_head) { arkm_unlock_irqrestore(&advanced_hotplug_lock,irq); break; }
        advanced_hotplug_event_t ev = advanced_hotplug_queue[advanced_hotplug_tail];
        advanced_hotplug_tail = (advanced_hotplug_tail + 1U) % ADV_MAX_HOTPLUG_EVENTS;
        arkm_unlock_irqrestore(&advanced_hotplug_lock,irq);
        changed++;
        arkm_x_hotplug_tests++;
        uint64_t driver_flags;
        arkm_lock_irqsave(&advanced_driver_lock,&driver_flags);
        for (uint32_t i=0;i<advanced_driver_count;i++) {
            advanced_driver_t* d=&advanced_drivers[i];
            if (d->bus==ev.bus && d->slot==ev.slot && d->func==ev.func) {
                if (ev.type==1U) { d->active=1; d->health=ADV_DRIVER_HEALTH_OK; d->last_heartbeat=timer_ticks; }
                else if (ev.type==2U) { d->active=0; d->health=ADV_DRIVER_HEALTH_FAILED; }
            }
        }
        arkm_unlock_irqrestore(&advanced_driver_lock,driver_flags);
        arkm6_event_push(ARKM6_EVT_DEVICE, ((uint64_t)ev.bus<<32)|((uint64_t)ev.slot<<16)|ev.func, ev.type);
    }
    return changed;
}
