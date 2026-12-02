#include "arkm/kernel.h"

arkm_x_virt_state_t arkm_xvirt = {0};

const char* arkm_xvirt_status_name(void) {
    if (arkm_xvirt.vmx) return "INTEL VMX";
    if (arkm_xvirt.svm) return "AMD SVM";
    if (arkm_xvirt.hypervisor) return "NESTED VIRT NOT EXPOSED";
    return "UNSUPPORTED";
}

void arkm_xvirt_probe(void) {
    memset(&arkm_xvirt,0,sizeof(arkm_xvirt));
    uint32_t a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0):"memory");
    arkm_xvirt.hypervisor=(uint8_t)((c>>31)&1U);
    arkm_xvirt.vmx=(uint8_t)((c>>5)&1U);
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000U),"c"(0):"memory");
    if(a>=0x80000001U){__asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000001U),"c"(0):"memory"); arkm_xvirt.svm=(uint8_t)((c>>2)&1U);}
    if(arkm_xvirt.vmx) {
        uint32_t lo,hi;
        __asm__ volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(0x3AU));
        arkm_xvirt.feature_control=((uint64_t)hi<<32)|lo;
        void* page=pmm_alloc_page(); if(page){arkm_xvirt.control_page=page; arkm_xvirt.control_phys=(uint64_t)page; memset(page,0,PAGE_SIZE); *(uint32_t*)page=0; arkm_xvirt.staged=1;}
    }
    if(arkm_xvirt.svm) {
        uint32_t lo,hi; __asm__ volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(0xC0000080U)); arkm_xvirt.efer=((uint64_t)hi<<32)|lo;
        uint32_t vmcr_lo, vmcr_hi; __asm__ volatile("rdmsr":"=a"(vmcr_lo),"=d"(vmcr_hi):"c"(0xC0010114U));
        uint64_t vmcr=((uint64_t)vmcr_hi<<32)|vmcr_lo;
        if(!(vmcr & (1ULL<<4))) {
            void* page=pmm_alloc_page();
            if(page){ memset(page,0,PAGE_SIZE); arkm_xvirt.control_page=page; arkm_xvirt.control_phys=(uint64_t)page; arkm_xvirt.staged=1; }
        }
    }
}

int arkm_x7_svm_run_guest(void) {
    /* Do not issue VMRUN when CPUID was synthesized by QEMU TCG: feature-bit
       exposure is not SVM hardware/host-assisted virtualization support. */
    if(!arkm_xvirt.svm || arkm_x8_detect_qemu()) return 0;
    uint64_t vmcr=arkm_x7_read_msr(ARKM_X7_MSR_VM_CR);
    if(vmcr&ARKM_X7_VMCR_SVMDIS) return 0;
    void* vmcb=pmm_alloc_page();
    void* hsave=pmm_alloc_page();
    void* code=pmm_alloc_page();
    void* stack=pmm_alloc_page();
    if(!vmcb || !hsave || !code || !stack) {
        if(vmcb) pmm_free_page(vmcb);
        if(hsave) pmm_free_page(hsave);
        if(code) pmm_free_page(code);
        if(stack) pmm_free_page(stack);
        return 0;
    }
    memset(vmcb,0,PAGE_SIZE); memset(hsave,0,PAGE_SIZE);
    memset(code,0,PAGE_SIZE); memset(stack,0,PAGE_SIZE);
    ((uint8_t*)code)[0]=0xF4U; /* HLT, expected exit code 0x78 */

    uint64_t old_efer=arkm_x7_read_msr(ARKM_X7_MSR_EFER);
    uint64_t old_hsave=arkm_x7_read_msr(ARKM_X7_MSR_VM_HSAVE_PA);
    arkm_x7_vcpu.vmcb=vmcb; arkm_x7_vcpu.hsave=hsave;
    arkm_x7_vcpu.guest_code=code; arkm_x7_vcpu.guest_stack=stack;
    arkm_x7_vcpu.vmcb_phys=(uint64_t)vmcb; arkm_x7_vcpu.hsave_phys=(uint64_t)hsave;

    typedef struct { uint16_t sel,attr; uint32_t limit; uint64_t base; } vmseg_t;
    vmseg_t* es=(vmseg_t*)((uint8_t*)vmcb+0x400U);
    vmseg_t* cs=(vmseg_t*)((uint8_t*)vmcb+0x410U);
    vmseg_t* ss=(vmseg_t*)((uint8_t*)vmcb+0x420U);
    vmseg_t* ds=(vmseg_t*)((uint8_t*)vmcb+0x430U);
    vmseg_t* fs=(vmseg_t*)((uint8_t*)vmcb+0x440U);
    vmseg_t* gs=(vmseg_t*)((uint8_t*)vmcb+0x450U);
    vmseg_t* gd=(vmseg_t*)((uint8_t*)vmcb+0x460U);
    vmseg_t* id=(vmseg_t*)((uint8_t*)vmcb+0x480U);
    vmseg_t* tr=(vmseg_t*)((uint8_t*)vmcb+0x490U);
    memset(es,0,sizeof(*es));
    *cs=(vmseg_t){0x08U,0xA09BU,0xFFFFFFFFU,0};
    *ss=(vmseg_t){0x10U,0xC093U,0xFFFFFFFFU,0};
    *ds=*ss; *fs=*ss; *gs=*ss;
    *gd=(vmseg_t){0U,0U,sys_gdtr.limit,sys_gdtr.base};
    *id=(vmseg_t){0U,0U,idtp.limit,idtp.base};
    *tr=(vmseg_t){0x28U,0x008BU,(uint32_t)sizeof(tss)-1U,(uint64_t)&tss};

    uint64_t cr0,cr3,cr4;
    __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
    __asm__ volatile("mov %%cr3,%0":"=r"(cr3));
    __asm__ volatile("mov %%cr4,%0":"=r"(cr4));
    uint8_t* ctl=(uint8_t*)vmcb;
    /* AMD64 APM: intercept_misc1 at 0x00C; HLT intercept is bit 24. */
    *(uint32_t*)(ctl+0x00CU)|=(1U<<24);
    *(uint32_t*)(ctl+0x058U)=1U; /* ASID */
    *(uint32_t*)(ctl+0x05CU)=0U; /* TLB control */
    static uint8_t svm_iopm[12288] __attribute__((aligned(4096)));
    static uint8_t svm_msrpm[8192] __attribute__((aligned(4096)));
    memset(svm_iopm,0,sizeof(svm_iopm)); memset(svm_msrpm,0,sizeof(svm_msrpm));
    *(uint64_t*)(ctl+0x040U)=(uint64_t)svm_iopm;
    *(uint64_t*)(ctl+0x048U)=(uint64_t)svm_msrpm;
    *(uint64_t*)((uint8_t*)vmcb+0x4D0U)=old_efer|ARKM_X7_EFER_SVME;
    *(uint64_t*)((uint8_t*)vmcb+0x548U)=cr4;
    *(uint64_t*)((uint8_t*)vmcb+0x550U)=cr3;
    *(uint64_t*)((uint8_t*)vmcb+0x558U)=cr0;
    *(uint64_t*)((uint8_t*)vmcb+0x568U)=0U; /* DR6 */
    *(uint64_t*)((uint8_t*)vmcb+0x570U)=0x2U; /* RFLAGS */
    *(uint64_t*)((uint8_t*)vmcb+0x578U)=(uint64_t)code; /* RIP */
    *(uint64_t*)((uint8_t*)vmcb+0x5D8U)=(uint64_t)stack+PAGE_SIZE-16U; /* RSP */

    arkm_x7_write_msr(ARKM_X7_MSR_EFER,old_efer|ARKM_X7_EFER_SVME);
    arkm_x7_write_msr(ARKM_X7_MSR_VM_HSAVE_PA,(uint64_t)hsave);
    __asm__ volatile("mfence\n\tclgi\n\tvmrun\n\tstgi\n\tmfence" :: "a"((uint64_t)vmcb) : "memory","cc");
    uint64_t exit_code=*(uint64_t*)((uint8_t*)vmcb+0x070U);
    arkm_x7_write_msr(ARKM_X7_MSR_VM_HSAVE_PA,old_hsave);
    arkm_x7_write_msr(ARKM_X7_MSR_EFER,old_efer);
    arkm_x7_vcpu.exit_code=(exit_code<=0xFFFFFFFFULL)?(uint32_t)exit_code:0xFFFFFFFFU;
    arkm_x7_vcpu.launched=1U;
    arkm_x7_vcpu.exited=(exit_code!=0xFFFFFFFFULL);
    return exit_code==0x78ULL;
}
