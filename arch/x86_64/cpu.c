#include "arkm/kernel.h"

uint8_t task_stacks[MAX_TASKS][TASK_STACK_SIZE] __attribute__((aligned(16)));

uint8_t arkm_ahci_dma_sector[512] __attribute__((aligned(4096)));

posix_inode_t inode_table[MAX_FILES];

void pic_remap(void); /* Legacy symbol; now masks the 8259 PICs only. */

uint8_t memory_bitmap[BITMAP_SIZE] __attribute__((aligned(8))) = {0};

uint8_t arkm_ramdisk[ARKM_RAMDISK_SECTORS * 512U]
    __attribute__((aligned(4096)));

uint8_t arkm_storage_bounce[4096]
    __attribute__((aligned(4096)));

vfs_node_t vfs_table[MAX_FILES];

uint64_t fb_pd[512] __attribute__((aligned(4096))) = {0};

uint64_t fb_alias_pts[8][512] __attribute__((aligned(4096)));

uint64_t fb_identity_pts[8][512] __attribute__((aligned(4096)));

uint64_t user_pml4[512] __attribute__((aligned(4096))) = {0};

uint64_t user_pdp[512] __attribute__((aligned(4096))) = {0};

uint64_t user_pd[512] __attribute__((aligned(4096))) = {0};

process_context_t_extended shell_context = {0};

struct idt_entry_64 idt[256]; struct idt_ptr_64 idtp;

uint8_t ring0_stack[8192] __attribute__((aligned(16)));

uint8_t ist1_stack[8192] __attribute__((aligned(16))); 

struct tss_entry_64 tss = {0}; 

struct tss_entry_64 tss_ap_array[32] __attribute__((aligned(16))) = {0};

uint8_t ring0_stack_ap_array[32][8192] __attribute__((aligned(16)));

uint8_t ist1_stack_ap_array[32][8192] __attribute__((aligned(16))); 

uint64_t sys_gdt[128]; 

struct gdt_ptr_64 sys_gdtr;

volatile uint32_t fault_chain_counter = 0;

uint32_t local_apic_base = 0;

volatile uint8_t arkm_ioapic_ready = 0U;

spinlock_t arkm_ioapic_lock = 0;

uint8_t arkm_pat_wc_ready = 0U;

volatile uint16_t* cores_awake_count = (uint16_t*)(0x7E00); 

volatile uint32_t smp_online_count = 1;

volatile uint32_t smp_expected_aps = 0;

volatile uint64_t smp_online_mask = 0ULL;

volatile uint32_t smp_ap_start_failures = 0U;

volatile uint32_t smp_runtime_ready = 0;

uint32_t bsp_apic_id = 0;

volatile uint64_t arkm_tlb_request_cr3;

volatile uint64_t arkm_tlb_request_va;

volatile uint32_t arkm_tlb_request_targets;

volatile uint32_t arkm_tlb_request_ack;

volatile uint32_t arkm_tlb_request_generation;

volatile uint32_t arkm_tlb_ack_generation[32];

volatile uint32_t arkm_tlb_request_lock;

spinlock_t arkm_apic_icr_lock = 0;

uint8_t arkm_ring3_oom_stack[8192] __attribute__((aligned(16)));

volatile uint32_t arkm_tsc_probe_request = 0U;

volatile uint32_t arkm_tsc_probe_ack_mask = 0U;

volatile uint64_t arkm_tsc_probe_values[32];

int64_t arkm_tsc_core_offset[32];

uint64_t arkm_tsc_core_uncertainty[32];

uint8_t arkm_tsc_core_offset_valid[32];

volatile uint64_t arkm_smp_probe_rounds = 0U;

volatile uint64_t arkm_smp_probe_timeouts = 0U;

volatile uint32_t arkm_rm_stress_request = 0U;

volatile uint32_t arkm_rm_stress_ack_mask = 0U;

volatile uint32_t arkm_rm_stress_pid = 0U;

volatile uint32_t arkm_rm_stress_generation = 0U;

volatile uint32_t arkm_rm_stress_ops[32];

volatile uint32_t arkm_rm_stress_failures[32];

struct e1000_rx_desc rx_descs[E1000_NUM_RX_DESC] __attribute__((aligned(4096)));

struct e1000_tx_desc tx_descs[E1000_NUM_TX_DESC] __attribute__((aligned(4096)));

uint8_t rx_buffers[E1000_NUM_RX_DESC][2048] __attribute__((aligned(4096)));

uint8_t tx_buffers[E1000_NUM_TX_DESC][2048] __attribute__((aligned(4096)));

uint16_t rx_tail = 0;

uint8_t arkm_process_kernel_stacks[ARKM6_MAX_PROCESSES]
    [ARKM6_PROCESS_KERNEL_STACK_SIZE] __attribute__((aligned(4096)));

arkm_tsc_diagnostics_t arkm_tsc_diagnostics;

uint8_t arkm_efi_static_memory_map[ARKM_EFI_STATIC_MAP_BYTES]
    __attribute__((aligned(16)));

spinlock_t advanced_sched_lock = 0;

advanced_probe_t advanced_probes[64];

arkm_x7_ns_binding_t arkm_x7_ns_bindings[ARKM_X7_NS_BIND_MAX];

spinlock_t arkm_x7_ns_lock = 0;

void arkm_apic_eoi(void) {
    uint64_t base = local_apic_base ? (uint64_t)local_apic_base : 0xFEE00000ULL;
    *(volatile uint32_t *)(uintptr_t)(base + 0xB0ULL) = 0U;
}

void outb(uint16_t port, uint8_t val) { __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port)); }

uint8_t inb(uint16_t port) { uint8_t ret; __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port)); return ret; }

uint16_t inw(uint16_t port) { uint16_t ret; __asm__ volatile ("inw %1, %0" : "=a"(ret) : "Nd"(port)); return ret; }

uint32_t ind(uint16_t port) { uint32_t ret; __asm__ volatile ("inl %1, %0" : "=a"(ret) : "Nd"(port)); return ret; }

void outd(uint16_t port, uint32_t val) { __asm__ volatile ("outl %0, %1" : : "a"(val), "Nd"(port)); }

void outw(uint16_t port, uint16_t val) { __asm__ volatile ("outw %0, %1" : : "a"(val), "Nd"(port)); }

uint32_t arkm_ioapic_read_reg(volatile uint32_t *io, uint8_t reg) {
    uint64_t flags;
    arkm_lock_irqsave(&arkm_ioapic_lock, &flags);
    io[0] = reg;
    __asm__ volatile("mfence" ::: "memory");
    uint32_t value = io[4];
    arkm_unlock_irqrestore(&arkm_ioapic_lock, flags);
    return value;
}

void arkm_ioapic_write_reg(volatile uint32_t *io, uint8_t reg, uint32_t value) {
    uint64_t flags;
    arkm_lock_irqsave(&arkm_ioapic_lock, &flags);
    io[0] = reg;
    __asm__ volatile("mfence" ::: "memory");
    io[4] = value;
    __asm__ volatile("mfence" ::: "memory");
    arkm_unlock_irqrestore(&arkm_ioapic_lock, flags);
}

int arkm_ioapic_route_gsi(uint32_t gsi, uint8_t vector,
                                 uint8_t destination_apic_id, uint16_t acpi_flags) {
    for (uint32_t i = 0U; i < arkm_ioapic_count; ++i) {
        arkm_ioapic_desc_t *d = &arkm_ioapics[i];
        if (!d->valid || !d->phys_base || !d->redirection_count ||
            gsi < d->gsi_base || gsi - d->gsi_base >= d->redirection_count)
            continue;
        volatile uint32_t *io = (volatile uint32_t *)(uintptr_t)d->phys_base;
        uint32_t entry = gsi - d->gsi_base;
        uint8_t low_reg = (uint8_t)(0x10U + entry * 2U);
        uint8_t high_reg = (uint8_t)(low_reg + 1U);
        uint32_t low = (uint32_t)vector;
        uint32_t high = (uint32_t)destination_apic_id << 24;

        /* MADT polarity: 3 = active-low; trigger: 3 = level. ISA defaults
         * (flags 0) are active-high/edge-triggered as required by ACPI. */
        if ((acpi_flags & 0x3U) == 0x3U) low |= (1U << 13);
        if (((acpi_flags >> 2) & 0x3U) == 0x3U) low |= (1U << 15);

        uint32_t old_low = arkm_ioapic_read_reg(io, low_reg);
        arkm_ioapic_write_reg(io, low_reg, old_low | ARKM_IOAPIC_MASKED);
        arkm_ioapic_write_reg(io, high_reg, high);
        arkm_ioapic_write_reg(io, low_reg, low); /* final write unmasks the route */
        return 1;
    }
    return 0;
}

int arkm_ioapic_init_legacy_routes(void) {
    arkm_ioapic_ready = 0U;
    if (!hw_acpi_ready || local_apic_base == 0U || arkm_ioapic_count == 0U) {
        qemu_serial_write("[IRQ] IOAPIC unavailable; legacy PICs remain masked\n");
        return 0;
    }
    if (!apic_enable_current_cpu()) {
        qemu_serial_write("[IRQ] BSP Local APIC could not be enabled; PICs remain masked\n");
        return 0;
    }

    /* Initialize each controller's redirection count and mask every firmware
     * route before installing the small set of interrupt sources used today. */
    for (uint32_t i = 0U; i < arkm_ioapic_count; ++i) {
        arkm_ioapic_desc_t *d = &arkm_ioapics[i];
        if (!d->valid || d->phys_base < 0xC0000000U) continue;
        volatile uint32_t *io = (volatile uint32_t *)(uintptr_t)d->phys_base;
        uint32_t version = arkm_ioapic_read_reg(io, 1U);
        d->redirection_count = ((version >> 16) & 0xFFU) + 1U;
        if (d->redirection_count == 0U || d->redirection_count > 120U) {
            d->redirection_count = 0U;
            d->valid = 0U;
            continue;
        }
        for (uint32_t pin = 0U; pin < d->redirection_count; ++pin) {
            uint8_t low_reg = (uint8_t)(0x10U + pin * 2U);
            uint32_t low = arkm_ioapic_read_reg(io, low_reg);
            arkm_ioapic_write_reg(io, low_reg, low | ARKM_IOAPIC_MASKED);
        }
    }

    uint8_t dest = (uint8_t)bsp_apic_id;
    uint32_t gsi0 = 0U, gsi1 = 1U, gsi12 = 12U;
    uint16_t flags0 = 0U, flags1 = 0U, flags12 = 0U;
    for (uint32_t i = 0U; i < arkm_irq_override_count; ++i) {
        const arkm_irq_override_t *iso = &arkm_irq_overrides[i];
        if (!iso->valid || iso->bus != 0U) continue;
        if (iso->source_irq == 0U) { gsi0 = iso->gsi; flags0 = iso->flags; }
        else if (iso->source_irq == 1U) { gsi1 = iso->gsi; flags1 = iso->flags; }
        else if (iso->source_irq == 12U) { gsi12 = iso->gsi; flags12 = iso->flags; }
    }

    int timer_ok = arkm_ioapic_route_gsi(gsi0, 32U, dest, flags0);
    int keyboard_ok = arkm_ioapic_route_gsi(gsi1, 33U, dest, flags1);
    int mouse_ok = arkm_ioapic_route_gsi(gsi12, 44U, dest, flags12);
    if (timer_ok && keyboard_ok && mouse_ok) {
        arkm_ioapic_ready = 1U;
        qemu_serial_write("[IRQ] PIC masked; IOAPIC IRQ0/1/12 routed to vectors 0x20/0x21/0x2C\n");
        return 1;
    }
    qemu_serial_write("[IRQ] IOAPIC route incomplete; no PIC fallback is enabled\n");
    return 0;
}

uint32_t get_core_id() {
    /* CPUID.1:EBX[31:24] reports the initial Local APIC ID without
     * depending on the LAPIC MMIO page being mapped in the current CR3. */
    uint32_t eax, ebx, ecx, edx;
    __asm__ volatile(
        "cpuid"
        : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
        : "a"(1), "c"(0)
        : "memory");
    (void)eax;
    (void)ecx;
    (void)edx;
    return (ebx >> 24) & 0xFFU;
}

void delay_loop(int count) {
    for (volatile int i = 0; i < count; i++) {
        __asm__ volatile("pause");
    }
}

int apic_wait_icr_idle(volatile uint32_t* icr_low) {
    /* ICR delivery-status is bit 12.  Never allow a broken LAPIC to hang
     * the BSP forever during early boot. */
    uint32_t timeout = 1000000U;
    while (timeout--) {
        if (((*icr_low) & (1U << 12)) == 0) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

int smp_tss_slot_for_apic_id(uint32_t apic_id) {
    if (apic_id > 0xFFU) return -1;
    for (uint32_t i = 0; i < total_cpu_cores && i < 32U; i++) {
        if (local_apic_ids[i] == (uint8_t)apic_id) return (int)i;
    }
    return -1;
}

int apic_wait_icr_idle_fast(volatile uint32_t* icr_low) {
    for (uint32_t guard = 0; guard < 100000U; guard++) {
        if (!(*icr_low & 0x00001000U)) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

int arkm_apic_send_fixed_ipi(uint32_t apic_id, uint8_t vector) {
    if (local_apic_base == 0U || apic_id == get_core_id()) return 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_apic_icr_lock, &irq);
    uint64_t apic = (uint64_t)local_apic_base;
    volatile uint32_t* icr_low = (volatile uint32_t*)(uintptr_t)(apic + 0x300U);
    volatile uint32_t* icr_high = (volatile uint32_t*)(uintptr_t)(apic + 0x310U);
    int ok = apic_wait_icr_idle_fast(icr_low);
    if (ok) {
        *icr_high = (apic_id & 0xFFU) << 24;
        *icr_low = (uint32_t)vector; /* fixed delivery, physical destination */
        ok = apic_wait_icr_idle_fast(icr_low);
    }
    arkm_unlock_irqrestore(&arkm_apic_icr_lock, irq);
    return ok;
}

int arkm_tlb_shootdown_cr3(uint64_t cr3, uint64_t virt_addr) {
    if (!cr3) return 0;
    uint64_t target_cr3 = cr3 & ~0xFFFULL;
    uint64_t current_cr3 = 0U;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    if ((current_cr3 & ~0xFFFULL) == target_cr3) {
        if (virt_addr == UINT64_MAX)
            __asm__ volatile("mov %0, %%cr3" : : "r"(current_cr3) : "memory");
        else
            __asm__ volatile("invlpg (%0)" : : "r"(virt_addr) : "memory");
    }

    uint32_t expected = 0U;
    if (!__atomic_compare_exchange_n(&arkm_tlb_request_lock, &expected, 1U, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return 0;

    uint32_t targets = 0U;
    uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
    uint32_t self_slot = (uint32_t)(smp_tss_slot_for_apic_id(get_core_id()) < 0 ?
                         32 : smp_tss_slot_for_apic_id(get_core_id()));
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        if (slot == self_slot || (online & (1ULL << slot)) == 0ULL) continue;
        if (__atomic_load_n(&arkm_cpu_active_cr3[slot], __ATOMIC_ACQUIRE) == target_cr3)
            targets |= (1U << slot);
    }

    __atomic_store_n(&arkm_tlb_request_cr3, target_cr3, __ATOMIC_RELAXED);
    __atomic_store_n(&arkm_tlb_request_va, virt_addr, __ATOMIC_RELAXED);
    __atomic_store_n(&arkm_tlb_request_targets, targets, __ATOMIC_RELAXED);
    __atomic_store_n(&arkm_tlb_request_ack, 0U, __ATOMIC_RELAXED);
    uint32_t generation = __atomic_add_fetch(&arkm_tlb_request_generation, 1U,
                                              __ATOMIC_RELAXED);
    if (generation == 0U)
        generation = __atomic_add_fetch(&arkm_tlb_request_generation, 1U,
                                        __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);

    int send_ok = 1;
    for (uint32_t slot = 0U; slot < total_cpu_cores && slot < 32U; ++slot) {
        if ((targets & (1U << slot)) == 0U) continue;
        if (!arkm_apic_send_fixed_ipi(local_apic_ids[slot],
                                      (uint8_t)ARKM_TLB_SHOOTDOWN_VECTOR))
            send_ok = 0;
    }

    uint32_t timeout = 2000000U;
    int all_acked = (targets == 0U);
    while (send_ok && timeout-- && !all_acked) {
        all_acked = 1;
        for (uint32_t slot = 0U; slot < 32U; ++slot) {
            if ((targets & (1U << slot)) != 0U &&
                __atomic_load_n(&arkm_tlb_ack_generation[slot], __ATOMIC_ACQUIRE) !=
                    generation) {
                all_acked = 0;
                break;
            }
        }
        if (!all_acked) __asm__ volatile("pause");
    }
    int ok = send_ok && all_acked;
    __atomic_store_n(&arkm_tlb_request_targets, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_tlb_request_lock, 0U, __ATOMIC_RELEASE);
    return ok;
}

void arkm_tlb_shootdown_handler(void) {
    int slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (slot_i >= 0 && slot_i < 32) {
        uint32_t slot = (uint32_t)slot_i;
        uint32_t targets = __atomic_load_n(&arkm_tlb_request_targets, __ATOMIC_ACQUIRE);
        uint32_t generation = __atomic_load_n(&arkm_tlb_request_generation,
                                               __ATOMIC_ACQUIRE);
        if (targets & (1U << slot)) {
            uint64_t target_cr3 = __atomic_load_n(&arkm_tlb_request_cr3, __ATOMIC_RELAXED);
            uint64_t target_va = __atomic_load_n(&arkm_tlb_request_va, __ATOMIC_RELAXED);
            uint64_t current_cr3 = 0U;
            __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
            /* Do not acknowledge a transition window. The active-CR3 marker
             * may be published just before CR3 is loaded, or cleared just
             * after a switch-away. A mismatch must time out conservatively. */
            if ((current_cr3 & ~0xFFFULL) == target_cr3 &&
                __atomic_load_n(&arkm_cpu_active_cr3[slot], __ATOMIC_ACQUIRE) == target_cr3) {
                if (target_va == UINT64_MAX)
                    __asm__ volatile("mov %0, %%cr3" : : "r"(current_cr3) : "memory");
                else
                    __asm__ volatile("invlpg (%0)" : : "r"(target_va) : "memory");
                __atomic_store_n(&arkm_tlb_ack_generation[slot], generation,
                                 __ATOMIC_RELEASE);
                __atomic_fetch_or(&arkm_tlb_request_ack, (1U << slot), __ATOMIC_RELEASE);
            }
        }
    }
    arkm_apic_eoi();
}

void arkm_process_stop_ipi_handler(cpu_context_t* interrupted_context) {
    uint64_t current_cr3 = 0U;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    uint64_t target_cr3 = __atomic_load_n(&arkm_oom_stop_cr3, __ATOMIC_ACQUIRE);
    int slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (interrupted_context && target_cr3 && slot_i >= 0 && slot_i < 32 &&
        tss_ap_array[slot_i].rsp0 != 0ULL &&
        (current_cr3 & ~0xFFFULL) == target_cr3 &&
        (interrupted_context->cs & 3ULL) == 3ULL) {
        /* IRETQ in long mode also loads RSP/SS on a Ring-3 -> Ring-0 return.
         * Explicitly target this CPU's active TSS kernel stack and kernel DS;
         * the trampoline then switches to its dedicated OOM stack. */
        interrupted_context->rip = (uint64_t)arkm_ring3_oom_trampoline;
        interrupted_context->cs = 0x08ULL;
        interrupted_context->rflags = 0x02ULL; /* reserved bit set, IF clear */
        interrupted_context->rsp = tss_ap_array[slot_i].rsp0;
        interrupted_context->ss = 0x10ULL;
        __atomic_store_n(&arkm_oom_stop_ack, 1U, __ATOMIC_RELEASE);
    }
    arkm_apic_eoi();
}

int apic_enable_current_cpu(void) {
    if (local_apic_base == 0U) return 0;

    uint32_t lo = 0;
    uint32_t hi = 0;
    __asm__ volatile(
        "rdmsr"
        : "=a"(lo), "=d"(hi)
        : "c"(0x0000001BU)
        : "memory"
    );

    uint64_t apic_base_msr = ((uint64_t)hi << 32) | lo;
    if ((apic_base_msr & (1ULL << 11)) == 0) {
        apic_base_msr |= (1ULL << 11);
        lo = (uint32_t)apic_base_msr;
        hi = (uint32_t)(apic_base_msr >> 32);
        __asm__ volatile(
            "wrmsr"
            :
            : "a"(lo), "d"(hi), "c"(0x0000001BU)
            : "memory"
        );
    }

    volatile uint32_t* svr =
        (volatile uint32_t*)((uint64_t)local_apic_base + 0xF0U);
    uint32_t svr_value = *svr;

    /* Bit 8 = APIC software enable. Preserve the current vector/config. */
    if ((svr_value & 0x00000100U) == 0) {
        *svr = svr_value | 0x00000100U;
        (void)*svr;
    }

    __asm__ volatile("mfence" ::: "memory");
    return ((*svr & 0x00000100U) != 0);
}

void apic_send_wakeup(uint32_t apic_id) {
    /* Preserve the existing 0x20 wake/probe contract; management IPIs use
     * separate high vectors and do not change this wake path. */
    if (!__atomic_load_n(&smp_runtime_ready, __ATOMIC_ACQUIRE) ||
        apic_id == bsp_apic_id || local_apic_base == 0U) return;
    (void)arkm_apic_send_fixed_ipi(apic_id, 0x20U);
}

void smp_wake_online_aps(void) {
    uint32_t wake_count = 0U;
    uint64_t online_mask = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
    for (uint32_t slot = 0U; slot < total_cpu_cores && slot < 32U; ++slot) {
        if ((online_mask & (1ULL << slot)) == 0ULL) continue;
        uint32_t apic_id = local_apic_ids[slot];
        if (apic_id == bsp_apic_id) continue;
        apic_send_wakeup(apic_id);
        wake_count++;
    }
    qemu_serial_write("[SMP] runtime wake IPIs sent=");
    {
        char count_text[20];
        itoa_dec(wake_count, count_text);
        qemu_serial_write(count_text);
    }
    qemu_serial_write("\n");
}

void wake_up_cores() {
    uint64_t apic = local_apic_base ? (uint64_t)local_apic_base : 0xFEE00000ULL;

    /* xAPIC register layout: ICR LOW = +0x300, ICR HIGH = +0x310. */
    volatile uint32_t* apic_icr_low  = (volatile uint32_t*)(apic + 0x300);
    volatile uint32_t* apic_icr_high = (volatile uint32_t*)(apic + 0x310);
    volatile uint32_t* apic_esr      = (volatile uint32_t*)(apic + 0x280);

    uint8_t* target = (uint8_t*)0x8000;
    size_t tramp_size = ap_trampoline_end - ap_trampoline;

    qemu_serial_init();
    smp_runtime_ready = 0;

    /* 0x8000..0xFFFF is reserved for this SIPI trampoline. */
    if (tramp_size == 0 || tramp_size > 0x7000U) {
        qemu_serial_write("[SMP] invalid trampoline size\n");
        smp_expected_aps = (total_cpu_cores > 1U) ? total_cpu_cores - 1U : 0U;
        smp_ap_start_failures = smp_expected_aps;
        smp_online_count = 1;
        *cores_awake_count = 1;
        return;
    }

    qemu_serial_write("[SMP] trampoline copy begin\n");
    for (size_t i = 0; i < tramp_size; i++) {
        target[i] = ap_trampoline[i];
    }
    __asm__ volatile("mfence" ::: "memory");
    qemu_serial_write("[SMP] trampoline copy complete\n");

    smp_online_count = 1U;
    smp_online_mask = 0ULL;
    smp_ap_start_failures = 0U;
    int bsp_slot = smp_tss_slot_for_apic_id(bsp_apic_id);
    if (bsp_slot >= 0 && bsp_slot < 32)
        smp_online_mask = (1ULL << (uint32_t)bsp_slot);
    else
        smp_online_mask = 1ULL; /* Conservative BSP-present marker. */
    *cores_awake_count = 1;
    smp_expected_aps = (total_cpu_cores > 1U) ? (total_cpu_cores - 1U) : 0U;

    if (smp_expected_aps == 0U) {
        qemu_serial_write("[SMP] single-core/no-AP configuration\n");
        return;
    }

    *apic_esr = 0;
    (void)*apic_esr;

    if (!apic_wait_icr_idle(apic_icr_low)) {
        qemu_serial_write("[SMP] APIC ICR busy before INIT\n");
        smp_ap_start_failures = smp_expected_aps;
        return;
    }

    /* INIT asserted to all APs except the BSP. */
    qemu_serial_write("[SMP] INIT\n");
    *apic_icr_high = 0;
    *apic_icr_low = 0x000C4500U;
    if (!apic_wait_icr_idle(apic_icr_low)) {
        qemu_serial_write("[SMP] INIT delivery timeout\n");
        smp_ap_start_failures = smp_expected_aps;
        return;
    }
    delay_loop(1000000);

    /* INIT deassert. */
    *apic_icr_high = 0;
    *apic_icr_low = 0x000C0500U;
    if (!apic_wait_icr_idle(apic_icr_low)) {
        qemu_serial_write("[SMP] INIT deassert timeout\n");
        smp_ap_start_failures = smp_expected_aps;
        return;
    }
    delay_loop(100000);

    /* SIPI vector 0x08 targets physical 0x8000. */
    qemu_serial_write("[SMP] SIPI #1\n");
    *apic_icr_high = 0;
    *apic_icr_low = 0x000C4608U;
    if (!apic_wait_icr_idle(apic_icr_low)) {
        qemu_serial_write("[SMP] SIPI #1 delivery timeout\n");
        smp_ap_start_failures = smp_expected_aps;
        return;
    }
    delay_loop(300000);

    qemu_serial_write("[SMP] SIPI #2\n");
    *apic_icr_high = 0;
    *apic_icr_low = 0x000C4608U;
    if (!apic_wait_icr_idle(apic_icr_low)) {
        qemu_serial_write("[SMP] SIPI #2 delivery timeout\n");
        smp_ap_start_failures = smp_expected_aps;
        return;
    }

    qemu_serial_write("[SMP] waiting for APs\n");

    /* APs increment this only after their early CPU-local state is ready. */
    /* TCG needs more wall-clock time as vCPU count rises. Keep the wait
     * bounded but allow all 12 firmware-discovered CPUs to finish startup. */
    uint32_t spins = 100000000U;
    while (spins-- && smp_online_count < total_cpu_cores) {
        __asm__ volatile("pause" ::: "memory");
    }

    __asm__ volatile("mfence" ::: "memory");
    *cores_awake_count = (uint16_t)(smp_online_count > 0xFFFFU ?
                                    0xFFFFU : smp_online_count);

    if (smp_online_count < total_cpu_cores) {
        smp_ap_start_failures = total_cpu_cores - smp_online_count;
        qemu_serial_write("[SMP] WARNING: not all APs reported online\n");
    } else {
        smp_ap_start_failures = 0U;
        qemu_serial_write("[SMP] all discovered CPUs online\n");
    }
}

void enable_fpu() {
    uint64_t cr0;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1 << 2);
    cr0 |= (1 << 1);
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));

    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1 << 9);
    cr4 |= (1 << 10);
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));

    __asm__ volatile("fninit");
}

void pic_remap(void) {
    /* Kept as a compatibility entry point, but the 8259s are not remapped or
     * used as an interrupt backend anymore. ACPI MADT + IOAPIC routes IRQ0/1/12. */
    outb(0x21, 0xFF);
    outb(0xA1, 0xFF);
}

arkm_resource_account_t* arkm_rm_find_locked(uint32_t pid) {
    if (!pid) return NULL;
    for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; ++i) {
        arkm_resource_account_t* a = &arkm_resource_accounts[i];
        if (a->version == ARKM_RM_VERSION && a->pid == pid &&
            a->state != 0U) return a;
    }
    return NULL;
}

arkm_resource_account_t* arkm_rm_find_identity_locked(uint32_t pid, uint32_t generation) {
    if (!pid || !generation) return NULL;
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    return (a && a->generation == generation) ? a : NULL;
}

uint64_t arkm_tsc_read_raw(void) {
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

void arkm_tsc_calibrate_cross_core(void) {
    if (!arkm_tsc_diagnostics.initialized || !arkm_tsc_diagnostics.invariant) {
        arkm_tsc_diagnostics.cross_core_sync_verified = 0U;
        return;
    }
    uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
    int bsp_slot_i = smp_tss_slot_for_apic_id(bsp_apic_id);
    if (bsp_slot_i < 0 || bsp_slot_i >= 32) return;
    uint32_t bsp_slot = (uint32_t)bsp_slot_i;
    uint32_t expected = 0U;
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        arkm_tsc_core_offset[slot] = 0;
        arkm_tsc_core_uncertainty[slot] = UINT64_MAX;
        arkm_tsc_core_offset_valid[slot] = 0U;
        if (slot != bsp_slot && (online & (1ULL << slot))) expected |= (1U << slot);
    }
    arkm_tsc_core_offset_valid[bsp_slot] = 1U;
    if (!expected) {
        arkm_tsc_diagnostics.cross_core_sync_verified = 1U;
        arkm_tsc_diagnostics.cross_core_sample_count = 1U;
        return;
    }

    uint32_t missing = expected;
    uint64_t best_error[32];
    int64_t best_offset[32];
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        best_error[slot] = UINT64_MAX;
        best_offset[slot] = 0;
    }

    /* Multiple bounded wake-IPI samples reduce, but do not eliminate, the
     * scheduling/interrupt-latency uncertainty of an asymmetric rendezvous. */
    for (uint32_t round = 0U; round < 8U; ++round) {
        __atomic_store_n(&arkm_tsc_probe_ack_mask, 0U, __ATOMIC_RELEASE);
        uint32_t request = __atomic_add_fetch(&arkm_tsc_probe_request, 1U,
                                              __ATOMIC_ACQ_REL);
        if (request == 0U)
            request = __atomic_add_fetch(&arkm_tsc_probe_request, 1U,
                                         __ATOMIC_ACQ_REL);
        uint64_t t0 = arkm_tsc_read_raw();
        for (uint32_t slot = 0U; slot < total_cpu_cores && slot < 32U; ++slot) {
            if ((expected & (1U << slot)) == 0U) continue;
            if ((online & (1ULL << slot)) == 0ULL) continue;
            apic_send_wakeup(local_apic_ids[slot]);
        }
        uint32_t spins = 0U;
        while ((__atomic_load_n(&arkm_tsc_probe_ack_mask, __ATOMIC_ACQUIRE) & expected) != expected &&
               ++spins < 2000000U) {
            __asm__ volatile("pause" ::: "memory");
        }
        uint64_t t1 = arkm_tsc_read_raw();
        uint32_t ack = __atomic_load_n(&arkm_tsc_probe_ack_mask, __ATOMIC_ACQUIRE) & expected;
        missing = expected & ~ack;
        __atomic_fetch_add(&arkm_smp_probe_rounds, 1U, __ATOMIC_RELAXED);
        if (missing) __atomic_fetch_add(&arkm_smp_probe_timeouts, 1U, __ATOMIC_RELAXED);
        if (t1 < t0) {
            __atomic_store_n(&arkm_tsc_probe_request, 0U, __ATOMIC_RELEASE);
            continue;
        }
        uint64_t rtt = t1 - t0;
        uint64_t midpoint = t0 + (rtt / 2U);
        uint64_t uncertainty = (rtt / 2U) + arkm_tsc_diagnostics.min_read_overhead;
        for (uint32_t slot = 0U; slot < 32U; ++slot) {
            if ((ack & (1U << slot)) == 0U) continue;
            uint64_t sample = __atomic_load_n(&arkm_tsc_probe_values[slot], __ATOMIC_ACQUIRE);
            int64_t offset = sample >= midpoint ?
                (int64_t)(sample - midpoint) : -(int64_t)(midpoint - sample);
            if (uncertainty < best_error[slot]) {
                best_error[slot] = uncertainty;
                best_offset[slot] = offset;
            }
        }
        __atomic_store_n(&arkm_tsc_probe_request, 0U, __ATOMIC_RELEASE);
    }

    uint64_t max_error = 0U;
    uint32_t samples = 1U;
    uint32_t missing_final = 0U;
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        if ((expected & (1U << slot)) == 0U) continue;
        if (best_error[slot] == UINT64_MAX) {
            missing_final |= (1U << slot);
            continue;
        }
        arkm_tsc_core_offset[slot] = best_offset[slot];
        arkm_tsc_core_uncertainty[slot] = best_error[slot];
        arkm_tsc_core_offset_valid[slot] = 1U;
        if (best_error[slot] > max_error) max_error = best_error[slot];
        samples++;
    }
    arkm_tsc_diagnostics.cross_core_sample_count = samples;
    arkm_tsc_diagnostics.cross_core_missing_mask = missing_final | missing;
    arkm_tsc_diagnostics.cross_core_max_uncertainty = max_error;
    /* A midpoint estimate with nonzero IPI latency is diagnostic, not proof
     * of hardware synchronization. Only expose VERIFIED for a very tight
     * measured upper bound and complete coverage of every online CPU. */
    arkm_tsc_diagnostics.cross_core_sync_verified = 0U; /* IPI midpoint is not hardware proof. */
}

void arkm_tsc_init(void) {
    uint32_t a = 0U, b = 0U, c = 0U, d = 0U;
    uint32_t max_ext = 0U;
    memset(&arkm_tsc_diagnostics, 0, sizeof(arkm_tsc_diagnostics));
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(0U), "c"(0U) : "memory");
    if (a >= 0x15U) {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                         : "a"(0x15U), "c"(0U) : "memory");
        arkm_tsc_diagnostics.cpuid_denominator = a;
        arkm_tsc_diagnostics.cpuid_numerator = b;
        arkm_tsc_diagnostics.crystal_hz = c;
        if (a != 0U && b != 0U && c != 0U &&
            (uint64_t)c <= UINT64_MAX / (uint64_t)b) {
            arkm_tsc_diagnostics.frequency_hz =
                ((uint64_t)c * (uint64_t)b) / (uint64_t)a;
            arkm_tsc_diagnostics.frequency_exact =
                (uint8_t)(arkm_tsc_diagnostics.frequency_hz != 0U);
        }
    }
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(0x80000000U), "c"(0U) : "memory");
    max_ext = a;
    if (max_ext >= 0x80000001U) {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                         : "a"(0x80000001U), "c"(0U) : "memory");
        arkm_tsc_diagnostics.rdtscp = (uint8_t)((d >> 27) & 1U);
    }
    if (max_ext >= 0x80000007U) {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                         : "a"(0x80000007U), "c"(0U) : "memory");
        arkm_tsc_diagnostics.invariant = (uint8_t)((d >> 8) & 1U);
    }
    arkm_tsc_diagnostics.boot_sample = arkm_tsc_read_raw();
    arkm_tsc_diagnostics.min_read_overhead = UINT64_MAX;
    for (uint32_t i = 0U; i < 32U; ++i) {
        uint64_t t0 = arkm_tsc_read_raw();
        uint64_t t1 = arkm_tsc_read_raw();
        if (t1 >= t0 && t1 - t0 < arkm_tsc_diagnostics.min_read_overhead)
            arkm_tsc_diagnostics.min_read_overhead = t1 - t0;
    }
    if (arkm_tsc_diagnostics.min_read_overhead == UINT64_MAX)
        arkm_tsc_diagnostics.min_read_overhead = 0U;
    /* CPUID's invariant bit does not certify cross-CPU offset alignment. */
    arkm_tsc_diagnostics.cross_core_sync_verified = 0U;
    arkm_tsc_diagnostics.initialized = 1U;
}

uint64_t arkm_tsc_cycles_to_ns(uint64_t cycles) {
    uint64_t hz = arkm_tsc_diagnostics.frequency_hz;
    if (!arkm_tsc_diagnostics.invariant ||
        !arkm_tsc_diagnostics.frequency_exact || !hz) return 0U;
    uint64_t whole = cycles / hz;
    uint64_t remainder = cycles % hz;
    if (whole > UINT64_MAX / 1000000000ULL) return UINT64_MAX;
    if (remainder > UINT64_MAX / 1000000000ULL) return UINT64_MAX;
    uint64_t fractional = (remainder * 1000000000ULL) / hz;
    uint64_t base = whole * 1000000000ULL;
    return UINT64_MAX - base < fractional ? UINT64_MAX : base + fractional;
}

uint64_t sys_bind(uint64_t param) {
    uint16_t port = (uint16_t)param;
    uint32_t owner_pid = arkm6_current_pid_fast();
    uint32_t owner_generation = arkm_rm_generation_for_pid(owner_pid);
    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    arkm_socket_t* listener = &socket_table[0];
    if (listener->in_use &&
        !arkm_socket_owned_by(listener, owner_pid, owner_generation)) {
        arkm_unlock_irqrestore(&net_stack_lock, flags);
        return (uint64_t)-1;
    }
    int needs_account = !listener->in_use;
    if (needs_account && (!owner_pid || !owner_generation ||
        !arkm_rm_reserve_identity(owner_pid, owner_generation, ARKM_RM_SOCKETS, 1U))) {
        arkm_unlock_irqrestore(&net_stack_lock, flags);
        return (uint64_t)-1;
    }
    listener->id = 3; listener->domain = 2; listener->type = 1; listener->protocol = 6;
    listener->owner_pid = owner_pid; listener->owner_generation = owner_generation;
    listener->local_port = port; listener->local_ip = local_kernel_ip;
    listener->state = SOCK_STATE_CLOSED; listener->in_use = 1;
    arkm_unlock_irqrestore(&net_stack_lock, flags);
    if (needs_account) arkm_rm_commit_identity(owner_pid, owner_generation, ARKM_RM_SOCKETS, 1U);
    return 0;
}

void idt_set_gate(uint8_t num, uint64_t base, uint16_t sel, uint8_t flags, uint8_t ist) {
    idt[num].offset_low = (base & 0xFFFF);
    idt[num].selector = sel;
    idt[num].ist = ist & 0x7;
    idt[num].type_attr = flags;
    idt[num].offset_mid = (base >> 16) & 0xFFFF;
    idt[num].offset_high = (base >> 32) & 0xFFFFFFFF;
    idt[num].zero = 0;
}

void init_tss() {
    struct gdt_ptr_64 old_gp;
    __asm__ volatile("sgdt %0" : "=m"(old_gp));
    uint64_t* old_gdt = (uint64_t*)old_gp.base;
    sys_gdt[0] = old_gdt[0];
    sys_gdt[1] = 0x00AF9A0000000000ULL;
    sys_gdt[2] = 0x00AF920000000000ULL;
    sys_gdt[3] = 0x00AFFA0000000000ULL;
    sys_gdt[4] = 0x00AFF20000000000ULL;

    tss.rsp0 = (uint64_t)&ring0_stack[8192];
    tss.ist[0] = (uint64_t)&ist1_stack[8192];
    tss.iopb_offset = sizeof(tss);
    uint64_t base0 = (uint64_t)&tss;
    uint64_t limit0 = sizeof(tss) - 1;
    sys_gdt[5] = (limit0 & 0xFFFF) | ((base0 & 0xFFFFFF) << 16) | (0x89ULL << 40) | (((limit0 >> 16) & 0xF) << 48) | (((base0 >> 24) & 0xFF) << 56);
    sys_gdt[6] = (base0 >> 32);

    for (int i = 0; i < 32; i++) {
        tss_ap_array[i].rsp0 = (uint64_t)&ring0_stack_ap_array[i][8192];
        tss_ap_array[i].ist[0] = (uint64_t)&ist1_stack_ap_array[i][8192];
        tss_ap_array[i].iopb_offset = sizeof(struct tss_entry_64);
        uint64_t base_ap = (uint64_t)&tss_ap_array[i];
        uint64_t limit_ap = sizeof(struct tss_entry_64) - 1;
        int gdt_idx = 7 + (i * 2);
        sys_gdt[gdt_idx] = (limit_ap & 0xFFFF) | ((base_ap & 0xFFFFFF) << 16) | (0x89ULL << 40) | (((limit_ap >> 16) & 0xF) << 48) | (((base_ap >> 24) & 0xFF) << 56);
        sys_gdt[gdt_idx + 1] = (base_ap >> 32);
    }

    sys_gdtr.limit = (sizeof(uint64_t) * 128) - 1;
    sys_gdtr.base = (uint64_t)&sys_gdt;
    __asm__ volatile("lgdt %0" : : "m"(sys_gdtr));
    __asm__ volatile("ltr %%ax" : : "a"(0x28));
}

void exception_handler(uint64_t vector, uint64_t error_code) {
    if (vector >= 32 && vector <= 47) {
        log_telemetry(9, vector);
        arkm_apic_eoi();
        return;
    }

    fault_chain_counter++;

    if (vector == 14) {
        uint64_t cr2_fault_addr;
        __asm__ volatile("mov %%cr2, %0" : "=r"(cr2_fault_addr));

        int aegis_verdict = aegis_demand_page_controller(cr2_fault_addr, error_code);

        if (aegis_verdict == 1) {
            fault_chain_counter--;
            return;
        } else if (aegis_verdict == -1) {
            int prev_win = active_window_id;
            window_set_active(0);
            shell_newline();
            print_string(20, cursor_y, "AEGIS: RAM EXHAUSTED. SWAPPING TO DISK...", 255, 165, 0);
            window_set_active(prev_win);
        }
    }

    uint64_t current_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));

    if (current_cr3 != (uint64_t)user_pml4 && current_cr3 == (uint64_t)app_context.cr3) {
        arkm_ring3_fault_snapshot_t fault_snapshot;
        if (arkm_capture_ring3_fault(vector, error_code, &fault_snapshot)) {
            arkm_report_ring3_fault(vector, error_code, &fault_snapshot);

            /* Keep one compact copy visible in the kernel console without
             * altering the existing dashboard or hardware drawer layout. */
            char fault_line[20];
            char error_line[20];
            char rip_line[20];
            char cr2_line[20];
            itoa_hex(vector, fault_line);
            itoa_hex(error_code, error_line);
            itoa_hex(fault_snapshot.rip, rip_line);
            itoa_hex(fault_snapshot.cr2, cr2_line);

            shell_newline();
            print_string(20, cursor_y, "RING3 FAULT V=", 255, 165, 0);
            print_string(20 + (15 * 16), cursor_y, fault_line, 255, 255, 255);
            print_string(20 + (19 * 16), cursor_y, "E=", 255, 165, 0);
            print_string(20 + (22 * 16), cursor_y, error_line, 255, 255, 255);

            shell_newline();
            print_string(20, cursor_y, "RIP=", 255, 165, 0);
            print_string(20 + (5 * 16), cursor_y, rip_line, 255, 255, 255);
            print_string(20 + (23 * 16), cursor_y, "CR2=", 255, 165, 0);
            print_string(20 + (28 * 16), cursor_y, cr2_line, 255, 255, 255);
        }

        for(int i = 0; i < registered_services_count; i++) {
            if(micro_registry[i].cr3 == current_cr3) {
                microkanel_supervise_and_recover(micro_registry[i].service_id);
                break;
            }
        }

        fault_chain_counter--;
        sys_exit(vector);
        return;
    }

    arkm_log_fatal_exception(vector, error_code, current_cr3);

    if (fault_chain_counter > 5) {
        system_panicked = 1;
        compositor_enabled = 0;
        for (uint32_t y = 0; y < screen_height; y++) {
            for (uint32_t x = 0; x < screen_width; x++) {
                arkm_fb_write_pixel(x, y, 0x00550000U);
            }
        }
        arkm_panic_print_unlocked(20U, 20U, "ARKM TRIPLE-FAULT GUARDRAIL", 0x00FFFFFFU);
        arkm_panic_print_unlocked(20U, 60U, "SYSTEM HALTED SAFELY", 0x00FFFF00U);
        arkm_panic_print_unlocked(20U, 100U, "CHECK SERIAL LOG FOR FIRST FAULT", 0x00FFFFFFU);
        while(1) { __asm__ volatile("cli; hlt"); }
    }

    system_panicked = 1;
    compositor_enabled = 0;
    for (uint32_t y = 0; y < screen_height; y++) {
        for (uint32_t x = 0; x < screen_width; x++) {
            arkm_fb_write_pixel(x, y, 0x00AA0000U);
        }
    }

    arkm_panic_print_unlocked(20U, 20U, "ARKM FATAL KERNEL EXCEPTION", 0x00FFFFFFU);
    arkm_panic_print_unlocked(20U, 60U, "FAULT VECTOR:", 0x00FFFF00U);
    char vec_str[20];
    itoa_dec(vector, vec_str);
    arkm_panic_print_unlocked(250U, 60U, vec_str, 0x00FFFFFFU);

    char err_str[20];
    itoa_hex(error_code, err_str);
    arkm_panic_print_unlocked(20U, 90U, "ERROR CODE:", 0x00FFFF00U);
    arkm_panic_print_unlocked(250U, 90U, err_str, 0x00FFFFFFU);

    if (vector == 8U)  arkm_panic_print_unlocked(20U, 120U, "DOUBLE FAULT - STACK/EXCEPTION DELIVERY", 0x00FFFFFFU);
    if (vector == 13U) arkm_panic_print_unlocked(20U, 120U, "GENERAL PROTECTION FAULT", 0x00FFFFFFU);
    if (vector == 14U) arkm_panic_print_unlocked(20U, 120U, "PAGE FAULT - SEE SERIAL CR2 VALUE", 0x00FFFFFFU);
    arkm_panic_print_unlocked(20U, 160U, "SYSTEM HALTED; SERIAL LOG HAS FAULT DETAILS", 0x00FFFFFFU);
    while(1) { __asm__ volatile("cli; hlt"); }
}

void ap_main() {
    uint32_t my_core_id = get_core_id();
    amp_record_cpu_profile(my_core_id);
    arkm_cpu_set_active_cr3((uint64_t)p4_table);

    qemu_serial_write("[SMP] AP entered ap_main\n");

    __asm__ volatile("lgdt %0" : : "m"(sys_gdtr) : "memory");
    idt_flush((uint64_t)&idtp);
    enable_fpu();

    int tss_slot = smp_tss_slot_for_apic_id(my_core_id);
    if (tss_slot < 0 || tss_slot >= 32) {
        __sync_fetch_and_add(&smp_ap_start_failures, 1U);
        qemu_serial_write("[SMP] APIC ID has no TSS slot\n");
        while (1) { __asm__ volatile("cli; hlt"); }
    }

    uint32_t gdt_index = 7U + ((uint32_t)tss_slot * 2U);
    uint16_t tss_selector = (uint16_t)(gdt_index * 8U);
    __asm__ volatile("ltr %%ax" : : "a"(tss_selector) : "memory");

    /* AP-local hardware interrupt delivery must be live before this CPU
     * announces itself online or enters any HLT-based service loop. */
    if (!apic_enable_current_cpu()) {
        __sync_fetch_and_add(&smp_ap_start_failures, 1U);
        qemu_serial_write("[SMP] AP Local APIC enable FAILED\n");
        while (1) { __asm__ volatile("cli; hlt"); }
    }
    /* CR4 SMEP/SMAP and EFER.NXE are per logical CPU. */
    aegis_cpu_security_init();
    /* PAT MSRs are per logical CPU. If BSP enabled WC for framebuffer pages,
     * an AP must install the same PAT slot before it is allowed to execute. */
    if (arkm_pat_wc_ready && !arkm_pat_configure_wc()) {
        __sync_fetch_and_add(&smp_ap_start_failures, 1U);
        qemu_serial_write("[SMP] AP PAT cache policy mismatch; AP parked\n");
        while (1) { __asm__ volatile("cli; hlt"); }
    }
    qemu_serial_write("[SMP] AP Local APIC enabled\n");

    /* Publish AMP/SMP online only after this AP has a valid TSS and a live
     * local APIC, so the scheduler cannot assign work to a half-initialized CPU. */
    amp_core_online(my_core_id);
    __sync_synchronize();
    uint64_t online_bit = 1ULL << (uint32_t)tss_slot;
    uint64_t prior_online_mask = __sync_fetch_and_or(&smp_online_mask, online_bit);
    if ((prior_online_mask & online_bit) == 0ULL)
        __sync_fetch_and_add(&smp_online_count, 1U);
    __sync_synchronize();

    /* Do not let every AP burn a host vCPU while the BSP completes device,
     * scheduler and service initialization. The BSP sends vector 0x20 after
     * publishing smp_runtime_ready; STI;HLT avoids a lost-wakeup race. */
    while (!__atomic_load_n(&smp_runtime_ready, __ATOMIC_ACQUIRE)) {
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    }

    qemu_serial_write("[SMP] AP runtime release\n");

    /* ACPI logical slots are the kernel's stable CPU identities. Raw APIC IDs
     * are hardware IDs and need not equal those slots on real platforms. */
    if (tss_slot == 1) {
        while (1) {
            arkm_x7_s3_ap_park_if_requested();
            amp_core_heartbeat(my_core_id);
            stability_check_bug();
            __asm__ volatile("sti" ::: "memory");
            __asm__ volatile("hlt");
        }
    }
    else if (tss_slot == 2) {
        compositor_run();
    }
    else if (tss_slot == 3) {
        ap_core3_loop();
    }
    else {
        arkm_process_cpu_idle_loop();
    }
}

int advanced_security_find(uint64_t cr3) {
    for (uint32_t i = 0; i < ADV_MAX_SECURITY_PROCS; i++) if (advanced_security[i].active && advanced_security[i].cr3 == cr3) return (int)i;
    return -1;
}

arkm6_process_t* arkm6_find_process_by_cr3(uint64_t cr3) {
    if (!cr3) return NULL;
    cr3 &= ~0xFFFULL;
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        arkm6_process_t* p = &arkm6_processes[i];
        if (p->state != ARKM6_PROC_FREE && (p->cr3 & ~0xFFFULL) == cr3)
            return p;
    }
    return NULL;
}

arkm6_process_t* arkm6_find_process(uint32_t pid) {
    if (!pid) return NULL;
    for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; i++)
        if (arkm6_processes[i].state != ARKM6_PROC_FREE && arkm6_processes[i].pid == pid)
            return &arkm6_processes[i];
    return NULL;
}

uint32_t arkm_x_page_index(uint64_t phys) {
    return (uint32_t)(phys / PAGE_SIZE);
}

int arkm_rm_smp_admission_selftest(void) {
    if (get_core_id() != bsp_apic_id) return -1;
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = pid ? arkm_rm_generation_for_pid(pid) : 0U;
    if (!pid || !generation) return -1;
    uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
    int bsp_slot_i = smp_tss_slot_for_apic_id(bsp_apic_id);
    if (bsp_slot_i < 0 || bsp_slot_i >= 32) return -1;
    uint32_t expected = 0U;
    for (uint32_t slot = 0U; slot < 32U; ++slot)
        if (slot != (uint32_t)bsp_slot_i && (online & (1ULL << slot)))
            expected |= (1U << slot);
    if (!expected) return 1;
    __atomic_store_n(&arkm_rm_stress_pid, pid, __ATOMIC_RELAXED);
    __atomic_store_n(&arkm_rm_stress_generation, generation, __ATOMIC_RELAXED);
    __atomic_store_n(&arkm_rm_stress_ack_mask, 0U, __ATOMIC_RELEASE);
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        __atomic_store_n(&arkm_rm_stress_ops[slot], 0U, __ATOMIC_RELAXED);
        __atomic_store_n(&arkm_rm_stress_failures[slot], 0U, __ATOMIC_RELAXED);
    }
    uint32_t request = __atomic_add_fetch(&arkm_rm_stress_request, 1U, __ATOMIC_ACQ_REL);
    if (request == 0U)
        request = __atomic_add_fetch(&arkm_rm_stress_request, 1U, __ATOMIC_ACQ_REL);
    for (uint32_t slot = 0U; slot < 32U; ++slot)
        if (expected & (1U << slot)) apic_send_wakeup(local_apic_ids[slot]);

    uint32_t bsp_ops = 0U, failures = 0U;
    for (uint32_t n = 0U; n < 16U; ++n) {
        if (arkm_rm_reserve_identity(pid, generation, ARKM_RM_MEMORY, 1U)) {
            arkm_rm_commit_identity(pid, generation, ARKM_RM_MEMORY, 1U);
            arkm_rm_release_identity(pid, generation, ARKM_RM_MEMORY, 1U);
            bsp_ops++;
        } else failures++;
    }
    uint32_t spins = 0U;
    while ((__atomic_load_n(&arkm_rm_stress_ack_mask, __ATOMIC_ACQUIRE) & expected) != expected &&
           ++spins < 2000000U) __asm__ volatile("pause" ::: "memory");
    __atomic_store_n(&arkm_rm_stress_request, 0U, __ATOMIC_RELEASE);
    uint32_t ack = __atomic_load_n(&arkm_rm_stress_ack_mask, __ATOMIC_ACQUIRE);
    uint32_t operations = bsp_ops;
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        if ((expected & (1U << slot)) == 0U) continue;
        operations += __atomic_load_n(&arkm_rm_stress_ops[slot], __ATOMIC_RELAXED);
        failures += __atomic_load_n(&arkm_rm_stress_failures[slot], __ATOMIC_RELAXED);
    }
    arkm6_audit_record(ARKM6_EVT_PROCESS, 0x10F5U,
                       ((uint64_t)ack << 32) | expected,
                       ((uint64_t)operations << 32) | failures);
    return (ack & expected) == expected && failures == 0U &&
           operations == 16U + 8U * (uint32_t)__builtin_popcount(expected);
}

uint64_t arkm_x7_read_msr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

void arkm_x7_write_msr(uint32_t msr, uint64_t value) {
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);
    __asm__ volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(msr) : "memory");
}

int arkm_x7_ns_find_binding(uint64_t cr3) {
    for (uint32_t i=0;i<ARKM_X7_NS_BIND_MAX;i++)
        if (arkm_x7_ns_bindings[i].active && arkm_x7_ns_bindings[i].cr3 == cr3) return (int)i;
    return -1;
}

int arkm_x7_ns_bind_cr3(uint64_t cr3, uint32_t nsid) {
    arkm_x_namespace_t* ns=arkm_x7_ns_lookup(nsid);
    if(!ns || !ns->active || !cr3) return 0;
    uint64_t irq; arkm_lock_irqsave(&arkm_x7_ns_lock,&irq);
    int slot=arkm_x7_ns_find_binding(cr3);
    if(slot<0){
        for(uint32_t i=0;i<ARKM_X7_NS_BIND_MAX;i++) if(!arkm_x7_ns_bindings[i].active){slot=(int)i;break;}
    }
    if(slot<0){arkm_unlock_irqrestore(&arkm_x7_ns_lock,irq);return 0;}
    arkm_x7_ns_bindings[slot].active=1;
    arkm_x7_ns_bindings[slot].namespace_id=(uint8_t)(nsid & 0xFFU);
    arkm_x7_ns_bindings[slot].net_isolated=(nsid==1U)?0U:1U;
    arkm_x7_ns_bindings[slot].cr3=cr3;
    arkm_x7_ns_bindings[slot].cpu_mask=ns->cpu_mask;
    arkm_unlock_irqrestore(&arkm_x7_ns_lock,irq);
    return 1;
}

void arkm_x7_ns_release_binding(uint64_t cr3) {
    if (!cr3) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_x7_ns_lock, &irq);
    for (uint32_t i = 0U; i < ARKM_X7_NS_BIND_MAX; ++i) {
        if (arkm_x7_ns_bindings[i].active && arkm_x7_ns_bindings[i].cr3 == cr3)
            memset(&arkm_x7_ns_bindings[i], 0, sizeof(arkm_x7_ns_bindings[i]));
    }
    arkm_unlock_irqrestore(&arkm_x7_ns_lock, irq);
}

int arkm_x7_find_pci(uint8_t class_code,uint8_t subclass,uint8_t prog_if,uint8_t* bus,uint8_t* slot,uint8_t* func,uint64_t* bar0) {
    for(uint16_t b=0;b<256U;b++) for(uint16_t sl=0;sl<32U;sl++){
        uint16_t vend=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0); if(vend==0xFFFFU) continue;
        uint16_t ht=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0x0E); uint16_t funcs=(ht&0x80U)?8U:1U;
        for(uint16_t f=0;f<funcs;f++){
            uint16_t v=pci_config_read_word((uint8_t)b,(uint8_t)sl,(uint8_t)f,0); if(v==0xFFFFU) continue;
            uint32_t cr=pci_config_read_dword((uint8_t)b,(uint8_t)sl,(uint8_t)f,0x08);
            if(((cr>>24)&0xFFU)!=class_code||((cr>>16)&0xFFU)!=subclass||((cr>>8)&0xFFU)!=prog_if)continue;
            uint8_t found_bus = (uint8_t)b;
            uint8_t found_slot = (uint8_t)sl;
            uint8_t found_func = (uint8_t)f;
            uint64_t found_bar = arkm_x_pci_bar64(found_bus, found_slot, found_func);
            if (bus) *bus = found_bus;
            if (slot) *slot = found_slot;
            if (func) *func = found_func;
            if (bar0) *bar0 = found_bar;
            return found_bar != 0ULL;
        }
    }
    return 0;
}

void arkm_cpu_set_active_cr3(uint64_t cr3) {
    int slot = smp_tss_slot_for_apic_id(get_core_id());
    if (slot < 0 || slot >= 32) return;
    __atomic_store_n(&arkm_cpu_active_cr3[(uint32_t)slot], cr3 & ~0xFFFULL,
                     __ATOMIC_RELEASE);
}

void arkm_ring3_oom_exit_c(void) {
    /* This runs only after the stop IPI has safely crossed Ring-3 -> Ring-0. */
    sys_exit(0x9EU);
    for (;;) __asm__ volatile("cli; hlt");
}

void arkm_x7_s3_ap_park_if_requested(void) {
    if (!__atomic_load_n(&arkm_x7_s3_requested, __ATOMIC_ACQUIRE)) return;
    uint32_t apic_id = get_core_id();
    if (apic_id == bsp_apic_id) return;
    int slot = smp_tss_slot_for_apic_id(apic_id);
    if (slot < 0 || slot >= 64) return;
    uint64_t bit = 1ULL << (uint32_t)slot;
    __atomic_fetch_or(&arkm_x7_s3_parked_mask, bit, __ATOMIC_ACQ_REL);
    __asm__ volatile("mfence" ::: "memory");
    while (__atomic_load_n(&arkm_x7_s3_requested, __ATOMIC_ACQUIRE))
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    __atomic_fetch_and(&arkm_x7_s3_parked_mask, ~bit, __ATOMIC_ACQ_REL);
}

int arkm_pat_configure_wc(void) {
    uint32_t eax = 1U, ebx, ecx = 0U, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(1U), "c"(0U) : "memory");
    (void)eax; (void)ebx; (void)ecx;
    if ((edx & (1U << 16)) == 0U) return 0; /* CPUID.1:EDX.PAT */

    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x277U));
    uint64_t pat = ((uint64_t)hi << 32) | lo;
    uint8_t entry4 = (uint8_t)(pat >> 32);
    /* Slot 4 is WB in the architectural default PAT. Only repurpose it when
     * it is still WB or already WC; do not overwrite a custom cache policy. */
    if (entry4 != 6U && entry4 != 1U) return 0;
    if (entry4 != 1U) {
        pat = (pat & ~(0xFFULL << 32)) | (1ULL << 32); /* PAT[4] = WC */
        __asm__ volatile("wbinvd" ::: "memory");
        lo = (uint32_t)pat;
        hi = (uint32_t)(pat >> 32);
        __asm__ volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(0x277U) : "memory");
        __asm__ volatile("wbinvd" ::: "memory");
        uint64_t cr3;
        __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
        __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
    }
    arkm_pat_wc_ready = 1U;
    return 1;
}

void ap_core3_loop(void) {
    arkm_process_cpu_idle_loop();
}

void arkm_report_ring3_fault(uint64_t vector,
                                    uint64_t error_code,
                                    const arkm_ring3_fault_snapshot_t* f) {
    char hex[20];

    qemu_serial_write("[RING3 FAULT] service exception captured\n");

    qemu_serial_write("[RING3 FAULT] VECTOR=");
    itoa_hex(vector, hex); qemu_serial_write(hex);
    qemu_serial_write(" ERROR=");
    itoa_hex(error_code, hex); qemu_serial_write(hex);
    qemu_serial_write("\n");

    qemu_serial_write("[RING3 FAULT] RIP=");
    itoa_hex(f->rip, hex); qemu_serial_write(hex);
    qemu_serial_write(" CS=");
    itoa_hex(f->cs, hex); qemu_serial_write(hex);
    qemu_serial_write(" RFLAGS=");
    itoa_hex(f->rflags, hex); qemu_serial_write(hex);
    qemu_serial_write("\n");

    qemu_serial_write("[RING3 FAULT] CR3=");
    itoa_hex(f->cr3, hex); qemu_serial_write(hex);
    qemu_serial_write(" CR2=");
    itoa_hex(f->cr2, hex); qemu_serial_write(hex);
    qemu_serial_write(" FRAME=");
    itoa_hex(f->frame_ptr, hex); qemu_serial_write(hex);
    qemu_serial_write("\n");

    if (f->from_ring3) {
        qemu_serial_write("[RING3 FAULT] USER_RSP=");
        itoa_hex(f->user_rsp, hex); qemu_serial_write(hex);
        qemu_serial_write(" SS=");
        itoa_hex(f->ss, hex); qemu_serial_write(hex);
        qemu_serial_write("\n");
    }
}

void arkm_panic_print_unlocked(uint32_t x, uint32_t y,
                                      const char *text, uint32_t rgb) {
    if (!text) return;
    for (size_t i = 0U; text[i] != '\0'; ++i) {
        uint64_t px = (uint64_t)x + (uint64_t)i * 16ULL;
        if (px + 15ULL >= screen_width) break;
        arkm_panic_draw_char_unlocked((uint32_t)px, y, text[i], rgb);
    }
}

void arkm_log_fatal_exception(uint64_t vector, uint64_t error_code,
                                     uint64_t current_cr3) {
    char hex[20];
    qemu_serial_write("[KERNEL-FAULT] fatal exception vector=");
    itoa_hex(vector, hex); qemu_serial_write(hex);
    qemu_serial_write(" error=");
    itoa_hex(error_code, hex); qemu_serial_write(hex);
    qemu_serial_write(" cr3=");
    itoa_hex(current_cr3, hex); qemu_serial_write(hex);
    if (vector == 14U) {
        uint64_t cr2;
        __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
        qemu_serial_write(" cr2=");
        itoa_hex(cr2, hex); qemu_serial_write(hex);
    }
    qemu_serial_write(" fault_count=");
    itoa_hex((uint64_t)fault_chain_counter, hex); qemu_serial_write(hex);
    qemu_serial_write("\n");
}
