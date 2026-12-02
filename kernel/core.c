#include "arkm/kernel.h"

volatile uint8_t arkm_x7_ready;

arkm_prod_state_t arkm_prod_state = {
    .magic = ARKM_PROD_MAGIC,
    .version = ARKM_PROD_VERSION,
    .boot_stage = ARKM_PROD_STAGE_BOOT
};

uint8_t aegis_smep_enabled = 0;

volatile uint64_t arkm_cpu_active_cr3[32];

volatile uint64_t arkm_oom_stop_cr3;

volatile uint32_t arkm_oom_stop_pid;

volatile uint32_t arkm_oom_stop_ack;

volatile uint32_t arkm_oom_stop_reason;

volatile uint32_t arkm_oom_request_pending;

volatile uint64_t arkm_oom_last_request_tick;

uint32_t timer_ticks = 0;

uint8_t arkm6_power_acpi_ready = 0;

uint8_t arkm6_swap_ready = 0;

uint64_t advanced_watchdog_last_tick = 0;

uint32_t advanced_watchdog_counter = 0;

uint32_t advanced_watchdog_failures = 0;

uint64_t advanced_features = ARKM_FEATURE_COW | ARKM_FEATURE_NUMA | ARKM_FEATURE_FUTEX |
                              ARKM_FEATURE_CAPS | ARKM_FEATURE_TRACE | ARKM_FEATURE_JOURNAL |
                              ARKM_FEATURE_HOTPLUG | ARKM_FEATURE_DMA | ARKM_FEATURE_RT |
                              ARKM_FEATURE_HUGEPAGE;

uint32_t arkm_x_tick_stamp = 0;

uint8_t arkm_x_initialized = 0;

volatile uint8_t arkm_x7_ready = 0;

uint32_t arkm_x7_dns_retry = 0;

__attribute__((naked)) void nvme_stub(void) {
    __asm__ volatile(
        "pushq %rax\n\t"
        "pushq %rbx\n\t"
        "pushq %rcx\n\t"
        "pushq %rdx\n\t"
        "pushq %rsi\n\t"
        "pushq %rdi\n\t"
        "pushq %rbp\n\t"
        "pushq %r8\n\t"
        "pushq %r9\n\t"
        "pushq %r10\n\t"
        "pushq %r11\n\t"
        "pushq %r12\n\t"
        "pushq %r13\n\t"
        "pushq %r14\n\t"
        "pushq %r15\n\t"
        "call nvme_msi_handler_c\n\t"
        "popq %r15\n\t"
        "popq %r14\n\t"
        "popq %r13\n\t"
        "popq %r12\n\t"
        "popq %r11\n\t"
        "popq %r10\n\t"
        "popq %r9\n\t"
        "popq %r8\n\t"
        "popq %rbp\n\t"
        "popq %rdi\n\t"
        "popq %rsi\n\t"
        "popq %rdx\n\t"
        "popq %rcx\n\t"
        "popq %rbx\n\t"
        "popq %rax\n\t"
        "iretq\n\t"
    );
}

__attribute__((naked)) void e1000_stub(void) {
    __asm__ volatile(
        "pushq %rax\n\t"
        "pushq %rbx\n\t"
        "pushq %rcx\n\t"
        "pushq %rdx\n\t"
        "pushq %rsi\n\t"
        "pushq %rdi\n\t"
        "pushq %rbp\n\t"
        "pushq %r8\n\t"
        "pushq %r9\n\t"
        "pushq %r10\n\t"
        "pushq %r11\n\t"
        "pushq %r12\n\t"
        "pushq %r13\n\t"
        "pushq %r14\n\t"
        "pushq %r15\n\t"
        "call e1000_irq_handler_c\n\t"
        "popq %r15\n\t"
        "popq %r14\n\t"
        "popq %r13\n\t"
        "popq %r12\n\t"
        "popq %r11\n\t"
        "popq %r10\n\t"
        "popq %r9\n\t"
        "popq %r8\n\t"
        "popq %rbp\n\t"
        "popq %rdi\n\t"
        "popq %rsi\n\t"
        "popq %rdx\n\t"
        "popq %rcx\n\t"
        "popq %rbx\n\t"
        "popq %rax\n\t"
        "iretq\n\t"
    );
}

int check_fast_path(const char* cmd) {
    if (cmd[0] == 'H' && cmd[1] == 'E' && cmd[2] == 'L' && cmd[3] == 'P') return 0;
    if (cmd[0] == 'I' && cmd[1] == 'N' && cmd[2] == 'F' && cmd[3] == 'O') return 1;
    if (cmd[0] == 'C' && cmd[1] == 'L' && cmd[2] == 'E' && cmd[3] == 'A' && cmd[4] == 'R') return 2;
    if (cmd[0] == 'R' && cmd[1] == 'A' && cmd[2] == 'M') return 3;
    if (cmd[0] == 'D' && cmd[1] == 'I' && cmd[2] == 'S' && cmd[3] == 'K') return 4;
    if (cmd[0] == 'S' && cmd[1] == 'A' && cmd[2] == 'V' && cmd[3] == 'E') return 5;
    if (cmd[0] == 'L' && cmd[1] == 'O' && cmd[2] == 'A' && cmd[3] == 'D') return 6;
    if (cmd[0] == 'T' && cmd[1] == 'A' && cmd[2] == 'S' && cmd[3] == 'K') return 7;
    if (cmd[0] == 'R' && cmd[1] == 'U' && cmd[2] == 'N') return 8;
    if (cmd[0] == 'L' && cmd[1] == 'S') return 9;
    if (cmd[0] == 'D' && cmd[1] == 'I' && cmd[2] == 'R') return 9;
    if (cmd[0] == 'P' && cmd[1] == 'S') return 10;
    if (cmd[0] == 'T' && cmd[1] == 'O' && cmd[2] == 'P') return 10;
    if (cmd[0] == 'K' && cmd[1] == 'E' && cmd[2] == 'R' && cmd[3] == 'N' && cmd[4] == 'E' && cmd[5] == 'L') return 11;
    if (cmd[0] == 'S' && cmd[1] == 'M' && cmd[2] == 'P') return 12;
    if (cmd[0] == 'E' && cmd[1] == '1' && cmd[2] == '0' && cmd[3] == '0' && cmd[4] == '0') return 13;
    if (cmd[0] == 'A' && cmd[1] == 'R' && cmd[2] == 'P') return 14;
    if (cmd[0] == 'P' && cmd[1] == 'I' && cmd[2] == 'N' && cmd[3] == 'G') return 15;
    if (cmd[0] == 'N' && cmd[1] == 'E' && cmd[2] == 'T') return 16;
    if (cmd[0] == 'S' && cmd[1] == 'T' && cmd[2] == 'A' && cmd[3] == 'T' && cmd[4] == 'U' && cmd[5] == 'S') return 17;
    if (cmd[0] == 'A' && cmd[1] == 'P' && cmd[2] == 'I' && cmd[3] == 'C') return 18;
    if (cmd[0] == 'A' && cmd[1] == 'M' && cmd[2] == 'P') return 19;
    if (cmd[0] == 'L' && cmd[1] == 'U' && cmd[2] == 'N' && cmd[3] == 'A') return 20;
    if (cmd[0] == 'P' && cmd[1] == 'R' && cmd[2] == 'O' && cmd[3] == 'D') return 21;
    return -1;
}

void stability_check_bug() {
    uint64_t current_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));

    /*
     * AP1 is a ring-0 kernel worker.  It must remain on the kernel page
     * table while running kernel code.  user_pml4 is reserved for the
     * sandbox/user address space and must never be installed here.
     */
    if (current_cr3 != (uint64_t)p4_table) {
        log_telemetry(6, current_cr3);
        __asm__ volatile("mov %0, %%cr3" : : "r"(p4_table) : "memory");
        arkm_cpu_set_active_cr3((uint64_t)p4_table);
    }
}

void microkanel_supervise_and_recover(uint32_t service_id) {
    if (service_id >= MAX_MICRO_SERVICES) return;
    uint64_t old_cr3 = 0ULL;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&arkm_service_graph_lock, &irq);
    if (service_id < (uint32_t)registered_services_count) {
        micro_service_slot_t* svc = &micro_registry[service_id];
        if (svc->active_status != 0 && svc->active_status != 3) {
            old_cr3 = svc->cr3;
            svc->retired_cr3 = svc->cr3;
            svc->cr3 = 0U;
            svc->rsp = 0U;
            svc->entry = 0U;
            svc->last_fault_reason = ARKM_RM_EXIT_FAULT;
        }
    }
    arkm_unlock_irqrestore(&arkm_service_graph_lock, irq);
    if (old_cr3 != 0ULL) {
        arkm_service_note_crash(&micro_registry[service_id], timer_ticks);
        __atomic_fetch_add(&arkm_prod_state.recovery_actions, 1U, __ATOMIC_RELAXED);
    }
}

__attribute__((noinline))
int arkm_capture_ring3_fault(uint64_t vector,
                                    uint64_t error_code,
                                    arkm_ring3_fault_snapshot_t* out) {
    if (!out) return 0;

    /*
     * This helper has its own compiler frame.  The exception-frame metadata
     * belongs to exception_handler's caller frame, so walk exactly one frame
     * back before reading ALIGN_CALL_FRAME's saved post-GPR RSP.  Reading
     * rbp+24 from this helper's own frame was the reason the previous catcher
     * silently produced no visible Ring-3 diagnostic.
     */
    uint8_t* helper_rbp = (uint8_t*)__builtin_frame_address(0);
    if (!helper_rbp) return 0;

    uint8_t* handler_rbp = *(uint8_t**)helper_rbp;
    if (!handler_rbp) return 0;

    uint64_t saved_gpr_rsp = *(uint64_t*)(handler_rbp + 24U);
    if (!saved_gpr_rsp) return 0;

    int has_error_code =
        (vector == 8U)  ||
        (vector == 10U) ||
        (vector == 11U) ||
        (vector == 12U) ||
        (vector == 13U) ||
        (vector == 14U) ||
        (vector == 17U) ||
        (vector == 21U) ||
        (vector == 29U) ||
        (vector == 30U);

    uint64_t* frame = (uint64_t*)saved_gpr_rsp;
    uint32_t base = has_error_code ? 1U : 0U;

    out->rip = frame[base + 0U];
    out->cs = frame[base + 1U];
    out->rflags = frame[base + 2U];
    out->user_rsp = 0;
    out->ss = 0;
    out->cr2 = 0;
    out->cr3 = 0;
    out->frame_ptr = (uint64_t)(uintptr_t)saved_gpr_rsp;
    out->from_ring3 = (uint8_t)((out->cs & 0x3U) == 0x3U);

    if (out->from_ring3) {
        out->user_rsp = frame[base + 3U];
        out->ss = frame[base + 4U];
    }

    __asm__ volatile("mov %%cr3, %0" : "=r"(out->cr3));
    if (vector == 14U) {
        __asm__ volatile("mov %%cr2, %0" : "=r"(out->cr2));
    }

    (void)error_code;
    return out->from_ring3;
}

void advanced_watchdog_tick(void) {
    if (timer_ticks == advanced_watchdog_last_tick) return;
    advanced_watchdog_last_tick = timer_ticks;
    advanced_watchdog_counter++;
    if (advanced_watchdog_counter > 1000000U) advanced_watchdog_counter = 0;
    if (system_panicked) advanced_watchdog_failures++;
}

int arkm_prod_validate_invariants(void) {
    int ok = 1;

    if (arkm_prod_state.magic != ARKM_PROD_MAGIC || arkm_prod_state.version != ARKM_PROD_VERSION) ok = 0;

    if (smp_runtime_ready && smp_online_count != total_cpu_cores) {
        arkm_prod_state.stale_cpu_owners++;
        ok = 0;
    }

    if (amp_foundation.foundation_ready) {
        if (amp_foundation.online_cpus != smp_online_count) ok = 0;
        for (uint32_t i = 0; i < MAX_TASKS; i++) {
            if (task_queue[i].state != TASK_RUNNING) continue;
            uint32_t owner = advanced_sched_meta[i].cpu_owner;
            if (owner >= 32U && owner != 0xFFFFFFFFU) {
                arkm_prod_state.stale_cpu_owners++;
                ok = 0;
                continue;
            }
            if (owner != 0xFFFFFFFFU && owner >= total_cpu_cores) {
                arkm_prod_state.stale_cpu_owners++;
                ok = 0;
            }
        }

        /* Detect a task appearing on more than one per-CPU queue. */
        for (uint32_t task = 0; task < MAX_TASKS; task++) {
            uint32_t occurrences = 0;
            for (uint32_t cpu = 0; cpu < 32U; cpu++) {
                if (amp_runqueues[cpu].task_mask & (1U << task)) occurrences++;
            }
            if (occurrences > 1U) {
                arkm_prod_state.scheduler_collisions++;
                ok = 0;
            }
        }
    }

    if (arkm_resource_ready) {
        uint64_t irq;
        arkm_lock_irqsave(&arkm_resource_lock, &irq);
        for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; ++i) {
            arkm_resource_account_t* a = &arkm_resource_accounts[i];
            if (a->version != ARKM_RM_VERSION || a->state == 0U) continue;
            if (!a->pid || !a->cr3 || !a->generation ||
                a->memory_current > a->memory_limit ||
                a->memory_reserved > a->memory_limit - a->memory_current ||
                a->open_handles > a->open_handles_limit ||
                a->ipc_channels > a->ipc_channels_limit ||
                a->dma_buffers > a->dma_buffers_limit ||
                a->open_sockets > a->open_sockets_limit ||
                a->cpu_priority_class > ARKM_RM_PRIORITY_CRITICAL ||
                a->release_errors != 0U) {
                a->fault_count++;
                ok = 0;
            }
        }
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    }

    if (luna_fs_ready) {
        if (luna_superblock.checksum != luna_super_checksum(&luna_superblock)) {
            arkm_prod_state.luna_metadata_errors++;
            ok = 0;
        }
        for (uint32_t i = 0; i < LUNA_MAX_INODES; i++) {
            if (luna_inodes[i].valid && luna_inodes[i].checksum != luna_inode_checksum(&luna_inodes[i])) {
                arkm_prod_state.luna_metadata_errors++;
                ok = 0;
                break;
            }
        }
    }

    if (!ok) {
        arkm_prod_state.invariant_failures++;
        log_telemetry(9, 0x41524B4D49564E54ULL);
    }
    return ok;
}

void arkm_prod_init(void) {
    arkm_prod_state.boot_stage = ARKM_PROD_STAGE_RUNTIME;
    arkm_prod_state.last_progress_tick = timer_ticks;
}

void arkm_prod_tick(void) {
    if (timer_ticks == arkm_prod_state.last_progress_tick) return;
    arkm_prod_state.last_progress_tick = timer_ticks;
    arkm_prod_state.watchdog_ticks++;

    if ((timer_ticks & 0xFFU) == 0U) {
        if (amp_foundation.foundation_ready) amp_rebalance_tasks();
        arkm_prod_validate_invariants();
    }

    /* If the kernel enters a sustained pressure state, aggressively flush
     * this CPU's PMM cache before declaring memory unavailable. */
    if ((timer_ticks & 0x7FU) == 0U && advanced_pressure_level >= 2U)
        pmm_cache_flush_slot(pmm_cache_slot());
}

void arkm_prod_report(void) {
    char n[20];
    print_string(cursor_x, cursor_y, "ARKM PRODUCTION STATE:", 0, 255, 255);
    shell_newline();
    itoa_dec(arkm_prod_state.boot_stage, n);
    shell_dashboard_print_label_value("STAGE: ", n, 255, 200, 0, 255, 255, 255);
    shell_newline();
    itoa_dec(arkm_prod_state.invariant_failures, n);
    shell_dashboard_print_label_value("INVARIANT FAILURES: ", n, 255, 255, 0, 255, 255, 255);
    shell_newline();
    itoa_dec(arkm_prod_state.double_free_errors, n);
    shell_dashboard_print_label_value("DOUBLE-FREE ERRORS: ", n, 255, 200, 0, 255, 255, 255);
    shell_newline();
    itoa_dec(arkm_prod_state.invalid_pointer_errors, n);
    shell_dashboard_print_label_value("INVALID POINTER REJECTS: ", n, 255, 200, 0, 255, 255, 255);
    shell_newline();
    itoa_dec(arkm_prod_state.scheduler_collisions, n);
    shell_dashboard_print_label_value("SCHEDULER COLLISIONS: ", n, 255, 200, 0, 255, 255, 255);
    shell_newline();
    itoa_dec(arkm_prod_state.aegis_rejections, n);
    shell_dashboard_print_label_value("AEGIS REJECTIONS: ", n, 255, 200, 0, 255, 255, 255);
    shell_newline();
    itoa_hex(arkm_prod_state.security_features, n);
    shell_dashboard_print_label_value("SECURITY FEATURES: ", n, 0, 255, 0, 255, 255, 255);
    shell_newline();
}

int arkm_production_self_test(void) {
    int ok = 1;

    /* PMM ownership lifecycle: allocate, verify alignment, and release. */
    void* a = pmm_alloc_page();
    if (!a || (((uint64_t)a) & (PAGE_SIZE - 1ULL)) != 0) ok = 0;
    if (a) pmm_free_page(a);

    uint32_t rm_pid = arkm6_current_pid_fast();
    if (!rm_pid || !arkm_rm_reserve(rm_pid, ARKM_RM_HANDLES, 1U)) {
        ok = 0;
    } else {
        arkm_rm_commit(rm_pid, ARKM_RM_HANDLES, 1U);
        arkm_rm_release(rm_pid, ARKM_RM_HANDLES, 1U);
    }

    if (luna_fs_ready && !luna_validate_metadata()) ok = 0;
    if (!arkm_prod_validate_invariants()) ok = 0;

    if (aegis_smep_enabled || aegis_nxe_enabled) {
        /* At least one hardware enforcement primitive is active. */
    } else {
        ok = 0;
    }
    if (aegis_smap_supported && !aegis_smap_enabled) ok = 0;

    return ok;
}

void advanced_kernel_tick(void) {
    arkm_x_completion_tick();
    arkm6_tick();
    advanced_watchdog_tick();
    arkm_prod_tick();
    luna_service_tick();
    if ((timer_ticks & 0x3F) == 0) advanced_tcp_tick();
    if ((timer_ticks & 0xFF) == 0) {
        advanced_reclaim();
        advanced_driver_health_tick();
    }
}

void advanced_kernel_init(void) {
    for (uint32_t i = 0; i < ADV_PAGE_META_COUNT; i++) {
        advanced_page_meta[i].refcount = bitmap_test(i) ? 1 : 0;
        advanced_page_meta[i].numa_node = (uint16_t)(i % 4);
        advanced_page_meta[i].flags = 0;
        advanced_page_meta[i].last_used = timer_ticks;
    }
    for (uint32_t i = 0; i < MAX_TASKS; i++) {
        advanced_sched_meta[i].enabled = 1;
        advanced_sched_meta[i].priority = 32;
        advanced_sched_meta[i].timeslice = 4;
        advanced_sched_meta[i].budget = 4;
        advanced_sched_meta[i].runtime = 0;
        advanced_sched_meta[i].cpu_affinity = 0;
        advanced_sched_meta[i].deadline = 0;
        advanced_sched_meta[i].cpu_owner = (i < 2U) ? 0U : 0xFFFFFFFFU;
        advanced_sched_meta[i].amp_role =
            (i == 0U) ? AMP_ROLE_SYSTEM :
            ((i == 1U) ? AMP_ROLE_MONITOR : AMP_ROLE_GENERAL);
        advanced_sched_meta[i].amp_flags =
            ((uint32_t)i < 2U) ? AMP_TASK_FLAG_PINNED :
                       (AMP_TASK_FLAG_DIRECT_EXEC | AMP_TASK_FLAG_MIGRATABLE);
        advanced_sched_meta[i].amp_reserved = 0;
    }
    for (uint32_t i = 0; i < ADV_FUTEX_BUCKETS; i++) {
        advanced_futex_table[i].lock = 0;
        advanced_futex_table[i].key = 0;
        advanced_futex_table[i].wait_count = 0;
    }
    advanced_security_attach_process((uint64_t)app_context.cr3, app_context.uid, app_context.gid);
    advanced_trace(ADV_TRACE_BOOT, ARKM_ABI_VERSION_MAJOR, advanced_features);
}

__attribute__((unused)) int arkm6_vm_walk_pte(uint64_t* pml4, uint64_t virt, uint64_t** out_pte) {
    if (!pml4 || !out_pte) return 0;
    uint64_t pml4_idx = (virt >> 39) & 0x1FFULL;
    uint64_t pdp_idx = (virt >> 30) & 0x1FFULL;
    uint64_t pd_idx = (virt >> 21) & 0x1FFULL;
    uint64_t pt_idx = (virt >> 12) & 0x1FFULL;
    if (!(pml4[pml4_idx] & 1ULL)) return 0;
    uint64_t* pdp = (uint64_t*)(pml4[pml4_idx] & ~0xFFFULL);
    if (!(pdp[pdp_idx] & 1ULL)) return 0;
    uint64_t* pd = (uint64_t*)(pdp[pdp_idx] & ~0xFFFULL);
    if (!(pd[pd_idx] & 1ULL)) return 0;
    if (pd[pd_idx] & 0x80ULL) return 0;
    uint64_t* pt = (uint64_t*)(pd[pd_idx] & ~0xFFFULL);
    *out_pte = &pt[pt_idx];
    return 1;
}

__attribute__((unused)) int arkm6_vm_range_safe(uint64_t addr, uint64_t length) {
    if (!length || addr < 0x20000000ULL || addr >= 0x70000000ULL) return 0;
    if (addr + length < addr) return 0;
    if (addr + length > 0x70000000ULL) return 0;
    return 1;
}

__attribute__((unused)) uint64_t arkm6_vm_map(uint64_t addr, uint64_t length, uint32_t prot, uint32_t flags) {
    (void)flags;
    if (!arkm6_caps_allow(ARKM6_CAP_VM)) return (uint64_t)-1;
    if (!length || length > (8ULL * 1024ULL * 1024ULL)) return (uint64_t)-1;
    uint64_t pages = (length + PAGE_SIZE - 1ULL) / PAGE_SIZE;
    if (addr == 0) addr = 0x61000000ULL;
    addr &= ~(PAGE_SIZE - 1ULL);
    if (!arkm6_vm_range_safe(addr, pages * PAGE_SIZE)) return (uint64_t)-1;
    for (uint64_t i = 0; i < pages; i++) {
        uint64_t va = addr + i * PAGE_SIZE;
        if (app_vmm_user_page_mapped((uint64_t*)app_context.cr3, va)) return (uint64_t)-1;
        void* page = pmm_alloc_page();
        if (!page) return (uint64_t)-1;
        uint64_t pte_flags = 0x05ULL; /* present + user */
        if (prot & 0x2U) pte_flags |= 0x2ULL; /* writable */
        if (!(prot & 0x4U) && aegis_nxe_enabled) pte_flags |= (1ULL << 63); /* NX */
        vmm_map_page((uint64_t*)app_context.cr3, va, (uint64_t)page, pte_flags);
        memset(page, 0, PAGE_SIZE);
    }
    for (uint32_t i = 0; i < ARKM6_MAX_VM_AREAS; i++) {
        if (!arkm6_vm_areas[i].active) {
            arkm6_vm_areas[i].active = 1;
            arkm6_vm_areas[i].virt = addr;
            arkm6_vm_areas[i].length = pages * PAGE_SIZE;
            arkm6_vm_areas[i].pages = pages;
            arkm6_vm_areas[i].prot = prot;
            arkm6_vm_areas[i].flags = flags;
            arkm6_vm_areas[i].owner_pid = arkm6_current_process() ? arkm6_current_process()->pid : 1U;
            arkm6_process_t* p = arkm6_current_process();
            if (p) { p->vm_bytes += pages * PAGE_SIZE; if (p->vm_bytes > p->vm_peak) p->vm_peak = p->vm_bytes; }
            arkm6_audit_record(ARKM6_EVT_VM, 0x3001U, addr, pages);
            arkm6_event_push(ARKM6_EVT_VM, addr, pages);
            return addr;
        }
    }
    return (uint64_t)-1;
}

__attribute__((unused)) uint64_t arkm6_vm_unmap(uint64_t addr, uint64_t length) {
    if (!arkm6_caps_allow(ARKM6_CAP_VM)) return (uint64_t)-1;
    if (!arkm6_vm_range_safe(addr, length)) return (uint64_t)-1;
    uint64_t start = addr & ~(PAGE_SIZE - 1ULL);
    uint64_t end = (addr + length + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    for (uint64_t va = start; va < end; va += PAGE_SIZE) {
        uint64_t* pte = NULL;
        if (!arkm6_vm_walk_pte((uint64_t*)app_context.cr3, va, &pte)) continue;
        uint64_t old = *pte;
        if (!(old & 1ULL)) continue;
        void* phys = (void*)(old & 0x000FFFFFFFFFF000ULL);
        *pte = 0;
        __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
        pmm_free_page(phys);
    }
    for (uint32_t i = 0; i < ARKM6_MAX_VM_AREAS; i++) {
        if (!arkm6_vm_areas[i].active) continue;
        if (arkm6_vm_areas[i].virt == start) {
            arkm6_process_t* p = arkm6_current_process();
            if (p && p->vm_bytes >= arkm6_vm_areas[i].length) p->vm_bytes -= arkm6_vm_areas[i].length;
            memset(&arkm6_vm_areas[i], 0, sizeof(arkm6_vm_areas[i]));
            break;
        }
    }
    arkm6_audit_record(ARKM6_EVT_VM, 0x3002U, addr, length);
    return 0;
}

__attribute__((unused)) uint64_t arkm6_vm_protect(uint64_t addr, uint64_t length, uint32_t prot) {
    if (!arkm6_caps_allow(ARKM6_CAP_VM)) return (uint64_t)-1;
    if (!arkm6_vm_range_safe(addr, length)) return (uint64_t)-1;
    /* Aegis enforces W^X. */
    if ((prot & 0x2U) && (prot & 0x4U)) return (uint64_t)-1;
    uint64_t start = addr & ~(PAGE_SIZE - 1ULL);
    uint64_t end = (addr + length + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    for (uint64_t va = start; va < end; va += PAGE_SIZE) {
        uint64_t* pte = NULL;
        if (!arkm6_vm_walk_pte((uint64_t*)app_context.cr3, va, &pte)) return (uint64_t)-1;
        uint64_t x = *pte;
        if (!(x & 1ULL)) return (uint64_t)-1;
        x &= ~0x8000000000000002ULL;
        x |= 0x4ULL; /* keep mapping user-accessible */
        if (prot & 0x2U) x |= 0x2ULL;
        if (!(prot & 0x4U) && aegis_nxe_enabled) x |= (1ULL << 63);
        *pte = x;
        __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
    }
    arkm6_audit_record(ARKM6_EVT_VM, 0x3003U, addr, prot);
    return 0;
}

void arkm_x_report(void) {
    arkm6_luna_shell_line("ARKM MEMORY TOPOLOGY: ",arkm_x_memnode_count?"ONLINE":"OFFLINE");
    arkm_x_write_dec_line("ARKM TOPOLOGY NODES: ",arkm_x_memnode_count);
    arkm_x_write_dec_line("ARKM HUGE AREAS: ",ARKM_X_HUGE_AREAS);
    arkm_x_write_dec_line("ARKM SWAP SLOTS: ",ARKM_X_SWAP_SLOTS);
    arkm6_luna_shell_line("ARKM USB HOST: ",arkm_xusb.ready?"READY":"OFFLINE");
    arkm6_luna_shell_line("ARKM AUDIO: ",arkm_x7_audio_status_name());
    arkm6_luna_shell_line("ARKM IPv6: ",arkm_xnet.enabled?"READY":"OFFLINE");
    arkm6_luna_shell_line("ARKM DHCP: ",arkm_xnet.dhcp_bound?"BOUND":"DISCOVERABLE");
    arkm6_luna_shell_line("ARKM DNS: ",arkm_xnet.dns_ready?"READY":"STAGED");
    arkm6_luna_shell_line("ARKM VIRT: ",arkm_xvirt_status_name());
    arkm6_luna_shell_line("ARKM POWER: ",arkm_xpower.present?"ACPI READY":"NO FADT");
    arkm_x_write_dec_line("ARKM HID KEY EVENTS: ",arkm_x_hid_key_events);
    arkm_x_write_dec_line("ARKM HID MOUSE EVENTS: ",arkm_x_hid_mouse_events);
}

void arkm_x_init(void) {
    if(arkm_x_initialized)return;
    arkm_x_mem_init();
    arkm_xns_init();
    arkm_xnet6_init();
    arkm_xvirt_probe();
    arkm_xpower_probe();
    /* Identify the first usable USB host and audio controller without
     * touching unrelated PCI devices. */
    for(uint16_t bus=0;bus<256U&&!arkm_xusb.ready;bus++)for(uint16_t slot=0;slot<32U&&!arkm_xusb.ready;slot++){
        uint16_t vendor=pci_config_read_word((uint8_t)bus,(uint8_t)slot,0,0x00);if(vendor==0xFFFFU)continue;
        for(uint16_t func=0;func<8U&&!arkm_xusb.ready;func++){
            uint16_t v=pci_config_read_word((uint8_t)bus,(uint8_t)slot,(uint8_t)func,0x00);if(v==0xFFFFU)continue;
            uint32_t cr=pci_config_read_dword((uint8_t)bus,(uint8_t)slot,(uint8_t)func,0x08);uint8_t cc=(uint8_t)(cr>>24),sc=(uint8_t)(cr>>16),pi=(uint8_t)(cr>>8);uint64_t bar=arkm_x_pci_bar64((uint8_t)bus,(uint8_t)slot,(uint8_t)func);
            /* Part-1 USB/HDA are owned by ARKM-X7 below. Keep the generic
             * discovery pass read-only so two independent controller
             * initializers cannot reset the same QEMU device. */
            (void)cc; (void)sc; (void)pi; (void)bar;
        }
    }
    arkm6_swap_ready = (arkm_x8_swap_backend != ARKM_X8_SWAP_BACKEND_NONE) ? 1U:0U;
    arkm6_power_acpi_ready = arkm_xpower.present ? 1U:0U;
    arkm_x_initialized=1;
    arkm6_event_push(ARKM6_EVT_GENERIC,0x58524D49U,((uint64_t)arkm_xusb.ready<<32)|arkm_xaudio.ready);
}

void arkm_x_tick(void) {
    if(!arkm_x_initialized || timer_ticks==arkm_x_tick_stamp) return;
    arkm_x_tick_stamp=timer_ticks;
    if((timer_ticks&0x3FU)==0)arkm_xdriver_hotplug_poll();
    if((timer_ticks&0x7FU)==0){arkm_x_mem_refresh();arkm_xusb_poll();}
}

void arkm_x_completion_init(void) {
    /* Dependency: the allocator, VMM, security policy, SMP/AMP topology, and
     * scheduler must exist before X7 can attach VM/device state to them. */
    if (!arkm_init_has(ARKM_INIT_PMM | ARKM_INIT_VMM | ARKM_INIT_SECURITY | ARKM_INIT_SCHED)) {
        arkm_init_fail(ARKM_INIT_X7);
        return;
    }
    /* Bring up the legacy services first; X7 consumes their storage/network state. */
    if (!arkm_x_initialized) arkm_x_init();
    arkm_x7_init();
    if (arkm_x7_ready) arkm_init_mark(ARKM_INIT_X7);
    else arkm_init_fail(ARKM_INIT_X7);
    if (e1000_mmio_base) arkm_x7_dhcp_start();
}

void arkm_x_completion_tick(void) {
    arkm_x_completion_init();
    if (!arkm_init_has(ARKM_INIT_X7)) return;
    arkm_x_tick();
    arkm_x7_tick();
}

void arkm_resource_manager_worker(void) {
    static uint64_t last_dirty_retry_tick = 0ULL;
    if (timer_ticks - last_dirty_retry_tick >= 18ULL) {
        last_dirty_retry_tick = timer_ticks;
        (void)advanced_cache_retry_dirty(2U);
    }
    /* Reap one exited address space per pass. A root is never freed while any
     * online CPU advertises that CR3 as its current address space. */
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        uint32_t pid = 0U;
        uint64_t cr3 = 0U;
        uint64_t irq;
        arkm_lock_irqsave(&arkm6_process_lock, &irq);
        arkm6_process_t* p = &arkm6_processes[i];
        if (p->state != ARKM6_PROC_FREE && p->address_space_owned &&
            p->reap_pending && !p->reaping &&
            p->lifecycle == ARKM6_LIFE_EXITED && p->cr3 != 0U) {
            p->reaping = 1U;
            pid = p->pid;
            cr3 = p->cr3;
        }
        arkm_unlock_irqrestore(&arkm6_process_lock, irq);
        if (!pid || !cr3) continue;

        uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
        int resident = 0;
        for (uint32_t slot = 0U; slot < 32U; ++slot) {
            if ((online & (1ULL << slot)) == 0ULL) continue;
            if (__atomic_load_n(&arkm_cpu_active_cr3[slot], __ATOMIC_ACQUIRE) ==
                (cr3 & ~0xFFFULL)) { resident = 1; break; }
        }
        if (resident || !arkm_tlb_shootdown_cr3(cr3, UINT64_MAX) ||
            !arkm_address_space_destroy(cr3, pid)) {
            arkm_lock_irqsave(&arkm6_process_lock, &irq);
            p = &arkm6_processes[i];
            if (p->pid == pid && p->cr3 == cr3) p->reaping = 0U;
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
            return;
        }

        uint8_t release_kernel_child_slot = 0U;
        arkm_lock_irqsave(&arkm6_process_lock, &irq);
        p = &arkm6_processes[i];
        if (p->pid == pid && p->cr3 == cr3 && p->lifecycle == ARKM6_LIFE_EXITED) {
            p->address_space_owned = 0U;
            p->reap_pending = 0U;
            p->reaping = 0U;
            p->state = ARKM6_PROC_EXITED; /* waitpid consumes ordinary child zombies */
            if (arkm6_lifecycle_transition_locked(p, ARKM6_LIFE_REAPED) &&
                p->ppid == 1U) {
                /* Services launched by kernel PID 1 have no userspace parent
                 * that can waitpid them. Reparent any surviving descendants
                 * to PID 1 before recycling this fully reaped slot. */
                for (uint32_t child = 0U; child < ARKM6_MAX_PROCESSES; ++child) {
                    if (arkm6_processes[child].state != ARKM6_PROC_FREE &&
                        arkm6_processes[child].ppid == pid)
                        arkm6_processes[child].ppid = 1U;
                }
                memset(p, 0, sizeof(*p));
                release_kernel_child_slot = 1U;
            }
        }
        arkm_unlock_irqrestore(&arkm6_process_lock, irq);
        if (release_kernel_child_slot) arkm_x7_ns_release_binding(cr3);
        advanced_trace(0x6F1U, pid, cr3);
        return;
    }

    if (__atomic_load_n(&arkm_oom_inflight, __ATOMIC_ACQUIRE)) {
        uint64_t stop_cr3 = __atomic_load_n(&arkm_oom_stop_cr3, __ATOMIC_ACQUIRE);
        int still_active = 0;
        uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
        for (uint32_t slot = 0U; slot < 32U; ++slot) {
            if ((online & (1ULL << slot)) == 0ULL) continue;
            if (stop_cr3 && __atomic_load_n(&arkm_cpu_active_cr3[slot], __ATOMIC_ACQUIRE) ==
                            (stop_cr3 & ~0xFFFULL)) still_active = 1;
        }
        if (!still_active) {
            __atomic_store_n(&arkm_oom_inflight, 0U, __ATOMIC_RELEASE);
            __atomic_store_n(&arkm_oom_stop_cr3, 0ULL, __ATOMIC_RELEASE);
            __atomic_store_n(&arkm_oom_stop_pid, 0U, __ATOMIC_RELEASE);
            __atomic_store_n(&arkm_oom_stop_ack, 0U, __ATOMIC_RELEASE);
            __atomic_store_n(&arkm_oom_stop_reason, ARKM_STOP_REASON_NONE, __ATOMIC_RELEASE);
        } else if (timer_ticks - __atomic_load_n(&arkm_oom_last_request_tick,
                                                  __ATOMIC_RELAXED) >= 18U) {
            uint32_t sent = 0U;
            for (uint32_t slot = 0U; slot < total_cpu_cores && slot < 32U; ++slot) {
                if ((online & (1ULL << slot)) == 0ULL ||
                    __atomic_load_n(&arkm_cpu_active_cr3[slot], __ATOMIC_ACQUIRE) !=
                    (stop_cr3 & ~0xFFFULL)) continue;
                if (arkm_apic_send_fixed_ipi(local_apic_ids[slot],
                                             (uint8_t)ARKM_PROCESS_STOP_VECTOR)) sent++;
            }
            if (sent) __atomic_store_n(&arkm_oom_last_request_tick, timer_ticks,
                                       __ATOMIC_RELEASE);
        }
        return;
    }

    if (!__atomic_exchange_n(&arkm_oom_request_pending, 0U, __ATOMIC_ACQ_REL))
        return;

    /* First reclaim clean PMM/cache pages. Dirty sector after-images are
     * retried by the BSP writeback worker through the storage serialization
     * path; LUNA journal sectors remain journal-owned. */
    (void)advanced_reclaim();

    /* Reclaim bounded anonymous pages from every process that is not resident
     * on any CPU. The per-address-space swap records retain CR3/PID ownership. */
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES &&
         !check_memory_guardrail(1U); ++i) {
        uint32_t pid = 0U;
        uint64_t cr3 = 0ULL;
        uint64_t irq = 0ULL;
        arkm_lock_irqsave(&arkm6_process_lock, &irq);
        arkm6_process_t* process = &arkm6_processes[i];
        if (process->state != ARKM6_PROC_FREE && process->address_space_owned &&
            process->scheduler_ready && !process->oom_protected &&
            process->lifecycle != ARKM6_LIFE_STOPPING &&
            process->lifecycle != ARKM6_LIFE_EXITED &&
            process->lifecycle != ARKM6_LIFE_REAPED) {
            pid = process->pid;
            cr3 = process->cr3;
        }
        arkm_unlock_irqrestore(&arkm6_process_lock, irq);
        if (!pid || !cr3 || arkm_cr3_active_on_any_cpu(cr3)) continue;
        for (uint32_t pass = 0U; pass < 2U && !check_memory_guardrail(1U); ++pass) {
            if (!arkm_xswap_reclaim_for_process(cr3, pid)) break;
        }
        for (uint32_t pass = 0U; pass < 2U && !check_memory_guardrail(1U); ++pass) {
            if (!arkm_x7_reclaim_for_process(cr3, pid)) break;
        }
    }
    (void)pmm_cache_flush_all();
    if (check_memory_guardrail(1U)) return;

    /* Select a genuine, owned Ring-3 address space across the complete process
     * table. Prefer large resident consumers at lower scheduling priority. */
    uint32_t victim_pid = 0U;
    uint64_t victim_cr3 = 0U;
    uint64_t victim_pages = 0U;
    uint64_t victim_score = 0U;
    uint32_t victim_generation = 0U;
    uint64_t proc_irq;
    arkm_lock_irqsave(&arkm6_process_lock, &proc_irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        arkm6_process_t* p = &arkm6_processes[i];
        if (p->state == ARKM6_PROC_FREE || !p->address_space_owned ||
            !p->scheduler_ready || p->oom_protected || p->cleanup_started ||
            p->lifecycle == ARKM6_LIFE_STOPPING ||
            p->lifecycle == ARKM6_LIFE_EXITED ||
            p->lifecycle == ARKM6_LIFE_REAPED || !p->cr3) continue;
        uint64_t pages = arkm_address_space_resident_pages(p->cr3);
        uint64_t priority = (uint64_t)p->scheduler_priority + 1ULL;
        uint64_t score = (pages * 256ULL) / priority;
        if (!victim_pid || score > victim_score) {
            victim_pid = p->pid;
            victim_cr3 = p->cr3;
            victim_pages = pages;
            victim_score = score;
            victim_generation = p->identity_generation;
        }
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, proc_irq);

    if (!victim_pid || !victim_cr3 || !victim_generation) {
        /* No safe runnable user victim: leave the request pending for the
         * next pressure pass instead of terminating the kernel or a service
         * whose address space is not represented by the active app context. */
        __atomic_store_n(&arkm_oom_request_pending, 1U, __ATOMIC_RELEASE);
        __atomic_store_n(&arkm_oom_last_request_tick, timer_ticks, __ATOMIC_RELAXED);
        return;
    }

    uint32_t target_mask = 0U;
    uint64_t online_mask_now = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        if ((online_mask_now & (1ULL << slot)) != 0ULL &&
            __atomic_load_n(&arkm_cpu_active_cr3[slot], __ATOMIC_ACQUIRE) ==
            (victim_cr3 & ~0xFFFULL)) target_mask |= (1U << slot);
    }
    if (!target_mask) {
        arkm6_process_t* victim = arkm6_find_process(victim_pid);
        if (!victim || victim->cpu_owner != ARKM6_CPU_NONE) {
            __atomic_store_n(&arkm_oom_request_pending, 1U, __ATOMIC_RELEASE);
            __atomic_store_n(&arkm_oom_last_request_tick, timer_ticks, __ATOMIC_RELAXED);
            return;
        }
        /* A READY/BLOCKED process is already quiescent. Retire it directly;
         * the ordinary deferred reaper still performs TLB and page ownership
         * checks before freeing its address space. */
        int victim_service_id = -1;
        uint64_t service_irq = 0ULL;
        arkm_lock_irqsave(&arkm_service_graph_lock, &service_irq);
        for (uint32_t si = 0U; si < (uint32_t)registered_services_count; ++si) {
            micro_service_slot_t* svc = &micro_registry[si];
            if (svc->active_status == 1 && svc->cr3 == victim_cr3) {
                svc->retired_cr3 = victim_cr3;
                svc->cr3 = svc->rsp = svc->entry = 0ULL;
                svc->last_fault_reason = ARKM_RM_EXIT_OOM;
                victim_service_id = (int)si;
                break;
            }
        }
        arkm_unlock_irqrestore(&arkm_service_graph_lock, service_irq);
        if (victim_service_id >= 0)
            arkm_service_note_crash(&micro_registry[(uint32_t)victim_service_id], timer_ticks);
        (void)arkm6_exit_process_identity(victim_pid, victim_cr3,
                                          0x9EU, ARKM_RM_EXIT_OOM);
        return;
    }

    __atomic_store_n(&arkm_oom_stop_reason, ARKM_STOP_REASON_OOM, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_oom_stop_pid, victim_pid, __ATOMIC_RELAXED);
    __atomic_store_n(&arkm_oom_stop_cr3, victim_cr3 & ~0xFFFULL, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_oom_stop_ack, 0U, __ATOMIC_RELEASE);
    uint32_t sent = 0U;
    for (uint32_t slot = 0U; slot < total_cpu_cores && slot < 32U; ++slot) {
        if ((target_mask & (1U << slot)) == 0U) continue;
        if (arkm_apic_send_fixed_ipi(local_apic_ids[slot],
                                     (uint8_t)ARKM_PROCESS_STOP_VECTOR)) sent++;
    }
    if (!sent) {
        __atomic_store_n(&arkm_oom_stop_cr3, 0ULL, __ATOMIC_RELEASE);
        __atomic_store_n(&arkm_oom_stop_pid, 0U, __ATOMIC_RELEASE);
        __atomic_store_n(&arkm_oom_stop_reason, ARKM_STOP_REASON_NONE, __ATOMIC_RELEASE);
        __atomic_store_n(&arkm_oom_request_pending, 1U, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&arkm_oom_last_request_tick, timer_ticks, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_oom_inflight, 1U, __ATOMIC_RELEASE);
    advanced_trace(0x6F2U, victim_pid, (victim_score << 32) ^ victim_pages);
}

void arkm_x7_init(void){
    if(arkm_x7_ready)return;
    arkm_x_mem_init();
    arkm_xns_init();
    arkm_xnet6_init();
    if(!arkm_xnet.gateway)arkm_xnet.gateway=ARKM_X_GATEWAY_V4;
    if(!arkm_xnet.dns_server)arkm_xnet.dns_server=ARKM_X_DEFAULT_DNS_V4;
    arkm_xnet.dns_ready=1;
    arkm_x7_ipv6_make_linklocal();
    /* IPv6 addresses/routes are learned from validated Router Advertisements.
     * The synthetic ULA profile is only enabled by an explicit shell command. */
    arkm_x7_power_probe_deep();
    arkm_xvirt_probe();
    memset(arkm_x7_ns_bindings,0,sizeof(arkm_x7_ns_bindings));
    arkm_x7_ns_bind_cr3((uint64_t)app_context.cr3,1U);
    arkm_x8_swap_probe();
    arkm_x7_ready=1;
    if (arkm_x7_ipv6.active) arkm_x7_ipv6_rs();
    /* Activate the real device paths immediately.  Failed devices are retried
     * later without touching LAPIC/timer ownership. */
    (void)arkm_x7_xhci_enumerate();
    /*
     * HDA codec/stream initialization is deferred out of the boot path.
     * PCI discovery remains active; explicit AUDIO/Part-1 paths still call
     * arkm_x7_hda_configure() later. This keeps the proven boot path isolated
     * from controller MMIO/codec initialization.
     */
    if(e1000_mmio_base){ arkm_x7_dhcp_start(); }
}

void arkm_x7_tick(void){
    if(!arkm_x7_ready)return;
    arkm_x7_ipv6_maintain();
    if (arkm_x7_ipv6.active && !arkm_x7_ipv6_router_valid() &&
        arkm_x7_ipv6.rs_attempts < 3U &&
        (uint32_t)(timer_ticks - arkm_x7_ipv6.rs_last_tick) >= 400U)
        arkm_x7_ipv6_rs();
    if((timer_ticks&0xFFU)==0U && arkm_x8_swap_backend==ARKM_X8_SWAP_BACKEND_NONE) arkm_x8_swap_probe();
    /* Device enumeration/configuration is deliberately NOT performed from the
     * LAPIC timer path. xHCI/HDA probing contains bounded MMIO waits and must
     * run from boot/shell context so it cannot stall interrupt return. */
    if(arkm_x7_dhcp.active && timer_ticks>=arkm_x7_dhcp.next_retry_tick){
        if(arkm_x7_dhcp.state==ARKM_X7_DHCP_STATE_IDLE){arkm_x7_dhcp_start();}
        else if(arkm_x7_dhcp.state==ARKM_X7_DHCP_STATE_DISCOVER){arkm_xdhcp_send_discover();arkm_x7_dhcp.next_retry_tick=timer_ticks+ARKM_X7_DHCP_RETRY_TICKS;}
        else if(arkm_x7_dhcp.state==ARKM_X7_DHCP_STATE_REQUEST){arkm_x7_dhcp_send_request();}
        else if(arkm_x7_dhcp.state==ARKM_X7_DHCP_STATE_BOUND&&arkm_x7_dhcp.lease_seconds&&timer_ticks-arkm_x7_dhcp.lease_tick>(arkm_x7_dhcp.lease_seconds*100U)){arkm_x7_dhcp.state=ARKM_X7_DHCP_STATE_RENEW;arkm_x7_dhcp_send_request();}
    }
    if(arkm_xnet.dns_pending&&timer_ticks>=arkm_x7_dns_retry){arkm_x7_dns_retry=timer_ticks+ARKM_X7_DNS_RETRY_TICKS; (void)arkm_xdns_send((const char*)arkm_xnet.dns_name);}
    if(arkm_x7_usb.device_count&&(timer_ticks&0x1FU)==0U) arkm_x7_xhci_poll_hid();
}
