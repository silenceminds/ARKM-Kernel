#include "arkm/kernel.h"

uint16_t tx_tail = 0;

volatile uint32_t e1000_irq_count = 0;

uint16_t e1000_rx_cur = 0;

void e1000_write_reg(uint16_t offset, uint32_t val) {
    *(volatile uint32_t*)((uint64_t)e1000_mmio_base + offset) = val;
}

uint32_t e1000_read_reg(uint16_t offset) {
    return *(volatile uint32_t*)((uint64_t)e1000_mmio_base + offset);
}

uint64_t e1000_virt_to_phys(uint64_t virt) {
    uint64_t pml4e = p4_table[(virt >> 39) & 0x1FF];
    if (!(pml4e & 1)) return 0;

    uint64_t* pdp = (uint64_t*)(pml4e & ~0xFFFULL);
    uint64_t pdpe = pdp[(virt >> 30) & 0x1FF];
    if (!(pdpe & 1)) return 0;
    if (pdpe & (1ULL << 7)) {
        return (pdpe & 0x000FFFFFC0000000ULL) | (virt & 0x3FFFFFFFULL);
    }

    uint64_t* pd = (uint64_t*)(pdpe & ~0xFFFULL);
    uint64_t pde = pd[(virt >> 21) & 0x1FF];
    if (!(pde & 1)) return 0;
    if (pde & (1ULL << 7)) {
        return (pde & 0x000FFFFFE0000000ULL) | (virt & 0x1FFFFFULL);
    }

    uint64_t* pt = (uint64_t*)(pde & ~0xFFFULL);
    uint64_t pte = pt[(virt >> 12) & 0x1FF];
    if (!(pte & 1)) return 0;
    return (pte & ~0xFFFULL) | (virt & 0xFFFULL);
}

void e1000_irq_handler_c(void) {
    if (e1000_mmio_base == 0) return;
    uint32_t cause = e1000_read_reg(E1000_REG_ICR);
    if (cause == 0) return;
    e1000_irq_count++;
    if (cause & (1U << 7)) {
        e1000_poll_rx();
    }
    advanced_trace(0x32, E1000_MSI_VECTOR, ((uint64_t)e1000_irq_count << 32) | cause);
    volatile uint32_t* eoi = (volatile uint32_t*)((uint64_t)(local_apic_base ? local_apic_base : 0xFEE00000U) + 0xB0U);
    *eoi = 0;
}

void e1000_init() {
    if (e1000_mmio_base == 0) return;

    /* Read the MAC address configured by QEMU before programming RAR[0].
       Fall back to QEMU's common default if the register is not populated. */
    uint32_t ral = e1000_read_reg(0x5400);
    uint32_t rah;
    if (ral == 0 || ral == 0xFFFFFFFFU) {
        ral = 0x12005452U; /* 52:54:00:12 */
        rah = 0x80005634U; /* 34:56 + Address Valid */
    } else {
        /*
         * Keep the RAH MMIO read inside an explicit branch. With -O2, an
         * unconditional volatile read that is overwritten by the fallback
         * can be folded into a CMOV memory operand. WHPX cannot reliably
         * emulate that CMOV against MMIO; the explicit branch yields a
         * normal MOV from the device register instead.
         */
        rah = e1000_read_reg(0x5404);
    }
    mac_addr[0] = (uint8_t)(ral & 0xFF);
    mac_addr[1] = (uint8_t)((ral >> 8) & 0xFF);
    mac_addr[2] = (uint8_t)((ral >> 16) & 0xFF);
    mac_addr[3] = (uint8_t)((ral >> 24) & 0xFF);
    mac_addr[4] = (uint8_t)(rah & 0xFF);
    mac_addr[5] = (uint8_t)((rah >> 8) & 0xFF);

    ral = ((uint32_t)mac_addr[0]) |
          ((uint32_t)mac_addr[1] << 8) |
          ((uint32_t)mac_addr[2] << 16) |
          ((uint32_t)mac_addr[3] << 24);
    rah = 0x80000000U |
          ((uint32_t)mac_addr[4]) |
          ((uint32_t)mac_addr[5] << 8);
    e1000_write_reg(0x5400, ral);
    e1000_write_reg(0x5404, rah);

    for (int i = 0; i < 128; i++) {
        e1000_write_reg(E1000_REG_MTA + (i * 4), 0);
    }

    uint64_t rx_desc_phys = e1000_virt_to_phys((uint64_t)&rx_descs[0]);
    if (rx_desc_phys == 0) return;
    e1000_write_reg(E1000_REG_RXDESCLO, (uint32_t)(rx_desc_phys & 0xFFFFFFFFULL));
    e1000_write_reg(E1000_REG_RXDESCHI, (uint32_t)(rx_desc_phys >> 32));
    e1000_write_reg(E1000_REG_RXDESCLEN, E1000_NUM_RX_DESC * sizeof(struct e1000_rx_desc));
    e1000_write_reg(E1000_REG_RXDESCHEAD, 0);
    e1000_write_reg(E1000_REG_RXDESCTAIL, E1000_NUM_RX_DESC - 1);

    for (int i = 0; i < E1000_NUM_RX_DESC; i++) {
        uint64_t buf_phys = e1000_virt_to_phys((uint64_t)&rx_buffers[i][0]);
        if (buf_phys == 0) return;
        rx_descs[i].addr = buf_phys;
        rx_descs[i].length = 0;
        rx_descs[i].checksum = 0;
        rx_descs[i].status = 0;
        rx_descs[i].errors = 0;
    }

    /* Receiver: enable + broadcast + strip Ethernet CRC, 2048-byte buffers.
     * IPv6 Router Advertisements and Neighbor Discovery arrive at multicast
     * MACs (33:33:xx:xx:xx:xx). The old RCTL value left MPE clear while the
     * multicast-table entries were all zero, so the NIC silently dropped RAs
     * and NDP packets before they reached arkm_xnet6_ingress(). Until the
     * multicast hash table is populated for all solicited-node groups, accept
     * multicast frames at the receive filter and let IPv6 validate them. */
    e1000_write_reg(E1000_REG_RCTRL, 0x04008002U | E1000_RCTRL_MPE);

    uint64_t tx_desc_phys = e1000_virt_to_phys((uint64_t)&tx_descs[0]);
    if (tx_desc_phys == 0) return;
    e1000_write_reg(E1000_REG_TXDESCLO, (uint32_t)(tx_desc_phys & 0xFFFFFFFFULL));
    e1000_write_reg(E1000_REG_TXDESCHI, (uint32_t)(tx_desc_phys >> 32));
    e1000_write_reg(E1000_REG_TXDESCLEN, E1000_NUM_TX_DESC * sizeof(struct e1000_tx_desc));
    e1000_write_reg(E1000_REG_TXDESCHEAD, 0);
    e1000_write_reg(E1000_REG_TXDESCTAIL, 0);

    for (int i = 0; i < E1000_NUM_TX_DESC; i++) {
        uint64_t buf_phys = e1000_virt_to_phys((uint64_t)&tx_buffers[i][0]);
        if (buf_phys == 0) return;
        tx_descs[i].addr = buf_phys;
        tx_descs[i].length = 0;
        tx_descs[i].cmd = 0;
        tx_descs[i].status = 0x01; /* DD: descriptor available for reuse */
    }

    /* Bring the link up and enable the standard full-duplex transmit path. */
    uint32_t ctrl = e1000_read_reg(E1000_REG_CTRL);
    e1000_write_reg(E1000_REG_CTRL, ctrl | (1U << 6)); /* SLU: Set Link Up */
    e1000_write_reg(E1000_REG_TCTRL, 0x0103F0FAU);
    /* IEEE 802.3 inter-packet gap defaults used by the classic E1000 driver. */
    e1000_write_reg(0x0410, 0x0060200AU);
    e1000_write_reg(E1000_REG_ICR, 0xFFFFFFFFU);
    e1000_write_reg(E1000_REG_IMC, 0xFFFFFFFFU);
    e1000_write_reg(E1000_REG_IMS, (1U << 0) | (1U << 7));
    tx_tail = 0;
}

void e1000_send_packet(const uint8_t* payload, uint16_t length) {
    if (e1000_mmio_base == 0 || !kconf_nic || !payload) return;
    if (length > sizeof(tx_buffers[0])) length = sizeof(tx_buffers[0]);

    uint16_t idx = tx_tail;

    /* Wait briefly for this descriptor to become reusable. */
    uint32_t spins = 1000000;
    while (!(tx_descs[idx].status & 0x01U) && spins--) {
        __asm__ volatile("pause");
    }
    if (!(tx_descs[idx].status & 0x01U)) return;

    uint16_t send_len = length;
    if (send_len < 60) send_len = 60;

    memset(tx_buffers[idx], 0, send_len);
    memcpy(tx_buffers[idx], payload, length);

    tx_descs[idx].addr = e1000_virt_to_phys((uint64_t)&tx_buffers[idx][0]);
    if (tx_descs[idx].addr == 0) return;
    tx_descs[idx].length = send_len;
    tx_descs[idx].cso = 0;
    tx_descs[idx].css = 0;
    tx_descs[idx].special = 0;
    tx_descs[idx].cmd = (1 << 3) | (1 << 1) | (1 << 0); /* RS | IFCS | EOP */
    tx_descs[idx].status = 0;

    uint16_t next_tail = (uint16_t)((idx + 1) % E1000_NUM_TX_DESC);
    e1000_write_reg(E1000_REG_TXDESCTAIL, next_tail);
    tx_tail = next_tail;

    /* Ensure the ARP/TCP reply is handed off before returning to the stack. */
    spins = 1000000;
    while (!(tx_descs[idx].status & 0x01U) && spins--) {
        __asm__ volatile("pause");
    }
}

void e1000_poll_rx() {
    if (e1000_mmio_base == 0 || !kconf_nic) return;
    while (rx_descs[e1000_rx_cur].status & 0x01) {
        uint8_t* pkt = rx_buffers[e1000_rx_cur];
        uint16_t len = rx_descs[e1000_rx_cur].length;

        arkm_net_ingress_handler(pkt, len);

        rx_descs[e1000_rx_cur].status = 0;
        uint16_t old_cur = e1000_rx_cur;
        e1000_rx_cur = (e1000_rx_cur + 1) % E1000_NUM_RX_DESC;
        e1000_write_reg(E1000_REG_RXDESCTAIL, old_cur);
    }
}
