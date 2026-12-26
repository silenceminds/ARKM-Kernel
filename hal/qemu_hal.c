#include "arkm/kernel.h"

qemu_hal_state_t qemu_hal_state = {0};

spinlock_t qemu_hal_lock = 0;

int qemu_detect_hypervisor(void) {
    uint32_t a, b, c, d;
    qemu_cpuid(1, &a, &b, &c, &d);
    if (!(c & (1U << 31))) return 0;
    qemu_cpuid(0x40000000U, &a, &b, &c, &d);
    if (a < 0x40000000U) return 0;
    char vendor[13];
    ((uint32_t*)vendor)[0] = b;
    ((uint32_t*)vendor)[1] = c;
    ((uint32_t*)vendor)[2] = d;
    vendor[12] = 0;
    return strcmp(vendor, "TCGTCGTCGTCG") == 0 || strcmp(vendor, "KVMKVMKVM") == 0;
}

void qemu_serial_init(void) {
    outb(QEMU_SERIAL_COM1 + 1, 0x00);
    outb(QEMU_SERIAL_COM1 + 3, 0x80);
    outb(QEMU_SERIAL_COM1 + 0, 0x03);
    outb(QEMU_SERIAL_COM1 + 1, 0x00);
    outb(QEMU_SERIAL_COM1 + 3, 0x03);
    outb(QEMU_SERIAL_COM1 + 2, 0xC7);
    outb(QEMU_SERIAL_COM1 + 4, 0x0B);
    qemu_hal_state.serial_ready = 1;
}

static spinlock_t qemu_serial_lock = 0;

void qemu_serial_write_char(char c) {
    if (!qemu_hal_state.serial_ready) return;
    uint32_t guard = 100000;
    while ((inb(QEMU_SERIAL_COM1 + 5) & 0x20) == 0 && guard--) __asm__ volatile("pause");
    outb(QEMU_SERIAL_COM1, (uint8_t)c);
}

void qemu_serial_write(const char* text) {
    if (!text) return;
    /* Serialise whole strings across SMP CPUs; per-character locking let
     * APs interleave output into unreadable lines. The acquire is bounded:
     * if the lock is already held by the interrupted context on this CPU
     * (e.g. a fault handler reporting through this path), fall back to
     * unlocked output instead of deadlocking. */
    uint64_t flags = 0U;
    int locked = 0;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags));
    for (uint32_t tries = 0U; tries < 1000000U; ++tries) {
        if (!__sync_lock_test_and_set(&qemu_serial_lock, 1)) { locked = 1; break; }
        __asm__ volatile("pause");
    }
    while (*text) qemu_serial_write_char(*text++);
    if (locked) __sync_lock_release(&qemu_serial_lock);
    __asm__ volatile("pushq %0; popfq" : : "r"(flags) : "memory");
}

void qemu_hal_init(void) {
    uint64_t flags;
    arkm_lock_irqsave(&qemu_hal_lock, &flags);
    qemu_hal_state.magic = QEMU_HAL_MAGIC;
    qemu_hal_state.hypervisor_present = (uint8_t)qemu_detect_hypervisor();
    qemu_serial_init();
    qemu_hal_state.cpu_count = total_cpu_cores ? total_cpu_cores : 1;
    qemu_hal_state.pci_ready = 1;
    qemu_hal_state.graphics_ready = framebuffer != 0;
    qemu_hal_state.smp_ready = total_cpu_cores > 1;
    qemu_hal_state.network_ready = e1000_mmio_base != 0;
    qemu_hal_state.storage_ready = (ahci_abar != 0 || sata_port != NULL);
    qemu_hal_state.e1000_bar = e1000_mmio_base;
    qemu_hal_state.ahci_bar = ahci_abar;
    arkm_unlock_irqrestore(&qemu_hal_lock, flags);
    if (qemu_hal_state.hypervisor_present) qemu_serial_write("[ARKM-QEMU] HAL online\n");
    advanced_trace(0x500, qemu_hal_state.magic, ((uint64_t)qemu_hal_state.cpu_count << 32) | qemu_hal_state.pci_ready);
}

void qemu_hal_tick(void) {
    if (qemu_hal_state.magic != QEMU_HAL_MAGIC) return;
    if ((timer_ticks & 0x3FFU) == 0) advanced_trace(0x501, timer_ticks, qemu_hal_state.cpu_count);
}

void qemu_hal_register_pci_device(uint8_t bus, uint8_t slot, uint8_t func) {
    uint16_t vendor = pci_config_read_word(bus, slot, func, 0x00);
    uint16_t device = pci_config_read_word(bus, slot, func, 0x02);
    if (vendor == 0xFFFFU) return;
    uint32_t class_reg = pci_config_read_dword(bus, slot, func, 0x08);
    uint8_t class_code = (uint8_t)(class_reg >> 24);
    uint8_t subclass = (uint8_t)(class_reg >> 16);
    uint8_t prog_if = (uint8_t)(class_reg >> 8);
    uint32_t bar0 = pci_config_read_dword(bus, slot, func, 0x10);
    const char* record_name = "pci-device";
    if (class_code == 0x0CU && subclass == 0x03U && prog_if == 0x30U)
        record_name = "xhci-controller";
    else if (class_code == 0x04U && subclass == 0x03U)
        record_name = "hda-audio";
    else if (class_code == 0x04U && subclass == 0x01U)
        record_name = "ac97-audio";
    else if (class_code == 0x02U)
        record_name = "pci-network";
    else if (class_code == 0x01U)
        record_name = "pci-storage";
    else if (class_code == 0x03U)
        record_name = "display-controller";
    /* These are discovered PCI records, not a claim that every generic device
     * has a bound, feature-complete driver. Individual drivers report readiness. */
    (void)advanced_register_driver(record_name, bus, slot, func, vendor, device,
                                   bar0 & 0xFFFFFFF0U, 1U);
}

void arkm_x_write_dec_line(const char* label, uint32_t value) {
    char n[24];
    itoa_dec(value, n);
    arkm6_luna_shell_line(label, n);
}

void arkm_x_write_hex_line(const char* label, uint64_t value) {
    char n[24];
    itoa_hex(value, n);
    arkm6_luna_shell_line(label, n);
}

void arkm_x7_serial_u32(const char* label, uint32_t value) {
    char number[12];
    itoa_dec(value, number);
    qemu_serial_write(label);
    qemu_serial_write(number);
    qemu_serial_write("\n");
}

int arkm_x8_detect_qemu(void) {
    uint32_t eax,ebx,ecx,edx;
    __asm__ volatile("cpuid":"=a"(eax),"=b"(ebx),"=c"(ecx),"=d"(edx):"a"(1));
    if(!(ecx&(1U<<31))) return 0;
    __asm__ volatile("cpuid":"=a"(eax),"=b"(ebx),"=c"(ecx),"=d"(edx):"a"(0x40000000U));
    char v[13];
    memcpy(v, &ebx, 4); memcpy(v + 4, &ecx, 4); memcpy(v + 8, &edx, 4); v[12] = 0;
    return !strcmp(v,"TCGTCGTCGTCG");
}

void arkm_x7_write_dec_line(const char* label,uint32_t value){char n[24];itoa_dec(value,n);arkm6_luna_shell_line(label,n);}
