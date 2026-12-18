#include "arkm/kernel.h"

spinlock_t net_stack_lock = 0;

uint32_t state_file_lba = 0;

volatile uint32_t arkm_oom_inflight;

ipc_message_t ipc_bus[MAX_IPC_MESSAGES];

spinlock_t ipc_lock = 0;

micro_service_slot_t micro_registry[MAX_MICRO_SERVICES];

int registered_services_count = 0;

spinlock_t arkm_service_graph_lock = 0;

volatile int arkm_service_restart_id = -1;

volatile uint8_t arkm_service_restart_loading = 0U;

spinlock_t arkm_loader_lock = 0;

arkm6_domain_t arkm6_domains[ARKM6_MAX_DOMAINS];

arkm6_pipe_t arkm6_pipes[ARKM6_MAX_PIPES];

spinlock_t arkm6_process_lock = 0;

spinlock_t arkm6_audit_lock = 0;

uint32_t arkm6_next_domain = 2U;

uint32_t arkm6_audit_head = 0;

syscall_ptr_t syscall_table[MAX_SYSCALLS];

uint64_t sys_ipc_send(uint64_t msg_ptr) {
    ipc_message_t user_msg;
    if (!aegis_copy_from_user(&user_msg, msg_ptr, sizeof(user_msg))) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&ipc_lock, &flags);
    for (int i = 0; i < MAX_IPC_MESSAGES; i++) {
        if (ipc_bus[i].valid == 0) {
            memcpy(&ipc_bus[i], &user_msg, sizeof(ipc_message_t));
            ipc_bus[i].sender_id = current_task_idx; 
            ipc_bus[i].valid = 1;
            log_telemetry(7, ipc_bus[i].receiver_id); 
            arkm_unlock_irqrestore(&ipc_lock, flags);
            return 1; 
        }
    }
    arkm_unlock_irqrestore(&ipc_lock, flags);
    return 0; 
}

uint64_t sys_ipc_recv(uint64_t buffer_ptr) {
    if (!validate_user_writable_pointer(buffer_ptr, sizeof(ipc_message_t))) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&ipc_lock, &flags);
    for (int i = 0; i < MAX_IPC_MESSAGES; i++) {
        if (ipc_bus[i].valid == 1 && ipc_bus[i].receiver_id == current_task_idx) {
            int copied = aegis_copy_to_user(buffer_ptr, &ipc_bus[i], sizeof(ipc_message_t));
            if (copied) ipc_bus[i].valid = 0;
            arkm_unlock_irqrestore(&ipc_lock, flags);
            return copied ? 1U : 0U;
        }
    }
    arkm_unlock_irqrestore(&ipc_lock, flags);
    return 0; 
}

int microkernel_register_service(const char* name, uint64_t cr3, uint64_t rsp, uint64_t entry, int win_id) {
    uint64_t irq = 0ULL;
    int result = -1;
    int restarting = 0;
    uint64_t saved_caps = 0ULL, saved_affinity = 0ULL;
    uint32_t saved_domain = 0U, saved_uid = 0U, saved_gid = 0U;
    uint8_t saved_policy_valid = 0U;
    arkm_lock_irqsave(&arkm_service_graph_lock, &irq);
    if (arkm_service_restart_loading && arkm_service_restart_id >= 0 &&
        arkm_service_restart_id < registered_services_count) {
        int idx = arkm_service_restart_id;
        micro_service_slot_t* svc = &micro_registry[idx];
        restarting = 1;
        saved_caps = svc->saved_capabilities;
        saved_affinity = svc->saved_affinity_mask;
        saved_domain = svc->saved_domain_id;
        saved_uid = svc->saved_uid;
        saved_gid = svc->saved_gid;
        saved_policy_valid = svc->saved_policy_valid;
        svc->cr3 = cr3;
        svc->retired_cr3 = 0U;
        svc->rsp = rsp;
        svc->entry = entry;
        svc->win_id = win_id;
        svc->active_status = 1;
        svc->restart_pending = 0U;
        svc->restart_after_tick = 0U;
        svc->restart_attempts = 0U;
        svc->last_fault_reason = 0U;
        /* Preserve dependency graph, crash-window history and saved policy. */
        if (name) {
            uint32_t n = 0U;
            while (name[n] && n < sizeof(svc->name) - 1U) { svc->name[n] = name[n]; n++; }
            svc->name[n] = '\0';
        }
        result = idx;
    } else if (registered_services_count < MAX_MICRO_SERVICES) {
        int idx = registered_services_count++;
        memset(&micro_registry[idx], 0, sizeof(micro_registry[idx]));
        micro_registry[idx].service_id = (uint32_t)idx;
        if (name) {
            uint32_t n = 0U;
            while (name[n] && n < sizeof(micro_registry[idx].name) - 1U) {
                micro_registry[idx].name[n] = name[n]; n++;
            }
            micro_registry[idx].name[n] = '\0';
        }
        micro_registry[idx].cr3 = cr3;
        micro_registry[idx].rsp = rsp;
        micro_registry[idx].entry = entry;
        micro_registry[idx].win_id = win_id;
        micro_registry[idx].active_status = 1;
        result = idx;
    }
    arkm_unlock_irqrestore(&arkm_service_graph_lock, irq);

    if (result >= 0) {
        if (restarting && saved_policy_valid)
            arkm_service_restore_process_policy(cr3, saved_caps, saved_affinity,
                                                saved_domain, saved_uid, saved_gid);
        arkm_service_capture_process_policy((uint32_t)result, cr3);
    }
    return result;
}

int arkm_service_graph_reaches_locked(uint32_t from, uint32_t target) {
    uint32_t stack[MAX_MICRO_SERVICES];
    uint64_t visited[2] = {0ULL, 0ULL};
    uint32_t top = 0U;
    if (from >= (uint32_t)registered_services_count ||
        target >= (uint32_t)registered_services_count) return 0;
    stack[top++] = from;
    visited[from >> 6] |= 1ULL << (from & 63U);
    while (top != 0U) {
        uint32_t node = stack[--top];
        if (node == target) return 1;
        for (uint32_t dep = 0U; dep < (uint32_t)registered_services_count; ++dep) {
            uint64_t dep_bit = 1ULL << (dep & 63U);
            uint32_t dep_word = dep >> 6;
            if ((micro_registry[node].dependency_mask[dep_word] & dep_bit) == 0ULL)
                continue;
            /* Mark on enqueue, not dequeue: every graph node is pushed at most
             * once, so a dense DAG cannot overflow the bounded DFS stack. */
            if (!(visited[dep_word] & dep_bit)) {
                if (top >= MAX_MICRO_SERVICES) return 0;
                visited[dep_word] |= dep_bit;
                stack[top++] = dep;
            }
        }
    }
    return 0;
}

int arkm_service_dependency_set(uint32_t service_id, uint32_t prerequisite_id) {
    if (service_id >= MAX_MICRO_SERVICES || prerequisite_id >= MAX_MICRO_SERVICES ||
        service_id == prerequisite_id) return 0;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&arkm_service_graph_lock, &irq);
    if (service_id >= (uint32_t)registered_services_count ||
        prerequisite_id >= (uint32_t)registered_services_count ||
        micro_registry[service_id].active_status == 0 ||
        micro_registry[prerequisite_id].active_status == 0 ||
        arkm_service_graph_reaches_locked(prerequisite_id, service_id)) {
        arkm_unlock_irqrestore(&arkm_service_graph_lock, irq);
        return 0;
    }
    micro_registry[service_id].dependency_mask[prerequisite_id >> 6] |=
        (1ULL << (prerequisite_id & 63U));
    micro_registry[service_id].dependency_generation++;
    arkm_unlock_irqrestore(&arkm_service_graph_lock, irq);
    advanced_trace(0x10D1U,
                   ((uint64_t)service_id << 32) | prerequisite_id, 1ULL);
    return 1;
}

int arkm_service_dependencies_ready(uint32_t service_id) {
    if (service_id >= (uint32_t)registered_services_count) return 0;
    int ready = 1;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&arkm_service_graph_lock, &irq);
    micro_service_slot_t* svc = &micro_registry[service_id];
    for (uint32_t dep = 0U; dep < (uint32_t)registered_services_count; ++dep) {
        if ((svc->dependency_mask[dep >> 6] & (1ULL << (dep & 63U))) == 0ULL)
            continue;
        int state = micro_registry[dep].active_status;
        if (state == 3) { ready = -1; break; }
        if (state != 1) ready = 0;
    }
    arkm_unlock_irqrestore(&arkm_service_graph_lock, irq);
    return ready;
}

void arkm_service_note_crash(micro_service_slot_t* svc, uint64_t now) {
    if (!svc) return;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&arkm_service_graph_lock, &irq);
    if (svc->crash_window_count == 0U || now < svc->crash_window_start ||
        now - svc->crash_window_start > 600ULL) {
        svc->crash_window_start = now;
        svc->crash_window_count = 0U;
    }
    svc->crash_window_count++;
    svc->crash_count++;
    svc->last_fault_tick = now;
    if (svc->crash_window_count >= 5U) {
        svc->active_status = 3;
        svc->restart_pending = 0U;
        svc->quarantine_until_tick = now + 600ULL;
    } else {
        uint32_t shift = svc->crash_window_count > 6U ? 6U : svc->crash_window_count - 1U;
        svc->active_status = 2;
        svc->restart_after_tick = now + (18ULL << shift);
        svc->restart_pending = 1U;
    }
    arkm_unlock_irqrestore(&arkm_service_graph_lock, irq);
}

int load_elf_from_vfs(const char* filename) {
    /* The loader performs blocking FAT/storage I/O. Serialize it and suppress
     * only this CPU's kernel-task preemption; leave hardware interrupts live. */
    luna_fs_lock_enter();
    spin_lock(&arkm_loader_lock);
    int rc = arkm_load_elf_from_vfs_unlocked(filename);
    spin_unlock(&arkm_loader_lock);
    luna_fs_lock_leave();
    return rc;
}

uint64_t trigger_syscall(uint64_t sys_num, uint64_t param) {
    uint64_t ret;
    __asm__ volatile ("int $0x80" : "=a" (ret) : "D" (sys_num), "S" (param) : "memory");
    return ret;
}

uint64_t sys_alloc_pages(uint64_t num_pages) {
    int allocated = 0;
    for(uint64_t p = 0; p < num_pages; p++) {
        if (pmm_alloc_page()) allocated++;
        else break;
    }
    return allocated;
}

uint64_t sys_disk_write(uint64_t buffer_ptr) {
    log_telemetry(5, 0xAA);

    if (!validate_user_pointer(buffer_ptr, 512U) || state_file_lba == 0) return 0;

    void* phys_buf = kmalloc(512);
    if (!phys_buf) return 0;

    if (!aegis_copy_from_user(phys_buf, buffer_ptr, 512U)) { kfree(phys_buf); return 0; }

    if (app_context.window_buffer) {
        uint32_t* win_buf = app_context.window_buffer;
        uint32_t color = 0x00FFFF;
        if (((char*)phys_buf)[0] == 'A' && ((char*)phys_buf)[1] == 'I') {
            color = 0xFF00FF;
        }
        for (int i = 0; i < 200 * 200; i++) {
            win_buf[i] = color;
        }
    }

    ata_write_sector(state_file_lba, (uint8_t*)phys_buf);
    kfree(phys_buf);
    return 1;
}

uint64_t sys_disk_read(uint64_t buffer_ptr) {
    log_telemetry(5, 0xBB);

    if (!validate_user_writable_pointer(buffer_ptr, 512U) || state_file_lba == 0) return 0;

    void* phys_buf = kmalloc(512);
    if (!phys_buf) return 0;

    ata_read_sector(state_file_lba, (uint8_t*)phys_buf);
    if (!aegis_copy_to_user(buffer_ptr, phys_buf, 512U)) { kfree(phys_buf); return 0; }
    kfree(phys_buf);
    return buffer_ptr;
}

uint64_t sys_run_app(uint64_t filename_ptr) {
    char filename[128];
    if (!luna_copy_user_string(filename_ptr, filename, sizeof(filename))) return (uint64_t)-1;
    return (uint64_t)(int64_t)load_elf_from_vfs(filename);
}

uint64_t sys_draw_text_ui(uint64_t param) {
    ui_text_t text;
    if (!app_context.valid || !validate_user_pointer(param, sizeof(text))) return 0;
    if (!aegis_copy_from_user(&text, param, sizeof(text))) return (uint64_t)-1;

    /* The complete structure was range-checked before the snapshot. Require a
     * terminator in the fixed-size ABI field before passing it to the renderer. */
    char safe_text[sizeof(text.text)];
    size_t n = 0U;
    while (n < sizeof(text.text) && text.text[n] != '\0') {
        safe_text[n] = text.text[n];
        n++;
    }
    if (n == sizeof(text.text)) return (uint64_t)-1;
    safe_text[n] = '\0';

    for (int i = 0; i < registered_services_count; i++) {
        if (micro_registry[i].cr3 == app_context.cr3) {
            window_print_string(micro_registry[i].win_id, text.x, text.y, safe_text,
                                (text.color >> 16) & 0xFF,
                                (text.color >> 8) & 0xFF,
                                text.color & 0xFF);
            if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
            return 1;
        }
    }
    return 0;
}

uint64_t sys_posix_fork(uint64_t unused) {
    (void)unused;
    uint64_t flags;
    arkm_lock_irqsave(&pmm_lock, &flags);

    uint64_t* child_pml4 = (uint64_t*)pmm_alloc_page();
    if (!child_pml4) { arkm_unlock_irqrestore(&pmm_lock, flags); return (uint64_t)-1; }
    memset(child_pml4, 0, PAGE_SIZE);

    uint64_t* parent_pml4 = (uint64_t*)app_context.cr3;
    for (int i = 0; i < 512; i++) {
        child_pml4[i] = parent_pml4[i];
    }

    /* ARKM-X uses private user page-table levels before sharing leaf pages as COW. */
    if (!arkm_x7_prepare_fork(parent_pml4, child_pml4)) {
        pmm_free_page(child_pml4);
        arkm_unlock_irqrestore(&pmm_lock, flags);
        return (uint64_t)-1;
    }

    uint64_t child_stack_phys = (uint64_t)pmm_alloc_page();
    uint64_t child_stack_virt = 0x70000000;
    vmm_map_page(child_pml4, child_stack_virt, child_stack_phys, 0x07);

    memcpy((void*)child_stack_phys, (void*)(app_context.rsp - PAGE_SIZE), PAGE_SIZE);

    arkm_unlock_irqrestore(&pmm_lock, flags);
    log_telemetry(10, (uint64_t)child_pml4);

    return 200;
}

uint64_t sys_listen(uint64_t param) {
    (void)param;
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = arkm_rm_generation_for_pid(pid);
    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    arkm_socket_t* listener = &socket_table[0];
    if (!arkm_socket_owned_by(listener, pid, generation)) {
        arkm_unlock_irqrestore(&net_stack_lock, flags);
        return (uint64_t)-1;
    }
    listener->state = SOCK_STATE_LISTEN;
    arkm_unlock_irqrestore(&net_stack_lock, flags);
    return 0;
}

uint64_t sys_chmod(uint64_t param) {
    (void)param;
    return 1;
}

uint64_t sys_accept(uint64_t param) {
    (void)param;
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = arkm_rm_generation_for_pid(pid);
    uint64_t flags;
    while (1) {
        arkm_lock_irqsave(&net_stack_lock, &flags);
        for (int i = 0; i < MAX_SOCKETS; i++) {
            arkm_socket_t* sock = &socket_table[i];
            if (sock->in_use && sock->owner_pid == pid &&
                sock->owner_generation == generation &&
                sock->state == SOCK_STATE_ESTABLISHED) {
                int id = sock->id;
                arkm_unlock_irqrestore(&net_stack_lock, flags);
                return (uint64_t)id;
            }
        }
        arkm_unlock_irqrestore(&net_stack_lock, flags);
        __asm__ volatile("pause");
    }
    return (uint64_t)-1;
}

uint64_t sys_recv(uint64_t param) {
    if (!validate_user_writable_pointer(param, 2048U)) return (uint64_t)-1;
    uint8_t kernel_buf[2048];
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = arkm_rm_generation_for_pid(pid);
    uint64_t flags;
    for (;;) {
        arkm_lock_irqsave(&net_stack_lock, &flags);
        for (int i = 0; i < MAX_SOCKETS; i++) {
            arkm_socket_t* sock = &socket_table[i];
            if (!sock->in_use || sock->owner_pid != pid ||
                sock->owner_generation != generation ||
                sock->state != SOCK_STATE_ESTABLISHED) continue;
            uint64_t bytes_read = 0U;
            while (sock->rx_buffer_tail != sock->rx_buffer_head && bytes_read < sizeof(kernel_buf)) {
                kernel_buf[bytes_read++] = sock->rx_ring[sock->rx_buffer_tail];
                sock->rx_buffer_tail = (sock->rx_buffer_tail + 1U) % 4096U;
            }
            if (bytes_read) {
                arkm_unlock_irqrestore(&net_stack_lock, flags);
                if (!aegis_copy_to_user(param, kernel_buf, (size_t)bytes_read)) return (uint64_t)-1;
                return bytes_read;
            }
        }
        arkm_unlock_irqrestore(&net_stack_lock, flags);
        __asm__ volatile("pause");
    }
}

uint64_t sys_accept_next(uint64_t param) {
    (void)param;
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = arkm_rm_generation_for_pid(pid);
    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    for (int i = 0; i < MAX_SOCKETS; i++) {
        arkm_socket_t* sock = &socket_table[i];
        if (sock->in_use && sock->owner_pid == pid &&
            sock->owner_generation == generation &&
            sock->state == SOCK_STATE_ESTABLISHED && !sock->accept_claimed) {
            sock->accept_claimed = 1U;
            int id = sock->id;
            arkm_unlock_irqrestore(&net_stack_lock, flags);
            return (uint64_t)id;
        }
    }
    arkm_unlock_irqrestore(&net_stack_lock, flags);
    return (uint64_t)-1;
}

uint64_t sys_recv_fd(uint64_t param) {
    sys_recv_fd_args_t user_args;
    if (!validate_user_pointer(param, sizeof(user_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&user_args, param, sizeof(user_args))) return (uint64_t)-1;
    if (user_args.len > 2048U) user_args.len = 2048U;
    const sys_recv_fd_args_t* args = &user_args;
    int idx = args->sockfd - 3;
    if (idx < 0 || idx >= MAX_SOCKETS) return (uint64_t)-1;
    if (args->len != 0U &&
        !validate_user_writable_pointer((uint64_t)args->buf, args->len))
        return (uint64_t)-1;
    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    arkm_socket_t* sock = &socket_table[idx];
    uint32_t current_pid = arkm6_current_pid_fast();
    uint32_t current_generation = arkm_rm_generation_for_pid(current_pid);
    if (!sock->in_use || sock->id != args->sockfd || sock->owner_pid != current_pid ||
        sock->owner_generation != current_generation) {
        arkm_unlock_irqrestore(&net_stack_lock, flags);
        return (uint64_t)-1;
    }
    uint8_t kernel_buf[2048];
    size_t n = 0U;
    while (sock->rx_buffer_tail != sock->rx_buffer_head && n < args->len) {
        kernel_buf[n++] = sock->rx_ring[sock->rx_buffer_tail];
        sock->rx_buffer_tail = (sock->rx_buffer_tail + 1U) % 4096U;
    }
    arkm_unlock_irqrestore(&net_stack_lock, flags);
    if (n != 0U && !aegis_copy_to_user((uint64_t)(uintptr_t)args->buf, kernel_buf, n)) return (uint64_t)-1;
    return n;
}

uint64_t sys_yield(uint64_t param) {
    (void)param;
    __asm__ volatile("pause");
    return 0;
}

uint64_t sys_send(uint64_t param) {
    if (!arkm_x7_ns_net_allowed()) return (uint64_t)-1;
    sys_send_args_t user_args;
    if (!validate_user_pointer(param, sizeof(user_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&user_args, param, sizeof(user_args))) return (uint64_t)-1;
    const sys_send_args_t* args = &user_args;
    if (args->len == 0U) return 0U;
    uint32_t body_len = args->len > 1400U ? 1400U : (uint32_t)args->len;
    if (!validate_user_pointer((uint64_t)args->buf, body_len)) return (uint64_t)-1;
    int s_idx = args->sockfd - 3;
    if(s_idx < 0 || s_idx >= MAX_SOCKETS) return (uint64_t)-1;
    arkm_socket_t* sock = &socket_table[s_idx];
    uint32_t current_pid = arkm6_current_pid_fast();
    uint32_t current_generation = arkm_rm_generation_for_pid(current_pid);

    // Safely clip each TCP segment below the Ethernet MTU. Applications may
    // call sys_send() repeatedly for larger responses.
    uint8_t out_pkt[2048];
    ethernet_hdr_t *eth = (ethernet_hdr_t *)out_pkt;
    ipv4_hdr_t *ip   = (ipv4_hdr_t *)(out_pkt + sizeof(ethernet_hdr_t));
    tcp_hdr_t *tcp   = (tcp_hdr_t *)(out_pkt + sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t));
    uint8_t *payload = out_pkt + sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t) + sizeof(tcp_hdr_t);

    uint8_t dest_mac[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    uint64_t net_flags;
    arkm_lock_irqsave(&net_stack_lock, &net_flags);
    if (!sock->in_use || sock->owner_pid != current_pid ||
        sock->owner_generation != current_generation ||
        sock->state != SOCK_STATE_ESTABLISHED) {
        arkm_unlock_irqrestore(&net_stack_lock, net_flags);
        return (uint64_t)-1;
    }
    for (int i = 0; i < MAX_ARP_ENTRIES; i++) {
        if (arp_table[i].valid && arp_table[i].ip == sock->remote_ip) {
            memcpy(dest_mac, arp_table[i].mac, 6);
            break;
        }
    }

    uint32_t seq = sock->snd_nxt;
    uint32_t ack = sock->expected_ack;
    uint32_t remote_ip = sock->remote_ip;
    uint16_t local_port = sock->local_port;
    uint16_t remote_port = sock->remote_port;

    memcpy(eth->dest_mac, dest_mac, 6);
    memcpy(eth->src_mac, mac_addr, 6);
    eth->ethertype = htons(0x0800);

    ip->version_ihl = 0x45;
    ip->tos = 0;
    ip->total_len = htons(sizeof(ipv4_hdr_t) + sizeof(tcp_hdr_t) + body_len);
    ip->id = htons(0);
    ip->flags_offset = 0;
    ip->ttl = 64;
    ip->protocol = 6;
    ip->src_ip = local_kernel_ip;
    ip->dest_ip = remote_ip;
    ip->checksum = 0;
    ip->checksum = net_checksum(ip, sizeof(ipv4_hdr_t));

    tcp->src_port = htons(local_port);
    tcp->dest_port = htons(remote_port);
    tcp->seq_num = htonl(seq);
    tcp->ack_num = htonl(ack);
    tcp->data_offset = (sizeof(tcp_hdr_t) / 4) << 4;
    // PSH | ACK only. sys_send() never terminates the TCP session.
    tcp->flags = 0x18;
    tcp->window_size = htons(8192);
    tcp->checksum = 0;
    tcp->urgent_ptr = 0;

    if (!aegis_copy_from_user(payload, (uint64_t)(uintptr_t)args->buf, body_len)) return (uint64_t)-1;

    struct { uint32_t src_ip; uint32_t dest_ip; uint8_t zero; uint8_t protocol; uint16_t tcp_len; } __attribute__((packed)) pseudo = {0};
    pseudo.src_ip = local_kernel_ip;
    pseudo.dest_ip = remote_ip;
    pseudo.zero = 0;
    pseudo.protocol = 6;
    pseudo.tcp_len = htons(sizeof(tcp_hdr_t) + body_len);

    /* Checksum the pseudo-header through a byte copy: reading the packed
     * struct through a uint16_t* alias is an unaligned/aliasing access.
     * net_checksum returns the one's complement, so un-complement it to
     * recover this block's folded word sum for the running total. */
    uint8_t pseudo_bytes[sizeof(pseudo)];
    memcpy(pseudo_bytes, &pseudo, sizeof(pseudo));
    uint32_t sum = (uint32_t)(~net_checksum(pseudo_bytes, (int)sizeof(pseudo_bytes)) & 0xFFFFU);
    uint16_t *ptr = (uint16_t*)tcp;
    int count = sizeof(tcp_hdr_t) + body_len;
    while (count > 1) { sum += *ptr++; count -= 2; }
    if (count) sum += *(uint8_t*)ptr;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    tcp->checksum = (uint16_t)(~sum);

    if (!arkm_rm_periodic_admit(sock->owner_pid, sock->owner_generation,
                                ARKM_RM_PERIODIC_NETWORK, body_len)) {
        arkm_unlock_irqrestore(&net_stack_lock, net_flags);
        return (uint64_t)-1;
    }
    e1000_send_packet(out_pkt, sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t) + sizeof(tcp_hdr_t) + body_len);
    arkm_rm_network_identity(sock->owner_pid, sock->owner_generation, 0U, body_len);

    // Advance only the send sequence. Keep the socket alive until close().
    sock->snd_nxt += body_len;

    arkm_unlock_irqrestore(&net_stack_lock, net_flags);
    return body_len;
}

uint64_t sys_execve(uint64_t param) {
    char filename[128];
    if (!luna_copy_user_string(param, filename, sizeof(filename))) return (uint64_t)-1;
    return (uint64_t)(int64_t)load_elf_from_vfs(filename);
}

uint64_t sys_open(uint64_t param) {
    char filename[128];
    if (!luna_copy_user_string(param, filename, sizeof(filename))) return (uint64_t)-1;
    if (!arkm_x7_ns_path_allowed(filename)) return (uint64_t)-1;
    uint32_t lba = 0, size = 0;
    if (!vfs_get_file_info(filename, &lba, &size)) return (uint64_t)-1;

    for(int i = 0; i < 16; i++) {
        if(!app_context.fd_table[i].in_use) {
            app_context.fd_table[i].in_use = 1;
            app_context.fd_table[i].type = 1;
            app_context.fd_table[i].start_lba = lba;
            app_context.fd_table[i].file_size = size;
            app_context.fd_table[i].current_offset = 0;
            return i;
        }
    }
    return (uint64_t)-1;
}

uint64_t sys_read_fd(uint64_t param) {
    sys_read_args_t user_args;
    if (!validate_user_pointer(param, sizeof(user_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&user_args, param, sizeof(user_args))) return (uint64_t)-1;
    if (user_args.fd < 0 || user_args.fd >= 16 ||
        user_args.count == 0U || user_args.count > 65536U ||
        !validate_user_writable_pointer((uint64_t)user_args.buf, user_args.count))
        return (uint64_t)-1;
    sys_read_args_t* args = &user_args;
    file_descriptor_t* fd = &app_context.fd_table[args->fd];
    if (!fd->in_use || fd->type != 1) return (uint64_t)-1;
    if (fd->current_offset >= fd->file_size) return 0U;

    uint8_t sec_buf[512];
    if (!ata_read_sector(fd->start_lba + (fd->current_offset / 512U), sec_buf))
        return (uint64_t)-1;

    size_t available = 512U - (fd->current_offset % 512U);
    size_t remaining = fd->file_size - fd->current_offset;
    size_t to_copy = args->count < available ? args->count : available;
    if (to_copy > remaining) to_copy = remaining;

    if (!aegis_copy_to_user((uint64_t)(uintptr_t)args->buf, sec_buf + (fd->current_offset % 512U), to_copy)) return (uint64_t)-1;
    fd->current_offset += to_copy;
    {
        uint32_t owner_pid = arkm6_current_pid_fast();
        uint32_t owner_generation = arkm_rm_generation_for_pid(owner_pid);
        arkm_rm_io_identity(owner_pid, owner_generation, to_copy, 0U);
    }
    return to_copy;
}

uint64_t sys_close_fd(uint64_t param) {
    int fd = (int)param;
    if (fd >= 0 && fd < 16 && app_context.fd_table[fd].in_use) {
        file_descriptor_t* f = &app_context.fd_table[fd];
        if (f->type == 2 || f->type == 3) {
            uint32_t pid = arkm6_current_pid_fast();
            uint32_t generation = pid ? arkm_rm_generation_for_pid(pid) : 0U;
            uint32_t pipe_id_check = f->start_lba;
            if (pipe_id_check >= ARKM6_MAX_PIPES ||
                !arkm6_pipes[pipe_id_check].in_use ||
                arkm6_pipes[pipe_id_check].owner_pid != pid ||
                !generation || arkm6_pipes[pipe_id_check].owner_generation != generation)
                return (uint64_t)-1;
            uint32_t pipe_id = f->start_lba;
            if (pipe_id < ARKM6_MAX_PIPES && arkm6_pipes[pipe_id].in_use) {
                arkm6_pipe_t* pipe = &arkm6_pipes[pipe_id];
                uint32_t owner_pid = 0U;
                uint32_t owner_generation = 0U;
                uint8_t release_channel = 0U;
                uint64_t pipe_irq;
                arkm_lock_irqsave(&pipe->lock, &pipe_irq);
                if (pipe->in_use) {
                    if (f->type == 2) pipe->closed_read = 1U;
                    else pipe->closed_write = 1U;
                    if (pipe->endpoint_refs) pipe->endpoint_refs--;
                    if (pipe->endpoint_refs == 0U) {
                        owner_pid = pipe->owner_pid;
                        owner_generation = pipe->owner_generation;
                        pipe->in_use = 0U;
                        pipe->owner_pid = 0U;
                        pipe->owner_generation = 0U;
                        pipe->count = 0U;
                        pipe->read_pos = 0U;
                        pipe->write_pos = 0U;
                        release_channel = 1U;
                    }
                }
                arkm_unlock_irqrestore(&pipe->lock, pipe_irq);
                if (release_channel && owner_pid && owner_generation)
                    arkm_rm_release_identity(owner_pid, owner_generation, ARKM_RM_IPC, 1U);
            }
        }
        f->in_use = 0;
    }

    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    for (int i = 0; i < MAX_SOCKETS; i++) {
        arkm_socket_t* sock = &socket_table[i];
        uint32_t close_pid = arkm6_current_pid_fast();
        uint32_t close_generation = arkm_rm_generation_for_pid(close_pid);
        if (!sock->in_use || sock->id != fd || sock->owner_pid != close_pid ||
            sock->owner_generation != close_generation) continue;

        if (sock->state == SOCK_STATE_CLOSE_WAIT) {
            tcp_send_control_locked(sock, sock->snd_nxt, sock->expected_ack, 0x11);
            sock->snd_nxt += 1;
            sock->fin_sent = 1;
            sock->state = SOCK_STATE_LAST_ACK;
            arkm_unlock_irqrestore(&net_stack_lock, flags);
            return 0;
        }

        if (sock->state == SOCK_STATE_ESTABLISHED) {
            tcp_send_control_locked(sock, sock->snd_nxt, sock->expected_ack, 0x11);
            sock->snd_nxt += 1;
            sock->fin_sent = 1;
            sock->state = SOCK_STATE_FIN_WAIT_1;
            arkm_unlock_irqrestore(&net_stack_lock, flags);
            return 0;
        }

        if (sock->state == SOCK_STATE_FIN_WAIT_1 || sock->state == SOCK_STATE_FIN_WAIT_2 || sock->state == SOCK_STATE_LAST_ACK) {
            arkm_unlock_irqrestore(&net_stack_lock, flags);
            return 0;
        }

        uint32_t owner_pid = sock->owner_pid;
        uint32_t owner_generation = sock->owner_generation;
        memset(sock, 0, sizeof(*sock));
        arkm_unlock_irqrestore(&net_stack_lock, flags);
        arkm_rm_release_identity(owner_pid, owner_generation, ARKM_RM_SOCKETS, 1U);
        return 0;
    }
    arkm_unlock_irqrestore(&net_stack_lock, flags);
    return 0;
}

uint64_t sys_arkm_brk(uint64_t new_brk) {
    if (new_brk == 0) return app_context.brk_current;

    if (new_brk > app_context.brk_current && new_brk < 0x60000000) {
        uint64_t start_page = (app_context.brk_current + 0xFFF) & ~0xFFFULL;
        uint64_t end_page = (new_brk + 0xFFF) & ~0xFFFULL;

        uint64_t old_cr3;
        __asm__ volatile("mov %%cr3, %0" : "=r"(old_cr3));
        __asm__ volatile("mov %0, %%cr3" : : "r"(app_context.cr3));

        for (uint64_t virt = start_page; virt < end_page; virt += PAGE_SIZE) {
            void* page = pmm_alloc_page();
            if (page) {
                vmm_map_page((uint64_t*)app_context.cr3, virt, (uint64_t)page, 0x07ULL | (aegis_nxe_enabled ? (1ULL << 63) : 0ULL));
                memset((void*)virt, 0, PAGE_SIZE);
            }
        }
        __asm__ volatile("mov %0, %%cr3" : : "r"(old_cr3));
        app_context.brk_current = new_brk;
    }
    return app_context.brk_current;
}

uint64_t sys_posix_getpid(uint64_t unused) { (void)unused; return (uint64_t)(current_task_idx + 1U); }

uint64_t sys_posix_getuid(uint64_t unused) { (void)unused; return app_context.uid; }

uint64_t sys_posix_getgid(uint64_t unused) { (void)unused; return app_context.gid; }

uint64_t sys_posix_uname(uint64_t param) {
    if (!validate_user_writable_pointer(param, sizeof(posix_uname_t))) return (uint64_t)-1;
    posix_uname_t u;
    memset(&u, 0, sizeof(u));
    strcpy(u.sysname, "ARKM");
    strcpy(u.nodename, "arkm");
    strcpy(u.release, "2.0-production");
    strcpy(u.version, "ARKM native + LUNA + SMP + AMP");
    strcpy(u.machine, "x86_64");
    if (!aegis_copy_to_user(param, &u, sizeof(u))) return (uint64_t)-1;
    return 0;
}

uint64_t sys_posix_nanosleep(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(posix_timespec_t))) return (uint64_t)-1;
    posix_timespec_t ts;
    if (!aegis_copy_from_user(&ts, param, sizeof(ts))) return (uint64_t)-1;
    uint64_t ticks = ts.tv_sec * 18ULL + ((ts.tv_nsec * 18ULL) / 1000000000ULL);
    uint64_t deadline = timer_ticks + ticks;
    while (timer_ticks < deadline) __asm__ volatile("hlt");
    return 0;
}

uint64_t sys_posix_dup(uint64_t param) {
    int oldfd = (int)param;
    if (oldfd < 0 || oldfd >= 16 || !app_context.fd_table[oldfd].in_use) return (uint64_t)-1;
    for (int fd = 0; fd < 16; fd++) {
        if (!app_context.fd_table[fd].in_use) {
            app_context.fd_table[fd] = app_context.fd_table[oldfd];
            app_context.fd_table[fd].in_use = 1;
            return (uint64_t)fd;
        }
    }
    return (uint64_t)-1;
}

uint64_t sys_posix_dup2(uint64_t param) {
    uint32_t oldfd = (uint32_t)(param >> 32);
    uint32_t newfd = (uint32_t)(param & 0xFFFFFFFFU);
    if (oldfd >= 16 || newfd >= 16 || !app_context.fd_table[oldfd].in_use) return (uint64_t)-1;
    if (oldfd == newfd) return newfd;
    app_context.fd_table[newfd] = app_context.fd_table[oldfd];
    app_context.fd_table[newfd].in_use = 1;
    return newfd;
}

void init_syscall_interface() {
    syscall_table[1]  = sys_alloc_pages;
    syscall_table[2]  = sys_disk_write;
    syscall_table[3]  = sys_disk_read;
    syscall_table[4]  = sys_run_app;
    syscall_table[5]  = (syscall_ptr_t)sys_ipc_send;
    syscall_table[6]  = (syscall_ptr_t)sys_ipc_recv;
    syscall_table[7]  = sys_exit;
    syscall_table[8]  = sys_net_send;
    syscall_table[9]  = sys_draw_rect_ui;
    syscall_table[10] = sys_draw_text_ui;
    syscall_table[11] = sys_socket;
    syscall_table[12] = sys_bind;
    syscall_table[13] = sys_listen;
    syscall_table[14] = sys_posix_fork;
    syscall_table[15] = sys_chmod;
    syscall_table[16] = sys_accept;
    syscall_table[17] = sys_recv;
    syscall_table[18] = sys_arkm_brk;
    syscall_table[19] = sys_send;
    syscall_table[20] = sys_execve;
    syscall_table[21] = sys_open;
    syscall_table[22] = sys_read_fd;
    syscall_table[23] = sys_close_fd;
    syscall_table[24] = (syscall_ptr_t)advanced_sys_futex_wait;
    syscall_table[25] = (syscall_ptr_t)advanced_sys_futex_wake;
    syscall_table[26] = (syscall_ptr_t)advanced_sys_capability_check;
    syscall_table[27] = (syscall_ptr_t)advanced_sys_trace_read;
    syscall_table[28] = sys_accept_next;
    syscall_table[29] = sys_recv_fd;
    syscall_table[30] = sys_yield;

    /* LUNA native ABI namespace: 31..45 */
    syscall_table[31] = sys_luna_open;
    syscall_table[32] = sys_luna_read;
    syscall_table[33] = sys_luna_write;
    syscall_table[34] = sys_luna_close;
    syscall_table[35] = sys_luna_create;
    syscall_table[36] = sys_luna_mkdir;
    syscall_table[37] = sys_luna_unlink;
    syscall_table[38] = sys_luna_list;
    syscall_table[39] = sys_luna_stat;
    syscall_table[40] = sys_luna_event_create;
    syscall_table[41] = sys_luna_event_signal;
    syscall_table[42] = sys_luna_event_wait;
    syscall_table[43] = sys_luna_query;
    syscall_table[44] = sys_luna_service_register;
    syscall_table[45] = sys_luna_service_heartbeat;

    /* POSIX compatibility essentials. */
    syscall_table[46] = sys_posix_getpid;
    syscall_table[47] = sys_posix_getuid;
    syscall_table[48] = sys_posix_getgid;
    syscall_table[49] = sys_posix_uname;
    syscall_table[50] = sys_posix_nanosleep;
    syscall_table[51] = sys_posix_dup;
    syscall_table[52] = sys_posix_dup2;
    syscall_table[53] = sys_luna6_getppid;
    syscall_table[54] = sys_luna6_kill;
    syscall_table[55] = sys_luna6_waitpid;
    syscall_table[56] = sys_luna6_pipe;
    syscall_table[57] = sys_luna6_read;
    syscall_table[58] = sys_luna6_write;
    syscall_table[59] = sys_luna6_vm;
    syscall_table[60] = sys_luna6_capability;
    syscall_table[61] = sys_luna6_domain;
    syscall_table[62] = sys_luna6_driver_query;
    syscall_table[63] = sys_luna6_system_query;
    syscall_table[64] = sys_luna6_sched_policy;
    syscall_table[65] = sys_luna6_event_read;
    syscall_table[66] = sys_luna6_audit_read;
    syscall_table[67] = sys_luna6_chdir;
    syscall_table[68] = sys_luna6_getcwd;
    syscall_table[69] = sys_luna6_chdir; /* compatibility alias reserved for future cwd ops */
    syscall_table[70] = sys_luna6_resource_policy;
    syscall_table[71] = sys_luna_service_dependency;
}

uint64_t syscall_handler(uint64_t sys_num, uint64_t param) {
    int user_call = aegis_currently_ring3();
    if (user_call) arkm_rm_user_leave();
    arkm_prod_state.syscall_audits++;
    uint32_t pid = user_call ? arkm6_current_pid_fast() : 0U;
    if (user_call && arkm_rm_cpu_throttled(pid) && sys_num != 7U && sys_num != 30U) {
        arkm_prod_state.syscall_denials++;
        log_telemetry(5, 0xAE700000ULL | (sys_num & 0xFFFFU));
        arkm_rm_user_enter();
        return (uint64_t)-11; /* EAGAIN: cooperative CPU quota gate. */
    }
    if (!aegis_validate_extended(sys_num, param)) {
        arkm_prod_state.syscall_denials++;
        log_telemetry(5, 0xAE000000ULL | (sys_num & 0xFFFFU));
        if (user_call && app_context.valid == 2U) arkm_rm_user_enter();
        return (uint64_t)-1;
    }
    syscall_ptr_t handler = syscall_table[sys_num];
    if (!handler) {
        arkm_prod_state.syscall_denials++;
        arkm_prod_state.aegis_rejections++;
        if (user_call && app_context.valid == 2U) arkm_rm_user_enter();
        return (uint64_t)-38; /* ENOSYS: no handler is registered for this slot. */
    }
    log_telemetry(5, sys_num);
    uint64_t result = handler(param);
    if (user_call && app_context.valid == 2U) arkm_rm_user_enter();
    return result;
}

uint64_t sys_exit(uint64_t code) {
    log_telemetry(5, 7);
    uint64_t current_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    uint32_t oom_exit = (__atomic_load_n(&arkm_oom_stop_cr3, __ATOMIC_ACQUIRE) != 0ULL &&
                         (__atomic_load_n(&arkm_oom_stop_cr3, __ATOMIC_RELAXED) & ~0xFFFULL) ==
                         (current_cr3 & ~0xFFFULL) &&
                         __atomic_load_n(&arkm_oom_stop_pid, __ATOMIC_RELAXED) != 0U);
    int exited_service_id = -1;
    uint64_t service_irq = 0ULL;
    arkm_lock_irqsave(&arkm_service_graph_lock, &service_irq);
    for(int i = 0; i < registered_services_count; i++) {
        if(micro_registry[i].cr3 == current_cr3 && micro_registry[i].active_status == 1) {
            micro_registry[i].retired_cr3 = current_cr3;
            micro_registry[i].cr3 = 0ULL;
            micro_registry[i].rsp = 0ULL;
            micro_registry[i].entry = 0ULL;
            if (oom_exit) exited_service_id = i;
            else {
                micro_registry[i].active_status = 0;
                micro_registry[i].restart_pending = 0U;
            }
            if (micro_registry[i].win_id >= 2 && micro_registry[i].win_id < MAX_WINDOWS)
                windows[micro_registry[i].win_id].visible = 0;
            break;
        }
    }
    arkm_unlock_irqrestore(&arkm_service_graph_lock, service_irq);
    if (exited_service_id >= 0)
        arkm_service_note_crash(&micro_registry[(uint32_t)exited_service_id], timer_ticks);
    arkm6_mark_current_exit((uint8_t)code);
    app_context.valid = 0;
    active_window_id = 0;
    compositor_mark_full_dirty();
    if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    if (smp_tss_slot_for_apic_id(get_core_id()) >= 3) {
        arkm_resume_idle_after_ring3();
        __builtin_unreachable();
    }
    __asm__ volatile("mov %0, %%cr3" : : "r"(p4_table) : "memory");
    arkm_cpu_set_active_cr3((uint64_t)p4_table);
    return code;
}

int arkm_service_old_space_pending(uint64_t old_cr3) {
    if (!old_cr3) return 0;
    int pending = 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        const arkm6_process_t* p = &arkm6_processes[i];
        if (p->state == ARKM6_PROC_FREE || p->cr3 != old_cr3) continue;
        if (p->address_space_owned || p->reap_pending || p->reaping ||
            p->lifecycle != ARKM6_LIFE_REAPED) {
            pending = 1;
            break;
        }
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    return pending;
}

void arkm_service_dependency_cascade_worker(void) {
    if (__atomic_load_n(&arkm_oom_inflight, __ATOMIC_ACQUIRE)) return;
    uint32_t count = 0U;
    uint64_t graph_irq = 0ULL;
    arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
    count = (registered_services_count < 0) ? 0U :
            (uint32_t)registered_services_count;
    if (count > MAX_MICRO_SERVICES) count = MAX_MICRO_SERVICES;
    arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);

    for (uint32_t i = 0U; i < count; ++i) {
        uint64_t old_cr3 = 0ULL;
        arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
        if (i < (uint32_t)registered_services_count &&
            micro_registry[i].active_status == 1 && micro_registry[i].cr3 != 0ULL)
            old_cr3 = micro_registry[i].cr3;
        arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);
        if (!old_cr3) continue;

        int dep_state = arkm_service_dependencies_ready(i);
        if (dep_state == 1) continue;
        uint32_t pid = arkm_process_pid_for_cr3(old_cr3);
        if (!pid) {
            arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
            if (i < (uint32_t)registered_services_count &&
                micro_registry[i].cr3 == old_cr3)
                micro_registry[i].last_fault_reason = ARKM_RM_EXIT_FAULT;
            arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);
            continue;
        }

        uint32_t target_mask = 0U;
        uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
        for (uint32_t slot = 0U; slot < 32U; ++slot) {
            if ((online & (1ULL << slot)) != 0ULL &&
                __atomic_load_n(&arkm_cpu_active_cr3[slot], __ATOMIC_ACQUIRE) ==
                    (old_cr3 & ~0xFFFULL)) target_mask |= (1U << slot);
        }

        if (target_mask == 0U) {
            uint32_t owner = ARKM6_CPU_NONE;
            uint64_t process_irq = 0ULL;
            arkm_lock_irqsave(&arkm6_process_lock, &process_irq);
            arkm6_process_t* proc = arkm6_find_process(pid);
            if (proc && proc->cr3 == old_cr3) owner = proc->cpu_owner;
            arkm_unlock_irqrestore(&arkm6_process_lock, process_irq);
            if (owner != ARKM6_CPU_NONE) continue;

            arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
            int still_same = i < (uint32_t)registered_services_count &&
                             micro_registry[i].cr3 == old_cr3 &&
                             micro_registry[i].active_status == 1;
            if (still_same) {
                micro_registry[i].active_status = 2;
                micro_registry[i].retired_cr3 = old_cr3;
                micro_registry[i].cr3 = micro_registry[i].rsp = micro_registry[i].entry = 0ULL;
                micro_registry[i].restart_pending = 1U;
                micro_registry[i].restart_after_tick = timer_ticks + 1ULL;
                micro_registry[i].last_fault_reason = ARKM_RM_EXIT_FAULT;
            }
            arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);
            if (still_same)
                (void)arkm6_exit_process_identity(pid, old_cr3, 0xD1U, ARKM_RM_EXIT_FAULT);
            return;
        }

        arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
        int still_same = i < (uint32_t)registered_services_count &&
                         micro_registry[i].cr3 == old_cr3 &&
                         micro_registry[i].active_status == 1;
        if (still_same) {
            micro_registry[i].active_status = 2;
            micro_registry[i].retired_cr3 = old_cr3;
            micro_registry[i].cr3 = micro_registry[i].rsp = micro_registry[i].entry = 0ULL;
            micro_registry[i].restart_pending = 1U;
            micro_registry[i].restart_after_tick = timer_ticks + 1ULL;
            micro_registry[i].last_fault_reason = ARKM_RM_EXIT_FAULT;
        }
        arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);
        if (!still_same) continue;

        __atomic_store_n(&arkm_oom_stop_reason, ARKM_STOP_REASON_DEPENDENCY,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&arkm_oom_stop_pid, pid, __ATOMIC_RELAXED);
        __atomic_store_n(&arkm_oom_stop_cr3, old_cr3 & ~0xFFFULL, __ATOMIC_RELEASE);
        __atomic_store_n(&arkm_oom_stop_ack, 0U, __ATOMIC_RELEASE);
        __atomic_store_n(&arkm_oom_last_request_tick, timer_ticks, __ATOMIC_RELEASE);
        __atomic_store_n(&arkm_oom_inflight, 1U, __ATOMIC_RELEASE);
        uint32_t sent = 0U;
        for (uint32_t slot = 0U; slot < 32U; ++slot) {
            if ((target_mask & (1U << slot)) == 0U) continue;
            if (arkm_apic_send_fixed_ipi(local_apic_ids[slot],
                                         (uint8_t)ARKM_PROCESS_STOP_VECTOR)) sent++;
        }
        if (!sent) {
            __atomic_store_n(&arkm_oom_stop_cr3, 0ULL, __ATOMIC_RELEASE);
            __atomic_store_n(&arkm_oom_stop_pid, 0U, __ATOMIC_RELEASE);
            __atomic_store_n(&arkm_oom_stop_reason, ARKM_STOP_REASON_NONE, __ATOMIC_RELEASE);
            __atomic_store_n(&arkm_oom_inflight, 0U, __ATOMIC_RELEASE);
            return;
        }
        advanced_trace(0x6F3U, pid, old_cr3);
        return;
    }
}

void microkernel_restart_worker(void) {
    if (__atomic_load_n(&arkm_service_restart_loading, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&arkm_oom_inflight, __ATOMIC_ACQUIRE)) return;
    uint64_t current_cr3 = 0U;
    __asm__ volatile("mov %%cr3, %0" : "=r"(current_cr3));
    if ((current_cr3 & ~0xFFFULL) != ((uint64_t)p4_table & ~0xFFFULL)) return;

    arkm_service_dependency_cascade_worker();
    if (__atomic_load_n(&arkm_oom_inflight, __ATOMIC_ACQUIRE)) return;

    uint32_t count = 0U;
    uint64_t graph_irq = 0ULL;
    arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
    count = (registered_services_count < 0) ? 0U :
            (uint32_t)registered_services_count;
    if (count > MAX_MICRO_SERVICES) count = MAX_MICRO_SERVICES;
    arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);

    for (uint32_t i = 0U; i < count; ++i) {
        uint64_t retired_cr3 = 0ULL;
        uint8_t eligible = 0U;
        char service_name[32];
        memset(service_name, 0, sizeof(service_name));

        arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
        if (i < (uint32_t)registered_services_count) {
            micro_service_slot_t* svc = &micro_registry[i];
            if (svc->active_status == 3 &&
                (svc->quarantine_until_tick == 0ULL ||
                 timer_ticks >= svc->quarantine_until_tick)) {
                svc->active_status = 2;
                svc->crash_window_count = 0U;
                svc->crash_window_start = timer_ticks;
                svc->quarantine_until_tick = 0ULL;
                svc->restart_pending = 1U;
                svc->restart_after_tick = timer_ticks + 18ULL;
            }
            if (svc->active_status == 2 && svc->restart_pending &&
                timer_ticks >= svc->restart_after_tick) {
                retired_cr3 = svc->retired_cr3;
                uint32_t n = 0U;
                while (n + 1U < sizeof(service_name) && svc->name[n]) {
                    service_name[n] = svc->name[n];
                    n++;
                }
                service_name[n] = '\0';
                eligible = 1U;
            }
        }
        arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);
        if (!eligible) continue;

        if (retired_cr3 && arkm_service_old_space_pending(retired_cr3)) continue;
        int dependencies = arkm_service_dependencies_ready(i);
        if (dependencies == 0) continue;
        if (dependencies < 0) {
            arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
            if (i < (uint32_t)registered_services_count &&
                micro_registry[i].active_status == 2) {
                micro_registry[i].active_status = 3;
                micro_registry[i].restart_pending = 0U;
                micro_registry[i].quarantine_until_tick = timer_ticks + 600ULL;
            }
            arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);
            continue;
        }

        /* Revalidate after dependency/retirement checks and reserve the single
         * loader slot atomically. Registration from load_elf reacquires the
         * graph lock, so it is never called while this lock is held. */
        arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
        int reserved = 0;
        if (i < (uint32_t)registered_services_count &&
            micro_registry[i].active_status == 2 &&
            micro_registry[i].restart_pending &&
            timer_ticks >= micro_registry[i].restart_after_tick &&
            micro_registry[i].retired_cr3 == retired_cr3 &&
            !__atomic_load_n(&arkm_service_restart_loading, __ATOMIC_RELAXED)) {
            micro_registry[i].restart_pending = 0U;
            micro_registry[i].restart_attempts++;
            arkm_service_restart_id = (int)i;
            __atomic_store_n(&arkm_service_restart_loading, 1U, __ATOMIC_RELEASE);
            reserved = 1;
        }
        arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);
        if (!reserved) continue;

        int load_rc = load_elf_from_vfs(service_name);
        __atomic_store_n(&arkm_service_restart_loading, 0U, __ATOMIC_RELEASE);
        arkm_service_restart_id = -1;

        int restarted = 0;
        arkm_lock_irqsave(&arkm_service_graph_lock, &graph_irq);
        if (i < (uint32_t)registered_services_count) {
            micro_service_slot_t* svc = &micro_registry[i];
            restarted = (load_rc == 0 && svc->cr3 != 0ULL &&
                         svc->active_status == 1);
        }
        arkm_unlock_irqrestore(&arkm_service_graph_lock, graph_irq);
        if (restarted) {
            qemu_serial_write("[SERVICE] dependency-ready restart completed: ");
            qemu_serial_write(service_name);
            qemu_serial_write("\n");
        } else if (i < (uint32_t)registered_services_count) {
            arkm_service_note_crash(&micro_registry[i], timer_ticks);
        }
        break; /* One VFS reload per worker pass; prerequisites start first. */
    }
}

uint64_t advanced_sys_futex_wait(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(advanced_futex_args_t))) return (uint64_t)-1;
    advanced_futex_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    return advanced_futex_wait(a.addr, a.expected);
}

uint64_t advanced_sys_futex_wake(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(advanced_futex_wake_args_t))) return (uint64_t)-1;
    advanced_futex_wake_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    return advanced_futex_wake(a.addr, a.count);
}

uint64_t advanced_sys_capability_check(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(advanced_cap_args_t))) return (uint64_t)-1;
    advanced_cap_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    if (a.cap == 0U) return 0U;
    return advanced_capability_check(a.cap) ? 1U : 0U;
}

uint64_t advanced_sys_trace_read(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(advanced_trace_read_args_t))) return (uint64_t)-1;
    advanced_trace_read_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    if (a.count > ADV_TRACE_SIZE) a.count = ADV_TRACE_SIZE;
    if (a.count == 0U) return 0U;
    size_t bytes = (size_t)a.count * sizeof(advanced_trace_event_t);
    if (!validate_user_writable_pointer(a.user_ptr, bytes)) return (uint64_t)-1;
    for (uint32_t i = 0; i < a.count; i++) {
        uint32_t idx = (a.start + i) % ADV_TRACE_SIZE;
        advanced_trace_event_t event;
        uint64_t flags;
        arkm_lock_irqsave(&advanced_trace_lock, &flags);
        event = advanced_trace_buffer[idx];
        arkm_unlock_irqrestore(&advanced_trace_lock, flags);
        if (!aegis_copy_to_user(a.user_ptr + (uint64_t)i * sizeof(event), &event, sizeof(event))) return (uint64_t)-1;
    }
    return a.count;
}

void arkm_service_capture_process_policy(uint32_t service_id, uint64_t cr3) {
    uint64_t caps = 0ULL, affinity = 0ULL;
    uint32_t domain = 0U, uid = 0U, gid = 0U;
    uint32_t pid = 0U;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        arkm6_process_t* p = &arkm6_processes[i];
        if (p->state == ARKM6_PROC_FREE || p->cr3 != cr3) continue;
        caps = p->capabilities;
        affinity = p->affinity_mask;
        domain = p->domain_id;
        uid = p->uid;
        gid = p->gid;
        pid = p->pid;
        break;
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    if (!pid) return;

    arkm_lock_irqsave(&arkm_service_graph_lock, &irq);
    if (service_id < (uint32_t)registered_services_count &&
        micro_registry[service_id].cr3 == cr3) {
        micro_registry[service_id].saved_capabilities = caps;
        micro_registry[service_id].saved_affinity_mask = affinity;
        micro_registry[service_id].saved_domain_id = domain;
        micro_registry[service_id].saved_uid = uid;
        micro_registry[service_id].saved_gid = gid;
        micro_registry[service_id].saved_policy_valid = 1U;
    }
    arkm_unlock_irqrestore(&arkm_service_graph_lock, irq);
}

void arkm_service_restore_process_policy(uint64_t cr3, uint64_t capabilities,
                                               uint64_t affinity_mask, uint32_t domain_id,
                                               uint32_t uid, uint32_t gid) {
    uint32_t pid = 0U, generation = 0U;
    uint64_t irq = 0ULL;
    arkm_lock_irqsave(&arkm6_process_lock, &irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_PROCESSES; ++i) {
        arkm6_process_t* p = &arkm6_processes[i];
        if (p->state == ARKM6_PROC_FREE || p->cr3 != cr3) continue;
        p->capabilities = capabilities;
        p->domain_id = domain_id ? domain_id : 1U;
        p->uid = uid;
        p->gid = gid;
        p->affinity_mask = affinity_mask & arkm_ring3_cpu_affinity_default();
        if (!p->affinity_mask) p->affinity_mask = arkm_ring3_cpu_affinity_default();
        p->execution_context.uid = uid;
        p->execution_context.gid = gid;
        p->execution_context.euid = uid;
        p->execution_context.egid = gid;
        pid = p->pid;
        generation = p->identity_generation;
        __atomic_store_n(&arkm_ring3_schedule_pending, 1U, __ATOMIC_RELEASE);
        break;
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, irq);
    if (!pid || !generation) return;
    arkm_rm_capabilities(pid, capabilities);
    (void)arkm_rm_set_domain(pid, domain_id ? domain_id : 1U, 0U);
    (void)advanced_capability_set(cr3, arkm6_capabilities_to_advanced(capabilities));
    arkm_ring3_scheduler_kick();
}

uint64_t sys_luna6_getppid(uint64_t param) {
    (void)param;
    arkm6_process_t* p = arkm6_current_process();
    return p ? p->ppid : 0U;
}

uint64_t sys_luna6_kill(uint64_t param) {
    if (!arkm6_caps_allow(ARKM6_CAP_SIGNAL)) return (uint64_t)-1;
    if (!validate_user_pointer(param, sizeof(arkm6_proc_args_t))) return (uint64_t)-1;
    arkm6_proc_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    if (a.sig_or_status != ARKM6_SIGNAL_TERM &&
        a.sig_or_status != ARKM6_SIGNAL_KILL &&
        a.sig_or_status != ARKM6_SIGNAL_STOP &&
        a.sig_or_status != ARKM6_SIGNAL_CONT) return (uint64_t)-1;

    arkm6_process_t* cur = arkm6_current_process();
    if (!cur) return (uint64_t)-1;
    uint32_t current_pid = cur->pid;
    uint32_t current_uid = cur->uid;
    uint64_t current_cr3 = cur->cr3;
    arkm6_process_t* p = arkm6_find_process(a.pid);
    if (!p) return (uint64_t)-1;
    uint64_t target_cr3 = p->cr3;
    uint32_t target_uid = p->uid;
    uint32_t target_generation = p->identity_generation;
    if (!target_generation ||
        !arkm_x7_ns_visible_pid(current_cr3, target_cr3) ||
        (p->pid != current_pid && target_uid != current_uid &&
         !arkm6_caps_allow(ARKM6_CAP_ADMIN))) return (uint64_t)-1;

    uint64_t proc_irq;
    arkm_lock_irqsave(&arkm6_process_lock, &proc_irq);
    /* Revalidate the exact process identity after authorization.  No action
     * is applied to a recycled PID or a process already being torn down. */
    if (p->state == ARKM6_PROC_FREE || p->pid != a.pid ||
        p->cr3 != target_cr3 || p->identity_generation != target_generation ||
        p->lifecycle == ARKM6_LIFE_STOPPING ||
        p->lifecycle == ARKM6_LIFE_EXITED ||
        p->lifecycle == ARKM6_LIFE_REAPED || p->cleanup_started) {
        arkm_unlock_irqrestore(&arkm6_process_lock, proc_irq);
        return (uint64_t)-1;
    }

    if ((a.sig_or_status == ARKM6_SIGNAL_KILL ||
         a.sig_or_status == ARKM6_SIGNAL_TERM) &&
        p->pid != current_pid && p->lifecycle == ARKM6_LIFE_RUNNING) {
        arkm_unlock_irqrestore(&arkm6_process_lock, proc_irq);
        return (uint64_t)-1; /* Remote CPU/address-space quiescence is absent. */
    }

    p->pending_signals |= (1ULL << (a.sig_or_status & 63U));
    if (a.sig_or_status == ARKM6_SIGNAL_STOP) {
        if ((p->lifecycle == ARKM6_LIFE_RUNNING ||
             p->lifecycle == ARKM6_LIFE_READY) &&
            arkm6_lifecycle_transition_locked(p, ARKM6_LIFE_BLOCKED))
            p->state = ARKM6_PROC_STOPPED;
    } else if (a.sig_or_status == ARKM6_SIGNAL_CONT) {
        if (p->state == ARKM6_PROC_STOPPED &&
            p->lifecycle == ARKM6_LIFE_BLOCKED &&
            arkm6_lifecycle_transition_locked(p, ARKM6_LIFE_READY))
            p->state = ARKM6_PROC_READY;
    }
    uint32_t exit_pid = p->pid;
    uint64_t exit_cr3 = p->cr3;
    arkm_unlock_irqrestore(&arkm6_process_lock, proc_irq);

    if (a.sig_or_status == ARKM6_SIGNAL_KILL ||
        a.sig_or_status == ARKM6_SIGNAL_TERM) {
        if (!arkm6_exit_process_identity(exit_pid, exit_cr3,
                                         (uint8_t)a.sig_or_status,
                                         ARKM_RM_EXIT_SIGNAL)) return (uint64_t)-1;
    }
    arkm6_audit_record(ARKM6_EVT_PROCESS, 0x1002U, a.pid, a.sig_or_status);
    return 0;
}

uint64_t sys_luna6_waitpid(uint64_t param) {
    if (!validate_user_writable_pointer(param, sizeof(arkm6_proc_args_t))) return (uint64_t)-1;
    arkm6_proc_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    uint32_t target = a.pid;
    arkm6_process_t* cur = arkm6_current_process();
    if (!cur) return (uint64_t)-1;
    uint32_t parent_pid = cur->pid;
    uint64_t parent_cr3 = cur->cr3;

    for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; i++) {
        uint32_t child_pid = 0U, child_generation = 0U;
        uint64_t child_cr3 = 0U;
        uint8_t child_code = 0U;
        uint64_t irq;
        arkm_lock_irqsave(&arkm6_process_lock, &irq);
        arkm6_process_t* p = &arkm6_processes[i];
        if (p->state == ARKM6_PROC_EXITED && !p->exit_status_consumed &&
            (target == 0U || target == p->pid) && p->ppid == parent_pid) {
            child_pid = p->pid;
            child_generation = p->identity_generation;
            child_cr3 = p->cr3;
            child_code = p->exit_code;
        }
        arkm_unlock_irqrestore(&arkm6_process_lock, irq);
        if (!child_pid || !child_generation ||
            !arkm_x7_ns_visible_pid(parent_cr3, child_cr3)) continue;

        arkm_lock_irqsave(&arkm6_process_lock, &irq);
        p = &arkm6_processes[i];
        if (p->state != ARKM6_PROC_EXITED || p->exit_status_consumed ||
            p->pid != child_pid || p->identity_generation != child_generation ||
            p->cr3 != child_cr3 || p->ppid != parent_pid) {
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
            continue;
        }
        p->exit_status_consumed = 1U;
        uint8_t fully_reaped = (p->lifecycle == ARKM6_LIFE_REAPED &&
                                p->address_space_owned == 0U && p->reaping == 0U);
        a.sig_or_status = child_code;
        arkm_unlock_irqrestore(&arkm6_process_lock, irq);
        if (!aegis_copy_to_user(param, &a, sizeof(a))) return (uint64_t)-1;
        if (fully_reaped) {
            /* The parent has received the status and the address space is
             * already gone; now release the PID slot and namespace binding. */
            arkm_x7_ns_release_binding(child_cr3);
            arkm_lock_irqsave(&arkm6_process_lock, &irq);
            p = &arkm6_processes[i];
            if (p->pid == child_pid && p->identity_generation == child_generation &&
                p->lifecycle == ARKM6_LIFE_REAPED && p->exit_status_consumed)
                memset(p, 0, sizeof(*p));
            arkm_unlock_irqrestore(&arkm6_process_lock, irq);
        }
        return child_pid;
    }
    return (uint64_t)-2;
}

uint64_t sys_luna6_pipe(uint64_t param) {
    if (!arkm6_caps_allow(ARKM6_CAP_PIPE)) return (uint64_t)-1;
    if (!validate_user_writable_pointer(param, sizeof(uint32_t) * 2U)) return (uint64_t)-1;
    uint32_t owner_pid = arkm6_current_pid_fast();
    uint32_t owner_generation = arkm_rm_generation_for_pid(owner_pid);
    if (!owner_pid || !owner_generation ||
        !arkm_rm_reserve_identity(owner_pid, owner_generation, ARKM_RM_IPC, 1U)) return (uint64_t)-1;
    int pipe_id = arkm6_pipe_alloc();
    if (pipe_id < 0) { arkm_rm_cancel_identity(owner_pid, owner_generation, ARKM_RM_IPC, 1U); return (uint64_t)-1; }
    arkm6_pipes[pipe_id].owner_pid = owner_pid;
    arkm6_pipes[pipe_id].owner_generation = owner_generation;
    arkm6_pipes[pipe_id].endpoint_refs = 2U;
    int rfd = -1, wfd = -1;
    for (int fd = 0; fd < 16; fd++) {
        if (!app_context.fd_table[fd].in_use) {
            if (rfd < 0) rfd = fd;
            else { wfd = fd; break; }
        }
    }
    if (rfd < 0 || wfd < 0) {
        memset(&arkm6_pipes[pipe_id], 0, sizeof(arkm6_pipes[pipe_id]));
        arkm_rm_cancel_identity(owner_pid, owner_generation, ARKM_RM_IPC, 1U);
        return (uint64_t)-1;
    }
    app_context.fd_table[rfd].in_use = 1;
    app_context.fd_table[rfd].type = 2;
    app_context.fd_table[rfd].start_lba = (uint32_t)pipe_id;
    app_context.fd_table[wfd].in_use = 1;
    app_context.fd_table[wfd].type = 3;
    app_context.fd_table[wfd].start_lba = (uint32_t)pipe_id;
    uint32_t fds[2] = {(uint32_t)rfd, (uint32_t)wfd};
    if (!aegis_copy_to_user(param, fds, sizeof(fds))) return (uint64_t)-1;
    arkm_rm_commit_identity(owner_pid, owner_generation, ARKM_RM_IPC, 1U);
    return 0;
}

uint64_t sys_luna6_read(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(arkm6_io_args_t))) return (uint64_t)-1;
    arkm6_io_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    if (a.fd < 0 || a.fd >= 16 || !app_context.fd_table[a.fd].in_use) return (uint64_t)-1;
    if (a.length == 0U || a.length > 65536U ||
        !validate_user_writable_pointer((uint64_t)a.buffer, a.length)) return (uint64_t)-1;
    if (app_context.fd_table[a.fd].type == 1) {
        file_descriptor_t* fd = &app_context.fd_table[a.fd];
        if (!fd->in_use || fd->current_offset >= fd->file_size) return 0U;
        uint8_t sec_buf[512];
        if (!ata_read_sector(fd->start_lba + (fd->current_offset / 512U), sec_buf))
            return (uint64_t)-1;
        uint32_t sector_offset = fd->current_offset % 512U;
        uint32_t available = 512U - sector_offset;
        uint32_t remaining = fd->file_size - fd->current_offset;
        uint32_t to_copy = a.length < available ? a.length : available;
        if (to_copy > remaining) to_copy = remaining;
        if (!aegis_copy_to_user((uint64_t)(uintptr_t)a.buffer, sec_buf + sector_offset, to_copy)) return (uint64_t)-1;
        fd->current_offset += to_copy;
        uint32_t owner_pid = arkm6_current_pid_fast();
        uint32_t owner_generation = arkm_rm_generation_for_pid(owner_pid);
        arkm_rm_io_identity(owner_pid, owner_generation, to_copy, 0U);
        return to_copy;
    }
    if (app_context.fd_table[a.fd].type != 2 || a.length > ARKM6_PIPE_CAPACITY)
        return (uint64_t)-1;
    uint32_t pipe_id = app_context.fd_table[a.fd].start_lba;
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = pid ? arkm_rm_generation_for_pid(pid) : 0U;
    if (pipe_id >= ARKM6_MAX_PIPES || !arkm6_pipes[pipe_id].in_use ||
        arkm6_pipes[pipe_id].owner_pid != pid ||
        !generation || arkm6_pipes[pipe_id].owner_generation != generation) return (uint64_t)-1;
    uint8_t pipe_copy[ARKM6_PIPE_CAPACITY];
    int rc = arkm6_pipe_read((int)pipe_id, pipe_copy, a.length);
    if (rc > 0 && !aegis_copy_to_user((uint64_t)(uintptr_t)a.buffer, pipe_copy, (size_t)rc)) return (uint64_t)-1;
    return (uint64_t)(int64_t)rc; /* Preserve EAGAIN/EPIPE style results. */
}

uint64_t sys_luna6_write(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(arkm6_io_args_t))) return (uint64_t)-1;
    arkm6_io_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    if (a.fd < 0 || a.fd >= 16 || !app_context.fd_table[a.fd].in_use) return (uint64_t)-1;
    if (app_context.fd_table[a.fd].type != 3) return (uint64_t)-1;
    if (!validate_user_pointer((uint64_t)a.buffer, a.length) || a.length == 0 || a.length > ARKM6_PIPE_CAPACITY) return (uint64_t)-1;
    uint32_t pipe_id = app_context.fd_table[a.fd].start_lba;
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = pid ? arkm_rm_generation_for_pid(pid) : 0U;
    if (pipe_id >= ARKM6_MAX_PIPES || !arkm6_pipes[pipe_id].in_use ||
        arkm6_pipes[pipe_id].owner_pid != pid ||
        !generation || arkm6_pipes[pipe_id].owner_generation != generation) return (uint64_t)-1;
    uint8_t pipe_copy[ARKM6_PIPE_CAPACITY];
    if (!aegis_copy_from_user(pipe_copy, (uint64_t)(uintptr_t)a.buffer, a.length)) return (uint64_t)-1;
    int rc = arkm6_pipe_write((int)pipe_id, pipe_copy, a.length);
    return (uint64_t)(int64_t)rc; /* -2=EAGAIN, -3=EPIPE. */
}

uint64_t sys_luna6_vm(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(arkm6_vm_args_t))) return (uint64_t)-1;
    arkm6_vm_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    if (a.op == ARKM6_VM_MAP) return arkm_x_completion_vm_map(a.addr, a.length, a.prot, a.flags);
    if (a.op == ARKM6_VM_UNMAP) return arkm_x_completion_vm_unmap(a.addr, a.length);
    if (a.op == ARKM6_VM_PROTECT) return arkm_x_completion_vm_protect(a.addr, a.length, a.prot);
    if (a.op == ARKM6_VM_QUERY || a.op == ARKM6_VM_HUGE_QUERY) {
        uint64_t total = 0;
        for (uint32_t i = 0; i < ARKM6_MAX_VM_AREAS; i++) if (arkm6_vm_areas[i].active) total += arkm6_vm_areas[i].pages;
        return total;
    }
    return (uint64_t)-1;
}

uint64_t sys_luna6_capability(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(uint32_t))) return (uint64_t)-1;
    uint32_t op = 0U;
    if (!aegis_copy_from_user(&op, param, sizeof(op))) return (uint64_t)-1;
    arkm6_process_t* p = arkm6_current_process();
    if (!p) return (uint64_t)-1;
    if (op == ARKM6_CAP_TRANSFER_OP) {
        if (!validate_user_pointer(param, sizeof(arkm6_cap_transfer_args_t)))
            return (uint64_t)-1;
        arkm6_cap_transfer_args_t transfer;
        if (!aegis_copy_from_user(&transfer, param, sizeof(transfer))) return (uint64_t)-1;
        if (transfer.version != 1U ||
            transfer.size < sizeof(arkm6_cap_transfer_args_t) ||
            !transfer.target_pid || transfer.target_pid == p->pid ||
            !transfer.capability_mask ||
            !(p->capabilities & ARKM6_CAP_TRANSFER) ||
            (transfer.capability_mask & ~p->capabilities)) return (uint64_t)-1;
        arkm6_process_t* target = arkm6_find_process(transfer.target_pid);
        if (!target || target->state == ARKM6_PROC_FREE ||
            target->state == ARKM6_PROC_EXITED ||
            target->lifecycle == ARKM6_LIFE_STOPPING ||
            target->lifecycle == ARKM6_LIFE_EXITED ||
            target->lifecycle == ARKM6_LIFE_REAPED ||
            target->domain_id != p->domain_id) return (uint64_t)-1;
        const uint64_t privileged = ARKM6_CAP_ADMIN | ARKM6_CAP_DOMAIN |
                                    ARKM6_CAP_POWER;
        if ((transfer.capability_mask & privileged) &&
            !(p->capabilities & ARKM6_CAP_ADMIN)) return (uint64_t)-1;
        uint64_t source_next = p->capabilities & ~transfer.capability_mask;
        uint64_t target_next = target->capabilities | transfer.capability_mask;
        if (!advanced_capability_set(p->cr3, arkm6_capabilities_to_advanced(source_next)))
            return (uint64_t)-1;
        if (!advanced_capability_set(target->cr3,
                                     arkm6_capabilities_to_advanced(target_next))) {
            (void)advanced_capability_set(p->cr3,
                                          arkm6_capabilities_to_advanced(p->capabilities));
            return (uint64_t)-1;
        }
        p->capabilities = source_next;
        target->capabilities = target_next;
        arkm_rm_capabilities(p->pid, p->capabilities);
        arkm_rm_capabilities(target->pid, target->capabilities);
        arkm6_audit_record(ARKM6_EVT_SECURITY, 0x2004U,
                           ((uint64_t)p->pid << 32) | target->pid,
                           transfer.capability_mask);
        return 0;
    }
    if (!validate_user_pointer(param, sizeof(arkm6_cap_args_t))) return (uint64_t)-1;
    arkm6_cap_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    if (a.op == ARKM6_CAP_QUERY) return p->capabilities;
    if (a.op == ARKM6_CAP_GRANT || a.op == ARKM6_CAP_REVOKE) {
        if (aegis_currently_ring3()) return (uint64_t)-1;
        uint64_t cap_bit = 1ULL << (a.value & 63U);
        uint64_t next_capabilities = p->capabilities;
        if (a.op == ARKM6_CAP_GRANT) next_capabilities |= cap_bit;
        else next_capabilities &= ~cap_bit;
        uint32_t mapped_caps = arkm6_capabilities_to_advanced(next_capabilities);
        if (!advanced_capability_set(p->cr3, mapped_caps)) return (uint64_t)-1;
        p->capabilities = next_capabilities;
        arkm_rm_capabilities(p->pid, p->capabilities);
        arkm6_audit_record(ARKM6_EVT_SECURITY, 0x2002U, p->pid, p->capabilities);
        return 0;
    }
    return (uint64_t)-1;
}

uint64_t sys_luna6_domain(uint64_t param) {
    if (!validate_user_pointer(param, sizeof(arkm6_domain_args_t))) return (uint64_t)-1;
    arkm6_domain_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    arkm6_process_t* p = arkm6_current_process();
    if (!p) return (uint64_t)-1;
    if (a.op == ARKM6_DOMAIN_GET) return p->domain_id;
    if (a.op == ARKM6_DOMAIN_CREATE) {
        if (aegis_currently_ring3() && !arkm6_caps_allow(ARKM6_CAP_DOMAIN | ARKM6_CAP_ADMIN)) return (uint64_t)-1;
        for (uint32_t i = 1; i < ARKM6_MAX_DOMAINS; i++) {
            if (!arkm6_domains[i].active) {
                memset(&arkm6_domains[i], 0, sizeof(arkm6_domains[i]));
                arkm6_domains[i].id = arkm6_next_domain++;
                arkm6_domains[i].parent_id = p->domain_id;
                arkm6_domains[i].cpu_mask = a.cpu_mask ? a.cpu_mask : amp_foundation.schedulable_mask;
                arkm6_domains[i].resource_limit_pages = a.memory_pages;
                arkm6_domains[i].caps = p->capabilities;
                arkm6_domains[i].active = 1;
                memcpy(arkm6_domains[i].name, a.name, sizeof(arkm6_domains[i].name));
                if (!arkm_rm_domain_configure(arkm6_domains[i].id, a.memory_pages)) {
                    memset(&arkm6_domains[i], 0, sizeof(arkm6_domains[i]));
                    return (uint64_t)-1;
                }
                return arkm6_domains[i].id;
            }
        }
        return (uint64_t)-1;
    }
    if (a.op == ARKM6_DOMAIN_JOIN) {
        if (a.domain < 1U || a.domain > ARKM6_MAX_DOMAINS || !arkm6_domains[a.domain - 1U].active) return (uint64_t)-1;
        if (!arkm_rm_set_domain(p->pid, a.domain,
                                arkm6_domains[a.domain - 1U].resource_limit_pages))
            return (uint64_t)-1;
        p->domain_id = a.domain;
        return 0;
    }
    return (uint64_t)-1;
}

uint64_t sys_luna6_driver_query(uint64_t param) {
    if (param == 0) return arkm6_driver_count;
    if (!validate_user_writable_pointer(param, sizeof(arkm6_driver_query_t))) return (uint64_t)-1;
    arkm6_driver_query_t q;
    memset(&q, 0, sizeof(q));
    q.driver_count = arkm6_driver_count;
    q.device_count = arkm6_device_count;
    q.usb_count = arkm6_usb_count;
    q.audio_count = arkm6_audio_count;
    q.wifi_count = arkm6_wifi_count;
    q.bluetooth_count = arkm6_bluetooth_count;
    q.camera_count = arkm6_camera_count;
    q.printer_count = arkm6_printer_count;
    if (!aegis_copy_to_user(param, &q, sizeof(q))) return (uint64_t)-1;
    return 0;
}

uint64_t sys_luna6_system_query(uint64_t param) {
    if (!validate_user_writable_pointer(param, sizeof(arkm6_system_query_t))) return (uint64_t)-1;
    arkm6_system_query_t q;
    memset(&q, 0, sizeof(q));
    q.feature_low = (uint32_t)arkm6_feature_mask;
    q.feature_high = (uint32_t)(arkm6_feature_mask >> 32);
    arkm6_process_t* p = arkm6_current_process();
    q.pid = p ? p->pid : 1U;
    q.tid = 1U;
    q.domain = p ? p->domain_id : 1U;
    q.online_cpus = smp_online_count;
    q.schedulable_cpus = amp_foundation.schedulable_cpus;
    q.driver_count = arkm6_driver_count;
    q.device_count = arkm6_device_count;
    q.usb_xhci_count = arkm6_usb_count;
    q.audio_hda_count = arkm6_audio_count;
    q.numa_nodes = 1U; /* SRAT-backed NUMA topology is deliberately deferred. */
    q.swap_ready = arkm6_swap_ready;
    q.power_acpi_ready = arkm6_power_acpi_ready;
    q.capabilities = p ? p->capabilities : ~0ULL;
    q.cpu_mask = p ? p->affinity_mask : amp_foundation.schedulable_mask;
    q.memory_bytes = (uint64_t)TOTAL_PAGES * PAGE_SIZE;
    if (!aegis_copy_to_user(param, &q, sizeof(q))) return (uint64_t)-1;
    return 0;
}

uint64_t sys_luna6_resource_policy(uint64_t param) {
    if (!validate_user_writable_pointer(param, sizeof(arkm6_resource_policy_args_t))) return (uint64_t)-1;
    arkm6_resource_policy_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    arkm6_process_t* current = arkm6_current_process();
    if (!current) return (uint64_t)-1;
    if (a.op == 3U) {
        if (!arkm6_caps_allow(ARKM6_CAP_ADMIN) ||
            !validate_user_pointer(param, sizeof(arkm6_resource_policy_ext_args_t)))
            return (uint64_t)-1;
        arkm6_resource_policy_ext_args_t ext;
        if (!aegis_copy_from_user(&ext, param, sizeof(ext))) return (uint64_t)-1;
        if (!validate_user_writable_pointer(param, sizeof(arkm6_resource_policy_ext_args_t)) ||
            ext.version != 1U || ext.size < sizeof(ext) || ext.scope > 1U ||
            (ext.period_ticks == 0U && (ext.network_bytes_per_period || ext.network_ops_per_period ||
                                       ext.io_bytes_per_period || ext.io_ops_per_period)))
            return (uint64_t)-1;
        uint64_t policy_irq;
        arkm_lock_irqsave(&arkm_resource_lock, &policy_irq);
        uint64_t now = __atomic_load_n(&timer_ticks, __ATOMIC_RELAXED);
        if (ext.scope == 0U) {
            uint32_t target_pid = ext.base.pid ? ext.base.pid : current->pid;
            uint32_t generation = target_pid == current->pid ? current->identity_generation : ext.base.generation;
            arkm_resource_account_t* target = arkm_rm_find_identity_locked(target_pid, generation);
            if (!target) { arkm_unlock_irqrestore(&arkm_resource_lock, policy_irq); return (uint64_t)-1; }
            target->io_period_ticks = ext.period_ticks;
            target->network_period_ticks = ext.period_ticks;
            target->io_bytes_limit_period = ext.io_bytes_per_period;
            target->io_ops_limit_period = ext.io_ops_per_period;
            target->network_bytes_limit_period = ext.network_bytes_per_period;
            target->network_ops_limit_period = ext.network_ops_per_period;
            target->io_bytes_period_used = target->io_ops_period_used = 0U;
            target->network_bytes_period_used = target->network_ops_period_used = 0U;
            target->io_period_start_tick = target->network_period_start_tick = now;
        } else {
            uint32_t domain_id = ext.base.pid;
            if (!domain_id || domain_id >= ARKM_RM_DOMAIN_SLOTS || !arkm_rm_domains[domain_id].active) {
                arkm_unlock_irqrestore(&arkm_resource_lock, policy_irq); return (uint64_t)-1;
            }
            arkm_rm_domain_account_t* target = &arkm_rm_domains[domain_id];
            target->io_period_ticks = ext.period_ticks;
            target->network_period_ticks = ext.period_ticks;
            target->io_bytes_limit_period = ext.io_bytes_per_period;
            target->io_ops_limit_period = ext.io_ops_per_period;
            target->network_bytes_limit_period = ext.network_bytes_per_period;
            target->network_ops_limit_period = ext.network_ops_per_period;
            target->io_bytes_period_used = target->io_ops_period_used = 0U;
            target->network_bytes_period_used = target->network_ops_period_used = 0U;
            target->io_period_start_tick = target->network_period_start_tick = now;
        }
        arkm_unlock_irqrestore(&arkm_resource_lock, policy_irq);
        arkm6_audit_record(ARKM6_EVT_SECURITY, 0x20D3U, ext.base.pid,
                           ((uint64_t)ext.scope << 32) | ext.period_ticks);
        return 0U;
    }
    if (a.op == 2U) {
        if (!arkm6_caps_allow(ARKM6_CAP_ADMIN) || !a.pid ||
            a.pid >= ARKM_RM_DOMAIN_SLOTS) return (uint64_t)-1;
        uint64_t domain_irq;
        arkm_lock_irqsave(&arkm_resource_lock, &domain_irq);
        arkm_rm_domain_account_t* d = &arkm_rm_domains[a.pid];
        if (!d->active || (a.cpu_cycle_quota &&
            (!a.cpu_cycle_period || a.cpu_cycle_quota > a.cpu_cycle_period)) ||
            (a.cpu_cycle_quota && d->cpu_period_used > a.cpu_cycle_quota) ||
            (a.memory_limit_bytes && arkm_rm_domain_usage_locked(a.pid, ARKM_RM_MEMORY) > a.memory_limit_bytes) ||
            (a.storage_limit_bytes && arkm_rm_domain_usage_locked(a.pid, ARKM_RM_STORAGE) > a.storage_limit_bytes) ||
            (a.handles_limit && arkm_rm_domain_usage_locked(a.pid, ARKM_RM_HANDLES) > a.handles_limit) ||
            (a.ipc_limit && arkm_rm_domain_usage_locked(a.pid, ARKM_RM_IPC) > a.ipc_limit) ||
            (a.dma_limit && arkm_rm_domain_usage_locked(a.pid, ARKM_RM_DMA) > a.dma_limit) ||
            (a.child_limit && arkm_rm_domain_usage_locked(a.pid, ARKM_RM_CHILDREN) > a.child_limit) ||
            (a.sockets_limit && arkm_rm_domain_usage_locked(a.pid, ARKM_RM_SOCKETS) > a.sockets_limit)) {
            arkm_unlock_irqrestore(&arkm_resource_lock, domain_irq);
            return (uint64_t)-1;
        }
        if (a.cpu_cycle_period == 0U) {
            d->cpu_quota_cycles = 0U; d->cpu_period_cycles = 0U;
            d->cpu_period_used = 0U; d->cpu_quota_exceeded = 0U;
        } else {
            d->cpu_quota_cycles = a.cpu_cycle_quota;
            d->cpu_period_cycles = a.cpu_cycle_period;
            d->cpu_period_start_tsc = arkm_rm_read_tsc();
            d->cpu_period_used = 0U; d->cpu_quota_exceeded = 0U;
        }
        if (a.memory_limit_bytes) d->memory_limit = a.memory_limit_bytes;
        if (a.storage_limit_bytes) d->storage_limit = a.storage_limit_bytes;
        if (a.handles_limit) d->handles_limit = a.handles_limit;
        if (a.ipc_limit) d->ipc_limit = a.ipc_limit;
        if (a.dma_limit) d->dma_limit = a.dma_limit;
        if (a.child_limit) d->children_limit = a.child_limit;
        if (a.sockets_limit) d->sockets_limit = a.sockets_limit;
        arkm_unlock_irqrestore(&arkm_resource_lock, domain_irq);
        arkm6_audit_record(ARKM6_EVT_SECURITY, 0x20D2U, a.pid, a.cpu_cycle_quota);
        return 0U;
    }
    if (a.op > 1U) return (uint64_t)-1;
    uint32_t target_pid = a.pid ? a.pid : current->pid;
    if (target_pid != current->pid && !arkm6_caps_allow(ARKM6_CAP_ADMIN)) return (uint64_t)-1;
    if (a.op == 1U && !arkm6_caps_allow(ARKM6_CAP_ADMIN)) return (uint64_t)-1;
    uint32_t expected_generation = (target_pid == current->pid) ?
        current->identity_generation : a.generation;
    if (!expected_generation) return (uint64_t)-1;
    arkm_resource_account_t snap;
    memset(&snap, 0, sizeof(snap));
    uint64_t irq;
    arkm_lock_irqsave(&arkm_resource_lock, &irq);
    arkm_resource_account_t* account =
        arkm_rm_find_identity_locked(target_pid, expected_generation);
    if (!account) { arkm_unlock_irqrestore(&arkm_resource_lock, irq); return (uint64_t)-1; }
    if (a.op == 1U) {
        if (a.priority_class > ARKM_RM_PRIORITY_CRITICAL ||
            (a.cpu_cycle_quota && (!a.cpu_cycle_period || a.cpu_cycle_quota > a.cpu_cycle_period)) ||
            (a.affinity_mask && (a.affinity_mask & amp_foundation.schedulable_mask) == 0U) ||
            (a.memory_limit_bytes && (account->memory_current > a.memory_limit_bytes ||
             account->memory_reserved > a.memory_limit_bytes - account->memory_current)) ||
            (a.storage_limit_bytes && (account->storage_current > a.storage_limit_bytes ||
             account->storage_reserved > a.storage_limit_bytes - account->storage_current)) ||
            (a.handles_limit && (account->open_handles > a.handles_limit ||
             account->reservations[0] > a.handles_limit - account->open_handles)) ||
            (a.ipc_limit && (account->ipc_channels > a.ipc_limit ||
             account->reservations[1] > a.ipc_limit - account->ipc_channels)) ||
            (a.dma_limit && (account->dma_buffers > a.dma_limit ||
             account->reservations[2] > a.dma_limit - account->dma_buffers)) ||
            (a.child_limit && (account->child_processes > a.child_limit ||
             account->reservations[3] > a.child_limit - account->child_processes)) ||
            (a.sockets_limit && (account->open_sockets > a.sockets_limit ||
             account->reservations[4] > a.sockets_limit - account->open_sockets))) {
            account->quota_failures++;
            arkm_unlock_irqrestore(&arkm_resource_lock, irq);
            arkm6_audit_record(ARKM6_EVT_SECURITY, 0x20F0U, target_pid, a.op);
            return (uint64_t)-1;
        }
        if (a.memory_limit_bytes) account->memory_limit = a.memory_limit_bytes;
        if (a.storage_limit_bytes) account->storage_limit = a.storage_limit_bytes;
        if (a.handles_limit) account->open_handles_limit = a.handles_limit;
        if (a.ipc_limit) account->ipc_channels_limit = a.ipc_limit;
        if (a.dma_limit) account->dma_buffers_limit = a.dma_limit;
        if (a.child_limit) account->child_processes_limit = a.child_limit;
        if (a.sockets_limit) account->open_sockets_limit = a.sockets_limit;
        if (a.cpu_cycle_period == 0U) {
            account->cpu_cycle_quota = 0U;
            account->cpu_cycle_period = 0U;
            account->cpu_period_used = 0U;
            account->cpu_quota_exceeded = 0U;
        } else {
            account->cpu_cycle_quota = a.cpu_cycle_quota;
            account->cpu_cycle_period = a.cpu_cycle_period;
            account->cpu_period_start_tsc = arkm_rm_read_tsc();
            account->cpu_period_used = 0U;
            account->cpu_quota_exceeded = 0U;
        }
        account->cpu_priority_class = a.priority_class;
        if (a.affinity_mask) account->cpu_affinity_mask = a.affinity_mask & amp_foundation.schedulable_mask;
    } else if (a.op != 0U) {
        arkm_unlock_irqrestore(&arkm_resource_lock, irq);
        return (uint64_t)-1;
    }
    snap = *account;
    arkm_unlock_irqrestore(&arkm_resource_lock, irq);

    a.pid = snap.pid; a.cpu_cycle_quota = snap.cpu_cycle_quota;
    a.cpu_cycle_period = snap.cpu_cycle_period; a.priority_class = snap.cpu_priority_class;
    a.affinity_mask = snap.cpu_affinity_mask; a.cpu_time_cycles = snap.cpu_time_cycles;
    a.cpu_period_used = snap.cpu_period_used; a.cpu_overruns = snap.cpu_overruns;
    a.memory_limit_bytes = snap.memory_limit; a.memory_current = snap.memory_current;
    a.memory_peak = snap.memory_peak; a.storage_limit_bytes = snap.storage_limit;
    a.storage_current = snap.storage_current; a.handles_limit = snap.open_handles_limit;
    a.open_handles = snap.open_handles; a.ipc_limit = snap.ipc_channels_limit;
    a.ipc_channels = snap.ipc_channels; a.dma_limit = snap.dma_buffers_limit;
    a.dma_buffers = snap.dma_buffers; a.sockets_limit = snap.open_sockets_limit;
    a.open_sockets = snap.open_sockets; a.allocation_failures = snap.allocation_failures;
    a.quota_failures = snap.quota_failures; a.release_errors = snap.release_errors;
    a.generation = snap.generation; a.state = snap.state;
    if (!aegis_copy_to_user(param, &a, sizeof(a))) return (uint64_t)-1;
    arkm6_audit_record(ARKM6_EVT_PROCESS, 0x1020U | a.op, target_pid,
                       ((uint64_t)snap.generation << 32) | snap.cpu_priority_class);
    return 0;
}

uint64_t sys_luna6_event_read(uint64_t param) {
    if (!arkm6_caps_allow(ARKM6_CAP_TRACE)) return (uint64_t)-1;
    if (!validate_user_writable_pointer(param, sizeof(arkm6_event_read_args_t))) return (uint64_t)-1;
    arkm6_event_t ev;
    if (!arkm6_event_pop(&ev)) return (uint64_t)-2;
    arkm6_event_read_args_t out;
    out.event = ev;
    if (!aegis_copy_to_user(param, &out, sizeof(out))) return (uint64_t)-1;
    return 0;
}

uint64_t sys_luna6_audit_read(uint64_t param) {
    if (!arkm6_caps_allow(ARKM6_CAP_TRACE)) return (uint64_t)-1;
    if (!validate_user_writable_pointer(param, sizeof(arkm6_audit_read_args_t))) return (uint64_t)-1;
    uint64_t irq;
    arkm_lock_irqsave(&arkm6_audit_lock, &irq);
    if (arkm6_audit_head == 0U) {
        arkm_unlock_irqrestore(&arkm6_audit_lock, irq);
        return (uint64_t)-2;
    }
    uint32_t idx = (arkm6_audit_head - 1U) % ARKM6_MAX_AUDIT;
    arkm6_audit_read_args_t out;
    out.event = arkm6_audit[idx];
    arkm_unlock_irqrestore(&arkm6_audit_lock, irq);
    if (!aegis_copy_to_user(param, &out, sizeof(out))) return (uint64_t)-1;
    return 0;
}

uint64_t sys_luna6_chdir(uint64_t param) {
    if (!arkm6_caps_allow(ARKM6_CAP_FS)) return (uint64_t)-1;
    if (!validate_user_pointer(param, sizeof(arkm6_path_args_t))) return (uint64_t)-1;
    arkm6_path_args_t a;
    if (!aegis_copy_from_user(&a, param, sizeof(a))) return (uint64_t)-1;
    a.path[ARKM6_MAX_CWD - 1U] = '\0';
    char path[ARKM6_MAX_CWD];
    arkm6_process_t* p = arkm6_current_process();
    if (a.path[0] == '/') {
        if (!arkm6_shell_resolve_path(a.path, path, sizeof(path))) return (uint64_t)-1;
    } else {
        char combined[ARKM6_MAX_CWD * 2U];
        size_t base = 0;
        const char* cwd = p ? p->cwd : arkm6_cwd;
        while (cwd[base] && base + 1U < sizeof(combined)) { combined[base] = cwd[base]; base++; }
        if (base > 1U && combined[base - 1U] != '/') combined[base++] = '/';
        size_t i = 0;
        while (a.path[i] && base + i + 1U < sizeof(combined)) { combined[base + i] = a.path[i]; i++; }
        combined[base + i] = '\0';
        if (!arkm6_shell_resolve_path(combined, path, sizeof(path))) return (uint64_t)-1;
    }
    luna_stat_t st;
    if (luna_stat_path(path, &st) != 0 || st.kind != LUNA_INODE_DIR) return (uint64_t)-1;
    if (p) memcpy(p->cwd, path, sizeof(p->cwd));
    if (!aegis_currently_ring3()) memcpy(arkm6_cwd, path, sizeof(arkm6_cwd));
    arkm6_audit_record(ARKM6_EVT_GENERIC, 0x4001U, arkm6_current_pid_fast(), 0);
    return 0;
}

uint64_t sys_luna6_getcwd(uint64_t param) {
    if (!arkm6_caps_allow(ARKM6_CAP_FS)) return (uint64_t)-1;
    if (!validate_user_writable_pointer(param, sizeof(arkm6_path_args_t))) return (uint64_t)-1;
    arkm6_path_args_t out;
    memset(&out, 0, sizeof(out));
    arkm6_process_t* p = arkm6_current_process();
    if (p) memcpy(out.path, p->cwd, sizeof(out.path));
    else memcpy(out.path, arkm6_cwd, sizeof(out.path));
    out.path[ARKM6_MAX_CWD - 1U] = '\0';
    if (!aegis_copy_to_user(param, &out, sizeof(out))) return (uint64_t)-1;
    return 0;
}

uint64_t sys_luna6_fs_info(uint64_t param) {
    uint64_t free_bytes = (uint64_t)luna_superblock.free_blocks * 512ULL;
    if (param == 0) return free_bytes;
    if (!validate_user_writable_pointer(param, sizeof(arkm6_path_args_t))) return (uint64_t)-1;
    arkm6_path_args_t out;
    memset(&out, 0, sizeof(out));
    char n[24];
    itoa_dec((uint32_t)(free_bytes > 0xFFFFFFFFULL ? 0xFFFFFFFFULL : free_bytes), n);
    memcpy(out.path, n, sizeof(out.path));
    out.path[ARKM6_MAX_CWD - 1U] = '\0';
    if (!aegis_copy_to_user(param, &out, sizeof(out))) return (uint64_t)-1;
    return 0;
}

void send_key_event_to_active_service(uint16_t keycode, uint16_t modifiers, char ascii) {
    if (!window_is_app(active_window_id)) return;
    int target_srv = -1;
    for (int i = 0; i < registered_services_count; i++) {
        if (micro_registry[i].win_id == active_window_id && micro_registry[i].active_status == 1) {
            target_srv = micro_registry[i].service_id;
            break;
        }
    }
    if (target_srv < 0) return;
    struct { uint16_t keycode; uint16_t modifiers; uint8_t ascii; uint8_t reserved[3]; } ev = { keycode, modifiers, (uint8_t)ascii, {0,0,0} };
    uint64_t flags;
    arkm_lock_irqsave(&ipc_lock, &flags);
    for (int i = 0; i < MAX_IPC_MESSAGES; i++) {
        if (!ipc_bus[i].valid) {
            ipc_bus[i].sender_id = 0xFFFFFFFFU;
            ipc_bus[i].receiver_id = (uint32_t)target_srv;
            ipc_bus[i].type = 2;
            memcpy(ipc_bus[i].payload, &ev, sizeof(ev));
            ipc_bus[i].valid = 1;
            break;
        }
    }
    arkm_unlock_irqrestore(&ipc_lock, flags);
}
