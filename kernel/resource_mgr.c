#include "arkm/kernel.h"

volatile uint64_t arkm_sched_last_cycles[32];

arkm_resource_account_t arkm_resource_accounts[ARKM6_MAX_PROCESSES];

arkm_rm_domain_account_t arkm_rm_domains[ARKM_RM_DOMAIN_SLOTS];

spinlock_t arkm_resource_lock = 0;

volatile uint64_t advanced_reclaim_runs = 0U;

volatile uint64_t advanced_reclaimed_pages = 0U;

volatile uint64_t advanced_reclaimed_cache_pages = 0U;

volatile uint64_t advanced_reclaim_failures = 0U;

uint32_t arkm_resource_generation = 1U;

volatile uint8_t arkm_resource_ready = 0U;

uint64_t arkm_rm_sat_add(uint64_t a, uint64_t b) {
    return UINT64_MAX - a < b ? UINT64_MAX : a + b;
}

uint64_t arkm_rm_domain_usage_locked(uint32_t domain_id, uint32_t resource) {
    uint64_t total = 0U;
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        const arkm_resource_account_t* a = &arkm_resource_accounts[i];
        if (a->version != ARKM_RM_VERSION || a->state == 0U ||
            a->domain_id != domain_id) continue;
        uint64_t value = 0U;
        switch (resource) {
            case ARKM_RM_MEMORY: value = arkm_rm_sat_add(a->memory_current, a->memory_reserved); break;
            case ARKM_RM_STORAGE: value = arkm_rm_sat_add(a->storage_current, a->storage_reserved); break;
            case ARKM_RM_HANDLES: value = arkm_rm_sat_add(a->open_handles, a->reservations[0]); break;
            case ARKM_RM_IPC: value = arkm_rm_sat_add(a->ipc_channels, a->reservations[1]); break;
            case ARKM_RM_DMA: value = arkm_rm_sat_add(a->dma_buffers, a->reservations[2]); break;
            case ARKM_RM_CHILDREN: value = arkm_rm_sat_add(a->child_processes, a->reservations[3]); break;
            case ARKM_RM_SOCKETS: value = arkm_rm_sat_add(a->open_sockets, a->reservations[4]); break;
            default: return UINT64_MAX;
        }
        total = arkm_rm_sat_add(total, value);
    }
    return total;
}

uint64_t* arkm_rm_domain_limit_locked(uint32_t domain_id, uint32_t resource) {
    if (!domain_id || domain_id >= ARKM_RM_DOMAIN_SLOTS || !arkm_rm_domains[domain_id].active) return NULL;
    arkm_rm_domain_account_t* d = &arkm_rm_domains[domain_id];
    switch (resource) {
        case ARKM_RM_MEMORY: return &d->memory_limit;
        case ARKM_RM_STORAGE: return &d->storage_limit;
        case ARKM_RM_HANDLES: return &d->handles_limit;
        case ARKM_RM_IPC: return &d->ipc_limit;
        case ARKM_RM_DMA: return &d->dma_limit;
        case ARKM_RM_CHILDREN: return &d->children_limit;
        case ARKM_RM_SOCKETS: return &d->sockets_limit;
        default: return NULL;
    }
}

uint32_t arkm_rm_pressure_action(uint32_t resource) {
    /* Fixed, non-destructive failure policy: no resource request may trigger
     * an implicit process kill, driver reset, or filesystem mutation. */
    return resource == ARKM_RM_IPC ? ARKM_RM_ACTION_BACKPRESSURE : ARKM_RM_ACTION_REJECT;
}

void arkm_rm_note_denial_locked(arkm_resource_account_t* a, uint32_t resource) {
    if (!a) return;
    if (a->quota_failures != UINT64_MAX) a->quota_failures++;
    if (a->pressure_denials != UINT64_MAX) a->pressure_denials++;
    a->last_denied_resource = resource;
    a->last_pressure_action = arkm_rm_pressure_action(resource);
}

void arkm_rm_init(void) {
    arkm_tsc_init();
    memset(arkm_resource_accounts, 0, sizeof(arkm_resource_accounts));
    memset(arkm_rm_domains, 0, sizeof(arkm_rm_domains));
    for (uint32_t i = 1U; i < ARKM_RM_DOMAIN_SLOTS; ++i) {
        arkm_rm_domains[i].id = i;
        arkm_rm_domains[i].memory_limit = ARKM_RM_LIMIT_UNLIMITED;
        arkm_rm_domains[i].storage_limit = ARKM_RM_LIMIT_UNLIMITED;
        arkm_rm_domains[i].handles_limit = ARKM_RM_LIMIT_UNLIMITED;
        arkm_rm_domains[i].ipc_limit = ARKM_RM_LIMIT_UNLIMITED;
        arkm_rm_domains[i].dma_limit = ARKM_RM_LIMIT_UNLIMITED;
        arkm_rm_domains[i].children_limit = ARKM_RM_LIMIT_UNLIMITED;
        arkm_rm_domains[i].sockets_limit = ARKM_RM_LIMIT_UNLIMITED;
    }
    arkm_rm_domains[1U].active = 1U;
    arkm_resource_lock = 0;
    arkm_resource_generation = 1U;
    arkm_resource_ready = 1U;
}

uint64_t arkm_rm_read_tsc(void) {
    uint64_t now = arkm_tsc_read_raw();
    int slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (slot_i >= 0 && slot_i < 32) {
        uint32_t slot = (uint32_t)slot_i;
        if (__atomic_load_n(&arkm_tsc_core_offset_valid[slot], __ATOMIC_ACQUIRE)) {
            int64_t offset = __atomic_load_n(&arkm_tsc_core_offset[slot], __ATOMIC_RELAXED);
            if (offset >= 0) now = now >= (uint64_t)offset ? now - (uint64_t)offset : 0U;
            else now = UINT64_MAX - now < (uint64_t)(-offset) ? UINT64_MAX : now + (uint64_t)(-offset);
        }
        uint64_t previous = __atomic_load_n(&arkm_tsc_diagnostics.per_core_last[slot], __ATOMIC_RELAXED);
        if (previous != 0U && now < previous)
            __atomic_fetch_add(&arkm_tsc_diagnostics.regression_count, 1U, __ATOMIC_RELAXED);
        __atomic_store_n(&arkm_tsc_diagnostics.per_core_last[slot], now, __ATOMIC_RELAXED);
        __atomic_fetch_add(&arkm_tsc_diagnostics.per_core_samples[slot], 1U, __ATOMIC_RELAXED);
    }
    return now;
}

uint32_t arkm_rm_generation_for_pid(uint32_t pid) {
    uint32_t generation = 0U;
    if (!arkm_resource_ready || !pid) return 0U;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    if (a) generation = a->generation;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    return generation;
}

void arkm_rm_user_enter(void) {
    if (!arkm_resource_ready) return;
    uint64_t cr3 = 0U;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    uint32_t pid = arkm6_current_pid_fast();
    if (!pid || !cr3) return;
    int slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (slot_i < 0 || slot_i >= 32) return;
    uint64_t now = arkm_rm_read_tsc();
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    if (a && a->cr3 == cr3 && a->state == ARKM_RM_STATE_ACTIVE)
        a->cpu_core_last_tsc[(uint32_t)slot_i] = now;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_user_leave(void) {
    if (!arkm_resource_ready) return;
    uint64_t cr3 = 0U;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    uint32_t pid = arkm6_current_pid_fast();
    if (!pid || !cr3) return;
    int slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (slot_i < 0 || slot_i >= 32) return;
    uint32_t slot = (uint32_t)slot_i;
    uint64_t now = arkm_rm_read_tsc();
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    if (a && a->cr3 == cr3 && a->state == ARKM_RM_STATE_ACTIVE) {
        uint64_t last = a->cpu_core_last_tsc[slot];
        a->cpu_core_last_tsc[slot] = 0U;
        if (last && now >= last) {
            uint64_t delta = now - last;
            a->cpu_time_cycles = UINT64_MAX - a->cpu_time_cycles < delta ? UINT64_MAX : a->cpu_time_cycles + delta;
            a->cpu_core_cycles[slot] = UINT64_MAX - a->cpu_core_cycles[slot] < delta ? UINT64_MAX : a->cpu_core_cycles[slot] + delta;
            a->cpu_last_slot = slot;
            if (a->domain_id && a->domain_id < ARKM_RM_DOMAIN_SLOTS &&
                arkm_rm_domains[a->domain_id].active) {
                arkm_rm_domain_account_t* d = &arkm_rm_domains[a->domain_id];
                d->cpu_time_cycles = arkm_rm_sat_add(d->cpu_time_cycles, delta);
                if (d->cpu_quota_cycles && d->cpu_period_cycles) {
                    if (!d->cpu_period_start_tsc || now < d->cpu_period_start_tsc ||
                        now - d->cpu_period_start_tsc >= d->cpu_period_cycles) {
                        d->cpu_period_start_tsc = now;
                        d->cpu_period_used = 0U;
                        d->cpu_quota_exceeded = 0U;
                    }
                    d->cpu_period_used = arkm_rm_sat_add(d->cpu_period_used, delta);
                    if (d->cpu_period_used > d->cpu_quota_cycles && !d->cpu_quota_exceeded) {
                        d->cpu_quota_exceeded = 1U;
                        if (d->cpu_overruns != UINT64_MAX) d->cpu_overruns++;
                    }
                }
            }
            if (a->cpu_cycle_quota && a->cpu_cycle_period) {
                if (!a->cpu_period_start_tsc || now < a->cpu_period_start_tsc ||
                    now - a->cpu_period_start_tsc >= a->cpu_cycle_period) {
                    a->cpu_period_start_tsc = now;
                    a->cpu_period_used = 0U;
                    a->cpu_quota_exceeded = 0U;
                }
                a->cpu_period_used = UINT64_MAX - a->cpu_period_used < delta ? UINT64_MAX : a->cpu_period_used + delta;
                if (a->cpu_period_used > a->cpu_cycle_quota && !a->cpu_quota_exceeded) {
                    a->cpu_quota_exceeded = 1U;
                    a->cpu_overruns++;
                }
            }
        }
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

int arkm_rm_cpu_throttled(uint32_t pid) {
    int throttled = 0;
    if (!arkm_resource_ready || !pid) return 0;
    uint64_t now = arkm_rm_read_tsc();
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    if (a && a->cpu_cycle_quota && a->cpu_cycle_period) {
        if (!a->cpu_period_start_tsc || now < a->cpu_period_start_tsc ||
            now - a->cpu_period_start_tsc >= a->cpu_cycle_period) {
            a->cpu_period_start_tsc = now;
            a->cpu_period_used = 0U;
            a->cpu_quota_exceeded = 0U;
        } else if (a->cpu_quota_exceeded) {
            throttled = 1;
        }
    }
    if (a && a->domain_id && a->domain_id < ARKM_RM_DOMAIN_SLOTS) {
        arkm_rm_domain_account_t* d = &arkm_rm_domains[a->domain_id];
        if (d->active && d->cpu_quota_cycles && d->cpu_period_cycles) {
            if (!d->cpu_period_start_tsc || now < d->cpu_period_start_tsc ||
                now - d->cpu_period_start_tsc >= d->cpu_period_cycles) {
                d->cpu_period_start_tsc = now;
                d->cpu_period_used = 0U;
                d->cpu_quota_exceeded = 0U;
            } else if (d->cpu_quota_exceeded) {
                throttled = 1;
            }
        }
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    return throttled;
}

int arkm_rm_attach(uint32_t slot, uint32_t pid, uint64_t cr3,
                          uint32_t domain_id, uint64_t capabilities,
                          uint32_t* out_generation) {
    if (!arkm_resource_ready || slot >= ARKM6_MAX_PROCESSES || !pid || !cr3)
        return 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = &arkm_resource_accounts[slot];
    memset(a, 0, sizeof(*a));
    a->version = ARKM_RM_VERSION;
    a->pid = pid;
    a->cr3 = cr3;
    a->domain_id = domain_id;
    a->generation = arkm_resource_generation++;
    if (a->generation == 0U) a->generation = arkm_resource_generation++;
    if (out_generation) *out_generation = a->generation;
    a->capability_mask = capabilities;
    a->cpu_cycle_quota = 0U;
    a->cpu_cycle_period = 0U;
    a->cpu_affinity_mask = amp_foundation.schedulable_mask ? amp_foundation.schedulable_mask : 1ULL;
    a->cpu_priority_class = ARKM_RM_PRIORITY_BEST_EFFORT;
    a->memory_limit = ARKM_RM_LIMIT_UNLIMITED;
    a->storage_limit = ARKM_RM_LIMIT_UNLIMITED;
    a->io_bandwidth_limit = ARKM_RM_LIMIT_UNLIMITED;
    a->network_bandwidth_limit = ARKM_RM_LIMIT_UNLIMITED;
    a->open_handles_limit = ARKM_RM_DEFAULT_HANDLES;
    a->ipc_channels_limit = ARKM_RM_DEFAULT_IPC;
    a->dma_buffers_limit = ARKM_RM_DEFAULT_DMA;
    a->child_processes_limit = ARKM_RM_DEFAULT_CHILDREN;
    a->open_sockets_limit = 8U;
    a->state = ARKM_RM_STATE_ACTIVE;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    return 1;
}

int arkm_rm_reserve_identity(uint32_t pid, uint32_t generation,
                                    uint32_t resource, uint64_t amount) {
    if (!amount) return 1;
    if (!arkm_resource_ready) return 1;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (!a || a->state != ARKM_RM_STATE_ACTIVE) {
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
        return 0;
    }
    uint64_t *current = NULL, *reserved = NULL, *limit = NULL;
    switch (resource) {
        case ARKM_RM_MEMORY: current=&a->memory_current; reserved=&a->memory_reserved; limit=&a->memory_limit; break;
        case ARKM_RM_STORAGE: current=&a->storage_current; reserved=&a->storage_reserved; limit=&a->storage_limit; break;
        case ARKM_RM_HANDLES: current=&a->open_handles; reserved=&a->reservations[0]; limit=&a->open_handles_limit; break;
        case ARKM_RM_IPC: current=&a->ipc_channels; reserved=&a->reservations[1]; limit=&a->ipc_channels_limit; break;
        case ARKM_RM_DMA: current=&a->dma_buffers; reserved=&a->reservations[2]; limit=&a->dma_buffers_limit; break;
        case ARKM_RM_CHILDREN: current=&a->child_processes; reserved=&a->reservations[3]; limit=&a->child_processes_limit; break;
        case ARKM_RM_SOCKETS: current=&a->open_sockets; reserved=&a->reservations[4]; limit=&a->open_sockets_limit; break;
        default: arkm_unlock_irqrestore(&arkm_resource_lock, irq); return 0;
    }
    uint64_t domain_limit = ARKM_RM_LIMIT_UNLIMITED;
    uint64_t* domain_limit_ptr = arkm_rm_domain_limit_locked(a->domain_id, resource);
    if (domain_limit_ptr) domain_limit = *domain_limit_ptr;
    uint64_t domain_used = arkm_rm_domain_usage_locked(a->domain_id, resource);
    if (*current > *limit || *reserved > *limit - *current ||
        amount > *limit - *current - *reserved ||
        domain_used > domain_limit || amount > domain_limit - domain_used) {
        arkm_rm_note_denial_locked(a, resource);
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
        return 0;
    }
    *reserved += amount;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    return 1;
}

void arkm_rm_commit_identity(uint32_t pid, uint32_t generation,
                                    uint32_t resource, uint64_t amount) {
    if (!amount || !arkm_resource_ready) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (a && a->state == ARKM_RM_STATE_ACTIVE) {
        uint64_t *current=NULL, *reserved=NULL, *peak=NULL;
        switch (resource) {
            case ARKM_RM_MEMORY: current=&a->memory_current; reserved=&a->memory_reserved; peak=&a->memory_peak; break;
            case ARKM_RM_STORAGE: current=&a->storage_current; reserved=&a->storage_reserved; break;
            case ARKM_RM_HANDLES: current=&a->open_handles; reserved=&a->reservations[0]; break;
            case ARKM_RM_IPC: current=&a->ipc_channels; reserved=&a->reservations[1]; break;
            case ARKM_RM_DMA: current=&a->dma_buffers; reserved=&a->reservations[2]; break;
            case ARKM_RM_CHILDREN: current=&a->child_processes; reserved=&a->reservations[3]; break;
            case ARKM_RM_SOCKETS: current=&a->open_sockets; reserved=&a->reservations[4]; break;
            default: break;
        }
        if (current && reserved) {
            if (*reserved < amount || UINT64_MAX - *current < amount) {
                a->release_errors++;
                arkm_prod_state.invariant_failures++;
            } else {
                *reserved -= amount;
                *current += amount;
                if (peak && *current > *peak) *peak = *current;
            }
        }
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_cancel_identity(uint32_t pid, uint32_t generation,
                                    uint32_t resource, uint64_t amount) {
    if (!amount || !arkm_resource_ready) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (a) {
        uint64_t* reserved = NULL;
        switch (resource) {
            case ARKM_RM_MEMORY: reserved=&a->memory_reserved; break;
            case ARKM_RM_STORAGE: reserved=&a->storage_reserved; break;
            case ARKM_RM_HANDLES: reserved=&a->reservations[0]; break;
            case ARKM_RM_IPC: reserved=&a->reservations[1]; break;
            case ARKM_RM_DMA: reserved=&a->reservations[2]; break;
            case ARKM_RM_CHILDREN: reserved=&a->reservations[3]; break;
            case ARKM_RM_SOCKETS: reserved=&a->reservations[4]; break;
            default: break;
        }
        if (reserved) {
            if (*reserved < amount) {
                a->release_errors++;
                arkm_prod_state.invariant_failures++;
            } else *reserved -= amount;
        }
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

int arkm_rm_reserve(uint32_t pid, uint32_t resource, uint64_t amount) {
    uint32_t generation = arkm_rm_generation_for_pid(pid);
    return arkm_rm_reserve_identity(pid, generation, resource, amount);
}

void arkm_rm_commit(uint32_t pid, uint32_t resource, uint64_t amount) {
    uint32_t generation = arkm_rm_generation_for_pid(pid);
    arkm_rm_commit_identity(pid, generation, resource, amount);
}

void arkm_rm_cancel(uint32_t pid, uint32_t resource, uint64_t amount) {
    uint32_t generation = arkm_rm_generation_for_pid(pid);
    arkm_rm_cancel_identity(pid, generation, resource, amount);
}

void arkm_rm_release(uint32_t pid, uint32_t resource, uint64_t amount) {
    if (!amount || !arkm_resource_ready) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    if (a) {
        uint64_t* current = NULL;
        switch (resource) {
            case ARKM_RM_MEMORY: current=&a->memory_current; break;
            case ARKM_RM_STORAGE: current=&a->storage_current; break;
            case ARKM_RM_HANDLES: current=&a->open_handles; break;
            case ARKM_RM_IPC: current=&a->ipc_channels; break;
            case ARKM_RM_DMA: current=&a->dma_buffers; break;
            case ARKM_RM_CHILDREN: current=&a->child_processes; break;
            case ARKM_RM_SOCKETS: current=&a->open_sockets; break;
            default: break;
        }
        if (current) {
            if (*current < amount) {
                a->release_errors++;
                arkm_prod_state.invariant_failures++;
            } else *current -= amount;
        }
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_release_identity(uint32_t pid, uint32_t generation,
                                     uint32_t resource, uint64_t amount) {
    if (!amount || !arkm_resource_ready || !pid || !generation) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (a) {
        uint64_t* current = NULL;
        switch (resource) {
            case ARKM_RM_MEMORY: current = &a->memory_current; break;
            case ARKM_RM_STORAGE: current = &a->storage_current; break;
            case ARKM_RM_HANDLES: current = &a->open_handles; break;
            case ARKM_RM_IPC: current = &a->ipc_channels; break;
            case ARKM_RM_DMA: current = &a->dma_buffers; break;
            case ARKM_RM_CHILDREN: current = &a->child_processes; break;
            case ARKM_RM_SOCKETS: current = &a->open_sockets; break;
            default: break;
        }
        if (current) {
            if (*current < amount) {
                a->release_errors++;
                arkm_prod_state.invariant_failures++;
            } else {
                *current -= amount;
            }
        }
    } else {
        /* A stale owner identity is an accounting fault, never a release
         * against a newer process which reused the same PID. */
        arkm_prod_state.invariant_failures++;
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_io_identity(uint32_t pid, uint32_t generation,
                                uint64_t read_bytes, uint64_t write_bytes) {
    if (!arkm_resource_ready || !pid || !generation) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (a) {
        a->io_read_bytes = UINT64_MAX - a->io_read_bytes < read_bytes ? UINT64_MAX : a->io_read_bytes + read_bytes;
        a->io_write_bytes = UINT64_MAX - a->io_write_bytes < write_bytes ? UINT64_MAX : a->io_write_bytes + write_bytes;
    } else {
        __atomic_fetch_add(&arkm_prod_state.invariant_failures, 1U, __ATOMIC_RELAXED);
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_network_identity(uint32_t pid, uint32_t generation,
                                     uint64_t rx_bytes, uint64_t tx_bytes) {
    if (!arkm_resource_ready || !pid || !generation) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (a) {
        a->network_rx_bytes = UINT64_MAX - a->network_rx_bytes < rx_bytes ? UINT64_MAX : a->network_rx_bytes + rx_bytes;
        a->network_tx_bytes = UINT64_MAX - a->network_tx_bytes < tx_bytes ? UINT64_MAX : a->network_tx_bytes + tx_bytes;
    } else {
        __atomic_fetch_add(&arkm_prod_state.invariant_failures, 1U, __ATOMIC_RELAXED);
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

uint64_t arkm_rm_sat_add_u64(uint64_t a, uint64_t b) {
    return UINT64_MAX - a < b ? UINT64_MAX : a + b;
}

int arkm_rm_periodic_admit(uint32_t pid, uint32_t generation,
                                  uint32_t kind, uint64_t bytes) {
    if (!arkm_resource_ready || !pid || !generation) return 1;
    if (kind != ARKM_RM_PERIODIC_IO && kind != ARKM_RM_PERIODIC_NETWORK) return 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (!a) {
        __atomic_fetch_add(&arkm_prod_state.invariant_failures, 1U, __ATOMIC_RELAXED);
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
        return 0;
    }
    uint64_t now = __atomic_load_n(&timer_ticks, __ATOMIC_RELAXED);
    arkm_rm_domain_account_t* d = NULL;
    if (a->domain_id > 0U && a->domain_id < ARKM_RM_DOMAIN_SLOTS &&
        arkm_rm_domains[a->domain_id].active) d = &arkm_rm_domains[a->domain_id];

    uint64_t *proc_bytes_used, *proc_ops_used, *proc_start;
    uint64_t proc_bytes_limit, proc_ops_limit;
    uint32_t proc_period;
    uint64_t *dom_bytes_used = NULL, *dom_ops_used = NULL, *dom_start = NULL;
    uint64_t dom_bytes_limit = 0U, dom_ops_limit = 0U;
    uint32_t dom_period = 0U;
    if (kind == ARKM_RM_PERIODIC_IO) {
        proc_bytes_used = &a->io_bytes_period_used; proc_ops_used = &a->io_ops_period_used;
        proc_start = &a->io_period_start_tick; proc_bytes_limit = a->io_bytes_limit_period;
        proc_ops_limit = a->io_ops_limit_period; proc_period = a->io_period_ticks;
        if (d) { dom_bytes_used = &d->io_bytes_period_used; dom_ops_used = &d->io_ops_period_used;
            dom_start = &d->io_period_start_tick; dom_bytes_limit = d->io_bytes_limit_period;
            dom_ops_limit = d->io_ops_limit_period; dom_period = d->io_period_ticks; }
    } else {
        proc_bytes_used = &a->network_bytes_period_used; proc_ops_used = &a->network_ops_period_used;
        proc_start = &a->network_period_start_tick; proc_bytes_limit = a->network_bytes_limit_period;
        proc_ops_limit = a->network_ops_limit_period; proc_period = a->network_period_ticks;
        if (d) { dom_bytes_used = &d->network_bytes_period_used; dom_ops_used = &d->network_ops_period_used;
            dom_start = &d->network_period_start_tick; dom_bytes_limit = d->network_bytes_limit_period;
            dom_ops_limit = d->network_ops_limit_period; dom_period = d->network_period_ticks; }
    }

    if (proc_period != 0U) {
        if (*proc_start == 0U || now < *proc_start || now - *proc_start >= proc_period) {
            *proc_start = now; *proc_bytes_used = 0U; *proc_ops_used = 0U;
        }
    }
    if (dom_period != 0U && dom_bytes_used && dom_ops_used && dom_start) {
        if (*dom_start == 0U || now < *dom_start || now - *dom_start >= dom_period) {
            *dom_start = now; *dom_bytes_used = 0U; *dom_ops_used = 0U;
        }
    }
    uint64_t op_next = arkm_rm_sat_add_u64(*proc_ops_used, 1U);
    uint64_t byte_next = arkm_rm_sat_add_u64(*proc_bytes_used, bytes);
    int denied = (proc_bytes_limit && byte_next > proc_bytes_limit) ||
                 (proc_ops_limit && op_next > proc_ops_limit);
    if (!denied && d && dom_bytes_used && dom_ops_used) {
        uint64_t dom_op_next = arkm_rm_sat_add_u64(*dom_ops_used, 1U);
        uint64_t dom_byte_next = arkm_rm_sat_add_u64(*dom_bytes_used, bytes);
        denied = (dom_bytes_limit && dom_byte_next > dom_bytes_limit) ||
                 (dom_ops_limit && dom_op_next > dom_ops_limit);
    }
    if (denied) {
        if (kind == ARKM_RM_PERIODIC_IO) { if (a->io_denials != UINT64_MAX) a->io_denials++; }
        else { if (a->network_denials != UINT64_MAX) a->network_denials++; }
        arkm_rm_note_denial_locked(a, kind == ARKM_RM_PERIODIC_IO ? ARKM_RM_STORAGE : ARKM_RM_SOCKETS);
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
        return 0;
    }
    *proc_bytes_used = byte_next; *proc_ops_used = op_next;
    if (d && dom_bytes_used && dom_ops_used) {
        *dom_bytes_used = arkm_rm_sat_add_u64(*dom_bytes_used, bytes);
        *dom_ops_used = arkm_rm_sat_add_u64(*dom_ops_used, 1U);
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    return 1;
}

int arkm_rm_domain_configure(uint32_t domain_id, uint64_t memory_pages) {
    if (!arkm_resource_ready || !domain_id || domain_id >= ARKM_RM_DOMAIN_SLOTS) return 0;
    uint64_t limit = ARKM_RM_LIMIT_UNLIMITED;
    if (memory_pages && memory_pages <= (UINT64_MAX / PAGE_SIZE))
        limit = memory_pages * PAGE_SIZE;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_rm_domain_account_t* d = &arkm_rm_domains[domain_id];
    uint64_t used = arkm_rm_domain_usage_locked(domain_id, ARKM_RM_MEMORY);
    if (used > limit) {
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
        return 0;
    }
    d->id = domain_id;
    d->active = 1U;
    d->memory_limit = limit;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    return 1;
}

int arkm_rm_set_domain(uint32_t pid, uint32_t domain_id, uint64_t memory_pages) {
    if (!arkm_resource_ready || !domain_id || domain_id >= ARKM_RM_DOMAIN_SLOTS) return 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    arkm_rm_domain_account_t* d = &arkm_rm_domains[domain_id];
    if (!a || !d->active || a->state != ARKM_RM_STATE_ACTIVE) {
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
        return 0;
    }
    uint64_t domain_limit = d->memory_limit;
    if (memory_pages && memory_pages <= (UINT64_MAX / PAGE_SIZE))
        domain_limit = (uint64_t)memory_pages * PAGE_SIZE;
    uint64_t used = arkm_rm_domain_usage_locked(domain_id, ARKM_RM_MEMORY);
    if (a->domain_id != domain_id)
        used = arkm_rm_sat_add(used, arkm_rm_sat_add(a->memory_current, a->memory_reserved));
    if (used > domain_limit) {
        arkm_rm_note_denial_locked(a, ARKM_RM_MEMORY);
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
        return 0;
    }
    d->memory_limit = domain_limit;
    a->domain_id = domain_id;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    return 1;
}

void arkm_rm_capabilities(uint32_t pid, uint64_t caps) {
    if (!arkm_resource_ready) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    if (a) a->capability_mask = caps;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_fault(uint32_t pid) {
    if (!arkm_resource_ready) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    if (a) a->fault_count++;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_format_u64(uint64_t value, char* out) {
    char digits[24];
    uint32_t count = 0U;
    if (!out) return;
    if (value == 0U) { out[0] = '0'; out[1] = '\0'; return; }
    while (value != 0U && count < sizeof(digits)) {
        digits[count++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    uint32_t pos = 0U;
    while (count != 0U) out[pos++] = digits[--count];
    out[pos] = '\0';
}

void arkm_rm_report_current(void) {
    uint32_t pid = arkm6_current_pid_fast();
    arkm_resource_account_t snapshot;
    memset(&snapshot, 0, sizeof(snapshot));
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_locked(pid);
    if (a) snapshot = *a;
    uint64_t domain_memory = 0U, domain_storage = 0U;
    uint64_t domain_handles = 0U, domain_ipc = 0U, domain_dma = 0U;
    uint64_t domain_children = 0U, domain_sockets = 0U;
    arkm_rm_domain_account_t domain_snapshot;
    memset(&domain_snapshot, 0, sizeof(domain_snapshot));
    if (a && a->domain_id > 0U && a->domain_id < ARKM_RM_DOMAIN_SLOTS &&
        arkm_rm_domains[a->domain_id].active) {
        domain_snapshot = arkm_rm_domains[a->domain_id];
        domain_memory = arkm_rm_domain_usage_locked(a->domain_id, ARKM_RM_MEMORY);
        domain_storage = arkm_rm_domain_usage_locked(a->domain_id, ARKM_RM_STORAGE);
        domain_handles = arkm_rm_domain_usage_locked(a->domain_id, ARKM_RM_HANDLES);
        domain_ipc = arkm_rm_domain_usage_locked(a->domain_id, ARKM_RM_IPC);
        domain_dma = arkm_rm_domain_usage_locked(a->domain_id, ARKM_RM_DMA);
        domain_children = arkm_rm_domain_usage_locked(a->domain_id, ARKM_RM_CHILDREN);
        domain_sockets = arkm_rm_domain_usage_locked(a->domain_id, ARKM_RM_SOCKETS);
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
    if (!snapshot.pid) {
        arkm6_luna_shell_line("RESOURCE ACCOUNT: ", "NOT ATTACHED");
        return;
    }
    char n[24];
    itoa_dec(snapshot.pid, n); arkm6_luna_shell_line("RESOURCE PID: ", n);
    itoa_dec(snapshot.generation, n); arkm6_luna_shell_line("PROCESS GENERATION: ", n);
    itoa_dec(snapshot.domain_id, n); arkm6_luna_shell_line("RESOURCE DOMAIN: ", n);
    itoa_dec(snapshot.state, n); arkm6_luna_shell_line("ACCOUNT LIFECYCLE STATE: ", n);
    arkm_rm_format_u64(snapshot.memory_current / 1024U, n); arkm6_luna_shell_line("MEMORY CURRENT KB: ", n);
    arkm_rm_format_u64(snapshot.memory_peak / 1024U, n); arkm6_luna_shell_line("MEMORY PEAK KB: ", n);
    itoa_dec(snapshot.open_handles, n); arkm6_luna_shell_line("OPEN LUNA HANDLES: ", n);
    itoa_dec(snapshot.ipc_channels, n); arkm6_luna_shell_line("IPC CHANNELS: ", n);
    itoa_dec(snapshot.dma_buffers, n); arkm6_luna_shell_line("DMA REGISTRATIONS: ", n);
    itoa_dec(snapshot.open_sockets, n); arkm6_luna_shell_line("OPEN SOCKETS: ", n);
    arkm_rm_format_u64(snapshot.io_read_bytes, n); arkm6_luna_shell_line("STORAGE READ BYTES: ", n);
    arkm_rm_format_u64(snapshot.io_write_bytes, n); arkm6_luna_shell_line("STORAGE WRITE BYTES: ", n);
    arkm_rm_format_u64(snapshot.network_rx_bytes, n); arkm6_luna_shell_line("NETWORK RX BYTES: ", n);
    arkm_rm_format_u64(snapshot.network_tx_bytes, n); arkm6_luna_shell_line("NETWORK TX BYTES: ", n);
    arkm_rm_format_u64(snapshot.network_bytes_period_used, n); arkm6_luna_shell_line("NETWORK PERIOD BYTES: ", n);
    arkm_rm_format_u64(snapshot.network_ops_period_used, n); arkm6_luna_shell_line("NETWORK PERIOD OPS: ", n);
    arkm_rm_format_u64(snapshot.io_bytes_period_used, n); arkm6_luna_shell_line("IO PERIOD BYTES: ", n);
    arkm_rm_format_u64(snapshot.io_ops_period_used, n); arkm6_luna_shell_line("IO PERIOD OPS: ", n);
    arkm_rm_format_u64(snapshot.network_bytes_limit_period, n); arkm6_luna_shell_line("NETWORK BYTE LIMIT/PERIOD: ", n);
    arkm_rm_format_u64(snapshot.network_ops_limit_period, n); arkm6_luna_shell_line("NETWORK OP LIMIT/PERIOD: ", n);
    arkm_rm_format_u64(snapshot.io_bytes_limit_period, n); arkm6_luna_shell_line("IO BYTE LIMIT/PERIOD: ", n);
    arkm_rm_format_u64(snapshot.io_ops_limit_period, n); arkm6_luna_shell_line("IO OP LIMIT/PERIOD: ", n);
    itoa_dec(snapshot.quota_failures, n); arkm6_luna_shell_line("QUOTA DENIALS: ", n);
    arkm_rm_format_u64(snapshot.cpu_time_cycles, n); arkm6_luna_shell_line("CPU TIME TSC CYCLES: ", n);
    arkm_rm_format_u64(snapshot.cpu_period_used, n); arkm6_luna_shell_line("CPU PERIOD CYCLES: ", n);
    arkm_rm_format_u64(snapshot.cpu_overruns, n); arkm6_luna_shell_line("CPU QUOTA OVERRUNS: ", n);
    itoa_dec(snapshot.cpu_priority_class, n); arkm6_luna_shell_line("CPU PRIORITY CLASS: ", n);
    for (uint32_t core = 0U; core < smp_online_count && core < 32U; ++core) {
        char core_label[40] = "CPU CORE ";
        char core_number[16];
        uint32_t pos = 9U;
        itoa_dec(core, core_number);
        for (uint32_t j = 0U; core_number[j] && pos + 1U < sizeof(core_label); ++j)
            core_label[pos++] = core_number[j];
        const char suffix[] = " TSC CYCLES: ";
        for (uint32_t j = 0U; suffix[j] && pos + 1U < sizeof(core_label); ++j)
            core_label[pos++] = suffix[j];
        core_label[pos] = '\0';
        arkm_rm_format_u64(snapshot.cpu_core_cycles[core], n);
        arkm6_luna_shell_line(core_label, n);
    }
    uint32_t sched_slot = 0U;
    int sched_slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (sched_slot_i >= 0 && sched_slot_i < 32) sched_slot = (uint32_t)sched_slot_i;
    arkm_rm_format_u64(__atomic_load_n(&arkm_sched_last_cycles[sched_slot], __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("SCHEDULER LAST LATENCY TSC CYCLES: ", n);
    arkm_rm_format_u64(__atomic_load_n(&arkm_sched_max_cycles[sched_slot], __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("SCHEDULER MAX LATENCY TSC CYCLES: ", n);
    arkm6_luna_shell_line("SCHEDULER METRIC SCOPE: ", "KERNEL-WORKER DISPATCH ONLY; NOT RING-3 PREEMPTION");
    arkm_rm_format_u64(snapshot.pressure_denials, n); arkm6_luna_shell_line("RESOURCE PRESSURE DENIALS: ", n);
    itoa_dec(snapshot.last_denied_resource, n); arkm6_luna_shell_line("LAST DENIED RESOURCE ID: ", n);
    itoa_dec(snapshot.last_pressure_action, n); arkm6_luna_shell_line("LAST PRESSURE ACTION: ", n);
    itoa_hex(snapshot.cpu_affinity_mask, n); arkm6_luna_shell_line("CPU AFFINITY MASK: ", n);
    arkm6_luna_shell_line("CPU QUOTA STATE: ", snapshot.cpu_quota_exceeded ? "COOPERATIVE THROTTLE PENDING" : "WITHIN POLICY");
    if (snapshot.domain_id && snapshot.domain_id < ARKM_RM_DOMAIN_SLOTS && domain_snapshot.active) {
        arkm_rm_format_u64(domain_snapshot.cpu_time_cycles, n);
        arkm6_luna_shell_line("DOMAIN CPU TSC CYCLES: ", n);
        arkm_rm_format_u64(domain_snapshot.cpu_overruns, n);
        arkm6_luna_shell_line("DOMAIN CPU QUOTA OVERRUNS: ", n);
        arkm6_luna_shell_line("DOMAIN CPU QUOTA STATE: ",
            domain_snapshot.cpu_quota_exceeded ? "COOPERATIVE THROTTLE PENDING" : "WITHIN POLICY");
        arkm_rm_format_u64(domain_memory, n); arkm6_luna_shell_line("DOMAIN PROCESS-ACCOUNT MEMORY BYTES: ", n);
        arkm_rm_format_u64(domain_storage, n); arkm6_luna_shell_line("DOMAIN PROCESS-ACCOUNT STORAGE BYTES: ", n);
        arkm_rm_format_u64(domain_handles, n); arkm6_luna_shell_line("DOMAIN HANDLES + RESERVATIONS: ", n);
        arkm_rm_format_u64(domain_ipc, n); arkm6_luna_shell_line("DOMAIN IPC + RESERVATIONS: ", n);
        arkm_rm_format_u64(domain_dma, n); arkm6_luna_shell_line("DOMAIN DMA + RESERVATIONS: ", n);
        arkm_rm_format_u64(domain_children, n); arkm6_luna_shell_line("DOMAIN CHILDREN + RESERVATIONS: ", n);
        arkm_rm_format_u64(domain_sockets, n); arkm6_luna_shell_line("DOMAIN SOCKETS + RESERVATIONS: ", n);
        arkm_rm_format_u64(domain_snapshot.network_bytes_period_used, n); arkm6_luna_shell_line("DOMAIN NETWORK PERIOD BYTES: ", n);
        arkm_rm_format_u64(domain_snapshot.network_ops_period_used, n); arkm6_luna_shell_line("DOMAIN NETWORK PERIOD OPS: ", n);
        arkm_rm_format_u64(domain_snapshot.network_bytes_limit_period, n); arkm6_luna_shell_line("DOMAIN NETWORK BYTE LIMIT: ", n);
        arkm_rm_format_u64(domain_snapshot.network_ops_limit_period, n); arkm6_luna_shell_line("DOMAIN NETWORK OP LIMIT: ", n);
        arkm_rm_format_u64(domain_snapshot.io_bytes_period_used, n); arkm6_luna_shell_line("DOMAIN IO PERIOD BYTES: ", n);
        arkm_rm_format_u64(domain_snapshot.io_ops_period_used, n); arkm6_luna_shell_line("DOMAIN IO PERIOD OPS: ", n);
        arkm_rm_format_u64(domain_snapshot.io_bytes_limit_period, n); arkm6_luna_shell_line("DOMAIN IO BYTE LIMIT: ", n);
        arkm_rm_format_u64(domain_snapshot.io_ops_limit_period, n); arkm6_luna_shell_line("DOMAIN IO OP LIMIT: ", n);
        arkm_rm_format_u64(domain_snapshot.cpu_quota_cycles, n); arkm6_luna_shell_line("DOMAIN CPU QUOTA CYCLES: ", n);
        arkm_rm_format_u64(domain_snapshot.cpu_period_cycles, n); arkm6_luna_shell_line("DOMAIN CPU PERIOD CYCLES: ", n);
        arkm6_luna_shell_line("DOMAIN ACCOUNTING SCOPE: ", "PROCESS ACCOUNTS ONLY; DOMAIN-OWNED OBJECTS NOT INCLUDED");
    }
    arkm_rm_format_u64(snapshot.release_errors, n); arkm6_luna_shell_line("ACCOUNTING RELEASE ERRORS: ", n);
    itoa_dec(advanced_pressure_level, n); arkm6_luna_shell_line("MEMORY PRESSURE LEVEL: ", n);
    arkm_rm_format_u64(snapshot.fault_count, n); arkm6_luna_shell_line("AEGIS DENIAL/FAULT COUNT: ", n);
    arkm6_luna_shell_line("AUTOMATIC SERVICE RESTART: ", "VFS RELOAD WORKER; SINGLE APP CONTEXT; DEFERRED ADDRESS-SPACE REAPER");
    arkm6_luna_shell_line("TSC INVARIANT: ", arkm_tsc_diagnostics.invariant ? "YES" : "NO/UNKNOWN");
    arkm6_luna_shell_line("TSC FREQUENCY SOURCE: ", arkm_tsc_diagnostics.frequency_exact ? "CPUID 0x15 EXACT RATIO" : "UNAVAILABLE");
    arkm_rm_format_u64(arkm_tsc_diagnostics.frequency_hz, n); arkm6_luna_shell_line("TSC FREQUENCY HZ: ", n);
    arkm_rm_format_u64(arkm_tsc_diagnostics.min_read_overhead, n); arkm6_luna_shell_line("TSC MIN READ OVERHEAD CYCLES: ", n);
    arkm_rm_format_u64(__atomic_load_n(&arkm_tsc_diagnostics.regression_count, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("TSC PER-CORE REGRESSION COUNT: ", n);
    arkm_rm_format_u64(arkm_tsc_diagnostics.cross_core_sample_count, n);
    arkm6_luna_shell_line("TSC BSP/AP CALIBRATION SAMPLES: ", n);
    arkm_rm_format_u64(arkm_tsc_diagnostics.cross_core_max_uncertainty, n);
    arkm6_luna_shell_line("TSC MAX MIDPOINT UNCERTAINTY CYCLES: ", n);
    arkm_rm_format_u64(arkm_tsc_diagnostics.cross_core_missing_mask, n);
    arkm6_luna_shell_line("TSC MISSING CORE MASK: ", n);
    arkm_rm_format_u64(__atomic_load_n(&arkm_smp_probe_timeouts, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("SMP WAKE-PROBE TIMEOUTS: ", n);
    arkm6_luna_shell_line("RDTSCP SUPPORT: ", arkm_tsc_diagnostics.rdtscp ? "YES" : "NO/UNKNOWN");
    arkm6_luna_shell_line("TSC CROSS-CORE SYNC: ", arkm_tsc_diagnostics.cross_core_sync_verified ? "VERIFIED WITHIN RECORDED BOUND" : "ESTIMATED ONLY / NOT VERIFIED");
    uint64_t normalized_ns = arkm_tsc_cycles_to_ns(snapshot.cpu_time_cycles);
    arkm_rm_format_u64(normalized_ns, n);
    arkm6_luna_shell_line("NORMALIZED CPU TIME NS (0=UNAVAILABLE): ", n);
    arkm_rm_format_u64(__atomic_load_n(&advanced_reclaim_runs, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("RECLAIM RUNS: ", n);
    arkm_rm_format_u64(__atomic_load_n(&advanced_reclaimed_pages, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("RECLAIMED ALLOCATED PAGES: ", n);
    arkm_rm_format_u64(__atomic_load_n(&advanced_reclaimed_cache_pages, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("RELEASED PMM CACHE PAGES: ", n);
    arkm_rm_format_u64(__atomic_load_n(&advanced_reclaim_failures, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("RECLAIM NO-PROGRESS EVENTS: ", n);
    arkm_rm_format_u64(__atomic_load_n(&luna_journal_commits, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("LUNA JOURNAL COMMITS: ", n);
    arkm_rm_format_u64(__atomic_load_n(&luna_journal_replays, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("LUNA JOURNAL REPLAYS: ", n);
    arkm_rm_format_u64(__atomic_load_n(&luna_journal_failures, __ATOMIC_RELAXED), n);
    arkm6_luna_shell_line("LUNA JOURNAL FAILURES: ", n);
}

void arkm_rm_begin_stop(uint32_t pid, uint32_t generation) {
    if (!arkm_resource_ready || !pid || !generation) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (a && a->state == ARKM_RM_STATE_ACTIVE) a->state = ARKM_RM_STATE_STOPPING;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_exit(uint32_t pid, uint32_t generation) {
    if (!arkm_resource_ready || !pid || !generation) return;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* a = arkm_rm_find_identity_locked(pid, generation);
    if (a) {
        a->state = ARKM_RM_STATE_EXITED;
        uint64_t outstanding = a->memory_reserved + a->storage_reserved;
        for (uint32_t i = 0U; i < 5U; ++i) {
            if (UINT64_MAX - outstanding < a->reservations[i]) {
                outstanding = UINT64_MAX;
                break;
            }
            outstanding += a->reservations[i];
        }
        if (outstanding) a->release_errors++;
        a->memory_reserved = 0U;
        a->storage_reserved = 0U;
        memset(a->reservations, 0, sizeof(a->reservations));
    }
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);
}

void arkm_rm_cleanup_owner(uint32_t pid, uint32_t generation, uint64_t cr3) {
    if (!pid || !generation) return;
    for (uint32_t h = 1U; h < LUNA_MAX_HANDLES; ++h) {
        if (luna_handles[h].in_use && luna_handles[h].owner_pid == pid &&
            luna_handles[h].owner_generation == generation)
            (void)luna_close_handle_owner(h, pid, generation, 1);
    }
    for (uint32_t i = 0U; i < ARKM6_MAX_PIPES; ++i) {
        arkm6_pipe_t* pipe = &arkm6_pipes[i];
        uint64_t irq;
        arkm_lock_irqsave(&pipe->lock, &irq);
        if (!pipe->in_use || pipe->owner_pid != pid ||
            pipe->owner_generation != generation) {
            arkm_unlock_irqrestore(&pipe->lock, irq);
            continue;
        }
        pipe->in_use = 0U;
        pipe->owner_pid = 0U;
        pipe->owner_generation = 0U;
        pipe->endpoint_refs = 0U;
        pipe->count = 0U;
        pipe->read_pos = 0U;
        pipe->write_pos = 0U;
        pipe->closed_read = 1U;
        pipe->closed_write = 1U;
        arkm_unlock_irqrestore(&pipe->lock, irq);
        arkm_rm_release_identity(pid, generation, ARKM_RM_IPC, 1U);
    }
    if (app_context.cr3 == cr3) {
        for (uint32_t fd = 0U; fd < 16U; ++fd) {
            file_descriptor_t* f = &app_context.fd_table[fd];
            if (f->in_use && (f->type == 1 || f->type == 2 || f->type == 3))
                memset(f, 0, sizeof(*f));
        }
    }
    for (uint32_t i = 0U; i < MAX_SOCKETS; ++i) {
        int released = 0;
        uint64_t net_irq;
        arkm_lock_irqsave(&net_stack_lock, &net_irq);
        arkm_socket_t* sock = &socket_table[i];
        if (sock->in_use && sock->owner_pid == pid &&
            sock->owner_generation == generation) {
            memset(sock, 0, sizeof(*sock));
            released = 1;
        }
        arkm_unlock_irqrestore(&net_stack_lock, net_irq);
        if (released) arkm_rm_release_identity(pid, generation, ARKM_RM_SOCKETS, 1U);
    }
    arkm_xdma_cleanup_owner(pid, generation);
}
