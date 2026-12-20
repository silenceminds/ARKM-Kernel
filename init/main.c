#include "arkm/kernel.h"

volatile uint32_t arkm_init_ready_mask = 0U;

volatile uint32_t arkm_init_failed_mask = 0U;

uint32_t* framebuffer = 0;

arkm_framebuffer_format_t arkm_fb_format = {
    32U, 4U, 1U, 16U, 8U, 8U, 8U, 0U, 8U, 1U
};

uint64_t arkm_mb2_framebuffer_phys = 0;

uint32_t arkm_mb2_framebuffer_valid = 0;

uint8_t arkm_efi_boot_path = 0U;

struct RSDPDescriptor arkm_mb2_rsdp_copy;

uint32_t arkm_mb2_rsdp_valid = 0;

volatile uint32_t arkm_x7_s3_request_pending = 0U;

void arkm_init_mark(uint32_t mask) {
    __sync_fetch_and_or(&arkm_init_ready_mask, mask);
}

void arkm_init_fail(uint32_t mask) {
    __sync_fetch_and_or(&arkm_init_failed_mask, mask);
}

int arkm_init_has(uint32_t mask) {
    return (__atomic_load_n(&arkm_init_ready_mask, __ATOMIC_ACQUIRE) & mask) == mask;
}

void user_idle_loop() { while(1) {} }

void enter_ring_3() {
    uint64_t current_rsp;
    __asm__ volatile("mov %%rsp, %0" : "=r"(current_rsp));
    __asm__ volatile (
        "cli\n"
        "mov $0x23, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "pushq $0x23\n"
        "pushq %0\n"
        "pushfq\n"
        "popq %%rax\n"
        "or $0x200, %%rax\n"
        "pushq %%rax\n"
        "pushq $0x1B\n"
        "mov $user_idle_loop, %%rax\n"
        "pushq %%rax\n"
        "iretq\n"
        : : "r"(current_rsp) : "rax"
    );
}

void kernel_main() {
    /* Bring up serial before touching the display or LAPIC during UEFI boot. */
    qemu_serial_init();
    qemu_serial_write("[BOOT-TRACE] kernel_main entered\n");

    bsp_apic_id = get_core_id();
    hybrid_amp_state.amp_enabled = 1;
    smp_runtime_ready = 0;
    arkm_init_ready_mask = 0U;
    arkm_init_failed_mask = 0U;

    if (arkm_mb2_framebuffer_valid) {
        uint64_t fb_phys = arkm_mb2_framebuffer_phys;
        uint64_t fb_phys_base = fb_phys & ARKM_FB_2M_MASK;
        uint64_t fb_offset = fb_phys - fb_phys_base;
        map_gpu_64(fb_phys_base);
        framebuffer = (uint32_t *)(uintptr_t)(ARKM_FB_VIRTUAL_BASE + fb_offset);
        qemu_serial_write("[BOOT-TRACE] using Multiboot2 GOP framebuffer\n");
    } else if (arkm_efi_boot_path) {
        framebuffer = NULL;
        qemu_serial_write("[UEFI] no compatible GOP framebuffer; legacy VBE disabled\n");
    } else {
        init_gpu();
        map_gpu_64(0xFD000000ULL);
        arkm_fb_format.bits_per_pixel = 32U;
        arkm_fb_format.bytes_per_pixel = 4U;
        arkm_fb_format.framebuffer_type = 1U;
        arkm_fb_format.red_position = 16U;
        arkm_fb_format.red_size = 8U;
        arkm_fb_format.green_position = 8U;
        arkm_fb_format.green_size = 8U;
        arkm_fb_format.blue_position = 0U;
        arkm_fb_format.blue_size = 8U;
        arkm_fb_format.valid = 1U;
        framebuffer = (uint32_t *)(uintptr_t)ARKM_FB_VIRTUAL_BASE;
        qemu_serial_write("[BOOT-TRACE] using legacy VGA/VBE framebuffer\n");
    }
    /* The default mouse coordinates were originally tuned for 1280x720.
     * Recenter for the negotiated GOP resolution so the cursor starts inside
     * the visible console instead of on the dashboard boundary at 800x600. */
    if (screen_width > 0U && screen_height > 0U) {
        sys_mouse.x = (int)(screen_width / 2U);
        sys_mouse.y = (int)(screen_height / 2U);
        sys_mouse.left_click = 0;
        sys_mouse.right_click = 0;
        sys_mouse.prev_left_click = 0;
    }

    if (framebuffer && screen_width && screen_height) arkm_init_mark(ARKM_INIT_FRAMEBUFFER);
    else arkm_init_fail(ARKM_INIT_FRAMEBUFFER);
    pic_remap();

    idt_set_gate(32, (uint64_t)timer_stub, 0x08, 0x8E, 0);
    idt_set_gate(33, (uint64_t)keyboard_stub, 0x08, 0x8E, 0);
    idt_set_gate(44, (uint64_t)mouse_stub, 0x08, 0x8E, 0);
    idt_set_gate(NVME_MSI_VECTOR, (uint64_t)nvme_stub, 0x08, 0x8E, 0);
    idt_set_gate(E1000_MSI_VECTOR, (uint64_t)e1000_stub, 0x08, 0x8E, 0);
    idt_set_gate(ARKM_TLB_SHOOTDOWN_VECTOR, (uint64_t)arkm_tlb_shootdown_stub, 0x08, 0x8E, 0);
    idt_set_gate(ARKM_PROCESS_STOP_VECTOR, (uint64_t)arkm_process_stop_stub, 0x08, 0x8E, 0);
    idt_set_gate(ARKM_PROCESS_SCHED_VECTOR, (uint64_t)arkm_ring3_scheduler_stub, 0x08, 0x8E, 0);

    idt_set_gate(8,   (uint64_t)isr8_stub,   0x08, 0x8E, 1);
    idt_set_gate(13,  (uint64_t)isr13_stub,  0x08, 0x8E, 1);
    idt_set_gate(14,  (uint64_t)isr14_stub,  0x08, 0x8E, 1);
    /* Ring-3 syscalls use this process's TSS.RSP0 kernel stack. IST1 remains
     * reserved for fault/exception isolation, not normal process syscalls. */
    idt_set_gate(128, (uint64_t)syscall_stub, 0x08, 0xEE, 0);

    idtp.limit = (sizeof(struct idt_entry_64) * 256) - 1;
    idtp.base = (uint64_t)&idt;
    idt_flush((uint64_t)&idtp);
    arkm_init_mark(ARKM_INIT_IDT);

    enable_fpu();
    pmm_init();
    arkm_init_mark(ARKM_INIT_PMM);
    init_tss();
    init_vmm_and_sandbox();
    arkm_cpu_set_active_cr3((uint64_t)user_pml4);
    arkm_init_mark(ARKM_INIT_VMM);
    aegis_cpu_security_init();
    arkm_init_mark(ARKM_INIT_SECURITY);
    kmalloc_init();
    init_mouse();

    ecam_init();
    /* Prepare per-requester IOMMU roots before any PCI driver can allocate or
     * publish DMA descriptors.  Hardware translation remains fail-closed. */
    arkm_iommu_discover();

    compositor_enabled = 1;
    /* Reserve enough dashboard width for readable labels/values on GOP modes
     * such as 800x600; keep a compact layout vertically when height is small. */
    uint32_t dash_width = (screen_width < 1000U) ? (screen_width / 3U) : (screen_width / 4U);
    if (dash_width < 200U && screen_width > 600U) dash_width = 200U;
    if (dash_width >= screen_width / 2U) dash_width = screen_width / 3U;
    uint32_t console_width = screen_width - dash_width;

    int console_win = window_create(0, 0, console_width, screen_height, 0);
    window_create(console_width, 0, dash_width, screen_height, 1);
    window_set_active(console_win);
    draw_rect(0, 0, console_width, screen_height, 20, 25, 30);

    /* Unified dashboard renderer: one owner for labels, values, and control indicators. */
    draw_dashboard();

    print_string(20, 20, "ARKM | DYNAMIC RGB", 0, 255, 255);

    pci_probe();
    arkm_init_mark(ARKM_INIT_PCI);
    init_syscall_interface();
    vfs_init();
    luna_init();
    arkm_init_mark(ARKM_INIT_FS_ATTEMPT);
    if (!luna_fs_ready) arkm_init_fail(ARKM_INIT_FS_ATTEMPT);
    arkm_prod_state.boot_stage = ARKM_PROD_STAGE_LUNA;

    acpi_probe_cores();
    {
        char cpu_count_text[20];
        itoa_dec(total_cpu_cores, cpu_count_text);
        qemu_serial_write("[SMP] ACPI-discovered CPU count=");
        qemu_serial_write(cpu_count_text);
        qemu_serial_write("\n");
    }
    (void)arkm_ioapic_init_legacy_routes();
    draw_hardware_discovery_drawer();
    amp_record_cpu_profile(bsp_apic_id);
    amp_core_online(bsp_apic_id);

    /* SMP foundation is completed first: APs are discovered and brought
     * online.  AMP then constructs its own topology/runqueue foundation on
     * that stable CPU set. */
    wake_up_cores();
    /* Refresh the system-information table after the APs have reported online. */
    draw_hardware_discovery_drawer();
    {
        char online_text[20];
        char total_text[20];
        itoa_dec(smp_online_count, online_text);
        itoa_dec(total_cpu_cores, total_text);
        qemu_serial_write("[SMP] final online/discovered=");
        qemu_serial_write(online_text);
        qemu_serial_write("/");
        qemu_serial_write(total_text);
        qemu_serial_write("\n");
    }
    arkm_init_mark(ARKM_INIT_SMP_ATTEMPT);
    if (smp_online_count != total_cpu_cores) arkm_init_fail(ARKM_INIT_SMP_ATTEMPT);
    arkm_prod_state.boot_stage = ARKM_PROD_STAGE_SMP;
    amp_finalize_policy();
    amp_foundation_init();
    if (amp_foundation.foundation_ready) arkm_init_mark(ARKM_INIT_AMP);
    else arkm_init_fail(ARKM_INIT_AMP);
    arkm_prod_state.boot_stage = ARKM_PROD_STAGE_AMP;

    init_scheduler();
    arkm_init_mark(ARKM_INIT_SCHED);
    advanced_kernel_init();
    arkm_prod_init();

    /* Advanced scheduler metadata is now authoritative; rebuild the AMP
     * runqueues with the final priorities/roles/affinities. */
    amp_rebalance_tasks();
    qemu_hal_init();

    /* ARKM6 expansion layer: process model, Aegis capabilities, dynamic
     * device framework, LUNA native services, VM ABI and SMP+AMP event bus.
     * This is deliberately after the proven SMP/AMP/LAPIC foundation. */
    arkm6_init_all();
    /* Check coverage only after all device drivers (including xHCI/HDA) have
     * staged their DMA buffers and enabled their bus-master command bits. */
    arkm_iommu_report_busmaster_coverage();
    /* ARKM native Docker-compatible engine: create /system/docker and
     * repopulate image metadata from persisted LUNAFS bundles. */
    docker_init();
    /* ARKM-X completion is initialized once by arkm6_init_all(). Avoid a
     * second boot-time probe pass; shell/tick entry points are idempotent. */

    /* Restore the two live system-information lines that belong above the
     * ARKM prompt.  They are initialized here explicitly; the scheduler
     * continues updating its own task state independently. */
    task_a_mem_monitor();
    task_b_watchdog();

    cursor_y = 100;
    print_prompt();

    /* Only now are AP-specific runtime services allowed to execute. Publish
     * the gate atomically, then wake APs that parked with STI;HLT above. */
    __asm__ volatile("mfence" ::: "memory");
    arkm_init_mark(ARKM_INIT_READY);
    arkm_prod_state.boot_stage = ARKM_PROD_STAGE_READY;
    __atomic_store_n(&smp_runtime_ready, 1U, __ATOMIC_RELEASE);
    __asm__ volatile("mfence" ::: "memory");
    smp_wake_online_aps();
    arkm_tsc_calibrate_cross_core();

    /* End-to-end Docker engine self-test: import/persist/reload a real
     * docker-save bundle and run its Ring-3 ELF in an ARKM-X namespace. */
    (void)docker_self_test();

    __asm__ volatile("sti" ::: "memory");
    while (1) {
        arkm_resource_manager_worker();
        microkernel_restart_worker();
        arkm_i8042_poll_fallback();
        if (__atomic_exchange_n(&arkm_x7_s3_request_pending, 0U, __ATOMIC_ACQ_REL)) {
            int s3_result = arkm_x7_power_s3();
            arkm6_luna_shell_line("ACPI S3 RESULT: ",
                                  s3_result > 0 ? "RESUMED" : "ABORTED - SEE ACPI S3 CHECK / SERIAL LOG");
        }
        __asm__ volatile("sti; hlt" ::: "memory");
    }
}

int arkm_efi_read_memory_map(
    arkm_efi_get_memory_map_fn get_memory_map,
    arkm_efi_allocate_pool_fn allocate_pool,
    uint8_t **buffer,
    uint64_t *capacity,
    uint64_t *map_key) {
    if (!get_memory_map || !allocate_pool || !buffer || !capacity || !map_key)
        return 0;

    for (uint32_t attempt = 0; attempt < 4U; ++attempt) {
        uint64_t map_size = *capacity;
        uint64_t descriptor_size = 0;
        uint32_t descriptor_version = 0;
        uint64_t status = get_memory_map(&map_size, *buffer, map_key,
                                         &descriptor_size, &descriptor_version);
        if (status == 0) return 1;
        if (status != ARKM_EFI_BUFFER_TOO_SMALL) return 0;

        uint64_t extra = descriptor_size ? descriptor_size * 16ULL : 4096ULL;
        if (map_size > ARKM_EFI_MAX_MAP_BYTES - 4096ULL ||
            extra > ARKM_EFI_MAX_MAP_BYTES - map_size - 4096ULL)
            return 0;
        uint64_t needed = map_size + extra + 4096ULL;
        if (needed < *capacity * 2ULL) needed = *capacity * 2ULL;
        if (needed > ARKM_EFI_MAX_MAP_BYTES) return 0;

        void *larger_buffer = NULL;
        status = allocate_pool(ARKM_EFI_LOADER_DATA, needed, &larger_buffer);
        if (status != 0 || !larger_buffer) return 0;
        *buffer = (uint8_t *)larger_buffer;
        *capacity = needed;
    }
    return 0;
}

int arkm_efi_capture_rsdp(
    uint32_t tag_type,
    const volatile uint8_t *rsdp_data,
    uint32_t available) {

    static const uint8_t signature[8] =
        {'R', 'S', 'D', ' ', 'P', 'T', 'R', ' '};

    if (!rsdp_data || available < 20U) return 0;

    for (uint32_t i = 0; i < 8U; ++i) {
        if (rsdp_data[i] != signature[i]) return 0;
    }

    uint32_t copy_bytes = 20U;
    uint32_t checksum_bytes = 20U;

    if (tag_type == ARKM_MB2_TAG_ACPI_NEW) {
        if (available < (uint32_t)sizeof(struct RSDPDescriptor)) return 0;

        uint32_t rsdp_length =
            *(const volatile uint32_t *)(const void *)(rsdp_data + 20U);

        if (rsdp_length < (uint32_t)sizeof(struct RSDPDescriptor) ||
            rsdp_length > available ||
            rsdp_length > (uint32_t)sizeof(struct RSDPDescriptor)) {
            /* This build retains the standard 36-byte ACPI 2.0+ RSDP only. */
            return 0;
        }

        copy_bytes = (uint32_t)sizeof(struct RSDPDescriptor);
        checksum_bytes = rsdp_length;
    } else if (tag_type != ARKM_MB2_TAG_ACPI_OLD) {
        return 0;
    }

    uint8_t checksum = 0;
    for (uint32_t i = 0; i < 20U; ++i)
        checksum = (uint8_t)(checksum + rsdp_data[i]);
    if (checksum != 0U) return 0;

    if (tag_type == ARKM_MB2_TAG_ACPI_NEW) {
        checksum = 0;
        for (uint32_t i = 0; i < checksum_bytes; ++i)
            checksum = (uint8_t)(checksum + rsdp_data[i]);
        if (checksum != 0U) return 0;
    }

    memset(&arkm_mb2_rsdp_copy, 0, sizeof(arkm_mb2_rsdp_copy));
    uint8_t *dst = (uint8_t *)&arkm_mb2_rsdp_copy;
    for (uint32_t i = 0; i < copy_bytes; ++i)
        dst[i] = rsdp_data[i];

    arkm_mb2_rsdp_valid = 1U;
    return 1;
}

void arkm_efi_debug_hex64(const char *label, uint64_t value) {
    static const char digits[] = "0123456789ABCDEF";
    char buffer[19];
    buffer[0] = '0';
    buffer[1] = 'x';
    for (uint32_t i = 0; i < 16U; ++i) {
        buffer[2U + i] =
            digits[(value >> ((15U - i) * 4U)) & 0xFULL];
    }
    buffer[18] = '\0';
    qemu_serial_write(label);
    qemu_serial_write(buffer);
    qemu_serial_write("\n");
}

int arkm_efi_prepare_multiboot2(uint64_t mbi_phys) {
    arkm_efi_boot_path = 1U;
    qemu_serial_init();
    qemu_serial_write("[BOOT-TRACE] EFI64 entry reached\n");

    if (!mbi_phys) {
        qemu_serial_write("[UEFI] ERROR: null Multiboot2 information pointer\n");
        return 0;
    }

    const volatile uint8_t *mbi =
        (const volatile uint8_t *)(uintptr_t)mbi_phys;
    uint32_t total_size = *(const volatile uint32_t *)(uintptr_t)mbi_phys;
    if (total_size < 16U || total_size > (64U * 1024U * 1024U)) {
        qemu_serial_write("[UEFI] ERROR: invalid Multiboot2 information size\n");
        return 0;
    }

    uint64_t efi_system_table = 0;
    uint64_t efi_image_handle = 0;
    uint32_t efi_boot_services_active = 0;
    arkm_mb2_framebuffer_valid = 0;
    arkm_mb2_framebuffer_phys = 0;
    arkm_fb_format.valid = 0U;
    arkm_fb_format.bytes_per_pixel = 0U;
    arkm_mb2_rsdp_valid = 0U;
    memset(&arkm_mb2_rsdp_copy, 0, sizeof(arkm_mb2_rsdp_copy));

    uint32_t framebuffer_tag_seen = 0U;
    uint32_t offset = 8U;
    while (offset <= total_size - 8U) {
        const volatile uint8_t *tag = mbi + offset;
        uint32_t tag_type = *(const volatile uint32_t *)(const void *)tag;
        uint32_t tag_size = *(const volatile uint32_t *)(const void *)(tag + 4);
        if (tag_size < 8U || tag_size > total_size - offset) {
            qemu_serial_write("[UEFI] ERROR: malformed Multiboot2 information tag\n");
            return 0;
        }

        arkm_efi_debug_hex64("[UEFI-DBG] tag type=", tag_type);
        arkm_efi_debug_hex64("[UEFI-DBG] tag size=", tag_size);

        if (tag_type == ARKM_MB2_TAG_FRAMEBUFFER) {
            framebuffer_tag_seen = 1U;
            qemu_serial_write("[UEFI-DBG] framebuffer tag encountered\n");

            if (tag_size >= 38U) {
                uint64_t d_phys =
                    *(const volatile uint64_t *)(const void *)(tag + 8);
                uint64_t d_pitch =
                    *(const volatile uint32_t *)(const void *)(tag + 16);
                uint64_t d_width =
                    *(const volatile uint32_t *)(const void *)(tag + 20);
                uint64_t d_height =
                    *(const volatile uint32_t *)(const void *)(tag + 24);
                uint64_t d_bpp = tag[28];
                uint64_t d_type = tag[29];
                uint64_t d_red_pos = tag[32], d_red_size = tag[33];
                uint64_t d_green_pos = tag[34], d_green_size = tag[35];
                uint64_t d_blue_pos = tag[36], d_blue_size = tag[37];
                uint64_t d_bytes = d_pitch * d_height;
                uint64_t d_offset = d_phys & ~ARKM_FB_2M_MASK;

                arkm_efi_debug_hex64("[UEFI-DBG] fb addr=", d_phys);
                arkm_efi_debug_hex64("[UEFI-DBG] fb pitch=", d_pitch);
                arkm_efi_debug_hex64("[UEFI-DBG] fb width=", d_width);
                arkm_efi_debug_hex64("[UEFI-DBG] fb height=", d_height);
                arkm_efi_debug_hex64("[UEFI-DBG] fb bpp=", d_bpp);
                arkm_efi_debug_hex64("[UEFI-DBG] fb type=", d_type);
                arkm_efi_debug_hex64("[UEFI-DBG] red pos/size=",
                                      (d_red_pos << 32) | d_red_size);
                arkm_efi_debug_hex64("[UEFI-DBG] green pos/size=",
                                      (d_green_pos << 32) | d_green_size);
                arkm_efi_debug_hex64("[UEFI-DBG] blue pos/size=",
                                      (d_blue_pos << 32) | d_blue_size);
                arkm_efi_debug_hex64("[UEFI-DBG] fb bytes=", d_bytes);
                arkm_efi_debug_hex64("[UEFI-DBG] aligned fb base=", d_offset);
                arkm_efi_debug_hex64("[UEFI-DBG] fb map limit=",
                                      ARKM_FB_MAP_BYTES);
                arkm_efi_debug_hex64("[UEFI-DBG] back buffer bytes=",
                                      sizeof(back_buffer));
            } else {
                qemu_serial_write("[UEFI-DBG] framebuffer tag is shorter than 38 bytes\n");
            }
        }

        if (tag_type == 0U) break;

        if (tag_type == ARKM_MB2_TAG_EFI64_SYSTEM && tag_size >= 16U) {
            efi_system_table = *(const volatile uint64_t *)(const void *)(tag + 8);
        } else if (tag_type == ARKM_MB2_TAG_EFI64_IMAGE_HANDLE && tag_size >= 16U) {
            efi_image_handle = *(const volatile uint64_t *)(const void *)(tag + 8);
        } else if (tag_type == ARKM_MB2_TAG_EFI_BS_ACTIVE) {
            efi_boot_services_active = 1U;
        } else if (tag_type == ARKM_MB2_TAG_ACPI_NEW &&
                   tag_size >= 8U + sizeof(struct RSDPDescriptor)) {
            if (arkm_efi_capture_rsdp(
                    tag_type, tag + 8U, tag_size - 8U)) {
                qemu_serial_write("[UEFI] Multiboot2 ACPI RSDP v2 accepted\n");
            }
        } else if (tag_type == ARKM_MB2_TAG_ACPI_OLD &&
                   tag_size >= 28U && !arkm_mb2_rsdp_valid) {
            if (arkm_efi_capture_rsdp(
                    tag_type, tag + 8U, tag_size - 8U)) {
                qemu_serial_write("[UEFI] Multiboot2 ACPI RSDP v1 accepted\n");
            }
        } else if (tag_type == ARKM_MB2_TAG_FRAMEBUFFER && tag_size >= 38U) {
            uint64_t fb_phys = *(const volatile uint64_t *)(const void *)(tag + 8);
            uint32_t fb_pitch = *(const volatile uint32_t *)(const void *)(tag + 16);
            uint32_t fb_width = *(const volatile uint32_t *)(const void *)(tag + 20);
            uint32_t fb_height = *(const volatile uint32_t *)(const void *)(tag + 24);
            uint8_t fb_bpp = tag[28];
            uint8_t fb_type = tag[29];
            /* The renderer writes logical 0x00RRGGBB; output is packed using
             * the channel positions and sizes reported by Multiboot2. */
            uint8_t red_pos = tag[32], red_size = tag[33];
            uint8_t green_pos = tag[34], green_size = tag[35];
            uint8_t blue_pos = tag[36], blue_size = tag[37];
            uint8_t fb_bytes_per_pixel = (uint8_t)((fb_bpp + 7U) / 8U);
            uint64_t fb_bytes = (uint64_t)fb_pitch * (uint64_t)fb_height;
            uint64_t fb_offset = fb_phys & ~ARKM_FB_2M_MASK;
            uint64_t minimum_pitch = (uint64_t)fb_width * fb_bytes_per_pixel;
            uint64_t logical_pixels = (uint64_t)fb_width * fb_height;
            int rgb_layout_valid = arkm_fb_rgb_layout_valid(
                fb_bpp, fb_type, red_pos, red_size,
                green_pos, green_size, blue_pos, blue_size);

            /* The current compositor uses a fixed 1280x720x32 logical buffer,
             * while the hardware framebuffer may use 8..64-bit direct RGB. */
            if (fb_phys != 0ULL && fb_phys < 0x100000000ULL &&
                fb_width > 0U && fb_width <= WINDOW_BUFFER_STRIDE &&
                fb_height > 0U && fb_height <= WINDOW_BUFFER_HEIGHT &&
                logical_pixels <= (sizeof(back_buffer) / sizeof(back_buffer[0])) &&
                rgb_layout_valid && fb_bytes_per_pixel > 0U &&
                fb_bytes_per_pixel <= 8U && fb_pitch >= minimum_pitch &&
                fb_bytes > 0ULL && fb_offset <= ARKM_FB_MAP_BYTES &&
                fb_bytes <= ARKM_FB_MAP_BYTES - fb_offset &&
                fb_phys <= 0xFFFFFFFFFFFFFFFFULL - fb_bytes &&
                fb_phys + fb_bytes <= 0x100000000ULL) {
                arkm_mb2_framebuffer_phys = fb_phys;
                arkm_mb2_framebuffer_valid = 1U;
                screen_width = fb_width;
                screen_height = fb_height;
                screen_pitch = fb_pitch;
                arkm_fb_format.bits_per_pixel = fb_bpp;
                arkm_fb_format.bytes_per_pixel = fb_bytes_per_pixel;
                arkm_fb_format.framebuffer_type = fb_type;
                arkm_fb_format.red_position = red_pos;
                arkm_fb_format.red_size = red_size;
                arkm_fb_format.green_position = green_pos;
                arkm_fb_format.green_size = green_size;
                arkm_fb_format.blue_position = blue_pos;
                arkm_fb_format.blue_size = blue_size;
                arkm_fb_format.valid = 1U;
            }
        }

        uint32_t aligned_size = (tag_size + 7U) & ~7U;
        if (aligned_size < tag_size || aligned_size > total_size - offset) break;
        offset += aligned_size;
    }

    if (!framebuffer_tag_seen) {
        qemu_serial_write("[UEFI-DBG] no framebuffer tag found in Multiboot2 information\n");
    } else if (!arkm_mb2_framebuffer_valid) {
        qemu_serial_write("[UEFI-DBG] framebuffer tag found but rejected by validator\n");
    }

    if (arkm_mb2_framebuffer_valid) {
        qemu_serial_write("[UEFI] Multiboot2 dynamic RGB framebuffer accepted\n");
    } else {
        qemu_serial_write("[UEFI] WARNING: no compatible RGB framebuffer tag; VGA fallback remains available\n");
    }

    if (!efi_boot_services_active) {
        qemu_serial_write("[UEFI] Boot services already terminated by loader\n");
        return 1;
    }

    if (!efi_system_table || !efi_image_handle) {
        qemu_serial_write("[UEFI] ERROR: boot services active but EFI table/handle tag is missing\n");
        return 0;
    }

    /* EFI_SYSTEM_TABLE.BootServices is at offset 96 on AMD64. */
    const volatile uint8_t *system_table =
        (const volatile uint8_t *)(uintptr_t)efi_system_table;
    uint64_t boot_services = *(const volatile uint64_t *)(const void *)(system_table + 96U);
    if (!boot_services) {
        qemu_serial_write("[UEFI] ERROR: EFI BootServices pointer is null\n");
        return 0;
    }

    /* EFI_BOOT_SERVICES: GetMemoryMap=56, AllocatePool=64, ExitBootServices=232. */
    const volatile uint8_t *bs = (const volatile uint8_t *)(uintptr_t)boot_services;
    arkm_efi_get_memory_map_fn get_memory_map =
        (arkm_efi_get_memory_map_fn)(uintptr_t)
            *(const volatile uint64_t *)(const void *)(bs + 56U);
    arkm_efi_allocate_pool_fn allocate_pool =
        (arkm_efi_allocate_pool_fn)(uintptr_t)
            *(const volatile uint64_t *)(const void *)(bs + 64U);
    arkm_efi_exit_boot_services_fn exit_boot_services =
        (arkm_efi_exit_boot_services_fn)(uintptr_t)
            *(const volatile uint64_t *)(const void *)(bs + 232U);
    if (!get_memory_map || !allocate_pool || !exit_boot_services) {
        qemu_serial_write("[UEFI] ERROR: required BootServices function is null\n");
        return 0;
    }

    uint8_t *map_buffer = arkm_efi_static_memory_map;
    uint64_t map_capacity = sizeof(arkm_efi_static_memory_map);
    uint64_t map_key = 0;
    if (!arkm_efi_read_memory_map(get_memory_map, allocate_pool,
                                  &map_buffer, &map_capacity, &map_key)) {
        qemu_serial_write("[UEFI] ERROR: GetMemoryMap failed or map exceeded limit\n");
        return 0;
    }

    int exited = 0;
    for (uint32_t attempt = 0; attempt < 4U; ++attempt) {
        uint64_t status = exit_boot_services((void *)(uintptr_t)efi_image_handle,
                                             map_key);
        if (status == 0) {
            exited = 1;
            break;
        }
        if (attempt == 3U) break;

        /* Once ExitBootServices has been attempted, do not allocate memory.
         * EFI permits refreshing the map and retrying the exit operation. */
        uint64_t map_size = map_capacity;
        uint64_t descriptor_size = 0;
        uint32_t descriptor_version = 0;
        status = get_memory_map(&map_size, map_buffer, &map_key,
                                &descriptor_size, &descriptor_version);
        if (status != 0) {
            qemu_serial_write("[UEFI] ERROR: memory map refresh failed after ExitBootServices attempt\n");
            return 0;
        }
    }
    if (!exited) {
        qemu_serial_write("[UEFI] ERROR: ExitBootServices did not succeed\n");
        return 0;
    }

    qemu_serial_write("[UEFI] ExitBootServices PASS\n");
    return 1;
}
