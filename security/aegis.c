#include "arkm/kernel.h"

uint8_t aegis_smap_supported = 0;

uint8_t aegis_smap_enabled = 0;

volatile uint32_t aegis_fault_score = 0;

volatile uint32_t aegis_security_events = 0;

advanced_security_proc_t advanced_security[ADV_MAX_SECURITY_PROCS];

spinlock_t advanced_security_lock = 0;

arkm_x_namespace_t arkm_x_namespaces[ARKM_X_NS_MAX];

spinlock_t arkm_x_ns_lock = 0;

uint32_t arkm_x_ns_next = 2;

int aegis_user_range_mapped(uint64_t ptr, size_t size) {
    if (ptr < KERNEL_SPACE_BOUNDARY) return 0;
    if (ptr >= AEGIS_USER_TOP) return 0;
    if (size == 0 || size > AEGIS_MAX_COPY) return 0;
    if (ptr + size < ptr) return 0;
    uint64_t end = ptr + size - 1;
    if (end >= AEGIS_USER_TOP) return 0;
    if (app_context.cr3 == 0) return 0;

    uint64_t first = ptr & ~0xFFFULL;
    uint64_t last = end & ~0xFFFULL;
    for (uint64_t page = first;; page += PAGE_SIZE) {
        if (!app_vmm_user_page_mapped((uint64_t*)app_context.cr3, page)) return 0;
        if (page == last) break;
        if (page + PAGE_SIZE < page) return 0;
    }
    return 1;
}

int aegis_user_range_writable(uint64_t ptr, size_t size) {
    if (ptr < KERNEL_SPACE_BOUNDARY || ptr >= AEGIS_USER_TOP ||
        size == 0U || size > AEGIS_MAX_COPY || ptr + size < ptr)
        return 0;
    uint64_t end = ptr + (uint64_t)size - 1ULL;
    if (end >= AEGIS_USER_TOP || app_context.cr3 == 0U) return 0;
    uint64_t first = ptr & ~0xFFFULL;
    uint64_t last = end & ~0xFFFULL;
    uint64_t* pml4 = (uint64_t*)app_context.cr3;
    for (uint64_t page = first;; page += PAGE_SIZE) {
        if (!app_vmm_user_page_writable(pml4, page)) return 0;
        if (page == last) break;
        if (page + PAGE_SIZE < page) return 0;
    }
    return 1;
}

int validate_user_pointer(uint64_t ptr, size_t size) {
    if (!aegis_user_range_mapped(ptr, size)) {
        __atomic_fetch_add(&arkm_prod_state.invalid_pointer_errors, 1U, __ATOMIC_RELAXED);
        return 0;
    }
    return 1;
}

int validate_user_writable_pointer(uint64_t ptr, size_t size) {
    if (!aegis_user_range_writable(ptr, size)) {
        __atomic_fetch_add(&arkm_prod_state.invalid_pointer_errors, 1U, __ATOMIC_RELAXED);
        __atomic_fetch_add(&arkm_prod_state.aegis_rejections, 1U, __ATOMIC_RELAXED);
        return 0;
    }
    return 1;
}

int aegis_copy_from_user(void* dst, uint64_t src, size_t size) {
    /* A zero-length copy dereferences neither pointer; validate_user_pointer
     * rejects size 0, so handle it before validation. */
    if (size == 0U) return 1;
    if (!dst || !validate_user_pointer(src, size)) return 0;
    /* Keep the SMAP AC window limited to this validated copy. */
    if (__atomic_load_n(&aegis_smap_enabled, __ATOMIC_ACQUIRE))
        __asm__ volatile("stac" ::: "memory");
    memcpy(dst, (const void*)(uintptr_t)src, size);
    if (__atomic_load_n(&aegis_smap_enabled, __ATOMIC_RELAXED))
        __asm__ volatile("clac" ::: "memory");
    return 1;
}

int aegis_copy_to_user(uint64_t dst, const void* src, size_t size) {
    if (size == 0U) return 1;
    if (!src || !validate_user_writable_pointer(dst, size)) return 0;
    if (__atomic_load_n(&aegis_smap_enabled, __ATOMIC_ACQUIRE))
        __asm__ volatile("stac" ::: "memory");
    memcpy((void*)(uintptr_t)dst, src, size);
    if (__atomic_load_n(&aegis_smap_enabled, __ATOMIC_RELAXED))
        __asm__ volatile("clac" ::: "memory");
    return 1;
}

int aegis_copy_user_u32(uint64_t src, uint32_t* out) {
    return out && aegis_copy_from_user(out, src, sizeof(*out));
}

int aegis_copy_user_string(uint64_t src, char* dst, size_t dst_size) {
    if (!dst || dst_size < 2U || src == 0ULL) return 0;
    for (size_t i = 0U; i < dst_size; ++i) {
        char ch = 0;
        if ((uint64_t)i > UINT64_MAX - src) {
            dst[0] = '\0';
            return 0;
        }
        uint64_t user_address = src + (uint64_t)i;
        if (!aegis_copy_from_user(&ch, user_address, 1U)) {
            dst[0] = '\0';
            return 0;
        }
        dst[i] = ch;
        if (ch == '\0') return 1;
    }
    dst[dst_size - 1U] = '\0';
    return 0;
}

int aegis_currently_ring3(void) {
    /* C syscall handlers execute at CPL0 after the interrupt gate has
     * switched privilege. Determine caller identity from the protected
     * process CR3 and the AP-core user-entry state, not the handler's CS. */
    uint64_t cr3 = 0U;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    return app_context.valid == 2U && app_context.cr3 != 0U &&
           cr3 == (uint64_t)app_context.cr3;
}

int aegis_syscall_capability_ok(uint32_t sys_num) {
    if (!aegis_currently_ring3()) return 1;
    uint32_t required = 0;
    switch (sys_num) {
        case 5: case 6: case 24: case 25: required = (1U << 0); break;
        case 8: case 11: case 12: case 13: case 16: case 17: case 19: case 28: case 29: required = (1U << 1); break;
        case 1: case 18: required = (1U << 6); break;
        case 2: case 3: case 21: case 22: case 23: required = (1U << 2); break;
        case 4: case 20: required = (1U << 5); break;
        case 9: case 10: case 26: required = (1U << 3); break;
        case 15: required = (1U << 4); break;
        case 31: case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39: required = (1U << 2); break;
        case 40: case 41: case 42: case 43: required = (1U << 0); break;
        case 44: case 45: required = (1U << 5); break;
        case 46: case 47: case 48: case 49: case 50: case 51: case 52: required = 0; break;
        case 53: required = 0; break;
        case 54: case 55: required = ARKM6_CAP_SIGNAL; break;
        case 56: case 57: case 58: required = ARKM6_CAP_PIPE; break;
        case 59: required = ARKM6_CAP_VM; break;
        case 60: required = 0; break;
        case 61: required = ARKM6_CAP_DOMAIN; break;
        case 62: required = ARKM6_CAP_DEVICE; break;
        case 63: required = 0; break;
        case 64: required = ARKM6_CAP_PROCESS; break;
        case 65: required = ARKM6_CAP_TRACE; break;
        case 66: required = ARKM6_CAP_TRACE; break;
        case 67: required = ARKM6_CAP_FS; break;
        case 68: required = ARKM6_CAP_FS; break;
        case 69: required = ARKM6_CAP_FS; break;
        case 70: required = 0; break; /* Per-target ADMIN check is inside the API. */
        case 71: required = ARKM6_CAP_ADMIN; break; /* service dependency graph */
        default: required = 0; break;
    }
    if (required == 0) return 1;
    if (!advanced_capability_check(required)) {
        arkm_prod_state.aegis_rejections++;
        arkm_prod_state.syscall_denials++;
        return 0;
    }
    return 1;
}

int aegis_validate_extended(int sys_num, uint64_t param) {
    if (aegis_quarantine_ticks != 0 && sys_num != 7) return 0;
    if (sys_num <= 0 || sys_num >= MAX_SYSCALLS) return 0;
    if (!aegis_syscall_capability_ok((uint32_t)sys_num)) return 0;
    switch(sys_num) {
        case 1:
            if (param == 0 || param > 100) return 0;
            return check_memory_guardrail(param);
        case 2:
            if (ata_is_busy()) return 0;
            return validate_user_pointer(param, 512); /* disk write: kernel reads */
        case 3:
            if (ata_is_busy()) return 0;
            return validate_user_writable_pointer(param, 512); /* disk read: kernel writes */
        case 4:
            return validate_user_pointer(param, 32);
        case 5:
            return validate_user_pointer(param, sizeof(ipc_message_t)); /* send input */
        case 6:
            return validate_user_writable_pointer(param, sizeof(ipc_message_t)); /* receive output */
        case 7:
            return 1;
        case 8:
            return validate_user_pointer(param, sizeof(net_packet_t));
        case 9:
            return validate_user_pointer(param, sizeof(ui_rect_t));
        case 10:
            return validate_user_pointer(param, sizeof(ui_text_t));
        case 11: case 12: case 13: case 14: case 15: case 16:
            return 1;
        case 17:
            return validate_user_writable_pointer(param, 2048); /* recv output */
        case 18: case 19: case 22: case 23:
            return 1;
        case 20: case 21:
            return validate_user_pointer(param, 1U);
        case 24:
            return validate_user_pointer(param, sizeof(advanced_futex_args_t));
        case 25:
            return validate_user_pointer(param, sizeof(advanced_futex_args_t));
        case 26:
            return 1;
        case 27:
            return validate_user_pointer(param, sizeof(advanced_trace_read_args_t));
        case 28:
            return 1;
        case 29:
            return validate_user_pointer(param, sizeof(sys_recv_fd_args_t));
        case 30:
            return 1;

        /* LUNA native ABI */
        case 31: /* open */
            return validate_user_pointer(param, sizeof(luna_open_args_t));
        case 32: /* read */
        case 33: /* write */
            return validate_user_pointer(param, sizeof(luna_sys_io_args_t));
        case 34: /* close */
            return 1;
        case 35: /* create */
        case 36: /* mkdir */
        case 37: /* unlink */
            return validate_user_pointer(param, 1);
        case 38: /* list */
            return validate_user_pointer(param, sizeof(luna_list_args_t));
        case 39: /* stat */
            return validate_user_pointer(param, sizeof(luna_stat_args_t));
        case 40: /* event create */
        case 41: /* event signal */
        case 42: /* event wait */
            return 1;
        case 43: /* query writes the feature record */
            return validate_user_writable_pointer(param, sizeof(luna_query_t));
        case 44: /* service register */
            return validate_user_pointer(param, sizeof(luna_service_register_args_t));
        case 45: /* service heartbeat */
            return 1;
        case 46: case 47: case 48:
            return 1;
        case 49:
            return validate_user_writable_pointer(param, sizeof(posix_uname_t));
        case 50:
            return validate_user_pointer(param, sizeof(posix_timespec_t));
        case 51: case 52:
            return 1;
        case 53:
            return 1;
        case 54:
        case 55:
            return validate_user_writable_pointer(param, sizeof(arkm6_proc_args_t));
        case 56:
            return validate_user_writable_pointer(param, sizeof(uint32_t) * 2U);
        case 57:
        case 58:
            return validate_user_pointer(param, sizeof(arkm6_io_args_t));
        case 59:
            return validate_user_pointer(param, sizeof(arkm6_vm_args_t));
        case 60:
            return validate_user_pointer(param, sizeof(arkm6_cap_args_t));
        case 61:
            return validate_user_pointer(param, sizeof(arkm6_domain_args_t));
        case 62:
            return param == 0 || validate_user_writable_pointer(param, sizeof(arkm6_driver_query_t));
        case 63:
            return validate_user_writable_pointer(param, sizeof(arkm6_system_query_t));
        case 64:
            return validate_user_writable_pointer(param, sizeof(arkm6_sched_policy_args_t));
        case 65:
            return validate_user_writable_pointer(param, sizeof(arkm6_event_read_args_t));
        case 66:
            return validate_user_writable_pointer(param, sizeof(arkm6_audit_read_args_t));
        case 67:
            return validate_user_pointer(param, sizeof(arkm6_path_args_t));
        case 68:
            return validate_user_writable_pointer(param, sizeof(arkm6_path_args_t));
        case 69:
            return validate_user_pointer(param, sizeof(arkm6_path_args_t));
        case 70:
            return validate_user_writable_pointer(param, sizeof(arkm6_resource_policy_args_t));
        case 71:
            return validate_user_pointer(param, sizeof(luna_service_dependency_args_t));

        default:
            return 0;
    }
}

int aegis_demand_page_controller(uint64_t fault_addr, uint64_t error_code) {
    if (fault_addr < KERNEL_SPACE_BOUNDARY || fault_addr >= AEGIS_USER_TOP || app_context.cr3 == 0) {
        aegis_fault_score += 2;
        aegis_security_events++;
        log_telemetry(8, 0xAE600001ULL);
        return 0;
    }

    /* A present+write fault can be a legitimate ARKM COW transition. */
    if (arkm_x_completion_cow_fault(app_context.cr3, fault_addr)) return 1;
    if (error_code & 0x1ULL) {
        aegis_fault_score++;
        aegis_security_events++;
        log_telemetry(8, 0xAE600002ULL);
        return 0;
    }

    if (arkm_x_completion_swap_fault(app_context.cr3, fault_addr)) return 1;

    void* new_page = pmm_alloc_page();
    if (new_page) {
        /* User pages remain non-executable until an explicit loader policy grants it. */
        vmm_map_page((uint64_t*)app_context.cr3, fault_addr & ~0xFFFULL,
                     (uint64_t)new_page, 0x07ULL | (aegis_nxe_enabled ? (1ULL << 63) : 0ULL));
        __asm__ volatile("invlpg (%0)" : : "r"(fault_addr) : "memory");
        log_telemetry(8, fault_addr);
        if (aegis_fault_score > 0) aegis_fault_score--;
        return 1;
    }
    aegis_fault_score += 2;
    return -1;
}

int advanced_capability_revoke(uint64_t cr3, uint32_t caps) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_security_lock, &flags);
    int idx = advanced_security_find(cr3);
    if (idx < 0) {
        arkm_unlock_irqrestore(&advanced_security_lock, flags);
        return 0;
    }
    advanced_security[idx].capabilities &= ~caps;
    arkm_unlock_irqrestore(&advanced_security_lock, flags);
    advanced_trace(0x420, cr3, caps);
    return 1;
}

int advanced_capability_grant(uint64_t cr3, uint32_t caps) {
    if (!cr3 || !caps) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_security_lock, &flags);
    int idx = advanced_security_find(cr3);
    if (idx < 0) {
        arkm_unlock_irqrestore(&advanced_security_lock, flags);
        return 0;
    }
    advanced_security[idx].capabilities |= caps;
    arkm_unlock_irqrestore(&advanced_security_lock, flags);
    advanced_trace(0x421, cr3, caps);
    return 1;
}

int advanced_capability_set(uint64_t cr3, uint32_t caps) {
    if (!cr3) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_security_lock, &flags);
    int idx = advanced_security_find(cr3);
    if (idx < 0) {
        arkm_unlock_irqrestore(&advanced_security_lock, flags);
        return 0;
    }
    advanced_security[idx].capabilities = caps;
    arkm_unlock_irqrestore(&advanced_security_lock, flags);
    advanced_trace(0x423, cr3, caps);
    return 1;
}

uint32_t arkm6_capabilities_to_advanced(uint64_t caps) {
    uint32_t mapped = 0U;
    if (caps & ARKM6_CAP_PIPE) mapped |= ADV_CAP_IPC;
    if (caps & ARKM6_CAP_NET) mapped |= ADV_CAP_NET;
    if (caps & ARKM6_CAP_FS) mapped |= ADV_CAP_FS;
    if (caps & (ARKM6_CAP_DEVICE | ARKM6_CAP_AUDIO | ARKM6_CAP_USB)) mapped |= ADV_CAP_DEVICE;
    if (caps & ARKM6_CAP_ADMIN) mapped |= ADV_CAP_ADMIN;
    if (caps & ARKM6_CAP_VM) mapped |= ADV_CAP_MEM;
    if (caps & ARKM6_CAP_PROCESS) mapped |= ADV_CAP_EXEC;
    return mapped;
}

int advanced_capability_check(uint32_t cap) {
    if (cap == 0U) return 0;
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    uint64_t flags;
    arkm_lock_irqsave(&advanced_security_lock, &flags);
    int idx = advanced_security_find(cr3);
    int allowed = (idx >= 0 && (advanced_security[idx].capabilities & cap) == cap);
    arkm_unlock_irqrestore(&advanced_security_lock, flags);
    return allowed;
}

void aegis_cpu_security_init(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0) : "memory");
    uint32_t max_basic = a;
    uint8_t smep = 0;
    if (max_basic >= 7U) {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0) : "memory");
        smep = (uint8_t)((b >> 7) & 1U);
        aegis_smap_supported = (uint8_t)((b >> 20) & 1U);
    }

    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000U), "c"(0) : "memory");
    uint32_t max_ext = a;
    uint8_t nxe = 0;
    if (max_ext >= 0x80000001U) {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001U), "c"(0) : "memory");
        nxe = (uint8_t)((d >> 20) & 1U);
    }

    if (smep) {
        uint64_t cr4;
        __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
        cr4 |= (1ULL << 20);
        __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");
        aegis_smep_enabled = 1;
        arkm_prod_state.security_features |= ARKM_PROD_SECURITY_SMEP;
    }

    if (nxe) {
        uint64_t efer;
        __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0xC0000080U));
        efer = ((uint64_t)d << 32) | a;
        efer |= (1ULL << 11);
        a = (uint32_t)efer;
        d = (uint32_t)(efer >> 32);
        __asm__ volatile("wrmsr" : : "a"(a), "d"(d), "c"(0xC0000080U) : "memory");
        aegis_nxe_enabled = 1;
        arkm_prod_state.security_features |= ARKM_PROD_SECURITY_NXE | ARKM_PROD_SECURITY_WX;
    }

    if (aegis_smap_supported) {
        uint64_t cr4 = 0ULL;
        __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
        cr4 |= (1ULL << 21);
        __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");
        aegis_smap_enabled = 1U;
        arkm_prod_state.security_features |= ARKM_PROD_SECURITY_SMAP;
    }
    arkm_prod_state.security_features |= ARKM_PROD_SECURITY_CAPS;
    qemu_serial_write("[AEGIS] CPU hardening initialized\n");
}

void advanced_security_attach_process(uint64_t cr3, uint32_t uid, uint32_t gid) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_security_lock, &flags);
    int idx = advanced_security_find(cr3);
    if (idx < 0) {
        for (uint32_t i = 0; i < ADV_MAX_SECURITY_PROCS; i++) if (!advanced_security[i].active) { idx = (int)i; break; }
    }
    if (idx >= 0) {
        advanced_security[idx].cr3 = cr3;
        advanced_security[idx].uid = uid;
        advanced_security[idx].gid = gid;
        advanced_security[idx].euid = uid;
        advanced_security[idx].egid = gid;
        /* Default to capabilities needed by normal processes. Direct device
         * access is privileged and is granted only to UID 0/system services. */
        advanced_security[idx].capabilities = ADV_CAP_IPC | ADV_CAP_NET |
                                              ADV_CAP_FS | ADV_CAP_MEM | ADV_CAP_EXEC;
        if (uid == 0U)
            advanced_security[idx].capabilities |= ADV_CAP_ADMIN | ADV_CAP_DEVICE;
        advanced_security[idx].sandbox_lo = 0x40000000ULL;
        advanced_security[idx].sandbox_hi = 0x80000000ULL;
        advanced_security[idx].active = 1;
    }
    arkm_unlock_irqrestore(&advanced_security_lock, flags);
}

int advanced_security_detach_process(uint64_t cr3) {
    if (!cr3) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_security_lock, &flags);
    int idx = advanced_security_find(cr3);
    if (idx < 0) {
        arkm_unlock_irqrestore(&advanced_security_lock, flags);
        return 0;
    }
    memset(&advanced_security[idx], 0, sizeof(advanced_security[idx]));
    arkm_unlock_irqrestore(&advanced_security_lock, flags);
    advanced_trace(0x422, cr3, 0U);
    return 1;
}

int arkm_xns_create(const char* name, uint64_t cpu_mask, uint64_t mem_pages, uint32_t parent) {
    uint64_t irq; arkm_lock_irqsave(&arkm_x_ns_lock,&irq);
    for(uint32_t i=1;i<ARKM_X_NS_MAX;i++) if(!arkm_x_namespaces[i].active){
        memset(&arkm_x_namespaces[i],0,sizeof(arkm_x_namespaces[i]));
        arkm_x_namespaces[i].active=1; arkm_x_namespaces[i].id=arkm_x_ns_next++; arkm_x_namespaces[i].parent_id=parent;
        arkm_x_namespaces[i].cpu_mask=cpu_mask?cpu_mask:amp_foundation.schedulable_mask;
        arkm_x_namespaces[i].memory_limit_pages=mem_pages; arkm_x_namespaces[i].pid_base=1000U+i*64U;
        arkm_x_namespaces[i].mount_id=arkm_x_namespaces[i].id; arkm_x_namespaces[i].net_id=arkm_x_namespaces[i].id; arkm_x_namespaces[i].ipc_id=arkm_x_namespaces[i].id;
        if(name) {uint32_t n=0;while(name[n]&&n<sizeof(arkm_x_namespaces[i].name)-1U){arkm_x_namespaces[i].name[n]=name[n];n++;}arkm_x_namespaces[i].name[n]=0;}
        arkm_unlock_irqrestore(&arkm_x_ns_lock,irq); return (int)arkm_x_namespaces[i].id;
    }
    arkm_unlock_irqrestore(&arkm_x_ns_lock,irq); return -1;
}

void arkm_xns_init(void) {
    memset(arkm_x_namespaces,0,sizeof(arkm_x_namespaces));
    arkm_x_namespaces[0].active=1; arkm_x_namespaces[0].id=1; arkm_x_namespaces[0].cpu_mask=amp_foundation.schedulable_mask; arkm_x_namespaces[0].memory_limit_pages=TOTAL_PAGES; strcpy(arkm_x_namespaces[0].name,"root");
    arkm_x_ns_next=2;
}

arkm_x_namespace_t* arkm_x7_ns_lookup(uint32_t id) {
    for (uint32_t i=0;i<ARKM_X_NS_MAX;i++)
        if (arkm_x_namespaces[i].active && arkm_x_namespaces[i].id == id) return &arkm_x_namespaces[i];
    return NULL;
}

uint32_t arkm_x7_ns_current_id(void) {
    uint64_t cr3=0; __asm__ volatile("mov %%cr3,%0" : "=r"(cr3));
    int b=arkm_x7_ns_find_binding(cr3);
    return b>=0 ? arkm_x7_ns_bindings[b].namespace_id : 1U;
}

int arkm_x7_ns_visible_pid(uint64_t viewer_cr3, uint64_t target_cr3) {
    int a=arkm_x7_ns_find_binding(viewer_cr3), b=arkm_x7_ns_find_binding(target_cr3);
    uint32_t va=a>=0 ? arkm_x7_ns_bindings[a].namespace_id : 1U;
    uint32_t vb=b>=0 ? arkm_x7_ns_bindings[b].namespace_id : 1U;
    return va==1U || va==vb;
}

int arkm_x7_ns_path_allowed(const char* path) {
    if(!path) return 0;
    uint32_t nsid=arkm_x7_ns_current_id();
    if(nsid==1U) return 1;
    char prefix[48];
    const char* base="/containers/";
    uint32_t p=0; while(base[p] && p+1U<sizeof(prefix)){prefix[p]=base[p];p++;}
    char idbuf[16]; itoa_dec(nsid,idbuf);
    uint32_t q=0; while(idbuf[q]&&p+q+1U<sizeof(prefix)){prefix[p+q]=idbuf[q];q++;}
    p+=q; if(p+2U>=sizeof(prefix)) return 0; prefix[p++]='/'; prefix[p]='\0';
    for(uint32_t i=0;i<p;i++) if(path[i]!=prefix[i]) return 0;
    return 1;
}
