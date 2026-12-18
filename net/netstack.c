#include "arkm/kernel.h"

uint32_t e1000_mmio_base = 0;   

uint8_t mac_addr[6] = {0x23, 0x67, 0x34, 0x89, 0x90, 0x01}; // Hardcoded MAC Address

arkm_socket_t socket_table[MAX_SOCKETS];

arp_entry_t arp_table[MAX_ARP_ENTRIES];

uint32_t local_kernel_ip = IP_V4(10, 0, 2, 15);

volatile uint32_t ping_target_ip = 0;

volatile uint16_t ping_sequence = 0;

arkm_x_net_state_t arkm_xnet = {0};

uint8_t arkm_x8_qemu_profile = 0;

volatile uint32_t arkm_xdns_dbg_tx_attempts;

volatile uint32_t arkm_xdns_dbg_tx_submitted;

volatile uint32_t arkm_xdns_dbg_arp_missing;

volatile uint32_t arkm_xdns_dbg_udp_rx_seen;

volatile uint32_t arkm_xdns_dbg_udp_rx_53000;

volatile uint32_t arkm_xdns_dbg_rx_id_match;

volatile uint32_t arkm_xdns_dbg_dns_responses;

volatile uint32_t arkm_xdns_dbg_a_answers;

volatile uint32_t arkm_xdns_dbg_short_packets;

volatile uint32_t arkm_xdns_dbg_last_send_status; /* 0=queued, 1=no DNS server, 2=ARP missing, 3=invalid name */

volatile uint32_t arkm_xdns_dbg_last_src_ip;

volatile uint32_t arkm_xdns_dbg_last_dst_ip;

volatile uint16_t arkm_xdns_dbg_last_src_port;

volatile uint16_t arkm_xdns_dbg_last_dst_port;

volatile uint16_t arkm_xdns_dbg_last_rx_id;

volatile uint16_t arkm_xdns_dbg_last_flags;

volatile uint16_t arkm_xdns_dbg_last_answer_count;

volatile uint8_t arkm_xdns_dbg_last_rcode;

arkm_x7_dhcp_state_t arkm_x7_dhcp = {0};

arkm_x7_ipv6_state_t arkm_x7_ipv6 = {0};

volatile uint8_t arkm_x7_ipv6_ping_waiting = 0U;

volatile uint8_t arkm_x7_ipv6_ping_received = 0U;

uint16_t arkm_x7_ipv6_ping_identifier = 0xA76DU;

uint16_t arkm_x7_ipv6_ping_sequence = 0U;

const uint8_t arkm_x7_ipv6_ping_target[16] = {
    0x26U,0x06U,0x47U,0x00U,0x47U,0x00U,0,0,0,0,0,0,0,0,0x11U,0x11U
};

volatile uint8_t arkm_x7_ipv6_dns_waiting = 0U;

volatile uint8_t arkm_x7_ipv6_dns_received = 0U;

volatile uint32_t arkm_x7_ipv6_dns_rx_count = 0U;

volatile uint32_t arkm_x7_ipv6_dns_bad_count = 0U;

uint16_t arkm_x7_ipv6_dns_query_id = 0xA6D6U;

const uint8_t arkm_x7_ipv6_dns_target[16] = {
    0x20U,0x01U,0x48U,0x60U,0x48U,0x60U,0,0,0,0,0,0,0,0,0x08U,0x88U
};

uint8_t arkm_x7_ipv6_diag_last_ra_prefix[16];

uint8_t arkm_x7_ipv6_diag_last_ra_sllao_valid;

uint8_t arkm_x7_ipv6_diag_last_ra_prefix_len;

uint8_t arkm_x7_ipv6_diag_last_ping_source[16];

uint8_t arkm_x7_ipv6_diag_last_ping_destination[16];

uint8_t arkm_x7_ipv6_diag_last_ping_dmac[6];

uint16_t htons(uint16_t val) { return (val << 8) | (val >> 8); }

uint16_t ntohs(uint16_t val) { return htons(val); }

uint32_t htonl(uint32_t val) {
    return ((val & 0xFF000000) >> 24) |
           ((val & 0x00FF0000) >> 8)  |
           ((val & 0x0000FF00) << 8)  |
           ((val & 0x000000FF) << 24);
}

uint32_t ntohl(uint32_t val) { return htonl(val); }

uint16_t net_checksum(void* addr, int count) {
    uint32_t sum = 0;
    uint16_t* ptr = (uint16_t*)addr;
    while (count > 1) {
        sum += *ptr++;
        count -= 2;
    }
    if (count > 0) sum += *(uint8_t*)ptr;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)(~sum);
}

void tcp_congestion_control(arkm_socket_t* sock, int event) {
    if (!sock) return;
    switch (event) {
        case 0: // ACK received
            if (sock->cwnd < sock->ssthresh)
                sock->cwnd += 1460;               // slow start
            else
                sock->cwnd += (1460 * 1460) / sock->cwnd; // congestion avoidance
            sock->dup_ack_count = 0;
            sock->fast_retransmit = 0;
            break;
        case 1: // duplicate ACK
            sock->dup_ack_count++;
            if (sock->dup_ack_count == 3) {
                sock->ssthresh = sock->cwnd / 2;
                sock->cwnd = sock->ssthresh + 3 * 1460;
                sock->fast_retransmit = 1;
            }
            break;
        case 2: // timeout
            sock->ssthresh = sock->cwnd / 2;
            sock->cwnd = 1460;
            sock->dup_ack_count = 0;
            sock->fast_retransmit = 0;
            break;
    }
}

void tcp_send_control_locked(arkm_socket_t* sock, uint32_t seq_num, uint32_t ack_num, uint8_t flags) {
    uint8_t out_pkt[128];
    ethernet_hdr_t* eth = (ethernet_hdr_t*)out_pkt;
    ipv4_hdr_t* ip = (ipv4_hdr_t*)(out_pkt + sizeof(ethernet_hdr_t));
    tcp_hdr_t* tcp = (tcp_hdr_t*)(out_pkt + sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t));

    uint8_t dest_mac[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    for (int k = 0; k < MAX_ARP_ENTRIES; k++) {
        if (arp_table[k].valid && arp_table[k].ip == sock->remote_ip) {
            memcpy(dest_mac, arp_table[k].mac, 6);
            break;
        }
    }

    memcpy(eth->dest_mac, dest_mac, 6);
    memcpy(eth->src_mac, mac_addr, 6);
    eth->ethertype = htons(0x0800);

    ip->version_ihl = 0x45;
    ip->tos = 0;
    ip->total_len = htons(sizeof(ipv4_hdr_t) + sizeof(tcp_hdr_t));
    ip->id = htons(0);
    ip->flags_offset = 0;
    ip->ttl = 64;
    ip->protocol = 6;
    ip->src_ip = local_kernel_ip;
    ip->dest_ip = sock->remote_ip;
    ip->checksum = 0;
    ip->checksum = net_checksum(ip, sizeof(ipv4_hdr_t));

    tcp->src_port = htons(sock->local_port);
    tcp->dest_port = htons(sock->remote_port);
    tcp->seq_num = htonl(seq_num);
    tcp->ack_num = htonl(ack_num);
    tcp->data_offset = (sizeof(tcp_hdr_t) / 4) << 4;
    tcp->flags = flags;
    tcp->window_size = htons(8192);
    tcp->checksum = 0;
    tcp->urgent_ptr = 0;

    struct { uint32_t src_ip; uint32_t dest_ip; uint8_t zero; uint8_t protocol; uint16_t tcp_len; } __attribute__((packed)) pseudo = {0};
    pseudo.src_ip = local_kernel_ip;
    pseudo.dest_ip = sock->remote_ip;
    pseudo.zero = 0;
    pseudo.protocol = 6;
    pseudo.tcp_len = htons(sizeof(tcp_hdr_t));

    /* See the TCP send path in kernel/syscall.c: checksum a byte copy of
     * the packed pseudo-header instead of aliasing it through uint16_t*. */
    uint8_t pseudo_bytes[sizeof(pseudo)];
    memcpy(pseudo_bytes, &pseudo, sizeof(pseudo));
    uint32_t sum = (uint32_t)(~net_checksum(pseudo_bytes, (int)sizeof(pseudo_bytes)) & 0xFFFFU);
    uint16_t *ptr = (uint16_t*)tcp;
    int count = sizeof(tcp_hdr_t);
    while (count > 1) { sum += *ptr++; count -= 2; }
    if (count) sum += *(uint8_t*)ptr;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    tcp->checksum = (uint16_t)(~sum);

    e1000_send_packet(out_pkt, sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t) + sizeof(tcp_hdr_t));
}

void net_process_tcp(ipv4_hdr_t* ip, tcp_hdr_t* tcp, uint8_t* payload, uint16_t payload_len) {
    uint16_t dport = ntohs(tcp->dest_port);
    uint16_t sport = ntohs(tcp->src_port);
    uint8_t flags = tcp->flags;
    uint32_t seq = ntohl(tcp->seq_num);
    uint32_t ack = ntohl(tcp->ack_num);
    uint32_t wnd = ntohs(tcp->window_size);

    uint64_t stack_flags;
    arkm_lock_irqsave(&net_stack_lock, &stack_flags);

    int target_sock = -1;
    if ((flags & 0x02) && !(flags & 0x10)) {
        for (int i = 0; i < MAX_SOCKETS; i++) {
            if (socket_table[i].in_use && socket_table[i].local_port == dport && socket_table[i].state == SOCK_STATE_LISTEN) {
                for (int j = 0; j < MAX_SOCKETS; j++) {
                    if (!socket_table[j].in_use) {
                        arkm_socket_t* sck = &socket_table[j];
                        uint32_t accept_pid = socket_table[i].owner_pid;
                        uint32_t accept_generation = socket_table[i].owner_generation;
                        if (!accept_pid || !accept_generation ||
                            !arkm_rm_reserve_identity(accept_pid, accept_generation, ARKM_RM_SOCKETS, 1U)) break;
                        memset(sck, 0, sizeof(*sck));
                        sck->id = j + 3;
                        sck->local_ip = local_kernel_ip;
                        sck->local_port = dport;
                        sck->remote_ip = ip->src_ip;
                        sck->remote_port = sport;
                        sck->state = SOCK_STATE_SYN_RECEIVED;
                        sck->expected_ack = seq + 1;
                        sck->rcv_nxt = seq + 1;
                        sck->snd_una = 0;
                        sck->snd_nxt = 1;
                        sck->snd_wnd = wnd ? wnd : 8192;
                        sck->rwnd = 8192;
                        sck->cwnd = 1460;
                        sck->ssthresh = 65535;
                        sck->protocol = 6;
                        sck->type = 1;
                        sck->owner_pid = accept_pid;
                        sck->owner_generation = accept_generation;
                        sck->in_use = 1;
                        arkm_rm_commit_identity(accept_pid, accept_generation, ARKM_RM_SOCKETS, 1U);
                        sck->accept_claimed = 0;
                        target_sock = j;
                        break;
                    }
                }
                break;
            }
        }
        if (target_sock >= 0) tcp_send_control_locked(&socket_table[target_sock], 0, seq + 1, 0x12);
        arkm_unlock_irqrestore(&net_stack_lock, stack_flags);
        return;
    }

    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (!socket_table[i].in_use) continue;
        if (socket_table[i].local_port != dport || socket_table[i].remote_port != sport || socket_table[i].remote_ip != ip->src_ip) continue;
        target_sock = i;
        break;
    }
    if (target_sock < 0) {
        arkm_unlock_irqrestore(&net_stack_lock, stack_flags);
        return;
    }

    arkm_socket_t* sock = &socket_table[target_sock];
    sock->snd_wnd = wnd ? wnd : sock->snd_wnd;

    if (sock->state == SOCK_STATE_SYN_RECEIVED) {
        if ((flags & 0x10) && ack >= sock->snd_nxt) {
            sock->snd_una = ack;
            sock->last_ack = ack;
            sock->state = SOCK_STATE_ESTABLISHED;
        } else {
            arkm_unlock_irqrestore(&net_stack_lock, stack_flags);
            return;
        }
    }

    if (flags & 0x10) {
        if (ack > sock->snd_una && ack <= sock->snd_nxt) {
            sock->snd_una = ack;
            sock->last_ack = ack;
            tcp_congestion_control(sock, 0);
        } else if (ack == sock->snd_una) {
            tcp_congestion_control(sock, 1);
        }

        if (sock->state == SOCK_STATE_FIN_WAIT_1 && ack >= sock->snd_nxt) {
            sock->fin_acked = 1;
            sock->state = (flags & 0x01) ? SOCK_STATE_CLOSING : SOCK_STATE_FIN_WAIT_2;
        } else if (sock->state == SOCK_STATE_LAST_ACK && ack >= sock->snd_nxt) {
            sock->fin_acked = 1;
            uint32_t owner_pid = sock->owner_pid;
            uint32_t owner_generation = sock->owner_generation;
            sock->state = SOCK_STATE_CLOSED;
            sock->in_use = 0;
            sock->owner_pid = 0U;
            sock->owner_generation = 0U;
            arkm_unlock_irqrestore(&net_stack_lock, stack_flags);
            arkm_rm_release_identity(owner_pid, owner_generation, ARKM_RM_SOCKETS, 1U);
            return;
        }
    }

    if (payload_len > 0 && (sock->state == SOCK_STATE_ESTABLISHED || sock->state == SOCK_STATE_FIN_WAIT_1 || sock->state == SOCK_STATE_FIN_WAIT_2)) {
        if (seq == sock->expected_ack) {
            uint32_t queued = 0U;
            int rx_allowed = !sock->owner_pid ||
                arkm_rm_periodic_admit(sock->owner_pid, sock->owner_generation,
                                       ARKM_RM_PERIODIC_NETWORK, payload_len);
            if (!rx_allowed) {
                sock->rx_dropped_bytes += payload_len;
                sock->rx_quota_drops++;
            }
            uint32_t rx_used = (sock->rx_buffer_head + 4096U - sock->rx_buffer_tail) % 4096U;
            uint32_t rx_free = 4095U - rx_used;
            uint32_t enqueue_len = rx_allowed ? payload_len : 0U;
            if (enqueue_len > rx_free) {
                sock->rx_dropped_bytes += (uint64_t)(enqueue_len - rx_free);
                enqueue_len = rx_free;
            }
            for (uint32_t b = 0U; b < enqueue_len; b++) {
                uint32_t next = (sock->rx_buffer_head + 1U) % 4096U;
                if (next == sock->rx_buffer_tail) break;
                sock->rx_ring[sock->rx_buffer_head] = payload[b];
                sock->rx_buffer_head = next;
                queued++;
            }
            sock->expected_ack = seq + queued;
            sock->rcv_nxt = sock->expected_ack;
            uint32_t new_used = (sock->rx_buffer_head + 4096U - sock->rx_buffer_tail) % 4096U;
            if (new_used > sock->rx_high_watermark) sock->rx_high_watermark = new_used;
            if (queued && sock->owner_pid)
                arkm_rm_network_identity(sock->owner_pid, sock->owner_generation, queued, 0U);
        }
        tcp_send_control_locked(sock, sock->snd_nxt, sock->expected_ack, 0x10);
    }

    if (flags & 0x01) {
        uint32_t fin_seq = seq + payload_len;
        if (fin_seq == sock->expected_ack) sock->expected_ack++;
        sock->rcv_nxt = sock->expected_ack;
        tcp_send_control_locked(sock, sock->snd_nxt, sock->expected_ack, 0x10);

        if (sock->state == SOCK_STATE_FIN_WAIT_1) {
            sock->state = sock->fin_acked ? SOCK_STATE_TIME_WAIT : SOCK_STATE_CLOSING;
            sock->time_wait_until = timer_ticks + 180;
        } else if (sock->state == SOCK_STATE_FIN_WAIT_2 || sock->state == SOCK_STATE_CLOSING) {
            sock->state = SOCK_STATE_TIME_WAIT;
            sock->time_wait_until = timer_ticks + 180;
        } else if (sock->state == SOCK_STATE_ESTABLISHED) {
            sock->state = SOCK_STATE_CLOSE_WAIT;
        }
    }

    arkm_unlock_irqrestore(&net_stack_lock, stack_flags);
}

void net_process_arp(arp_hdr_t* arp) {
    if (!arp) return;

    uint16_t opcode = ntohs(arp->opcode);
    if (opcode != 1 && opcode != 2) return;

    /* Cache both requests and replies.  In particular, PING depends on the
     * QEMU gateway's ARP reply being learned by the guest. */
    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    for (int i = 0; i < MAX_ARP_ENTRIES; i++) {
        if (!arp_table[i].valid || arp_table[i].ip == arp->src_ip) {
            arp_table[i].ip = arp->src_ip;
            memcpy(arp_table[i].mac, arp->src_mac, 6);
            arp_table[i].valid = 1;
            break;
        }
    }
    arkm_unlock_irqrestore(&net_stack_lock, flags);

    if (opcode == 1 && arp->dest_ip == local_kernel_ip) {
        uint8_t reply_buf[sizeof(ethernet_hdr_t) + sizeof(arp_hdr_t)];
        ethernet_hdr_t* eth_out = (ethernet_hdr_t*)reply_buf;
        arp_hdr_t* arp_out = (arp_hdr_t*)(reply_buf + sizeof(ethernet_hdr_t));

        memcpy(eth_out->dest_mac, arp->src_mac, 6);
        memcpy(eth_out->src_mac, mac_addr, 6);
        eth_out->ethertype = htons(0x0806);

        arp_out->hw_type = htons(1);
        arp_out->proto_type = htons(0x0800);
        arp_out->hw_len = 6;
        arp_out->proto_len = 4;
        arp_out->opcode = htons(2);
        memcpy(arp_out->src_mac, mac_addr, 6);
        arp_out->src_ip = local_kernel_ip;
        memcpy(arp_out->dest_mac, arp->src_mac, 6);
        arp_out->dest_ip = arp->src_ip;

        e1000_send_packet(reply_buf, sizeof(reply_buf));
    }
}

void net_process_udp(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len) {
    (void)ip;
    uint16_t dport = ntohs(udp->dest_port);
    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (socket_table[i].in_use && socket_table[i].local_port == dport && socket_table[i].protocol == 17) {
            uint32_t queued = 0U;
            arkm_socket_t* sock = &socket_table[i];
            int rx_allowed = !sock->owner_pid ||
                arkm_rm_periodic_admit(sock->owner_pid, sock->owner_generation,
                                       ARKM_RM_PERIODIC_NETWORK, len);
            if (!rx_allowed) {
                sock->rx_dropped_bytes += len;
                sock->rx_quota_drops++;
                break;
            }
            uint32_t rx_used = (sock->rx_buffer_head + 4096U - sock->rx_buffer_tail) % 4096U;
            uint32_t rx_free = 4095U - rx_used;
            uint32_t enqueue_len = len > rx_free ? rx_free : len;
            if (enqueue_len < len) sock->rx_dropped_bytes += (uint64_t)(len - enqueue_len);
            for (uint16_t b = 0; b < enqueue_len; b++) {
                uint32_t next = (sock->rx_buffer_head + 1U) % 4096U;
                if (next == socket_table[i].rx_buffer_tail) break;
                socket_table[i].rx_ring[socket_table[i].rx_buffer_head] = payload[b];
                socket_table[i].rx_buffer_head = next;
                queued++;
            }
            uint32_t new_used = (sock->rx_buffer_head + 4096U - sock->rx_buffer_tail) % 4096U;
            if (new_used > sock->rx_high_watermark) sock->rx_high_watermark = new_used;
            if (queued && sock->owner_pid)
                arkm_rm_network_identity(sock->owner_pid, sock->owner_generation, queued, 0U);
            break;
        }
    }
    arkm_unlock_irqrestore(&net_stack_lock, flags);
}

void net_process_icmp(ipv4_hdr_t* ip, uint8_t* icmp, uint16_t len) {
    if (len < 8 || ip->dest_ip != local_kernel_ip) return;

    /* Handle ICMP echo replies generated by the QEMU gateway. */
    if (icmp[0] == 0) {
        uint16_t identifier = 0;
        uint16_t sequence = 0;
        memcpy(&identifier, icmp + 4, sizeof(identifier));
        memcpy(&sequence, icmp + 6, sizeof(sequence));
        identifier = ntohs(identifier);
        sequence = ntohs(sequence);

        if (ip->src_ip == ping_target_ip &&
            identifier == ping_identifier &&
            sequence == ping_sequence) {
            ping_reply_received = 1;
        }
        return;
    }

    if (icmp[0] != 8) return;

    uint8_t reply[1600];
    if ((uint32_t)len + sizeof(ipv4_hdr_t) + sizeof(ethernet_hdr_t) > sizeof(reply)) return;

    ethernet_hdr_t* eth_in = (ethernet_hdr_t*)((uint8_t*)ip - sizeof(ethernet_hdr_t));
    ethernet_hdr_t* eth_out = (ethernet_hdr_t*)reply;
    ipv4_hdr_t* ip_out = (ipv4_hdr_t*)(reply + sizeof(ethernet_hdr_t));
    uint8_t* icmp_out = reply + sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t);

    memcpy(eth_out->dest_mac, eth_in->src_mac, 6);
    memcpy(eth_out->src_mac, mac_addr, 6);
    eth_out->ethertype = htons(0x0800);

    *ip_out = *ip;
    ip_out->src_ip = local_kernel_ip;
    ip_out->dest_ip = ip->src_ip;
    ip_out->ttl = 64;
    ip_out->checksum = 0;
    ip_out->checksum = net_checksum(ip_out, sizeof(ipv4_hdr_t));

    memcpy(icmp_out, icmp, len);
    icmp_out[0] = 0;
    icmp_out[2] = 0;
    icmp_out[3] = 0;
    uint16_t csum = net_checksum(icmp_out, len);
    memcpy(icmp_out + 2, &csum, sizeof(csum));

    e1000_send_packet(reply, sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t) + len);
}

void net_process_ipv4(ipv4_hdr_t* ip, uint16_t len) {
    if (!ip || len < sizeof(ipv4_hdr_t)) return;
    if ((ip->version_ihl >> 4) != 4U) return;

    uint16_t ip_hdr_len = (uint16_t)((ip->version_ihl & 0x0FU) * 4U);
    uint16_t total_len = ntohs(ip->total_len);
    if (ip_hdr_len < sizeof(ipv4_hdr_t) || ip_hdr_len > len) return;
    if (total_len < ip_hdr_len || total_len > len) return;

    uint8_t* payload = ((uint8_t*)ip) + ip_hdr_len;
    uint16_t payload_len = (uint16_t)(total_len - ip_hdr_len);

    if (ip->protocol == 1U) {
        if (payload_len >= 8U) net_process_icmp(ip, payload, payload_len);
    } else if (ip->protocol == 17U) {
        if (payload_len < sizeof(udp_hdr_t)) return;
        udp_hdr_t* udp = (udp_hdr_t*)payload;
        uint16_t udp_len = ntohs(udp->length);
        if (udp_len < sizeof(udp_hdr_t) || udp_len > payload_len) return;
        uint8_t* udp_payload = payload + sizeof(udp_hdr_t);
        uint16_t udp_payload_len = (uint16_t)(udp_len - sizeof(udp_hdr_t));
        if (!arkm_xnet_udp_hook(ip, udp, udp_payload, udp_payload_len))
            net_process_udp(ip, udp, udp_payload, udp_payload_len);
    } else if (ip->protocol == 6U) {
        if (payload_len < sizeof(tcp_hdr_t)) return;
        tcp_hdr_t* tcp = (tcp_hdr_t*)payload;
        uint16_t tcp_hdr_len = (uint16_t)((tcp->data_offset >> 4) * 4U);
        if (tcp_hdr_len < sizeof(tcp_hdr_t) || tcp_hdr_len > payload_len) return;
        net_process_tcp(ip, tcp, payload + tcp_hdr_len,
                        (uint16_t)(payload_len - tcp_hdr_len));
    }
}

void arkm_net_ingress_handler(uint8_t* raw_packet, uint16_t packet_len) {
    if (packet_len < sizeof(ethernet_hdr_t)) return;
    ethernet_hdr_t* eth = (ethernet_hdr_t*)raw_packet;
    uint16_t ethertype = ntohs(eth->ethertype);

    if (ethertype == 0x0806) {
        if (packet_len >= sizeof(ethernet_hdr_t) + sizeof(arp_hdr_t))
            net_process_arp((arp_hdr_t*)(raw_packet + sizeof(ethernet_hdr_t)));
    } else if (ethertype == 0x86DD) {
        arkm_xnet6_ingress(raw_packet, packet_len);
    } else if (ethertype == 0x0800) {
        if (packet_len < sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t)) return;
        ipv4_hdr_t* ip = (ipv4_hdr_t*)(raw_packet + sizeof(ethernet_hdr_t));

        uint64_t flags;
        arkm_lock_irqsave(&net_stack_lock, &flags);
        int found = 0;
        for (int i = 0; i < MAX_ARP_ENTRIES; i++) {
            if (arp_table[i].valid && arp_table[i].ip == ip->src_ip) {
                memcpy(arp_table[i].mac, eth->src_mac, 6);
                found = 1; break;
            }
        }
        if (!found) {
            for (int i = 0; i < MAX_ARP_ENTRIES; i++) {
                if (!arp_table[i].valid) {
                    arp_table[i].ip = ip->src_ip;
                    memcpy(arp_table[i].mac, eth->src_mac, 6);
                    arp_table[i].valid = 1;
                    break;
                }
            }
        }
        arkm_unlock_irqrestore(&net_stack_lock, flags);

        net_process_ipv4(ip, packet_len - sizeof(ethernet_hdr_t));
    }
}

uint64_t sys_net_send(uint64_t param) {
    if (!arkm_x7_ns_net_allowed()) return (uint64_t)-1;
    net_packet_t packet;
    if (!validate_user_pointer(param, sizeof(packet))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&packet, param, sizeof(packet))) return (uint64_t)-1;
    if (packet.len == 0U || packet.len > 1514U) return (uint64_t)-1;
    uint8_t packet_copy[1514];
    if (!aegis_copy_from_user(packet_copy, packet.ptr, packet.len))
        return (uint64_t)-1;
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = pid ? arkm_rm_generation_for_pid(pid) : 0U;
    if (!arkm_rm_periodic_admit(pid, generation, ARKM_RM_PERIODIC_NETWORK, packet.len))
        return (uint64_t)-1;
    e1000_send_packet(packet_copy, packet.len);
    arkm_rm_network_identity(pid, generation, 0U, packet.len);
    return 1;
}

int arkm_socket_owned_by(const arkm_socket_t* sock, uint32_t pid, uint32_t generation) {
    return sock && sock->in_use && pid != 0U && generation != 0U &&
           sock->owner_pid == pid && sock->owner_generation == generation;
}

uint64_t sys_socket(uint64_t param) {
    (void)param;
    if (!arkm_x7_ns_net_allowed()) return (uint64_t)-1;
    uint32_t owner_pid = arkm6_current_pid_fast();
    uint32_t owner_generation = arkm_rm_generation_for_pid(owner_pid);
    if (!owner_pid || !owner_generation ||
        !arkm_rm_reserve_identity(owner_pid, owner_generation, ARKM_RM_SOCKETS, 1U)) return (uint64_t)-1;
    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (!socket_table[i].in_use) {
            arkm_socket_t* sock = &socket_table[i];
            memset(sock, 0, sizeof(*sock));
            sock->id = i + 3;
            sock->domain = 2; sock->type = 1; sock->protocol = 6;
            sock->state = SOCK_STATE_CLOSED;
            sock->snd_nxt = 1U; sock->snd_wnd = 8192U;
            sock->owner_pid = owner_pid;
            sock->owner_generation = owner_generation;
            sock->in_use = 1;
            int id = sock->id;
            arkm_unlock_irqrestore(&net_stack_lock, flags);
            arkm_rm_commit_identity(owner_pid, owner_generation, ARKM_RM_SOCKETS, 1U);
            return (uint64_t)id;
        }
    }
    arkm_unlock_irqrestore(&net_stack_lock, flags);
    arkm_rm_cancel_identity(owner_pid, owner_generation, ARKM_RM_SOCKETS, 1U);
    return (uint64_t)-1;
}

uint16_t icmp_checksum(void* data, uint16_t len) {
    return net_checksum(data, len);
}

void arkm_xnet_arp_probe_for(uint32_t probe_ip) {
    uint8_t pkt[sizeof(ethernet_hdr_t) + sizeof(arp_hdr_t)];
    ethernet_hdr_t* eth = (ethernet_hdr_t*)pkt;
    arp_hdr_t* arp = (arp_hdr_t*)(pkt + sizeof(ethernet_hdr_t));
    uint8_t broadcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    memset(pkt, 0, sizeof(pkt));
    memcpy(eth->dest_mac, broadcast, 6);
    memcpy(eth->src_mac, mac_addr, 6);
    eth->ethertype = htons(0x0806);
    arp->hw_type = htons(1);
    arp->proto_type = htons(0x0800);
    arp->hw_len = 6;
    arp->proto_len = 4;
    arp->opcode = htons(1);
    memcpy(arp->src_mac, mac_addr, 6);
    arp->src_ip = local_kernel_ip;
    memcpy(arp->dest_mac, broadcast, 6);
    arp->dest_ip = probe_ip;
    e1000_send_packet(pkt, sizeof(pkt));
}

void advanced_tcp_tick(void) {
    uint32_t released_pid[MAX_SOCKETS];
    uint32_t released_generation[MAX_SOCKETS];
    uint32_t released_count = 0U;
    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    for (int i = 0; i < MAX_SOCKETS; i++) {
        arkm_socket_t* sck = &socket_table[i];
        if (!sck->in_use) continue;
        if (sck->state == SOCK_STATE_TIME_WAIT && timer_ticks >= sck->time_wait_until) {
            if (released_count < MAX_SOCKETS) {
                released_pid[released_count] = sck->owner_pid;
                released_generation[released_count] = sck->owner_generation;
                released_count++;
            }
            memset(sck, 0, sizeof(*sck));
            continue;
        }
        if (sck->cwnd == 0) sck->cwnd = 1460;
        if (sck->ssthresh == 0) sck->ssthresh = 65535;
        if (sck->snd_wnd == 0) sck->snd_wnd = 8192;
        if (sck->fast_retransmit) tcp_congestion_control(sck, 2);
    }
    arkm_unlock_irqrestore(&net_stack_lock, flags);
    for (uint32_t i = 0U; i < released_count; ++i)
        arkm_rm_release_identity(released_pid[i], released_generation[i], ARKM_RM_SOCKETS, 1U);
}

uint32_t arkm_x_ipv6_checksum(const struct arkm_x_ipv6* ip,
                                     const void* payload, uint32_t len) {
    if (!ip || (!payload && len != 0U)) return 0xFFFFFFFFU;
    /* src/dst fields are packed directly into the wire-format IPv6 header. */
    const uint8_t* header_bytes = (const uint8_t*)ip;
    const uint8_t* src = header_bytes + offsetof(struct arkm_x_ipv6, src_hi);
    const uint8_t* dst = header_bytes + offsetof(struct arkm_x_ipv6, dst_hi);
    return (uint32_t)arkm_x7_ipv6_checksum_bytes(
        src, dst, ARKM_XNET6_NEXT_ICMPV6, (const uint8_t*)payload, len);
}

void arkm_xnet6_init(void) {
    memset(&arkm_xnet,0,sizeof(arkm_xnet));
    arkm_xnet.enabled = e1000_mmio_base ? 1U : 0U;
    if(!arkm_xnet.enabled) return;
    uint64_t eui64 = ((uint64_t)(mac_addr[0] ^ 0x02U) << 56) |
                     ((uint64_t)mac_addr[1] << 48) |
                     ((uint64_t)mac_addr[2] << 40) |
                     (0xFFULL << 32) | (0xFEULL << 24) |
                     ((uint64_t)mac_addr[3] << 16) |
                     ((uint64_t)mac_addr[4] << 8) | (uint64_t)mac_addr[5];
    arkm_xnet.ipv6_hi=0xFE80000000000000ULL;
    arkm_xnet.ipv6_lo=eui64;
    arkm_xnet.gateway=ARKM_X_GATEWAY_V4;
    arkm_xnet.dns_server=ARKM_X_DEFAULT_DNS_V4;
    arkm_xnet.dhcp_xid=ARKM_X_DHCP_XID;
    arkm_xnet.dns_txid=ARKM_X_DNS_TXID;
}

int arkm_xnet6_echo_reply(const uint8_t* raw, uint16_t packet_len) {
    if(packet_len < sizeof(struct arkm_x_eth_ipv6)+sizeof(struct arkm_x_ipv6)+sizeof(struct arkm_x_icmp6)) return 0;
    const struct arkm_x_eth_ipv6* eth=(const struct arkm_x_eth_ipv6*)raw;
    const struct arkm_x_ipv6* in=(const struct arkm_x_ipv6*)(raw+sizeof(*eth));
    uint16_t plen=ntohs(in->payload_len);
    if ((ntohl(in->vtcfl) >> 28) != 6U ||
        in->next != ARKM_XNET6_NEXT_ICMPV6 ||
        plen < sizeof(struct arkm_x_icmp6) ||
        (uint32_t)plen + 40U + 14U > packet_len) return 0;
    struct arkm_x_icmp6* ic=(struct arkm_x_icmp6*)((uint8_t*)in+40);
    if(ic->type!=ARKM_XNET6_ICMP_ECHO_REQUEST || ic->code!=0U ||
       arkm_x_ipv6_checksum(in,ic,plen)!=0U) return 0;
    uint8_t out[14+40+1536]; if(plen>1536) return 0;
    struct arkm_x_eth_ipv6* eo=(struct arkm_x_eth_ipv6*)out; struct arkm_x_ipv6* io=(struct arkm_x_ipv6*)(out+14); struct arkm_x_icmp6* co=(struct arkm_x_icmp6*)(out+14+40);
    memcpy(eo->dst,eth->src,6); memcpy(eo->src,mac_addr,6); eo->type=htons(ARKM_X_IPV6_TYPE);
    *io=*in; io->src_hi=in->dst_hi; io->src_lo=in->dst_lo; io->dst_hi=in->src_hi; io->dst_lo=in->src_lo; io->hop=64;
    memcpy(co,(const uint8_t*)in+40,plen);
    co->type=ARKM_XNET6_ICMP_ECHO_REPLY;
    co->checksum=0;
    /* The helper returns the checksum as a host numeric value formed from
     * network-order bytes; htons() serializes it into the on-wire field. */
    co->checksum=htons((uint16_t)arkm_x_ipv6_checksum(io,co,plen));
    e1000_send_packet(out,14U+40U+plen); return 1;
}

void arkm_xnet6_ingress(uint8_t* raw, uint16_t len) {
    if(!arkm_xnet.enabled) return;
    if (!arkm_x7_net6_ingress(raw,len)) (void)arkm_xnet6_echo_reply(raw,len);
}

void arkm_xdhcp_send_discover(void) {
    uint8_t pkt[1600];
    memset(pkt, 0, sizeof(pkt));
    ethernet_hdr_t* eth=(ethernet_hdr_t*)pkt;
    ipv4_hdr_t* ip=(ipv4_hdr_t*)(pkt+14);
    udp_hdr_t* udp=(udp_hdr_t*)(pkt+14+20);
    uint8_t* dhcp=pkt+14+20+8;

    memset(eth->dest_mac, 0xFF, 6);
    memcpy(eth->src_mac, mac_addr, 6);
    eth->ethertype=htons(0x0800);

    ip->version_ihl=0x45; ip->ttl=64; ip->protocol=17;
    ip->src_ip=0; ip->dest_ip=0xFFFFFFFFU;

    udp->src_port=htons(ARKM_X_DHCP_CLIENT_PORT);
    udp->dest_port=htons(ARKM_X_DHCP_SERVER_PORT);
    udp->checksum=0;

    /* BOOTP/DHCP fixed header is exactly 236 bytes. */
    dhcp[0]=1;  /* BOOTREQUEST */
    dhcp[1]=1;  /* Ethernet */
    dhcp[2]=6;  /* MAC length */
    dhcp[3]=0;  /* hops */
    *(uint32_t*)(dhcp+4)=htonl(arkm_xnet.dhcp_xid);
    *(uint16_t*)(dhcp+10)=htons(0x8000U);
    memcpy(dhcp+28, mac_addr, 6);
    *(uint32_t*)(dhcp+236)=htonl(0x63825363U);

    uint8_t* o=dhcp+240;
    *o++=53; *o++=1; *o++=1;                    /* DHCP Discover */
    *o++=55; *o++=3; *o++=1; *o++=3; *o++=6;    /* mask/router/DNS */
    *o++=255;

    uint16_t used=(uint16_t)(o-dhcp);
    if(used < 300U) { memset(dhcp+used, 0, 300U-used); used=300U; }
    udp->length=htons((uint16_t)(8U+used));
    ip->total_len=htons((uint16_t)(20U+8U+used));
    ip->checksum=0; ip->checksum=arkm_x7_checksum_be(ip,20);
    e1000_send_packet(pkt,(uint16_t)(14U+20U+8U+used));
}

int arkm_xdhcp_rx(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len) {
    (void)ip;
    if(ntohs(udp->dest_port)!=68 || len<240 || ntohl(*(uint32_t*)(payload+4))!=ARKM_X_DHCP_XID) return 0;
    uint32_t cookie=ntohl(*(uint32_t*)(payload+236)); if(cookie!=0x63825363U) return 1;
    uint8_t* o=payload+240; uint16_t left=(uint16_t)(len-240);
    while(left>0){
        uint8_t code=*o++; left--;
        if(code==0) continue;             /* DHCP PAD is one byte, not a TLV. */
        if(code==255) break;
        if(left<1) break;
        uint8_t olen=*o++; left--;
        if(olen>left) break;
        if(code==1&&olen==4)memcpy(&arkm_xnet.netmask,o,4);
        else if(code==3&&olen>=4)memcpy(&arkm_xnet.gateway,o,4);
        else if(code==6&&olen>=4){memcpy(&arkm_xnet.dns_server,o,4);arkm_xnet.dns_ready=1;}
        else if(code==51&&olen==4)arkm_xnet.lease_seconds=ntohl(*(uint32_t*)o);
        o+=olen;left=(uint16_t)(left-olen);
    }
    return 1;
}

uint16_t arkm_xudp_checksum_ipv4(uint32_t src, uint32_t dst, uint8_t proto, const void* data, uint16_t len) {
    uint8_t pseudo[12];
    memcpy(pseudo, &src, 4); memcpy(pseudo+4, &dst, 4);
    pseudo[8]=0; pseudo[9]=proto; pseudo[10]=(uint8_t)(len>>8); pseudo[11]=(uint8_t)len;
    uint32_t sum=0;
    const uint8_t* p=pseudo;
    for(uint32_t i=0;i<12;i+=2) sum += ((uint32_t)p[i]<<8)|p[i+1];
    p=(const uint8_t*)data; uint32_t n=len;
    while(n>=2U){sum += ((uint32_t)p[0]<<8)|p[1]; p+=2; n-=2U;}
    if(n) sum += (uint32_t)p[0]<<8;
    while(sum>>16) sum=(sum&0xFFFFU)+(sum>>16);
    return htons((uint16_t)~sum);
}

int arkm_xnet_udp_hook(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len) {
    arkm_xdns_dbg_udp_rx_seen++;
    arkm_xdns_dbg_last_src_ip=ip->src_ip;
    arkm_xdns_dbg_last_dst_ip=ip->dest_ip;
    arkm_xdns_dbg_last_src_port=ntohs(udp->src_port);
    arkm_xdns_dbg_last_dst_port=ntohs(udp->dest_port);
    if (arkm_x7_net_udp_hook(ip,udp,payload,len)) return 1;
    if(arkm_xdhcp_rx(ip,udp,payload,len)) return 1;
    if(arkm_xdns_rx(ip,udp,payload,len)) return 1;
    return 0;
}

uint16_t arkm_x7_ipv6_checksum_bytes(const uint8_t src[16], const uint8_t dst[16], uint8_t next, const uint8_t* payload, uint32_t len) {
    uint32_t sum = 0;
    sum = arkm_x7_sum16(src,16,sum);
    sum = arkm_x7_sum16(dst,16,sum);
    /* IPv6 pseudo-header: 32-bit upper-layer length, three zero bytes, then next-header. */
    uint8_t l[8] = {(uint8_t)(len>>24),(uint8_t)(len>>16),(uint8_t)(len>>8),(uint8_t)len,0,0,0,next};
    sum = arkm_x7_sum16(l,8,sum);
    uint16_t v = arkm_x7_sum16(payload,len,sum);
    return (uint16_t)~v;
}

int arkm_x7_ns_net_allowed(void) {
    uint64_t cr3=0;__asm__ volatile("mov %%cr3,%0":"=r"(cr3));if(!cr3)cr3=(uint64_t)app_context.cr3;
    int b=arkm_x7_ns_find_binding(cr3);
    return (b<0) ? 1 : !arkm_x7_ns_bindings[b].net_isolated;
}

int arkm_x7_dhcp_send_request(void) {
    if (!arkm_x7_dhcp.have_offer || !arkm_x7_dhcp.have_server) return 0;

    uint8_t pkt[1600];
    memset(pkt, 0, sizeof(pkt));
    ethernet_hdr_t* eth = (ethernet_hdr_t*)pkt;
    ipv4_hdr_t* ip = (ipv4_hdr_t*)(pkt + 14U);
    udp_hdr_t* udp = (udp_hdr_t*)(pkt + 34U);
    uint8_t* d = pkt + 42U;

    memset(eth->dest_mac, 0xFF, 6U);
    memcpy(eth->src_mac, mac_addr, 6U);
    eth->ethertype = htons(0x0800U);
    ip->version_ihl = 0x45U;
    ip->ttl = 64U;
    ip->protocol = 17U;
    ip->src_ip = 0U;
    ip->dest_ip = 0xFFFFFFFFU;
    udp->src_port = htons(68U);
    udp->dest_port = htons(67U);

    d[0] = 1U;
    d[1] = 1U;
    d[2] = 6U;
    *(uint32_t*)(d + 4U) = htonl(arkm_x7_dhcp.xid);
    *(uint16_t*)(d + 10U) = htons(0x8000U);
    memcpy(d + 28U, mac_addr, 6U);
    *(uint32_t*)(d + 236U) = htonl(0x63825363U);

    uint8_t* o = d + 240U;
    *o++ = 53U; *o++ = 1U; *o++ = 3U;
    *o++ = 50U; *o++ = 4U;
    memcpy(o, &arkm_x7_dhcp.offered_ip, 4U); o += 4U;
    *o++ = 54U; *o++ = 4U;
    memcpy(o, &arkm_x7_dhcp.server_ip, 4U); o += 4U;
    *o++ = 55U; *o++ = 3U; *o++ = 1U; *o++ = 3U; *o++ = 6U;
    *o++ = 255U;

    uint16_t used = (uint16_t)(o - d);
    if (used < 300U) {
        memset(d + used, 0, 300U - used);
        used = 300U;
    }
    udp->length = htons((uint16_t)(8U + used));
    ip->total_len = htons((uint16_t)(20U + 8U + used));
    ip->checksum = 0U;
    ip->checksum = arkm_x7_checksum_be(ip, 20U);
    udp->checksum = 0U;

    e1000_send_packet(pkt, (uint16_t)(14U + 20U + 8U + used));
    arkm_x7_dhcp.state = ARKM_X7_DHCP_STATE_REQUEST;
    arkm_x7_dhcp.next_retry_tick = timer_ticks + ARKM_X7_DHCP_RETRY_TICKS;
    return 1;
}

int arkm_x7_net_udp_hook(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len) {
    uint16_t dport=ntohs(udp->dest_port);if(dport!=68||len<240||ntohl(*(uint32_t*)(payload+4))!=arkm_x7_dhcp.xid)return 0;uint8_t msg=0;uint32_t yi=*(uint32_t*)(payload+16);uint32_t server=0;uint16_t off=240,left=(uint16_t)(len-240);if(ntohl(*(uint32_t*)(payload+236))!=0x63825363U)return 1;while(left>=2){uint8_t c=payload[off++];left--;if(c==0)continue;if(c==255)break;if(left<1)break;uint8_t l=payload[off++];left--;if(l>left)break;if(c==53&&l>=1)msg=payload[off];else if(c==54&&l==4)memcpy(&server,payload+off,4);else if(c==1&&l==4)memcpy(&arkm_xnet.netmask,payload+off,4);else if(c==3&&l>=4)memcpy(&arkm_xnet.gateway,payload+off,4);else if(c==6&&l>=4){memcpy(&arkm_xnet.dns_server,payload+off,4);arkm_xnet.dns_ready=1;}else if(c==51&&l==4)arkm_x7_dhcp.lease_seconds=ntohl(*(uint32_t*)(payload+off));off=(uint16_t)(off+l);left=(uint16_t)(left-l);}
    if(msg==2U){arkm_x7_dhcp.offered_ip=yi;arkm_x7_dhcp.server_ip=server?server:ip->src_ip;arkm_x7_dhcp.have_offer=1;arkm_x7_dhcp.have_server=1;arkm_x7_dhcp_send_request();return 1;}
    if(msg==5U){
        uint32_t gw=arkm_xnet.gateway?arkm_xnet.gateway:ARKM_X_GATEWAY_V4;
        uint32_t mask=arkm_xnet.netmask?arkm_xnet.netmask:IP_V4(255,255,255,0);
        if(yi && ((yi&mask)!=(gw&mask)) && arkm_x8_detect_qemu()) {
            /* QEMU user networking uses the 10.0.2.0/24 SLIRP network.
             * Do not replace a working source address with an inconsistent lease. */
            local_kernel_ip=IP_V4(10,0,2,15);
            arkm_xnet.gateway=ARKM_X_GATEWAY_V4;
            arkm_xnet.netmask=IP_V4(255,255,255,0);
            arkm_xnet.dns_server=ARKM_X_DEFAULT_DNS_V4;
        } else if(yi) {
            local_kernel_ip=yi;
        }
        arkm_x7_dhcp.state=ARKM_X7_DHCP_STATE_BOUND;
        arkm_x7_dhcp.lease_tick=timer_ticks;arkm_xnet.dhcp_bound=1;
        arkm_xnet.gateway=arkm_xnet.gateway?arkm_xnet.gateway:ARKM_X_GATEWAY_V4;
        if(!arkm_xnet.dns_server)arkm_xnet.dns_server=ARKM_X_DEFAULT_DNS_V4;
        arkm_xnet.dns_ready=1;return 1;
    }
    if(msg==6U){arkm_x7_dhcp.state=ARKM_X7_DHCP_STATE_IDLE;arkm_x7_dhcp.have_offer=0;arkm_xnet.dhcp_bound=0;return 1;}return 1;
}

void arkm_x7_dhcp_start(void){
    if (arkm_x7_dhcp.active && arkm_x7_dhcp.state != ARKM_X7_DHCP_STATE_IDLE) return;
    arkm_x7_dhcp.active=1;
    arkm_x7_dhcp.xid=arkm_xnet.dhcp_xid?arkm_xnet.dhcp_xid:ARKM_X_DHCP_XID;
    arkm_xnet.dhcp_xid=arkm_x7_dhcp.xid;
    arkm_x7_dhcp.state=ARKM_X7_DHCP_STATE_DISCOVER;
    arkm_x7_dhcp.have_offer=0;
    arkm_x7_dhcp.have_server=0;
    arkm_xdhcp_send_discover();
    arkm_x7_dhcp.next_retry_tick=timer_ticks+ARKM_X7_DHCP_RETRY_TICKS;
}

int arkm_xnet_ensure_dhcp(void) {
    if (!e1000_mmio_base) return 0;
    if (arkm_xnet.dhcp_bound && arkm_x7_dhcp.state == ARKM_X7_DHCP_STATE_BOUND) return 1;

    arkm_x7_dhcp.active = 1;
    arkm_x7_dhcp.state = ARKM_X7_DHCP_STATE_IDLE;
    arkm_x7_dhcp.have_offer = 0;
    arkm_x7_dhcp.have_server = 0;
    arkm_xnet.dhcp_bound = 0;
    arkm_x7_dhcp_start();

    for (uint32_t wait = 0; wait < 160000U &&
         arkm_x7_dhcp.state != ARKM_X7_DHCP_STATE_BOUND; wait++) {
        e1000_poll_rx();
        __asm__ volatile("pause");
    }
    return arkm_xnet.dhcp_bound &&
           arkm_x7_dhcp.state == ARKM_X7_DHCP_STATE_BOUND;
}

uint16_t arkm_x7_ipv6_read_be16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

uint32_t arkm_x7_ipv6_read_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

uint64_t arkm_x7_ipv6_read_be64(const uint8_t* p) {
    uint64_t v = 0U;
    for (uint32_t i = 0U; i < 8U; i++) v = (v << 8) | p[i];
    return v;
}

int arkm_x7_ipv6_is_zero(const uint8_t a[16]) {
    uint8_t v = 0U;
    for (uint32_t i = 0U; i < 16U; i++) v |= a[i];
    return v == 0U;
}

int arkm_x7_ipv6_is_linklocal(const uint8_t a[16]) {
    return a[0] == 0xFEU && (a[1] & 0xC0U) == 0x80U;
}

int arkm_x7_ipv6_is_global_unicast(const uint8_t a[16]) {
    return (a[0] & 0xE0U) == 0x20U; /* 2000::/3 */
}

int arkm_x7_ipv6_is_ula(const uint8_t a[16]) {
    return (a[0] & 0xFEU) == 0xFCU; /* FC00::/7 */
}

int arkm_x7_ipv6_is_legacy_sitelocal(const uint8_t a[16]) {
    /* Compatibility for old QEMU SLIRP configurations using fec0::/10.
     * Site-local addressing is deprecated and is never labeled global. */
    return a[0] == 0xFEU && (a[1] & 0xC0U) == 0xC0U;
}

int arkm_x7_ipv6_address_valid(void) {
    if (!arkm_x7_ipv6.active || !arkm_x7_ipv6.address_ready) return 0;
    if (arkm_x7_ipv6.address_origin != 1U) return 1;
    if (arkm_x7_ipv6.address_valid_lifetime_seconds == 0xFFFFFFFFU) return 1;
    return ((uint32_t)(timer_ticks - arkm_x7_ipv6.address_update_tick) / 100U) <
           arkm_x7_ipv6.address_valid_lifetime_seconds;
}

int arkm_x7_ipv6_router_valid(void) {
    if (!arkm_x7_ipv6.active || !arkm_x7_ipv6.router_ready ||
        arkm_x7_ipv6.router_lifetime_seconds == 0U) return 0;
    return ((uint32_t)(timer_ticks - arkm_x7_ipv6.router_update_tick) / 100U) <
           arkm_x7_ipv6.router_lifetime_seconds;
}

void arkm_x7_ipv6_make_linklocal(void) {
    memset(&arkm_x7_ipv6, 0, sizeof(arkm_x7_ipv6));
    arkm_x7_ipv6.active = arkm_xnet.enabled;
    arkm_x7_ipv6.link_ready = arkm_xnet.enabled;
    if (!arkm_x7_ipv6.active) return;
    arkm_x7_ipv6.link_local[0] = 0xFEU;
    arkm_x7_ipv6.link_local[1] = 0x80U;
    arkm_x7_ipv6.link_local[8] = (uint8_t)(mac_addr[0] ^ 0x02U);
    arkm_x7_ipv6.link_local[9] = mac_addr[1];
    arkm_x7_ipv6.link_local[10] = mac_addr[2];
    arkm_x7_ipv6.link_local[11] = 0xFFU;
    arkm_x7_ipv6.link_local[12] = 0xFEU;
    arkm_x7_ipv6.link_local[13] = mac_addr[3];
    arkm_x7_ipv6.link_local[14] = mac_addr[4];
    arkm_x7_ipv6.link_local[15] = mac_addr[5];
}

int arkm_x7_ipv6_tx_from(const uint8_t* srcip, const uint8_t* dstip,
                                const uint8_t* dmac, uint8_t next,
                                const uint8_t* payload, uint16_t plen) {
    uint8_t pkt[1600];
    if (!srcip || !dstip || !dmac || !payload ||
        (uint32_t)plen + 54U > sizeof(pkt)) return 0;
    ethernet_hdr_t* eth = (ethernet_hdr_t*)pkt;
    struct arkm_x_ipv6* ip = (struct arkm_x_ipv6*)(pkt + 14U);
    memcpy(eth->dest_mac, dmac, 6U);
    memcpy(eth->src_mac, mac_addr, 6U);
    eth->ethertype = htons(ARKM_X_IPV6_TYPE);
    memset(ip, 0, 40U);
    ip->vtcfl = htonl(6U << 28);
    ip->payload_len = htons(plen);
    ip->next = next;
    /* RFC 4861 requires Hop Limit 255 for Router/Neighbor Discovery.
     * QEMU SLIRP ignores Router Solicitations with a different Hop Limit,
     * and peers may similarly discard our DAD/NS/NA messages. Ordinary
     * ICMPv6 echo traffic keeps the normal forwarding Hop Limit of 64. */
    ip->hop = (next == ARKM_XNET6_NEXT_ICMPV6 && plen >= 1U &&
               payload[0] >= 133U && payload[0] <= 137U) ? 255U : 64U;
    memcpy(&ip->src_hi, srcip, 16U);
    memcpy(&ip->dst_hi, dstip, 16U);
    memcpy(pkt + 54U, payload, plen);
    e1000_send_packet(pkt, (uint16_t)(14U + 40U + plen));
    return 1;
}

int arkm_x7_ipv6_tx(uint8_t* dstip, const uint8_t* dmac,
                           uint8_t next, const uint8_t* payload, uint16_t plen) {
    return arkm_x7_ipv6_tx_from(arkm_x7_ipv6.link_local, dstip, dmac,
                                next, payload, plen);
}

void arkm_x7_ipv6_rs(void) {
    if (!arkm_x7_ipv6.active || !e1000_mmio_base) return;
    /* Router Solicitation is exactly eight bytes when no SLLAO option is
     * present. The previous 16-byte packet contained a bogus zero-length
     * option, which caused standards-compliant routers to discard it. */
    static const uint8_t dst[16] = {0xFFU,0x02U,0,0,0,0,0,0,0,0,0,0,0,0,0,2};
    static const uint8_t mac[6] = {0x33U,0x33U,0,0,0,2};
    uint8_t icmp[8];
    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 133U;
    uint16_t c = arkm_x7_ipv6_checksum_bytes(arkm_x7_ipv6.link_local, dst,
                                              ARKM_XNET6_NEXT_ICMPV6,
                                              icmp, sizeof(icmp));
    icmp[2] = (uint8_t)(c >> 8);
    icmp[3] = (uint8_t)c;
    (void)arkm_x7_ipv6_tx((uint8_t*)dst, mac, ARKM_XNET6_NEXT_ICMPV6,
                          icmp, (uint16_t)sizeof(icmp));
    if (arkm_x7_ipv6.rs_attempts < 3U) arkm_x7_ipv6.rs_attempts++;
    arkm_x7_ipv6.rs_last_tick = timer_ticks;
}

int arkm_x7_ipv6_target(const uint8_t* a, const uint8_t* b) {
    return a && b && memcmp(a, b, 16U) == 0;
}

int arkm_x7_ipv6_has_global(void) {
    return arkm_x7_ipv6_address_valid() &&
           arkm_x7_ipv6.prefix_len == 64U &&
           arkm_x7_ipv6_is_global_unicast(arkm_x7_ipv6.global);
}

const char* arkm_x7_ipv6_mode_name(void) {
    if (!arkm_x7_ipv6.active) return "OFFLINE";
    if (arkm_x7_ipv6_has_global())
        return arkm_x7_ipv6_router_valid() ? "GLOBAL SLAAC + ROUTER" :
                                             "GLOBAL ADDRESS / NO ROUTER";
    if (arkm_x7_ipv6_address_valid() && arkm_x7_ipv6_is_ula(arkm_x7_ipv6.global))
        return "ULA ADDRESS / NOT GLOBAL";
    if (arkm_x7_ipv6_address_valid() && arkm_x7_ipv6_is_legacy_sitelocal(arkm_x7_ipv6.global))
        return arkm_x7_ipv6_router_valid() ? "LEGACY SITE-LOCAL + ROUTER" :
                                             "LEGACY SITE-LOCAL / NO ROUTER";
    if (arkm_x7_ipv6_router_valid()) return "ROUTER FOUND / NO GUA PREFIX";
    if (arkm_x7_ipv6.link_ready) return "LINK-LOCAL ONLY";
    return "WAITING FOR LINK";
}

void arkm_x7_ipv6_send_dad_ns(void) {
    uint8_t src[16] = {0};
    uint8_t dst[16] = {0};
    uint8_t dmac[6] = {0x33U,0x33U,0xFFU,0,0,0};
    uint8_t ns[24];
    if (!arkm_x7_ipv6.dad_pending) return;
    dst[0] = 0xFFU; dst[1] = 0x02U; dst[11] = 0x01U; dst[12] = 0xFFU;
    dst[13] = arkm_x7_ipv6.global[13];
    dst[14] = arkm_x7_ipv6.global[14];
    dst[15] = arkm_x7_ipv6.global[15];
    dmac[3] = dst[13]; dmac[4] = dst[14]; dmac[5] = dst[15];
    memset(ns, 0, sizeof(ns));
    ns[0] = 135U;
    memcpy(ns + 8U, arkm_x7_ipv6.global, 16U);
    uint16_t c = arkm_x7_ipv6_checksum_bytes(src, dst,
                                              ARKM_XNET6_NEXT_ICMPV6,
                                              ns, sizeof(ns));
    ns[2] = (uint8_t)(c >> 8); ns[3] = (uint8_t)c;
    (void)arkm_x7_ipv6_tx_from(src, dst, dmac, ARKM_XNET6_NEXT_ICMPV6,
                               ns, (uint16_t)sizeof(ns));
}

void arkm_x7_ipv6_maintain(void) {
    if (!arkm_x7_ipv6.active) return;
    if (arkm_x7_ipv6.router_ready && !arkm_x7_ipv6_router_valid()) {
        arkm_x7_ipv6.router_ready = 0U;
        arkm_x7_ipv6.nd_ready = 0U;
        arkm_x7_ipv6.router_lifetime_seconds = 0U;
        memset(arkm_x7_ipv6.gateway, 0, sizeof(arkm_x7_ipv6.gateway));
        memset(arkm_x7_ipv6.router_mac, 0, sizeof(arkm_x7_ipv6.router_mac));
    }
    if (arkm_x7_ipv6.address_ready && arkm_x7_ipv6.address_origin == 1U &&
        !arkm_x7_ipv6_address_valid()) {
        arkm_x7_ipv6.address_ready = 0U;
        arkm_x7_ipv6.nd_ready = 0U;
        arkm_x7_ipv6.prefix_len = 0U;
        memset(arkm_x7_ipv6.global, 0, sizeof(arkm_x7_ipv6.global));
    }
    if (arkm_x7_ipv6.dad_pending &&
        (int32_t)(timer_ticks - arkm_x7_ipv6.dad_deadline_tick) >= 0) {
        arkm_x7_ipv6.dad_pending = 0U;
        if (!arkm_x7_ipv6.dad_conflict) {
            arkm_x7_ipv6.address_ready = 1U;
            arkm_x7_ipv6.nd_ready =
                (uint8_t)arkm_x7_ipv6_mac_is_valid(arkm_x7_ipv6.router_mac);
            qemu_serial_write("[ARKM IPv6] SLAAC address passed DAD\n");
        }
    }
}

int arkm_x7_ipv6_prefix_usable(const uint8_t prefix[16]) {
    return arkm_x7_ipv6_is_global_unicast(prefix) ||
           arkm_x7_ipv6_is_ula(prefix) ||
           arkm_x7_ipv6_is_legacy_sitelocal(prefix);
}

void arkm_x7_ipv6_slaac_prefix(const uint8_t* option) {
    uint8_t prefix_len = option[2];
    uint8_t flags = option[3];
    uint32_t valid_lifetime = arkm_x7_ipv6_read_be32(option + 4U);
    uint32_t preferred_lifetime = arkm_x7_ipv6_read_be32(option + 8U);
    const uint8_t* prefix = option + 16U;
    if (prefix_len != 64U || !(flags & 0x40U) ||
        !arkm_x7_ipv6_prefix_usable(prefix) ||
        preferred_lifetime > valid_lifetime) return;

    if (valid_lifetime == 0U) {
        if (arkm_x7_ipv6.address_origin == 1U &&
            memcmp(arkm_x7_ipv6.global, prefix, 8U) == 0) {
            arkm_x7_ipv6.address_ready = 0U;
            arkm_x7_ipv6.dad_pending = 0U;
            arkm_x7_ipv6.nd_ready = 0U;
            arkm_x7_ipv6.address_origin = 0U;
            arkm_x7_ipv6.prefix_len = 0U;
            memset(arkm_x7_ipv6.global, 0, sizeof(arkm_x7_ipv6.global));
        }
        return;
    }

    uint8_t candidate[16];
    memcpy(candidate, prefix, 8U);
    memcpy(candidate + 8U, arkm_x7_ipv6.link_local + 8U, 8U);
    if (arkm_x7_ipv6.address_origin == 1U &&
        memcmp(arkm_x7_ipv6.global, candidate, sizeof(candidate)) == 0 &&
        (arkm_x7_ipv6.address_ready || arkm_x7_ipv6.dad_pending)) {
        arkm_x7_ipv6.address_valid_lifetime_seconds = valid_lifetime;
        arkm_x7_ipv6.address_preferred_lifetime_seconds = preferred_lifetime;
        arkm_x7_ipv6.address_update_tick = timer_ticks;
        return;
    }

    memcpy(arkm_x7_ipv6.global, candidate, sizeof(candidate));
    arkm_x7_ipv6.prefix_len = prefix_len;
    arkm_x7_ipv6.address_origin = 1U;
    arkm_x7_ipv6.address_ready = 0U;
    arkm_x7_ipv6.nd_ready = 0U;
    arkm_x7_ipv6.dad_conflict = 0U;
    arkm_x7_ipv6.dad_pending = 1U;
    arkm_x7_ipv6.dad_deadline_tick = timer_ticks + 100U;
    arkm_x7_ipv6.address_valid_lifetime_seconds = valid_lifetime;
    arkm_x7_ipv6.address_preferred_lifetime_seconds = preferred_lifetime;
    arkm_x7_ipv6.address_update_tick = timer_ticks;
    arkm_x7_ipv6_send_dad_ns();
}

int arkm_x7_ipv6_mac_is_valid(const uint8_t mac[6]) {
    if (!mac) return 0;
    uint8_t any = 0U;
    uint8_t all_ones = 0xFFU;
    for (uint32_t i = 0U; i < 6U; ++i) {
        any |= mac[i];
        all_ones &= mac[i];
    }
    return any != 0U && all_ones != 0xFFU && (mac[0] & 1U) == 0U;
}

uint64_t arkm_x7_ipv6_mac_pack(const uint8_t mac[6]) {
    if (!mac) return 0ULL;
    return ((uint64_t)mac[0] << 40) |
           ((uint64_t)mac[1] << 32) |
           ((uint64_t)mac[2] << 24) |
           ((uint64_t)mac[3] << 16) |
           ((uint64_t)mac[4] << 8) |
           (uint64_t)mac[5];
}

int arkm_x7_ipv6_select_source_for_destination(
    const uint8_t dst[16], uint8_t src[16]) {
    if (!dst || !src || !arkm_x7_ipv6.active) return 0;
    if (arkm_x7_ipv6_is_linklocal(dst)) {
        if (arkm_x7_ipv6_is_zero(arkm_x7_ipv6.link_local)) return 0;
        memcpy(src, arkm_x7_ipv6.link_local, 16U);
        return 1;
    }
    if (arkm_x7_ipv6_is_global_unicast(dst)) {
        if (arkm_x7_ipv6_address_valid() &&
            arkm_x7_ipv6_is_global_unicast(arkm_x7_ipv6.global)) {
            memcpy(src, arkm_x7_ipv6.global, 16U);
            return 1;
        }
        return 0;
    }
    if (arkm_x7_ipv6_is_ula(dst) || arkm_x7_ipv6_is_legacy_sitelocal(dst)) {
        if (arkm_x7_ipv6_address_valid() &&
            (arkm_x7_ipv6_is_global_unicast(arkm_x7_ipv6.global) ||
             arkm_x7_ipv6_is_ula(arkm_x7_ipv6.global) ||
             arkm_x7_ipv6_is_legacy_sitelocal(arkm_x7_ipv6.global))) {
            memcpy(src, arkm_x7_ipv6.global, 16U);
            return 1;
        }
        return 0;
    }
    if (!arkm_x7_ipv6_is_zero(arkm_x7_ipv6.link_local)) {
        memcpy(src, arkm_x7_ipv6.link_local, 16U);
        return 1;
    }
    return 0;
}

void arkm_x7_ipv6_send_mld_report_for(const uint8_t address[16]) {
    if (!address || !e1000_mmio_base ||
        arkm_x7_ipv6_is_zero(arkm_x7_ipv6.link_local)) return;

    uint8_t packet[14U + 40U + 8U + 24U];
    memset(packet, 0, sizeof(packet));
    ethernet_hdr_t *eth = (ethernet_hdr_t *)packet;
    struct arkm_x_ipv6 *ip = (struct arkm_x_ipv6 *)(packet + 14U);
    uint8_t group[16] = {
        0xFFU,0x02U,0,0,0,0,0,0,0,0,0,1U,0xFFU,0,0,0
    };
    memcpy(group + 13U, address + 13U, 3U);

    eth->dest_mac[0] = 0x33U;
    eth->dest_mac[1] = 0x33U;
    memcpy(eth->dest_mac + 2U, group + 12U, 4U);
    memcpy(eth->src_mac, mac_addr, 6U);
    eth->ethertype = htons(ARKM_X_IPV6_TYPE);

    ip->vtcfl = htonl(6U << 28);
    ip->payload_len = htons(32U);
    ip->next = 0U; /* Hop-by-Hop Options */
    ip->hop = 1U;
    memcpy(&ip->src_hi, arkm_x7_ipv6.link_local, 16U);
    memcpy(&ip->dst_hi, group, 16U);

    uint8_t *hbh = packet + 54U;
    hbh[0] = ARKM_XNET6_NEXT_ICMPV6;
    hbh[1] = 0U;
    hbh[2] = 5U; hbh[3] = 2U; hbh[4] = 0U; hbh[5] = 0U; /* Router Alert */
    hbh[6] = 1U; hbh[7] = 0U; /* PadN */

    uint8_t *mld = hbh + 8U;
    mld[0] = 131U; /* MLDv1 Multicast Listener Report */
    memcpy(mld + 8U, group, 16U);
    uint16_t checksum = arkm_x7_ipv6_checksum_bytes(
        arkm_x7_ipv6.link_local, group, ARKM_XNET6_NEXT_ICMPV6, mld, 24U);
    mld[2] = (uint8_t)(checksum >> 8);
    mld[3] = (uint8_t)checksum;
    e1000_send_packet(packet, (uint16_t)sizeof(packet));
}

int arkm_x7_ipv6_send_neighbor_solicitation(const uint8_t target[16]) {
    if (!target || !e1000_mmio_base ||
        !arkm_x7_ipv6_is_linklocal(target) ||
        arkm_x7_ipv6_is_zero(arkm_x7_ipv6.link_local)) return 0;

    uint8_t dst[16] = {
        0xFFU,0x02U,0,0,0,0,0,0,0,0,0,1U,0xFFU,0,0,0
    };
    memcpy(dst + 13U, target + 13U, 3U);
    uint8_t dmac[6] = {0x33U,0x33U,0xFFU,0,0,0};
    memcpy(dmac + 3U, target + 13U, 3U);

    uint8_t ns[32];
    memset(ns, 0, sizeof(ns));
    ns[0] = 135U;
    memcpy(ns + 8U, target, 16U);
    ns[24] = 1U; ns[25] = 1U;
    memcpy(ns + 26U, mac_addr, 6U);
    uint16_t checksum = arkm_x7_ipv6_checksum_bytes(
        arkm_x7_ipv6.link_local, dst, ARKM_XNET6_NEXT_ICMPV6, ns, sizeof(ns));
    ns[2] = (uint8_t)(checksum >> 8);
    ns[3] = (uint8_t)checksum;
    return arkm_x7_ipv6_tx_from(arkm_x7_ipv6.link_local, dst, dmac,
                                ARKM_XNET6_NEXT_ICMPV6, ns, (uint16_t)sizeof(ns));
}

int arkm_x7_ipv6_ensure_router_neighbor(void) {
    if (!arkm_x7_ipv6_router_valid() || !e1000_mmio_base) return 0;
    if (arkm_x7_ipv6_mac_is_valid(arkm_x7_ipv6.router_mac)) {
        arkm_x7_ipv6.nd_ready = 1U;
        return 1;
    }

    arkm_x7_ipv6.nd_ready = 0U;
    for (uint32_t attempt = 0U; attempt < 3U; ++attempt) {
        arkm_x7_ipv6_send_mld_report_for(arkm_x7_ipv6.link_local);
        if (arkm_x7_ipv6_address_valid())
            arkm_x7_ipv6_send_mld_report_for(arkm_x7_ipv6.global);
        (void)arkm_x7_ipv6_send_neighbor_solicitation(arkm_x7_ipv6.gateway);
        arkm_x7_ipv6_rs();

        uint32_t start_tick = timer_ticks;
        uint32_t spins = 250000U;
        while (spins-- && !arkm_x7_ipv6_mac_is_valid(arkm_x7_ipv6.router_mac) &&
               (uint32_t)(timer_ticks - start_tick) < 40U) {
            e1000_poll_rx();
            __asm__ volatile("pause");
        }
        if (arkm_x7_ipv6_mac_is_valid(arkm_x7_ipv6.router_mac)) {
            arkm_x7_ipv6.nd_ready = 1U;
            return 1;
        }
    }
    return 0;
}

int arkm_x7_ipv6_copy_lladdr_option(const uint8_t* icmp,
                                           uint16_t plen,
                                           uint32_t option_offset,
                                           uint8_t wanted_type,
                                           uint8_t out_mac[6]) {
    if (!icmp || !out_mac || option_offset > (uint32_t)plen) return 0;
    uint32_t off = option_offset;
    while (off <= (uint32_t)plen && (uint32_t)plen - off >= 2U) {
        uint8_t units = icmp[off + 1U];
        if (units == 0U) return 0;
        uint32_t opt_len = (uint32_t)units * 8U;
        if (opt_len > (uint32_t)plen - off) return 0;
        if (icmp[off] == wanted_type) {
            if (opt_len != 8U) return 0;
            uint8_t candidate[6];
            for (uint32_t i = 0U; i < 6U; ++i)
                candidate[i] = (uint8_t)icmp[off + 2U + i];
            if (!arkm_x7_ipv6_mac_is_valid(candidate)) return 0;
            memcpy(out_mac, candidate, sizeof(candidate));
            return 1;
        }
        off += opt_len;
    }
    return 0;
}

int arkm_x7_ipv6_dns_ingress(const uint8_t src[16], const uint8_t dst[16],
                                    const uint8_t* udp, uint16_t plen) {
    if (!src || !dst || !udp || plen < 8U || !arkm_x7_ipv6_dns_waiting) return 0;
    uint16_t sport = (uint16_t)(((uint16_t)udp[0] << 8) | udp[1]);
    uint16_t dport = (uint16_t)(((uint16_t)udp[2] << 8) | udp[3]);
    uint16_t ulen = (uint16_t)(((uint16_t)udp[4] << 8) | udp[5]);
    uint16_t ucheck = (uint16_t)(((uint16_t)udp[6] << 8) | udp[7]);
    if (sport != ARKM_XNET6_DNS_PORT || dport != ARKM_XNET6_DNS_CLIENT_PORT ||
        ulen < 8U || ulen > plen || ulen != plen || ucheck == 0U ||
        !arkm_x7_ipv6_target(src, arkm_x7_ipv6_dns_target) ||
        !arkm_x7_ipv6_target(dst, arkm_x7_ipv6.global) ||
        arkm_x7_ipv6_checksum_bytes(src, dst, ARKM_XNET6_NEXT_UDP, udp, ulen) != 0U) {
        arkm_x7_ipv6_dns_bad_count++;
        return 0;
    }

    const uint8_t* dns = udp + 8U;
    uint16_t dns_len = (uint16_t)(ulen - 8U);
    if (dns_len < 12U ||
        dns[0] != (uint8_t)(arkm_x7_ipv6_dns_query_id >> 8) ||
        dns[1] != (uint8_t)arkm_x7_ipv6_dns_query_id) {
        arkm_x7_ipv6_dns_bad_count++;
        return 0;
    }
    uint16_t flags = (uint16_t)(((uint16_t)dns[2] << 8) | dns[3]);
    if (!(flags & 0x8000U)) {
        arkm_x7_ipv6_dns_bad_count++;
        return 0;
    }

    /* A correctly checksummed matching DNS response proves that UDP/IPv6
     * traversed the guest NIC, passt, the host route, and the return path.
     * Record DNS RCODE separately via the console; a valid NXDOMAIN still
     * proves transport connectivity even when it is not a successful lookup. */
    arkm_x7_ipv6_dns_rx_count++;
    arkm_x7_ipv6_dns_received = 1U;
    return 1;
}

int arkm_x7_net6_ingress(uint8_t* raw, uint16_t len) {
    if (!raw || len < 14U + 40U + 8U || !arkm_x7_ipv6.active) return 0;
    struct arkm_x_eth_ipv6* e = (struct arkm_x_eth_ipv6*)raw;
    struct arkm_x_ipv6* ip = (struct arkm_x_ipv6*)(raw + 14U);
    if ((ntohl(ip->vtcfl) >> 28) != 6U) return 0;
    uint16_t plen = ntohs(ip->payload_len);
    if ((uint32_t)plen + 54U > len || plen < 8U) return 0;
    uint8_t* transport = (uint8_t*)ip + 40U;
    uint8_t src[16], dst[16];
    memcpy(src, &ip->src_hi, sizeof(src));
    memcpy(dst, &ip->dst_hi, sizeof(dst));

    if (ip->next == ARKM_XNET6_NEXT_UDP)
        return arkm_x7_ipv6_dns_ingress(src, dst, transport, plen);
    if (ip->next != ARKM_XNET6_NEXT_ICMPV6) return 0;
    uint8_t* icmp = transport;
    uint8_t type = icmp[0];

    if (type == 134U) { /* Router Advertisement */
        if (plen < 16U || icmp[1] != 0U || ip->hop != 255U ||
            !arkm_x7_ipv6_is_linklocal(src) ||
            arkm_x7_ipv6_checksum_bytes(src, dst, ARKM_XNET6_NEXT_ICMPV6,
                                         icmp, plen) != 0U) {
            arkm_x7_ipv6.ra_rejected++;
            return 0;
        }
        arkm_x7_ipv6.ra_received++;
        arkm_x7_ipv6.rs_attempts = 0U;
        memcpy(arkm_x7_ipv6_diag_last_ra_source, src, 16U);
        memcpy(arkm_x7_ipv6_diag_last_ra_eth_src, e->src, 6U);
        memset(arkm_x7_ipv6_diag_last_ra_sllao, 0, 6U);
        memset(arkm_x7_ipv6_diag_last_ra_prefix, 0, 16U);
        arkm_x7_ipv6_diag_last_ra_prefix_len = 0U;
        arkm_x7_ipv6_diag_last_ra_sllao_valid =
            (uint8_t)arkm_x7_ipv6_copy_lladdr_option(
                icmp, plen, 16U, 1U, arkm_x7_ipv6_diag_last_ra_sllao);

        /* Record the Ethernet source observed on the valid RA as fallback.
         * Only a fully valid 8-byte SLLAO may override it. */
        uint8_t ra_router_mac[6] = {0};
        if (arkm_x7_ipv6_mac_is_valid(e->src)) {
            for (uint32_t i = 0U; i < 6U; ++i)
                ra_router_mac[i] = (uint8_t)e->src[i];
        }
        if (arkm_x7_ipv6_diag_last_ra_sllao_valid)
            memcpy(ra_router_mac, arkm_x7_ipv6_diag_last_ra_sllao, 6U);

        uint16_t router_lifetime = arkm_x7_ipv6_read_be16(icmp + 6U);
        if (router_lifetime != 0U) {
            memcpy(arkm_x7_ipv6.gateway, src, 16U);
            memcpy(arkm_x7_ipv6.router_mac, ra_router_mac, 6U);
            arkm_x7_ipv6.router_ready = 1U;
            arkm_x7_ipv6.nd_ready =
                (uint8_t)arkm_x7_ipv6_mac_is_valid(arkm_x7_ipv6.router_mac);
            arkm_x7_ipv6.router_lifetime_seconds = router_lifetime;
            arkm_x7_ipv6.router_update_tick = timer_ticks;
        } else if (arkm_x7_ipv6.router_ready &&
                   arkm_x7_ipv6_target(arkm_x7_ipv6.gateway, src)) {
            arkm_x7_ipv6.router_ready = 0U;
            arkm_x7_ipv6.nd_ready = 0U;
            arkm_x7_ipv6.router_lifetime_seconds = 0U;
            memset(arkm_x7_ipv6.gateway, 0, sizeof(arkm_x7_ipv6.gateway));
            memset(arkm_x7_ipv6.router_mac, 0, sizeof(arkm_x7_ipv6.router_mac));
        }

        uint32_t off = 16U;
        while (off + 2U <= (uint32_t)plen) {
            uint8_t option_type = icmp[off];
            uint8_t option_len_units = icmp[off + 1U];
            if (option_len_units == 0U) { arkm_x7_ipv6.ra_rejected++; break; }
            uint32_t option_len = (uint32_t)option_len_units * 8U;
            if (off + option_len > (uint32_t)plen) { arkm_x7_ipv6.ra_rejected++; break; }
            if (option_type == 3U && option_len >= 32U) {
                arkm_x7_ipv6_diag_last_ra_prefix_len = icmp[off + 2U];
                memcpy(arkm_x7_ipv6_diag_last_ra_prefix, icmp + off + 16U, 16U);
                arkm_x7_ipv6_slaac_prefix(icmp + off);
            }
            off += option_len;
        }
        return 1;
    }

    /* All NDP messages require hop-limit 255, code zero, and a valid
     * ICMPv6 checksum. This prevents malformed/off-link messages from
     * changing SLAAC or neighbor state. */
    if (type == 133U || type == 134U || type == 135U || type == 136U || type == 137U) {
        if (ip->hop != 255U || icmp[1] != 0U ||
            arkm_x7_ipv6_checksum_bytes(src, dst, ARKM_XNET6_NEXT_ICMPV6,
                                         icmp, plen) != 0U) {
            arkm_x7_ipv6.nd_errors++;
            return 0;
        }
    }

    if (type == 135U && plen >= 24U) { /* Neighbor Solicitation */
        const uint8_t* target = icmp + 8U;
        int source_unspecified = arkm_x7_ipv6_is_zero(src);
        if (arkm_x7_ipv6.dad_pending && arkm_x7_ipv6_target(target, arkm_x7_ipv6.global)) {
            arkm_x7_ipv6.dad_pending = 0U;
            arkm_x7_ipv6.dad_conflict = 1U;
            arkm_x7_ipv6.address_ready = 0U;
            arkm_x7_ipv6.dad_conflicts++;
            return 1;
        }
        if (source_unspecified && arkm_x7_ipv6.address_origin == 1U &&
            arkm_x7_ipv6.address_ready && arkm_x7_ipv6_target(target, arkm_x7_ipv6.global)) {
            /* Duplicate Address Detection probe for an address already owned. */
            arkm_x7_ipv6.address_ready = 0U;
            arkm_x7_ipv6.dad_conflicts++;
            return 1;
        }
        if (!arkm_x7_ipv6_target(target, arkm_x7_ipv6.link_local) &&
            !(arkm_x7_ipv6_address_valid() && arkm_x7_ipv6_target(target, arkm_x7_ipv6.global)))
            return 0;
        if (source_unspecified) return 1;

        uint8_t out_dst[16], out_mac[6], out[32];
        memcpy(out_dst, src, 16U);
        /* Prefer a valid SLLAO; otherwise use this packet's L2 source. */
        if (!arkm_x7_ipv6_copy_lladdr_option(icmp, plen, 24U, 1U, out_mac)) {
            if (!arkm_x7_ipv6_mac_is_valid(e->src)) return 0;
            for (uint32_t i = 0U; i < 6U; ++i) out_mac[i] = (uint8_t)e->src[i];
        }
        memset(out, 0, sizeof(out));
        out[0] = 136U;
        out[4] = 0x60U; /* Solicited + Override */
        memcpy(out + 8U, target, 16U);
        out[24] = 2U; out[25] = 1U;
        memcpy(out + 26U, mac_addr, 6U);
        uint16_t c = arkm_x7_ipv6_checksum_bytes(target, out_dst,
                                                  ARKM_XNET6_NEXT_ICMPV6,
                                                  out, sizeof(out));
        out[2] = (uint8_t)(c >> 8); out[3] = (uint8_t)c;
        (void)arkm_x7_ipv6_tx_from(target, out_dst, out_mac,
                                   ARKM_XNET6_NEXT_ICMPV6, out, (uint16_t)sizeof(out));
        return 1;
    }

    if (type == 136U && plen >= 24U) { /* Neighbor Advertisement */
        const uint8_t* target = icmp + 8U;
        if (arkm_x7_ipv6.dad_pending && arkm_x7_ipv6_target(target, arkm_x7_ipv6.global)) {
            arkm_x7_ipv6.dad_pending = 0U;
            arkm_x7_ipv6.dad_conflict = 1U;
            arkm_x7_ipv6.address_ready = 0U;
            arkm_x7_ipv6.dad_conflicts++;
            return 1;
        }
        if (arkm_x7_ipv6.router_ready && arkm_x7_ipv6_target(target, arkm_x7_ipv6.gateway)) {
            uint8_t target_mac[6];
            if (arkm_x7_ipv6_copy_lladdr_option(icmp, plen, 24U, 2U, target_mac)) {
                memcpy(arkm_x7_ipv6.router_mac, target_mac, 6U);
            } else if (!arkm_x7_ipv6_mac_is_valid(arkm_x7_ipv6.router_mac) &&
                       arkm_x7_ipv6_mac_is_valid(e->src)) {
                for (uint32_t i = 0U; i < 6U; ++i)
                    arkm_x7_ipv6.router_mac[i] = (uint8_t)e->src[i];
            }
            arkm_x7_ipv6.nd_ready =
                (uint8_t)arkm_x7_ipv6_mac_is_valid(arkm_x7_ipv6.router_mac);
            return arkm_x7_ipv6.nd_ready ? 1 : 0;
        }
        return 0;
    }

    if (type == 129U && plen >= 8U && icmp[1] == 0U &&
        arkm_x7_ipv6_ping_waiting &&
        arkm_x7_ipv6_checksum_bytes(src, dst, ARKM_XNET6_NEXT_ICMPV6,
                                     icmp, plen) == 0U &&
        arkm_x7_ipv6_target(src, arkm_x7_ipv6_diag_last_ping_destination) &&
        arkm_x7_ipv6_target(dst, arkm_x7_ipv6_diag_last_ping_source) &&
        icmp[4] == (uint8_t)(arkm_x7_ipv6_ping_identifier >> 8) &&
        icmp[5] == (uint8_t)arkm_x7_ipv6_ping_identifier &&
        icmp[6] == (uint8_t)(arkm_x7_ipv6_ping_sequence >> 8) &&
        icmp[7] == (uint8_t)arkm_x7_ipv6_ping_sequence) {
        arkm_x7_ipv6_ping_received = 1U;
        return 1;
    }

    if (type == 128U && plen >= 8U && icmp[1] == 0U &&
        arkm_x7_ipv6_checksum_bytes(src, dst, ARKM_XNET6_NEXT_ICMPV6,
                                     icmp, plen) == 0U &&
        (arkm_x7_ipv6_target(dst, arkm_x7_ipv6.link_local) ||
         (arkm_x7_ipv6_address_valid() && arkm_x7_ipv6_target(dst, arkm_x7_ipv6.global)))) {
        uint8_t out[1536];
        if (plen > sizeof(out)) return 1;
        memcpy(out, icmp, plen);
        out[0] = 129U; out[2] = 0U; out[3] = 0U;
        uint16_t c = arkm_x7_ipv6_checksum_bytes(dst, src,
                                                  ARKM_XNET6_NEXT_ICMPV6,
                                                  out, plen);
        out[2] = (uint8_t)(c >> 8); out[3] = (uint8_t)c;
        (void)arkm_x7_ipv6_tx_from(dst, src, e->src,
                                   ARKM_XNET6_NEXT_ICMPV6, out, plen);
        return 1;
    }
    return 0;
}

int arkm_x7_ipv6_ping_once(const uint8_t target[16],
                                      const uint8_t dmac[6],
                                      uint32_t timeout_ticks) {
    uint8_t source[16];
    uint8_t icmp[24];
    if (!target || !dmac ||
        !arkm_x7_ipv6_select_source_for_destination(target, source) ||
        !arkm_x7_ipv6_mac_is_valid(dmac)) return -1;

    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 128U;
    icmp[4] = (uint8_t)(arkm_x7_ipv6_ping_identifier >> 8);
    icmp[5] = (uint8_t)arkm_x7_ipv6_ping_identifier;
    ++arkm_x7_ipv6_ping_sequence;
    icmp[6] = (uint8_t)(arkm_x7_ipv6_ping_sequence >> 8);
    icmp[7] = (uint8_t)arkm_x7_ipv6_ping_sequence;
    memcpy(icmp + 8U, "ARKM6NET", 8U);
    uint16_t checksum = arkm_x7_ipv6_checksum_bytes(
        source, target, ARKM_XNET6_NEXT_ICMPV6, icmp, sizeof(icmp));
    icmp[2] = (uint8_t)(checksum >> 8);
    icmp[3] = (uint8_t)checksum;

    memcpy(arkm_x7_ipv6_diag_last_ping_source, source, 16U);
    memcpy(arkm_x7_ipv6_diag_last_ping_destination, target, 16U);
    memcpy(arkm_x7_ipv6_diag_last_ping_dmac, dmac, 6U);
    arkm_x7_ipv6_ping_received = 0U;
    arkm_x7_ipv6_ping_waiting = 1U;
    if (!arkm_x7_ipv6_tx_from(source, target, dmac, ARKM_XNET6_NEXT_ICMPV6,
                              icmp, (uint16_t)sizeof(icmp))) {
        arkm_x7_ipv6_ping_waiting = 0U;
        return 0;
    }

    uint32_t start_tick = timer_ticks;
    uint32_t budget = 1200000U;
    while (budget-- && !arkm_x7_ipv6_ping_received &&
           (uint32_t)(timer_ticks - start_tick) < timeout_ticks) {
        e1000_poll_rx();
        __asm__ volatile("pause");
    }
    arkm_x7_ipv6_ping_waiting = 0U;
    return arkm_x7_ipv6_ping_received ? 1 : 0;
}

int arkm_x7_ipv6_ping_public_test(void) {
    /* Probe the link-local default router first, then a global endpoint.
     * Router reachability alone does not prove that upstream IPv6 works. */
    if (!arkm_x7_ipv6_router_valid() || !e1000_mmio_base) return -1;
    if (!arkm_x7_ipv6_ensure_router_neighbor()) return -1;

    int router_reply = arkm_x7_ipv6_ping_once(
        arkm_x7_ipv6.gateway, arkm_x7_ipv6.router_mac, 100U);
    if (arkm_x7_ipv6_address_valid() &&
        (arkm_x7_ipv6_is_global_unicast(arkm_x7_ipv6.global) ||
         arkm_x7_ipv6_is_ula(arkm_x7_ipv6.global) ||
         arkm_x7_ipv6_is_legacy_sitelocal(arkm_x7_ipv6.global))) {
        int remote_reply = arkm_x7_ipv6_ping_once(
            arkm_x7_ipv6_ping_target, arkm_x7_ipv6.router_mac, 1000U);
        if (remote_reply == 1) return 1;
    }
    return (router_reply == 1) ? 2 : 0;
}

int arkm_x7_ipv6_dns_public_test(void) {
    /* Query AAAA example.com through Google's IPv6 recursive resolver. This
     * is a UDP/IPv6 transport test, not an ICMP echo test. */
    uint8_t udp[8U + 64U];
    uint8_t* dns = udp + 8U;
    uint16_t dns_len = 0U;
    if (!arkm_x7_ipv6_address_valid() || !arkm_x7_ipv6_router_valid() ||
        !arkm_x7_ipv6_ensure_router_neighbor()) return -1;

    memset(udp, 0, sizeof(udp));
    udp[0] = (uint8_t)(ARKM_XNET6_DNS_CLIENT_PORT >> 8);
    udp[1] = (uint8_t)ARKM_XNET6_DNS_CLIENT_PORT;
    udp[2] = 0U; udp[3] = (uint8_t)ARKM_XNET6_DNS_PORT;
    dns[0] = (uint8_t)(arkm_x7_ipv6_dns_query_id >> 8);
    dns[1] = (uint8_t)arkm_x7_ipv6_dns_query_id;
    dns[2] = 0x01U; dns[3] = 0x00U; /* recursion desired */
    dns[4] = 0x00U; dns[5] = 0x01U; /* one question */
    dns[12] = 7U; memcpy(dns + 13U, "example", 7U);
    dns[20] = 3U; memcpy(dns + 21U, "com", 3U);
    dns[24] = 0U; dns[25] = 0U; dns[26] = 28U; /* AAAA */
    dns[27] = 0U; dns[28] = 1U; /* IN */
    dns_len = 29U;

    uint16_t udp_len = (uint16_t)(8U + dns_len);
    udp[4] = (uint8_t)(udp_len >> 8); udp[5] = (uint8_t)udp_len;
    uint16_t c = arkm_x7_ipv6_checksum_bytes(arkm_x7_ipv6.global,
                                              arkm_x7_ipv6_dns_target,
                                              ARKM_XNET6_NEXT_UDP,
                                              udp, udp_len);
    /* IPv6 requires a non-zero UDP checksum. */
    if (c == 0U) c = 0xFFFFU;
    udp[6] = (uint8_t)(c >> 8); udp[7] = (uint8_t)c;

    arkm_x7_ipv6_dns_received = 0U;
    arkm_x7_ipv6_dns_waiting = 1U;
    if (!arkm_x7_ipv6_tx_from(arkm_x7_ipv6.global, arkm_x7_ipv6_dns_target,
                              arkm_x7_ipv6.router_mac, ARKM_XNET6_NEXT_UDP,
                              udp, udp_len)) {
        arkm_x7_ipv6_dns_waiting = 0U;
        return 0;
    }

    uint32_t start_tick = timer_ticks;
    uint32_t budget = 2000000U;
    while (budget-- && !arkm_x7_ipv6_dns_received &&
           (uint32_t)(timer_ticks - start_tick) < 500U) {
        e1000_poll_rx();
        __asm__ volatile("pause");
    }
    arkm_x7_ipv6_dns_waiting = 0U;
    return arkm_x7_ipv6_dns_received ? 1 : 0;
}

void arkm_x8_qemu_ipv6_profile(void) {
    if (!arkm_x7_ipv6.active) return;
    /* Explicit local-only test profile. This is ULA, not a global address,
     * and it must never create a fictitious default route or router MAC. */
    memset(arkm_x7_ipv6.global, 0, sizeof(arkm_x7_ipv6.global));
    arkm_x7_ipv6.global[0] = 0xFDU;
    arkm_x7_ipv6.global[1] = 0x00U;
    arkm_x7_ipv6.global[3] = 0x02U;
    arkm_x7_ipv6.global[15] = 0x0FU;
    memset(arkm_x7_ipv6.gateway, 0, sizeof(arkm_x7_ipv6.gateway));
    memset(arkm_x7_ipv6.router_mac, 0, sizeof(arkm_x7_ipv6.router_mac));
    memset(arkm_x7_ipv6.dns6, 0, sizeof(arkm_x7_ipv6.dns6));
    arkm_x7_ipv6.prefix_len = 64U;
    arkm_x7_ipv6.address_ready = 1U;
    arkm_x7_ipv6.nd_ready = 0U;
    arkm_x7_ipv6.router_ready = 0U;
    arkm_x7_ipv6.address_origin = 2U;
    arkm_x7_ipv6.address_valid_lifetime_seconds = 0xFFFFFFFFU;
    arkm_x7_ipv6.address_preferred_lifetime_seconds = 0xFFFFFFFFU;
    arkm_x8_qemu_profile = 1U;
}

uint16_t arkm_x7_checksum_host(const void* data, uint32_t len) {
    const uint8_t* p=(const uint8_t*)data; uint32_t sum=0;
    while(len>=2U){ sum += ((uint32_t)p[0]<<8) | p[1]; p+=2; len-=2U; }
    if(len) sum += (uint32_t)p[0]<<8;
    while(sum>>16) sum=(sum&0xFFFFU)+(sum>>16);
    return (uint16_t)~sum;
}

uint16_t arkm_x7_checksum_be(const void* data, uint32_t len) {
    return htons(arkm_x7_checksum_host(data,len));
}

uint16_t arkm_xdns_encode_name(const char* name, uint8_t* out, uint16_t cap) {
    if(!name || !out || cap < 2) return 0;
    uint16_t pos=0, start=0;
    uint32_t n=0;
    while(1){
        char c=name[n];
        if(c=='.' || c==0){
            uint16_t len=(uint16_t)(n-start);
            if(len>63 || pos+len+1>=cap) return 0;
            out[pos++]=(uint8_t)len;
            for(uint16_t i=0;i<len;i++) out[pos++]=(uint8_t)name[start+i];
            if(c==0){out[pos++]=0;break;}
            start=n+1;
        }
        n++;
    }
    return pos;
}

int arkm_xdns_skip_name(const uint8_t* msg, uint16_t len, uint16_t* off) {
    if(!msg || !off || *off>=len) return 0;
    uint32_t pos=*off;
    for(uint32_t steps=0;steps<(uint32_t)len;steps++) {
        if(pos>=len) return 0;
        uint8_t label=msg[pos];
        if(label==0) { *off=(uint16_t)(pos+1U); return 1; }
        if((label&0xC0U)==0xC0U) {
            if(pos+1U>=len) return 0;
            uint16_t target=(uint16_t)(((uint16_t)(label&0x3FU)<<8)|msg[pos+1U]);
            if(target>=len) return 0;
            *off=(uint16_t)(pos+2U);
            return 1;
        }
        if((label&0xC0U)!=0U || pos+1U+(uint32_t)label>len) return 0;
        pos+=1U+(uint32_t)label;
    }
    return 0;
}

uint32_t arkm_xdns_next_hop(void) {
    uint32_t dns = arkm_xnet.dns_server;
    uint32_t gateway = arkm_xnet.gateway ? arkm_xnet.gateway : ARKM_X_GATEWAY_V4;
    uint32_t mask = arkm_xnet.netmask ? arkm_xnet.netmask : IP_V4(255,255,255,0);
    if (!dns) return 0;

    /* QEMU user-mode networking exposes 10.0.2.3 as a virtual DNS service,
       not an ordinary host on the emulated Ethernet segment. Send the frame
       to the SLIRP gateway MAC while preserving 10.0.2.3 as the IP destination.
       This avoids making the very first DNS query depend on a separate ARP
       entry for the synthetic DNS address. */
    if (dns == ARKM_X_DEFAULT_DNS_V4 && gateway == ARKM_X_GATEWAY_V4)
        return gateway;

    /* Other networks use normal on-link neighbor resolution. */
    return ((dns & mask) == (local_kernel_ip & mask)) ? dns : gateway;
}

int arkm_xdns_send(const char* name) {
    arkm_xdns_dbg_tx_attempts++;
    uint8_t pkt[600]; memset(pkt,0,sizeof(pkt));
    if(!name || !name[0] || !arkm_xnet.dns_server) { arkm_xdns_dbg_last_send_status=1U; return -1; }
    uint32_t next_hop = arkm_xdns_next_hop();
    if (!next_hop) { arkm_xdns_dbg_last_send_status=1U; return -1; }
    int have=0; uint8_t mac[6]={0}; uint64_t irq; arkm_lock_irqsave(&net_stack_lock,&irq);
    for(int i=0;i<MAX_ARP_ENTRIES;i++) if(arp_table[i].valid&&arp_table[i].ip==next_hop){memcpy(mac,arp_table[i].mac,6);have=1;break;}
    arkm_unlock_irqrestore(&net_stack_lock,irq);
    if(!have){arkm_xdns_dbg_arp_missing++;arkm_xdns_dbg_last_send_status=2U;arkm_xnet_arp_probe_for(next_hop);return -2;}
    ethernet_hdr_t* eth=(ethernet_hdr_t*)pkt; ipv4_hdr_t* ip=(ipv4_hdr_t*)(pkt+14); udp_hdr_t* udp=(udp_hdr_t*)(pkt+34); uint8_t* dns=pkt+42;
    memcpy(eth->dest_mac,mac,6);memcpy(eth->src_mac,mac_addr,6);eth->ethertype=htons(0x0800);
    ip->version_ihl=0x45;ip->ttl=64;ip->protocol=17;ip->src_ip=local_kernel_ip;ip->dest_ip=arkm_xnet.dns_server;
    uint8_t* d=dns;*(uint16_t*)d=htons(arkm_xnet.dns_txid);d+=2;*(uint16_t*)d=htons(0x0100);d+=2;*(uint16_t*)d=htons(1);d+=2;d+=6;uint16_t qn=arkm_xdns_encode_name(name,d,500);if(!qn){arkm_xdns_dbg_last_send_status=3U;return -1;}d+=qn;*(uint16_t*)d=htons(1);d+=2;*(uint16_t*)d=htons(1);d+=2;uint16_t dns_len=(uint16_t)(d-dns);
    udp->src_port=htons(53000);udp->dest_port=htons(53);udp->length=htons(8+dns_len);udp->checksum=0;ip->total_len=htons(20+8+dns_len);
    udp->checksum=arkm_xudp_checksum_ipv4(ip->src_ip, ip->dest_ip, 17U, udp, (uint16_t)(8U+dns_len)); if(udp->checksum==0) udp->checksum=0xFFFFU; ip->checksum=0; ip->checksum=arkm_x7_checksum_be(ip,20);
    arkm_xnet.dns_pending=1; arkm_xnet.dns_found=0; { uint32_t nn=0; while(name[nn] && nn+1U<sizeof(arkm_xnet.dns_name)){ arkm_xnet.dns_name[nn]=name[nn]; nn++; } arkm_xnet.dns_name[nn]=0; }
    arkm_xdns_dbg_last_send_status=0U;
    arkm_xdns_dbg_tx_submitted++;
    e1000_send_packet(pkt,(uint16_t)(14+20+8+dns_len)); return 0;
}

int arkm_xdns_rx(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len) {
    if(ntohs(udp->dest_port)!=53000U) return 0;
    arkm_xdns_dbg_udp_rx_53000++;
    /* Only a datagram from the configured resolver's DNS service is relevant. */
    if(ntohs(udp->src_port)!=53U || ip->src_ip!=arkm_xnet.dns_server) return 0;
    if(len<12U) { arkm_xdns_dbg_short_packets++; return 0; }
    arkm_xdns_dbg_last_rx_id=ntohs(*(uint16_t*)payload);
    if(arkm_xdns_dbg_last_rx_id!=arkm_xnet.dns_txid) return 0;
    arkm_xdns_dbg_rx_id_match++;
    uint16_t flags=ntohs(*(uint16_t*)(payload+2));
    uint16_t qd=ntohs(*(uint16_t*)(payload+4)),an=ntohs(*(uint16_t*)(payload+6));
    arkm_xdns_dbg_last_flags=flags;
    arkm_xdns_dbg_last_rcode=(uint8_t)(flags&0x0FU);
    arkm_xdns_dbg_last_answer_count=an;
    if(!(flags&0x8000U)) return 0; /* It is not a DNS response. */
    arkm_xdns_dbg_dns_responses++;
    if((flags&0x0200U)!=0U) { arkm_xdns_dbg_short_packets++; arkm_xnet.dns_pending=0; return 1; }
    if((flags&0x000FU)!=0U) { arkm_xnet.dns_pending=0; return 1; }
    if(qd==0U || an==0U) { arkm_xnet.dns_pending=0; return 1; }

    uint16_t off=12U;
    for(uint16_t q=0;q<qd;q++) {
        if(!arkm_xdns_skip_name(payload,len,&off) || (uint32_t)off+4U>len) {
            arkm_xdns_dbg_short_packets++; return 1;
        }
        /* skip_name advances past the terminating zero; QTYPE + QCLASS = 4 */
        off=(uint16_t)(off+4U);
    }
    for(uint16_t i=0;i<an;i++) {
        if(!arkm_xdns_skip_name(payload,len,&off) || (uint32_t)off+10U>len) {
            arkm_xdns_dbg_short_packets++; break;
        }
        uint16_t type=ntohs(*(uint16_t*)(payload+off));
        uint16_t cls=ntohs(*(uint16_t*)(payload+off+2U));
        uint16_t rdlen=ntohs(*(uint16_t*)(payload+off+8U));
        off=(uint16_t)(off+10U);
        if((uint32_t)off+rdlen>len) { arkm_xdns_dbg_short_packets++; break; }
        if(type==1U && cls==1U && rdlen==4U) {
            memcpy(arkm_xnet.dns_answer,payload+off,4U);
            arkm_xdns_dbg_a_answers++;
            arkm_xnet.dns_found=1;
            arkm_xnet.dns_pending=0;
            return 1;
        }
        off=(uint16_t)(off+rdlen);
    }
    /* A syntactically valid response was received, even if it had no A RR. */
    arkm_xnet.dns_pending=0;
    return 1;
}

int arkm_xdns_query(const char* name) {
    if (!name || !name[0]) return 0;

    /* Do not issue DNS against boot-time fallback configuration while the
       asynchronous DHCP exchange is still in progress. */
    if (e1000_mmio_base && !arkm_xnet.dhcp_bound && !arkm_xnet_ensure_dhcp()) {
        arkm_xnet.dns_pending = 0;
        arkm_xnet.dns_found = 0;
        return 0;
    }

    /* One ID per logical lookup; retransmissions below deliberately retain
       this ID so a delayed reply can still satisfy the current transaction. */
    arkm_xnet.dns_txid = (uint16_t)(arkm_xnet.dns_txid + 1U);
    if (arkm_xnet.dns_txid == 0U) arkm_xnet.dns_txid = 1U;

    uint32_t response_count_before = arkm_xdns_dbg_dns_responses;
    uint32_t next_hop = arkm_xdns_next_hop();
    for (uint32_t attempt = 0; attempt < 3U; attempt++) {
        int rc = arkm_xdns_send(name);
        if (rc == -2) {
            /* ARP is asynchronous. Poll the NIC and explicitly wait for the
               selected next-hop mapping before attempting to submit DNS. */
            int have_mac = 0;
            for (uint32_t wait = 0; wait < 500000U; wait++) {
                e1000_poll_rx();
                uint64_t irq;
                arkm_lock_irqsave(&net_stack_lock, &irq);
                for (int i = 0; i < MAX_ARP_ENTRIES; i++) {
                    if (arp_table[i].valid && arp_table[i].ip == next_hop) {
                        have_mac = 1;
                        break;
                    }
                }
                arkm_unlock_irqrestore(&net_stack_lock, irq);
                if (have_mac) break;
                __asm__ volatile("pause");
            }
            if (!have_mac) continue;
            rc = arkm_xdns_send(name);
        }
        if (rc != 0) continue;

        /* Give slow user-mode DNS forwarding a bounded interval to respond;
           a quarter-million PAUSEs was too short on some host configurations. */
        for (uint32_t wait = 0; wait < 1000000U &&
             !arkm_xnet.dns_found && arkm_xnet.dns_pending; wait++) {
            e1000_poll_rx();
            __asm__ volatile("pause");
        }
        if (arkm_xnet.dns_found) return 1;

        /* A valid negative/truncated/no-A response is a real answer state,
           not a timeout. Do not hammer the resolver after receiving one. */
        if (arkm_xdns_dbg_dns_responses != response_count_before) break;
        arkm_xnet.dns_pending = 0;
    }

    arkm_xnet.dns_pending = 0;
    arkm_xnet.dns_found = 0;
    return 0;
}

uint16_t arkm_x7_sum16(const uint8_t* p, uint32_t len, uint32_t seed) {
    uint32_t sum = seed;
    while (len > 1U) { sum += ((uint16_t)p[0] << 8) | p[1]; p += 2; len -= 2; }
    if (len) sum += (uint16_t)p[0] << 8;
    while (sum >> 16) sum = (sum & 0xFFFFU) + (sum >> 16);
    return (uint16_t)sum;
}
