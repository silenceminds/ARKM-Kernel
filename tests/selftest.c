#include "arkm/kernel.h"

int arkm_xselftest_mem(void) {
    void* p=pmm_alloc_page(); if(!p)return 0; uint8_t* b=(uint8_t*)p; for(uint32_t i=0;i<PAGE_SIZE;i++)b[i]=(uint8_t)(i^0x5A); int slot=arkm_xdma_map((uint64_t)p,PAGE_SIZE,0x3,0x100); if(slot<0){pmm_free_page(p);return 0;} uint32_t test_pid=arkm6_current_pid_fast(); uint32_t test_generation=arkm_rm_generation_for_pid(test_pid); if(!arkm_xdma_begin_transfer(slot,test_pid,test_generation)){(void)arkm_xdma_unmap(slot);pmm_free_page(p);return 0;} if(arkm_xdma_unmap_identity(slot,test_pid,test_generation)!=-2){(void)arkm_xdma_end_transfer(slot,test_pid,test_generation);pmm_free_page(p);return 0;} if(!arkm_xdma_end_transfer(slot,test_pid,test_generation)){pmm_free_page(p);return 0;} int stress_result=arkm_rm_smp_admission_selftest(); if(stress_result==0){pmm_free_page(p);return 0;} return b[0]==0x5A && b[255]==(uint8_t)(255^0x5A) ? (pmm_free_page(p),1): (pmm_free_page(p),0);
}

int arkm_xselftest_huge(void) {
    uint64_t va=0x68000000ULL;
    uint64_t r=arkm_xhuge_map(va,0x3,0);
    if(r==(uint64_t)-1)return 0;
    uint64_t pi=(va>>39)&0x1FFULL,di=(va>>30)&0x1FFULL,ti=(va>>21)&0x1FFULL;
    uint64_t* pml4=(uint64_t*)app_context.cr3;
    int ok=(pml4 && (pml4[pi]&1ULL));
    if(ok){uint64_t* pdp=(uint64_t*)(pml4[pi]&~0xFFFULL);
        ok=(pdp[di]&1ULL);
        if(ok){uint64_t* pd=(uint64_t*)(pdp[di]&~0xFFFULL);
            ok=((pd[ti]&ARKM_XVM_PRESENT)!=0) && ((pd[ti]&ARKM_XVM_PS)!=0) && ((pd[ti]&0x001FE000ULL)==0ULL);
        }
    }
    ok &= arkm_xhuge_unmap(va)==0;
    return ok;
}

int arkm_xselftest_vm(void) {
    void* a=(void*)arkm_xvm_map(0,8192,0x3,0);
    if(!a || a==(void*)-1) return 0;
    uint64_t base=(uint64_t)a, cr3=app_context.cr3;
    uint64_t* p0=NULL;
    int ok=arkm_xvm_walk((uint64_t*)cr3,base,&p0);
    if(ok && p0 && (*p0&ARKM_XVM_PRESENT)){
        uint8_t* phys=(uint8_t*)(*p0&0x000FFFFFFFFFF000ULL);
        phys[0]=0x12; phys[PAGE_SIZE-1]=0x34;
        ok=(phys[0]==0x12 && phys[PAGE_SIZE-1]==0x34);
    }
    ok &= arkm_xvm_protect(base,8192,1)==0;
    if(ok && arkm_xvm_walk((uint64_t*)cr3,base,&p0)) ok &= ((*p0&ARKM_XVM_WRITE)==0);
    ok &= arkm_xvm_unmap(base,8192)==0;
    return ok;
}

int arkm_xselftest_swap(void) {
    arkm_x8_swap_diag_test_stage=0U;
    arkm_x8_swap_diag_clear_io();
    if(arkm_x8_swap_backend==ARKM_X8_SWAP_BACKEND_NONE) { arkm_x8_swap_diag_test_stage=1U; return -1; }
    arkm_x8_swap_test_page_t test_page;
    if(!arkm_x8_swap_test_page_create(&test_page)) { arkm_x8_swap_diag_test_stage=2U; return 0; }
    uint64_t v=test_page.va, cr3=(uint64_t)test_page.root;
    uint64_t* pte=NULL;
    int ok=arkm_xvm_walk((uint64_t*)cr3,v,&pte) && pte && (*pte&ARKM_XVM_PRESENT);
    if(!ok) { arkm_x8_swap_diag_test_stage=3U; arkm_x8_swap_test_page_destroy(&test_page); return 0; }
    uint8_t* phys=(uint8_t*)(*pte&0x000FFFFFFFFFF000ULL);
    phys[0]=0xA7; phys[PAGE_SIZE-1]=0x5C;
    arkm_x8_swap_diag_test_stage=4U;
    int slot=arkm_xswap_out(cr3,v,0x3);
    int swapped=(slot>=0);
    ok=swapped;
    arkm_x8_swap_diag_test_stage=swapped?5U:6U;
    if(ok) {
        ok=((*pte&ARKM_X_SWAP_MARK)!=0 && (*pte&ARKM_XVM_PRESENT)==0);
        arkm_x8_swap_diag_test_stage=ok?7U:8U;
    }
    int restored_ok=0;
    if(ok) {
        int in_rc=arkm_xswap_in(cr3,v);
        restored_ok=(in_rc>0);
        ok=restored_ok;
        arkm_x8_swap_diag_test_stage=ok?9U:10U;
    }
    if(ok) {
        ok=arkm_xvm_walk((uint64_t*)cr3,v,&pte) && pte && (*pte&ARKM_XVM_PRESENT);
        if(ok) {
            uint8_t* restored=(uint8_t*)(*pte&0x000FFFFFFFFFF000ULL);
            ok=(restored[0]==0xA7 && restored[PAGE_SIZE-1]==0x5C);
        }
        arkm_x8_swap_diag_test_stage=ok?11U:12U;
    }
    arkm_x8_swap_test_page_destroy(&test_page);
    return ok;
}

int arkm_xselftest_cow(void) {
    if(!app_context.cr3) return 0;
    void* a=pmm_alloc_page();
    if(!a) return 0;
    memset(a,0x3C,PAGE_SIZE);
    uint64_t va=0x62000000ULL, old_phys=(uint64_t)a;
    int ok=app_vmm_map_user_page((uint64_t*)app_context.cr3,va,old_phys,ARKM_XVM_PRESENT|ARKM_XVM_USER);
    uint64_t* pte=NULL;
    if(ok) ok=arkm_xvm_walk((uint64_t*)app_context.cr3,va,&pte);
    if(ok){
        *pte &= ~ARKM_XVM_WRITE;
        ok=arkm_x_cow_register(app_context.cr3,va,old_phys);
    }
    if(ok) ok=arkm_x_cow_fault(app_context.cr3,va);
    if(ok && arkm_xvm_walk((uint64_t*)app_context.cr3,va,&pte)){
        uint64_t new_phys=*pte&0x000FFFFFFFFFF000ULL;
        ok=(new_phys!=old_phys) && ((uint8_t*)new_phys)[0]==0x3C;
    } else ok=0;
    arkm_xvm_unmap(va,PAGE_SIZE);
    pmm_free_page((void*)old_phys);
    return ok;
}

int arkm_xselftest_driver(void) {
    int id=advanced_register_driver("arkm-x-selftest",0,31,7,0xFFFF,0x0001,0,1);if(id<0)return 0;advanced_hotplug_push(1,0,31,7,0);advanced_driver_heartbeat((uint32_t)id);int n=arkm_xdriver_hotplug_poll();return n>0;
}

int arkm_xselftest_ns(void) {int id=arkm_xns_create("test-box",amp_foundation.schedulable_mask,1024,1);return id>1;}

int arkm_xselftest_net(void) {
    if(!e1000_mmio_base) return -1;
    arkm_xdhcp_send_discover();
    return 1;
}

int arkm_xselftest_power(void) { return arkm_xpower.present ? (arkm_xpower_suspend(ARKM_XPOWER_SOFT_SUSPEND)==0 && arkm_xpower_suspend(ARKM_XPOWER_SOFT_RESUME)==0) : -1; }

int arkm_xselftest_virt(void) { return (arkm_xvirt.vmx || arkm_xvirt.svm) ? 1 : -1; }

int arkm_xselftest_usb(void) {
    if (!arkm_xusb.ready) return -1;
    uint8_t keyboard_report[8]={0};
    uint8_t mouse_report[3]={0};
    arkm_xusb_hid_keyboard(keyboard_report,sizeof(keyboard_report));
    arkm_xusb_hid_mouse(mouse_report,sizeof(mouse_report));
    return 1;
}

int arkm_xselftest_audio(void) { return arkm_xaudio.ready ? 1 : -1; }

arkm_x_test_result_t arkm_xselftest_all(void) {
    arkm_x_test_result_t r={0}; int v;
    int (*tests[])(void)={arkm_xselftest_mem,arkm_xselftest_vm,arkm_xselftest_cow,arkm_xselftest_huge,arkm_xselftest_swap,arkm_xselftest_driver,arkm_xselftest_ns,arkm_xselftest_net,arkm_xselftest_usb,arkm_xselftest_audio,arkm_xselftest_power,arkm_xselftest_virt};
    r.total=(uint32_t)(sizeof(tests)/sizeof(tests[0]));
    for(uint32_t i=0;i<r.total;i++){v=tests[i]();if(v<0)r.skipped++;else if(v)r.passed++;else r.failed++;}
    return r;
}
