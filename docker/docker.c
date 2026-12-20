#include "arkm/kernel.h"
#include "arkm/docker.h"

/* =========================================================================
 * ARKM native Docker-compatible container engine
 *
 * Images live in LUNAFS as ARKMDKR1 bundles under /system/docker.  A
 * container materializes its merged root filesystem from the persisted
 * docker-save tar and executes a Ring-3 ELF inside an ARKM-X namespace and
 * an ARKM6 process identity with microkernel service registration.
 * ========================================================================= */

docker_image_t docker_images[DOCKER_MAX_IMAGES];
docker_container_t docker_containers[DOCKER_MAX_CONTAINERS];
uint32_t docker_image_count = 0U;
uint32_t docker_container_count = 0U;

static uint32_t dk_window_cascade = 0U;
static uint32_t dk_container_serial = 0U;

/* -------------------------------------------------------------------------
 * Small formatting / output helpers
 * ------------------------------------------------------------------------- */

static uint32_t dk_u32_str(uint32_t v, char *out) {
    char tmp[12];
    uint32_t n = 0U;
    if (v == 0U) tmp[n++] = '0';
    while (v > 0U) {
        tmp[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    for (uint32_t i = 0U; i < n; ++i) out[i] = tmp[n - 1U - i];
    out[n] = '\0';
    return n;
}

static uint32_t dk_i32_str(int32_t v, char *out) {
    if (v < 0) {
        out[0] = '-';
        return 1U + dk_u32_str((uint32_t)(-(v + 1)) + 1U, out + 1U);
    }
    return dk_u32_str((uint32_t)v, out);
}

static uint32_t dk_u64_str(uint64_t v, char *out) {
    char tmp[24];
    uint32_t n = 0U;
    if (v == 0ULL) tmp[n++] = '0';
    while (v > 0ULL) {
        tmp[n++] = (char)('0' + (uint32_t)(v % 10ULL));
        v /= 10ULL;
    }
    for (uint32_t i = 0U; i < n; ++i) out[i] = tmp[n - 1U - i];
    out[n] = '\0';
    return n;
}

static void dk_hex64(uint64_t v, char *out) {
    static const char hex[] = "0123456789abcdef";
    out[0] = '0';
    out[1] = 'x';
    for (int i = 15; i >= 0; --i) {
        out[2 + i] = hex[(uint32_t)(v & 0xFULL)];
        v >>= 4;
    }
    out[18] = '\0';
}

static void dk_cat(char *dst, uint32_t cap, const char *s) {
    (void)dk_strlcat(dst, s ? s : "", cap);
}

static void dk_cat_u32(char *dst, uint32_t cap, uint32_t v) {
    char num[16];
    dk_u32_str(v, num);
    dk_cat(dst, cap, num);
}

static void dk_cat_i32(char *dst, uint32_t cap, int32_t v) {
    char num[16];
    dk_i32_str(v, num);
    dk_cat(dst, cap, num);
}

static void dk_cat_u64(char *dst, uint32_t cap, uint64_t v) {
    char num[24];
    dk_u64_str(v, num);
    dk_cat(dst, cap, num);
}

/* Serial-only line with the canonical [DOCKER] prefix. */
static void dk_serial_line(const char *text) {
    qemu_serial_write("[DOCKER] ");
    qemu_serial_write(text ? text : "");
    qemu_serial_write("\n");
}

/* Shell + serial output used by the DOCKER shell namespace. */
static void docker_out(const char *text) {
    if (!text) text = "";
    print_string(cursor_x, cursor_y, text, 0, 255, 255);
    shell_newline();
    qemu_serial_write("[DOCKER] ");
    qemu_serial_write(text);
    qemu_serial_write("\n");
}

static void docker_error(const char *text) {
    char line[192];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "error: ");
    dk_cat(line, sizeof(line), text ? text : "unknown failure");
    print_string(cursor_x, cursor_y, line, 255, 80, 80);
    shell_newline();
    qemu_serial_write("[DOCKER] ");
    qemu_serial_write(line);
    qemu_serial_write("\n");
}

void docker_container_log(docker_container_t *c, const char *text) {
    if (!text) text = "";
    qemu_serial_write("[DOCKER] ");
    qemu_serial_write(text);
    qemu_serial_write("\n");
    if (!c) return;
    uint32_t len = dk_strlen(text);
    if (c->log_len >= DOCKER_LOG_BYTES) return;
    uint32_t avail = (DOCKER_LOG_BYTES - 1U) - c->log_len;
    uint32_t copy = len < avail ? len : avail;
    if (copy > 0U) {
        memcpy(c->log + c->log_len, text, copy);
        c->log_len += copy;
    }
    if (c->log_len + 1U < DOCKER_LOG_BYTES) {
        c->log[c->log_len++] = '\n';
        c->log[c->log_len] = '\0';
    }
}

void docker_container_log_value(docker_container_t *c, const char *label, uint32_t value) {
    char line[128];
    line[0] = '\0';
    dk_cat(line, sizeof(line), label);
    dk_cat(line, sizeof(line), "=");
    dk_cat_u32(line, sizeof(line), value);
    docker_container_log(c, line);
}

static void dk_log_container_created(docker_container_t *c) {
    char line[128];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "container ");
    dk_cat(line, sizeof(line), c->name);
    dk_cat(line, sizeof(line), " created");
    docker_container_log(c, line);
}

static void dk_log_container_started(docker_container_t *c) {
    char line[160];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "container ");
    dk_cat(line, sizeof(line), c->name);
    dk_cat(line, sizeof(line), " started pid=");
    dk_cat_u32(line, sizeof(line), c->pid);
    dk_cat(line, sizeof(line), " ns=");
    dk_cat_u32(line, sizeof(line), c->ns_id);
    docker_container_log(c, line);
}

static void dk_log_container_exited(docker_container_t *c) {
    char line[128];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "container ");
    dk_cat(line, sizeof(line), c->name);
    dk_cat(line, sizeof(line), " exited (code=");
    dk_cat_i32(line, sizeof(line), c->exit_code);
    dk_cat(line, sizeof(line), ")");
    docker_container_log(c, line);
}

/* -------------------------------------------------------------------------
 * Table lookup
 * ------------------------------------------------------------------------- */

static void dk_image_alias(const char *name, char *alias, uint32_t cap) {
    if (!alias || cap == 0U) return;
    alias[0] = '\0';
    if (!name) return;
    const char *last_slash = NULL;
    const char *colon = NULL;
    for (const char *p = name; *p; ++p) {
        if (*p == '/') { last_slash = p; colon = NULL; }
        else if (*p == ':' && (!last_slash || p > last_slash)) colon = p;
    }
    if (colon) {
        uint32_t n = (uint32_t)(colon - name);
        if (n >= cap) n = cap - 1U;
        memcpy(alias, name, n);
        alias[n] = '\0';
    } else {
        (void)dk_strlcpy(alias, name, cap);
    }
}

static void dk_recount_containers(void) {
    uint32_t n = 0U;
    for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i)
        if (docker_containers[i].used) n++;
    docker_container_count = n;
}

static void dk_recount_images_local(void) {
    uint32_t n = 0U;
    for (uint32_t i = 0U; i < DOCKER_MAX_IMAGES; ++i)
        if (docker_images[i].used) n++;
    docker_image_count = n;
}

static int dk_id_prefix(const char *id, const char *ref) {
    uint32_t ref_len = dk_strlen(ref);
    if (ref_len == 0U) return 0;
    for (uint32_t i = 0U; i < ref_len; ++i) {
        if (id[i] == '\0' || id[i] != ref[i]) return 0;
    }
    return 1;
}

int docker_find_image(const char *ref) {
    if (!ref || !ref[0]) return -1;
    for (uint32_t i = 0U; i < DOCKER_MAX_IMAGES; ++i) {
        if (docker_images[i].used && dk_streq(docker_images[i].id, ref)) return (int)i;
    }
    for (uint32_t i = 0U; i < DOCKER_MAX_IMAGES; ++i) {
        if (!docker_images[i].used) continue;
        if (dk_streq(docker_images[i].name, ref) || dk_streq(docker_images[i].alias, ref))
            return (int)i;
    }
    if (dk_strlen(ref) >= 4U) {
        for (uint32_t i = 0U; i < DOCKER_MAX_IMAGES; ++i) {
            if (docker_images[i].used && dk_id_prefix(docker_images[i].id, ref))
                return (int)i;
        }
    }
    return -1;
}

int docker_find_container(const char *ref) {
    if (!ref || !ref[0]) return -1;
    for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i) {
        if (docker_containers[i].used && dk_streq(docker_containers[i].id, ref))
            return (int)i;
    }
    for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i) {
        if (docker_containers[i].used && dk_streq(docker_containers[i].name, ref))
            return (int)i;
    }
    if (dk_strlen(ref) >= 4U) {
        for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i) {
            if (docker_containers[i].used && dk_id_prefix(docker_containers[i].id, ref))
                return (int)i;
        }
    }
    return -1;
}

const char *docker_state_name(uint8_t state) {
    switch (state) {
        case DOCKER_STATE_CREATED: return "Created";
        case DOCKER_STATE_RUNNING: return "Running";
        case DOCKER_STATE_EXITED:  return "Exited";
        case DOCKER_STATE_STOPPED: return "Stopped";
        default: return "Unknown";
    }
}

/* -------------------------------------------------------------------------
 * Container creation
 * ------------------------------------------------------------------------- */

static void dk_make_container_id(const char *image_id, const char *name,
                                 uint64_t tick, uint32_t serial,
                                 char out[16]) {
    char seed[160];
    seed[0] = '\0';
    dk_cat(seed, sizeof(seed), image_id ? image_id : "");
    dk_cat(seed, sizeof(seed), "|");
    dk_cat(seed, sizeof(seed), name ? name : "");
    dk_cat(seed, sizeof(seed), "|");
    dk_cat_u64(seed, sizeof(seed), tick);
    dk_cat(seed, sizeof(seed), "|");
    dk_cat_u32(seed, sizeof(seed), serial);
    char hex[65];
    docker_sha256_hex(seed, dk_strlen(seed), hex);
    memcpy(out, hex, 12U);
    out[12] = '\0';
}

int docker_create_container(const char *image_ref, const char *name,
                            const char *cmd_override, char *err, uint32_t errsz) {
    int imgidx = docker_find_image(image_ref);
    if (imgidx < 0) {
        dk_seterr(err, errsz, "image not found");
        return -1;
    }
    int slot = -1;
    for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i) {
        if (!docker_containers[i].used) { slot = (int)i; break; }
    }
    if (slot < 0) {
        dk_seterr(err, errsz, "container table full");
        return -1;
    }
    docker_container_t *c = &docker_containers[slot];
    memset(c, 0, sizeof(*c));
    c->used = 1U;
    c->state = DOCKER_STATE_CREATED;
    c->image_index = (uint32_t)imgidx;
    (void)dk_strlcpy(c->image_id, docker_images[imgidx].id, sizeof(c->image_id));
    c->cfg = docker_images[imgidx].cfg;
    if (cmd_override && cmd_override[0]) {
        if (dk_strlcpy(c->cfg.cmd, cmd_override, sizeof(c->cfg.cmd)) != 0) {
            c->used = 0U;
            dk_seterr(err, errsz, "command override is too long");
            return -1;
        }
        dk_config_finalize(&c->cfg);
    }
    if (name && name[0]) {
        if (dk_strlen(name) >= sizeof(c->name)) {
            c->used = 0U;
            dk_seterr(err, errsz, "container name is too long");
            return -1;
        }
        for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i) {
            if (docker_containers[i].used && dk_streq(docker_containers[i].name, name)) {
                c->used = 0U;
                dk_seterr(err, errsz, "container name already in use");
                return -1;
            }
        }
        (void)dk_strlcpy(c->name, name, sizeof(c->name));
    }
    uint32_t serial = ++dk_container_serial;
    dk_make_container_id(c->image_id, c->name, timer_ticks, serial, c->id);
    if (c->name[0] == '\0') {
        char auto_name[16];
        auto_name[0] = '\0';
        dk_cat(auto_name, sizeof(auto_name), "arkm_");
        char short_id[8];
        memcpy(short_id, c->id, 6U);
        short_id[6] = '\0';
        dk_cat(auto_name, sizeof(auto_name), short_id);
        (void)dk_strlcpy(c->name, auto_name, sizeof(c->name));
    }
    c->mem_limit_pages = DOCKER_DEFAULT_MEM_PAGES;
    c->created_tick = timer_ticks;
    c->svc_id = -1;
    c->win_id = -1;
    dk_recount_containers();
    dk_log_container_created(c);
    return slot;
}

/* -------------------------------------------------------------------------
 * In-memory Ring-3 ELF loader for container rootfs binaries
 * ------------------------------------------------------------------------- */

static void dk_cleanup_failed_window(int win_id) {
    if (win_id >= 0 && win_id < MAX_WINDOWS) {
        windows[win_id].visible = 0U;
        if (win_id == num_windows - 1) num_windows--;
    }
}

static int docker_launch_elf(docker_container_t *c, const uint8_t *elf, uint32_t elf_size,
                             char *err, uint32_t errsz) {
    if (!elf || elf_size < sizeof(struct Elf64_Ehdr)) {
        dk_seterr(err, errsz, "ELF image is too small");
        return -1;
    }
    struct Elf64_Ehdr ehdr;
    memcpy(&ehdr, elf, sizeof(ehdr));
    if (ehdr.e_ident[0] != 0x7FU || ehdr.e_ident[1] != 'E' ||
        ehdr.e_ident[2] != 'L' || ehdr.e_ident[3] != 'F' ||
        ehdr.e_type != 2U || ehdr.e_machine != 0x3EU || ehdr.e_version != 1U ||
        ehdr.e_ehsize != sizeof(struct Elf64_Ehdr) ||
        ehdr.e_phentsize != sizeof(struct Elf64_Phdr) ||
        (ehdr.e_phoff & 7ULL) != 0ULL ||
        ehdr.e_phnum == 0U || ehdr.e_phnum > 32U) {
        dk_seterr(err, errsz, "ELF header validation failed");
        return -1;
    }
    uint64_t phdr_bytes = (uint64_t)ehdr.e_phnum * sizeof(struct Elf64_Phdr);
    if (ehdr.e_phoff > elf_size || phdr_bytes > (uint64_t)elf_size - ehdr.e_phoff) {
        dk_seterr(err, errsz, "ELF program headers exceed image size");
        return -1;
    }

    uint64_t *app_pml4 = app_vmm_create_address_space();
    if (!app_pml4) {
        dk_seterr(err, errsz, "cannot allocate container address space");
        return -1;
    }

    int nsid = arkm_xns_create(c->name, 0ULL, (uint64_t)c->mem_limit_pages, 1U);
    if (nsid < 0) {
        uint64_t old_cr3 = 0ULL;
        __asm__ volatile("mov %%cr3, %0" : "=r"(old_cr3));
        arkm_loader_discard_address_space(app_pml4, old_cr3, 0x71U);
        dk_seterr(err, errsz, "cannot create ARKM-X namespace");
        return -1;
    }
    if (!arkm_x7_ns_bind_cr3((uint64_t)app_pml4, (uint32_t)nsid)) {
        uint64_t old_cr3 = 0ULL;
        __asm__ volatile("mov %%cr3, %0" : "=r"(old_cr3));
        arkm_loader_discard_address_space(app_pml4, old_cr3, 0x72U);
        dk_seterr(err, errsz, "cannot bind namespace to address space");
        return -1;
    }

    uint64_t old_cr3 = 0ULL;
    __asm__ volatile("mov %%cr3, %0" : "=r"(old_cr3));
    uint64_t entry = ehdr.e_entry;
    uint64_t charged_pages = 0ULL;
    int load_ok = 1;

    for (uint32_t i = 0U; i < ehdr.e_phnum && load_ok; ++i) {
        struct Elf64_Phdr ph;
        memcpy(&ph, elf + (size_t)ehdr.e_phoff + (size_t)i * sizeof(ph), sizeof(ph));
        if (ph.p_type != PT_LOAD) continue;

        uint64_t memsz = ph.p_memsz;
        uint64_t filesz = ph.p_filesz;
        uint64_t offset = ph.p_offset;
        uint64_t vaddr = ph.p_vaddr;

        if (memsz == 0ULL) {
            if (filesz != 0ULL) load_ok = 0;
            continue;
        }
        if (filesz > memsz || vaddr >= AEGIS_USER_TOP ||
            memsz > (uint64_t)AEGIS_USER_TOP - vaddr ||
            offset > elf_size || filesz > (uint64_t)elf_size - offset ||
            ((ph.p_flags & 0x1U) && (ph.p_flags & 0x2U))) {
            arkm_prod_state.invariant_failures++;
            load_ok = 0;
            break;
        }

        uint64_t segment_end = vaddr + memsz;
        uint64_t start_page = vaddr & ~0xFFFULL;
        uint64_t end_page = (segment_end + PAGE_SIZE - 1ULL) & ~0xFFFULL;
        if (end_page < segment_end || end_page > AEGIS_USER_TOP) {
            load_ok = 0;
            break;
        }

        uint64_t segment_flags = 0x05ULL; /* PRESENT | USER */
        if (ph.p_flags & 0x2U) segment_flags |= 0x02ULL;
        if (!(ph.p_flags & 0x1U) && aegis_nxe_enabled)
            segment_flags |= (1ULL << 63);

        for (uint64_t virt = start_page; virt < end_page; virt += PAGE_SIZE) {
            if (app_vmm_user_page_mapped(app_pml4, virt)) continue;
            void *page = pmm_alloc_page();
            if (!page) { load_ok = 0; break; }
            memset(page, 0, PAGE_SIZE);
            if (!app_vmm_map_user_page(app_pml4, virt, (uint64_t)page, segment_flags)) {
                pmm_free_page(page);
                load_ok = 0;
                break;
            }
            if (arkm_x7_vm_map_charge((uint64_t)app_pml4, 1ULL) == (uint64_t)-1) {
                load_ok = 0;
                break;
            }
            charged_pages++;
        }
        if (!load_ok) break;

        if (filesz != 0ULL || memsz > filesz) {
            /* ELF text pages are mapped read-only for Ring-3 execution.  The
             * kernel loader populates them through the new address space, so
             * suspend CR0.WP for this CPU while copying and keep interrupts
             * masked across the temporary page-table switch. */
            uint64_t cr0 = 0ULL;
            uint64_t saved_flags = 0ULL;
            __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
            __asm__ volatile("pushfq\n\tcli\n\tpopq %0" : "=r"(saved_flags) :: "memory");
            __asm__ volatile("mov %0, %%cr0" : : "r"(cr0 & ~(1ULL << 16)) : "memory");
            __asm__ volatile("mov %0, %%cr3" : : "r"((uint64_t)app_pml4) : "memory");
            if (filesz != 0ULL)
                memcpy((void *)(uintptr_t)vaddr, elf + (size_t)offset, (size_t)filesz);
            if (memsz > filesz)
                memset((void *)(uintptr_t)(vaddr + filesz), 0, (size_t)(memsz - filesz));
            __asm__ volatile("mov %0, %%cr3" : : "r"(old_cr3) : "memory");
            __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
            __asm__ volatile("pushq %0\n\tpopfq" : : "r"(saved_flags) : "memory");
        }
    }

    if (load_ok) {
        int entry_executable = 0;
        for (uint32_t i = 0U; i < ehdr.e_phnum; ++i) {
            struct Elf64_Phdr ph;
            memcpy(&ph, elf + (size_t)ehdr.e_phoff + (size_t)i * sizeof(ph), sizeof(ph));
            if (ph.p_type != PT_LOAD || !(ph.p_flags & 0x1U) || ph.p_memsz == 0ULL)
                continue;
            uint64_t seg_start = ph.p_vaddr;
            uint64_t seg_end = seg_start + ph.p_memsz;
            if (entry >= seg_start && entry < seg_end) {
                entry_executable = 1;
                break;
            }
        }
        if (!entry_executable) load_ok = 0;
    }

    const uint64_t app_stack_base = 0x70000000ULL;
    if (load_ok) {
        for (uint32_t i = 0U; i < 16U; ++i) {
            uint64_t stack_va = app_stack_base + (uint64_t)i * PAGE_SIZE;
            if (app_vmm_user_page_mapped(app_pml4, stack_va)) { load_ok = 0; break; }
            void *stack_page = pmm_alloc_page();
            if (!stack_page) { load_ok = 0; break; }
            memset(stack_page, 0, PAGE_SIZE);
            if (!app_vmm_map_user_page(app_pml4, stack_va, (uint64_t)stack_page,
                                       0x07ULL | (aegis_nxe_enabled ? (1ULL << 63) : 0ULL))) {
                pmm_free_page(stack_page);
                load_ok = 0;
                break;
            }
            if (arkm_x7_vm_map_charge((uint64_t)app_pml4, 1ULL) == (uint64_t)-1) {
                load_ok = 0;
                break;
            }
            charged_pages++;
        }
    }

    if (!load_ok) {
        if (charged_pages) arkm_x7_vm_unmap_release((uint64_t)app_pml4, charged_pages);
        arkm_x7_ns_release_binding((uint64_t)app_pml4);
        arkm_loader_discard_address_space(app_pml4, old_cr3, 0x73U);
        dk_seterr(err, errsz, "ELF segments are invalid or namespace memory limit reached");
        return -1;
    }

    int win_id = window_create(300 + (int)dk_window_cascade, 200 + (int)dk_window_cascade,
                               200, 200, num_windows);
    if (win_id < 0 || win_id >= MAX_WINDOWS) {
        if (charged_pages) arkm_x7_vm_unmap_release((uint64_t)app_pml4, charged_pages);
        arkm_x7_ns_release_binding((uint64_t)app_pml4);
        arkm_loader_discard_address_space(app_pml4, old_cr3, 0x74U);
        dk_seterr(err, errsz, "no window available for container display");
        return -1;
    }
    dk_window_cascade += 40U;
    if (dk_window_cascade > 200U) dk_window_cascade = 0U;

    memset(&arkm_boot_app_context, 0, sizeof(arkm_boot_app_context));
    /* Enter at RSP % 16 == 8 so a standard `push %rbp` prologue leaves RBP
     * 16-byte aligned and aligned SSE stack spills in Ring-3 code do not
     * raise #GP. This mirrors the ABI alignment after a CALL. */
    uint64_t app_entry_rsp = app_stack_base + (16ULL * PAGE_SIZE) - 8ULL;
    arkm_boot_app_context.cr3 = (uint64_t)app_pml4;
    arkm_boot_app_context.rsp = app_entry_rsp;
    arkm_boot_app_context.entry = entry;
    arkm_boot_app_context.window_buffer = windows[win_id].buffer;
    arkm_boot_app_context.valid = 1U;
    arkm_boot_app_context.uid = 1000U;
    arkm_boot_app_context.gid = 1000U;
    arkm_boot_app_context.euid = 1000U;
    arkm_boot_app_context.egid = 1000U;
    arkm_boot_app_context.brk_start = 0x50000000ULL;
    arkm_boot_app_context.brk_current = 0x50000000ULL;
    for (int fd = 0; fd < 16; ++fd) arkm_boot_app_context.fd_table[fd].in_use = 0;

    advanced_security_attach_process(arkm_boot_app_context.cr3,
                                     arkm_boot_app_context.uid,
                                     arkm_boot_app_context.gid);
    uint32_t app_pid = arkm6_register_process(arkm_boot_app_context.cr3, 1U, c->name,
                                              AMP_ROLE_GENERAL);
    if (app_pid == 0U) {
        memset(&arkm_boot_app_context, 0, sizeof(arkm_boot_app_context));
        dk_cleanup_failed_window(win_id);
        (void)advanced_security_detach_process((uint64_t)app_pml4);
        if (charged_pages) arkm_x7_vm_unmap_release((uint64_t)app_pml4, charged_pages);
        arkm_x7_ns_release_binding((uint64_t)app_pml4);
        arkm_loader_discard_address_space(app_pml4, old_cr3, 0x75U);
        dk_seterr(err, errsz, "cannot register container process");
        return -1;
    }

    memset(&arkm_boot_app_context, 0, sizeof(arkm_boot_app_context));
    int svc_id = microkernel_register_service(c->name, (uint64_t)app_pml4,
                                              app_entry_rsp,
                                              entry, win_id);
    if (svc_id < 0) {
        dk_cleanup_failed_window(win_id);
        (void)arkm6_exit_process_identity(app_pid, (uint64_t)app_pml4, 0xFFU, 4U);
        arkm_x7_ns_release_binding((uint64_t)app_pml4);
        dk_seterr(err, errsz, "cannot register container microkernel service");
        return -1;
    }

    c->cr3 = (uint64_t)app_pml4;
    c->ns_id = (uint32_t)nsid;
    c->pid = app_pid;
    c->svc_id = svc_id;
    c->win_id = win_id;
    c->state = DOCKER_STATE_RUNNING;
    c->started_tick = timer_ticks;
    c->exit_code = 0;
    c->exit_code_valid = 0U;

    __atomic_store_n(&arkm_ring3_schedule_pending, 1U, __ATOMIC_RELEASE);
    compositor_mark_full_dirty();
    if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    if (total_cpu_cores > 3U) apic_send_wakeup(local_apic_ids[3]);
    return 0;
}

/* -------------------------------------------------------------------------
 * Container start / sync / stop
 * ------------------------------------------------------------------------- */

static uint32_t dk_rootfs_used_count(const docker_rootfs_entry_t *entries, uint32_t max) {
    uint32_t n = 0U;
    if (!entries) return 0U;
    for (uint32_t i = 0U; i < max; ++i)
        if (entries[i].used) n++;
    return n;
}

int docker_start_container(docker_container_t *c, char *err, uint32_t errsz) {
    if (!c || !c->used) { dk_seterr(err, errsz, "container not found"); return -1; }
    if (c->state == DOCKER_STATE_RUNNING) {
        dk_seterr(err, errsz, "container is already running");
        return -1;
    }
    if (c->image_index >= DOCKER_MAX_IMAGES || !docker_images[c->image_index].used) {
        dk_seterr(err, errsz, "image backing this container no longer exists");
        return -1;
    }

    /* Materialize the merged root filesystem from the persisted LUNAFS
     * bundle outside the loader lock. */
    if (dk_rootfs_used_count(c->rootfs, DOCKER_ROOTFS_MAX_FILES) == 0U) {
        char eerr[64];
        eerr[0] = '\0';
        if (dk_extract_image_rootfs((int)c->image_index, c->rootfs,
                                    DOCKER_ROOTFS_MAX_FILES, eerr, sizeof(eerr)) != 0) {
            dk_seterr(err, errsz, eerr[0] ? eerr : "cannot extract container rootfs");
            return -1;
        }
    }
    dk_rootfs_stats(c->rootfs, DOCKER_ROOTFS_MAX_FILES, &c->rootfs_file_count,
                    &c->rootfs_bytes);
    dk_config_finalize(&c->cfg);

    char exe_norm[DOCKER_PATH_MAX];
    if (c->cfg.exe[0] == '\0' ||
        dk_path_norm(c->cfg.exe, exe_norm, sizeof(exe_norm)) != 0 ||
        exe_norm[0] == '\0') {
        dk_seterr(err, errsz, "container has no executable entrypoint");
        return -1;
    }
    docker_rootfs_entry_t *exe = dk_rootfs_find(c->rootfs, DOCKER_ROOTFS_MAX_FILES, exe_norm);
    if (!exe || exe->is_dir || !exe->data || exe->size == 0U) {
        dk_seterr(err, errsz, "entrypoint binary not found in container rootfs");
        return -1;
    }

    luna_fs_lock_enter();
    spin_lock(&arkm_loader_lock);
    int rc = docker_launch_elf(c, exe->data, exe->size, err, errsz);
    spin_unlock(&arkm_loader_lock);
    luna_fs_lock_leave();
    if (rc != 0) return -1;

    dk_log_container_started(c);
    return 0;
}

void docker_sync_container(docker_container_t *c) {
    if (!c || !c->used || c->state != DOCKER_STATE_RUNNING) return;
    arkm6_process_t *proc = arkm6_find_process(c->pid);
    int exited = 0;
    if (!proc) {
        exited = 1;
    } else if (proc->state == ARKM6_PROC_EXITED ||
               proc->lifecycle == ARKM6_LIFE_EXITED ||
               proc->lifecycle == ARKM6_LIFE_REAPED) {
        exited = 1;
    }
    if (!exited) return;
    int32_t code = 0;
    if (proc) {
        code = (int32_t)proc->exit_code;
        /* A stop request that had to be force-delivered reports the stop
         * trampoline code; the Docker stop path records 137/0 itself. */
    } else if (c->exit_code_valid) {
        code = c->exit_code;
    }
    c->state = DOCKER_STATE_EXITED;
    c->exit_code = code;
    c->exit_code_valid = 1U;
    c->finished_tick = timer_ticks;
    if (c->cr3) arkm_x7_ns_release_binding(c->cr3);
    dk_log_container_exited(c);
}

int docker_stop_container(docker_container_t *c, int kill, char *err, uint32_t errsz) {
    if (!c || !c->used) { dk_seterr(err, errsz, "container not found"); return -1; }
    if (c->state != DOCKER_STATE_RUNNING) return 0;

    uint64_t cr3 = c->cr3;
    uint64_t target = cr3 & ~0xFFFULL;

    /* Retire the microkernel service slot first so sys_exit cannot schedule
     * an automatic restart for a container we intentionally stop. */
    uint64_t gflags = 0ULL;
    arkm_lock_irqsave(&arkm_service_graph_lock, &gflags);
    int count = registered_services_count;
    if (count < 0) count = 0;
    if (count > MAX_MICRO_SERVICES) count = MAX_MICRO_SERVICES;
    for (int i = 0; i < count; ++i) {
        micro_service_slot_t *slot = &micro_registry[i];
        if (slot->cr3 == cr3 && slot->active_status == 1) {
            slot->active_status = 0;
            slot->restart_pending = 0U;
            slot->retired_cr3 = cr3;
            slot->cr3 = 0ULL;
            slot->rsp = 0ULL;
            slot->entry = 0ULL;
            break;
        }
    }
    arkm_unlock_irqrestore(&arkm_service_graph_lock, gflags);

    if (c->win_id >= 2 && c->win_id < MAX_WINDOWS) windows[c->win_id].visible = 0U;

    __atomic_store_n(&arkm_oom_stop_reason, ARKM_STOP_REASON_DEPENDENCY, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_oom_stop_pid, c->pid, __ATOMIC_RELAXED);
    __atomic_store_n(&arkm_oom_stop_cr3, target, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_oom_stop_ack, 0U, __ATOMIC_RELEASE);

    uint64_t tsc_hz = arkm_tsc_diagnostics.frequency_hz;
    if (tsc_hz == 0ULL) tsc_hz = 1000000000ULL;
    uint64_t deadline = arkm_tsc_read_raw() + tsc_hz * 5ULL;
    uint64_t last_send = 0ULL;
    int exited = 0;
    for (;;) {
        arkm6_process_t *proc = arkm6_find_process(c->pid);
        if (!proc || proc->state == ARKM6_PROC_EXITED ||
            proc->lifecycle == ARKM6_LIFE_EXITED ||
            proc->lifecycle == ARKM6_LIFE_REAPED) {
            exited = 1;
            break;
        }
        uint64_t now_raw = arkm_tsc_read_raw();
        if (now_raw >= deadline) break;
        if (now_raw - last_send >= tsc_hz / 20ULL) {
            last_send = now_raw;
            uint64_t online = __atomic_load_n(&smp_online_mask, __ATOMIC_ACQUIRE);
            for (uint32_t s = 0U; s < 32U; ++s) {
                if ((online & (1ULL << s)) == 0ULL) continue;
                if (__atomic_load_n(&arkm_cpu_active_cr3[s], __ATOMIC_ACQUIRE) == target)
                    (void)arkm_apic_send_fixed_ipi(local_apic_ids[s],
                                                   (uint8_t)ARKM_PROCESS_STOP_VECTOR);
            }
        }
        __asm__ volatile("pause" ::: "memory");
        __asm__ volatile("pause" ::: "memory");
        __asm__ volatile("pause" ::: "memory");
        __asm__ volatile("pause" ::: "memory");
    }

    __atomic_store_n(&arkm_oom_stop_cr3, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_oom_stop_pid, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&arkm_oom_stop_reason, ARKM_STOP_REASON_NONE, __ATOMIC_RELEASE);
    __atomic_store_n(&arkm_oom_stop_ack, 0U, __ATOMIC_RELEASE);

    c->state = DOCKER_STATE_STOPPED;
    c->exit_code = kill ? 137 : 0;
    c->exit_code_valid = 1U;
    c->finished_tick = timer_ticks;
    if (cr3) arkm_x7_ns_release_binding(cr3);
    dk_log_container_exited(c);
    (void)exited;
    return 0;
}

void docker_tick(void) {
    for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i) {
        if (docker_containers[i].used &&
            docker_containers[i].state == DOCKER_STATE_RUNNING)
            docker_sync_container(&docker_containers[i]);
    }
}

/* -------------------------------------------------------------------------
 * Boot-time initialization and LUNAFS image reload
 * ------------------------------------------------------------------------- */

void docker_init(void) {
    qemu_serial_write("[DOCKER] init\n");
    if (!luna_fs_ready) {
        qemu_serial_write("[DOCKER] LUNAFS offline; image bundles unavailable\n");
        return;
    }
    if (luna_create_path(DOCKER_IMAGE_DIR, LUNA_INODE_DIR) < 0) {
        qemu_serial_write("[DOCKER] cannot create image directory\n");
        return;
    }
    luna_dirent_t ents[8];
    uint32_t count = 0U;
    if (luna_list_path(DOCKER_IMAGE_DIR, ents, 8U, &count) != 0) count = 0U;
    for (uint32_t i = 0U; i < count; ++i) {
        if (ents[i].kind != LUNA_INODE_FILE) continue;
        const char *fname = ents[i].name;
        uint32_t nlen = dk_strlen(fname);
        if (nlen < 5U || !dk_streq(fname + nlen - 4U, ".dkr")) continue;

        char path[64];
        path[0] = '\0';
        dk_cat(path, sizeof(path), DOCKER_IMAGE_DIR "/");
        dk_cat(path, sizeof(path), fname);

        docker_buf_t bundle;
        uint32_t tar_len = 0U;
        char idbuf[24], namebuf[48];
        char lerr[80];
        idbuf[0] = '\0'; namebuf[0] = '\0'; lerr[0] = '\0';
        if (dk_read_bundle(path, &bundle, &tar_len, idbuf, sizeof(idbuf),
                           namebuf, sizeof(namebuf), lerr, sizeof(lerr)) != 0) {
            char line[160];
            line[0] = '\0';
            dk_cat(line, sizeof(line), "bundle reload failed: ");
            dk_cat(line, sizeof(line), lerr[0] ? lerr : path);
            dk_serial_line(line);
            continue;
        }
        if (idbuf[0] == '\0') {
            docker_buf_free(&bundle);
            continue;
        }
        int duplicate = 0;
        for (uint32_t j = 0U; j < DOCKER_MAX_IMAGES; ++j) {
            if (docker_images[j].used && dk_streq(docker_images[j].id, idbuf)) {
                duplicate = 1;
                break;
            }
        }
        if (duplicate) { docker_buf_free(&bundle); continue; }

        const uint8_t *tar = bundle.base + 512U;
        docker_manifest_t man;
        docker_config_t cfg;
        lerr[0] = '\0';
        if (dk_parse_manifest(tar, tar_len, &man, lerr, sizeof(lerr)) != 0 ||
            dk_parse_config(tar, tar_len, man.config_path, &cfg, lerr, sizeof(lerr)) != 0) {
            char line[160];
            line[0] = '\0';
            dk_cat(line, sizeof(line), "bundle metadata invalid: ");
            dk_cat(line, sizeof(line), lerr[0] ? lerr : path);
            dk_serial_line(line);
            docker_buf_free(&bundle);
            continue;
        }
        dk_config_finalize(&cfg);
        if (namebuf[0] == '\0' && man.repotag[0])
            (void)dk_strlcpy(namebuf, man.repotag, sizeof(namebuf));
        if (namebuf[0] == '\0')
            (void)dk_strlcpy(namebuf, "arkm/image:latest", sizeof(namebuf));

        int slot = -1;
        for (uint32_t j = 0U; j < DOCKER_MAX_IMAGES; ++j) {
            if (!docker_images[j].used) { slot = (int)j; break; }
        }
        if (slot < 0) { docker_buf_free(&bundle); break; }

        docker_image_t *img = &docker_images[slot];
        memset(img, 0, sizeof(*img));
        img->used = 1U;
        (void)dk_strlcpy(img->id, idbuf, sizeof(img->id));
        (void)dk_strlcpy(img->name, namebuf, sizeof(img->name));
        dk_image_alias(img->name, img->alias, sizeof(img->alias));
        (void)dk_strlcpy(img->path, path, sizeof(img->path));
        img->bundle_size = bundle.len;
        img->created_tick = timer_ticks;
        img->cfg = cfg;
        for (uint32_t l = 0U; l < man.layer_count && l < DOCKER_MAX_LAYERS; ++l)
            (void)dk_strlcpy(img->cfg.layer_ids[l], man.layer_paths[l],
                             sizeof(img->cfg.layer_ids[0]));
        img->cfg.layer_count = man.layer_count;
        dk_recount_images_local();

        char line[160];
        line[0] = '\0';
        dk_cat(line, sizeof(line), "reloaded image ");
        dk_cat(line, sizeof(line), img->name);
        dk_cat(line, sizeof(line), " (");
        dk_cat(line, sizeof(line), img->id);
        dk_cat(line, sizeof(line), ")");
        dk_serial_line(line);
        docker_buf_free(&bundle);
    }
}

/* -------------------------------------------------------------------------
 * DOCKER shell namespace
 * ------------------------------------------------------------------------- */

#define DK_MAX_ARGS 20
#define DK_ARG_LEN  96

static int dk_split_args(char *s, char *argv[DK_MAX_ARGS], int max_args) {
    int argc = 0;
    char *p = s;
    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char *out = p;
        char *dst = p;
        char quote = 0;
        if (*p == '"' || *p == '\'') { quote = *p++; out = p; }
        while (*p) {
            if (quote) {
                if (*p == quote) { p++; break; }
                *dst++ = *p++;
            } else {
                if (*p == ' ' || *p == '\t') break;
                *dst++ = *p++;
            }
        }
        if (quote && *p == '\0' && dst == out) break;
        if (*p == ' ' || *p == '\t') p++;
        *dst = '\0';
        if (dst != out || quote) argv[argc++] = out;
    }
    if (argc <= max_args) argv[argc] = NULL;
    return argc;
}

static void docker_print_help(void) {
    docker_out("ARKM Docker Engine " DOCKER_ENGINE_VERSION);
    docker_out("usage: DOCKER <command> [args]");
    docker_out("  version | info | images | ps [-a]");
    docker_out("  load <file>");
    docker_out("  build [-t tag] [-f Dockerfile] [context]");
    docker_out("  create [--name N] <image> [cmd]");
    docker_out("  start <container> | stop <container> | kill <container>");
    docker_out("  run [--name N] <image> [cmd]");
    docker_out("  rm [-f] <container> | inspect <obj> | logs <container>");
    docker_out("  exec <container> <ls|cat|env|pwd|cmd|write|rm|mkdir> ...");
    docker_out("  commit <container> <tag> | tag <image> <tag> | rmi <image>");
}

static void docker_print_image_row(const docker_image_t *img) {
    char line[160];
    line[0] = '\0';
    dk_cat(line, sizeof(line), img->id);
    dk_cat(line, sizeof(line), "  ");
    dk_cat(line, sizeof(line), img->name);
    dk_cat(line, sizeof(line), "  ");
    dk_cat_u32(line, sizeof(line), img->cfg.env_count);
    dk_cat(line, sizeof(line), "env ");
    dk_cat_u32(line, sizeof(line), img->cfg.layer_count);
    dk_cat(line, sizeof(line), "layers ");
    dk_cat_u32(line, sizeof(line), img->bundle_size);
    dk_cat(line, sizeof(line), "B");
    docker_out(line);
}

static void docker_print_ps_row(docker_container_t *c, int all) {
    if (!all && c->state != DOCKER_STATE_RUNNING) return;
    char line[192];
    line[0] = '\0';
    dk_cat(line, sizeof(line), c->id);
    dk_cat(line, sizeof(line), "  ");
    dk_cat(line, sizeof(line), c->name);
    dk_cat(line, sizeof(line), "  ");
    dk_cat(line, sizeof(line), c->image_id);
    dk_cat(line, sizeof(line), "  ");
    dk_cat(line, sizeof(line), docker_state_name(c->state));
    if (c->state == DOCKER_STATE_EXITED || c->state == DOCKER_STATE_STOPPED) {
        dk_cat(line, sizeof(line), "(");
        dk_cat_i32(line, sizeof(line), c->exit_code);
        dk_cat(line, sizeof(line), ")");
    }
    if (c->state == DOCKER_STATE_RUNNING) {
        dk_cat(line, sizeof(line), " pid=");
        dk_cat_u32(line, sizeof(line), c->pid);
    }
    docker_out(line);
}

static int dk_resolve_in_container(docker_container_t *c, const char *path,
                                   char *out, uint32_t cap) {
    char tmp[192];
    if (path[0] == '/') {
        (void)dk_strlcpy(tmp, path, sizeof(tmp));
    } else {
        const char *wd = c->cfg.workdir[0] ? c->cfg.workdir : "/";
        (void)dk_strlcpy(tmp, wd, sizeof(tmp));
        uint32_t wl = dk_strlen(tmp);
        if (wl == 0U || tmp[wl - 1U] != '/') (void)dk_strlcat(tmp, "/", sizeof(tmp));
        (void)dk_strlcat(tmp, path, sizeof(tmp));
    }
    return dk_path_norm(tmp, out, cap);
}

static int docker_exec_command(docker_container_t *c, int argc, char **argv) {
    if (argc < 3) {
        docker_error("usage: DOCKER exec <container> <cmd> [args]");
        return -1;
    }
    const char *sub = argv[2];
    if (dk_ieq(sub, "ls")) {
        uint32_t files = 0U, bytes = 0U;
        dk_rootfs_stats(c->rootfs, DOCKER_ROOTFS_MAX_FILES, &files, &bytes);
        char line[192];
        line[0] = '\0';
        dk_cat(line, sizeof(line), "rootfs files=");
        dk_cat_u32(line, sizeof(line), files);
        dk_cat(line, sizeof(line), " bytes=");
        dk_cat_u32(line, sizeof(line), bytes);
        docker_out(line);
        for (uint32_t i = 0U; i < DOCKER_ROOTFS_MAX_FILES; ++i) {
            docker_rootfs_entry_t *e = &c->rootfs[i];
            if (!e->used) continue;
            line[0] = '\0';
            dk_cat(line, sizeof(line), e->is_dir ? "d " : "- ");
            dk_cat_u32(line, sizeof(line), e->is_dir ? 0U : e->size);
            dk_cat(line, sizeof(line), " /");
            dk_cat(line, sizeof(line), e->path);
            docker_out(line);
        }
        return 0;
    }
    if (dk_ieq(sub, "env")) {
        for (uint32_t i = 0U; i < c->cfg.env_count && i < DOCKER_MAX_ENV; ++i)
            docker_out(c->cfg.env[i]);
        return 0;
    }
    if (dk_ieq(sub, "pwd")) {
        docker_out(c->cfg.workdir[0] ? c->cfg.workdir : "/");
        return 0;
    }
    if (dk_ieq(sub, "cmd")) {
        docker_out(c->cfg.cmd[0] ? c->cfg.cmd : "(none)");
        return 0;
    }
    if (dk_ieq(sub, "cat")) {
        if (argc < 4) { docker_error("cat requires a path"); return -1; }
        char rpath[DOCKER_PATH_MAX];
        if (dk_resolve_in_container(c, argv[3], rpath, sizeof(rpath)) != 0) {
            docker_error("invalid path");
            return -1;
        }
        docker_rootfs_entry_t *e = dk_rootfs_find(c->rootfs, DOCKER_ROOTFS_MAX_FILES, rpath);
        if (!e || e->is_dir) { docker_error("file not found in container rootfs"); return -1; }
        char line[192];
        line[0] = '\0';
        dk_cat(line, sizeof(line), "/");
        dk_cat(line, sizeof(line), e->path);
        dk_cat(line, sizeof(line), ": ");
        uint32_t n = e->size < 96U ? e->size : 96U;
        for (uint32_t i = 0U; i < n; ++i) {
            char ch = (char)e->data[i];
            uint32_t ll = dk_strlen(line);
            if (ll + 2U >= sizeof(line)) break;
            line[ll] = (ch == '\n' || ch == '\r' || ch == '\t') ? ' ' : ch;
            line[ll + 1U] = '\0';
        }
        docker_out(line);
        return 0;
    }
    if (dk_ieq(sub, "write")) {
        if (argc < 5) { docker_error("write requires path and text"); return -1; }
        char rpath[DOCKER_PATH_MAX];
        if (dk_resolve_in_container(c, argv[3], rpath, sizeof(rpath)) != 0 || rpath[0] == '\0') {
            docker_error("invalid path");
            return -1;
        }
        char data[192];
        data[0] = '\0';
        for (int i = 4; i < argc; ++i) {
            if (i > 4) dk_cat(data, sizeof(data), " ");
            dk_cat(data, sizeof(data), argv[i]);
        }
        if (dk_rootfs_write(c->rootfs, DOCKER_ROOTFS_MAX_FILES, rpath,
                            (const uint8_t *)data, dk_strlen(data), 0644U) != 0) {
            docker_error("write failed (rootfs full)");
            return -1;
        }
        dk_rootfs_stats(c->rootfs, DOCKER_ROOTFS_MAX_FILES, &c->rootfs_file_count,
                        &c->rootfs_bytes);
        docker_out("wrote file");
        return 0;
    }
    if (dk_ieq(sub, "rm")) {
        if (argc < 4) { docker_error("rm requires a path"); return -1; }
        char rpath[DOCKER_PATH_MAX];
        if (dk_resolve_in_container(c, argv[3], rpath, sizeof(rpath)) != 0 ||
            dk_rootfs_remove(c->rootfs, DOCKER_ROOTFS_MAX_FILES, rpath) != 0) {
            docker_error("rm failed: path not found");
            return -1;
        }
        dk_rootfs_stats(c->rootfs, DOCKER_ROOTFS_MAX_FILES, &c->rootfs_file_count,
                        &c->rootfs_bytes);
        docker_out("removed");
        return 0;
    }
    if (dk_ieq(sub, "mkdir")) {
        if (argc < 4) { docker_error("mkdir requires a path"); return -1; }
        char rpath[DOCKER_PATH_MAX];
        if (dk_resolve_in_container(c, argv[3], rpath, sizeof(rpath)) != 0 ||
            rpath[0] == '\0' ||
            dk_rootfs_mkdir_p(c->rootfs, DOCKER_ROOTFS_MAX_FILES, rpath) != 0) {
            docker_error("mkdir failed (rootfs full)");
            return -1;
        }
        docker_out("directory created");
        return 0;
    }
    docker_error("unsupported exec command");
    return -1;
}

static void docker_inspect_container(docker_container_t *c) {
    char line[192];
    char hex[24];
    docker_out("Container:");
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Id: "); dk_cat(line, sizeof(line), c->id); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Name: "); dk_cat(line, sizeof(line), c->name); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Image: "); dk_cat(line, sizeof(line), c->image_id); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  State: "); dk_cat(line, sizeof(line), docker_state_name(c->state)); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Pid: "); dk_cat_u32(line, sizeof(line), c->pid); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Namespace: "); dk_cat_u32(line, sizeof(line), c->ns_id); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Service: "); dk_cat_i32(line, sizeof(line), c->svc_id); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Window: "); dk_cat_i32(line, sizeof(line), c->win_id); docker_out(line);
    if (c->cr3) {
        dk_hex64(c->cr3, hex);
        line[0] = '\0'; dk_cat(line, sizeof(line), "  Cr3: "); dk_cat(line, sizeof(line), hex); docker_out(line);
    }
    line[0] = '\0'; dk_cat(line, sizeof(line), "  ExitCode: "); dk_cat_i32(line, sizeof(line), c->exit_code);
    dk_cat(line, sizeof(line), c->exit_code_valid ? " (valid)" : " (pending)"); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  MemoryLimitPages: "); dk_cat_u32(line, sizeof(line), c->mem_limit_pages); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  RootfsFiles: "); dk_cat_u32(line, sizeof(line), c->rootfs_file_count);
    dk_cat(line, sizeof(line), " Bytes: "); dk_cat_u32(line, sizeof(line), c->rootfs_bytes); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  CreatedTick: "); dk_cat_u64(line, sizeof(line), c->created_tick); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  StartedTick: "); dk_cat_u64(line, sizeof(line), c->started_tick);
    dk_cat(line, sizeof(line), " FinishedTick: "); dk_cat_u64(line, sizeof(line), c->finished_tick); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Exe: "); dk_cat(line, sizeof(line), c->cfg.exe); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Cmd: "); dk_cat(line, sizeof(line), c->cfg.cmd[0] ? c->cfg.cmd : "(none)"); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Entrypoint: "); dk_cat(line, sizeof(line), c->cfg.entrypoint[0] ? c->cfg.entrypoint : "(none)"); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Workdir: "); dk_cat(line, sizeof(line), c->cfg.workdir[0] ? c->cfg.workdir : "/"); docker_out(line);
    for (uint32_t i = 0U; i < c->cfg.env_count && i < DOCKER_MAX_ENV; ++i) {
        line[0] = '\0'; dk_cat(line, sizeof(line), "  Env: "); dk_cat(line, sizeof(line), c->cfg.env[i]); docker_out(line);
    }
    for (uint32_t i = 0U; i < c->cfg.label_count && i < DOCKER_MAX_LABELS; ++i) {
        line[0] = '\0'; dk_cat(line, sizeof(line), "  Label: "); dk_cat(line, sizeof(line), c->cfg.labels[i]); docker_out(line);
    }
    for (uint32_t i = 0U; i < c->cfg.port_count && i < DOCKER_MAX_PORTS; ++i) {
        line[0] = '\0'; dk_cat(line, sizeof(line), "  Port: "); dk_cat(line, sizeof(line), c->cfg.ports[i]); docker_out(line);
    }
}

static void docker_inspect_image(const docker_image_t *img) {
    char line[192];
    docker_out("Image:");
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Id: "); dk_cat(line, sizeof(line), img->id); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Name: "); dk_cat(line, sizeof(line), img->name); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Alias: "); dk_cat(line, sizeof(line), img->alias); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Bundle: "); dk_cat(line, sizeof(line), img->path); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Size: "); dk_cat_u32(line, sizeof(line), img->bundle_size);
    dk_cat(line, sizeof(line), " Layers: "); dk_cat_u32(line, sizeof(line), img->cfg.layer_count); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Exe: "); dk_cat(line, sizeof(line), img->cfg.exe); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Cmd: "); dk_cat(line, sizeof(line), img->cfg.cmd[0] ? img->cfg.cmd : "(none)"); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Entrypoint: "); dk_cat(line, sizeof(line), img->cfg.entrypoint[0] ? img->cfg.entrypoint : "(none)"); docker_out(line);
    line[0] = '\0'; dk_cat(line, sizeof(line), "  Workdir: "); dk_cat(line, sizeof(line), img->cfg.workdir[0] ? img->cfg.workdir : "/");
    dk_cat(line, sizeof(line), " Arch: "); dk_cat(line, sizeof(line), img->cfg.arch);
    dk_cat(line, sizeof(line), " Os: "); dk_cat(line, sizeof(line), img->cfg.os); docker_out(line);
    for (uint32_t i = 0U; i < img->cfg.env_count && i < DOCKER_MAX_ENV; ++i) {
        line[0] = '\0'; dk_cat(line, sizeof(line), "  Env: "); dk_cat(line, sizeof(line), img->cfg.env[i]); docker_out(line);
    }
    for (uint32_t i = 0U; i < img->cfg.label_count && i < DOCKER_MAX_LABELS; ++i) {
        line[0] = '\0'; dk_cat(line, sizeof(line), "  Label: "); dk_cat(line, sizeof(line), img->cfg.labels[i]); docker_out(line);
    }
    for (uint32_t i = 0U; i < img->cfg.port_count && i < DOCKER_MAX_PORTS; ++i) {
        line[0] = '\0'; dk_cat(line, sizeof(line), "  Port: "); dk_cat(line, sizeof(line), img->cfg.ports[i]); docker_out(line);
    }
    for (uint32_t i = 0U; i < img->cfg.layer_count && i < DOCKER_MAX_LAYERS; ++i) {
        line[0] = '\0'; dk_cat(line, sizeof(line), "  Layer: "); dk_cat(line, sizeof(line), img->cfg.layer_ids[i]); docker_out(line);
    }
}

static void docker_announce_image(int idx) {
    if (idx < 0 || idx >= (int)DOCKER_MAX_IMAGES) return;
    docker_image_t *img = &docker_images[idx];
    char line[192];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "loaded image ");
    dk_cat(line, sizeof(line), img->name);
    dk_cat(line, sizeof(line), " (");
    dk_cat(line, sizeof(line), img->id);
    dk_cat(line, sizeof(line), ")");
    dk_serial_line(line);
    line[0] = '\0';
    dk_cat(line, sizeof(line), "persisted image ");
    dk_cat(line, sizeof(line), img->id);
    dk_cat(line, sizeof(line), " at ");
    dk_cat(line, sizeof(line), img->path);
    dk_serial_line(line);
    docker_out(line);
}

static int docker_cmd_load(int argc, char **argv) {
    if (argc < 2) { docker_error("usage: DOCKER load <file>"); return -1; }
    char lerr[96];
    lerr[0] = '\0';
    int idx = -1;
    if (argv[1][0] == '/') {
        idx = docker_image_load_luna(argv[1], lerr, sizeof(lerr));
        if (idx < 0) idx = docker_image_load_vfs(argv[1], lerr, sizeof(lerr));
    } else {
        idx = docker_image_load_vfs(argv[1], lerr, sizeof(lerr));
        if (idx < 0) idx = docker_image_load_luna(argv[1], lerr, sizeof(lerr));
    }
    if (idx < 0) {
        docker_error(lerr[0] ? lerr : "image load failed");
        return -1;
    }
    docker_announce_image(idx);
    return 0;
}

static int docker_cmd_build(int argc, char **argv) {
    const char *tag = NULL;
    const char *df = NULL;
    const char *ctx = "/";
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (dk_streq(argv[i], "-t")) {
            if (i + 1 >= argc) { docker_error("-t requires a tag"); return -1; }
            tag = argv[++i];
        } else if (dk_streq(argv[i], "-f")) {
            if (i + 1 >= argc) { docker_error("-f requires a Dockerfile path"); return -1; }
            df = argv[++i];
        } else {
            docker_error("unsupported build flag");
            return -1;
        }
        i++;
    }
    if (i < argc) ctx = argv[i++];
    if (i < argc) { docker_error("unexpected extra build argument"); return -1; }
    char berr[96];
    berr[0] = '\0';
    int idx = docker_image_build(tag, df, ctx, berr, sizeof(berr));
    if (idx < 0) {
        docker_error(berr[0] ? berr : "build failed");
        return -1;
    }
    docker_announce_image(idx);
    return 0;
}

static int docker_cmd_create(int argc, char **argv, int run_after) {
    const char *name = NULL;
    int i = 1;
    while (i < argc && dk_streq(argv[i], "--name")) {
        if (i + 1 >= argc) { docker_error("--name requires a value"); return -1; }
        name = argv[i + 1];
        i += 2;
    }
    if (i >= argc) { docker_error("image reference required"); return -1; }
    const char *image = argv[i++];
    char cmd_override[96];
    cmd_override[0] = '\0';
    while (i < argc) {
        if (cmd_override[0]) dk_cat(cmd_override, sizeof(cmd_override), " ");
        dk_cat(cmd_override, sizeof(cmd_override), argv[i++]);
    }
    char cerr[96];
    cerr[0] = '\0';
    int idx = docker_create_container(image, name, cmd_override[0] ? cmd_override : NULL,
                                      cerr, sizeof(cerr));
    if (idx < 0) {
        docker_error(cerr[0] ? cerr : "create failed");
        return -1;
    }
    docker_container_t *c = &docker_containers[idx];
    char line[160];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "container ");
    dk_cat(line, sizeof(line), c->id);
    dk_cat(line, sizeof(line), " (");
    dk_cat(line, sizeof(line), c->name);
    dk_cat(line, sizeof(line), ") created");
    docker_out(line);
    if (run_after) {
        char serr[96];
        serr[0] = '\0';
        if (docker_start_container(c, serr, sizeof(serr)) != 0) {
            docker_error(serr[0] ? serr : "start failed");
            return -1;
        }
        docker_out("container started");
    }
    return 0;
}

static int docker_cmd_remove(int argc, char **argv) {
    int force = 0;
    int i = 1;
    if (i < argc && dk_streq(argv[i], "-f")) { force = 1; i++; }
    if (i >= argc) { docker_error("usage: DOCKER rm [-f] <container>"); return -1; }
    int idx = docker_find_container(argv[i]);
    if (idx < 0) { docker_error("container not found"); return -1; }
    docker_container_t *c = &docker_containers[idx];
    if (c->state == DOCKER_STATE_RUNNING) {
        if (!force) {
            docker_error("container is running (use -f to force)");
            return -1;
        }
        char serr[96];
        serr[0] = '\0';
        if (docker_stop_container(c, 1, serr, sizeof(serr)) != 0) {
            docker_error(serr[0] ? serr : "stop failed");
            return -1;
        }
    }
    char line[160];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "container ");
    dk_cat(line, sizeof(line), c->name);
    dk_cat(line, sizeof(line), " removed");
    docker_container_log(c, line);
    if (c->cr3) arkm_x7_ns_release_binding(c->cr3);
    dk_rootfs_clear(c->rootfs, DOCKER_ROOTFS_MAX_FILES);
    memset(c, 0, sizeof(*c));
    dk_recount_containers();
    docker_out(line);
    return 0;
}

static int docker_cmd_inspect(int argc, char **argv) {
    if (argc < 2) { docker_error("usage: DOCKER inspect <container|image>"); return -1; }
    int cidx = docker_find_container(argv[1]);
    if (cidx >= 0) {
        docker_sync_container(&docker_containers[cidx]);
        docker_inspect_container(&docker_containers[cidx]);
        return 0;
    }
    int iidx = docker_find_image(argv[1]);
    if (iidx >= 0) {
        docker_inspect_image(&docker_images[iidx]);
        return 0;
    }
    docker_error("no such container or image");
    return -1;
}

static int docker_cmd_logs(int argc, char **argv) {
    if (argc < 2) { docker_error("usage: DOCKER logs <container>"); return -1; }
    int idx = docker_find_container(argv[1]);
    if (idx < 0) { docker_error("container not found"); return -1; }
    docker_container_t *c = &docker_containers[idx];
    docker_sync_container(c);
    if (c->log_len == 0U) {
        docker_out("(no log output)");
        return 0;
    }
    char line[160];
    uint32_t pos = 0U;
    while (pos < c->log_len) {
        uint32_t start = pos;
        while (pos < c->log_len && c->log[pos] != '\n') pos++;
        uint32_t n = pos - start;
        if (n >= sizeof(line)) n = sizeof(line) - 1U;
        memcpy(line, c->log + start, n);
        line[n] = '\0';
        if (line[0]) docker_out(line);
        if (pos < c->log_len && c->log[pos] == '\n') pos++;
    }
    return 0;
}

static int docker_cmd_commit(int argc, char **argv) {
    if (argc < 3) { docker_error("usage: DOCKER commit <container> <tag>"); return -1; }
    int idx = docker_find_container(argv[1]);
    if (idx < 0) { docker_error("container not found"); return -1; }
    char cerr[96];
    cerr[0] = '\0';
    int iidx = docker_image_commit(&docker_containers[idx], argv[2], cerr, sizeof(cerr));
    if (iidx < 0) {
        docker_error(cerr[0] ? cerr : "commit failed");
        return -1;
    }
    docker_announce_image(iidx);
    return 0;
}

static int docker_cmd_tag(int argc, char **argv) {
    if (argc < 3) { docker_error("usage: DOCKER tag <image> <newtag>"); return -1; }
    int idx = docker_find_image(argv[1]);
    if (idx < 0) { docker_error("image not found"); return -1; }
    char newtag[48];
    if (dk_strlcpy(newtag, argv[2], sizeof(newtag)) != 0) {
        docker_error("tag is too long");
        return -1;
    }
    if (strchr_dk(newtag, ':') == NULL) {
        if (dk_strlcat(newtag, ":latest", sizeof(newtag)) != 0) {
            docker_error("tag is too long");
            return -1;
        }
    }
    docker_image_t *img = &docker_images[idx];
    docker_buf_t bundle;
    uint32_t tar_len = 0U;
    char err[80];
    err[0] = '\0';
    if (dk_read_bundle(img->path, &bundle, &tar_len, NULL, 0U, NULL, 0U,
                       err, sizeof(err)) != 0) {
        docker_error(err[0] ? err : "cannot read image bundle");
        return -1;
    }
    int rc = dk_write_bundle(img->id, newtag, bundle.base + 512U, tar_len,
                             err, sizeof(err));
    docker_buf_free(&bundle);
    if (rc != 0) {
        docker_error(err[0] ? err : "cannot write tagged bundle");
        return -1;
    }
    (void)dk_strlcpy(img->name, newtag, sizeof(img->name));
    dk_image_alias(newtag, img->alias, sizeof(img->alias));
    char line[160];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "tagged ");
    dk_cat(line, sizeof(line), img->id);
    dk_cat(line, sizeof(line), " as ");
    dk_cat(line, sizeof(line), img->name);
    docker_out(line);
    return 0;
}

static int docker_cmd_rmi(int argc, char **argv) {
    if (argc < 2) { docker_error("usage: DOCKER rmi <image>"); return -1; }
    int idx = docker_find_image(argv[1]);
    if (idx < 0) { docker_error("image not found"); return -1; }
    char err[96];
    err[0] = '\0';
    if (docker_image_remove(idx, argv[1], err, sizeof(err)) != 0) {
        docker_error(err[0] ? err : "rmi failed");
        return -1;
    }
    char line[128];
    line[0] = '\0';
    dk_cat(line, sizeof(line), "image removed: ");
    dk_cat(line, sizeof(line), argv[1]);
    docker_out(line);
    return 0;
}

static int docker_dispatch(int argc, char **argv) {
    if (argc <= 0) { docker_print_help(); return 0; }
    const char *cmd = argv[0];
    if (dk_ieq(cmd, "help")) { docker_print_help(); return 0; }
    if (dk_ieq(cmd, "version")) {
        char line[128];
        line[0] = '\0';
        dk_cat(line, sizeof(line), "ARKM Docker Engine " DOCKER_ENGINE_VERSION
               " (API " DOCKER_API_VERSION ")");
        docker_out(line);
        docker_out("native x86_64 UEFI kernel engine; ARKM-X namespaces + ARKM6 services");
        return 0;
    }
    if (dk_ieq(cmd, "info")) {
        docker_tick();
        char line[192];
        docker_out("ARKM Docker Engine " DOCKER_ENGINE_VERSION " (API " DOCKER_API_VERSION ")");
        line[0] = '\0';
        dk_cat(line, sizeof(line), "Images: "); dk_cat_u32(line, sizeof(line), docker_image_count);
        dk_cat(line, sizeof(line), "  Containers: "); dk_cat_u32(line, sizeof(line), docker_container_count);
        docker_out(line);
        line[0] = '\0';
        dk_cat(line, sizeof(line), "Storage: " DOCKER_IMAGE_DIR " (LUNAFS bundles, ");
        dk_cat_u32(line, sizeof(line), DOCKER_MAX_IMAGES);
        dk_cat(line, sizeof(line), " image slots, ");
        dk_cat_u32(line, sizeof(line), DOCKER_MAX_CONTAINERS);
        dk_cat(line, sizeof(line), " container slots)");
        docker_out(line);
        line[0] = '\0';
        dk_cat(line, sizeof(line), "Driver: native-arkm  Namespace: ARKM-X  Process: ARKM6  Memory/page limit: ");
        dk_cat_u32(line, sizeof(line), DOCKER_DEFAULT_MEM_PAGES);
        docker_out(line);
        return 0;
    }
    if (dk_ieq(cmd, "images")) {
        docker_out("REPOSITORY                         TAG/ID       SIZE");
        if (docker_image_count == 0U) { docker_out("(no images)"); return 0; }
        for (uint32_t i = 0U; i < DOCKER_MAX_IMAGES; ++i)
            if (docker_images[i].used) docker_print_image_row(&docker_images[i]);
        return 0;
    }
    if (dk_ieq(cmd, "ps")) {
        docker_tick();
        int all = (argc > 1 && dk_streq(argv[1], "-a"));
        docker_out("CONTAINER     NAME            IMAGE         STATE");
        int any = 0;
        for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i) {
            if (!docker_containers[i].used) continue;
            if (!all && docker_containers[i].state != DOCKER_STATE_RUNNING) continue;
            docker_print_ps_row(&docker_containers[i], all);
            any = 1;
        }
        if (!any) docker_out("(no containers)");
        return 0;
    }
    if (dk_ieq(cmd, "load")) return docker_cmd_load(argc, argv);
    if (dk_ieq(cmd, "build")) return docker_cmd_build(argc, argv);
    if (dk_ieq(cmd, "create")) return docker_cmd_create(argc, argv, 0);
    if (dk_ieq(cmd, "run")) return docker_cmd_create(argc, argv, 1);
    if (dk_ieq(cmd, "start")) {
        if (argc < 2) { docker_error("usage: DOCKER start <container>"); return -1; }
        int idx = docker_find_container(argv[1]);
        if (idx < 0) { docker_error("container not found"); return -1; }
        char err[96];
        err[0] = '\0';
        if (docker_start_container(&docker_containers[idx], err, sizeof(err)) != 0) {
            docker_error(err[0] ? err : "start failed");
            return -1;
        }
        docker_out("container started");
        return 0;
    }
    if (dk_ieq(cmd, "stop") || dk_ieq(cmd, "kill")) {
        if (argc < 2) { docker_error("usage: DOCKER stop|kill <container>"); return -1; }
        int idx = docker_find_container(argv[1]);
        if (idx < 0) { docker_error("container not found"); return -1; }
        docker_container_t *c = &docker_containers[idx];
        if (c->state != DOCKER_STATE_RUNNING) {
            docker_out("container is not running");
            return 0;
        }
        char err[96];
        err[0] = '\0';
        int kill = dk_ieq(cmd, "kill");
        if (docker_stop_container(c, kill, err, sizeof(err)) != 0) {
            docker_error(err[0] ? err : "stop failed");
            return -1;
        }
        char line[128];
        line[0] = '\0';
        dk_cat(line, sizeof(line), "container ");
        dk_cat(line, sizeof(line), c->name);
        dk_cat(line, sizeof(line), kill ? " killed" : " stopped");
        docker_out(line);
        return 0;
    }
    if (dk_ieq(cmd, "rm")) return docker_cmd_remove(argc, argv);
    if (dk_ieq(cmd, "inspect")) return docker_cmd_inspect(argc, argv);
    if (dk_ieq(cmd, "logs")) return docker_cmd_logs(argc, argv);
    if (dk_ieq(cmd, "exec")) {
        if (argc < 2) { docker_error("usage: DOCKER exec <container> <cmd>"); return -1; }
        int idx = docker_find_container(argv[1]);
        if (idx < 0) { docker_error("container not found"); return -1; }
        docker_sync_container(&docker_containers[idx]);
        return docker_exec_command(&docker_containers[idx], argc, argv);
    }
    if (dk_ieq(cmd, "commit")) return docker_cmd_commit(argc, argv);
    if (dk_ieq(cmd, "tag")) return docker_cmd_tag(argc, argv);
    if (dk_ieq(cmd, "rmi")) return docker_cmd_rmi(argc, argv);
    docker_error("unknown DOCKER subcommand (try DOCKER help)");
    return -1;
}

int docker_shell_command(const char *args) {
    docker_tick();
    char work[384];
    const char *src = args ? args : "";
    while (*src == ' ' || *src == '\t') src++;
    (void)dk_strlcpy(work, src, sizeof(work));
    char *argv[DK_MAX_ARGS + 1];
    int argc = dk_split_args(work, argv, DK_MAX_ARGS);
    for (int i = 0; i < argc; ++i) {
        if (dk_strlen(argv[i]) >= DK_ARG_LEN) {
            docker_error("argument is too long");
            docker_tick();
            return -1;
        }
    }
    int rc = docker_dispatch(argc, argv);
    docker_tick();
    return rc;
}

/* -------------------------------------------------------------------------
 * Boot-time self-test
 *
 * Synthesizes a real two-layer docker-save tar containing the compiled
 * Ring-3 DOCKER.ELF binary, imports and persists the bundle through LUNAFS,
 * reloads and verifies the manifest/config/rootfs (including whiteout
 * application), creates and starts a container, and waits for Ring-3 exit.
 * ------------------------------------------------------------------------- */

int docker_self_test(void) {
    char err[96];
    err[0] = '\0';

    docker_buf_t elf;
    int elf_ready = 0;
    docker_buf_t layer1, layer2, outer, cfgjson, bundle;
    int layer1_ready = 0, layer2_ready = 0, outer_ready = 0;
    int cfgjson_ready = 0, bundle_ready = 0;
    uint32_t val_pages = 0U;
    docker_rootfs_entry_t *val = NULL;
    int result = -1;

    if (dk_vfs_read_file("DOCKER.ELF", &elf, 256U * 1024U, err, sizeof(err)) != 0) {
        qemu_serial_write("[DOCKER] self-test FAIL: cannot read DOCKER.ELF from VFS\n");
        return -1;
    }
    elf_ready = 1;

    /* Layer 1: executable + fixture files. */
    {
        uint32_t pages = (elf.len + 12U * 1024U + (uint32_t)PAGE_SIZE - 1U) /
                         (uint32_t)PAGE_SIZE;
        if (pages == 0U) pages = 1U;
        if (docker_buf_init(&layer1, pages) != 0)
            goto fail_setup;
        layer1_ready = 1;
        static const char rel[] = "ARKM Docker self-test image\n";
        static const char obs[] = "obsolete file removed by layer two\n";
        if (dk_tar_build_entry(&layer1, "bin", NULL, 0U, '5', 0755U) != 0 ||
            dk_tar_build_entry(&layer1, "etc", NULL, 0U, '5', 0755U) != 0 ||
            dk_tar_build_entry(&layer1, "tmp", NULL, 0U, '5', 0755U) != 0 ||
            dk_tar_build_entry(&layer1, "bin/dockerapp", elf.base, elf.len, '0', 0755U) != 0 ||
            dk_tar_build_entry(&layer1, "etc/arkm-release", (const uint8_t *)rel,
                               (uint32_t)(sizeof(rel) - 1U), '0', 0644U) != 0 ||
            dk_tar_build_entry(&layer1, "tmp/obsolete.txt", (const uint8_t *)obs,
                               (uint32_t)(sizeof(obs) - 1U), '0', 0644U) != 0 ||
            dk_tar_finish(&layer1) != 0) {
            dk_seterr(err, sizeof(err), "cannot build self-test layer 1 tar");
            goto fail_done;
        }
    }

    /* Layer 2: adds etc/layer2.txt and whiteouts tmp/obsolete.txt. */
    {
        if (docker_buf_init(&layer2, 1U) != 0) {
            dk_seterr(err, sizeof(err), "no memory for layer 2");
            goto fail_done;
        }
        layer2_ready = 1;
        static const char l2[] = "merged from layer two\n";
        if (dk_tar_build_entry(&layer2, "etc/layer2.txt", (const uint8_t *)l2,
                               (uint32_t)(sizeof(l2) - 1U), '0', 0644U) != 0 ||
            dk_tar_build_entry(&layer2, "tmp/.wh.obsolete.txt", NULL, 0U, '0', 0644U) != 0 ||
            dk_tar_finish(&layer2) != 0) {
            dk_seterr(err, sizeof(err), "cannot build self-test layer 2 tar");
            goto fail_done;
        }
    }

    /* Image config JSON with env/cmd/entrypoint/workdir/ports/labels. */
    docker_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    (void)dk_strlcpy(cfg.arch, "amd64", sizeof(cfg.arch));
    (void)dk_strlcpy(cfg.os, "linux", sizeof(cfg.os));
    (void)dk_strlcpy(cfg.workdir, "/", sizeof(cfg.workdir));
    (void)dk_strlcpy(cfg.env[0], "ARKM_DOCKER_SELFTEST=1", sizeof(cfg.env[0]));
    (void)dk_strlcpy(cfg.env[1], "PATH=/bin", sizeof(cfg.env[1]));
    cfg.env_count = 2U;
    (void)dk_strlcpy(cfg.cmd, "/bin/dockerapp", sizeof(cfg.cmd));
    (void)dk_strlcpy(cfg.ports[0], "8080/tcp", sizeof(cfg.ports[0]));
    cfg.port_count = 1U;
    (void)dk_strlcpy(cfg.labels[0], "org.arkm.selftest=true", sizeof(cfg.labels[0]));
    cfg.label_count = 1U;
    dk_config_finalize(&cfg);
    if (docker_buf_init(&cfgjson, 1U) != 0) {
        dk_seterr(err, sizeof(err), "no memory for self-test config");
        goto fail_done;
    }
    cfgjson_ready = 1;
    if (dk_config_to_json(&cfg, &cfgjson) != 0) {
        dk_seterr(err, sizeof(err), "cannot encode self-test config");
        goto fail_done;
    }

    /* Outer docker-save archive. */
    {
        static const char manifest[] =
            "[{\"Config\":\"selftest/config.json\","
            "\"RepoTags\":[\"arkm/docker-selftest:latest\"],"
            "\"Layers\":[\"selftest/layer1.tar\",\"selftest/layer2.tar\"]}]";
        uint32_t mlen = (uint32_t)(sizeof(manifest) - 1U);
        uint64_t total = 1024ULL;
        total += 512ULL + (((uint64_t)cfgjson.len + 511ULL) / 512ULL) * 512ULL;
        total += 512ULL + (((uint64_t)layer1.len + 511ULL) / 512ULL) * 512ULL;
        total += 512ULL + (((uint64_t)layer2.len + 511ULL) / 512ULL) * 512ULL;
        total += 512ULL + (((uint64_t)mlen + 511ULL) / 512ULL) * 512ULL;
        if (total > DOCKER_MAX_TAR_BYTES) {
            dk_seterr(err, sizeof(err), "self-test bundle exceeds size limit");
            goto fail_done;
        }
        uint32_t pages = (uint32_t)((total + (uint64_t)PAGE_SIZE - 1ULL) /
                                    (uint64_t)PAGE_SIZE);
        if (docker_buf_init(&outer, pages) != 0) {
            dk_seterr(err, sizeof(err), "no contiguous memory for self-test bundle");
            goto fail_done;
        }
        outer_ready = 1;
        if (dk_tar_build_entry(&outer, "selftest/config.json", cfgjson.base,
                               cfgjson.len, '0', 0644U) != 0 ||
            dk_tar_build_entry(&outer, "selftest/layer1.tar", layer1.base,
                               layer1.len, '0', 0644U) != 0 ||
            dk_tar_build_entry(&outer, "selftest/layer2.tar", layer2.base,
                               layer2.len, '0', 0644U) != 0 ||
            dk_tar_build_entry(&outer, "manifest.json", (const uint8_t *)manifest,
                               mlen, '0', 0644U) != 0 ||
            dk_tar_finish(&outer) != 0) {
            dk_seterr(err, sizeof(err), "cannot assemble self-test docker-save tar");
            goto fail_done;
        }
    }

    int imgidx = docker_image_import_tar(outer.base, outer.len,
                                         "arkm/docker-selftest:latest",
                                         err, sizeof(err));
    if (imgidx < 0) {
        qemu_serial_write("[DOCKER] self-test FAIL: image import failed\n");
        goto fail_done;
    }
    docker_image_t *img = &docker_images[imgidx];
    {
        char line[192];
        line[0] = '\0';
        dk_cat(line, sizeof(line), "loaded image ");
        dk_cat(line, sizeof(line), img->name);
        dk_cat(line, sizeof(line), " (");
        dk_cat(line, sizeof(line), img->id);
        dk_cat(line, sizeof(line), ")");
        dk_serial_line(line);
        line[0] = '\0';
        dk_cat(line, sizeof(line), "persisted image ");
        dk_cat(line, sizeof(line), img->id);
        dk_cat(line, sizeof(line), " at ");
        dk_cat(line, sizeof(line), img->path);
        dk_serial_line(line);
    }
    char bundle_path[64];
    char expected_id[24];
    (void)dk_strlcpy(bundle_path, img->path, sizeof(bundle_path));
    (void)dk_strlcpy(expected_id, img->id, sizeof(expected_id));

    /* Read the persisted bundle back from LUNAFS and validate it. */
    uint32_t tar_len = 0U;
    char hid[24], hname[48];
    hid[0] = '\0'; hname[0] = '\0';
    if (dk_read_bundle(bundle_path, &bundle, &tar_len, hid, sizeof(hid),
                       hname, sizeof(hname), err, sizeof(err)) != 0) {
        dk_seterr(err, sizeof(err), "persisted bundle read failed");
        goto fail_done;
    }
    bundle_ready = 1;
    if (!dk_streq(hid, expected_id)) {
        dk_seterr(err, sizeof(err), "bundle header id mismatch");
        goto fail_done;
    }
    const uint8_t *btar = bundle.base + 512U;
    docker_manifest_t man;
    docker_config_t rcfg;
    if (dk_parse_manifest(btar, tar_len, &man, err, sizeof(err)) != 0 ||
        dk_parse_config(btar, tar_len, man.config_path, &rcfg, err, sizeof(err)) != 0) {
        goto fail_done;
    }
    dk_config_finalize(&rcfg);
    if (man.layer_count != 2U || !dk_streq(rcfg.exe, "/bin/dockerapp") ||
        !dk_streq(rcfg.workdir, "/") || rcfg.env_count != 2U ||
        rcfg.label_count != 1U || rcfg.port_count != 1U) {
        dk_seterr(err, sizeof(err), "bundle metadata verification failed");
        goto fail_done;
    }
    val = docker_rootfs_alloc(&val_pages);
    if (!val) {
        dk_seterr(err, sizeof(err), "no memory for rootfs verification");
        goto fail_done;
    }
    if (dk_extract_image_layers(val, DOCKER_ROOTFS_MAX_FILES, btar, tar_len,
                                &man, err, sizeof(err)) != 0) {
        goto fail_done;
    }
    if (dk_rootfs_find(val, DOCKER_ROOTFS_MAX_FILES, "tmp/obsolete.txt") != NULL) {
        dk_seterr(err, sizeof(err), "whiteout did not remove tmp/obsolete.txt");
        goto fail_done;
    }
    docker_rootfs_entry_t *l2 = dk_rootfs_find(val, DOCKER_ROOTFS_MAX_FILES, "etc/layer2.txt");
    docker_rootfs_entry_t *lrel = dk_rootfs_find(val, DOCKER_ROOTFS_MAX_FILES, "etc/arkm-release");
    docker_rootfs_entry_t *bapp = dk_rootfs_find(val, DOCKER_ROOTFS_MAX_FILES, "bin/dockerapp");
    if (!l2 || l2->is_dir || !lrel || lrel->is_dir || !bapp || bapp->is_dir) {
        dk_seterr(err, sizeof(err), "merged rootfs is missing expected files");
        goto fail_done;
    }
    if (bapp->size != elf.len || !bapp->data ||
        memcmp(bapp->data, elf.base, elf.len) != 0) {
        dk_seterr(err, sizeof(err), "executable bytes in rootfs differ from DOCKER.ELF");
        goto fail_done;
    }
    docker_rootfs_free(val, val_pages);
    val = NULL;
    docker_buf_free(&bundle);
    bundle_ready = 0;

    /* Reload through the public LUNAFS loader path to prove bundle import. */
    int reload_idx = docker_image_load_luna(bundle_path, err, sizeof(err));
    if (reload_idx < 0) goto fail_done;
    {
        char rline[160];
        rline[0] = '\0';
        dk_cat(rline, sizeof(rline), "reloaded image ");
        dk_cat(rline, sizeof(rline), docker_images[reload_idx].name);
        dk_cat(rline, sizeof(rline), " (");
        dk_cat(rline, sizeof(rline), docker_images[reload_idx].id);
        dk_cat(rline, sizeof(rline), ")");
        dk_serial_line(rline);
    }

    /* Re-verify the expected short id survived the reload. */
    if (!dk_streq(docker_images[reload_idx].id, expected_id)) {
        dk_seterr(err, sizeof(err), "reloaded image id mismatch");
        goto fail_done;
    }

    /* Create and start a real container. */
    int cidx = docker_create_container("arkm/docker-selftest:latest", "self-test",
                                       NULL, err, sizeof(err));
    if (cidx < 0) goto fail_done;
    docker_container_t *c = &docker_containers[cidx];
    if (docker_start_container(c, err, sizeof(err)) != 0) goto fail_done;
    if (c->state != DOCKER_STATE_RUNNING || c->pid == 0U || c->ns_id <= 1U ||
        c->svc_id < 0 || c->cr3 == 0ULL) {
        dk_seterr(err, sizeof(err), "container state verification failed");
        goto fail_done;
    }

    /* Dispatch the process on the Ring-3 AP pool.  The BSP stays at its
     * current priority with interrupts masked; the worker AP receives the
     * scheduler IPI and runs the process on its own interrupt-enabled
     * context while the BSP observes completion. */
    __atomic_store_n(&arkm_ring3_schedule_pending, 1U, __ATOMIC_RELEASE);
    arkm_ring3_scheduler_kick();
    uint64_t tsc_hz = arkm_tsc_diagnostics.frequency_hz;
    if (tsc_hz == 0ULL) tsc_hz = 1000000000ULL;
    uint64_t deadline = arkm_tsc_read_raw() + tsc_hz * 15ULL;
    uint32_t kick_iters = 0U;
    while (arkm_tsc_read_raw() < deadline) {
        docker_tick();
        if (c->state == DOCKER_STATE_EXITED) break;
        arkm6_process_t *dp = arkm6_find_process(c->pid);
        if (!dp || dp->cpu_owner == ARKM6_CPU_NONE) {
            if ((++kick_iters % 500000U) == 0U) {
                __atomic_store_n(&arkm_ring3_schedule_pending, 1U, __ATOMIC_RELEASE);
                arkm_ring3_scheduler_kick();
            }
        }
        __asm__ volatile("pause" ::: "memory");
        __asm__ volatile("pause" ::: "memory");
        __asm__ volatile("pause" ::: "memory");
        __asm__ volatile("pause" ::: "memory");
    }
    if (c->state != DOCKER_STATE_EXITED) {
        arkm6_process_t *dp = arkm6_find_process(c->pid);
        char dline[160];
        dline[0] = '\0';
        dk_cat(dline, sizeof(dline), "self-test timeout: proc=");
        if (dp) {
            dk_cat_u32(dline, sizeof(dline), dp->state);
            dk_cat(dline, sizeof(dline), "/");
            dk_cat_u32(dline, sizeof(dline), dp->lifecycle);
            dk_cat(dline, sizeof(dline), " owner=");
            dk_cat_u32(dline, sizeof(dline), dp->cpu_owner);
            dk_cat(dline, sizeof(dline), " ready=");
            dk_cat_u32(dline, sizeof(dline), dp->scheduler_ready);
        } else {
            dk_cat(dline, sizeof(dline), "null");
        }
        dk_cat(dline, sizeof(dline), " ipi=");
        dk_cat_u64(dline, sizeof(dline), arkm_ring3_schedule_ipi_count);
        dk_serial_line(dline);
        dk_seterr(err, sizeof(err), "container did not exit within 15 seconds");
        goto fail_done;
    }
    if (!c->exit_code_valid || c->exit_code != 0) {
        dk_seterr(err, sizeof(err), "container exited with a non-zero status");
        goto fail_done;
    }

    qemu_serial_write("[DOCKER] self-test PASS\n");
    result = 0;

fail_done:
    if (val) docker_rootfs_free(val, val_pages);
    if (bundle_ready) docker_buf_free(&bundle);
    if (cfgjson_ready) docker_buf_free(&cfgjson);
    if (outer_ready) docker_buf_free(&outer);
    if (layer2_ready) docker_buf_free(&layer2);
    if (layer1_ready) docker_buf_free(&layer1);
    if (elf_ready) docker_buf_free(&elf);
    if (result != 0) {
        char line[200];
        line[0] = '\0';
        dk_cat(line, sizeof(line), "[DOCKER] self-test FAIL: ");
        dk_cat(line, sizeof(line), err[0] ? err : "unknown failure");
        dk_cat(line, sizeof(line), "\n");
        qemu_serial_write(line);
    }
    return result;

fail_setup:
    dk_seterr(err, sizeof(err), "no memory for self-test layer 1");
    goto fail_done;
}
