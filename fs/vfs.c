#include "arkm/kernel.h"

uint32_t fat32_data_start_lba = 0;

uint32_t fat32_sectors_per_cluster = 0;

uint32_t fat32_root_cluster = 0;

uint32_t state_file_size = 0;

uint32_t fat32_fat_start_lba = 0;

uint32_t fat32_fat_size = 0;

uint32_t fat32_total_sectors = 0;

uint32_t fat32_reserved_sectors = 0;

uint32_t fat32_num_fats = 0;

uint32_t fat32_total_clusters = 0;

uint8_t fat32_sectors_per_cluster_global = 1;

process_context_t_extended arkm_boot_app_context = {0};

void format_fat_name(const char* input, char* output) {
    for(int i=0; i<11; i++) output[i] = ' ';
    int i = 0, j = 0;
    while (input[i] != '.' && input[i] != '\0' && j < 8) {
        output[j++] = (input[i] >= 'a' && input[i] <= 'z') ? input[i] - 32 : input[i];
        i++;
    }
    if (input[i] == '.') {
        i++;
        j = 8;
        while (input[i] != '\0' && j < 11) {
            output[j++] = (input[i] >= 'a' && input[i] <= 'z') ? input[i] - 32 : input[i];
            i++;
        }
    }
}

int fat32_sector_range_valid(uint64_t lba, uint32_t count) {
    if (count == 0U || fat32_total_sectors == 0U || lba >= fat32_total_sectors)
        return 0;
    return (uint64_t)count <= ((uint64_t)fat32_total_sectors - lba);
}

void vfs_init() {
    uint8_t sector[512];
    if (nvme_ready) qemu_serial_write("[STORAGE] VFS backend: NVMe\n");
    else if (sata_port) qemu_serial_write("[STORAGE] VFS backend: AHCI/SATA\n");
    else qemu_serial_write("[STORAGE] no hardware block backend; RAMDisk fallback may be used\n");
    fat32_data_start_lba = 0U;
    fat32_fat_start_lba = 0U;
    fat32_fat_size = 0U;
    fat32_total_sectors = 0U;
    fat32_total_clusters = 0U;
    state_file_lba = 0U;
    state_file_size = 0U;

    if (!ata_read_sector(0U, sector)) {
        qemu_serial_write("[VFS] boot-sector read failed; FAT/LUNA unavailable\n");
        return;
    }
    struct fat32_bpb *bpb = (struct fat32_bpb *)sector;
    uint16_t boot_sig = (uint16_t)sector[510] | ((uint16_t)sector[511] << 8);
    uint32_t total_sectors = bpb->total_sectors_32 ?
                             bpb->total_sectors_32 : bpb->total_sectors_16;
    uint64_t data_start_wide = (uint64_t)bpb->reserved_sectors +
                               ((uint64_t)bpb->num_fats * bpb->sectors_per_fat_32);
    uint32_t spc = bpb->sectors_per_cluster;
    if (boot_sig != 0xAA55U || bpb->bytes_per_sector != 512U ||
        bpb->reserved_sectors == 0U || bpb->num_fats == 0U ||
        bpb->sectors_per_fat_32 == 0U || spc == 0U ||
        (spc & (spc - 1U)) != 0U || total_sectors == 0U ||
        data_start_wide >= total_sectors || data_start_wide > UINT32_MAX ||
        bpb->root_cluster < 2U) {
        qemu_serial_write("[VFS] invalid FAT32 boot sector/BPB; LUNA mount skipped\n");
        return;
    }
    uint32_t data_start = (uint32_t)data_start_wide;
    uint32_t total_clusters = (total_sectors - data_start) / spc;
    uint64_t fat_entry_capacity = (uint64_t)bpb->sectors_per_fat_32 * 128ULL;
    if (total_clusters == 0U ||
        (uint64_t)bpb->root_cluster >= (uint64_t)total_clusters + 2ULL ||
        fat_entry_capacity < (uint64_t)total_clusters + 2ULL) {
        qemu_serial_write("[VFS] invalid FAT32 geometry/FAT capacity; LUNA mount skipped\n");
        return;
    }

    fat32_data_start_lba = data_start;
    fat32_sectors_per_cluster = spc;
    fat32_root_cluster = bpb->root_cluster;
    fat32_fat_start_lba = bpb->reserved_sectors;
    fat32_fat_size = bpb->sectors_per_fat_32;
    fat32_reserved_sectors = bpb->reserved_sectors;
    fat32_num_fats = bpb->num_fats;
    fat32_total_sectors = total_sectors;
    fat32_sectors_per_cluster_global = (uint8_t)spc;
    fat32_total_clusters = total_clusters;
    if (fat32_total_clusters == 0U) {
        fat32_data_start_lba = 0U;
        qemu_serial_write("[VFS] FAT32 geometry has zero data clusters\n");
        return;
    }
    qemu_serial_write("[VFS] FAT32 boot sector validated\n");
    {
        char total_text[20];
        itoa_dec(fat32_total_sectors, total_text);
        qemu_serial_write("[VFS] FAT32 total sectors=");
        qemu_serial_write(total_text);
        qemu_serial_write("\n");
    }
    qemu_serial_write("[VFS] STATE.BIN lookup begin\n");
    int state_file_found =
        vfs_get_file_info("STATE.BIN", &state_file_lba, &state_file_size);
    qemu_serial_write(state_file_found ?
                      "[VFS] STATE.BIN lookup complete\n" :
                      "[VFS] STATE.BIN not present\n");
}

int vfs_get_file_info(const char* filename, uint32_t* out_lba, uint32_t* out_size) {
    if (!filename || !out_lba || !out_size || fat32_data_start_lba == 0U ||
        fat32_sectors_per_cluster == 0U || fat32_root_cluster < 2U ||
        fat32_root_cluster >= fat32_total_clusters + 2U)
        return 0;

    char fat_name[11];
    format_fat_name(filename, fat_name);
    uint8_t buffer[512];
    uint64_t root_lba_wide = (uint64_t)fat32_data_start_lba +
        ((uint64_t)fat32_root_cluster - 2ULL) * fat32_sectors_per_cluster;
    if (!fat32_sector_range_valid(root_lba_wide, fat32_sectors_per_cluster)) {
        if (strcmp(filename, "STATE.BIN") == 0)
            qemu_serial_write("[VFS] STATE.BIN root-directory LBA is out of range\n");
        return 0;
    }
    uint32_t root_lba = (uint32_t)root_lba_wide;
    if (strcmp(filename, "STATE.BIN") == 0) {
        char lba_text[20];
        itoa_dec(root_lba, lba_text);
        qemu_serial_write("[VFS] STATE.BIN root read begin LBA=");
        qemu_serial_write(lba_text);
        qemu_serial_write("\n");
    }
    if (!ata_read_sector(root_lba, buffer)) {
        if (strcmp(filename, "STATE.BIN") == 0)
            qemu_serial_write("[VFS] STATE.BIN root-sector read FAILED\n");
        return 0;
    }
    if (strcmp(filename, "STATE.BIN") == 0)
        qemu_serial_write("[VFS] STATE.BIN root-sector read complete\n");

    struct fat_dir_entry* entries = (struct fat_dir_entry*)buffer;
    for (int i = 0; i < 512 / (int)sizeof(struct fat_dir_entry); i++) {
        if (entries[i].name[0] == 0x00) break;
        if ((uint8_t)entries[i].name[0] == 0xE5 || entries[i].attr == 0x0F) continue;

        int match = 1;
        for (int c = 0; c < 11; c++) {
            if (entries[i].name[c] != fat_name[c]) {
                match = 0;
                break;
            }
        }
        if (!match) continue;

        uint32_t cluster = ((uint32_t)entries[i].first_cluster_high << 16) |
                           (uint32_t)entries[i].first_cluster_low;
        if (entries[i].file_size != 0U) {
            if (cluster < 2U || cluster >= fat32_total_clusters + 2U)
                return 0;
            uint64_t file_lba = (uint64_t)fat32_data_start_lba +
                ((uint64_t)cluster - 2ULL) * fat32_sectors_per_cluster;
            if (!fat32_sector_range_valid(file_lba, fat32_sectors_per_cluster))
                return 0;
            *out_lba = (uint32_t)file_lba;
        } else {
            *out_lba = 0U;
        }
        *out_size = entries[i].file_size;
        if (strcmp(filename, "STATE.BIN") == 0)
            qemu_serial_write("[VFS] STATE.BIN directory entry found\n");
        return 1;
    }
    if (strcmp(filename, "STATE.BIN") == 0)
        qemu_serial_write("[VFS] STATE.BIN not present in root directory\n");
    return 0;
}

int vfs_find_file(const char* filename) {
    uint32_t lba, size;
    if (vfs_get_file_info(filename, &lba, &size)) return lba;
    return -1;
}

int fat32_root_find_entry(const char* filename, struct fat_dir_entry* out_entry,
                                 uint32_t* out_lba, int* out_index) {
    if (!filename || !fat32_data_start_lba || fat32_root_cluster < 2U ||
        fat32_root_cluster >= fat32_total_clusters + 2U)
        return -1;

    char fat_name[11];
    format_fat_name(filename, fat_name);
    uint32_t cluster = fat32_root_cluster;
    for (uint32_t cluster_guard = 0U; cluster_guard < fat32_total_clusters; ++cluster_guard) {
        if (cluster < 2U || cluster >= fat32_total_clusters + 2U) return -1;
        uint64_t base_lba_wide = (uint64_t)fat32_data_start_lba +
            ((uint64_t)cluster - 2ULL) * fat32_sectors_per_cluster;
        if (!fat32_sector_range_valid(base_lba_wide, fat32_sectors_per_cluster))
            return -1;
        uint32_t base_lba = (uint32_t)base_lba_wide;

        for (uint32_t s = 0U; s < fat32_sectors_per_cluster; ++s) {
            uint8_t buffer[512];
            if (!ata_read_sector(base_lba + s, buffer)) return -1;
            struct fat_dir_entry* entries = (struct fat_dir_entry*)buffer;
            for (int i = 0; i < (int)(512U / sizeof(struct fat_dir_entry)); ++i) {
                if (entries[i].name[0] == 0x00U) return 0;
                if ((uint8_t)entries[i].name[0] == 0xE5U || entries[i].attr == 0x0FU)
                    continue;
                int match = 1;
                for (int c = 0; c < 11; ++c) {
                    if (entries[i].name[c] != fat_name[c]) {
                        match = 0;
                        break;
                    }
                }
                if (match) {
                    if (out_entry) *out_entry = entries[i];
                    if (out_lba) *out_lba = base_lba + s;
                    if (out_index) *out_index = i;
                    return 1;
                }
            }
        }

        uint32_t next = 0U;
        if (!fat32_read_fat_entry(cluster, &next)) return -1;
        if (next >= 0x0FFFFFF8U) return 0;
        if (next < 2U || next == 0x0FFFFFF7U || next == cluster ||
            next >= fat32_total_clusters + 2U)
            return -1;
        cluster = next;
    }
    return -1;
}

int fat32_root_find_free(struct fat_dir_entry* out_entry,
                                uint32_t* out_lba, int* out_index) {
    if (!fat32_data_start_lba || fat32_root_cluster < 2U ||
        fat32_root_cluster >= fat32_total_clusters + 2U)
        return -1;

    uint32_t cluster = fat32_root_cluster;
    for (uint32_t cluster_guard = 0U; cluster_guard < fat32_total_clusters; ++cluster_guard) {
        if (cluster < 2U || cluster >= fat32_total_clusters + 2U) return -1;
        uint64_t base_lba_wide = (uint64_t)fat32_data_start_lba +
            ((uint64_t)cluster - 2ULL) * fat32_sectors_per_cluster;
        if (!fat32_sector_range_valid(base_lba_wide, fat32_sectors_per_cluster))
            return -1;
        uint32_t base_lba = (uint32_t)base_lba_wide;

        for (uint32_t s = 0U; s < fat32_sectors_per_cluster; ++s) {
            uint8_t buffer[512];
            if (!ata_read_sector(base_lba + s, buffer)) return -1;
            struct fat_dir_entry* entries = (struct fat_dir_entry*)buffer;
            for (int i = 0; i < (int)(512U / sizeof(struct fat_dir_entry)); ++i) {
                if (entries[i].name[0] == 0x00U ||
                    (uint8_t)entries[i].name[0] == 0xE5U) {
                    if (out_entry) memset(out_entry, 0, sizeof(*out_entry));
                    if (out_lba) *out_lba = base_lba + s;
                    if (out_index) *out_index = i;
                    return 1;
                }
            }
        }

        uint32_t next = 0U;
        if (!fat32_read_fat_entry(cluster, &next)) return -1;
        if (next >= 0x0FFFFFF8U) return 0;
        if (next < 2U || next == 0x0FFFFFF7U || next == cluster ||
            next >= fat32_total_clusters + 2U)
            return -1;
        cluster = next;
    }
    return -1;
}

int fat32_read_fat_entry(uint32_t cluster, uint32_t* value) {
    if (!value || !fat32_fat_start_lba || !fat32_fat_size ||
        cluster < 2U || cluster >= fat32_total_clusters + 2U)
        return 0;
    uint64_t byte_offset = (uint64_t)cluster * 4ULL;
    uint64_t sector_offset = byte_offset / 512ULL;
    if (sector_offset >= fat32_fat_size) return 0;
    uint64_t lba = (uint64_t)fat32_fat_start_lba + sector_offset;
    if (lba > UINT32_MAX || !fat32_sector_range_valid(lba, 1U)) return 0;
    uint8_t buffer[512];
    if (!ata_read_sector((uint32_t)lba, buffer)) return 0;
    uint32_t raw = 0U;
    memcpy(&raw, buffer + (uint32_t)(byte_offset & 511ULL), sizeof(raw));
    *value = raw & 0x0FFFFFFFU;
    return 1;
}

int fat32_write_fat_entry(uint32_t cluster, uint32_t value) {
    if (!fat32_fat_start_lba || !fat32_fat_size ||
        cluster < 2U || cluster >= fat32_total_clusters + 2U)
        return 0;
    uint64_t byte_offset = (uint64_t)cluster * 4ULL;
    uint64_t sector_offset = byte_offset / 512ULL;
    if (sector_offset >= fat32_fat_size) return 0;
    uint32_t offset = (uint32_t)(byte_offset & 511ULL);
    for (uint32_t copy = 0U; copy < (fat32_num_fats ? fat32_num_fats : 1U); ++copy) {
        uint64_t lba = (uint64_t)fat32_fat_start_lba +
                       (uint64_t)copy * fat32_fat_size + sector_offset;
        if (lba > UINT32_MAX || !fat32_sector_range_valid(lba, 1U)) return 0;
        uint8_t buffer[512];
        if (!ata_read_sector((uint32_t)lba, buffer)) return 0;
        uint32_t raw = 0U;
        memcpy(&raw, buffer + offset, sizeof(raw));
        raw = (raw & 0xF0000000U) | (value & 0x0FFFFFFFU);
        memcpy(buffer + offset, &raw, sizeof(raw));
        if (!ata_write_sector((uint32_t)lba, buffer)) return 0;
    }
    return 1;
}

int fat32_find_contiguous_free(uint32_t needed, uint32_t* out_start) {
    if (!out_start || needed == 0U || fat32_total_clusters < needed ||
        !fat32_fat_size || !fat32_fat_start_lba)
        return 0;

    uint8_t fat_sector[512];
    uint32_t cached_sector = UINT32_MAX;
    uint32_t fat_reads = 0U;
    uint32_t run_start = 2U;
    uint32_t run_len = 0U;
    uint32_t end_exclusive = fat32_total_clusters + 2U;

    qemu_serial_write("[LUNA] contiguous FAT free-space scan begin\n");
    for (uint32_t cluster = 2U; cluster < end_exclusive; ++cluster) {
        uint64_t byte_offset = (uint64_t)cluster * 4ULL;
        uint64_t sector_offset = byte_offset / 512ULL;
        if (sector_offset >= fat32_fat_size) return 0;
        if (sector_offset != cached_sector) {
            uint64_t fat_lba = (uint64_t)fat32_fat_start_lba + sector_offset;
            if (fat_lba > UINT32_MAX || !fat32_sector_range_valid(fat_lba, 1U) ||
                !ata_read_sector((uint32_t)fat_lba, fat_sector))
                return 0;
            cached_sector = (uint32_t)sector_offset;
            fat_reads++;
        }
        uint32_t entry_offset = (uint32_t)(byte_offset & 511ULL);
        uint32_t raw = 0U;
        memcpy(&raw, fat_sector + entry_offset, sizeof(raw));
        uint32_t value = raw & 0x0FFFFFFFU;
        if (value == 0U) {
            if (run_len == 0U) run_start = cluster;
            run_len++;
            if (run_len >= needed) {
                *out_start = run_start;
                qemu_serial_write("[LUNA] contiguous FAT free-space scan complete; FAT sectors read=");
                char reads_text[20];
                itoa_dec(fat_reads, reads_text);
                qemu_serial_write(reads_text);
                qemu_serial_write("\n");
                return 1;
            }
        } else {
            run_len = 0U;
        }
    }
    qemu_serial_write("[LUNA] contiguous FAT free-space scan found no suitable run; FAT sectors read=");
    {
        char reads_text[20];
        itoa_dec(fat_reads, reads_text);
        qemu_serial_write(reads_text);
    }
    qemu_serial_write("\n");
    return 0;
}

int fat32_allocate_contiguous_chain(uint32_t start_cluster, uint32_t count) {
    if (start_cluster < 2U || count == 0U ||
        !fat32_fat_start_lba || !fat32_fat_size ||
        (uint64_t)start_cluster + count > (uint64_t)fat32_total_clusters + 2ULL)
        return 0;

    const uint32_t end_cluster = start_cluster + count;
    const uint32_t first_sector = (start_cluster * 4U) / 512U;
    const uint32_t last_sector = ((end_cluster - 1U) * 4U) / 512U;
    const uint32_t fat_copies = fat32_num_fats ? fat32_num_fats : 1U;

    qemu_serial_write("[LUNA] contiguous FAT-chain allocation begin\n");
    for (uint32_t copy = 0U; copy < fat_copies; ++copy) {
        for (uint32_t sector_index = first_sector;
             sector_index <= last_sector; ++sector_index) {
            if (sector_index >= fat32_fat_size) return 0;
            uint64_t lba_wide = (uint64_t)fat32_fat_start_lba +
                (uint64_t)copy * fat32_fat_size + sector_index;
            if (lba_wide > UINT32_MAX ||
                !fat32_sector_range_valid(lba_wide, 1U))
                return 0;
            uint8_t fat_sector[512];
            if (!ata_read_sector((uint32_t)lba_wide, fat_sector)) return 0;

            uint32_t sector_cluster_start = sector_index * 128U;
            uint32_t sector_cluster_end = sector_cluster_start + 128U;
            uint32_t cluster_begin = start_cluster > sector_cluster_start ?
                                     start_cluster : sector_cluster_start;
            uint32_t cluster_end = end_cluster < sector_cluster_end ?
                                   end_cluster : sector_cluster_end;
            for (uint32_t cluster = cluster_begin; cluster < cluster_end; ++cluster) {
                uint32_t offset = (cluster & 127U) * 4U;
                uint32_t raw = 0U;
                memcpy(&raw, fat_sector + offset, sizeof(raw));
                uint32_t next = (cluster + 1U == end_cluster) ?
                                0x0FFFFFFFU : (cluster + 1U);
                raw = (raw & 0xF0000000U) | (next & 0x0FFFFFFFU);
                memcpy(fat_sector + offset, &raw, sizeof(raw));
            }
            if (!ata_write_sector((uint32_t)lba_wide, fat_sector)) return 0;
        }
    }
    qemu_serial_write("[LUNA] contiguous FAT-chain allocation complete\n");
    return 1;
}

void execute_ls() {
    if (fat32_data_start_lba == 0) {
        print_string(cursor_x, cursor_y, "ERROR: VFS DISK NOT MOUNTED", 255, 0, 0);
        shell_newline();
        return;
    }

    uint8_t buffer[512];
    uint32_t root_lba = fat32_data_start_lba + (fat32_root_cluster - 2) * fat32_sectors_per_cluster;
    ata_read_sector(root_lba, buffer);
    struct fat_dir_entry* entries = (struct fat_dir_entry*)buffer;
    int files_found = 0;

    print_string(cursor_x, cursor_y, "DIRECTORY OF ROOT [VFS]", 255, 255, 0);
    shell_newline();

    for (int i = 0; i < 512 / (int)sizeof(struct fat_dir_entry); i++) {
        if (entries[i].name[0] == 0x00) break;
        if ((uint8_t)entries[i].name[0] == 0xE5) continue;
        if (entries[i].attr == 0x0F) continue;
        if (entries[i].attr & 0x10) continue;

        char fname[13];
        int idx = 0;
        for(int j=0; j<8; j++) {
            if(entries[i].name[j] != ' ') fname[idx++] = entries[i].name[j];
        }
        fname[idx++] = '.';
        for(int j=0; j<3; j++) {
            if(entries[i].ext[j] != ' ') fname[idx++] = entries[i].ext[j];
        }
        fname[idx] = '\0';
        print_string(cursor_x + 16, cursor_y, fname, 0, 255, 255);
        shell_newline();
        files_found++;
    }
    if (files_found == 0) {
        print_string(cursor_x + 16, cursor_y, "(EMPTY FOLDER)", 100, 100, 100);
        shell_newline();
    }
}

int arkm_load_elf_from_vfs_unlocked(const char* filename) {
    int restart_slot_valid =
        (__atomic_load_n(&arkm_service_restart_loading, __ATOMIC_ACQUIRE) != 0U &&
         arkm_service_restart_id >= 0 &&
         arkm_service_restart_id < registered_services_count);
    if (!restart_slot_valid && registered_services_count >= MAX_MICRO_SERVICES)
        return -1;
    memset(&arkm_boot_app_context, 0, sizeof(arkm_boot_app_context));
    uint32_t lba_start = 0U, file_size = 0U;
    if (!filename || !vfs_get_file_info(filename, &lba_start, &file_size) ||
        file_size < sizeof(struct Elf64_Ehdr)) return -3;

    uint8_t* header_buf = (uint8_t*)kmalloc(512U);
    if (!header_buf) return -1;
    if (!ata_read_sector(lba_start, header_buf)) {
        kfree(header_buf);
        return -1;
    }

    struct Elf64_Ehdr ehdr;
    memcpy(&ehdr, header_buf, sizeof(ehdr));
    if (ehdr.e_ident[0] != 0x7FU || ehdr.e_ident[1] != 'E' ||
        ehdr.e_ident[2] != 'L' || ehdr.e_ident[3] != 'F' ||
        ehdr.e_type != 2U || ehdr.e_machine != 0x3EU || ehdr.e_version != 1U ||
        ehdr.e_ehsize != sizeof(struct Elf64_Ehdr) ||
        ehdr.e_phentsize != sizeof(struct Elf64_Phdr) ||
        (ehdr.e_phoff & 7ULL) != 0ULL || ehdr.e_phnum == 0U ||
        ehdr.e_phnum > 32U) {
        kfree(header_buf);
        return -1;
    }

    uint64_t phdr_bytes = (uint64_t)ehdr.e_phnum * sizeof(struct Elf64_Phdr);
    if (ehdr.e_phoff > file_size || phdr_bytes > (uint64_t)file_size - ehdr.e_phoff) {
        kfree(header_buf);
        return -1;
    }
    uint32_t phdr_offset = (uint32_t)(ehdr.e_phoff & 511ULL);
    uint64_t phdr_span = (uint64_t)phdr_offset + phdr_bytes;
    uint32_t phdr_sectors = (uint32_t)((phdr_span + 511ULL) / 512ULL);
    if (phdr_sectors == 0U || phdr_sectors > 8U ||
        (uint64_t)lba_start + (ehdr.e_phoff / 512ULL) + phdr_sectors > UINT32_MAX) {
        kfree(header_buf);
        return -1;
    }
    uint32_t phdr_lba = lba_start + (uint32_t)(ehdr.e_phoff / 512ULL);
    uint32_t phdr_buffer_bytes = phdr_sectors * 512U;
    uint8_t* ph_buf = (uint8_t*)kmalloc(phdr_buffer_bytes);
    if (!ph_buf) {
        kfree(header_buf);
        return -1;
    }
    for (uint32_t sector = 0U; sector < phdr_sectors; ++sector) {
        if (!ata_read_sector(phdr_lba + sector, ph_buf + (size_t)sector * 512U)) {
            kfree(ph_buf);
            kfree(header_buf);
            return -1;
        }
    }
    struct Elf64_Phdr* phdr =
        (struct Elf64_Phdr*)(void*)(ph_buf + phdr_offset);

    uint64_t* app_pml4 = app_vmm_create_address_space();
    if (!app_pml4) {
        kfree(ph_buf);
        kfree(header_buf);
        return -1;
    }

    uint64_t old_cr3 = 0U;
    __asm__ volatile("mov %%cr3, %0" : "=r"(old_cr3));
    uint64_t entry = ehdr.e_entry;
    int load_ok = 1;

    for (uint32_t i = 0U; i < ehdr.e_phnum && load_ok; ++i) {
        if (phdr[i].p_type != PT_LOAD) continue;

        uint64_t memsz = phdr[i].p_memsz;
        uint64_t filesz = phdr[i].p_filesz;
        uint64_t offset = phdr[i].p_offset;
        uint64_t vaddr = phdr[i].p_vaddr;

        if (memsz == 0U) {
            if (filesz != 0U) load_ok = 0;
            continue;
        }
        if (filesz > memsz || vaddr >= AEGIS_USER_TOP ||
            memsz > (uint64_t)AEGIS_USER_TOP - vaddr ||
            offset > file_size || filesz > (uint64_t)file_size - offset ||
            ((phdr[i].p_flags & 0x1U) && (phdr[i].p_flags & 0x2U))) {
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
        if (phdr[i].p_flags & 0x2U) segment_flags |= 0x02ULL;
        if (!(phdr[i].p_flags & 0x1U) && aegis_nxe_enabled)
            segment_flags |= (1ULL << 63);

        for (uint64_t virt = start_page; virt < end_page; virt += PAGE_SIZE) {
            if (app_vmm_user_page_mapped(app_pml4, virt)) continue;
            void* page = pmm_alloc_page();
            if (!page) {
                load_ok = 0;
                break;
            }
            memset(page, 0, PAGE_SIZE);
            if (!app_vmm_map_user_page(app_pml4, virt, (uint64_t)page,
                                       segment_flags)) {
                pmm_free_page(page);
                load_ok = 0;
                break;
            }
        }
        if (!load_ok) break;

        __asm__ volatile("mov %0, %%cr3" : : "r"((uint64_t)app_pml4) : "memory");
        if (filesz != 0U) {
            uint64_t file_byte = offset;
            size_t bytes_done = 0U;
            uint8_t temp[512];
            while (bytes_done < filesz) {
                uint64_t relative_lba = file_byte / 512ULL;
                if (relative_lba > UINT32_MAX - lba_start ||
                    !ata_read_sector(lba_start + (uint32_t)relative_lba, temp)) {
                    load_ok = 0;
                    break;
                }
                uint32_t byte_off = (uint32_t)(file_byte & 511ULL);
                size_t chunk = 512U - byte_off;
                if (chunk > (size_t)(filesz - bytes_done))
                    chunk = (size_t)(filesz - bytes_done);
                memcpy((void*)(uintptr_t)(vaddr + bytes_done), temp + byte_off, chunk);
                bytes_done += chunk;
                file_byte += chunk;
            }
        }
        if (load_ok && memsz > filesz)
            memset((void*)(uintptr_t)(vaddr + filesz), 0, (size_t)(memsz - filesz));
        __asm__ volatile("mov %0, %%cr3" : : "r"(old_cr3) : "memory");
    }

    if (!load_ok) {
        kfree(ph_buf);
        kfree(header_buf);
        arkm_loader_discard_address_space(app_pml4, old_cr3, 1U);
        return -1;
    }

    /* Require the entry point to land inside a mapped, executable PT_LOAD
     * segment. This prevents malformed ELF images from entering unmapped or
     * writable+executable user memory. The PHDR buffer remains live here. */
    int entry_executable = 0;
    for (uint32_t i = 0U; i < ehdr.e_phnum; ++i) {
        if (phdr[i].p_type != PT_LOAD || !(phdr[i].p_flags & 0x1U) ||
            phdr[i].p_memsz == 0U) continue;
        uint64_t seg_start = phdr[i].p_vaddr;
        uint64_t seg_end = seg_start + phdr[i].p_memsz;
        if (entry >= seg_start && entry < seg_end) {
            entry_executable = 1;
            break;
        }
    }
    kfree(ph_buf);
    kfree(header_buf);
    if (!entry_executable) {
        arkm_loader_discard_address_space(app_pml4, old_cr3, 2U);
        return -1;
    }

    /* Ring-3 startup stack: 16 pages (64 KiB). */
    const uint64_t app_stack_base = 0x70000000ULL;
    for (uint32_t i = 0U; i < 16U; ++i) {
        uint64_t stack_va = app_stack_base + (uint64_t)i * PAGE_SIZE;
        if (app_vmm_user_page_mapped(app_pml4, stack_va)) {
            arkm_loader_discard_address_space(app_pml4, old_cr3, 7U);
            return -1;
        }
        void* stack_page = pmm_alloc_page();
        if (!stack_page) {
            arkm_loader_discard_address_space(app_pml4, old_cr3, 3U);
            return -1;
        }
        memset(stack_page, 0, PAGE_SIZE);
        if (!app_vmm_map_user_page(app_pml4,
                                  stack_va,
                                  (uint64_t)stack_page,
                                  0x07ULL | (aegis_nxe_enabled ? (1ULL << 63) : 0ULL))) {
            pmm_free_page(stack_page);
            arkm_loader_discard_address_space(app_pml4, old_cr3, 4U);
            return -1;
        }
    }

    static int cascade_offset = 0;
    int win_id = window_create(300 + cascade_offset, 200 + cascade_offset,
                               200, 200, num_windows);
    if (win_id < 0 || win_id >= MAX_WINDOWS) {
        arkm_loader_discard_address_space(app_pml4, old_cr3, 5U);
        return -1;
    }
    cascade_offset += 40;
    if (cascade_offset > 200) cascade_offset = 0;

    arkm_boot_app_context.cr3 = (uint64_t)app_pml4;
    arkm_boot_app_context.rsp = app_stack_base + (16ULL * PAGE_SIZE);
    arkm_boot_app_context.entry = entry;
    arkm_boot_app_context.window_buffer = windows[win_id].buffer;
    arkm_boot_app_context.valid = 1;
    arkm_boot_app_context.uid = 1000U;
    arkm_boot_app_context.gid = 1000U;
    arkm_boot_app_context.euid = 1000U;
    arkm_boot_app_context.egid = 1000U;
    arkm_boot_app_context.brk_start = 0x50000000ULL;
    arkm_boot_app_context.brk_current = 0x50000000ULL;
    for (int fd = 0; fd < 16; ++fd) arkm_boot_app_context.fd_table[fd].in_use = 0;

    advanced_security_attach_process(arkm_boot_app_context.cr3, arkm_boot_app_context.uid, arkm_boot_app_context.gid);
    uint32_t app_pid = arkm6_register_process(arkm_boot_app_context.cr3, 1U, filename,
                                               AMP_ROLE_GENERAL);
    if (app_pid == 0U) {
        memset(&arkm_boot_app_context, 0, sizeof(arkm_boot_app_context));
        (void)advanced_security_detach_process((uint64_t)app_pml4);
        windows[win_id].visible = 0U;
        if (win_id == num_windows - 1) num_windows--;
        arkm_loader_discard_address_space(app_pml4, old_cr3, 6U);
        return -1;
    }
    if (microkernel_register_service(filename, arkm_boot_app_context.cr3, arkm_boot_app_context.rsp,
                                      arkm_boot_app_context.entry, win_id) < 0) {
        /* The process identity exists, so use identity-based cleanup. Do not
         * call sys_exit/mark-current-exit while the loader is on kernel CR3. */
        memset(&arkm_boot_app_context, 0, sizeof(arkm_boot_app_context));
        windows[win_id].visible = 0U;
        if (win_id == num_windows - 1) num_windows--;
        (void)arkm6_exit_process_identity(app_pid, (uint64_t)app_pml4,
                                          0xFFU, 4U);
        return -1;
    }

    /* All live execution state now resides in the process table.  The
     * single loader staging slot must not block later service launches or
     * the independent service-restart worker. */
    memset(&arkm_boot_app_context, 0, sizeof(arkm_boot_app_context));
    __atomic_store_n(&arkm_ring3_schedule_pending, 1U, __ATOMIC_RELEASE);
    compositor_mark_full_dirty();
    if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    if (total_cpu_cores > 3U) apic_send_wakeup(local_apic_ids[3]);
    return 0;
}
