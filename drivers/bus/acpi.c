#include "arkm/kernel.h"

uint8_t hw_acpi_ready = 0;

uint8_t hw_acpi_error = 0;

uint8_t hw_acpi_root_xsdt = 0;

uint32_t hw_acpi_cores = 0;

uint32_t hw_apic_base = 0;

uint8_t local_apic_ids[32];

arkm_ioapic_desc_t arkm_ioapics[ARKM_IOAPIC_MAX];

uint32_t arkm_ioapic_count = 0U;

arkm_irq_override_t arkm_irq_overrides[ARKM_IRQ_OVERRIDE_MAX];

uint32_t arkm_irq_override_count = 0U;

volatile uint32_t arkm_x7_s3_requested = 0U;

volatile uint64_t arkm_x7_s3_parked_mask = 0ULL;

arkm_x_power_state_t arkm_xpower = {0};

arkm_x7_power_t arkm_x7_power = {0};

int acpi_record_apic_id(uint8_t apic_id) {
    for (uint32_t i = 0; i < total_cpu_cores; i++) {
        if (local_apic_ids[i] == apic_id) return 0;
    }

    if (total_cpu_cores >= 32) return 0;

    local_apic_ids[total_cpu_cores++] = apic_id;
    return 1;
}

int arkm_acpi_checksum_ok(const uint8_t *p, uint32_t length) {
    if (!p || length == 0U) return 0;
    uint8_t sum = 0U;
    for (uint32_t i = 0U; i < length; ++i) sum = (uint8_t)(sum + p[i]);
    return sum == 0U;
}

int arkm_acpi_rsdp_valid(const struct RSDPDescriptor *rsdp) {
    if (!rsdp || memcmp(rsdp->Signature, "RSD PTR ", 8U) != 0) return 0;
    if (!arkm_acpi_checksum_ok((const uint8_t *)rsdp, 20U)) return 0;
    if (rsdp->Revision >= 2U) {
        if (rsdp->Length != sizeof(struct RSDPDescriptor)) return 0;
        if (!arkm_acpi_checksum_ok((const uint8_t *)rsdp, rsdp->Length)) return 0;
    }
    return 1;
}

struct RSDPDescriptor *arkm_acpi_find_rsdp(void) {
    if (arkm_mb2_rsdp_valid && arkm_acpi_rsdp_valid(&arkm_mb2_rsdp_copy))
        return &arkm_mb2_rsdp_copy;

    for (uint8_t *p = (uint8_t *)0x000E0000;
         p < (uint8_t *)0x00100000; p += 16U) {
        if (memcmp(p, "RSD PTR ", 8U) != 0) continue;
        struct RSDPDescriptor *candidate = (struct RSDPDescriptor *)p;
        if (arkm_acpi_rsdp_valid(candidate)) return candidate;
    }
    return NULL;
}

struct MADT* acpi_find_madt(struct RSDPDescriptor* rsdp, int* used_xsdt) {
    if (!rsdp || !arkm_acpi_rsdp_valid(rsdp)) return NULL;
    if (used_xsdt) *used_xsdt = 0;

    if (rsdp->Revision >= 2U && rsdp->XsdtAddress != 0ULL) {
        struct ACPISDTHeader *xsdt =
            (struct ACPISDTHeader *)(uintptr_t)rsdp->XsdtAddress;
        if (memcmp(xsdt->Signature, "XSDT", 4U) == 0 &&
            xsdt->Length >= sizeof(struct ACPISDTHeader) &&
            xsdt->Length <= 1024U * 1024U &&
            arkm_acpi_checksum_ok((const uint8_t *)xsdt, xsdt->Length)) {
            uint32_t entries =
                (xsdt->Length - (uint32_t)sizeof(struct ACPISDTHeader)) / 8U;
            uint64_t *pointers =
                (uint64_t *)((uint8_t *)xsdt + sizeof(struct ACPISDTHeader));
            for (uint32_t i = 0U; i < entries; ++i) {
                if (!pointers[i]) continue;
                struct ACPISDTHeader *h =
                    (struct ACPISDTHeader *)(uintptr_t)pointers[i];
                if (memcmp(h->Signature, "APIC", 4U) == 0 &&
                    h->Length >= sizeof(struct MADT) &&
                    h->Length <= 1024U * 1024U &&
                    arkm_acpi_checksum_ok((const uint8_t *)h, h->Length)) {
                    if (used_xsdt) *used_xsdt = 1;
                    return (struct MADT *)h;
                }
            }
        }
    }

    if (rsdp->RsdtAddress != 0U) {
        struct ACPISDTHeader *rsdt =
            (struct ACPISDTHeader *)(uintptr_t)rsdp->RsdtAddress;
        if (memcmp(rsdt->Signature, "RSDT", 4U) == 0 &&
            rsdt->Length >= sizeof(struct ACPISDTHeader) &&
            rsdt->Length <= 1024U * 1024U &&
            arkm_acpi_checksum_ok((const uint8_t *)rsdt, rsdt->Length)) {
            uint32_t entries =
                (rsdt->Length - (uint32_t)sizeof(struct ACPISDTHeader)) / 4U;
            uint32_t *pointers =
                (uint32_t *)((uint8_t *)rsdt + sizeof(struct ACPISDTHeader));
            for (uint32_t i = 0U; i < entries; ++i) {
                if (!pointers[i]) continue;
                struct ACPISDTHeader *h =
                    (struct ACPISDTHeader *)(uintptr_t)pointers[i];
                if (memcmp(h->Signature, "APIC", 4U) == 0 &&
                    h->Length >= sizeof(struct MADT) &&
                    h->Length <= 1024U * 1024U &&
                    arkm_acpi_checksum_ok((const uint8_t *)h, h->Length))
                    return (struct MADT *)h;
            }
        }
    }
    return NULL;
}

void acpi_probe_cores() {
    hw_acpi_ready = 0U;
    hw_acpi_error = 0U;
    hw_acpi_root_xsdt = 0U;
    hw_acpi_cores = 0U;
    hw_apic_base = 0U;
    total_cpu_cores = 0U;
    arkm_ioapic_count = 0U;
    arkm_irq_override_count = 0U;
    arkm_ioapic_ready = 0U;
    memset(arkm_ioapics, 0, sizeof(arkm_ioapics));
    memset(arkm_irq_overrides, 0, sizeof(arkm_irq_overrides));
    memset(local_apic_ids, 0, sizeof(local_apic_ids));

    struct RSDPDescriptor *rsdp = arkm_acpi_find_rsdp();
    int used_xsdt = 0;
    struct MADT *madt = NULL;
    if (!rsdp) {
        hw_acpi_error = 1U;
        qemu_serial_write("[ACPI] ERROR: RSDP not found via Multiboot2 or legacy scan\n");
    } else {
        qemu_serial_write(arkm_mb2_rsdp_valid
            ? "[ACPI] using validated Multiboot2 RSDP copy\n"
            : "[ACPI] using validated legacy RSDP scan\n");
        madt = acpi_find_madt(rsdp, &used_xsdt);
        if (!madt) {
            hw_acpi_error = 2U;
            qemu_serial_write("[ACPI] ERROR: valid RSDP has no valid MADT\n");
        }
    }

    if (madt) {
        local_apic_base = madt->LocalApicAddress;
        uint8_t *ptr = (uint8_t *)madt + sizeof(struct MADT);
        uint8_t *end = (uint8_t *)madt + madt->h.Length;
        while (ptr + 2U <= end) {
            uint8_t type = ptr[0];
            uint8_t length = ptr[1];
            if (length < 2U || ptr + length > end) break;

            if (type == 0U && length >= 8U) {
                uint8_t apic_id = ptr[3];
                uint32_t flags = *((uint32_t *)(ptr + 4U));
                if (flags & 1U) (void)acpi_record_apic_id(apic_id);
            } else if (type == 1U && length >= 12U &&
                       arkm_ioapic_count < ARKM_IOAPIC_MAX) {
                uint32_t address = *((uint32_t *)(ptr + 4U));
                uint32_t gsi_base = *((uint32_t *)(ptr + 8U));
                if (address != 0U && (address & 0xFFFU) == 0U) {
                    arkm_ioapics[arkm_ioapic_count].phys_base = address;
                    arkm_ioapics[arkm_ioapic_count].gsi_base = gsi_base;
                    arkm_ioapics[arkm_ioapic_count].valid = 1U;
                    arkm_ioapic_count++;
                }
            } else if (type == 2U && length >= 10U && ptr[2] == 0U &&
                       arkm_irq_override_count < ARKM_IRQ_OVERRIDE_MAX) {
                /* Only ISA-bus overrides affect the legacy keyboard/timer/mouse. */
                arkm_irq_override_t *iso = &arkm_irq_overrides[arkm_irq_override_count++];
                iso->bus = ptr[2];
                iso->source_irq = ptr[3];
                iso->gsi = *((uint32_t *)(ptr + 4U));
                iso->flags = *((uint16_t *)(ptr + 8U));
                iso->valid = 1U;
            } else if (type == 9U && length >= 16U) {
                uint32_t x2apic_id = *((uint32_t *)(ptr + 4U));
                uint32_t flags = *((uint32_t *)(ptr + 8U));
                if ((flags & 1U) && x2apic_id <= 0xFFU)
                    (void)acpi_record_apic_id((uint8_t)x2apic_id);
            }
            ptr += length;
        }

        if (total_cpu_cores == 0U) {
            hw_acpi_error = 3U;
            qemu_serial_write("[ACPI] WARNING: MADT has no enabled CPU entries\n");
        } else {
            int bsp_seen = 0;
            for (uint32_t i = 0U; i < total_cpu_cores; ++i)
                if (local_apic_ids[i] == (uint8_t)bsp_apic_id) bsp_seen = 1;
            if (!bsp_seen && total_cpu_cores < 32U)
                (void)acpi_record_apic_id((uint8_t)bsp_apic_id);
            hw_acpi_ready = 1U;
            hw_acpi_root_xsdt = (uint8_t)used_xsdt;
        }
    }

    /* Keep BSP-only accounting coherent if firmware has no usable ACPI data.
     * Do not pretend the MADT succeeded, and do not claim unknown APs exist. */
    if (!hw_acpi_ready) {
        local_apic_base = 0U;
        total_cpu_cores = 1U;
        local_apic_ids[0] = (uint8_t)bsp_apic_id;
    }

    hw_acpi_cores = total_cpu_cores;
    hw_apic_base = local_apic_base;
}

int arkm_x_acpi_checksum_ok(const uint8_t* p, uint32_t n) {
    uint8_t sum=0; if(!p||!n) return 0; for(uint32_t i=0;i<n;i++) sum=(uint8_t)(sum+p[i]); return sum==0;
}

struct ACPISDTHeader* arkm_x_acpi_table(const char sig[4]) {
    struct RSDPDescriptor *rsdp = arkm_acpi_find_rsdp();
    if (!rsdp || !sig) return NULL;

    if (rsdp->Revision >= 2U && rsdp->XsdtAddress) {
        struct ACPISDTHeader *xsdt =
            (struct ACPISDTHeader *)(uintptr_t)rsdp->XsdtAddress;
        if (memcmp(xsdt->Signature, "XSDT", 4U) == 0 &&
            xsdt->Length >= sizeof(struct ACPISDTHeader) &&
            xsdt->Length <= 1024U * 1024U &&
            arkm_x_acpi_checksum_ok((const uint8_t *)xsdt, xsdt->Length)) {
            uint32_t count =
                (xsdt->Length - (uint32_t)sizeof(struct ACPISDTHeader)) / 8U;
            uint64_t *entries =
                (uint64_t *)((uint8_t *)xsdt + sizeof(struct ACPISDTHeader));
            for (uint32_t i = 0U; i < count; ++i) {
                if (!entries[i]) continue;
                struct ACPISDTHeader *h =
                    (struct ACPISDTHeader *)(uintptr_t)entries[i];
                if (memcmp(h->Signature, sig, 4U) == 0 &&
                    h->Length >= sizeof(struct ACPISDTHeader) &&
                    h->Length <= 1024U * 1024U &&
                    arkm_x_acpi_checksum_ok((const uint8_t *)h, h->Length))
                    return h;
            }
        }
    }

    if (rsdp->RsdtAddress) {
        struct ACPISDTHeader *rsdt =
            (struct ACPISDTHeader *)(uintptr_t)rsdp->RsdtAddress;
        if (memcmp(rsdt->Signature, "RSDT", 4U) == 0 &&
            rsdt->Length >= sizeof(struct ACPISDTHeader) &&
            rsdt->Length <= 1024U * 1024U &&
            arkm_x_acpi_checksum_ok((const uint8_t *)rsdt, rsdt->Length)) {
            uint32_t count =
                (rsdt->Length - (uint32_t)sizeof(struct ACPISDTHeader)) / 4U;
            uint32_t *entries =
                (uint32_t *)((uint8_t *)rsdt + sizeof(struct ACPISDTHeader));
            for (uint32_t i = 0U; i < count; ++i) {
                if (!entries[i]) continue;
                struct ACPISDTHeader *h =
                    (struct ACPISDTHeader *)(uintptr_t)entries[i];
                if (memcmp(h->Signature, sig, 4U) == 0 &&
                    h->Length >= sizeof(struct ACPISDTHeader) &&
                    h->Length <= 1024U * 1024U &&
                    arkm_x_acpi_checksum_ok((const uint8_t *)h, h->Length))
                    return h;
            }
        }
    }
    return NULL;
}

__asm__(
    ".pushsection .text\n"
    ".balign 16\n"
    ".code64\n"
    ".globl arkm_x7_s3_tramp_start\n"
    "arkm_x7_s3_tramp_start:\n"
    ".globl arkm_x7_s3_tramp_64_entry\n"
    "arkm_x7_s3_tramp_64_entry:\n"
    "cli\n"
    "leaq arkm_x7_s3_tramp_ctx(%rip), %rax\n"
    "movq %rax, %rdi\n"
    /* Restore EFER.NXE before switching to the kernel CR3, whose page tables
     * may contain NX entries. LMA is read-only and stays active in long mode. */
    "movl $0xC0000080, %ecx\n"
    "movq 128(%rdi), %rax\n"
    "btrq $10, %rax\n"
    "movq %rax, %rdx\n"
    "shrq $32, %rdx\n"
    "wrmsr\n"
    "movq 0(%rdi), %rcx\n"
    "movq %rcx, %cr3\n"
    "movq 144(%rdi), %rax\n"
    "movq %rax, %cr4\n"
    "movq 136(%rdi), %rax\n"
    "movq %rax, %cr0\n"
    "movq 8(%rdi), %rsp\n"
    "lgdt 80(%rdi)\n"
    "lidt 90(%rdi)\n"
    /* Clear the BSP TSS busy bit before reloading TR after firmware has
     * returned through its own execution environment. */
    "movq 82(%rdi), %rax\n"
    "btrq $41, 40(%rax)\n"
    "movw $0x28, %cx\n"
    "ltr %cx\n"
    "movq 24(%rdi), %rbx\n"
    "movq 32(%rdi), %rbp\n"
    "movq 40(%rdi), %r12\n"
    "movq 48(%rdi), %r13\n"
    "movq 56(%rdi), %r14\n"
    "movq 64(%rdi), %r15\n"
    "pushq $0x08\n"
    "leaq 1f(%rip), %rcx\n"
    "pushq %rcx\n"
    "lretq\n"
    "1:\n"
    "movw $0x10, %cx\n"
    "movw %cx, %ds\n"
    "movw %cx, %es\n"
    "movw %cx, %ss\n"
    "movw %cx, %fs\n"
    "movw %cx, %gs\n"
    /* Restore the saved FS/GS bases after reloading their selectors. */
    "movl $0xC0000100, %ecx\n"
    "movq 104(%rdi), %rax\n"
    "movq %rax, %rdx\n"
    "shrq $32, %rdx\n"
    "wrmsr\n"
    "movl $0xC0000101, %ecx\n"
    "movq 112(%rdi), %rax\n"
    "movq %rax, %rdx\n"
    "shrq $32, %rdx\n"
    "wrmsr\n"
    "movl $0xC0000102, %ecx\n"
    "movq 120(%rdi), %rax\n"
    "movq %rax, %rdx\n"
    "shrq $32, %rdx\n"
    "wrmsr\n"
    /* Restore the baseline x87/SSE image saved immediately before SLP_EN. */
    "leaq 704(%rdi), %rax\n"
    "fxrstor64 (%rax)\n"
    "movq $1, 72(%rdi)\n"
    /* WRMSR uses RDX as scratch, so reload the saved continuation RIP. */
    "movq 16(%rdi), %rdx\n"
    "jmp *%rdx\n"
    ".balign 16\n"
    ".globl arkm_x7_s3_tramp_ctx\n"
    "arkm_x7_s3_tramp_ctx:\n"
    ".quad 0,0,0,0,0,0,0,0,0,0\n"
    ".globl arkm_x7_s3_tramp_end\n"
    "arkm_x7_s3_tramp_end:\n"
    ".popsection\n"
);

uint32_t arkm_x7_acpi_load_u32(const uint8_t* p) {
    uint32_t value = 0U;
    if (p) memcpy(&value, p, sizeof(value));
    return value;
}

uint64_t arkm_x7_acpi_load_u64(const uint8_t* p) {
    uint64_t value = 0ULL;
    if (p) memcpy(&value, p, sizeof(value));
    return value;
}

void arkm_x7_acpi_apply_gas(uint64_t* address, uint8_t* space,
                                    const uint8_t* source) {
    arkm_x7_acpi_gas_t gas;
    if (!address || !space || !source) return;
    memcpy(&gas, source, sizeof(gas));
    if (gas.address == 0ULL || gas.bit_width < 16U || gas.bit_offset != 0U ||
        gas.space_id > 1U || (gas.space_id == 1U && gas.address > 0xFFFFULL))
        return;
    *address = gas.address;
    *space = gas.space_id;
}

int arkm_x7_acpi_read16(uint8_t space, uint64_t address, uint16_t* value) {
    if (!address || !value) return 0;
    if (space == 1U) {
        if (address > 0xFFFFULL) return 0;
        *value = inw((uint16_t)address);
        return 1;
    }
    if (space == 0U && (address & 1ULL) == 0ULL) {
        *value = *(volatile uint16_t*)(uintptr_t)address;
        __asm__ volatile("mfence" ::: "memory");
        return 1;
    }
    return 0;
}

int arkm_x7_acpi_write16(uint8_t space, uint64_t address, uint16_t value) {
    if (!address) return 0;
    if (space == 1U) {
        if (address > 0xFFFFULL) return 0;
        __asm__ volatile("outw %0, %w1" : : "a"(value), "Nd"((uint16_t)address) : "memory");
        return 1;
    }
    if (space == 0U && (address & 1ULL) == 0ULL) {
        *(volatile uint16_t*)(uintptr_t)address = value;
        __asm__ volatile("mfence" ::: "memory");
        return 1;
    }
    return 0;
}

int arkm_x7_power_s3_available(void) {
    uintptr_t template_size = (uintptr_t)arkm_x7_s3_tramp_end - (uintptr_t)arkm_x7_s3_tramp_start;
    uintptr_t context_offset = (uintptr_t)arkm_x7_s3_tramp_ctx - (uintptr_t)arkm_x7_s3_tramp_start;
    return arkm_x7_power.active && !arkm_x7_power.hardware_reduced &&
           arkm_x7_power.has_s3 && arkm_x7_power.facs_64bit_wake &&
           arkm_x7_power.facs_len >= 40U && arkm_x7_power.facs_addr &&
           arkm_x7_power.pm1a_cnt_addr &&
           template_size > 0U && template_size <= PAGE_SIZE &&
           context_offset + 704U + 512U <= PAGE_SIZE;
}

const char* arkm_x7_power_s3_block_reason(void) {
    uintptr_t template_size = (uintptr_t)arkm_x7_s3_tramp_end - (uintptr_t)arkm_x7_s3_tramp_start;
    uintptr_t context_offset = (uintptr_t)arkm_x7_s3_tramp_ctx - (uintptr_t)arkm_x7_s3_tramp_start;
    if (!arkm_x7_power.active) return "FADT NOT FOUND";
    if (arkm_x7_power.hardware_reduced) return "HARDWARE-REDUCED ACPI NEEDS SLEEP-CONTROL GAS";
    if (!arkm_x7_power.has_s3) return "DSDT _S3_ PACKAGE NOT FOUND";
    if (!arkm_x7_power.facs_addr) return "FACS ADDRESS MISSING";
    if (arkm_x7_power.facs_len < 40U)
        return "FACS TOO SHORT FOR 64-BIT WAKE FIELDS";
    if (arkm_x7_power.facs_version < 2U)
        return "FACS VERSION DOES NOT SUPPORT 64-BIT WAKE";
    if ((arkm_x7_power.facs_flags & (1U << 1)) == 0U)
        return "FIRMWARE DOES NOT ADVERTISE 64-BIT WAKE";
    if (!arkm_x7_power.facs_64bit_wake)
        return "FACS 64-BIT WAKE SUPPORT UNAVAILABLE";
    if (!arkm_x7_power.pm1a_cnt_addr) return "PM1A CONTROL ADDRESS MISSING";
    if (template_size == 0U || template_size > PAGE_SIZE ||
        context_offset + 704U + 512U > PAGE_SIZE) return "64-BIT WAKE TRAMPOLINE DOES NOT FIT PAGE";
    return "READY";
}

int arkm_x7_power_probe_deep(void) {
    memset(&arkm_x7_power, 0, sizeof(arkm_x7_power));
    struct ACPISDTHeader* h = arkm_x_acpi_table("FACP");
    if (!h || h->Length < sizeof(arkm_x_fadt_head_t)) return 0;

    arkm_x_fadt_head_t* f = (arkm_x_fadt_head_t*)h;
    const uint8_t* fadt = (const uint8_t*)h;
    arkm_x7_power.active = 1U;
    arkm_x7_power.dsdt = f->dsdt;
    arkm_x7_power.smi_cmd = f->smi_cmd;
    arkm_x7_power.acpi_enable = f->acpi_enable;
    arkm_x7_power.pm1a_evt = f->pm1a_evt_blk;
    arkm_x7_power.pm1b_evt = f->pm1b_evt_blk;
    arkm_x7_power.pm1a_cnt = f->pm1a_cnt_blk;
    arkm_x7_power.pm1b_cnt = f->pm1b_cnt_blk;
    arkm_x7_power.pm1_evt_len = f->pm1_evt_len;
    arkm_x7_power.pm1_cnt_len = f->pm1_cnt_len;
    arkm_x7_power.sci_irq = f->sci_int;
    arkm_x7_power.pm1a_evt_addr = f->pm1a_evt_blk;
    arkm_x7_power.pm1b_evt_addr = f->pm1b_evt_blk;
    arkm_x7_power.pm1a_cnt_addr = f->pm1a_cnt_blk;
    arkm_x7_power.pm1b_cnt_addr = f->pm1b_cnt_blk;
    arkm_x7_power.pm1a_evt_space = 1U;
    arkm_x7_power.pm1b_evt_space = 1U;
    arkm_x7_power.pm1a_cnt_space = 1U;
    arkm_x7_power.pm1b_cnt_space = 1U;

    /* FADT Flags bit 20 denotes hardware-reduced ACPI, which uses different
     * sleep-control/status GAS registers and does not use the PM1 path below. */
    if (h->Length >= 116U)
        arkm_x7_power.hardware_reduced =
            (uint8_t)((arkm_x7_acpi_load_u32(fadt + 112U) & (1U << 20)) != 0U);

    /* ACPI 2.0+ extended pointers/registers, retaining base pointers for discovery. */
    if (h->Length >= 140U) {
        uint64_t x_facs = arkm_x7_acpi_load_u64(fadt + 132U);
        if (x_facs) arkm_x7_power.facs_addr = x_facs;
    }
    if (!arkm_x7_power.facs_addr) arkm_x7_power.facs_addr = f->firmware_ctrl;
    if (h->Length >= 148U) {
        uint64_t x_dsdt = arkm_x7_acpi_load_u64(fadt + 140U);
        if (x_dsdt) arkm_x7_power.dsdt = x_dsdt;
    }
    if (h->Length >= 160U)
        arkm_x7_acpi_apply_gas(&arkm_x7_power.pm1a_evt_addr,
                               &arkm_x7_power.pm1a_evt_space, fadt + 148U);
    if (h->Length >= 172U)
        arkm_x7_acpi_apply_gas(&arkm_x7_power.pm1b_evt_addr,
                               &arkm_x7_power.pm1b_evt_space, fadt + 160U);
    if (h->Length >= 184U)
        arkm_x7_acpi_apply_gas(&arkm_x7_power.pm1a_cnt_addr,
                               &arkm_x7_power.pm1a_cnt_space, fadt + 172U);
    if (h->Length >= 196U)
        arkm_x7_acpi_apply_gas(&arkm_x7_power.pm1b_cnt_addr,
                               &arkm_x7_power.pm1b_cnt_space, fadt + 184U);

    if (!arkm_x7_power.pm1a_cnt && arkm_xpower.pm1a_cnt)
        arkm_x7_power.pm1a_cnt = arkm_xpower.pm1a_cnt;
    if (!arkm_x7_power.pm1b_cnt && arkm_xpower.pm1b_cnt)
        arkm_x7_power.pm1b_cnt = arkm_xpower.pm1b_cnt;
    if (!arkm_x7_power.pm1_cnt_len && arkm_xpower.pm1_cnt_len)
        arkm_x7_power.pm1_cnt_len = arkm_xpower.pm1_cnt_len;
    if (!arkm_x7_power.pm1a_cnt_addr) {
        arkm_x7_power.pm1a_cnt_addr = arkm_x7_power.pm1a_cnt;
        arkm_x7_power.pm1a_cnt_space = 1U;
    }
    if (!arkm_x7_power.pm1b_cnt_addr) {
        arkm_x7_power.pm1b_cnt_addr = arkm_x7_power.pm1b_cnt;
        arkm_x7_power.pm1b_cnt_space = 1U;
    }

    /* FACS has no checksum. Validate its signature and declared length before
     * accepting the ACPI 2.0+ 64-bit X_WAKING_VECTOR capability. */
    if (arkm_x7_power.facs_addr) {
        volatile uint8_t* facs = (volatile uint8_t*)(uintptr_t)arkm_x7_power.facs_addr;
        if (memcmp((const void*)(uintptr_t)arkm_x7_power.facs_addr, "FACS", 4) == 0) {
            arkm_x7_power.facs_len = (uint32_t)facs[4] | ((uint32_t)facs[5] << 8) |
                                     ((uint32_t)facs[6] << 16) | ((uint32_t)facs[7] << 24);
            if (arkm_x7_power.facs_len >= 24U)
                arkm_x7_power.facs_flags = (uint32_t)facs[20] | ((uint32_t)facs[21] << 8) |
                                           ((uint32_t)facs[22] << 16) | ((uint32_t)facs[23] << 24);
            if (arkm_x7_power.facs_len >= 33U) arkm_x7_power.facs_version = facs[32];
            /* FACS v2 plus 64BIT_WAKE_SUPPORTED_F is required before we set
             * OSPM's 64BIT_WAKE_F or publish a long-mode X waking vector. */
            if (arkm_x7_power.facs_len >= 40U && arkm_x7_power.facs_version >= 2U &&
                (arkm_x7_power.facs_flags & (1U << 1)) != 0U)
                arkm_x7_power.facs_64bit_wake = 1U;
        } else {
            arkm_x7_power.facs_addr = 0ULL;
        }
    }

    uint8_t* ds = (uint8_t*)(uintptr_t)arkm_x7_power.dsdt;
    if (!ds || memcmp(ds, "DSDT", 4) != 0) return 1;
    struct ACPISDTHeader* dh = (struct ACPISDTHeader*)ds;
    if (dh->Length < 40U) return 1;
    for (uint32_t i = 36U; i + 8U < dh->Length; i++) {
        if (ds[i] != 0x08U || ds[i + 1U] != '_' || ds[i + 2U] != 'S' ||
            ds[i + 3U] != '3' || ds[i + 4U] != '_') continue;
        uint32_t j = i + 5U;
        if (j >= dh->Length || ds[j] != 0x12U) continue;
        j++;
        if (j >= dh->Length) continue;
        uint8_t pkg = ds[j++];
        uint32_t pkglen = (uint32_t)(pkg & 0x0FU);
        if ((pkg & 0xC0U) != 0U) {
            uint8_t bytes = (uint8_t)((pkg >> 6) + 1U);
            pkglen = (uint32_t)(pkg & 0x0FU);
            for (uint8_t k = 1U; k < bytes && j < dh->Length; k++)
                pkglen |= (uint32_t)ds[j++] << ((k - 1U) * 8U);
        }
        if (j >= dh->Length) continue;
        uint32_t package_end = j + pkglen;
        if (package_end > dh->Length) package_end = dh->Length;
        uint8_t count = ds[j++];
        if (count < 2U || j >= package_end) continue;
        uint8_t a = 0U, b = 0U;
        if (!arkm_x7_aml_small_int(ds + j, &a)) continue;
        j += (ds[j] == 0x0AU) ? 2U : 1U;
        if (j >= package_end || !arkm_x7_aml_small_int(ds + j, &b)) continue;
        arkm_x7_power.s3a = a;
        arkm_x7_power.s3b = b;
        arkm_x7_power.has_s3 = 1U;
        return 1;
    }
    return 1;
}

int arkm_x7_power_s3(void) {
    if (!arkm_x7_power_s3_available()) {
        arkm_x7_power.in_s3 = 0U;
        arkm_x7_power.last_resume = 0U;
        qemu_serial_write("[ACPI-S3] blocked: ");
        qemu_serial_write(arkm_x7_power_s3_block_reason());
        qemu_serial_write("\n");
        return 0;
    }
    if (get_core_id() != bsp_apic_id || !smp_runtime_ready ||
        __atomic_load_n(&arkm_x7_s3_requested, __ATOMIC_ACQUIRE)) return 0;

    uint64_t entry_flags = 0ULL;
    __asm__ volatile("pushfq; popq %0" : "=r"(entry_flags));
    if ((entry_flags & (1ULL << 9)) == 0ULL) {
        qemu_serial_write("[ACPI-S3] blocked: BSP entered with interrupts disabled\n");
        return 0;
    }

    uintptr_t template_size = (uintptr_t)arkm_x7_s3_tramp_end - (uintptr_t)arkm_x7_s3_tramp_start;
    uintptr_t context_offset = (uintptr_t)arkm_x7_s3_tramp_ctx - (uintptr_t)arkm_x7_s3_tramp_start;
    /* 64-bit-only mode: FACS X_WAKING_VECTOR points at this physical page.
     * pmm_alloc_page() returns an identity-mapped physical address in ARKM-X. */
    void* page = pmm_alloc_page();
    if (!page) {
        qemu_serial_write("[ACPI-S3] blocked: no 64-bit wake trampoline page\n");
        return 0;
    }
    memset(page, 0, PAGE_SIZE);
    memcpy(page, arkm_x7_s3_tramp_start, template_size);
    arkm_x7_power.s3_trampoline_page = page;
    arkm_x7_s3_context_t* ctx = (arkm_x7_s3_context_t*)((uint8_t*)page + context_offset);
    ctx->resumed = 0ULL;

    /* Stop playback before device power loss; retain the buffers until resume. */
    arkm_x7_power.audio_was_playing = arkm_x7_audio.active && arkm_x7_audio.playing;
    if (arkm_x7_audio.active && arkm_x7_audio.playing) (void)arkm_x7_hda_play(0U);

    uint64_t expected = smp_online_mask;
    int bsp_slot = smp_tss_slot_for_apic_id(bsp_apic_id);
    if (bsp_slot >= 0 && bsp_slot < 64) expected &= ~(1ULL << (uint32_t)bsp_slot);
    __atomic_store_n(&arkm_x7_s3_parked_mask, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_x7_s3_requested, 1U, __ATOMIC_RELEASE);
    __asm__ volatile("mfence" ::: "memory");
    for (uint32_t i = 0U; i < total_cpu_cores && i < 32U; i++)
        if (local_apic_ids[i] != bsp_apic_id) apic_send_wakeup(local_apic_ids[i]);

    uint32_t spins = 10000000U;
    while (spins-- != 0U) {
        if ((__atomic_load_n(&arkm_x7_s3_parked_mask, __ATOMIC_ACQUIRE) & expected) == expected) break;
        __asm__ volatile("pause" ::: "memory");
    }
    if ((__atomic_load_n(&arkm_x7_s3_parked_mask, __ATOMIC_ACQUIRE) & expected) != expected) {
        __atomic_store_n(&arkm_x7_s3_requested, 0U, __ATOMIC_RELEASE);
        for (uint32_t i = 0U; i < total_cpu_cores && i < 32U; i++)
            if (local_apic_ids[i] != bsp_apic_id) apic_send_wakeup(local_apic_ids[i]);
        pmm_free_page(page);
        arkm_x7_power.s3_trampoline_page = NULL;
        if (arkm_x7_power.audio_was_playing) (void)arkm_x7_hda_play(1U);
        qemu_serial_write("[ACPI-S3] aborted: not all online APs reached park points\n");
        return 0;
    }

    __asm__ volatile("cli" ::: "memory");
    /* Snapshot firmware-owned FACS fields before any path can abort to the
     * cleanup label; otherwise an early PM1 failure could restore zeros. */
    volatile uint8_t* facs = (volatile uint8_t*)(uintptr_t)arkm_x7_power.facs_addr;
    arkm_x7_power.old_facs_x_wake = 0ULL;
    arkm_x7_power.old_facs_ospm_flags = 0U;
    if (arkm_x7_power.facs_len >= 32U) {
        arkm_x7_power.old_facs_x_wake =
            (uint64_t)facs[24] | ((uint64_t)facs[25] << 8) |
            ((uint64_t)facs[26] << 16) | ((uint64_t)facs[27] << 24) |
            ((uint64_t)facs[28] << 32) | ((uint64_t)facs[29] << 40) |
            ((uint64_t)facs[30] << 48) | ((uint64_t)facs[31] << 56);
    }
    if (arkm_x7_power.facs_len >= 40U)
        arkm_x7_power.old_facs_ospm_flags =
            (uint32_t)facs[36] | ((uint32_t)facs[37] << 8) |
            ((uint32_t)facs[38] << 16) | ((uint32_t)facs[39] << 24);
    uint16_t pm1a_old = 0U, pm1b_old = 0U;
    if (!arkm_x7_acpi_read16(arkm_x7_power.pm1a_cnt_space,
                             arkm_x7_power.pm1a_cnt_addr, &pm1a_old)) goto s3_abort;
    if (arkm_x7_power.pm1b_cnt_addr &&
        !arkm_x7_acpi_read16(arkm_x7_power.pm1b_cnt_space,
                             arkm_x7_power.pm1b_cnt_addr, &pm1b_old)) goto s3_abort;

    /* Enable ACPI mode if firmware exposed the standard SMI enable handshake. */
    if ((pm1a_old & ARKM_X7_ACPI_SCI_EN) == 0U) {
        if (arkm_x7_power.smi_cmd == 0U || arkm_x7_power.smi_cmd > 0xFFFFU ||
            arkm_x7_power.acpi_enable == 0U) goto s3_abort;
        __asm__ volatile("outb %0, %w1" : : "a"(arkm_x7_power.acpi_enable),
                         "Nd"((uint16_t)arkm_x7_power.smi_cmd) : "memory");
        uint32_t wait = 1000000U;
        do {
            if (!arkm_x7_acpi_read16(arkm_x7_power.pm1a_cnt_space,
                                     arkm_x7_power.pm1a_cnt_addr, &pm1a_old)) goto s3_abort;
            if (pm1a_old & ARKM_X7_ACPI_SCI_EN) break;
            __asm__ volatile("pause" ::: "memory");
        } while (--wait != 0U);
        if ((pm1a_old & ARKM_X7_ACPI_SCI_EN) == 0U) goto s3_abort;
    }

    /* Clear only WAK_STS (write-one-to-clear) before arming the wake vector. */
    if (arkm_x7_power.pm1a_evt_addr)
        (void)arkm_x7_acpi_write16(arkm_x7_power.pm1a_evt_space,
                                   arkm_x7_power.pm1a_evt_addr, 0x8000U);
    if (arkm_x7_power.pm1b_evt_addr)
        (void)arkm_x7_acpi_write16(arkm_x7_power.pm1b_evt_space,
                                   arkm_x7_power.pm1b_evt_addr, 0x8000U);


    /* Save the exact processor context needed by the resume trampoline. */
    __asm__ volatile("mov %%cr3, %0" : "=r"(ctx->cr3));
    __asm__ volatile("mov %%rsp, %0" : "=r"(ctx->rsp));
    __asm__ volatile("sgdt %0" : "=m"(ctx->gdtr) : : "memory");
    __asm__ volatile("sidt %0" : "=m"(ctx->idtr) : : "memory");
    ctx->fs_base = arkm_x7_read_msr(0xC0000100U);
    ctx->gs_base = arkm_x7_read_msr(0xC0000101U);
    ctx->kernel_gs_base = arkm_x7_read_msr(0xC0000102U);
    ctx->efer = arkm_x7_read_msr(0xC0000080U);
    __asm__ volatile("mov %%cr0, %0" : "=r"(ctx->cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(ctx->cr4));
    uint16_t type_a = (uint16_t)((pm1a_old & (uint16_t)~(0x1C00U | ARKM_X7_ACPI_SLP_EN)) |
                                 ((arkm_x7_power.s3a & 7U) << 10));
    uint16_t enable_a = (uint16_t)(type_a | ARKM_X7_ACPI_SLP_EN);
    uint16_t type_b = (uint16_t)((pm1b_old & (uint16_t)~(0x1C00U | ARKM_X7_ACPI_SLP_EN)) |
                                 ((arkm_x7_power.s3b & 7U) << 10));
    uint16_t enable_b = (uint16_t)(type_b | ARKM_X7_ACPI_SLP_EN);
    uint8_t has_b = arkm_x7_power.pm1b_cnt_addr ? 1U : 0U;
    uint8_t space_a = arkm_x7_power.pm1a_cnt_space;
    uint8_t space_b = arkm_x7_power.pm1b_cnt_space;
    uint64_t addr_a = arkm_x7_power.pm1a_cnt_addr;
    uint64_t addr_b = arkm_x7_power.pm1b_cnt_addr;

    /* Publish only the ACPI 64-bit waking vector. The vector is a physical
     * address, must remain inside this single page, and requires firmware's
     * 64BIT_WAKE_SUPPORTED_F capability (checked before entering this path). */
    uint64_t wake_phys = (uint64_t)(uintptr_t)page +
        (uint64_t)((uintptr_t)arkm_x7_s3_tramp_64_entry -
                   (uintptr_t)arkm_x7_s3_tramp_start);
    if ((wake_phys & ~(uint64_t)(PAGE_SIZE - 1U)) !=
        (((uint64_t)(uintptr_t)page) & ~(uint64_t)(PAGE_SIZE - 1U))) {
        qemu_serial_write("[ACPI-S3] blocked: 64-bit wake vector crosses page boundary\n");
        goto s3_abort;
    }
    for (uint32_t i = 0U; i < 8U; i++) facs[24U + i] = (uint8_t)(wake_phys >> (i * 8U));
    uint32_t new_osflags = arkm_x7_power.old_facs_ospm_flags | 1U;
    for (uint32_t i = 0U; i < 4U; i++) facs[36U + i] = (uint8_t)(new_osflags >> (i * 8U));
    __asm__ volatile("mfence" ::: "memory");
    arkm_x7_power.in_s3 = 1U;
    arkm_x7_power.last_resume = 0U;

    /* PM1B type -> PM1A type -> PM1B enable -> PM1A enable (final trigger).
     * The firmware wake vector always resumes after this whole sequence. */
    __asm__ volatile(
        "cli\n\t"
        /* Snapshot the live BSP context immediately before the SLP_EN writes.
         * The wake trampoline resumes at label 1, not inside this sequence. */
        "movq %%cr3, %%rax\n\t"
        "movq %%rax, 0(%%rdi)\n\t"
        "movq %%rsp, 8(%%rdi)\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "movq %%rax, 16(%%rdi)\n\t"
        "movq %%rbx, 24(%%rdi)\n\t"
        "movq %%rbp, 32(%%rdi)\n\t"
        "movq %%r12, 40(%%rdi)\n\t"
        "movq %%r13, 48(%%rdi)\n\t"
        "movq %%r14, 56(%%rdi)\n\t"
        "movq %%r15, 64(%%rdi)\n\t"
        /* Preserve x87/SSE state as well as the integer continuation. The
         * kernel build targets baseline x86-64 (SSE2), not AVX state. */
        "leaq 704(%%rdi), %%rsi\n\t"
        "fxsave64 (%%rsi)\n\t"
        "mfence\n\t"
        "wbinvd\n\t"
        "mfence\n\t"
        "cmpb $0, %[has_b]\n\t"
        "je 2f\n\t"
        "cmpb $1, %[space_b]\n\t"
        "jne 3f\n\t"
        "movw %[type_b], %%ax\n\t"
        "movw %[addr_b], %%dx\n\t"
        "outw %%ax, %%dx\n\t"
        "jmp 4f\n"
        "3:\n\t"
        "movq %[addr_b], %%rsi\n\t"
        "movw %[type_b], %%ax\n\t"
        "movw %%ax, (%%rsi)\n\t"
        "4:\n\t"
        "2:\n\t"
        "cmpb $1, %[space_a]\n\t"
        "jne 5f\n\t"
        "movw %[type_a], %%ax\n\t"
        "movw %[addr_a], %%dx\n\t"
        "outw %%ax, %%dx\n\t"
        "jmp 6f\n"
        "5:\n\t"
        "movq %[addr_a], %%rsi\n\t"
        "movw %[type_a], %%ax\n\t"
        "movw %%ax, (%%rsi)\n\t"
        "6:\n\t"
        "cmpb $0, %[has_b]\n\t"
        "je 8f\n\t"
        "cmpb $1, %[space_b]\n\t"
        "jne 7f\n\t"
        "movw %[enable_b], %%ax\n\t"
        "movw %[addr_b], %%dx\n\t"
        "outw %%ax, %%dx\n\t"
        "jmp 8f\n"
        "7:\n\t"
        "movq %[addr_b], %%rsi\n\t"
        "movw %[enable_b], %%ax\n\t"
        "movw %%ax, (%%rsi)\n\t"
        "8:\n\t"
        "cmpb $1, %[space_a]\n\t"
        "jne 9f\n\t"
        "movw %[enable_a], %%ax\n\t"
        "movw %[addr_a], %%dx\n\t"
        "outw %%ax, %%dx\n\t"
        "jmp 1f\n"
        "9:\n\t"
        "movq %[addr_a], %%rsi\n\t"
        "movw %[enable_a], %%ax\n\t"
        "movw %%ax, (%%rsi)\n\t"
        "1:\n\t"
        :
        : "D"(ctx), [has_b] "m"(has_b), [space_a] "m"(space_a),
          [space_b] "m"(space_b), [addr_a] "m"(addr_a), [addr_b] "m"(addr_b),
          [type_a] "m"(type_a), [type_b] "m"(type_b),
          [enable_a] "m"(enable_a), [enable_b] "m"(enable_b)
        : "rax", "rdx", "rcx", "rsi", "r8", "r9", "r10", "r11", "memory", "cc");

    if (ctx->resumed != 1ULL) {
        qemu_serial_write("[ACPI-S3] PM1 write returned without firmware wake-vector resume\n");
        goto s3_abort;
    }
    if (!arkm_x7_acpi_resume()) {
        qemu_serial_write("[ACPI-S3] wake vector ran but post-resume recovery was incomplete\n");
        if (arkm_x7_power.s3_trampoline_page)
            pmm_free_page(arkm_x7_power.s3_trampoline_page);
        arkm_x7_power.s3_trampoline_page = NULL;
        if (entry_flags & (1ULL << 9)) __asm__ volatile("sti" ::: "memory");
        return 0;
    }
    if (arkm_x7_power.s3_trampoline_page)
        pmm_free_page(arkm_x7_power.s3_trampoline_page);
    arkm_x7_power.s3_trampoline_page = NULL;
    if (entry_flags & (1ULL << 9)) __asm__ volatile("sti" ::: "memory");
    return 1;

s3_abort:
    /* Restore firmware-owned extended FACS fields before releasing APs. The
     * legacy 32-bit waking vector and AP startup page were never modified. */
    if (arkm_x7_power.facs_addr) {
        volatile uint8_t* f = (volatile uint8_t*)(uintptr_t)arkm_x7_power.facs_addr;
        if (arkm_x7_power.facs_len >= 32U)
            for (uint32_t i = 0U; i < 8U; i++) f[24U + i] = (uint8_t)(arkm_x7_power.old_facs_x_wake >> (i * 8U));
        if (arkm_x7_power.facs_len >= 40U)
            for (uint32_t i = 0U; i < 4U; i++) f[36U + i] = (uint8_t)(arkm_x7_power.old_facs_ospm_flags >> (i * 8U));
    }
    arkm_x7_power.in_s3 = 0U;
    __atomic_store_n(&arkm_x7_s3_requested, 0U, __ATOMIC_RELEASE);
    for (uint32_t i = 0U; i < total_cpu_cores && i < 32U; i++)
        if (local_apic_ids[i] != bsp_apic_id) apic_send_wakeup(local_apic_ids[i]);
    if (arkm_x7_power.s3_trampoline_page)
        pmm_free_page(arkm_x7_power.s3_trampoline_page);
    arkm_x7_power.s3_trampoline_page = NULL;
    if (arkm_x7_power.audio_was_playing) (void)arkm_x7_hda_play(1U);
    if (entry_flags & (1ULL << 9)) __asm__ volatile("sti" ::: "memory");
    return 0;
}

int arkm_x7_acpi_resume(void) {
    if (!arkm_x7_power.in_s3 || !arkm_x7_power.s3_trampoline_page) return 0;

    volatile uint8_t* facs = (volatile uint8_t*)(uintptr_t)arkm_x7_power.facs_addr;
    if (arkm_x7_power.facs_len >= 32U)
        for (uint32_t i = 0U; i < 8U; i++) facs[24U + i] = (uint8_t)(arkm_x7_power.old_facs_x_wake >> (i * 8U));
    if (arkm_x7_power.facs_len >= 40U)
        for (uint32_t i = 0U; i < 4U; i++) facs[36U + i] = (uint8_t)(arkm_x7_power.old_facs_ospm_flags >> (i * 8U));
    __asm__ volatile("mfence; wbinvd; mfence" ::: "memory");

    /* Clear the wake status latch so the next S3 attempt can be distinguished. */
    if (arkm_x7_power.pm1a_evt_addr)
        (void)arkm_x7_acpi_write16(arkm_x7_power.pm1a_evt_space,
                                   arkm_x7_power.pm1a_evt_addr, 0x8000U);
    if (arkm_x7_power.pm1b_evt_addr)
        (void)arkm_x7_acpi_write16(arkm_x7_power.pm1b_evt_space,
                                   arkm_x7_power.pm1b_evt_addr, 0x8000U);

    /* APs lost their CPU context in S3. Clear old busy TSS descriptors before
     * the existing INIT/SIPI startup code re-enters each AP. LAPIC routines
     * themselves remain unchanged. */
    for (uint32_t slot = 0U; slot < 32U; slot++)
        sys_gdt[7U + slot * 2U] &= ~(2ULL << 40);
    wake_up_cores();

    /* Keep APs in their existing runtime gate while restoring device state. */
    __atomic_store_n(&arkm_x7_usb.active, 0U, __ATOMIC_SEQ_CST);
    int usb_ok = arkm_x7_xhci_enumerate();
    arkm_x7_hda_free();
    int audio_ok = arkm_x7_hda_configure();
    if (audio_ok && arkm_x7_power.audio_was_playing) (void)arkm_x7_hda_play(1U);

    arkm_x7_power.in_s3 = 0U;
    arkm_x7_power.last_resume = 1U;
    __atomic_store_n(&arkm_x7_s3_requested, 0U, __ATOMIC_RELEASE);
    __asm__ volatile("mfence" ::: "memory");
    __atomic_store_n(&smp_runtime_ready, 1U, __ATOMIC_RELEASE);
    __asm__ volatile("mfence" ::: "memory");
    smp_wake_online_aps();
    qemu_serial_write(usb_ok ? "[ACPI-S3] xHCI resumed\n" : "[ACPI-S3] xHCI recovery incomplete\n");
    qemu_serial_write(audio_ok ? "[ACPI-S3] HDA resumed\n" : "[ACPI-S3] HDA recovery incomplete\n");
    return 1;
}

void arkm_xpower_probe(void) {
    memset(&arkm_xpower,0,sizeof(arkm_xpower));
    struct ACPISDTHeader* h=arkm_x_acpi_table("FACP");
    if(!h || h->Length < sizeof(arkm_x_fadt_head_t)) return;
    arkm_x_fadt_head_t* f=(arkm_x_fadt_head_t*)h;
    arkm_xpower.present=1;
    arkm_xpower.acpi_version=h->Revision;
    arkm_xpower.pm1a_cnt=f->pm1a_cnt_blk;
    arkm_xpower.pm1b_cnt=f->pm1b_cnt_blk;
    arkm_xpower.pm1_cnt_len=f->pm1_cnt_len;
    arkm_xpower.sci_irq=f->sci_int;
    arkm_xpower.resume_ready=1;
}

int arkm_xpower_suspend(uint32_t mode) {
    if(mode==ARKM_XPOWER_SOFT_RESUME) {
        arkm_xpower.soft_suspended=0;
        arkm_xpower.suspend_tick=0;
        arkm_xpower.resume_ready=1;
        return 0;
    }
    if(mode==ARKM_XPOWER_SOFT_SUSPEND) {
        if(!arkm_xpower.present) return -1;
        arkm_xpower.soft_suspended=1;
        arkm_xpower.suspend_tick=timer_ticks;
        arkm_xpower.resume_ready=1;
        return 0;
    }
    return -1;
}

int arkm_x7_aml_small_int(const uint8_t* p,uint8_t* out){if(!p||!out)return 0;if(p[0]==0x0AU){*out=p[1];return 1;}if(p[0]<=0x0AU){*out=p[0];return 1;}return 0;}
