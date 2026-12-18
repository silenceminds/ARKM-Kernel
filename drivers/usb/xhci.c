#include "arkm/kernel.h"

volatile uint8_t hw_xhci_ready = 0U;

arkm_xusb_state_t arkm_xusb = {0};

volatile uint32_t arkm_xusb_init_fail_stage = 0U;

volatile uint32_t arkm_xusb_init_diag_cap = 0U;

volatile uint32_t arkm_xusb_init_diag_hcs = 0U;

volatile uint32_t arkm_xusb_init_diag_cmd = 0U;

volatile uint32_t arkm_xusb_init_diag_sts = 0U;

volatile uint32_t arkm_xusb_init_diag_cfg = 0U;

volatile uint32_t arkm_xusb_init_diag_bar = 0U;

spinlock_t arkm_x_usb_lock = 0;

arkm_x7_usb_host_t arkm_x7_usb = {0};

spinlock_t arkm_x7_usb_lock = 0;

volatile uint32_t arkm_x7_hid_pollers = 0;

int arkm_xusb_free(void) {
    spin_lock(&arkm_x_usb_lock);
    /* Never return DMA-owned pages to the allocator until the controller is
     * confirmed halted.  This also handles a partially initialized host. */
    if(arkm_xusb.bar && arkm_xusb.cap_length) {
        volatile uint32_t* cmd=(volatile uint32_t*)((uint64_t)arkm_xusb.bar+arkm_xusb.op_base+ARKM_XHCI_USBCMD);
        volatile uint32_t* sts=(volatile uint32_t*)((uint64_t)arkm_xusb.bar+arkm_xusb.op_base+ARKM_XHCI_USBSTS);
        *cmd &= ~ARKM_XHCI_USBCMD_RS;
        uint32_t halted=0;
        for(uint32_t i=0;i<100000U;i++) {
            if(*sts & ARKM_XHCI_USBSTS_HCH) { halted=1U; break; }
            __asm__ volatile("pause");
        }
        if(!halted) { spin_unlock(&arkm_x_usb_lock); return 0; }
    }
    if(arkm_xusb.dcbaa) pmm_free_page(arkm_xusb.dcbaa);
    if(arkm_xusb.cmd_ring) pmm_free_page(arkm_xusb.cmd_ring);
    if(arkm_xusb.evt_ring) pmm_free_page(arkm_xusb.evt_ring);
    if(arkm_xusb.erst) pmm_free_page(arkm_xusb.erst);
    memset(&arkm_xusb,0,sizeof(arkm_xusb));
    spin_unlock(&arkm_x_usb_lock);
    return 1;
}

int arkm_xusb_wait_reset(volatile uint32_t* usbsts) {
    for(uint32_t i=0;i<100000;i++){uint32_t s=*usbsts;if(!(s&ARKM_XHCI_USBSTS_CNR))return 1;__asm__ volatile("pause");}
    return 0;
}

int arkm_xusb_init(uint8_t bus, uint8_t slot, uint8_t func, uint64_t bar0) {
    hw_xhci_ready = 0U;
    arkm_xusb_init_fail_stage = 0U;
    arkm_xusb_init_diag_bar = 0U; /* Filled after the physical BAR is mapped. */
    arkm_xusb_init_diag_cap = 0U;
    arkm_xusb_init_diag_hcs = 0U;
    arkm_xusb_init_diag_cmd = 0U;
    arkm_xusb_init_diag_sts = 0U;
    arkm_xusb_init_diag_cfg = 0U;
    if (!bar0) { arkm_xusb_init_fail_stage = 1U; return -1; }
    arkm_x_pci_enable_memory_only(bus, slot, func);
    uint64_t base = bar0 & ~0xFULL;
    uint64_t mmio_base = base;
    arkm_pci_ecam_diag_hex("[ARKM xHCI] physical BAR=", base);
    if (base >= 0x100000000ULL || !arkm_x_map_mmio_identity(base, ARKM_XHCI_MMIO_WINDOW_BYTES)) {
        mmio_base = arkm_x_map_mmio_alias(
            base, ARKM_XHCI_MMIO_WINDOW_BYTES, ARKM_XHCI_MMIO_VIRTUAL_BASE);
    }
    if (!mmio_base) {
        arkm_xusb_init_fail_stage = 2U;
        return -1;
    }
    arkm_xusb_init_diag_bar = (uint32_t)(mmio_base & 0xFFFFFFFFU);
    arkm_pci_ecam_diag_hex("[ARKM xHCI] virtual MMIO base=", mmio_base);
    volatile uint8_t *mmio = (volatile uint8_t *)(uintptr_t)mmio_base;
    uint8_t cap = *(volatile uint8_t *)(mmio + ARKM_XHCI_CAPLENGTH);
    uint32_t hcs = *(volatile uint32_t *)(mmio + ARKM_XHCI_HCSPARAMS1);
    uint32_t dbo = *(volatile uint32_t *)(mmio + ARKM_XHCI_DBOFF);
    uint32_t rto = *(volatile uint32_t *)(mmio + ARKM_XHCI_RTSOFF);
    arkm_xusb_init_diag_cap = cap;
    arkm_xusb_init_diag_hcs = hcs;
    if (cap < 0x20U || cap > 0x80U) {
        arkm_xusb_init_fail_stage = 3U;
        return -1;
    }
    memset(&arkm_xusb, 0, sizeof(arkm_xusb));
    arkm_xusb.bus = bus; arkm_xusb.slot = slot; arkm_xusb.func = func;
    arkm_xusb.bar = mmio_base; arkm_xusb.bar_phys = base;
    arkm_xusb.cap_length = cap; arkm_xusb.op_base = cap;
    arkm_xusb.db_base = dbo & ~0x3U; arkm_xusb.rt_base = rto & ~0x1FU;
    arkm_xusb.max_ports = (hcs >> 24) & 0xFFU;
    arkm_xusb.max_slots = hcs & 0xFFU;
    if (arkm_xusb.max_slots == 0U) arkm_xusb.max_slots = 1U;
    if (arkm_xusb.max_slots > 64U) arkm_xusb.max_slots = 64U;

    volatile uint32_t *cmd = (volatile uint32_t *)(mmio + arkm_xusb.op_base + ARKM_XHCI_USBCMD);
    volatile uint32_t *sts = (volatile uint32_t *)(mmio + arkm_xusb.op_base + ARKM_XHCI_USBSTS);
    *cmd &= ~ARKM_XHCI_USBCMD_RS;
    uint32_t halted = 0U;
    for (uint32_t i = 0U; i < 1000000U; ++i) {
        uint32_t sv = *sts;
        arkm_xusb_init_diag_cmd = *cmd;
        arkm_xusb_init_diag_sts = sv;
        if (sv & ARKM_XHCI_USBSTS_HCH) { halted = 1U; break; }
        __asm__ volatile("pause");
    }
    if (!halted) { arkm_xusb_init_fail_stage = 4U; return -1; }

    *cmd |= ARKM_XHCI_USBCMD_HCRST;
    uint32_t reset_cleared = 0U;
    for (uint32_t i = 0U; i < 1000000U; ++i) {
        if (!(*cmd & ARKM_XHCI_USBCMD_HCRST)) { reset_cleared = 1U; break; }
        __asm__ volatile("pause");
    }
    if (!reset_cleared) {
        arkm_xusb_init_fail_stage = 5U;
        arkm_xusb_init_diag_cmd = *cmd;
        arkm_xusb_init_diag_sts = *sts;
        return -1;
    }
    if (!arkm_xusb_wait_reset(sts)) {
        arkm_xusb_init_fail_stage = 6U;
        arkm_xusb_init_diag_cmd = *cmd;
        arkm_xusb_init_diag_sts = *sts;
        return -1;
    }

    arkm_xusb.dcbaa = pmm_alloc_page();
    arkm_xusb.cmd_ring = pmm_alloc_page();
    arkm_xusb.evt_ring = pmm_alloc_page();
    arkm_xusb.erst = pmm_alloc_page();
    if (!arkm_xusb.dcbaa || !arkm_xusb.cmd_ring || !arkm_xusb.evt_ring || !arkm_xusb.erst) {
        arkm_xusb_init_fail_stage = 7U;
        (void)arkm_xusb_free();
        return -1;
    }
    memset(arkm_xusb.dcbaa, 0, PAGE_SIZE);
    memset(arkm_xusb.cmd_ring, 0, PAGE_SIZE);
    memset(arkm_xusb.evt_ring, 0, PAGE_SIZE);
    memset(arkm_xusb.erst, 0, PAGE_SIZE);
    if (!arkm_iommu_prepare_dma(bus, slot, func, (uint64_t)arkm_xusb.dcbaa,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(bus, slot, func, (uint64_t)arkm_xusb.cmd_ring,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(bus, slot, func, (uint64_t)arkm_xusb.evt_ring,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma(bus, slot, func, (uint64_t)arkm_xusb.erst,
                                PAGE_SIZE, 3U, NULL)) {
        arkm_xusb_init_fail_stage = 71U;
        (void)arkm_xusb_free();
        return -1;
    }
    /* Do not grant bus mastering until every controller-owned ring is mapped. */
    arkm_x_pci_enable_mem_busmaster(bus, slot, func);
    {
        uint32_t *cr = (uint32_t *)arkm_xusb.cmd_ring;
        uint32_t ti = 255U * 4U;
        cr[ti + 0U] = (uint32_t)(uintptr_t)arkm_xusb.cmd_ring;
        cr[ti + 1U] = (uint32_t)((uint64_t)(uintptr_t)arkm_xusb.cmd_ring >> 32);
        cr[ti + 2U] = 0U;
        cr[ti + 3U] = (ARKM_XHCI_TRB_LINK << 10) | 1U | (1U << 1);
    }
    volatile uint32_t *dclo = (volatile uint32_t *)(mmio + arkm_xusb.op_base + 0x30U);
    volatile uint32_t *dchi = (volatile uint32_t *)(mmio + arkm_xusb.op_base + 0x34U);
    *dclo = (uint32_t)(arkm_xusb.dcbaa_phys = (uint64_t)(uintptr_t)arkm_xusb.dcbaa);
    *dchi = (uint32_t)(arkm_xusb.dcbaa_phys >> 32);
    volatile uint32_t *crlo = (volatile uint32_t *)(mmio + arkm_xusb.op_base + 0x18U);
    volatile uint32_t *crhi = (volatile uint32_t *)(mmio + arkm_xusb.op_base + 0x1CU);
    *crlo = (uint32_t)((uint64_t)(uintptr_t)arkm_xusb.cmd_ring | 1ULL);
    *crhi = (uint32_t)(((uint64_t)(uintptr_t)arkm_xusb.cmd_ring) >> 32);
    volatile uint32_t *cfg = (volatile uint32_t *)(mmio + arkm_xusb.op_base + ARKM_XHCI_CONFIG);
    uint32_t slots_enabled = (arkm_xusb.max_slots > 32U) ? 32U : arkm_xusb.max_slots;
    *cfg = slots_enabled;
    __asm__ volatile("mfence" ::: "memory");
    uint32_t cfg_readback = *cfg;
    arkm_xusb_init_diag_cfg = cfg_readback;
    if ((cfg_readback & 0xFFU) != slots_enabled) {
        arkm_xusb_init_fail_stage = 8U;
        arkm_xusb_init_diag_cmd = *cmd;
        arkm_xusb_init_diag_sts = *sts;
        (void)arkm_xusb_free();
        return -1;
    }

    arkm_xusb.running = 0U;
    arkm_xusb.ready = 0U;
    for (uint32_t p = 0U; p < arkm_xusb.max_ports; ++p) {
        volatile uint32_t *ps = (volatile uint32_t *)(mmio + arkm_xusb.op_base +
            ARKM_XHCI_PORT_BASE + p * ARKM_XHCI_PORT_STRIDE);
        if (*ps & ARKM_XHCI_PORT_CCS) arkm_xusb.connected_ports++;
    }
    arkm_xusb.hid_ready = 0U;
    arkm_xusb_init_diag_cmd = *cmd;
    arkm_xusb_init_diag_sts = *sts;
    return 0;
}

void arkm_xusb_poll(void) {
    spin_lock(&arkm_x_usb_lock);
    if(!arkm_xusb.ready) { spin_unlock(&arkm_x_usb_lock); return; }
    volatile uint8_t* mmio=(volatile uint8_t*)(uint64_t)arkm_xusb.bar; arkm_xusb.connected_ports=0;
    for(uint32_t p=0;p<arkm_xusb.max_ports;p++){volatile uint32_t* ps=(volatile uint32_t*)(mmio+arkm_xusb.op_base+ARKM_XHCI_PORT_BASE+p*ARKM_XHCI_PORT_STRIDE);uint32_t v=*ps;if(v&ARKM_XHCI_PORT_CCS)arkm_xusb.connected_ports++;}
    spin_unlock(&arkm_x_usb_lock);
}

void arkm_xusb_hid_keyboard(const uint8_t* report,uint32_t len) {
    if(!report || len<8) return;
    uint8_t mods=report[0]; (void)mods;
    for(uint32_t i=2;i<8&&i<len;i++) if(report[i]) { arkm_x_hid_key_events++; }
}

void arkm_xusb_hid_mouse(const uint8_t* report,uint32_t len) {
    if(!report || len<3) return;
    int8_t dx=(int8_t)report[1], dy=(int8_t)report[2];
    sys_mouse.x += dx; sys_mouse.y += dy; if(sys_mouse.x<0)sys_mouse.x=0;if(sys_mouse.y<0)sys_mouse.y=0;if(sys_mouse.x>=(int)screen_width)sys_mouse.x=(int)screen_width-1;if(sys_mouse.y>=(int)screen_height)sys_mouse.y=(int)screen_height-1; arkm_x_hid_mouse_events++;
}

volatile uint32_t* arkm_x7_xhci_op(arkm_x7_usb_host_t* h,uint32_t off){return (volatile uint32_t*)((uint64_t)h->bar+h->op_base+off);}

volatile uint32_t* arkm_x7_xhci_rt(arkm_x7_usb_host_t* h,uint32_t off){return (volatile uint32_t*)((uint64_t)h->bar+h->rt_base+off);}

volatile uint32_t* arkm_x7_xhci_db(arkm_x7_usb_host_t* h,uint32_t slot){return (volatile uint32_t*)((uint64_t)h->bar+h->db_base+slot*4U);}

void arkm_x7_xhci_ring_link(arkm_x7_trb_t* ring) {
    memset(ring,0,PAGE_SIZE);
    arkm_x7_trb_t* link=&ring[ARKM_X7_USB_TRBS-1U];
    link->parameter_lo=(uint32_t)(uint64_t)ring;
    link->parameter_hi=(uint32_t)((uint64_t)ring>>32);
    link->control=(ARKM_X7_XHCI_TRB_LINK<<10)|1U|(1U<<1);
}

void arkm_x7_xhci_wrap_ring(arkm_x7_trb_t* ring,uint8_t* cycle) {
    if(!ring || !cycle) return;
    arkm_x7_trb_t* link=&ring[ARKM_X7_USB_TRBS-1U];
    link->parameter_lo=(uint32_t)(uint64_t)ring;
    link->parameter_hi=(uint32_t)((uint64_t)ring>>32);
    link->status=0;
    link->control=(ARKM_X7_XHCI_TRB_LINK<<10)|((uint32_t)(*cycle)&1U)|(1U<<1);
    __asm__ volatile("mfence" ::: "memory");
    *cycle^=1U;
}

int arkm_x7_xhci_wait_ready(arkm_x7_usb_host_t* h) {
    for(uint32_t i=0;i<100000U;i++){uint32_t st=*arkm_x7_xhci_op(h,ARKM_XHCI_USBSTS); if(!(st&ARKM_XHCI_USBSTS_CNR)) return 1; __asm__ volatile("pause");}
    return 0;
}

void arkm_x7_xhci_event_advance(arkm_x7_usb_host_t* h) {
    h->event_index++; if(h->event_index>=ARKM_X7_XHCI_EVENT_RING_SIZE){h->event_index=0;h->event_cycle^=1U;}
    uint64_t ptr=(uint64_t)&((arkm_x7_trb_t*)h->event_ring)[h->event_index];
    *arkm_x7_xhci_rt(h,0x38)=((uint32_t)ptr&~0xFULL)|0x8U;
    *arkm_x7_xhci_rt(h,0x3C)=(uint32_t)(ptr>>32);
}

int arkm_x7_xhci_next_event(arkm_x7_usb_host_t* h, arkm_x7_trb_t* out) {
    if(!h || !h->event_ring || !out) return 0;
    arkm_x7_trb_t* e=&((arkm_x7_trb_t*)h->event_ring)[h->event_index];
    if((e->control&1U)!=(uint32_t)h->event_cycle) return 0;
    *out=*e;
    __atomic_fetch_add(&h->event_count,1U,__ATOMIC_RELAXED);
    arkm_x7_xhci_event_advance(h);
    return 1;
}

int arkm_x7_xhci_wait_command(arkm_x7_usb_host_t* h,uint8_t slot,uint8_t* completed_slot) {
    h->last_command_cc=0xFFU; /* No matching Command Completion Event yet. */
    h->last_command_completion_slot=0xFFU;
    h->last_command_timeout=0U;
    for(uint32_t spin=0;spin<250000U;spin++){
        arkm_x7_trb_t e; if(!arkm_x7_xhci_next_event(h,&e)){__asm__ volatile("pause");continue;}
        uint32_t et=(e.control>>10)&0x3FU;
        if(et==ARKM_XHCI_TRB_CMD_COMPLETE && (slot==0U || ((e.control>>24)&0xFFU)==slot)){
            uint8_t event_slot=(uint8_t)((e.control>>24)&0xFFU);
            if(completed_slot)*completed_slot=event_slot;
            h->last_command_completion_slot=event_slot;
            uint32_t cc=(e.status>>24)&0xFFU;
            h->last_command_cc=(uint8_t)cc;
            if(cc!=ARKM_X7_XHCI_CC_SUCCESS) h->last_error=cc;
            return cc==ARKM_X7_XHCI_CC_SUCCESS;
        }
    }
    h->last_command_timeout=1U;
    h->last_error=0xFEU;
    return 0;
}

int arkm_x7_xhci_command(arkm_x7_usb_host_t* h,uint64_t param,uint32_t status,uint32_t control,uint8_t slot) {
    if(!h || !h->active || !arkm_xusb.cmd_ring || h->command_busy) {
        if(h) {
            h->last_command_cc=0xFDU; /* Rejected before submission. */
            h->last_command_completion_slot=0xFFU;
            h->last_command_timeout=0U;
        }
        return 0;
    }
    h->command_busy=1;
    if(h->command_index>=ARKM_X7_USB_TRBS-1U){
        arkm_x7_xhci_wrap_ring((arkm_x7_trb_t*)arkm_xusb.cmd_ring,&h->command_cycle);
        h->command_index=0;
    }
    arkm_x7_trb_t* cr=(arkm_x7_trb_t*)arkm_xusb.cmd_ring;
    arkm_x7_trb_t* c=&cr[h->command_index];
    memset(c,0,sizeof(*c));
    c->parameter_lo=(uint32_t)param; c->parameter_hi=(uint32_t)(param>>32); c->status=status;
    c->control=control|((uint32_t)h->command_cycle&1U);
    h->command_index++;
    __asm__ volatile("mfence" ::: "memory");
    *arkm_x7_xhci_db(h,0)=0;
    uint8_t completed_slot=0;
    int ok=arkm_x7_xhci_wait_command(h,slot,&completed_slot);
    if(ok) h->last_command_slot=completed_slot;
    h->command_busy=0;
    return ok;
}

int arkm_x7_xhci_setup_runtime(void) {
    if(!arkm_xusb.bar || !arkm_xusb.dcbaa || !arkm_xusb.cmd_ring ||
       !arkm_xusb.evt_ring || !arkm_xusb.erst) return 0;

    memset(&arkm_x7_usb,0,sizeof(arkm_x7_usb));
    arkm_x7_usb.active=0U;
    arkm_x7_usb.controller_ready=1U;
    arkm_x7_usb.bar=arkm_xusb.bar;
    arkm_x7_usb.cap_length=arkm_xusb.cap_length;
    arkm_x7_usb.op_base=arkm_xusb.op_base;
    arkm_x7_usb.rt_base=arkm_xusb.rt_base;
    arkm_x7_usb.db_base=arkm_xusb.db_base;
    arkm_x7_usb.max_slots=arkm_xusb.max_slots;
    arkm_x7_usb.max_ports=arkm_xusb.max_ports;
    arkm_x7_usb.erst=arkm_xusb.erst;
    arkm_x7_usb.event_ring=arkm_xusb.evt_ring;
    arkm_x7_usb.event_cycle=1U;
    arkm_x7_usb.command_cycle=1U;
    arkm_x7_usb.command_index=0U;

    uint32_t hcc=*(volatile uint32_t*)((uint64_t)arkm_xusb.bar+ARKM_XHCI_HCCPARAMS1);
    arkm_x7_usb.ctx_size=(hcc&(1U<<2))?64U:32U;
    if(!arkm_x7_xhci_wait_ready(&arkm_x7_usb)) return 0;

    /* Interrupter 0 starts at RTSOFF+0x20.  Publish a valid event ring before
       running the controller so the first command completion has somewhere to go. */
    arkm_x7_erst_entry_t* er=(arkm_x7_erst_entry_t*)arkm_xusb.erst;
    er[0].base=(uint64_t)arkm_xusb.evt_ring;
    er[0].size=ARKM_X7_XHCI_EVENT_RING_SIZE;
    er[0].reserved=0U;
    __asm__ volatile("mfence" ::: "memory");
    *arkm_x7_xhci_rt(&arkm_x7_usb,0x28U)=1U; /* ERSTSZ */
    *arkm_x7_xhci_rt(&arkm_x7_usb,0x3CU)=(uint32_t)((uint64_t)arkm_xusb.evt_ring>>32);
    *arkm_x7_xhci_rt(&arkm_x7_usb,0x38U)=((uint32_t)(uint64_t)arkm_xusb.evt_ring&~0xFULL)|0x8U;
    /* Write ERSTBA low first and high last.  QEMU commits/reloads the
     * event-ring segment table when the ERSTBA high dword is written. */
    *arkm_x7_xhci_rt(&arkm_x7_usb,0x30U)=(uint32_t)(uint64_t)arkm_xusb.erst;
    __asm__ volatile("mfence" ::: "memory");
    *arkm_x7_xhci_rt(&arkm_x7_usb,0x34U)=(uint32_t)((uint64_t)arkm_xusb.erst>>32);
    __asm__ volatile("mfence" ::: "memory");

    *arkm_x7_xhci_op(&arkm_x7_usb,ARKM_XHCI_USBCMD)|=ARKM_XHCI_USBCMD_RS;
    uint32_t started=0U;
    for(uint32_t i=0;i<100000U;i++) {
        if(!(*arkm_x7_xhci_op(&arkm_x7_usb,ARKM_XHCI_USBSTS)&ARKM_XHCI_USBSTS_HCH)) {
            started=1U; break;
        }
        __asm__ volatile("pause");
    }
    if(!started) { arkm_x7_usb.last_error=0xFDU; return 0; }
    if(!arkm_x7_xhci_wait_ready(&arkm_x7_usb)) { arkm_x7_usb.last_error=0xFCU; return 0; }
    arkm_xusb.running=1U;
    arkm_xusb.ready=1U;
    hw_xhci_ready=1U;
    __asm__ volatile("mfence" ::: "memory");
    arkm_x7_usb.active=1U;
    return 1;
}

int arkm_x7_xhci_reset_port(uint32_t port,uint8_t* speed) {
    if(!arkm_x7_usb.active||port>=arkm_x7_usb.max_ports)return 0;
    volatile uint32_t* ps=(volatile uint32_t*)((uint64_t)arkm_x7_usb.bar+arkm_x7_usb.op_base+ARKM_XHCI_PORT_BASE+port*ARKM_XHCI_PORT_STRIDE);
    uint32_t v=*ps; if(!(v&ARKM_XHCI_PORT_CCS)){return 0;}
    if(speed)*speed=(uint8_t)((v&ARKM_XHCI_PORT_SPEED_MASK)>>10);
    /* Clear RW1C change bits without disturbing writable state bits. */
    const uint32_t rw1cs=(0x7FU<<17);
    const uint32_t rw=(0xFU<<5)|(1U<<9)|(0x3U<<14)|(0x7U<<25);
    *ps=(v & rw) | (v & rw1cs);
    v=*ps;
    if(v&ARKM_XHCI_PORT_PED)return 1;
    *ps=(v & rw) | ARKM_XHCI_PORT_PR;
    for(uint32_t i=0;i<500000U;i++){
        v=*ps;
        if(!(v&ARKM_XHCI_PORT_PR)){
            if(speed)*speed=(uint8_t)((v&ARKM_XHCI_PORT_SPEED_MASK)>>10);
            return (v&ARKM_XHCI_PORT_PED)!=0;
        }
        __asm__ volatile("pause");
    }
    return 0;
}

uint16_t arkm_x7_xhci_speed_mps(uint8_t speed){if(speed>=4U)return 512U;if(speed==3U)return 64U;return 8U;}

uint64_t arkm_x7_xhci_setup_packet(uint8_t rt,uint8_t req,uint16_t value,uint16_t index,uint16_t len){return (uint64_t)rt|((uint64_t)req<<8)|((uint64_t)value<<16)|((uint64_t)index<<32)|((uint64_t)len<<48);}

int arkm_x7_xhci_control(arkm_x7_usb_host_t* h,arkm_x7_usb_device_t* d,uint8_t slot,uint16_t mps0,uint8_t rt,uint8_t req,uint16_t value,uint16_t index,void* data,uint16_t len) {
    /* DMA must never target the caller's stack buffer (the only caller
     * passes stack arrays): the TRB remains in the persistent EP0 ring
     * after this returns, and a timed-out transfer could otherwise write
     * to reused stack. Use a static bounce buffer; the sole caller runs
     * under arkm_x7_usb_lock during enumeration, serialising its use. */
    static uint8_t control_bounce[ARKM_X7_XHCI_MAX_CONFIG];
    uint8_t* dma_buf = (uint8_t*)data;
    if(h) h->last_transfer_cc=0xFFU;
    if (!d || !h) return 0;
    if (len) {
        if (!data || len > sizeof(control_bounce)) return 0;
        if (!(rt & 0x80U)) memcpy(control_bounce, data, len);
        dma_buf = control_bounce;
        if (!arkm_iommu_prepare_dma((uint8_t)arkm_xusb.bus,
                                (uint8_t)arkm_xusb.slot,
                                (uint8_t)arkm_xusb.func,
                                (uint64_t)(uintptr_t)dma_buf, len, 3U, NULL))
            return 0;
    }
    arkm_x7_trb_t* r = (arkm_x7_trb_t*)d->ep0_ring;
    if (!r || !h->active) return 0;
    uint16_t idx=d->ep0_index;
    if(idx>ARKM_X7_USB_TRBS-4U){
        arkm_x7_xhci_wrap_ring(r,&d->ep0_cycle);
        idx=0;
    }
    arkm_x7_trb_t* setup=&r[idx]; arkm_x7_trb_t* data_t=len?&r[idx+1U]:NULL; arkm_x7_trb_t* status_t=&r[idx+(len?2U:1U)];
    memset(setup,0,sizeof(*setup)); if(data_t)memset(data_t,0,sizeof(*data_t)); memset(status_t,0,sizeof(*status_t));
    uint64_t sp=arkm_x7_xhci_setup_packet(rt,req,value,index,len);
    uint32_t trt=len ? ((rt&0x80U)?3U:2U) : 0U;
    setup->parameter_lo=(uint32_t)sp; setup->parameter_hi=(uint32_t)(sp>>32);
    /* Setup Stage TRB always carries the eight-byte USB setup packet. */
    setup->status=8U;
    setup->control=((uint32_t)d->ep0_cycle&1U)|(ARKM_X7_XHCI_TRB_SETUP<<10)|((trt&3U)<<16)|(1U<<6)|((len||1U)?(1U<<4):0U);
    if(data_t){
        data_t->parameter_lo=(uint32_t)(uint64_t)dma_buf; data_t->parameter_hi=(uint32_t)((uint64_t)dma_buf>>32); data_t->status=len&0x1FFFFU;
        data_t->control=((uint32_t)d->ep0_cycle&1U)|(ARKM_X7_XHCI_TRB_DATA<<10)|(1U<<4)|((rt&0x80U)?(1U<<16):0U);
    }
    uint32_t status_dir=0U;
    if(len && !(rt&0x80U)) status_dir=1U<<16;
    if(!len) status_dir=1U<<16;
    status_t->control=((uint32_t)d->ep0_cycle&1U)|(ARKM_X7_XHCI_TRB_STATUS<<10)|status_dir|(1U<<5);
    d->ep0_index=(uint16_t)(idx+(len?3U:2U));
    __asm__ volatile("mfence" ::: "memory");
    if(d->ep0_index>=ARKM_X7_USB_TRBS-1U){
        arkm_x7_xhci_wrap_ring(r,&d->ep0_cycle);
        d->ep0_index=0;
    }
    *arkm_x7_xhci_db(h,slot)=ARKM_X7_XHCI_EP0_DCI; (void)mps0;
    for(uint32_t spin=0;spin<300000U;spin++){
        arkm_x7_trb_t e; if(!arkm_x7_xhci_next_event(h,&e)){__asm__ volatile("pause");continue;}
        uint32_t et=(e.control>>10)&0x3FU;
        if(et==ARKM_XHCI_TRB_TRANSFER_EVT&&((e.control>>24)&0xFFU)==slot) {
            h->last_transfer_cc=(uint8_t)((e.status>>24)&0xFFU);
            if(h->last_transfer_cc==ARKM_X7_XHCI_CC_SUCCESS) {
                if(len && (rt&0x80U)) memcpy(data, control_bounce, len);
                return 1;
            }
            return 0;
        }
    }
    h->last_transfer_cc=0xFEU; /* No matching transfer event before timeout. */
    return 0;
}

int arkm_x7_xhci_enable_slot(uint8_t* slot_out) {
    if(!slot_out || !arkm_x7_usb.active) return 0;
    if(!arkm_x7_xhci_command(&arkm_x7_usb,0,0,ARKM_X7_XHCI_TRB_ENABLE_SLOT<<10,0)) return 0;
    if(arkm_x7_usb.last_command_slot==0 || arkm_x7_usb.last_command_slot>arkm_x7_usb.max_slots) return 0;
    *slot_out=arkm_x7_usb.last_command_slot;
    return 1;
}

int arkm_x7_xhci_address_device(uint8_t slot,uint8_t port,uint8_t speed,uint32_t dev_index) {
    if (dev_index >= 4U) return 0;
    arkm_x7_usb_device_t* d = &arkm_x7_usb.devs[dev_index];
    memset(d, 0, sizeof(*d));
    d->active = 1;
    d->slot = slot;
    d->port = port;
    d->speed = speed;
    d->endpoint_packet = arkm_x7_xhci_speed_mps(speed);
    d->ep_dci = 1;
    d->config_value = 0;
    d->input_ctx=pmm_alloc_page();d->output_ctx=pmm_alloc_page();d->ep0_ring=pmm_alloc_page();
    if(!d->input_ctx||!d->output_ctx||!d->ep0_ring){if(d->input_ctx)pmm_free_page(d->input_ctx);if(d->output_ctx)pmm_free_page(d->output_ctx);if(d->ep0_ring)pmm_free_page(d->ep0_ring);memset(d,0,sizeof(*d));return 0;}
    memset(d->input_ctx,0,PAGE_SIZE);memset(d->output_ctx,0,PAGE_SIZE);arkm_x7_xhci_ring_link((arkm_x7_trb_t*)d->ep0_ring);d->ep0_index=0;d->ep0_cycle=1;d->input_phys=(uint64_t)d->input_ctx;d->output_phys=(uint64_t)d->output_ctx;d->ep0_ring_phys=(uint64_t)d->ep0_ring;
    if (!arkm_iommu_prepare_dma((uint8_t)arkm_xusb.bus, (uint8_t)arkm_xusb.slot,
                                (uint8_t)arkm_xusb.func, d->input_phys, PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma((uint8_t)arkm_xusb.bus, (uint8_t)arkm_xusb.slot,
                                (uint8_t)arkm_xusb.func, d->output_phys, PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma((uint8_t)arkm_xusb.bus, (uint8_t)arkm_xusb.slot,
                                (uint8_t)arkm_xusb.func, d->ep0_ring_phys, PAGE_SIZE, 3U, NULL)) {
        pmm_free_page(d->input_ctx);pmm_free_page(d->output_ctx);pmm_free_page(d->ep0_ring);memset(d,0,sizeof(*d));return 0;
    }
    *(uint64_t*)((uint8_t*)arkm_xusb.dcbaa+(uint32_t)slot*8U)=(uint64_t)d->output_ctx;
    uint8_t* in=(uint8_t*)d->input_ctx;uint32_t cs=arkm_x7_usb.ctx_size;uint32_t* ctrl=(uint32_t*)in;ctrl[1]=0x3U;uint32_t* sc=(uint32_t*)(in+cs);sc[0]=((uint32_t)speed<<20)|(1U<<27);sc[1]=((uint32_t)port<<16);uint32_t* ep=(uint32_t*)(in+cs*2U);ep[0]=(3U<<1)|(4U<<3);ep[1]=((uint32_t)d->endpoint_packet<<16);ep[2]=(uint32_t)d->ep0_ring_phys|1U;ep[3]=(uint32_t)(d->ep0_ring_phys>>32);ep[4]=8U;
    if(!arkm_x7_xhci_command(&arkm_x7_usb,d->input_phys,0,(ARKM_X7_XHCI_TRB_ADDRESS<<10)|((uint32_t)slot<<24),slot)) { pmm_free_page(d->input_ctx);pmm_free_page(d->output_ctx);pmm_free_page(d->ep0_ring);memset(d,0,sizeof(*d));return 0; }
    pmm_free_page(d->input_ctx);d->input_ctx=NULL;d->input_phys=0;return 1;
}

uint8_t arkm_x7_xhci_find_hid_endpoint(uint8_t* cfg,uint16_t len,uint8_t* intf,uint8_t* proto,uint8_t* cfgval,uint8_t* epaddr,uint16_t* mps,uint8_t* interval) {
    uint16_t off=0; uint8_t cur=0,curproto=0,curclass=0,cursub=0,curif=0; uint8_t curcfg=cfg[5];
    while(off+2<=len){uint8_t dl=cfg[off],dt=cfg[off+1];if(dl<2||off+dl>len)break;if(dt==4&&dl>=9){curif=cfg[off+2];curclass=cfg[off+5];cursub=cfg[off+6];curproto=cfg[off+7];}else if(dt==5&&dl>=7&&curclass==ARKM_X7_USB_CLASS_HID&&cursub==ARKM_X7_USB_SUBCLASS_BOOT&&(curproto==ARKM_X7_USB_PROTO_KBD||curproto==ARKM_X7_USB_PROTO_MOUSE)&& (cfg[off+2]&0x80U) && ((cfg[off+3]&0x03U)==ARKM_X7_USB_EP_INT)){*intf=curif;*proto=curproto;*cfgval=curcfg;*epaddr=cfg[off+2];*mps=(uint16_t)cfg[off+4]|((uint16_t)cfg[off+5]<<8);*interval=cfg[off+6];return 1;}off=(uint16_t)(off+dl);}
    (void)cur; return 0;
}

uint8_t arkm_x7_xhci_interval_field(uint8_t speed,uint8_t usb_interval) {
    if(usb_interval==0U) usb_interval=1U;
    if(speed>=3U) {
        if(usb_interval>16U) usb_interval=16U;
        return usb_interval;
    }
    /* LS/FS bInterval is expressed in milliseconds; xHCI uses powers of two
     * 125-us microframes. Round upward so the host never schedules faster than
     * the device's advertised interval. */
    uint32_t uf=(uint32_t)usb_interval*8U;
    uint8_t e=3U; uint32_t p=8U;
    while(p<uf && e<16U){p<<=1; e++;}
    return e;
}

int arkm_x7_xhci_configure_hid(uint32_t dev_index) {
    if(dev_index>=4U)return 0;
    arkm_x7_usb_device_t* d=&arkm_x7_usb.devs[dev_index];
    arkm_x7_usb.hid_fail_step=0U;
    if(!d->output_ctx){arkm_x7_usb.hid_fail_step=1U;return 0;}

    uint8_t desc[ARKM_X7_XHCI_MAX_CONFIG];
    memset(desc,0,sizeof(desc));
    arkm_x7_usb.hid_fail_step=2U; /* GET_DEVICE_DESCRIPTOR */
    if(!arkm_x7_xhci_control(&arkm_x7_usb,d,d->slot,d->endpoint_packet,0x80,6,0x0100,0,desc,18))return 0;

    uint8_t cfg9[9];
    memset(cfg9,0,sizeof(cfg9));
    arkm_x7_usb.hid_fail_step=3U; /* GET_CONFIGURATION_DESCRIPTOR header */
    if(!arkm_x7_xhci_control(&arkm_x7_usb,d,d->slot,d->endpoint_packet,0x80,6,0x0200,0,cfg9,9))return 0;
    uint16_t total=(uint16_t)cfg9[2]|((uint16_t)cfg9[3]<<8);
    if(total<9U||total>ARKM_X7_XHCI_MAX_CONFIG){arkm_x7_usb.hid_fail_step=4U;return 0;}

    memset(desc,0,sizeof(desc));
    arkm_x7_usb.hid_fail_step=5U; /* GET_CONFIGURATION_DESCRIPTOR full */
    if(!arkm_x7_xhci_control(&arkm_x7_usb,d,d->slot,d->endpoint_packet,0x80,6,0x0200,0,desc,total))return 0;

    uint8_t intf=0,proto=0,cfgv=0,epa=0,interval=0;
    uint16_t mps=0;
    arkm_x7_usb.hid_fail_step=6U; /* Parse boot HID interrupt-IN endpoint */
    if(!arkm_x7_xhci_find_hid_endpoint(desc,total,&intf,&proto,&cfgv,&epa,&mps,&interval))return 0;

    arkm_x7_usb.hid_fail_step=7U; /* SET_CONFIGURATION */
    if(!arkm_x7_xhci_control(&arkm_x7_usb,d,d->slot,d->endpoint_packet,0x00,9,cfgv,0,NULL,0))return 0;
    arkm_x7_usb.hid_fail_step=8U; /* HID SET_PROTOCOL (boot protocol) */
    if(!arkm_x7_xhci_control(&arkm_x7_usb,d,d->slot,d->endpoint_packet,0x21,0x0B,0,intf,NULL,0))return 0;
    arkm_x7_usb.hid_fail_step=9U; /* HID SET_IDLE */
    if(!arkm_x7_xhci_control(&arkm_x7_usb,d,d->slot,d->endpoint_packet,0x21,0x0A,0,intf,NULL,0))return 0;

    d->interface_number=intf;d->interface_protocol=proto;d->endpoint_address=epa;
    d->endpoint_packet=mps?mps:8;d->interval=interval?interval:1;
    d->ep_dci=(uint8_t)(((epa&0x0FU)*2U)+((epa&0x80U)?1U:0U));
    arkm_x7_usb.hid_fail_step=10U; /* Allocate HID endpoint resources */
    d->input_ctx=pmm_alloc_page();d->hid_ring=pmm_alloc_page();d->report=pmm_alloc_page();
    if(!d->input_ctx||!d->hid_ring||!d->report){
        if(d->input_ctx)pmm_free_page(d->input_ctx);
        if(d->hid_ring)pmm_free_page(d->hid_ring);
        if(d->report)pmm_free_page(d->report);
        d->input_ctx=d->hid_ring=d->report=NULL;
        return 0;
    }
    memset(d->input_ctx,0,PAGE_SIZE);arkm_x7_xhci_ring_link((arkm_x7_trb_t*)d->hid_ring);
    d->hid_index=0;d->hid_cycle=1;memset(d->report,0,PAGE_SIZE);
    d->hid_ring_phys=(uint64_t)d->hid_ring;d->report_phys=(uint64_t)d->report;
    if (!arkm_iommu_prepare_dma((uint8_t)arkm_xusb.bus, (uint8_t)arkm_xusb.slot,
                                (uint8_t)arkm_xusb.func, (uint64_t)d->input_ctx,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma((uint8_t)arkm_xusb.bus, (uint8_t)arkm_xusb.slot,
                                (uint8_t)arkm_xusb.func, d->hid_ring_phys,
                                PAGE_SIZE, 3U, NULL) ||
        !arkm_iommu_prepare_dma((uint8_t)arkm_xusb.bus, (uint8_t)arkm_xusb.slot,
                                (uint8_t)arkm_xusb.func, d->report_phys,
                                PAGE_SIZE, 3U, NULL)) {
        pmm_free_page(d->input_ctx);pmm_free_page(d->hid_ring);pmm_free_page(d->report);
        d->input_ctx=d->hid_ring=d->report=NULL;return 0;
    }

    uint32_t cs=arkm_x7_usb.ctx_size;
    uint32_t* ctrl=(uint32_t*)d->input_ctx;
    ctrl[1]=1U|(1U<<d->ep_dci);
    uint32_t* sc=(uint32_t*)((uint8_t*)d->input_ctx+cs);
    /* Configure Endpoint must retain the Slot Context produced by Address Device. */
    memcpy(sc,d->output_ctx,cs);
    sc[0]=(sc[0]&~(0x1FU<<27))|((uint32_t)d->ep_dci<<27);
    uint32_t* ec=(uint32_t*)((uint8_t*)d->input_ctx+cs*(1U+d->ep_dci));
    uint8_t xint=arkm_x7_xhci_interval_field(d->speed,d->interval);
    uint32_t eptype=(d->endpoint_address&0x80U)?7U:3U;
    ec[0]=(uint32_t)xint<<16;
    ec[1]=((uint32_t)d->endpoint_packet<<16)|(3U<<1)|(eptype<<3);
    ec[2]=(uint32_t)d->hid_ring_phys|1U;
    ec[3]=(uint32_t)(d->hid_ring_phys>>32);
    ec[4]=(uint32_t)d->endpoint_packet|((uint32_t)d->endpoint_packet<<16);

    arkm_x7_usb.hid_fail_step=11U; /* CONFIGURE_ENDPOINT command */
    if(!arkm_x7_xhci_command(&arkm_x7_usb,(uint64_t)d->input_ctx,0,(ARKM_X7_XHCI_TRB_CONFIG_EP<<10)|((uint32_t)d->slot<<24),d->slot)){
        pmm_free_page(d->input_ctx);pmm_free_page(d->hid_ring);pmm_free_page(d->report);
        d->input_ctx=d->hid_ring=d->report=NULL;return 0;
    }
    pmm_free_page(d->input_ctx);d->input_ctx=NULL;d->configured=1;
    arkm_x7_usb.hid_fail_step=0U;
    return 1;
}

void arkm_x7_usb_keyboard_emit(uint8_t code,uint8_t mods) {
    static uint8_t caps_lock = 0;
    char c = 0;
    const int shifted = (mods & 0x22U) != 0U;
    const int ctrl = (mods & 0x11U) != 0U;
    const int alt = (mods & 0x44U) != 0U;
    uint16_t modifiers = (uint16_t)((shifted ? 1U : 0U) |
                                    (ctrl ? 2U : 0U) |
                                    (alt ? 4U : 0U));

    /* USB HID Usage IDs differ from PS/2 set-1 scan codes. Handle vertical
     * arrows before character translation, which intentionally ignores them. */
    if ((code == 0x52U || code == 0x51U) && !ctrl && !alt) {
        (void)kernel_scroll_active_vertical(code == 0x52U ? -1 : 1);
        return;
    }

    if (code == 0x39U) { caps_lock ^= 1U; return; }
    if (code >= 0x04U && code <= 0x1DU) {
        c = (char)('a' + (code - 0x04U));
        if (shifted ^ (caps_lock != 0U)) c = (char)(c - 'a' + 'A');
    } else if (code >= 0x1EU && code <= 0x26U) {
        static const char digits[] = "123456789";
        static const char shifted_digits[] = "!@#$%^&*(";
        c = shifted ? shifted_digits[code - 0x1EU] : digits[code - 0x1EU];
    } else if (code == 0x27U) {
        c = shifted ? ')' : '0';
    } else {
        switch (code) {
            case 0x28: c = '\n'; break; /* Enter */
            case 0x29: c = 27; break;    /* Escape */
            case 0x2A: c = '\b'; break;  /* Backspace */
            case 0x2B: c = '\t'; break;  /* Tab */
            case 0x2C: c = ' '; break;
            case 0x2D: c = shifted ? '_' : '-'; break;
            case 0x2E: c = shifted ? '+' : '='; break;
            case 0x2F: c = shifted ? '{' : '['; break;
            case 0x30: c = shifted ? '}' : ']'; break;
            case 0x31: c = shifted ? '|' : '\\'; break;
            case 0x32: c = shifted ? '~' : '#'; break;
            case 0x33: c = shifted ? ':' : ';'; break;
            case 0x34: c = shifted ? '"' : '\''; break;
            case 0x35: c = shifted ? '~' : '`'; break;
            case 0x36: c = shifted ? '<' : ','; break;
            case 0x37: c = shifted ? '>' : '.'; break;
            case 0x38: c = shifted ? '?' : '/'; break;
            default: return;
        }
    }

    if (window_is_app(active_window_id)) {
        send_key_event_to_active_service(code, modifiers, (uint8_t)c);
    } else if (active_window_id == 0) {
        /* Keyboard input follows the live prompt after the user has scrolled up. */
        console_scroll_to_bottom();
        uint32_t console_w = windows[0].w;
        if (c == '\n') {
            cmd_buffer[cmd_idx] = '\0';
            execute_command(cmd_buffer);
        } else if (c == '\b') {
            if (cmd_idx > 0U) {
                cmd_idx--;
                cmd_buffer[cmd_idx] = '\0';
                cursor_x -= 16U;
                draw_rect(cursor_x, cursor_y, 16, 16, 20, 25, 30);
            }
        } else if (c == '\t') {
            for (uint32_t i = 0; i < 4U && cmd_idx < 255U; i++) {
                cmd_buffer[cmd_idx++] = ' ';
                draw_char(cursor_x, cursor_y, ' ', 0, 255, 255);
                cursor_x += 16U;
            }
        } else if (c != 0 && (uint8_t)c != 27U && cmd_idx < 255U) {
            cmd_buffer[cmd_idx++] = c;
            cmd_buffer[cmd_idx] = '\0';
            draw_char(cursor_x, cursor_y, c, 0, 255, 255);
            cursor_x += 16U;
            if (cursor_x >= console_w - 40U) {
                cursor_x = 20U;
                shell_newline();
            }
        }
    }
    if (active_window_id == WINDOW_SPECIAL_CONSOLE) {
        compositor_mark_damage((int)cursor_x - 16, (int)cursor_y, 34, 16);
    } else {
        compositor_mark_full_dirty();
    }
    if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
}

void arkm_x7_usb_keyboard_process_report(const uint8_t* report,uint32_t len) {
    static uint8_t previous[6];
    static uint8_t first_key_logged = 0;
    if(!report||len<8U)return;
    const uint8_t mods=report[0];
    for(uint32_t i=2;i<8U;i++){
        uint8_t code=report[i];
        if(!code)continue;
        int seen=0;
        for(uint32_t j=0;j<6U;j++)if(previous[j]==code){seen=1;break;}
        if(!seen) {
            if (!first_key_logged) {
                qemu_serial_write("[ARKM-HID] first keyboard usage received\n");
                first_key_logged = 1U;
            }
            arkm_x7_usb_keyboard_emit(code,mods);
        }
    }
    memcpy(previous,&report[2],6);
}

int arkm_x7_xhci_submit_hid(uint32_t dev_index) {
    if(dev_index>=4U) return 0;
    arkm_x7_usb_device_t* d=&arkm_x7_usb.devs[dev_index];
    if(!d->configured || d->pending_transfer || !d->hid_ring || !d->report) return 0;
    uint16_t idx=d->hid_index;
    arkm_x7_trb_t* ring=(arkm_x7_trb_t*)d->hid_ring;
    if(idx>=ARKM_X7_USB_TRBS-1U) {
        arkm_x7_xhci_wrap_ring(ring,&d->hid_cycle);
        idx=0U;
    }
    arkm_x7_trb_t* trb=&ring[idx];
    memset(trb,0,sizeof(*trb));
    trb->parameter_lo=(uint32_t)d->report_phys;
    trb->parameter_hi=(uint32_t)(d->report_phys>>32);
    trb->status=d->endpoint_packet&0x1FFFFU;
    trb->control=((uint32_t)d->hid_cycle&1U)|
                 (ARKM_X7_XHCI_TRB_NORMAL<<10)|(1U<<5)|(1U<<2);
    d->hid_index=(uint16_t)(idx+1U);
    d->pending_transfer=1U;
    __asm__ volatile("mfence" ::: "memory");
    *arkm_x7_xhci_db(&arkm_x7_usb,d->slot)=d->ep_dci;
    return 1;
}

void arkm_x7_xhci_poll_hid(void) {
    static uint8_t first_transfer_logged = 0;
    __sync_fetch_and_add(&arkm_x7_hid_pollers,1U);
    if(!arkm_x7_usb.active){__sync_fetch_and_sub(&arkm_x7_hid_pollers,1U);return;}
    /* Drain bounded batches. Every completion is identified by both slot and
     * endpoint; a slot's EP0/other-endpoint event must not retire its HID TD. */
    for(uint32_t evn=0;evn<8U;evn++){
        arkm_x7_trb_t e;
        if(!arkm_x7_xhci_next_event(&arkm_x7_usb,&e)) break;
        uint32_t et=(e.control>>10)&0x3FU;
        if(et!=ARKM_XHCI_TRB_TRANSFER_EVT) continue;
        uint8_t event_slot=(uint8_t)((e.control>>24)&0xFFU);
        uint8_t event_ep=(uint8_t)((e.control>>16)&0x1FU);
        uint32_t cc=(e.status>>24)&0xFFU;
        __atomic_fetch_add(&arkm_x7_usb.transfer_event_count,1U,__ATOMIC_RELAXED);
        arkm_x7_usb.last_event_slot=event_slot;
        arkm_x7_usb.last_event_endpoint=event_ep;
        arkm_x7_usb.last_event_cc=(uint8_t)cc;
        if(cc!=ARKM_X7_XHCI_CC_SUCCESS)
            __atomic_fetch_add(&arkm_x7_usb.transfer_event_failures,1U,__ATOMIC_RELAXED);

        int matched_slot=0;
        int matched_hid_endpoint=0;
        for(uint32_t i=0;i<arkm_x7_usb.device_count && i<4U;i++){
            arkm_x7_usb_device_t* d=&arkm_x7_usb.devs[i];
            if(!d->configured || d->slot!=event_slot) continue;
            matched_slot=1;
            if(event_ep!=d->ep_dci) {
                __atomic_fetch_add(&arkm_x7_usb.transfer_endpoint_mismatches,1U,__ATOMIC_RELAXED);
                /* This completion is not for this device's interrupt-IN TD. */
                continue;
            }
            matched_hid_endpoint=1;
            if(cc==ARKM_X7_XHCI_CC_SUCCESS){
                if (!first_transfer_logged) {
                    qemu_serial_write("[ARKM-HID] first interrupt transfer completed\n");
                    first_transfer_logged = 1U;
                }
                if(d->interface_protocol==ARKM_X7_USB_PROTO_KBD){
                    arkm_xusb_hid_keyboard((const uint8_t*)d->report,d->endpoint_packet);
                    arkm_x7_usb_keyboard_process_report((const uint8_t*)d->report,d->endpoint_packet);
                }else if(d->interface_protocol==ARKM_X7_USB_PROTO_MOUSE){
                    __atomic_fetch_add(&arkm_x7_usb.mouse_transfer_completions,1U,__ATOMIC_RELAXED);
                    arkm_x7_hid_mouse_apply((const uint8_t*)d->report,d->endpoint_packet);
                }
            } else {
                arkm_x7_usb.last_transfer_cc=(uint8_t)cc;
                if(d->interface_protocol==ARKM_X7_USB_PROTO_MOUSE)
                    __atomic_fetch_add(&arkm_x7_usb.mouse_transfer_failures,1U,__ATOMIC_RELAXED);
            }
            d->pending_transfer=0U;
            (void)arkm_x7_xhci_submit_hid(i);
            break;
        }
        if(!matched_slot)
            __atomic_fetch_add(&arkm_x7_usb.unknown_transfer_events,1U,__ATOMIC_RELAXED);
        (void)matched_hid_endpoint;
    }
    for(uint32_t i=0;i<arkm_x7_usb.device_count && i<4U;i++)
        if(arkm_x7_usb.devs[i].configured && !arkm_x7_usb.devs[i].pending_transfer)
            (void)arkm_x7_xhci_submit_hid(i);
    __sync_fetch_and_sub(&arkm_x7_hid_pollers,1U);
}

void arkm_x7_xhci_release_devices(void) {
    for(uint32_t i=0;i<4U;i++) {
        arkm_x7_usb_device_t* d=&arkm_x7_usb.devs[i];
        if(d->input_ctx) pmm_free_page(d->input_ctx);
        if(d->output_ctx) pmm_free_page(d->output_ctx);
        if(d->ep0_ring) pmm_free_page(d->ep0_ring);
        if(d->hid_ring) pmm_free_page(d->hid_ring);
        if(d->report) pmm_free_page(d->report);
        memset(d,0,sizeof(*d));
    }
}

int arkm_x7_xhci_enumerate(void) {
    uint64_t irq; arkm_lock_irqsave(&arkm_x7_usb_lock,&irq); int result=0;

    /* Make enumeration idempotent.  The boot path may already have configured
     * the USB devices before a shell user invokes USB ENUM.  Do not tear down
     * an active controller, stop the timer-driven HID poller, or free DMA pages
     * just to rediscover devices which are already configured and polling. */
    if (__atomic_load_n(&arkm_x7_usb.active,__ATOMIC_SEQ_CST) &&
        arkm_xusb.ready && arkm_xusb.running && arkm_x7_usb.device_count>0U) {
        uint32_t usable_devices=0U;
        for(uint32_t i=0;i<arkm_x7_usb.device_count && i<4U;i++) {
            arkm_x7_usb_device_t* d=&arkm_x7_usb.devs[i];
            if(d->active && d->configured && d->hid_ready && d->slot!=0U &&
               d->ep_dci!=0U && d->hid_ring && d->report) usable_devices++;
        }
        if(usable_devices==arkm_x7_usb.device_count) {
            arkm_x7_usb.last_error=0U;
            result=1;
            goto out;
        }
    }

    __atomic_store_n(&arkm_x7_usb.active,0U,__ATOMIC_SEQ_CST);
    uint32_t pollers_drained=0U;
    for(uint32_t i=0;i<500000U;i++) {
        if(__sync_fetch_and_add(&arkm_x7_hid_pollers,0U)==0U) { pollers_drained=1U; break; }
        __asm__ volatile("pause");
    }
    if(!pollers_drained) { arkm_x7_usb.last_error=6U; goto out; }
    if(arkm_xusb.bar && !arkm_xusb_free()) { arkm_x7_usb.last_error=5U; goto out; }
    arkm_x7_xhci_release_devices();
    memset(&arkm_x7_usb,0,sizeof(arkm_x7_usb));
    {
        uint8_t b=0,s=0,f=0;uint64_t bar=0;uint16_t vend=0,dev=0;uint8_t cmd=0;
        /* X7 is the sole owner of xHCI reset/ring initialization. */
        /* Previous controller was halted/freed above after the poller drained. */
        int found=arkm_x7_find_pci(0x0CU,0x03U,0x30U,&b,&s,&f,&bar);
        if(!found) found=arkm_x8_find_pci_relaxed(0x0CU,0x03U,0x30,&b,&s,&f,&bar,&vend,&dev,&cmd);
        if(!found) found=arkm_x8_find_pci_relaxed(0x0CU,0x03U,-1,&b,&s,&f,&bar,&vend,&dev,&cmd);
        if(!found){arkm_x7_usb.last_error=1;goto out;}
        if(!bar) bar=arkm_x_pci_find_mmio_bar(b,s,f);
        if(!bar){arkm_x7_usb.last_error=4;goto out;}
        if(arkm_xusb_init(b,s,f,bar)!=0){arkm_x7_usb.last_error=2;goto out;}
    }
    if(!arkm_x7_xhci_setup_runtime()){if(!arkm_x7_usb.last_error)arkm_x7_usb.last_error=3U;goto out;}
    for(uint32_t p=0;p<arkm_x7_usb.max_ports && arkm_x7_usb.device_count<4U;p++){
        volatile uint32_t* ps=(volatile uint32_t*)((uint64_t)arkm_x7_usb.bar+arkm_x7_usb.op_base+ARKM_XHCI_PORT_BASE+p*ARKM_XHCI_PORT_STRIDE);
        if(*ps & ARKM_XHCI_PORT_CCS) arkm_x7_usb.connected_ports++;
        uint8_t speed=0; if(!arkm_x7_xhci_reset_port(p,&speed))continue;
        uint32_t di=arkm_x7_usb.device_count; uint8_t slot=0;
        if(!arkm_x7_xhci_enable_slot(&slot)) { arkm_x7_usb.last_error=10; continue; }
        if(!arkm_x7_xhci_address_device(slot,(uint8_t)(p+1U),speed,di)) { arkm_x7_usb.last_error=11; continue; }
        if(!arkm_x7_xhci_configure_hid(di)) { arkm_x7_usb.last_error=12; continue; }
        arkm_x7_usb.devs[di].hid_ready=1U;
        arkm_x7_usb.device_count++;
        result=1;
    }
out:
    /* Submit interrupt-IN reports only after enumeration has finished all EP0
     * transactions. Keeping EP0 and HID event consumers from overlapping
     * prevents a later descriptor/control request from stealing a mouse event. */
    if(arkm_x7_usb.active && arkm_xusb.ready && arkm_xusb.running) {
        for(uint32_t i=0;i<arkm_x7_usb.device_count && i<4U;i++) {
            arkm_x7_usb_device_t* d=&arkm_x7_usb.devs[i];
            if(d->configured && d->hid_ready && !d->pending_transfer)
                (void)arkm_x7_xhci_submit_hid(i);
        }
    }
    arkm_unlock_irqrestore(&arkm_x7_usb_lock,irq);
    qemu_serial_write("[ARKM xHCI] enumeration summary\n");
    arkm_x7_serial_u32("  controller_ready=", arkm_xusb.ready ? 1U : 0U);
    arkm_x7_serial_u32("  root_ports=", arkm_x7_usb.max_ports);
    arkm_x7_serial_u32("  connected_ports=", arkm_x7_usb.connected_ports);
    arkm_x7_serial_u32("  hid_devices=", arkm_x7_usb.device_count);
    arkm_x7_serial_u32("  error_stage=", arkm_x7_usb.last_error);
    arkm_x7_serial_u32("  init_fail_stage=", arkm_xusb_init_fail_stage);
    arkm_x7_serial_u32("  init_bar=", arkm_xusb_init_diag_bar);
    arkm_x7_serial_u32("  init_cap_length=", arkm_xusb_init_diag_cap);
    arkm_x7_serial_u32("  init_hcsparams1=", arkm_xusb_init_diag_hcs);
    arkm_x7_serial_u32("  init_cmd=", arkm_xusb_init_diag_cmd);
    arkm_x7_serial_u32("  init_usbsts=", arkm_xusb_init_diag_sts);
    arkm_x7_serial_u32("  init_config=", arkm_xusb_init_diag_cfg);
    arkm_x7_serial_u32("  hid_fail_step=", arkm_x7_usb.hid_fail_step);
    arkm_x7_serial_u32("  last_transfer_cc=", arkm_x7_usb.last_transfer_cc);
    /* Command-level telemetry is kept separately because error_stage=10 can
     * otherwise overwrite the Enable Slot completion code or timeout. */
    arkm_x7_serial_u32("  command_completion_code=", arkm_x7_usb.last_command_cc);
    arkm_x7_serial_u32("  command_completion_slot=", arkm_x7_usb.last_command_completion_slot);
    arkm_x7_serial_u32("  command_timed_out=", arkm_x7_usb.last_command_timeout);
    arkm_x7_serial_u32("  command_ring_index=", arkm_x7_usb.command_index);
    arkm_x7_serial_u32("  max_slots_register=", arkm_x7_usb.max_slots);
    if(arkm_x7_usb.bar) {
        volatile uint32_t* usbsts=(volatile uint32_t*)(arkm_x7_usb.bar+arkm_x7_usb.op_base+ARKM_XHCI_USBSTS);
        volatile uint32_t* cfg=(volatile uint32_t*)(arkm_x7_usb.bar+arkm_x7_usb.op_base+ARKM_XHCI_CONFIG);
        volatile uint32_t* crlo=(volatile uint32_t*)(arkm_x7_usb.bar+arkm_x7_usb.op_base+0x18U);
        volatile uint32_t* crhi=(volatile uint32_t*)(arkm_x7_usb.bar+arkm_x7_usb.op_base+0x1CU);
        arkm_x7_serial_u32("  usbsts_register=", *usbsts);
        arkm_x7_serial_u32("  config_register=", *cfg);
        arkm_x7_serial_u32("  crcr_low=", *crlo);
        arkm_x7_serial_u32("  crcr_high=", *crhi);
    }
    return result;
}
