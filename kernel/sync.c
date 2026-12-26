#include "arkm/kernel.h"

telemetry_event_t telemetry_bus[TELEMETRY_SIZE];

uint32_t telemetry_index = 0;

spinlock_t telemetry_lock = 0; 

arkm6_process_t arkm6_processes[ARKM6_MAX_PROCESSES];

arkm6_thread_t arkm6_threads[ARKM6_MAX_THREADS];

arkm6_audit_event_t arkm6_audit[ARKM6_MAX_AUDIT];

arkm6_event_t arkm6_events[ARKM6_MAX_EVENTS];

arkm6_device_t arkm6_devices[ARKM6_MAX_DEVICES];

spinlock_t arkm6_event_lock = 0;

spinlock_t arkm6_driver_lock = 0;

uint32_t arkm6_next_pid = 2U;

uint32_t arkm6_next_tid = 2U;

uint32_t arkm6_event_head = 0;

uint32_t arkm6_event_tail = 0;

uint32_t arkm6_driver_count = 0;

uint32_t arkm6_device_count = 0;

uint32_t arkm6_wifi_count = 0;

uint32_t arkm6_bluetooth_count = 0;

uint32_t arkm6_camera_count = 0;

uint32_t arkm6_printer_count = 0;

uint8_t arkm6_smap_ready = 0;

uint64_t arkm6_feature_mask =
    ARKM6_FEATURE_POSIX_PROCESS | ARKM6_FEATURE_POSIX_PIPE |
    ARKM6_FEATURE_POSIX_SHELL | ARKM6_FEATURE_LIBC_ABI |
    ARKM6_FEATURE_AEGIS_CAPS | ARKM6_FEATURE_AUDIT | ARKM6_FEATURE_WX |
    ARKM6_FEATURE_GUARD | ARKM6_FEATURE_MMAP | ARKM6_FEATURE_VM_ACCOUNTING |
    ARKM6_FEATURE_NUMA_POLICY | ARKM6_FEATURE_DEVICE_CORE |
    ARKM6_FEATURE_USB_XHCI | ARKM6_FEATURE_USB_HID | ARKM6_FEATURE_USB_STORAGE |
    ARKM6_FEATURE_AUDIO_HDA | ARKM6_FEATURE_NET_UDP | ARKM6_FEATURE_NET_IPV6_ABI |
    ARKM6_FEATURE_LUNA_NATIVE | ARKM6_FEATURE_LUNA_INTENT |
    ARKM6_FEATURE_LUNA_DOMAIN | ARKM6_FEATURE_LUNA_EVENTBUS |
    ARKM6_FEATURE_SMP_AWARE | ARKM6_FEATURE_AMP_AWARE |
    ARKM6_FEATURE_HUGEPAGE_ABI | ARKM6_FEATURE_SWAP_GUARD |
    ARKM6_FEATURE_POWER_ABI | ARKM6_FEATURE_VM_ABI |
    ARKM6_FEATURE_PROC_AFFINITY | ARKM6_FEATURE_EVENT_READ |
    ARKM6_FEATURE_AUDIT_READ | ARKM6_FEATURE_POSIX_CWD |
    ARKM6_FEATURE_SHELL_UTILS | ARKM6_FEATURE_DRIVER_GATE |
    ARKM6_FEATURE_AUDIO_AC97;

advanced_futex_bucket_t advanced_futex_table[ADV_FUTEX_BUCKETS];

advanced_trace_event_t advanced_trace_buffer[ADV_TRACE_SIZE];

volatile uint32_t advanced_trace_head = 0;

spinlock_t advanced_trace_lock = 0;

void arkm_lock_irqsave(spinlock_t* lock, uint64_t* rflags) {
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(*rflags));
    while (__sync_lock_test_and_set(lock, 1)) { __asm__ volatile("pause"); }
}

void arkm_unlock_irqrestore(spinlock_t* lock, uint64_t rflags) {
    __sync_lock_release(lock);
    __asm__ volatile("pushq %0; popfq" : : "r"(rflags) : "memory");
}

void mutex_init(mutex_t* m) {
    m->lock = 0;
    m->owner_tid = 0xFFFFFFFF;
    m->recursion = 0;
}

void mutex_lock(mutex_t* m) {
    uint32_t tid = current_task_idx;
    if (m->owner_tid == tid) {
        m->recursion++;
        return;
    }
    uint64_t flags;
    arkm_lock_irqsave(&m->lock, &flags);
    while (m->owner_tid != 0xFFFFFFFF) {
        arkm_unlock_irqrestore(&m->lock, flags);
        __asm__ volatile("pause");
        arkm_lock_irqsave(&m->lock, &flags);
    }
    m->owner_tid = tid;
    m->recursion = 1;
    arkm_unlock_irqrestore(&m->lock, flags);
}

void mutex_unlock(mutex_t* m) {
    if (m->owner_tid != current_task_idx) return;
    if (--m->recursion > 0) return;
    uint64_t flags;
    arkm_lock_irqsave(&m->lock, &flags);
    m->owner_tid = 0xFFFFFFFF;
    arkm_unlock_irqrestore(&m->lock, flags);
}

void sem_init(semaphore_t* sem, uint32_t initial, uint32_t max) {
    sem->lock = 0;
    sem->count = initial;
    sem->max_count = max;
    sem->waiters = 0;
}

void sem_wait(semaphore_t* sem) {
    uint64_t flags;
    while (1) {
        arkm_lock_irqsave(&sem->lock, &flags);
        if (sem->count > 0) {
            sem->count--;
            arkm_unlock_irqrestore(&sem->lock, flags);
            return;
        }
        sem->waiters++;
        arkm_unlock_irqrestore(&sem->lock, flags);
        __asm__ volatile("pause");
    }
}

void sem_post(semaphore_t* sem) {
    uint64_t flags;
    arkm_lock_irqsave(&sem->lock, &flags);
    if (sem->count < sem->max_count) {
        sem->count++;
    }
    if (sem->waiters > 0) sem->waiters--;
    arkm_unlock_irqrestore(&sem->lock, flags);
}

void* memset(void* dest, int val, size_t count) {
    uint8_t* d = (uint8_t*)dest;
    for (size_t i = 0; i < count; i++) d[i] = (uint8_t)val;
    return dest;
}

void* memcpy(void* dest, const void* src, size_t count) {
    uint8_t* d = (uint8_t*)dest;
    const uint8_t* s = (const uint8_t*)src;
    uint64_t cr4 = 0ULL;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    uint8_t local_smap = (uint8_t)((cr4 >> 21) & 1ULL);
    if (local_smap) __asm__ volatile("stac" ::: "memory");
    for (size_t i = 0; i < count; i++) d[i] = s[i];
    if (local_smap) __asm__ volatile("clac" ::: "memory");
    return dest;
}

int memcmp(const void* s1, const void* s2, size_t n) {
    const uint8_t* a = (const uint8_t*)s1; 
    const uint8_t* b = (const uint8_t*)s2;
    for (size_t i = 0; i < n; i++) { 
        if (a[i] != b[i]) return (int)a[i] - (int)b[i]; 
    } 
    return 0;
}

int strcmp(const char* s1, const char* s2) {
    while (*s1 && *s1 == *s2) { s1++; s2++; } 
    return *(unsigned char*)s1 - *(unsigned char*)s2;
}

void strcpy(char* dest, const char* src) {
    while (*src) { *dest++ = *src++; } 
    *dest = '\0';
}

void itoa_dec(uint32_t val, char* buf) {
    char temp[12]; 
    int i = 0;
    if (val == 0) { buf[0] = '0'; buf[1] = '\0'; return; }
    while (val > 0) { 
        temp[i++] = '0' + (val % 10); 
        val /= 10; 
    }
    int j = 0; 
    while (i > 0) buf[j++] = temp[--i]; 
    buf[j] = '\0';
}

void itoa_hex(uint64_t val, char* buf) {
    const char hex[] = "0123456789ABCDEF"; 
    buf[0] = '0'; 
    buf[1] = 'x';
    for (int i = 15; i >= 0; i--) { 
        buf[2 + (15 - i)] = hex[(val >> (i * 4)) & 0xF]; 
    } 
    buf[18] = '\0';
}

uint32_t advanced_futex_hash(uint64_t key) { return (uint32_t)((key >> 2) ^ (key >> 9) ^ key) & (ADV_FUTEX_BUCKETS - 1); }

uint64_t advanced_futex_wait(uint64_t addr, uint32_t expected) {
    uint32_t observed = 0U;
    if (!aegis_copy_user_u32(addr, &observed)) return (uint64_t)-1;
    if (observed != expected) return 0;
    uint32_t b = advanced_futex_hash(addr);
    uint64_t flags;
    arkm_lock_irqsave(&advanced_futex_table[b].lock, &flags);
    if (advanced_futex_table[b].key != addr) {
        advanced_futex_table[b].key = addr;
        advanced_futex_table[b].wait_count = 0;
    }
    if (advanced_futex_table[b].wait_count < ADV_MAX_FUTEX_WAITERS) {
        uint32_t slot = advanced_futex_table[b].wait_count++;
        advanced_futex_table[b].waiters[slot].state = ADV_WAIT_WAITING;
        advanced_futex_table[b].waiters[slot].tid = current_task_idx;
        advanced_futex_table[b].waiters[slot].key = addr;
        advanced_futex_table[b].waiters[slot].wake_tick = timer_ticks + 100;
    }
    arkm_unlock_irqrestore(&advanced_futex_table[b].lock, flags);
    return 0;
}

uint64_t advanced_futex_wake(uint64_t addr, uint32_t count) {
    uint32_t b = advanced_futex_hash(addr), woke = 0;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_futex_table[b].lock, &flags);
    if (advanced_futex_table[b].key == addr) {
        for (uint32_t i = 0; i < advanced_futex_table[b].wait_count && woke < count; i++) {
            if (advanced_futex_table[b].waiters[i].state == ADV_WAIT_WAITING) {
                advanced_futex_table[b].waiters[i].state = ADV_WAIT_WOKEN;
                woke++;
            }
        }
    }
    arkm_unlock_irqrestore(&advanced_futex_table[b].lock, flags);
    return woke;
}

int arkm6_prefix(const char* s, const char* prefix) {
    if (!s || !prefix) return 0;
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}

uint32_t arkm6_hash_name(const char* s) {
    uint32_t h = 2166136261U;
    if (!s) return h;
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619U; }
    return h;
}

uint32_t arkm6_current_pid_fast(void) {
    uint64_t cr3 = 0;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    if (cr3 == 0) return 0U;
    for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; i++) {
        if (arkm6_processes[i].state != ARKM6_PROC_FREE && arkm6_processes[i].cr3 == cr3)
            return arkm6_processes[i].pid;
    }
    return 0U;
}

int arkm6_exit_process_identity(uint32_t pid, uint64_t cr3,
                                      uint8_t code, uint8_t reason) {
    arkm6_process_t* p = NULL;
    uint32_t identity_generation = 0U;
    uint64_t owner_cr3 = 0U;
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        arkm6_process_t* candidate = &arkm6_processes[i];
        if (candidate->state == ARKM6_PROC_FREE || candidate->pid != pid ||
            (cr3 && candidate->cr3 != cr3)) continue;
        if (candidate->lifecycle == ARKM6_LIFE_STOPPING ||
            candidate->lifecycle == ARKM6_LIFE_EXITED ||
            candidate->lifecycle == ARKM6_LIFE_REAPED || candidate->cleanup_started) {
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
            return 0; /* Idempotent: no second cleanup/exit. */
        }
        if (!arkm6_lifecycle_transition_locked(candidate, ARKM6_LIFE_STOPPING)) {
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
            return 0;
        }
        candidate->cleanup_started = 1U;
        candidate->reap_pending = candidate->address_space_owned ? 1U : 0U;
        candidate->exit_code = code;
        candidate->exit_reason = reason;
        candidate->state = ARKM6_PROC_STOPPED;
        identity_generation = candidate->identity_generation;
        owner_cr3 = candidate->cr3;
        p = candidate;
        arkm_rm_begin_stop(pid, identity_generation);
        break;
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    if (!p) return 0;

    arkm_rm_cleanup_owner(pid, identity_generation, owner_cr3);

    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    if (p->lifecycle == ARKM6_LIFE_STOPPING) {
        p->state = ARKM6_PROC_EXITED;
        (void)arkm6_lifecycle_transition_locked(p, ARKM6_LIFE_EXITED);
        p->last_tick = timer_ticks;
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    arkm_rm_exit(pid, identity_generation);
    (void)advanced_security_detach_process(owner_cr3);
    arkm6_audit_record(ARKM6_EVT_PROCESS, 0x1003U | ((uint32_t)reason << 16), pid, code);
    arkm6_event_push(ARKM6_EVT_PROCESS, pid, ((uint64_t)reason << 32) | code);
    return 1;
}

void arkm6_mark_current_exit(uint8_t code) {
    uint64_t cr3 = 0U;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t stop_pid = __atomic_load_n(&arkm_oom_stop_pid, __ATOMIC_ACQUIRE);
    uint64_t stop_cr3 = __atomic_load_n(&arkm_oom_stop_cr3, __ATOMIC_ACQUIRE);
    uint32_t managed_reason = __atomic_load_n(&arkm_oom_stop_reason, __ATOMIC_ACQUIRE);
    uint8_t reason = (stop_pid != 0U && stop_pid == pid &&
                      (stop_cr3 & ~0xFFFULL) == (cr3 & ~0xFFFULL)) ?
                     ((managed_reason == ARKM_STOP_REASON_OOM) ?
                      ARKM_RM_EXIT_OOM : ARKM_RM_EXIT_FAULT) :
                     ARKM_RM_EXIT_VOLUNTARY;
    if (pid) (void)arkm6_exit_process_identity(pid, cr3, code, reason);
}

void arkm6_audit_record(uint16_t type, uint32_t code, uint64_t a, uint64_t b) {
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_audit_lock, &irq);
    uint32_t idx = arkm6_audit_head++ % ARKM6_MAX_AUDIT;
    arkm6_audit[idx].tick = timer_ticks;
    arkm6_audit[idx].type = type;
    arkm6_audit[idx].cpu = (uint16_t)get_core_id();
    arkm6_audit[idx].pid = arkm6_current_pid_fast();
    arkm6_audit[idx].code = code;
    arkm6_audit[idx].a = a;
    arkm6_audit[idx].b = b;
    arkm_unlock_irqrestore(&arkm6_audit_lock, irq);
}

int arkm6_event_push(uint16_t type, uint64_t a, uint64_t b) {
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_event_lock, &irq);
    uint32_t next = (arkm6_event_head + 1U) % ARKM6_MAX_EVENTS;
    if (next == arkm6_event_tail) {
        arkm_unlock_irqrestore(&arkm6_event_lock, irq);
        return 0;
    }
    arkm6_events[arkm6_event_head].type = type;
    arkm6_events[arkm6_event_head].cpu = (uint16_t)get_core_id();
    arkm6_events[arkm6_event_head].pid = arkm6_current_pid_fast();
    arkm6_events[arkm6_event_head].a = a;
    arkm6_events[arkm6_event_head].b = b;
    arkm6_event_head = next;
    arkm_unlock_irqrestore(&arkm6_event_lock, irq);
    return 1;
}

int arkm6_event_pop(arkm6_event_t* out) {
    if (!out) return 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_event_lock, &irq);
    if (arkm6_event_tail == arkm6_event_head) {
        arkm_unlock_irqrestore(&arkm6_event_lock, irq);
        return 0;
    }
    *out = arkm6_events[arkm6_event_tail];
    arkm6_event_tail = (arkm6_event_tail + 1U) % ARKM6_MAX_EVENTS;
    arkm_unlock_irqrestore(&arkm6_event_lock, irq);
    return 1;
}

int arkm6_process_cpu_allowed(const arkm6_process_t* p, uint32_t slot) {
    if (!p || slot < 3U || slot >= 32U) return 0;
    return (p->affinity_mask & (1ULL << slot)) != 0ULL;
}

uint32_t arkm6_register_process(uint64_t cr3, uint32_t ppid, const char* name, uint8_t amp_role) {
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; i++) {
        if (arkm6_processes[i].state != ARKM6_PROC_FREE && arkm6_processes[i].cr3 == cr3 && cr3 != 0) {
            uint32_t pid = arkm6_processes[i].pid;
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
            return pid;
        }
    }
    for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; i++) {
        if (arkm6_processes[i].state == ARKM6_PROC_FREE) {
            arkm6_process_t* p = &arkm6_processes[i];
            memset(p, 0, sizeof(*p));
            p->pid = arkm6_next_pid++;
            p->ppid = ppid;
            p->uid = 1000U;
            p->gid = 1000U;
            p->domain_id = 1U;
            p->cr3 = cr3;
            p->address_space_owned = (cr3 != 0ULL &&
                                      cr3 != (uint64_t)p4_table &&
                                      cr3 != (uint64_t)user_pml4) ? 1U : 0U;
            p->oom_protected = (ppid == 0U || cr3 == (uint64_t)p4_table) ? 1U : 0U;
            p->affinity_mask = amp_foundation.schedulable_mask ? amp_foundation.schedulable_mask : 1ULL;
            p->capabilities = ARKM6_CAP_PROCESS | ARKM6_CAP_SIGNAL | ARKM6_CAP_PIPE |
                              ARKM6_CAP_VM | ARKM6_CAP_FS | ARKM6_CAP_NET;
            if (aegis_currently_ring3() == 0 && cr3 == (uint64_t)p4_table)
                p->capabilities = ~0ULL;
            p->amp_role = amp_role;
            p->state = ARKM6_PROC_READY;
            p->lifecycle = ARKM6_LIFE_READY;
            p->start_tick = timer_ticks;
            p->last_tick = timer_ticks;
            p->cpu_last = get_core_id();
            strcpy(p->cwd, arkm6_cwd);
            if (name) {
                uint32_t n = 0;
                while (name[n] && n < sizeof(p->name) - 1U) { p->name[n] = name[n]; n++; }
                p->name[n] = '\0';
            }
            p->cpu_owner = ARKM6_CPU_NONE;
            p->scheduler_quantum = ARKM6_RING3_QUANTUM_TICKS;
            p->scheduler_priority = (amp_role == AMP_ROLE_SYSTEM) ? 3U : 1U;
            p->run_after_tick = timer_ticks;
            p->affinity_mask = arkm_ring3_cpu_affinity_default();
            if (p->address_space_owned && arkm_boot_app_context.valid &&
                arkm_boot_app_context.cr3 == cr3 && arkm_boot_app_context.entry != 0ULL &&
                arkm_boot_app_context.rsp != 0ULL && p->affinity_mask != 0ULL) {
                p->execution_context = arkm_boot_app_context;
                p->execution_context.valid = 1;
                p->kernel_stack_top = (uint64_t)&arkm_process_kernel_stacks[i]
                                      [ARKM6_PROCESS_KERNEL_STACK_SIZE];
                cpu_context_t* initial = (cpu_context_t*)(uintptr_t)
                    (p->kernel_stack_top - sizeof(cpu_context_t));
                memset(initial, 0, sizeof(*initial));
                initial->rip = p->execution_context.entry;
                initial->cs = 0x1BULL;
                initial->rflags = 0x202ULL;
                initial->rsp = p->execution_context.rsp;
                initial->ss = 0x23ULL;
                p->saved_context = initial;
                p->scheduler_ready = 1U;
                __atomic_store_n(&arkm_ring3_schedule_pending, 1U, __ATOMIC_RELEASE);
            }
            uint32_t thread_slot = ARKM6_MAX_THREADS;
            for (uint32_t ti = 0; ti < ARKM6_MAX_THREADS; ti++) {
                if (arkm6_threads[ti].state == 0U) {
                    thread_slot = ti;
                    arkm6_threads[ti].tid = arkm6_next_tid++;
                    arkm6_threads[ti].pid = p->pid;
                    arkm6_threads[ti].state = ARKM6_PROC_READY;
                    arkm6_threads[ti].amp_role = amp_role;
                    arkm6_threads[ti].affinity_mask = p->affinity_mask;
                    arkm6_threads[ti].runtime = 0U;
                    p->thread_count = 1U;
                    break;
                }
            }
            if (thread_slot == ARKM6_MAX_THREADS ||
                !arkm_rm_attach(i, p->pid, cr3, p->domain_id, p->capabilities,
                                &p->identity_generation)) {
                if (thread_slot < ARKM6_MAX_THREADS)
                    memset(&arkm6_threads[thread_slot], 0,
                           sizeof(arkm6_threads[thread_slot]));
                memset(p, 0, sizeof(*p));
                arkm_unlock_irqrestore(&arkm6_process_lock, irq);
                return 0U;
            }
            uint32_t name_hash = arkm6_hash_name(p->name);
            arkm6_audit_record(ARKM6_EVT_PROCESS, 0x1001U, p->pid, cr3);
            arkm6_event_push(ARKM6_EVT_PROCESS, p->pid, ((uint64_t)p->amp_role << 32) | name_hash);
            uint32_t pid = p->pid;
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
            return pid;
        }
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    return 0;
}

arkm6_process_t* arkm6_current_process(void) {
    uint64_t cr3 = 0;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    if (cr3 == 0) return arkm6_find_process(1U);
    for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; i++)
        if (arkm6_processes[i].state != ARKM6_PROC_FREE &&
            arkm6_processes[i].lifecycle != ARKM6_LIFE_STOPPING &&
            arkm6_processes[i].lifecycle != ARKM6_LIFE_EXITED &&
            arkm6_processes[i].lifecycle != ARKM6_LIFE_REAPED &&
            arkm6_processes[i].cr3 == cr3)
            return &arkm6_processes[i];
    return arkm6_find_process(1U);
}

int arkm6_caps_allow(uint64_t required) {
    arkm6_process_t* p = arkm6_current_process();
    if (!p) return 0;
    if (!aegis_currently_ring3()) return 1;
    if ((p->capabilities & required) != required) {
        arkm_prod_state.aegis_rejections++;
        arkm_rm_fault(p->pid);
        arkm6_audit_record(ARKM6_EVT_SECURITY, 0x2001U, required, p->capabilities);
        return 0;
    }
    return 1;
}

int arkm6_pipe_alloc(void) {
    for (uint32_t i = 0; i < ARKM6_MAX_PIPES; i++) {
        if (!arkm6_pipes[i].in_use) {
            memset(&arkm6_pipes[i], 0, sizeof(arkm6_pipes[i]));
            arkm6_pipes[i].in_use = 1;
            return (int)i;
        }
    }
    return -1;
}

int arkm6_pipe_write(int id, const uint8_t* src, uint32_t len) {
    if (id < 0 || (uint32_t)id >= ARKM6_MAX_PIPES || !src || !arkm6_pipes[id].in_use) return -1;
    arkm6_pipe_t* p = &arkm6_pipes[id];
    uint64_t irq;
    arkm_lock_irqsave(&p->lock, &irq);
    if (!p->in_use) {
        arkm_unlock_irqrestore(&p->lock, irq);
        return -1;
    }
    if (p->closed_read) {
        arkm_unlock_irqrestore(&p->lock, irq);
        return -3; /* EPIPE: no reader remains. */
    }
    uint32_t can = ARKM6_PIPE_CAPACITY - p->count;
    if (can == 0U && len != 0U) {
        arkm_unlock_irqrestore(&p->lock, irq);
        return -2; /* EAGAIN: bounded queue applies backpressure. */
    }
    if (len > can) len = can;
    for (uint32_t i = 0; i < len; i++) {
        p->buffer[p->write_pos] = src[i];
        p->write_pos = (p->write_pos + 1U) % ARKM6_PIPE_CAPACITY;
    }
    p->count += len;
    arkm_unlock_irqrestore(&p->lock, irq);
    return (int)len;
}

int arkm6_pipe_read(int id, uint8_t* dst, uint32_t len) {
    if (id < 0 || (uint32_t)id >= ARKM6_MAX_PIPES || !dst || !arkm6_pipes[id].in_use) return -1;
    arkm6_pipe_t* p = &arkm6_pipes[id];
    uint64_t irq;
    arkm_lock_irqsave(&p->lock, &irq);
    if (!p->in_use) {
        arkm_unlock_irqrestore(&p->lock, irq);
        return -1;
    }
    if (!p->count) {
        arkm_unlock_irqrestore(&p->lock, irq);
        return p->closed_write ? 0 : -2;
    }
    if (len > p->count) len = p->count;
    for (uint32_t i = 0; i < len; i++) {
        dst[i] = p->buffer[p->read_pos];
        p->read_pos = (p->read_pos + 1U) % ARKM6_PIPE_CAPACITY;
    }
    p->count -= len;
    arkm_unlock_irqrestore(&p->lock, irq);
    return (int)len;
}

int arkm6_driver_add(uint32_t kind, const char* name, uint8_t bus, uint8_t slot, uint8_t func,
                            uint16_t vendor, uint16_t device, uint32_t bar0, uint8_t role) {
    if (arkm6_driver_count >= ARKM6_MAX_DRIVERS) return -1;
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_driver_lock, &irq);
    if (arkm6_driver_count >= ARKM6_MAX_DRIVERS) {
        arkm_unlock_irqrestore(&arkm6_driver_lock, irq);
        return -1;
    }
    arkm6_driver_t* d = &arkm6_drivers[arkm6_driver_count];
    memset(d, 0, sizeof(*d));
    d->active = 1;
    d->kind = (uint8_t)kind;
    d->bus = bus;
    d->slot = slot;
    d->func = func;
    d->amp_role = role;
    d->health = ADV_DRIVER_HEALTH_OK;
    d->vendor = vendor;
    d->device = device;
    d->bar0 = bar0 & 0xFFFFFFF0U;
    d->last_tick = timer_ticks;
    if (name) {
        uint32_t n = 0;
        while (name[n] && n < sizeof(d->name)-1U) { d->name[n] = name[n]; n++; }
        d->name[n] = '\0';
    }
    arkm6_driver_count++;
    arkm_unlock_irqrestore(&arkm6_driver_lock, irq);
    return (int)(arkm6_driver_count - 1U);
}

void arkm6_device_add(uint8_t class_code, uint8_t subclass, uint8_t prog_if,
                             uint16_t vendor, uint16_t device, uint32_t bar0, uint32_t kind,
                             uint8_t role, const char* name) {
    if (arkm6_device_count >= ARKM6_MAX_DEVICES) return;
    arkm6_device_t* d = &arkm6_devices[arkm6_device_count++];
    memset(d, 0, sizeof(*d));
    d->present = 1;
    d->active = 1;
    d->class_code = class_code;
    d->subclass = subclass;
    d->prog_if = prog_if;
    d->vendor = vendor;
    d->device = device;
    d->bar0 = bar0;
    d->kind = kind;
    d->amp_role = role;
    d->flags = ARKM6_DEVICE_DISCOVERED | ARKM6_DEVICE_USER_SAFE;
    if (name) {
        uint32_t n = 0;
        while (name[n] && n < sizeof(d->name)-1U) { d->name[n] = name[n]; n++; }
        d->name[n] = '\0';
    }
}

void arkm6_scan_device_bus(void) {
    /* Read-only PCI classification.  No controller register is touched here. */
    for (uint16_t bus = 0; bus < 256U; bus++) {
        for (uint16_t slot = 0; slot < 32U; slot++) {
            uint16_t vendor = pci_config_read_word((uint8_t)bus, (uint8_t)slot, 0, 0x00);
            if (vendor == 0xFFFFU) continue;
            uint16_t header_type = pci_config_read_word((uint8_t)bus, (uint8_t)slot, 0, 0x0E);
            uint32_t funcs = (header_type & 0x80U) ? 8U : 1U;
            for (uint16_t func = 0; func < funcs; func++) {
                vendor = pci_config_read_word((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x00);
                if (vendor == 0xFFFFU) continue;
                qemu_hal_register_pci_device((uint8_t)bus, (uint8_t)slot, (uint8_t)func);
                uint16_t device = pci_config_read_word((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x02);
                uint32_t class_reg = pci_config_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x08);
                uint8_t class_code = (uint8_t)((class_reg >> 24) & 0xFFU);
                uint8_t subclass = (uint8_t)((class_reg >> 16) & 0xFFU);
                uint8_t prog_if = (uint8_t)((class_reg >> 8) & 0xFFU);
                uint32_t bar0 = pci_config_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x10);
                uint32_t kind = ARKM6_DRIVER_UNKNOWN;
                uint8_t role = AMP_ROLE_GENERAL;
                const char* name = "PCI DEVICE";
                if (class_code == 0x0CU && subclass == 0x03U && prog_if == 0x30U) {
                    kind = ARKM6_DRIVER_XHCI;
                    role = AMP_ROLE_IO;
                    name = "USB XHCI HOST";
                    arkm6_usb_count++;
                    arkm6_driver_add(kind, name, (uint8_t)bus, (uint8_t)slot, (uint8_t)func, vendor, device, bar0, role);
                } else if (class_code == 0x04U && subclass == 0x03U) {
                    kind = ARKM6_DRIVER_HDA;
                    role = AMP_ROLE_IO;
                    name = "INTEL HDA AUDIO";
                    arkm6_audio_count++;
                    arkm6_driver_add(kind, name, (uint8_t)bus, (uint8_t)slot, (uint8_t)func, vendor, device, bar0, role);
                } else if (class_code == 0x04U && subclass == 0x01U) {
                    kind = ARKM6_DRIVER_AC97;
                    role = AMP_ROLE_IO;
                    name = "AC97 AUDIO";
                    arkm6_ac97_count++;
                    arkm6_driver_add(kind, name, (uint8_t)bus, (uint8_t)slot, (uint8_t)func, vendor, device, bar0 & ~3U, role);
                } else if (class_code == 0x02U) {
                    kind = ARKM6_DRIVER_NETWORK;
                    role = AMP_ROLE_NETWORK;
                    name = "PCI NETWORK";
                    arkm6_driver_add(kind, name, (uint8_t)bus, (uint8_t)slot, (uint8_t)func, vendor, device, bar0, role);
                } else if (class_code == 0x01U) {
                    kind = ARKM6_DRIVER_STORAGE;
                    role = AMP_ROLE_STORAGE;
                    name = "PCI STORAGE";
                    arkm6_driver_add(kind, name, (uint8_t)bus, (uint8_t)slot, (uint8_t)func, vendor, device, bar0, role);
                } else {
                    kind = ARKM6_DRIVER_UNKNOWN;
                    arkm6_device_add(class_code, subclass, prog_if, vendor, device, bar0, kind, role, name);
                    continue;
                }
                arkm6_device_add(class_code, subclass, prog_if, vendor, device, bar0, kind, role, name);
            }
        }
    }

    /* Register class services in the device registry; actual xHCI/HDA
     * programming occurs later through ARKM-X completion initialization. */
    if (arkm6_usb_count) {
        arkm6_driver_add(ARKM6_DRIVER_HID, "USB HID CLASS", 0, 0, 0, 0, 0, 0, AMP_ROLE_IO);
        arkm6_driver_add(ARKM6_DRIVER_USB_MASS, "USB MASS STORAGE CLASS", 0, 0, 0, 0, 0, 0, AMP_ROLE_STORAGE);
    }
}

void arkm6_init_processes(void) {
    arkm_rm_init();
    memset(arkm6_processes, 0, sizeof(arkm6_processes));
    memset(arkm6_threads, 0, sizeof(arkm6_threads));
    memset(arkm6_domains, 0, sizeof(arkm6_domains));
    memset(arkm6_vm_areas, 0, sizeof(arkm6_vm_areas));
    memset(arkm6_pipes, 0, sizeof(arkm6_pipes));
    arkm6_domains[0].id = 1U;
    arkm6_domains[0].parent_id = 0U;
    arkm6_domains[0].caps = ~0ULL;
    arkm6_domains[0].cpu_mask = ~0ULL;
    arkm6_domains[0].active = 1;
    strcpy(arkm6_domains[0].name, "system");
    advanced_security_attach_process((uint64_t)p4_table, 0U, 0U);
    arkm_boot_app_context.valid = 0;
    arkm6_register_process((uint64_t)p4_table, 0U, "ARKM-KERNEL", AMP_ROLE_SYSTEM);
}

void arkm6_init_drivers(void) {
    arkm6_driver_count = 0;
    arkm6_device_count = 0;
    arkm6_usb_count = 0;
    arkm6_audio_count = 0;
    arkm6_ac97_count = 0;
    arkm6_wifi_count = 0;
    arkm6_bluetooth_count = 0;
    arkm6_camera_count = 0;
    arkm6_printer_count = 0;
    memset(arkm6_devices, 0, sizeof(arkm6_devices));
    memset(arkm6_drivers, 0, sizeof(arkm6_drivers));
    arkm6_scan_device_bus();
    if (e1000_mmio_base) arkm6_driver_add(ARKM6_DRIVER_NETWORK, "E1000 NATIVE", 0, 0, 0, 0x8086U, 0x100EU, e1000_mmio_base, AMP_ROLE_NETWORK);
    if (hw_nvme_detected) arkm6_driver_add(ARKM6_DRIVER_STORAGE, "NATIVE NVME", 0, 0, 0, 0, 0, 0, AMP_ROLE_STORAGE);
    if (hw_ahci_detected) arkm6_driver_add(ARKM6_DRIVER_STORAGE, "NATIVE AHCI", 0, 0, 0, 0, 0, 0, AMP_ROLE_STORAGE);
}

void arkm6_init_security(void) {
    if (aegis_nxe_enabled) arkm6_feature_mask |= ARKM6_FEATURE_WX;
    if (aegis_smap_supported) arkm6_smap_ready = 1;
    arkm6_audit_record(ARKM6_EVT_SECURITY, 0x2100U, arkm6_feature_mask, aegis_smep_enabled | ((uint64_t)aegis_nxe_enabled << 1));
}

void arkm6_init_all(void) {
    if (!arkm_init_has(ARKM_INIT_PMM | ARKM_INIT_VMM | ARKM_INIT_SECURITY | ARKM_INIT_SCHED)) {
        arkm_init_fail(ARKM_INIT_ARKM6);
        return;
    }
    arkm6_init_processes();
    arkm6_init_security();
    arkm6_init_drivers();
    arkm_x_completion_init();
    if (amp_foundation.foundation_ready) {
        arkm6_feature_mask |= ARKM6_FEATURE_SMP_AWARE | ARKM6_FEATURE_AMP_AWARE;
    }
    arkm6_power_acpi_ready = (local_apic_base != 0) ? 1U : 0U;
    arkm6_event_push(ARKM6_EVT_GENERIC, ARKM6_ABI_MAJOR, ARKM6_ABI_MINOR);
    arkm6_audit_record(ARKM6_EVT_GENERIC, 0x2000U, arkm6_feature_mask, arkm6_driver_count);
    arkm_init_mark(ARKM_INIT_ARKM6);
}

int arkm6_path_arg(const char* cmd, char* out, size_t out_size) {
    if (!cmd || !out || !out_size) return 0;
    const char* p = cmd;
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    if (!*p) return 0;
    size_t i = 0;
    while (*p && *p != ' ' && i + 1U < out_size) out[i++] = *p++;
    out[i] = '\0';
    return i != 0;
}

int arkm6_two_args(const char* command, char* a, size_t asz, char* b, size_t bsz) {
    if (!command || !a || !b || asz < 2U || bsz < 2U) return 0;
    const char* p = command;
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    if (!*p) return 0;
    size_t ai = 0;
    while (*p && *p != ' ' && ai + 1U < asz) a[ai++] = *p++;
    a[ai] = '\0';
    while (*p == ' ') p++;
    if (!*p) return 0;
    size_t bi = 0;
    while (*p && *p != ' ' && bi + 1U < bsz) b[bi++] = *p++;
    b[bi] = '\0';
    return ai != 0U && bi != 0U;
}

int str_contains(const char* str, const char* sub) {
    if (!*sub) return 1;
    while (*str) {
        const char* s1 = str; 
        const char* s2 = sub;
        while (*s1 && *s2 && *s1 == *s2) { s1++; s2++; }
        if (!*s2) return 1; 
        str++;
    } 
    return 0;
}

int atoi(const char* str) {
    int result = 0; 
    while (*str >= '0' && *str <= '9') { 
        result = result * 10 + (*str - '0'); 
        str++; 
    } 
    return result;
}

void spin_lock(spinlock_t* lock) { 
    while (__sync_lock_test_and_set(lock, 1)) { 
        __asm__ volatile("pause"); 
    } 
}

void spin_unlock(spinlock_t* lock) { 
    __sync_lock_release(lock); 
}

void log_telemetry(uint8_t type, uint64_t data) {
    uint64_t flags;
    arkm_lock_irqsave(&telemetry_lock, &flags);
    uint32_t idx = telemetry_index % TELEMETRY_SIZE;
    telemetry_bus[idx].event_type = type; 
    telemetry_bus[idx].data = data;
    telemetry_bus[idx].timestamp = timer_ticks; 
    telemetry_index++;
    arkm_unlock_irqrestore(&telemetry_lock, flags);
}

uint64_t calculate_checksum(uint8_t* start, size_t length) {
    uint64_t sum = 0;
    for (size_t i = 0; i < length; i++) { sum += start[i]; }
    return sum;
}

uint32_t advanced_checksum32(const uint8_t* p, size_t n) {
    uint32_t x = 2166136261U;
    for (size_t i = 0; i < n; i++) x = (x ^ p[i]) * 16777619U;
    return x;
}

void advanced_trace(uint16_t type, uint64_t a, uint64_t b) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_trace_lock, &flags);
    uint32_t idx = advanced_trace_head++ % ADV_TRACE_SIZE;
    advanced_trace_buffer[idx].tick = timer_ticks;
    advanced_trace_buffer[idx].type = type;
    advanced_trace_buffer[idx].cpu = (uint16_t)get_core_id();
    advanced_trace_buffer[idx].task = current_task_idx;
    advanced_trace_buffer[idx].a = a;
    advanced_trace_buffer[idx].b = b;
    arkm_unlock_irqrestore(&advanced_trace_lock, flags);
}
