#include "arkm/kernel.h"

task_t task_queue[MAX_TASKS];

uint32_t current_task_idx = 0;

preemptive_thread_t thread_pool[MAX_TASKS];

volatile uint8_t preemptive_scheduler_started = 0;

amp_foundation_t amp_foundation = {0};

amp_cpu_state_t amp_cpu_state[32];

amp_runqueue_t amp_runqueues[32];

spinlock_t amp_scheduler_lock = 0;

uint32_t amp_role_operations[AMP_ROLE_MAX];

uint32_t amp_total_dispatches = 0;

uint32_t amp_total_migrations = 0;

uint32_t amp_total_placements = 0;

hybrid_amp_state_t hybrid_amp_state = { .amp_enabled = 1, .mode = AMP_MODE_SOFTWARE, .generation = 1 };

volatile uint32_t dashboard_refresh_pending = 0U;

uint64_t golden_idt_checksum = 0;

volatile uint32_t aegis_quarantine_ticks = 0;

uint32_t total_cpu_cores = 0;

volatile uint32_t arkm_cpu_ring3_current_pid[32];

volatile uint8_t arkm_cpu_ring3_idle_ready[32];

volatile cpu_context_t* arkm_cpu_ring3_idle_frame[32];

volatile uint32_t arkm_ring3_schedule_pending = 0U;

volatile uint64_t arkm_ring3_schedule_ipi_count = 0ULL;

volatile uint32_t arkm_rm_stress_done[32];

volatile uint64_t arkm_sched_runs[32];

volatile uint64_t arkm_sched_max_cycles[32];

volatile uint64_t arkm6_tick_stamp = 0;

volatile uint32_t arkm6_tick_lock_word = 0;

advanced_sched_meta_t advanced_sched_meta[MAX_TASKS];

uint8_t amp_local_cpu_type(void) {
    uint32_t max_leaf, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(max_leaf), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0), "c"(0) : "memory");
    (void)ebx; (void)ecx; (void)edx;
    if (max_leaf < 0x1AU) return 0;
    uint32_t eax;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x1AU), "c"(0) : "memory");
    (void)ebx; (void)ecx; (void)edx;
    return (uint8_t)((eax >> 24) & 0xFFU);
}

const char* amp_role_name(uint8_t role) {
    switch ((amp_role_t)role) {
        case AMP_ROLE_SYSTEM: return "SYSTEM";
        case AMP_ROLE_MONITOR: return "MONITOR";
        case AMP_ROLE_COMPUTE: return "COMPUTE";
        case AMP_ROLE_NETWORK: return "NETWORK";
        case AMP_ROLE_STORAGE: return "STORAGE";
        case AMP_ROLE_GRAPHICS: return "GRAPHICS";
        case AMP_ROLE_IO: return "IO";
        case AMP_ROLE_PERFORMANCE: return "PERFORMANCE";
        case AMP_ROLE_EFFICIENCY: return "EFFICIENCY";
        case AMP_ROLE_ACCELERATOR: return "ACCELERATOR";
        default: return "GENERAL";
    }
}

uint64_t amp_all_core_mask(void) {
    if (total_cpu_cores == 0) return 1ULL;
    if (total_cpu_cores >= 64) return ~0ULL;
    return (1ULL << total_cpu_cores) - 1ULL;
}

void amp_record_cpu_profile(uint32_t apic_id) {
    int slot = smp_tss_slot_for_apic_id(apic_id);
    if (slot < 0 || slot >= 32) return;
    hybrid_amp_state.core_type[slot] = amp_local_cpu_type();
}

void amp_build_core_roles(void) {
    uint64_t all = amp_all_core_mask();
    for (uint32_t r = 0; r < AMP_ROLE_MAX; r++) hybrid_amp_state.preferred_core_mask[r] = 0;
    hybrid_amp_state.preferred_core_mask[AMP_ROLE_GENERAL] = all;

    for (uint32_t i = 0; i < total_cpu_cores && i < 32U; i++) {
        hybrid_amp_state.core_role[i] = AMP_ROLE_GENERAL;
    }

    if (hybrid_amp_state.hardware_cpu_hybrid) {
        for (uint32_t i = 0; i < total_cpu_cores && i < 32U; i++) {
            uint8_t type = hybrid_amp_state.core_type[i];
            if (type == 0x20U) {
                hybrid_amp_state.core_role[i] = AMP_ROLE_PERFORMANCE;
                hybrid_amp_state.preferred_core_mask[AMP_ROLE_PERFORMANCE] |= (1ULL << i);
            } else if (type == 0x40U) {
                hybrid_amp_state.core_role[i] = AMP_ROLE_EFFICIENCY;
                hybrid_amp_state.preferred_core_mask[AMP_ROLE_EFFICIENCY] |= (1ULL << i);
            }
        }
    } else {
        static const uint8_t software_roles[] = {
            AMP_ROLE_SYSTEM, AMP_ROLE_MONITOR, AMP_ROLE_GRAPHICS, AMP_ROLE_COMPUTE,
            AMP_ROLE_NETWORK, AMP_ROLE_STORAGE, AMP_ROLE_IO
        };
        uint32_t role_count = sizeof(software_roles) / sizeof(software_roles[0]);
        for (uint32_t i = 0; i < total_cpu_cores && i < 32U; i++) {
            uint8_t role = software_roles[i % role_count];
            hybrid_amp_state.core_role[i] = role;
            hybrid_amp_state.preferred_core_mask[role] |= (1ULL << i);
        }
    }

    /* Every role retains the complete SMP mask as a fallback.  AMP is advisory,
     * so specialized work can fall back to any online core rather than losing
     * the symmetric multiprocessing guarantee. */
    for (uint32_t r = 1; r < AMP_ROLE_MAX; r++) {
        if (hybrid_amp_state.preferred_core_mask[r] == 0)
            hybrid_amp_state.preferred_core_mask[r] = all;
    }
}

void amp_finalize_policy(void) {
    uint8_t distinct[256] = {0};
    uint8_t distinct_count = 0;
    for (uint32_t i = 0; i < total_cpu_cores && i < 32U; i++) {
        uint8_t type = hybrid_amp_state.core_type[i];
        if (type != 0 && !distinct[type]) {
            distinct[type] = 1;
            distinct_count++;
        }
    }
    hybrid_amp_state.core_types_seen = distinct_count;
    hybrid_amp_state.hardware_cpu_hybrid = (distinct_count > 1) ? 1 : 0;

    if (!hybrid_amp_state.amp_enabled) {
        hybrid_amp_state.mode = AMP_MODE_DISABLED;
    } else if (hybrid_amp_state.hardware_cpu_hybrid && hybrid_amp_state.hardware_accelerator_present) {
        hybrid_amp_state.mode = AMP_MODE_HYBRID;
    } else if (hybrid_amp_state.hardware_cpu_hybrid) {
        hybrid_amp_state.mode = AMP_MODE_HARDWARE_CPU;
    } else if (hybrid_amp_state.hardware_accelerator_present) {
        hybrid_amp_state.mode = AMP_MODE_HARDWARE_DEVICE;
    } else {
        hybrid_amp_state.mode = AMP_MODE_SOFTWARE;
    }

    hybrid_amp_state.generation++;
    amp_build_core_roles();
}

uint64_t amp_role_capability_mask(uint8_t role) {
    switch ((amp_role_t)role) {
        case AMP_ROLE_SYSTEM:      return AMP_CAP_GENERAL | AMP_CAP_SYSTEM | AMP_CAP_SCHEDULER;
        case AMP_ROLE_MONITOR:     return AMP_CAP_GENERAL | AMP_CAP_MONITOR | AMP_CAP_SCHEDULER;
        case AMP_ROLE_COMPUTE:     return AMP_CAP_GENERAL | AMP_CAP_COMPUTE | AMP_CAP_SCHEDULER;
        case AMP_ROLE_NETWORK:     return AMP_CAP_GENERAL | AMP_CAP_NETWORK | AMP_CAP_IO | AMP_CAP_SCHEDULER;
        case AMP_ROLE_STORAGE:     return AMP_CAP_GENERAL | AMP_CAP_STORAGE | AMP_CAP_IO | AMP_CAP_SCHEDULER;
        case AMP_ROLE_GRAPHICS:    return AMP_CAP_GENERAL | AMP_CAP_GRAPHICS | AMP_CAP_IO | AMP_CAP_SCHEDULER;
        case AMP_ROLE_IO:          return AMP_CAP_GENERAL | AMP_CAP_IO | AMP_CAP_SCHEDULER;
        case AMP_ROLE_PERFORMANCE: return AMP_CAP_GENERAL | AMP_CAP_PERFORMANCE | AMP_CAP_COMPUTE | AMP_CAP_SCHEDULER;
        case AMP_ROLE_EFFICIENCY:  return AMP_CAP_GENERAL | AMP_CAP_EFFICIENCY | AMP_CAP_COMPUTE | AMP_CAP_SCHEDULER;
        case AMP_ROLE_ACCELERATOR: return AMP_CAP_GENERAL | AMP_CAP_ACCELERATOR | AMP_CAP_COMPUTE | AMP_CAP_SCHEDULER;
        default:                   return AMP_CAP_GENERAL | AMP_CAP_SCHEDULER;
    }
}

uint32_t amp_role_for_task(uint32_t task_id) {
    if (task_id >= MAX_TASKS) return AMP_ROLE_GENERAL;
    if (advanced_sched_meta[task_id].enabled) {
        if (advanced_sched_meta[task_id].amp_role < AMP_ROLE_MAX)
            return advanced_sched_meta[task_id].amp_role;
    }
    if (task_id == 0) return AMP_ROLE_SYSTEM;
    if (task_id == 1) return AMP_ROLE_MONITOR;
    return AMP_ROLE_GENERAL;
}

void amp_queue_reset_all(void) {
    for (uint32_t i = 0; i < 32U; i++) {
        amp_runqueues[i].lock = 0;
        amp_runqueues[i].task_mask = 0;
    }
}

void amp_queue_add(uint32_t cpu_slot, uint32_t task_id) {
    if (cpu_slot >= 32U || task_id >= MAX_TASKS) return;
    amp_runqueues[cpu_slot].task_mask |= (1U << task_id);
    amp_cpu_state[cpu_slot].queued_tasks = 0;
    uint32_t mask = amp_runqueues[cpu_slot].task_mask;
    for (uint32_t i = 0; i < MAX_TASKS; i++)
        if (mask & (1U << i)) amp_cpu_state[cpu_slot].queued_tasks++;
}

void amp_queue_remove(uint32_t cpu_slot, uint32_t task_id) {
    if (cpu_slot >= 32U || task_id >= MAX_TASKS) return;
    amp_runqueues[cpu_slot].task_mask &= ~(1U << task_id);
    amp_cpu_state[cpu_slot].queued_tasks = 0;
    uint32_t mask = amp_runqueues[cpu_slot].task_mask;
    for (uint32_t i = 0; i < MAX_TASKS; i++)
        if (mask & (1U << i)) amp_cpu_state[cpu_slot].queued_tasks++;
}

int amp_core_can_run_task(uint32_t task_id, uint32_t cpu_slot) {
    if (task_id >= MAX_TASKS || cpu_slot >= 32U) return 0;
    amp_cpu_state_t* cpu = &amp_cpu_state[cpu_slot];

    if (!cpu->online || !cpu->enabled || !cpu->scheduler_ready) return 0;

    advanced_sched_meta_t* meta = &advanced_sched_meta[task_id];
    if (meta->cpu_affinity != 0 &&
        !(meta->cpu_affinity & (1ULL << (cpu_slot & 63U))))
        return 0;

    uint8_t role = amp_role_for_task(task_id);

    if (role == AMP_ROLE_GENERAL) return 1;

    if (hybrid_amp_state.mode == AMP_MODE_HARDWARE_CPU ||
        hybrid_amp_state.mode == AMP_MODE_HYBRID) {
        if (role == AMP_ROLE_PERFORMANCE)
            return cpu->cpu_type == 0x20U || cpu->amp_role == AMP_ROLE_PERFORMANCE;
        if (role == AMP_ROLE_EFFICIENCY)
            return cpu->cpu_type == 0x40U || cpu->amp_role == AMP_ROLE_EFFICIENCY;
    }

    if (cpu->amp_role == role) return 1;

    /* A hardware/software general CPU remains a valid fallback for every
     * non-accelerator role.  The role score still prefers an exact match. */
    if (cpu->amp_role == AMP_ROLE_GENERAL &&
        role != AMP_ROLE_ACCELERATOR)
        return 1;

    return 0;
}

uint32_t amp_task_candidate_score(uint32_t task_id, uint32_t cpu_slot) {
    uint32_t score = 1000000U;
    uint8_t role = amp_role_for_task(task_id);
    amp_cpu_state_t* cpu = &amp_cpu_state[cpu_slot];

    score -= cpu->queued_tasks * 8192U;

    if (cpu->amp_role == role) score += 30000U;
    else if (role == AMP_ROLE_GENERAL) score += 4000U;

    if (advanced_sched_meta[task_id].cpu_owner == cpu_slot)
        score += 25000U;

    if (advanced_sched_meta[task_id].cpu_affinity &&
        (advanced_sched_meta[task_id].cpu_affinity & (1ULL << (cpu_slot & 63U))))
        score += 15000U;

    if (hybrid_amp_state.mode == AMP_MODE_HARDWARE_CPU ||
        hybrid_amp_state.mode == AMP_MODE_HYBRID) {
        if (role == AMP_ROLE_PERFORMANCE && cpu->cpu_type == 0x20U)
            score += 25000U;
        if (role == AMP_ROLE_EFFICIENCY && cpu->cpu_type == 0x40U)
            score += 25000U;
    }

    return score;
}

uint32_t amp_select_cpu_for_task(uint32_t task_id) {
    if (task_id >= MAX_TASKS) return 0;

    uint32_t best_cpu = 0;
    uint32_t best_score = 0;

    for (uint32_t i = 0; i < total_cpu_cores && i < 32U; i++) {
        if (!amp_core_can_run_task(task_id, i)) continue;

        uint32_t score = amp_task_candidate_score(task_id, i);
        if (score > best_score || (score == best_score && i < best_cpu)) {
            best_score = score;
            best_cpu = i;
        }
    }

    return best_cpu;
}

int amp_assign_task_to_cpu(uint32_t task_id, uint32_t cpu_slot) {
    if (task_id >= MAX_TASKS || cpu_slot >= 32U) return 0;
    if (!amp_core_can_run_task(task_id, cpu_slot)) return 0;

    uint64_t flags;
    arkm_lock_irqsave(&amp_scheduler_lock, &flags);

    for (uint32_t i = 0; i < 32U; i++)
        amp_queue_remove(i, task_id);

    uint32_t old_owner = advanced_sched_meta[task_id].cpu_owner;
    advanced_sched_meta[task_id].cpu_owner = cpu_slot;

    amp_queue_add(cpu_slot, task_id);
    amp_cpu_state[cpu_slot].placement_count++;
    amp_total_placements++;

    if (old_owner != 0xFFFFFFFFU && old_owner != cpu_slot) {
        if (old_owner < 32U) amp_cpu_state[old_owner].migration_count++;
        amp_cpu_state[cpu_slot].migration_count++;
        amp_total_migrations++;
    }

    arkm_unlock_irqrestore(&amp_scheduler_lock, flags);

    /* Wake the selected AP immediately.  The AP may be sleeping in HLT
     * because its runqueue had no work. */
    if (cpu_slot != 0U && cpu_slot < total_cpu_cores)
        apic_send_wakeup(local_apic_ids[cpu_slot]);

    return 1;
}

void amp_rebuild_task_queues(void) {
    uint64_t flags;
    arkm_lock_irqsave(&amp_scheduler_lock, &flags);

    amp_queue_reset_all();

    for (uint32_t i = 0; i < MAX_TASKS; i++) {
        if (task_queue[i].state != TASK_RUNNING) continue;

        uint32_t owner = advanced_sched_meta[i].cpu_owner;

        /* System-shell tasks stay on the BSP.  They already rely on the
         * proven preemptive context path and must not be directly executed
         * by an AP service loop. */
        if (i < 2U || (advanced_sched_meta[i].amp_flags & AMP_TASK_FLAG_PINNED)) {
            owner = 0;
        } else if (owner >= total_cpu_cores || !amp_core_can_run_task(i, owner)) {
            owner = amp_select_cpu_for_task(i);
        }

        advanced_sched_meta[i].cpu_owner = owner;
        amp_queue_add(owner, i);
    }

    arkm_unlock_irqrestore(&amp_scheduler_lock, flags);
}

void amp_rebalance_tasks(void) {
    uint64_t flags;
    arkm_lock_irqsave(&amp_scheduler_lock, &flags);

    amp_queue_reset_all();

    for (uint32_t i = 0; i < MAX_TASKS; i++) {
        if (task_queue[i].state != TASK_RUNNING) continue;

        uint32_t owner;
        if (i < 2U || (advanced_sched_meta[i].amp_flags & AMP_TASK_FLAG_PINNED)) {
            owner = 0;
        } else {
            owner = amp_select_cpu_for_task(i);
        }

        advanced_sched_meta[i].cpu_owner = owner;
        amp_queue_add(owner, i);
        amp_cpu_state[owner].placement_count++;
        amp_total_placements++;
    }

    amp_foundation.generation++;

    arkm_unlock_irqrestore(&amp_scheduler_lock, flags);
}

void amp_core_online(uint32_t apic_id) {
    int slot = smp_tss_slot_for_apic_id(apic_id);
    if (slot < 0 || slot >= 32) return;

    amp_cpu_state_t* cpu = &amp_cpu_state[slot];
    cpu->apic_id = apic_id;
    cpu->logical_id = (uint32_t)slot;
    cpu->online = 1;
    cpu->enabled = 1;
    cpu->cpu_type = hybrid_amp_state.core_type[slot];
    cpu->amp_role = hybrid_amp_state.core_role[slot];
    cpu->capability_mask = amp_role_capability_mask(cpu->amp_role);

    if (slot == 1U || slot == 2U || slot == 3U)
        cpu->reserved_service = 1;
    else
        cpu->reserved_service = 0;

    /* Software AMP keeps the existing ARKM service placement intact:
     * core 1 = monitor, core 2 = compositor, core 3 = application bridge.
     * The remaining CPUs become general AMP execution CPUs. */
    cpu->scheduler_ready = cpu->reserved_service ? 0 : 1;

    if (slot == 0U) cpu->scheduler_ready = 1;

    amp_foundation.online_mask |= (1ULL << slot);
    amp_foundation.online_cpus++;
}

void amp_foundation_init(void) {
    amp_queue_reset_all();

    amp_foundation.generation++;
    amp_foundation.online_cpus = 0;
    amp_foundation.schedulable_cpus = 0;
    amp_foundation.online_mask = 0;
    amp_foundation.schedulable_mask = 0;
    amp_foundation.performance_mask = 0;
    amp_foundation.efficiency_mask = 0;
    amp_foundation.accelerator_mask = 0;

    for (uint32_t i = 0; i < 32U; i++) {
        amp_cpu_state[i].logical_id = i;
        amp_cpu_state[i].apic_id = (i < total_cpu_cores) ? local_apic_ids[i] : 0;
        amp_cpu_state[i].cpu_type = (i < 32U) ? hybrid_amp_state.core_type[i] : 0;
        amp_cpu_state[i].amp_role = (i < 32U) ? hybrid_amp_state.core_role[i] : AMP_ROLE_GENERAL;
        amp_cpu_state[i].capability_mask = amp_role_capability_mask(amp_cpu_state[i].amp_role);
        amp_cpu_state[i].current_task = 0xFFFFFFFFU;
        amp_cpu_state[i].last_task = 0xFFFFFFFFU;
        amp_cpu_state[i].queued_tasks = 0;
        amp_cpu_state[i].dispatch_ticks = 0;
        amp_cpu_state[i].idle_ticks = 0;
        amp_cpu_state[i].load_score = 0;

        /* Preserve AP early-online information if it arrived before the BSP
         * finalized the AMP foundation. */
        if (i == 0U || (i < total_cpu_cores && i < 32U && amp_cpu_state[i].online)) {
            amp_cpu_state[i].online = 1;
        } else if (i < total_cpu_cores && i < smp_online_count) {
            amp_cpu_state[i].online = 1;
        } else {
            amp_cpu_state[i].online = 0;
        }

        amp_cpu_state[i].enabled = 1;
        amp_cpu_state[i].reserved_service = (i == 1U || i == 2U || i == 3U) ? 1 : 0;
        amp_cpu_state[i].scheduler_ready =
            amp_cpu_state[i].online &&
            ((total_cpu_cores <= 4U) ? (i == 0U) : !amp_cpu_state[i].reserved_service);

        if (amp_cpu_state[i].online) {
            amp_foundation.online_mask |= (1ULL << i);
            amp_foundation.online_cpus++;
        }

        if (amp_cpu_state[i].scheduler_ready) {
            amp_foundation.schedulable_mask |= (1ULL << i);
            amp_foundation.schedulable_cpus++;
        }

        if (amp_cpu_state[i].cpu_type == 0x20U) {
            amp_foundation.performance_mask |= (1ULL << i);
        }
        if (amp_cpu_state[i].cpu_type == 0x40U) {
            amp_foundation.efficiency_mask |= (1ULL << i);
        }
    }

    if (hybrid_amp_state.hardware_accelerator_present) {
        amp_foundation.accelerator_mask = amp_foundation.schedulable_mask;
    }

    amp_foundation.software_ready = hybrid_amp_state.amp_enabled ? 1 : 0;
    amp_foundation.hardware_cpu_ready = hybrid_amp_state.hardware_cpu_hybrid ? 1 : 0;
    amp_foundation.hardware_device_ready = hybrid_amp_state.hardware_accelerator_present ? 1 : 0;
    amp_foundation.hybrid_ready =
        (hybrid_amp_state.mode == AMP_MODE_HYBRID) ? 1 : 0;
    amp_foundation.foundation_ready = hybrid_amp_state.amp_enabled ? 1 : 0;

    amp_rebuild_task_queues();
}

int amp_pick_task_from_queue(uint32_t cpu_slot) {
    if (cpu_slot >= 32U) return -1;

    uint32_t mask = amp_runqueues[cpu_slot].task_mask;
    int best = -1;
    uint32_t best_score = 0;

    for (uint32_t i = 0; i < MAX_TASKS; i++) {
        if (!(mask & (1U << i))) continue;
        if (task_queue[i].state != TASK_RUNNING) continue;
        if (advanced_sched_meta[i].cpu_owner != cpu_slot) continue;

        uint32_t score = (uint32_t)advanced_sched_meta[i].priority * 4096U;
        score += advanced_sched_meta[i].budget;
        if (amp_role_for_task(i) == amp_cpu_state[cpu_slot].amp_role)
            score += 8192U;
        if (advanced_sched_meta[i].deadline != 0 &&
            timer_ticks >= advanced_sched_meta[i].deadline)
            score += 0x80000000U;
        score -= advanced_sched_meta[i].runtime < 0xFFFFU ?
                 advanced_sched_meta[i].runtime : 0xFFFFU;

        if (best == -1 || score > best_score) {
            best = (int)i;
            best_score = score;
        }
    }

    return best;
}

void amp_direct_execute_task(uint32_t cpu_slot, uint32_t task_id) {
    if (cpu_slot >= 32U || task_id >= MAX_TASKS) return;
    if (task_queue[task_id].state != TASK_RUNNING) return;
    if (!(advanced_sched_meta[task_id].amp_flags & AMP_TASK_FLAG_DIRECT_EXEC)) return;

    void (*entry)(void) = task_queue[task_id].entry_point;
    if (!entry) return;

    amp_cpu_state[cpu_slot].current_task = task_id;
    amp_cpu_state[cpu_slot].last_task = task_id;
    entry();
    task_queue[task_id].execution_count++;
    advanced_sched_meta[task_id].runtime++;
    amp_cpu_state[cpu_slot].current_task = 0xFFFFFFFFU;
}

void amp_run_role_work(uint32_t apic_id) {
    int slot = smp_tss_slot_for_apic_id(apic_id);
    if (slot < 0 || slot >= 32) return;

    amp_cpu_state_t* cpu = &amp_cpu_state[slot];
    if (!cpu->online || !cpu->enabled) return;

    uint32_t local_ops = 0;
    switch ((amp_role_t)cpu->amp_role) {
        case AMP_ROLE_COMPUTE:
        case AMP_ROLE_PERFORMANCE: {
            volatile uint64_t a = (uint64_t)cpu->software_ops + 1ULL;
            for (uint32_t i = 0; i < 32U; i++) a = (a * 1664525ULL) + 1013904223ULL;
            local_ops = (uint32_t)(a ^ (a >> 32));
            break;
        }
        case AMP_ROLE_EFFICIENCY: {
            volatile uint64_t a = (uint64_t)cpu->software_ops + 3ULL;
            for (uint32_t i = 0; i < 8U; i++) a = (a * 1103515245ULL) + 12345ULL;
            local_ops = (uint32_t)(a ^ (a >> 32));
            break;
        }
        case AMP_ROLE_STORAGE:
        case AMP_ROLE_IO: {
            uint8_t scratch[32];
            for (uint32_t i = 0; i < sizeof(scratch); i++)
                scratch[i] = (uint8_t)(cpu->software_ops + i);
            uint32_t acc = 0;
            for (uint32_t i = 0; i < sizeof(scratch); i++)
                acc = (acc << 5) ^ scratch[i] ^ (acc >> 27);
            local_ops = acc;
            break;
        }
        case AMP_ROLE_NETWORK:
        case AMP_ROLE_ACCELERATOR:
        case AMP_ROLE_SYSTEM:
        case AMP_ROLE_MONITOR:
        case AMP_ROLE_GRAPHICS:
        case AMP_ROLE_GENERAL:
        default:
            local_ops = cpu->software_ops + 1U;
            break;
    }

    cpu->software_ops ^= local_ops;
    amp_role_operations[cpu->amp_role < AMP_ROLE_MAX ? cpu->amp_role : AMP_ROLE_GENERAL]++;
    arkm6_amp_role_tick(apic_id);
}

int amp_dispatch_once(uint32_t apic_id) {
    int slot = smp_tss_slot_for_apic_id(apic_id);
    if (slot < 0 || slot >= 32) return 0;

    amp_cpu_state_t* cpu = &amp_cpu_state[slot];
    if (!amp_foundation.foundation_ready || !cpu->scheduler_ready) {
        cpu->idle_ticks++;
        return 0;
    }

    /* Only execute real queued work.  The old implementation ran synthetic
     * role work on every idle pass, which kept every AP hot even when there
     * was nothing to execute. */
    int task_id = amp_pick_task_from_queue((uint32_t)slot);
    if (task_id < 0 ||
        !(advanced_sched_meta[task_id].amp_flags & AMP_TASK_FLAG_DIRECT_EXEC)) {
        cpu->idle_ticks++;
        cpu->dispatch_ticks++;
        cpu->load_score = (uint64_t)cpu->queued_tasks * 1000ULL +
                          (uint64_t)(cpu->dispatch_ticks - cpu->idle_ticks);
        return 0;
    }

    amp_direct_execute_task((uint32_t)slot, (uint32_t)task_id);
    cpu->dispatch_ticks++;
    amp_total_dispatches++;
    cpu->load_score = (uint64_t)cpu->queued_tasks * 1000ULL +
                      (uint64_t)(cpu->dispatch_ticks - cpu->idle_ticks);
    return 1;
}

void amp_core_heartbeat(uint32_t apic_id) {
    int slot = smp_tss_slot_for_apic_id(apic_id);
    if (slot < 0 || slot >= 32) return;
    hybrid_amp_state.heartbeat[slot]++;
    hybrid_amp_state.workload_ticks[slot]++;
}

void amp_print_status(void) {
    char n[20], h[20];
    const char* mode = "SOFTWARE";
    if (!hybrid_amp_state.amp_enabled) mode = "DISABLED";
    else if (hybrid_amp_state.mode == AMP_MODE_HARDWARE_CPU) mode = "HARDWARE CPU";
    else if (hybrid_amp_state.mode == AMP_MODE_HARDWARE_DEVICE) mode = "HARDWARE DEVICE";
    else if (hybrid_amp_state.mode == AMP_MODE_HYBRID) mode = "HYBRID";

    shell_dashboard_print_label_value("AMP MODE: ", mode,
                                     0, 255, 255, 255, 255, 255);
    shell_newline();

    char cores_value[32];
    itoa_dec(smp_online_count, h);
    itoa_dec(total_cpu_cores, n);
    size_t cores_len = 0;
    while (h[cores_len] != '\0') cores_len++;
    for (size_t i = 0; i < cores_len; i++) cores_value[i] = h[i];
    cores_value[cores_len++] = '/';
    size_t total_len = 0;
    while (n[total_len] != '\0') total_len++;
    for (size_t i = 0; i < total_len; i++) cores_value[cores_len + i] = n[i];
    cores_value[cores_len + total_len] = '\0';
    shell_dashboard_print_label_value("AMP/SMP CORES: ", cores_value,
                                     0, 255, 255, 255, 255, 255);
    shell_newline();

    itoa_dec(hybrid_amp_state.core_types_seen, n);
    shell_dashboard_print_label_value("AMP HW CPU TYPES: ", n,
                                     255, 200, 0, 255, 255, 255);
    shell_newline();

    itoa_dec(hybrid_amp_state.hardware_accelerator_count, n);
    shell_dashboard_print_label_value("AMP ACCELERATORS: ", n,
                                     255, 200, 0, 255, 255, 255);
    shell_newline();

    shell_dashboard_print_label_value("AMP FOUNDATION: ",
                                     amp_foundation.foundation_ready ? "READY" : "BOOTSTRAP",
                                     0, 255, 255,
                                     amp_foundation.foundation_ready ? 0 : 255,
                                     amp_foundation.foundation_ready ? 255 : 200,
                                     0);
    shell_newline();

    char sched_value[48];
    itoa_dec(amp_foundation.schedulable_cpus, n);
    itoa_dec(amp_total_dispatches, h);
    size_t sched_len = 0;
    while (n[sched_len] != '\0') { sched_value[sched_len] = n[sched_len]; sched_len++; }
    const char* dispatch = " DISPATCH=";
    for (size_t i = 0; dispatch[i] != '\0'; i++) sched_value[sched_len++] = dispatch[i];
    for (size_t i = 0; h[i] != '\0'; i++) sched_value[sched_len++] = h[i];
    sched_value[sched_len] = '\0';
    shell_dashboard_print_label_value("AMP SCHEDULABLE: ", sched_value,
                                     0, 255, 255, 255, 255, 255);
    shell_newline();

    for (uint32_t i = 0; i < total_cpu_cores && i < 32U; i++) {
        char idbuf[12], beat[16], qbuf[16];
        itoa_dec(i, idbuf);
        itoa_dec(hybrid_amp_state.heartbeat[i], beat);
        itoa_dec(amp_cpu_state[i].queued_tasks, qbuf);
        print_string(cursor_x, cursor_y, "CORE ", 180, 180, 180);
        print_string(cursor_x + 80, cursor_y, idbuf, 255, 255, 255);
        print_string(cursor_x + 120, cursor_y, " ROLE=", 180, 180, 180);
        print_string(cursor_x + 210, cursor_y, amp_role_name(hybrid_amp_state.core_role[i]), 0, 255, 0);
        print_string(cursor_x + 410, cursor_y, " HB=", 180, 180, 180);
        print_string(cursor_x + 490, cursor_y, beat, 255, 255, 255);
        print_string(cursor_x + 560, cursor_y, " Q=", 180, 180, 180);
        print_string(cursor_x + 600, cursor_y, qbuf, 255, 255, 255);
        shell_newline();
        if (cursor_y > 680) break;
    }
}

void execute_ps() {
    print_string(cursor_x, cursor_y, "ID  SVC_NAME     STATUS    ERRS", 255, 255, 0);
    shell_newline();
    int running_services = 0;

    for(int i = 0; i < registered_services_count; i++) {
        char line[64];
        for(int j=0; j<64; j++) line[j] = ' ';
        line[63] = '\0';

        char id_str[4];
        itoa_dec(micro_registry[i].service_id, id_str);
        for(int j=0; id_str[j]!='\0'; j++) line[j] = id_str[j];

        for(int j=0; micro_registry[i].name[j]!='\0' && j<10; j++) line[4+j] = micro_registry[i].name[j];

        const char* stat = micro_registry[i].active_status == 1 ? "RUNNING " :
                           (micro_registry[i].active_status == 2 ? "RECOVERY" :
                           (micro_registry[i].active_status == 3 ? "QUARANT" : "STOPPED "));
        for(int j=0; j<8; j++) line[17+j] = stat[j];

        char cr_str[4];
        itoa_dec(micro_registry[i].crash_count, cr_str);
        for(int j=0; cr_str[j]!='\0'; j++) line[27+j] = cr_str[j];

        line[32] = '\0';
        print_string(cursor_x, cursor_y, line, 0, 255, 255);
        shell_newline();

        if (micro_registry[i].active_status > 0) running_services++;
    }

    if (registered_services_count == 0 || running_services == 0) {
        print_string(cursor_x + 16, cursor_y, "NO RING-3 SERVICES ONLINE", 100, 100, 100);
        shell_newline();
    }
}

void scheduler_build_context(uint32_t task_id) {
    uint64_t stack_top = (uint64_t)&task_stacks[task_id][TASK_STACK_SIZE];
    stack_top = (stack_top & ~0xFULL) - 8ULL;

    cpu_context_t* context = (cpu_context_t*)(stack_top - sizeof(cpu_context_t));
    memset(context, 0, sizeof(*context));

    context->rdi = task_id;
    context->rip = (uint64_t)task_bootstrap;
    context->cs = 0x08;
    context->rflags = 0x202;
    /* IRETQ always restores the five-qword long-mode frame, including on a
     * CPL0-to-CPL0 return.  Supply a real task stack and the kernel data
     * selector (GDT entry 2); stack_top is 8 mod 16 for SysV function entry. */
    context->rsp = stack_top;
    context->ss = 0x10ULL;

    thread_pool[task_id].context = context;
    thread_pool[task_id].time_slice = 4;
}

void init_scheduler() {
    for (int i = 0; i < MAX_TASKS; i++) {
        task_queue[i].state = TASK_FREE;
        task_queue[i].execution_count = 0;
        thread_pool[i].id = i;
        thread_pool[i].state = TASK_FREE;
        thread_pool[i].time_slice = 4;
        thread_pool[i].context = NULL;
    }
    preemptive_scheduler_started = 0;
    create_task(task_a_mem_monitor);
    create_task(task_b_watchdog);
}

void scheduler_tick() {
    uint32_t arkm_sched_slot = 0U;
    int arkm_sched_slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (arkm_sched_slot_i >= 0 && arkm_sched_slot_i < 32)
        arkm_sched_slot = (uint32_t)arkm_sched_slot_i;
    uint32_t arkm_sched_tsc_lo, arkm_sched_tsc_hi;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(arkm_sched_tsc_lo),
                     "=d"(arkm_sched_tsc_hi) :: "memory");
    uint64_t arkm_sched_start = ((uint64_t)arkm_sched_tsc_hi << 32) | arkm_sched_tsc_lo;
    advanced_kernel_tick();

    uint32_t scheduler_cpu = 0;
    int scheduler_slot = smp_tss_slot_for_apic_id(get_core_id());
    if (scheduler_slot >= 0 && scheduler_slot < 32)
        scheduler_cpu = (uint32_t)scheduler_slot;

    if (preemptive_scheduler_started &&
        current_task_idx < MAX_TASKS &&
        task_queue[current_task_idx].state == TASK_RUNNING &&
        (!amp_foundation.foundation_ready ||
         advanced_sched_meta[current_task_idx].cpu_owner == 0xFFFFFFFFU ||
         advanced_sched_meta[current_task_idx].cpu_owner == scheduler_cpu)) {
        advanced_sched_meta[current_task_idx].runtime++;
        if (advanced_sched_meta[current_task_idx].budget > 0)
            advanced_sched_meta[current_task_idx].budget--;
        if (advanced_sched_meta[current_task_idx].budget == 0)
            advanced_sched_meta[current_task_idx].budget = advanced_sched_meta[current_task_idx].timeslice;
    }

    if (task_queue[current_task_idx].state == TASK_FREE) {
        for (int i = 0; i < MAX_TASKS; i++) {
            if (task_queue[i].state == TASK_RUNNING) { current_task_idx = i; break; }
        }
    }

    int best = -1;
    uint32_t best_score = 0;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (task_queue[i].state != TASK_RUNNING) continue;

        /* SMP/AMP ownership is explicit once the AMP foundation is ready.
         * The BSP preemptive engine never steals an AP-owned task. */
        if (amp_foundation.foundation_ready &&
            advanced_sched_meta[i].cpu_owner != 0xFFFFFFFFU &&
            advanced_sched_meta[i].cpu_owner != scheduler_cpu)
            continue;

        if (!advanced_sched_meta[i].enabled) {
            if (best == -1) best = i;
            continue;
        }
        uint32_t score = (uint32_t)advanced_sched_meta[i].priority * 4096U;
        score += advanced_sched_meta[i].budget;
        if (hybrid_amp_state.amp_enabled) {
            uint32_t cpu = get_core_id();
            if (advanced_sched_meta[i].cpu_owner != 0xFFFFFFFFU && advanced_sched_meta[i].cpu_owner == cpu)
                score += 4096U;
            uint8_t role = advanced_sched_meta[i].amp_role;
            if (role < AMP_ROLE_MAX && (hybrid_amp_state.preferred_core_mask[role] & (1ULL << (cpu & 63U))))
                score += 2048U;
            else
                score += 128U;
        }
        if (advanced_sched_meta[i].cpu_affinity == 0 ||
            (advanced_sched_meta[i].cpu_affinity & (1ULL << (get_core_id() & 63)))) {
            score += 1024U;
        }
        if (advanced_sched_meta[i].deadline != 0 && timer_ticks >= advanced_sched_meta[i].deadline) {
            score += 0x80000000U;
        }
        score -= advanced_sched_meta[i].runtime < 0xFFFF ? advanced_sched_meta[i].runtime : 0xFFFF;
        if (best == -1 || score > best_score) { best = i; best_score = score; }
    }

    if (best >= 0) current_task_idx = (uint32_t)best;

    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(arkm_sched_tsc_lo),
                     "=d"(arkm_sched_tsc_hi) :: "memory");
    uint64_t arkm_sched_end = ((uint64_t)arkm_sched_tsc_hi << 32) | arkm_sched_tsc_lo;
    uint64_t arkm_sched_elapsed = arkm_sched_end >= arkm_sched_start ?
                                  arkm_sched_end - arkm_sched_start : 0U;
    __atomic_store_n(&arkm_sched_last_cycles[arkm_sched_slot], arkm_sched_elapsed, __ATOMIC_RELAXED);
    __atomic_fetch_add(&arkm_sched_runs[arkm_sched_slot], 1U, __ATOMIC_RELAXED);
    uint64_t old_max = __atomic_load_n(&arkm_sched_max_cycles[arkm_sched_slot], __ATOMIC_RELAXED);
    while (arkm_sched_elapsed > old_max &&
           !__atomic_compare_exchange_n(&arkm_sched_max_cycles[arkm_sched_slot],
                                        &old_max, arkm_sched_elapsed, 1,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) { }
}

int arkm6_lifecycle_transition_locked(arkm6_process_t* p, uint8_t next) {
    if (!p || next > ARKM6_LIFE_REAPED) return 0;
    uint8_t current = p->lifecycle;
    if (current == next) return 1;
    int allowed = 0;
    switch (current) {
        case ARKM6_LIFE_CREATED: allowed = (next == ARKM6_LIFE_LOADING || next == ARKM6_LIFE_STOPPING); break;
        case ARKM6_LIFE_LOADING: allowed = (next == ARKM6_LIFE_READY || next == ARKM6_LIFE_STOPPING); break;
        case ARKM6_LIFE_READY: allowed = (next == ARKM6_LIFE_RUNNING || next == ARKM6_LIFE_BLOCKED || next == ARKM6_LIFE_STOPPING); break;
        case ARKM6_LIFE_RUNNING: allowed = (next == ARKM6_LIFE_READY || next == ARKM6_LIFE_BLOCKED || next == ARKM6_LIFE_STOPPING); break;
        case ARKM6_LIFE_BLOCKED: allowed = (next == ARKM6_LIFE_READY || next == ARKM6_LIFE_STOPPING); break;
        case ARKM6_LIFE_STOPPING: allowed = (next == ARKM6_LIFE_EXITED); break;
        case ARKM6_LIFE_EXITED: allowed = (next == ARKM6_LIFE_REAPED); break;
        default: allowed = 0; break;
    }
    if (!allowed) {
        __atomic_fetch_add(&arkm_prod_state.invariant_failures, 1U, __ATOMIC_RELAXED);
        return 0;
    }
    p->lifecycle = next;
    p->lifecycle_generation++;
    return 1;
}

cpu_context_t* timer_handler(cpu_context_t* current_context) {
    cpu_context_t* next_context = current_context;
    __sync_fetch_and_add(&arkm_irq_vector20_count, 1U);

    if (get_core_id() != bsp_apic_id) {
        /* Existing vector 0x20 remains the AP wake IPI. During a TSC
         * rendezvous, sample locally and acknowledge without changing LAPIC
         * timer programming or the interrupted context. */
        uint32_t request = __atomic_load_n(&arkm_tsc_probe_request, __ATOMIC_ACQUIRE);
        if (request != 0U) {
            int slot_i = smp_tss_slot_for_apic_id(get_core_id());
            if (slot_i >= 0 && slot_i < 32) {
                uint32_t slot = (uint32_t)slot_i;
                __atomic_store_n(&arkm_tsc_probe_values[slot],
                                 arkm_tsc_read_raw(), __ATOMIC_RELEASE);
                __atomic_fetch_or(&arkm_tsc_probe_ack_mask,
                                  (uint32_t)(1U << slot), __ATOMIC_RELEASE);
            }
        }
        uint32_t stress_request = __atomic_load_n(&arkm_rm_stress_request, __ATOMIC_ACQUIRE);
        int stress_slot_i = smp_tss_slot_for_apic_id(get_core_id());
        if (stress_request && stress_slot_i >= 0 && stress_slot_i < 32) {
            uint32_t stress_slot = (uint32_t)stress_slot_i;
            if (__atomic_load_n(&arkm_rm_stress_done[stress_slot], __ATOMIC_ACQUIRE) != stress_request) {
                uint32_t stress_pid = __atomic_load_n(&arkm_rm_stress_pid, __ATOMIC_RELAXED);
                uint32_t stress_generation = __atomic_load_n(&arkm_rm_stress_generation, __ATOMIC_RELAXED);
                for (uint32_t n = 0U; n < 8U; ++n) {
                    if (arkm_rm_reserve_identity(stress_pid, stress_generation, ARKM_RM_MEMORY, 1U)) {
                        arkm_rm_commit_identity(stress_pid, stress_generation, ARKM_RM_MEMORY, 1U);
                        arkm_rm_release_identity(stress_pid, stress_generation, ARKM_RM_MEMORY, 1U);
                        __atomic_fetch_add(&arkm_rm_stress_ops[stress_slot], 1U, __ATOMIC_RELAXED);
                    } else {
                        __atomic_fetch_add(&arkm_rm_stress_failures[stress_slot], 1U, __ATOMIC_RELAXED);
                    }
                }
                __atomic_store_n(&arkm_rm_stress_done[stress_slot], stress_request, __ATOMIC_RELEASE);
                __atomic_fetch_or(&arkm_rm_stress_ack_mask, (uint32_t)(1U << stress_slot), __ATOMIC_RELEASE);
            }
        }
        arkm_apic_eoi();
        return next_context;
    }

    timer_ticks++;
    qemu_hal_tick();
    amp_core_heartbeat(get_core_id());
    if (kconf_bg) background_task_worker();
    e1000_poll_rx();
    if (timer_ticks % 100 == 0 && fault_chain_counter > 0) { fault_chain_counter--; }
    if (timer_ticks % 100 == 0 && aegis_fault_score > 0) { aegis_fault_score--; }
    if (aegis_quarantine_ticks > 0) aegis_quarantine_ticks--;
    if (aegis_fault_score >= AEGIS_FAULT_SCORE_LIMIT && aegis_quarantine_ticks == 0) {
        aegis_quarantine_ticks = AEGIS_QUARANTINE_TICKS;
        log_telemetry(8, 0xAE6000FFULL);
    }

    if (kconf_sched && !luna_fs_preemption_disabled(get_core_id())) {
        if (!preemptive_scheduler_started) {
            /* Preserve the real BSP continuation (kernel_main's service loop)
             * as a schedulable Ring-0 context before selecting the first worker.
             * Without this bootstrap slot the first timer tick abandons the
             * kernel-main stack permanently, preventing recovery/reaper work. */
            uint32_t slot = ARKM_SCHED_BOOTSTRAP_SLOT;
            int bsp_slot_i = smp_tss_slot_for_apic_id(bsp_apic_id);
            uint32_t bsp_slot = (bsp_slot_i >= 0 && bsp_slot_i < 32) ?
                                (uint32_t)bsp_slot_i : 0U;
            task_queue[slot].id = slot;
            task_queue[slot].state = TASK_RUNNING;
            task_queue[slot].entry_point = NULL;
            thread_pool[slot].id = slot;
            thread_pool[slot].state = TASK_RUNNING;
            thread_pool[slot].context = current_context;
            thread_pool[slot].time_slice = 4U;
            advanced_sched_meta[slot].enabled = 1U;
            advanced_sched_meta[slot].priority = 1U;
            advanced_sched_meta[slot].timeslice = 4U;
            advanced_sched_meta[slot].budget = 4U;
            advanced_sched_meta[slot].cpu_owner = bsp_slot;
            advanced_sched_meta[slot].cpu_affinity = (1ULL << bsp_slot);
            advanced_sched_meta[slot].amp_flags = AMP_TASK_FLAG_PINNED;
            current_task_idx = slot;
            __atomic_store_n(&preemptive_scheduler_started, 1U, __ATOMIC_RELEASE);
            scheduler_tick();
        } else if (current_task_idx < MAX_TASKS &&
                   task_queue[current_task_idx].state == TASK_RUNNING) {
            thread_pool[current_task_idx].context = current_context;
            scheduler_tick();
        }

        if (current_task_idx < MAX_TASKS &&
            task_queue[current_task_idx].state == TASK_RUNNING &&
            thread_pool[current_task_idx].context != NULL) {
            next_context = thread_pool[current_task_idx].context;
        }
    }

    if (timer_ticks % 18 == 0) {
        if (golden_idt_checksum != 0 && calculate_checksum((uint8_t*)&idt, sizeof(idt)) != golden_idt_checksum) {
            idt_flush((uint64_t)&idtp);
            log_telemetry(6, 0xBAD1D7);
        }
        /* Never redraw the GUI from timer interrupt context: the dashboard
         * holds the screen lock and paints thousands of pixels. Defer to the
         * compositor worker and merely request a frame here. */
        dashboard_refresh_pending = 1U;
        screen_dirty = 1U;
        /* Core 1 is now a real sleep/wake monitor instead of a permanent
         * busy-spinner. */
        if (total_cpu_cores > 1U) apic_send_wakeup(local_apic_ids[1]);
    }

    /* Wake the compositor only when a screen update exists. */
    if (screen_dirty && total_cpu_cores > 2U)
        apic_send_wakeup(local_apic_ids[2]);

    /* Wake the AMP worker CPUs when real work is queued.  Idle APs remain in
     * HLT and therefore stop consuming host CPU when the system is quiet. */
    for (uint32_t cpu = 4U; cpu < total_cpu_cores && cpu < 32U; cpu++) {
        if (amp_cpu_state[cpu].online && amp_cpu_state[cpu].scheduler_ready &&
            amp_cpu_state[cpu].queued_tasks > 0U) {
            apic_send_wakeup(local_apic_ids[cpu]);
        }
    }

    if ((timer_ticks & 1ULL) == 0ULL)
        arkm_ring3_scheduler_kick();

    arkm_apic_eoi();
    return next_context;
}

cpu_context_t* arkm_ring3_scheduler_ipi_handler(cpu_context_t* interrupted_context) {
    if (!interrupted_context) {
        arkm_apic_eoi();
        return interrupted_context;
    }
    int slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (slot_i < 3 || slot_i >= 32) {
        arkm_apic_eoi();
        return interrupted_context;
    }
    uint32_t slot = (uint32_t)slot_i;
    uint64_t current_cr3 = 0ULL;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    current_cr3 &= ~0xFFFULL;
    int from_user = ((interrupted_context->cs & 3ULL) == 3ULL);
    arkm6_process_t* current_proc = from_user ?
        arkm6_find_process_by_cr3(current_cr3) : NULL;

    /* Do not switch in the middle of a syscall or an unrelated kernel worker.
     * The user context is preempted only after an architectural Ring-3 IRET
     * frame exists; Ring-0 dispatch is permitted only at the idle HLT point. */
    if (!from_user &&
        (current_cr3 != ((uint64_t)p4_table & ~0xFFFULL) ||
         !__atomic_load_n(&arkm_cpu_ring3_idle_ready[slot], __ATOMIC_ACQUIRE))) {
        arkm_apic_eoi();
        return interrupted_context;
    }
    if (from_user && (!current_proc || !current_proc->scheduler_ready)) {
        arkm_apic_eoi();
        return interrupted_context;
    }

    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    if (current_proc) {
        current_proc->saved_context = interrupted_context;
        current_proc->execution_context.rsp = interrupted_context->rsp;
        current_proc->execution_context.valid = 1;
        current_proc->last_tick = timer_ticks;
        current_proc->scheduler_runtime++;
        current_proc->state = ARKM6_PROC_READY;
        if (current_proc->lifecycle == ARKM6_LIFE_RUNNING)
            (void)arkm6_lifecycle_transition_locked(current_proc, ARKM6_LIFE_READY);
        if (current_proc->scheduler_quantum > 0U)
            current_proc->scheduler_quantum--;
        current_proc->run_after_tick = current_proc->scheduler_quantum == 0U ?
                                       timer_ticks + 1U : timer_ticks;
        /* Retain cpu_owner until CR3 has actually changed. This prevents a
         * second AP from entering the process while this AP still uses its
         * private kernel stack. */
    } else {
        __atomic_store_n(&arkm_cpu_ring3_idle_frame[slot], interrupted_context,
                         __ATOMIC_RELEASE);
    }

    arkm6_process_t* next = NULL;
    uint64_t best_score = 0ULL;
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        arkm6_process_t* p = &arkm6_processes[i];
        if (p->state != ARKM6_PROC_READY || !p->scheduler_ready ||
            !p->saved_context ||
            p->lifecycle == ARKM6_LIFE_STOPPING ||
            p->lifecycle == ARKM6_LIFE_EXITED ||
            p->lifecycle == ARKM6_LIFE_REAPED ||
            !arkm6_process_cpu_allowed(p, slot) || p->run_after_tick > timer_ticks)
            continue;
        if (p->cpu_owner != ARKM6_CPU_NONE && p != current_proc) continue;
        uint64_t wait = timer_ticks >= p->last_tick ? timer_ticks - p->last_tick : 0ULL;
        /* Aging dominates priority so best-effort work cannot starve. */
        uint64_t score = (wait << 16) +
                         ((uint64_t)p->scheduler_priority << 8) +
                         (p->scheduler_quantum & 0xFFU);
        if (!next || score > best_score) { next = p; best_score = score; }
    }

    if (!next) {
        /* No replacement is ready: leave the current user context running if
         * its quantum has not expired; otherwise return to the saved AP idle
         * frame and release the address space only after CR3 changes. */
        if (current_proc && arkm6_process_cpu_allowed(current_proc, slot) &&
            current_proc->run_after_tick <= timer_ticks) {
            next = current_proc;
        } else if (current_proc) {
            uint64_t kernel_cr3 = (uint64_t)p4_table;
            __asm__ volatile("mov %0, %%cr3" : : "r"(kernel_cr3) : "memory");
            arkm_cpu_set_active_cr3(kernel_cr3);
            current_proc->cpu_owner = ARKM6_CPU_NONE;
            current_proc->execution_context.valid = 1;
            tss_ap_array[slot].rsp0 = (uint64_t)&ring0_stack_ap_array[slot][8192];
            cpu_context_t* idle = (cpu_context_t*)(uintptr_t)
                __atomic_load_n(&arkm_cpu_ring3_idle_frame[slot], __ATOMIC_ACQUIRE);
            if (idle) {
                __atomic_store_n(&arkm_cpu_ring3_current_pid[slot], 0U, __ATOMIC_RELEASE);
                __atomic_store_n(&arkm_cpu_ring3_idle_ready[slot], 0U, __ATOMIC_RELEASE);
                arkm_unlock_irqrestore(&arkm6_process_lock, irq);
                arkm_apic_eoi();
                return idle;
            }
            current_proc->state = ARKM6_PROC_RUNNING;
            current_proc->cpu_owner = slot;
            current_proc->execution_context.valid = 2;
            tss_ap_array[slot].rsp0 = current_proc->kernel_stack_top;
            __asm__ volatile("mov %0, %%cr3" : : "r"(current_proc->cr3) : "memory");
            arkm_cpu_set_active_cr3(current_proc->cr3);
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
            arkm_apic_eoi();
            return current_proc->saved_context;
        } else {
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
            arkm_apic_eoi();
            return interrupted_context;
        }
    }

    if (current_proc != next) {
        /* Load the destination address space before releasing the source
         * process's CPU ownership. Kernel mappings contain every process stack. */
        __asm__ volatile("mov %0, %%cr3" : : "r"(next->cr3) : "memory");
        arkm_cpu_set_active_cr3(next->cr3);
        if (current_proc) {
            current_proc->cpu_owner = ARKM6_CPU_NONE;
            current_proc->execution_context.valid = 1;
        }
    }
    next->cpu_owner = slot;
    next->state = ARKM6_PROC_RUNNING;
    if (next->lifecycle == ARKM6_LIFE_READY)
        (void)arkm6_lifecycle_transition_locked(next, ARKM6_LIFE_RUNNING);
    next->execution_context.valid = 2;
    next->cpu_last = slot;
    next->last_tick = timer_ticks;
    if (next->scheduler_quantum == 0U) {
        uint32_t weight = (uint32_t)next->scheduler_priority + 1U;
        if (weight > 4U) weight = 4U;
        next->scheduler_quantum = ARKM6_RING3_QUANTUM_TICKS * weight;
    }
    tss_ap_array[slot].rsp0 = next->kernel_stack_top;
    __atomic_store_n(&arkm_cpu_ring3_current_pid[slot], next->pid, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_cpu_ring3_idle_ready[slot], 0U, __ATOMIC_RELEASE);
    cpu_context_t* resume = next->saved_context;
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    arkm_apic_eoi();
    return resume ? resume : interrupted_context;
}

void arkm_ring3_scheduler_kick(void) {
    if (!__atomic_load_n(&arkm_ring3_schedule_pending, __ATOMIC_ACQUIRE)) return;
    int runnable = 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        arkm6_process_t* p = &arkm6_processes[i];
        if (p->scheduler_ready && (p->state == ARKM6_PROC_READY ||
                                   p->state == ARKM6_PROC_RUNNING)) {
            runnable = 1;
            break;
        }
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    if (!runnable) {
        __atomic_store_n(&arkm_ring3_schedule_pending, 0U, __ATOMIC_RELEASE);
        return;
    }
    uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
    for (uint32_t slot = 3U; slot < total_cpu_cores && slot < 32U; ++slot) {
        if ((online & (1ULL << slot)) == 0ULL) continue;
        if (arkm_apic_send_fixed_ipi(local_apic_ids[slot],
                                    (uint8_t)ARKM_PROCESS_SCHED_VECTOR))
            __atomic_fetch_add(&arkm_ring3_schedule_ipi_count, 1U, __ATOMIC_RELAXED);
    }
}

void arkm6_tick(void) {
    if (timer_ticks == arkm6_tick_stamp) return;
    if (__sync_lock_test_and_set(&arkm6_tick_lock_word, 1U) != 0U) return;
    uint64_t tick = timer_ticks;
    if (tick != arkm6_tick_stamp) {
        arkm6_tick_stamp = tick;
        uint64_t process_irq;
        arkm_lock_irqsave(&arkm6_process_lock, &process_irq);
        arkm6_process_t* p = arkm6_current_process();
        if (p) {
            p->last_tick = tick;
            if (p->state == ARKM6_PROC_READY)
                (void)arkm6_lifecycle_transition_locked(p, ARKM6_LIFE_RUNNING);
        }
        arkm_unlock_irqrestore(&arkm6_process_lock, process_irq);
        if ((tick & 0x7FU) == 0U) {
            arkm6_event_push(ARKM6_EVT_GENERIC, tick, amp_foundation.online_mask);
            arkm6_audit_record(ARKM6_EVT_GENERIC, 0x2200U, tick, amp_foundation.schedulable_mask);
        }
        if ((tick & 0xFFU) == 0U) {
            for (uint32_t i = 0; i < arkm6_driver_count; i++) {
                if (arkm6_drivers[i].active) arkm6_drivers[i].last_tick = tick;
            }
        }
    }
    __sync_lock_release(&arkm6_tick_lock_word);
}

void arkm6_amp_role_tick(uint32_t apic_id) {
    arkm6_event_t ev;
    if (!arkm6_event_pop(&ev)) return;
    int slot = smp_tss_slot_for_apic_id(apic_id);
    if (slot < 0 || slot >= 32) return;
    amp_role_t role = (amp_role_t)amp_cpu_state[slot].amp_role;
    if (role == AMP_ROLE_NETWORK && ev.type == ARKM6_EVT_NETWORK) {
        amp_cpu_state[slot].software_ops++;
    } else if ((role == AMP_ROLE_STORAGE || role == AMP_ROLE_IO) &&
               (ev.type == ARKM6_EVT_DEVICE || ev.type == ARKM6_EVT_AUDIO || ev.type == ARKM6_EVT_USB)) {
        amp_cpu_state[slot].software_ops++;
    } else if (role == AMP_ROLE_COMPUTE || role == AMP_ROLE_PERFORMANCE) {
        amp_cpu_state[slot].software_ops++;
    } else {
        amp_cpu_state[slot].idle_ticks++;
    }
}

uint64_t sys_luna6_sched_policy(uint64_t param) {
    if (!validate_user_writable_pointer(param, sizeof(arkm6_sched_policy_args_t))) return (uint64_t)-1;
    arkm6_sched_policy_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    arkm6_process_t* cur = arkm6_current_process();
    if (!cur) return (uint64_t)-1;
    arkm6_process_t* target = cur;
    if (a.pid && a.pid != cur->pid) {
        if (!arkm6_caps_allow(ARKM6_CAP_ADMIN)) return (uint64_t)-1;
        target = arkm6_find_process(a.pid);
        if (!target) return (uint64_t)-1;
    }
    if (a.op == 0U) {
        a.pid = target->pid;
        a.amp_role = target->amp_role;
        a.cpu_mask = target->affinity_mask;
        a.flags = 0U;
        if (!aegis_copy_to_user(param, &a, sizeof(a))) return (uint64_t)-1;
        return 0;
    }
    if (!arkm6_caps_allow(ARKM6_CAP_PROCESS)) return (uint64_t)-1;
    if (a.op == 1U) {
        uint64_t mask = a.cpu_mask & amp_foundation.schedulable_mask;
        if (!mask) return (uint64_t)-1;
        target->affinity_mask = mask;
        for (uint32_t ti = 0U; ti < ARKM6_MAX_THREADS; ++ti)
            if (arkm6_threads[ti].state != 0U && arkm6_threads[ti].pid == target->pid)
                arkm6_threads[ti].affinity_mask = mask;
        __atomic_store_n(&arkm_ring3_schedule_pending, 1U, __ATOMIC_RELEASE);
        arkm6_audit_record(ARKM6_EVT_PROCESS, 0x1010U, target->pid, mask);
        amp_rebalance_tasks();
        arkm_ring3_scheduler_kick();
        return 0;
    }
    if (a.op == 2U) {
        if (a.amp_role >= AMP_ROLE_MAX) return (uint64_t)-1;
        target->amp_role = (uint8_t)a.amp_role;
        arkm6_audit_record(ARKM6_EVT_PROCESS, 0x1011U, target->pid, target->amp_role);
        amp_rebalance_tasks();
        return 0;
    }
    return (uint64_t)-1;
}

int create_task(void (*entry_point)()) {
    for (int i = 0; i < (int)ARKM_SCHED_BOOTSTRAP_SLOT; i++) {
        if (task_queue[i].state == TASK_FREE) {
            task_queue[i].id = i;
            task_queue[i].state = TASK_RUNNING;
            task_queue[i].entry_point = entry_point;
            thread_pool[i].id = i;
            thread_pool[i].state = TASK_RUNNING;
            scheduler_build_context((uint32_t)i);

            /* The first two kernel service tasks stay on the BSP's proven
             * preemptive context engine.  Additional tasks are eligible for
             * the AMP software execution path once their advanced scheduling
             * metadata has been initialized. */
            advanced_sched_meta[i].amp_flags =
                ((uint32_t)i < 2U) ? AMP_TASK_FLAG_PINNED :
                           (AMP_TASK_FLAG_DIRECT_EXEC | AMP_TASK_FLAG_MIGRATABLE);
            advanced_sched_meta[i].cpu_owner = 0xFFFFFFFFU;
            return i;
        }
    }
    return -1;
}

void task_bootstrap(uint64_t task_id) {
    if (task_id >= MAX_TASKS) {
        for (;;) __asm__ volatile("hlt");
    }

    while (task_queue[task_id].state == TASK_RUNNING) {
        if (!kconf_sched) {
            __asm__ volatile("hlt");
            continue;
        }

        void (*entry)(void) = task_queue[task_id].entry_point;
        if (!entry) break;

        entry();
        task_queue[task_id].execution_count++;

        /* Preserve the old one-work-unit-per-tick behavior while allowing
         * the timer interrupt to preempt this task asynchronously. */
        __asm__ volatile("hlt");
    }

    thread_pool[task_id].state = TASK_FREE;
    task_queue[task_id].state = TASK_FREE;
    for (;;) __asm__ volatile("hlt");
}

void task_a_mem_monitor() {
    int prev_win = active_window_id;
    window_set_active(0);
    char cnt_str[16];
    uint32_t free_pages = TOTAL_PAGES - (get_used_ram_kb() / 4);
    itoa_dec(free_pages, cnt_str);
    print_string(20, 50, "SYS FREE PAGES :", 100, 255, 100);
    draw_rect(240, 50, 100, 16, 20, 25, 30);
    print_string(300, 50, cnt_str, 255, 255, 255);
    window_set_active(prev_win);
}

void task_b_watchdog() {
    int prev_win = active_window_id;
    window_set_active(0);
    char cnt_str[16];
    itoa_dec(timer_ticks, cnt_str);
    print_string(20, 70, "SYS UPTIME TICKS:", 255, 200, 100);
    draw_rect(240, 70, 100, 16, 20, 25, 30);
    print_string(300, 70, cnt_str, 255, 255, 255);
    window_set_active(prev_win);
}

void background_task_worker() {
    if (active_bg_tasks > 0) {
        bg_task_counter++;
    }
}

uint64_t arkm_ring3_cpu_affinity_default(void) {
    uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
    uint64_t mask = 0ULL;
    /* BSP, AP1 monitor and AP2 compositor retain their established roles.
     * AP slots 3+ are the user-process execution pool. */
    for (uint32_t slot = 3U; slot < total_cpu_cores && slot < 32U; ++slot)
        if (online & (1ULL << slot)) mask |= (1ULL << slot);
    return mask;
}

process_context_t_extended* arkm_get_app_context(void) {
    uint64_t cr3 = 0ULL;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    cr3 &= ~0xFFFULL;
    if (cr3 && cr3 != ((uint64_t)p4_table & ~0xFFFULL) &&
        cr3 != ((uint64_t)user_pml4 & ~0xFFFULL)) {
        for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
            arkm6_process_t* proc = &arkm6_processes[i];
            /* Keep resolving the PCB through EXITED so sys_exit can clear
             * that process's own context before the deferred reaper recycles
             * the slot.  REAPED slots are zeroed/reused by the reaper. */
            if (proc->state != ARKM6_PROC_FREE && proc->scheduler_ready &&
                (proc->cr3 & ~0xFFFULL) == cr3)
                return &proc->execution_context;
        }
    }
    return &arkm_boot_app_context;
}

cpu_context_t* arkm_process_prepare_idle_resume(void) {
    int slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (slot_i < 3 || slot_i >= 32) return NULL;
    uint32_t slot = (uint32_t)slot_i;
    uint64_t cr3 = 0ULL;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    arkm6_process_t* p = arkm6_find_process_by_cr3(cr3);
    cpu_context_t* idle = (cpu_context_t*)(uintptr_t)
        __atomic_load_n(&arkm_cpu_ring3_idle_frame[slot], __ATOMIC_ACQUIRE);
    if (p) {
        p->cpu_owner = ARKM6_CPU_NONE;
        p->saved_context = NULL;
        p->execution_context.valid = 0;
    }
    __atomic_store_n(&arkm_cpu_ring3_current_pid[slot], 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_cpu_ring3_idle_ready[slot], 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_cpu_ring3_idle_frame[slot], NULL, __ATOMIC_RELEASE);
    tss_ap_array[slot].rsp0 = (uint64_t)&ring0_stack_ap_array[slot][8192];
    uint64_t kernel_cr3 = (uint64_t)p4_table;
    __asm__ volatile("mov %0, %%cr3" : : "r"(kernel_cr3) : "memory");
    arkm_cpu_set_active_cr3(kernel_cr3);
    if (__atomic_load_n(&arkm_oom_stop_cr3, __ATOMIC_ACQUIRE) ==
        (cr3 & ~0xFFFULL)) {
        /* The worker observes the now-inactive CR3 and releases the stop
         * transaction. Keep the target published until that observation. */
        __atomic_store_n(&arkm_oom_stop_ack, 1U, __ATOMIC_RELEASE);
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    return idle;
}

void arkm_process_cpu_idle_loop(void) {
    int slot_i = smp_tss_slot_for_apic_id(get_core_id());
    if (slot_i < 3 || slot_i >= 32) {
        for (;;) __asm__ volatile("cli; hlt");
    }
    uint32_t slot = (uint32_t)slot_i;
    uint64_t kernel_cr3 = (uint64_t)p4_table;
    __asm__ volatile("mov %0, %%cr3" : : "r"(kernel_cr3) : "memory");
    arkm_cpu_set_active_cr3(kernel_cr3);
    tss_ap_array[slot].rsp0 = (uint64_t)&ring0_stack_ap_array[slot][8192];
    for (;;) {
        arkm_x7_s3_ap_park_if_requested();
        /* Preserve the existing AMP work path on slots 4+ between Ring-3
         * dispatches. Slot 3 remains the dedicated general user worker. */
        if (slot >= 4U) (void)amp_dispatch_once(get_core_id());
        amp_core_heartbeat(get_core_id());
        __atomic_store_n(&arkm_cpu_ring3_idle_ready[slot], 1U, __ATOMIC_RELEASE);
        __asm__ volatile("sti; hlt" ::: "memory");
        __atomic_store_n(&arkm_cpu_ring3_idle_ready[slot], 0U, __ATOMIC_RELEASE);
    }
}

uint32_t arkm_process_pid_for_cr3(uint64_t cr3) {
    if (!cr3) return 0U;
    uint32_t pid = 0U;
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        const arkm6_process_t* p = &arkm6_processes[i];
        if (p->state != ARKM6_PROC_FREE && p->cr3 == (cr3 & ~0xFFFULL) &&
            p->lifecycle != ARKM6_LIFE_EXITED && p->lifecycle != ARKM6_LIFE_REAPED) {
            pid = p->pid;
            break;
        }
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    if (!pid && cr3 == (uint64_t)user_pml4) pid = 1U;
    return pid;
}

int arkm_cr3_active_on_any_cpu(uint64_t cr3) {
    if (!cr3) return 0;
    uint64_t target = cr3 & ~0xFFFULL;
    uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        if ((online & (1ULL << slot)) == 0ULL) continue;
        if (__atomic_load_n(&arkm_cpu_active_cr3[slot], __ATOMIC_ACQUIRE) == target)
            return 1;
    }
    return 0;
}
