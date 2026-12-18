#include "arkm/kernel.h"

volatile uint8_t luna_journal_ready = 0U;

uint64_t luna_journal_sequence = 0U;

uint64_t luna_journal_commits = 0U;

uint64_t luna_journal_replays = 0U;

uint64_t luna_journal_failures = 0U;

spinlock_t luna_journal_lock = 0;

volatile uint8_t luna_fs_ready = 0;

volatile uint8_t luna_fs_dirty = 0;

uint32_t luna_volume_start_cluster = 0;

uint32_t luna_volume_sector_count = 0;

uint32_t luna_volume_cluster_count = 0;

uint32_t luna_cluster_sectors = 1;

uint32_t luna_volume_lba_cache[8192];

uint32_t luna_volume_lba_cache_count = 0;

luna_superblock_t luna_superblock = {0};

luna_inode_t luna_inodes[LUNA_MAX_INODES];

luna_handle_t luna_handles[LUNA_MAX_HANDLES];

luna_event_t luna_events[32];

luna_service_t luna_services[LUNA_MAX_SERVICES];

spinlock_t luna_fs_lock = 0;

spinlock_t luna_handle_lock = 0;

spinlock_t luna_event_lock = 0;

spinlock_t luna_service_lock = 0;

uint32_t luna_next_service_id = 1;

uint32_t luna_service_count = 0;

uint32_t luna_event_count = 0;

uint8_t luna_bitmap_cache[LUNA_BITMAP_CACHE_BYTES];

volatile uint8_t luna_bitmap_cache_valid = 0U;

spinlock_t luna_bitmap_cache_lock = 0;

spinlock_t luna_fs_tx_lock = 0;

volatile uint32_t luna_fs_tx_owner = LUNA_FS_TX_NO_OWNER;

uint32_t luna_fs_tx_depth = 0U;

uint32_t luna_fs_tx_count = 0U;

uint8_t luna_fs_tx_failed = 0U;

uint8_t luna_fs_tx_io_failed = 0U;

uint32_t luna_fs_tx_sectors[LUNA_JOURNAL_MAX_ENTRIES];

uint8_t luna_fs_tx_images[LUNA_JOURNAL_MAX_ENTRIES * 512U];

luna_superblock_t luna_fs_tx_super_snapshot;

luna_inode_t luna_fs_tx_inode_snapshot[LUNA_MAX_INODES];

uint8_t luna_fs_tx_bitmap_snapshot[LUNA_BITMAP_CACHE_BYTES];

uint8_t luna_fs_tx_bitmap_valid_snapshot = 0U;

uint8_t luna_fs_tx_dirty_snapshot = 0U;

volatile uint32_t luna_fs_lock_owner = LUNA_FS_TX_NO_OWNER;

uint32_t luna_fs_lock_depth = 0U;

volatile uint32_t luna_fs_preempt_depth[32];

luna_dirent_t luna_selftest_entries[16];

uint8_t luna_selftest_buffer[32];

advanced_journal_record_t advanced_journal[ADV_MAX_JOURNAL];

spinlock_t advanced_journal_lock = 0;

uint32_t advanced_journal_head = 0;

uint32_t advanced_journal_seq = 0;

uint32_t luna_fs_lock_cpu_slot(uint32_t apic_id) {
    int slot = smp_tss_slot_for_apic_id(apic_id);
    if (slot >= 0 && slot < 32) return (uint32_t)slot;
    return apic_id < 32U ? apic_id : 0U;
}

int luna_fs_preemption_disabled(uint32_t apic_id) {
    uint32_t slot = luna_fs_lock_cpu_slot(apic_id);
    return __atomic_load_n(&luna_fs_preempt_depth[slot], __ATOMIC_ACQUIRE) != 0U;
}

void luna_fs_lock_enter(void) {
    uint32_t cpu = get_core_id();
    if (__atomic_load_n(&luna_fs_lock_owner, __ATOMIC_ACQUIRE) == cpu) {
        if (luna_fs_lock_depth != UINT32_MAX) luna_fs_lock_depth++;
        return;
    }
    /* LUNA can sleep in storage I/O, so keep hardware interrupts enabled.
     * Disable only this CPU's kernel-task preemption while the recursive FS
     * lock is held; timer_handler observes this counter before task switching. */
    uint32_t slot = luna_fs_lock_cpu_slot(cpu);
    __atomic_fetch_add(&luna_fs_preempt_depth[slot], 1U, __ATOMIC_ACQ_REL);
    spin_lock(&luna_fs_lock);
    luna_fs_lock_depth = 1U;
    __atomic_store_n(&luna_fs_lock_owner, cpu, __ATOMIC_RELEASE);
}

void luna_fs_lock_leave(void) {
    uint32_t cpu = get_core_id();
    if (__atomic_load_n(&luna_fs_lock_owner, __ATOMIC_ACQUIRE) != cpu ||
        luna_fs_lock_depth == 0U) return;
    if (--luna_fs_lock_depth == 0U) {
        uint32_t slot = luna_fs_lock_cpu_slot(cpu);
        __atomic_store_n(&luna_fs_lock_owner, LUNA_FS_TX_NO_OWNER, __ATOMIC_RELEASE);
        spin_unlock(&luna_fs_lock);
        __atomic_fetch_sub(&luna_fs_preempt_depth[slot], 1U, __ATOMIC_RELEASE);
    }
}

uint32_t luna_crc32(const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (0xEDB88320U & (-(int32_t)(crc & 1U)));
    }
    return ~crc;
}

uint32_t luna_super_checksum(const luna_superblock_t* sb) {
    luna_superblock_t tmp = *sb;
    tmp.checksum = 0;
    return luna_crc32(&tmp, sizeof(tmp));
}

uint32_t luna_inode_checksum(const luna_inode_t* inode) {
    luna_inode_t tmp = *inode;
    tmp.checksum = 0;
    return luna_crc32(&tmp, sizeof(tmp));
}

uint32_t luna_volume_sector_lba(uint32_t sector_index) {
    if (sector_index >= luna_volume_sector_count || luna_cluster_sectors == 0U)
        return 0U;
    uint32_t cluster_index = sector_index / luna_cluster_sectors;
    uint32_t sector_in_cluster = sector_index % luna_cluster_sectors;
    if (cluster_index >= luna_volume_lba_cache_count) return 0U;
    uint64_t lba = (uint64_t)luna_volume_lba_cache[cluster_index] + sector_in_cluster;
    if (!fat32_sector_range_valid(lba, 1U) || lba > UINT32_MAX) return 0U;
    return (uint32_t)lba;
}

int luna_build_cluster_cache(void) {
    if (luna_volume_start_cluster < 2U || fat32_data_start_lba == 0U ||
        fat32_fat_start_lba == 0U || fat32_fat_size == 0U ||
        fat32_sectors_per_cluster == 0U || luna_cluster_sectors == 0U ||
        luna_volume_sector_count != LUNA_VOLUME_SECTORS)
        return 0;

    const uint32_t expected_sectors = luna_volume_sector_count;
    const uint32_t expected_clusters =
        (expected_sectors + luna_cluster_sectors - 1U) / luna_cluster_sectors;
    if (expected_clusters == 0U || expected_clusters > 8192U)
        return 0;

    uint8_t fat_sector[512];
    uint32_t cached_fat_lba = UINT32_MAX;
    uint32_t fat_sector_reads = 0U;
    uint32_t cluster = luna_volume_start_cluster;
    uint32_t safety = 0U;
    uint8_t reached_eoc = 0U;
    luna_volume_lba_cache_count = 0U;

    qemu_serial_write("[LUNA] FAT-chain cache build begin\n");
    while (safety < 8192U && luna_volume_lba_cache_count < 8192U) {
        if (cluster < 2U || cluster >= fat32_total_clusters + 2U)
            goto fail;

        uint64_t cluster_lba_wide = (uint64_t)fat32_data_start_lba +
            ((uint64_t)cluster - 2ULL) * fat32_sectors_per_cluster;
        if (!fat32_sector_range_valid(cluster_lba_wide, fat32_sectors_per_cluster))
            goto fail;
        luna_volume_lba_cache[luna_volume_lba_cache_count++] =
            (uint32_t)cluster_lba_wide;

        uint64_t fat_byte_offset = (uint64_t)cluster * 4ULL;
        uint64_t fat_sector_offset = fat_byte_offset / 512ULL;
        if (fat_sector_offset >= fat32_fat_size)
            goto fail;
        uint64_t fat_lba_wide = (uint64_t)fat32_fat_start_lba + fat_sector_offset;
        if (fat_lba_wide > UINT32_MAX ||
            !fat32_sector_range_valid(fat_lba_wide, 1U))
            goto fail;
        uint32_t fat_lba = (uint32_t)fat_lba_wide;
        if (fat_lba != cached_fat_lba) {
            if (!ata_read_sector(fat_lba, fat_sector))
                goto fail;
            cached_fat_lba = fat_lba;
            fat_sector_reads++;
        }

        uint32_t fat_entry_offset = (uint32_t)(fat_byte_offset & 511ULL);
        uint32_t raw_next = 0U;
        memcpy(&raw_next, fat_sector + fat_entry_offset, sizeof(raw_next));
        uint32_t next = raw_next & 0x0FFFFFFFU;
        if (next >= 0x0FFFFFF8U) {
            reached_eoc = 1U;
            break;
        }
        if (next < 2U || next == 0x0FFFFFF7U || next == cluster ||
            next >= fat32_total_clusters + 2U)
            goto fail;

        cluster = next;
        safety++;
        if ((safety & 1023U) == 0U)
            qemu_serial_write("[LUNA] FAT-chain cache progress\n");
    }

    if (!reached_eoc || luna_volume_lba_cache_count < expected_clusters)
        goto fail;

    luna_volume_cluster_count = luna_volume_lba_cache_count;
    luna_volume_sector_count = expected_sectors;

    qemu_serial_write("[LUNA] cluster cache entries=");
    {
        char count_text[20];
        itoa_dec(luna_volume_lba_cache_count, count_text);
        qemu_serial_write(count_text);
    }
    qemu_serial_write(" FAT sectors read=");
    {
        char read_text[20];
        itoa_dec(fat_sector_reads, read_text);
        qemu_serial_write(read_text);
    }
    qemu_serial_write("\n[LUNA] FAT-chain cache build complete\n");
    return 1;

fail:
    luna_volume_lba_cache_count = 0U;
    luna_volume_cluster_count = 0U;
    qemu_serial_write("[LUNA] FAT-chain cache build failed: invalid chain, bounds, or disk read\n");
    return 0;
}

int luna_build_contiguous_cluster_cache(uint32_t start_cluster,
                                                uint32_t cluster_count,
                                                uint32_t volume_sectors) {
    if (start_cluster < 2U || cluster_count == 0U || cluster_count > 8192U ||
        fat32_data_start_lba == 0U || fat32_sectors_per_cluster == 0U ||
        volume_sectors == 0U || volume_sectors > LUNA_VOLUME_SECTORS ||
        (uint64_t)start_cluster + cluster_count >
            (uint64_t)fat32_total_clusters + 2ULL ||
        (uint64_t)cluster_count * fat32_sectors_per_cluster < volume_sectors)
        return 0;

    luna_volume_lba_cache_count = 0U;
    for (uint32_t i = 0U; i < cluster_count; ++i) {
        uint32_t cluster = start_cluster + i;
        uint64_t lba = (uint64_t)fat32_data_start_lba +
            ((uint64_t)cluster - 2ULL) * fat32_sectors_per_cluster;
        if (!fat32_sector_range_valid(lba, fat32_sectors_per_cluster)) {
            luna_volume_lba_cache_count = 0U;
            return 0;
        }
        luna_volume_lba_cache[i] = (uint32_t)lba;
        luna_volume_lba_cache_count++;
    }

    luna_volume_start_cluster = start_cluster;
    luna_volume_cluster_count = cluster_count;
    luna_cluster_sectors = fat32_sectors_per_cluster;
    luna_volume_sector_count = volume_sectors;
    qemu_serial_write("[LUNA] contiguous cluster cache built without FAT reread; entries=");
    {
        char count_text[20];
        itoa_dec(cluster_count, count_text);
        qemu_serial_write(count_text);
    }
    qemu_serial_write("\n");
    return 1;
}

int fat32_create_luna_volume(void) {
    struct fat_dir_entry existing;
    qemu_serial_write("[LUNA] root-directory search for LUNA.VOL begin\n");
    int existing_result = fat32_root_find_entry("LUNA.VOL", &existing, NULL, NULL);
    if (existing_result < 0) {
        qemu_serial_write("[LUNA] root-directory search failed: disk read or FAT-chain error\n");
        return 0;
    }
    if (existing_result > 0) {
        luna_volume_start_cluster =
            ((uint32_t)existing.first_cluster_high << 16) | existing.first_cluster_low;
        luna_volume_sector_count = (existing.file_size + 511U) / 512U;
        luna_cluster_sectors = fat32_sectors_per_cluster ? fat32_sectors_per_cluster : 1U;
        if (luna_volume_sector_count != LUNA_VOLUME_SECTORS) {
            qemu_serial_write("[LUNA] existing LUNA.VOL has an unsupported size; refusing unsafe mount\n");
            return 0;
        }
        qemu_serial_write("[LUNA] existing LUNA.VOL found; validating FAT chain\n");
        return luna_build_cluster_cache();
    }

    qemu_serial_write("[LUNA] LUNA.VOL absent; creating contiguous volume\n");
    uint32_t bytes = LUNA_VOLUME_SECTORS * 512U;
    uint32_t cluster_bytes = fat32_sectors_per_cluster * 512U;
    if (cluster_bytes == 0U) return 0;
    uint32_t clusters_needed = (bytes + cluster_bytes - 1U) / cluster_bytes;
    uint32_t start_cluster = 0U;
    if (!fat32_find_contiguous_free(clusters_needed, &start_cluster)) {
        qemu_serial_write("[LUNA] create failed: no contiguous FAT32 cluster run available\n");
        return 0;
    }
    qemu_serial_write("[LUNA] free cluster run located; writing FAT chain\n");
    if (!fat32_allocate_contiguous_chain(start_cluster, clusters_needed)) {
        qemu_serial_write("[LUNA] create failed: FAT32 chain write failed\n");
        return 0;
    }

    struct fat_dir_entry entry;
    uint32_t dir_lba = 0U;
    int dir_index = -1;
    int free_result = fat32_root_find_free(&entry, &dir_lba, &dir_index);
    if (free_result <= 0) {
        qemu_serial_write(free_result < 0 ?
            "[LUNA] create failed: root-directory free-slot read error\n" :
            "[LUNA] create failed: root directory has no free slot\n");
        return 0;
    }

    char fat_name[11];
    format_fat_name("LUNA.VOL", fat_name);
    memcpy(entry.name, fat_name, 11U);
    entry.attr = 0x20U;
    entry.first_cluster_high = (uint16_t)(start_cluster >> 16);
    entry.first_cluster_low = (uint16_t)(start_cluster & 0xFFFFU);
    entry.file_size = bytes;

    uint8_t buffer[512];
    if (!ata_read_sector(dir_lba, buffer)) {
        qemu_serial_write("[LUNA] create failed: cannot reread root-directory sector\n");
        return 0;
    }
    struct fat_dir_entry* entries = (struct fat_dir_entry*)buffer;
    entries[dir_index] = entry;
    if (!ata_write_sector(dir_lba, buffer)) {
        qemu_serial_write("[LUNA] create failed: cannot commit LUNA.VOL directory entry\n");
        return 0;
    }
    qemu_serial_write("[LUNA] LUNA.VOL directory entry committed\n");

    return luna_build_contiguous_cluster_cache(start_cluster, clusters_needed,
                                               LUNA_VOLUME_SECTORS);
}

int luna_read_sector(uint32_t sector, void* buffer) {
    uint32_t lba = luna_volume_sector_lba(sector);
    if (!lba || !buffer) return 0;
    return ata_read_sector(lba, (uint8_t *)buffer);
}

int luna_write_sector_raw(uint32_t sector, const void* buffer) {
    uint32_t lba = luna_volume_sector_lba(sector);
    if (!lba || !buffer) return 0;
    /* Journal payload/descriptor/home writes must never enter the generic
     * dirty-afterimage retry queue: only the redo journal may decide when a
     * partially committed transaction is replayed.  Serialize with ordinary
     * sector I/O and publish a clean cache image only after successful I/O. */
    uint64_t io_irq = 0U;
    arkm_lock_irqsave(&arkm_storage_io_lock, &io_irq);
    int ok = arkm_storage_write_sector_raw(lba, (const uint8_t *)buffer);
    if (ok) {
        (void)advanced_cache_store((uint64_t)lba, (const uint8_t *)buffer, 0U);
    } else {
        advanced_cache_invalidate_clean((uint64_t)lba);
    }
    arkm_unlock_irqrestore(&arkm_storage_io_lock, io_irq);
    return ok;
}

int luna_storage_flush(void) {
    return ata_flush_cache();
}

uint32_t luna_journal_header_crc(const luna_journal_header_t* source) {
    luna_journal_header_t copy = *source;
    copy.header_crc = 0U;
    return luna_crc32(&copy, sizeof(copy));
}

uint32_t luna_journal_v1_header_crc(const luna_journal_header_v1_t* source) {
    luna_journal_header_v1_t copy = *source;
    copy.header_crc = 0U;
    return luna_crc32(&copy, sizeof(copy));
}

int luna_journal_target_valid(uint32_t sector) {
    /* During format the in-RAM superblock still holds the invalid contents
     * read from disk (total_sectors == 0), yet bitmap/inode sectors must be
     * written through the journaled path.  Fall back to the located volume
     * size until a valid superblock is published. */
    uint32_t total = luna_superblock.total_sectors ? luna_superblock.total_sectors
                                                   : luna_volume_sector_count;
    return sector < total &&
           !(sector >= LUNA_JOURNAL_HEADER_SECTOR &&
             sector < LUNA_JOURNAL_HEADER_SECTOR + LUNA_JOURNAL_SECTORS);
}

int luna_journal_clear(void) {
    luna_journal_header_t header;
    memset(&header, 0, sizeof(header));
    if (!luna_write_sector_raw(LUNA_JOURNAL_HEADER_SECTOR, &header) ||
        !luna_storage_flush()) return 0;
    return 1;
}

int luna_journal_replay_v1_unlocked(void) {
    luna_journal_header_v1_t header;
    uint8_t payload[512];
    if (luna_superblock.journal_start != LUNA_JOURNAL_HEADER_SECTOR ||
        luna_superblock.journal_sectors != 2U ||
        luna_superblock.total_sectors <= LUNA_JOURNAL_DATA_SECTOR) return 0;
    if (!luna_read_sector(LUNA_JOURNAL_HEADER_SECTOR, &header)) return 0;
    if (header.magic == 0U && header.state == LUNA_JOURNAL_EMPTY) return 1;
    if (header.magic != LUNA_JOURNAL_MAGIC ||
        header.version != LUNA_JOURNAL_V1_VERSION ||
        header.header_crc != luna_journal_v1_header_crc(&header)) return 0;
    if (header.state == LUNA_JOURNAL_EMPTY) return 1;
    if (header.state != LUNA_JOURNAL_PREPARED ||
        header.target_sector >= luna_superblock.total_sectors ||
        header.target_sector == LUNA_JOURNAL_HEADER_SECTOR ||
        header.target_sector == LUNA_JOURNAL_DATA_SECTOR) return 0;
    if (!luna_read_sector(LUNA_JOURNAL_DATA_SECTOR, payload) ||
        luna_crc32(payload, sizeof(payload)) != header.payload_crc) return 0;
    if (!luna_write_sector_raw(header.target_sector, payload) ||
        !luna_storage_flush() || !luna_journal_clear()) return 0;
    luna_journal_sequence = header.sequence;
    __atomic_fetch_add(&luna_journal_replays, 1U, __ATOMIC_RELAXED);
    return 1;
}

int luna_journal_replay_unlocked(void) {
    luna_journal_header_t header;
    uint8_t payload[512];
    if (luna_superblock.journal_start != LUNA_JOURNAL_HEADER_SECTOR ||
        luna_superblock.journal_sectors != LUNA_JOURNAL_SECTORS ||
        luna_superblock.total_sectors <=
            (LUNA_JOURNAL_HEADER_SECTOR + LUNA_JOURNAL_SECTORS - 1U)) return 0;
    if (!luna_read_sector(LUNA_JOURNAL_HEADER_SECTOR, &header)) return 0;
    if (header.magic == 0U && header.state == LUNA_JOURNAL_EMPTY) return 1;
    if (header.magic != LUNA_JOURNAL_MAGIC ||
        header.version != LUNA_JOURNAL_VERSION ||
        header.header_crc != luna_journal_header_crc(&header)) return 0;
    if (header.state == LUNA_JOURNAL_EMPTY) return 1;
    if (header.state != LUNA_JOURNAL_PREPARED ||
        header.entry_count == 0U ||
        header.entry_count > LUNA_JOURNAL_MAX_ENTRIES) return 0;

    for (uint32_t i = 0U; i < header.entry_count; ++i) {
        uint32_t target = header.entries[i].target_sector;
        if (!luna_journal_target_valid(target)) return 0;
        for (uint32_t j = 0U; j < i; ++j)
            if (header.entries[j].target_sector == target) return 0;
        if (!luna_read_sector(LUNA_JOURNAL_DATA_SECTOR + i, payload) ||
            luna_crc32(payload, sizeof(payload)) != header.entries[i].payload_crc)
            return 0;
        /* Redo is idempotent. If power fails midway, the PREPARED descriptor
         * remains and replay safely reapplies every after-image at next mount. */
        if (!luna_write_sector_raw(target, payload)) return 0;
    }
    if (!luna_storage_flush() || !luna_journal_clear()) return 0;
    luna_journal_sequence = header.sequence;
    __atomic_fetch_add(&luna_journal_replays, 1U, __ATOMIC_RELAXED);
    return 1;
}

int luna_journal_replay(void) {
    uint64_t irq = 0U;
    arkm_lock_irqsave(&luna_journal_lock, &irq);
    int ok = luna_journal_replay_unlocked();
    arkm_unlock_irqrestore(&luna_journal_lock, irq);
    return ok;
}

int luna_journal_write_batch(const uint32_t* sectors,
                                    const uint8_t* buffers,
                                    uint32_t count) {
    if (!sectors || !buffers || count == 0U ||
        count > LUNA_JOURNAL_MAX_ENTRIES) return 0;
    for (uint32_t i = 0U; i < count; ++i) {
        if (!luna_journal_target_valid(sectors[i])) return 0;
        for (uint32_t j = 0U; j < i; ++j)
            if (sectors[j] == sectors[i]) return 0;
    }

    uint64_t irq = 0U;
    arkm_lock_irqsave(&luna_journal_lock, &irq);
    if (!luna_journal_ready) {
        int raw_ok = 1;
        for (uint32_t i = 0U; i < count; ++i) {
            if (!luna_write_sector_raw(sectors[i], buffers + (size_t)i * 512U)) {
                raw_ok = 0;
                break;
            }
        }
        if (raw_ok) raw_ok = luna_storage_flush();
        arkm_unlock_irqrestore(&luna_journal_lock, irq);
        return raw_ok;
    }

    /* Serialize payload, descriptor, home sectors and clear as one journal
     * transaction. Never reuse a prepared slot until its prior transaction
     * has been replayed successfully. */
    luna_journal_header_t prior;
    if (!luna_read_sector(LUNA_JOURNAL_HEADER_SECTOR, &prior))
        goto journal_batch_fail;
    if (prior.magic != 0U || prior.state != LUNA_JOURNAL_EMPTY) {
        if (!luna_journal_replay_unlocked()) goto journal_batch_fail;
    }

    for (uint32_t i = 0U; i < count; ++i) {
        if (!luna_write_sector_raw(LUNA_JOURNAL_DATA_SECTOR + i,
                                   buffers + (size_t)i * 512U))
            goto journal_batch_fail;
    }
    if (!luna_storage_flush()) goto journal_batch_fail;

    luna_journal_header_t header;
    memset(&header, 0, sizeof(header));
    header.magic = LUNA_JOURNAL_MAGIC;
    header.version = LUNA_JOURNAL_VERSION;
    header.state = LUNA_JOURNAL_PREPARED;
    header.sequence = ++luna_journal_sequence;
    header.entry_count = count;
    for (uint32_t i = 0U; i < count; ++i) {
        header.entries[i].target_sector = sectors[i];
        header.entries[i].payload_crc =
            luna_crc32(buffers + (size_t)i * 512U, 512U);
    }
    header.header_crc = luna_journal_header_crc(&header);
    if (!luna_write_sector_raw(LUNA_JOURNAL_HEADER_SECTOR, &header) ||
        !luna_storage_flush()) goto journal_batch_fail;

    for (uint32_t i = 0U; i < count; ++i) {
        if (!luna_write_sector_raw(sectors[i], buffers + (size_t)i * 512U))
            goto journal_batch_fail;
    }
    if (!luna_storage_flush() || !luna_journal_clear())
        goto journal_batch_fail;

    __atomic_fetch_add(&luna_journal_commits, 1U, __ATOMIC_RELAXED);
    arkm_unlock_irqrestore(&luna_journal_lock, irq);
    return 1;

journal_batch_fail:
    __atomic_fetch_add(&luna_journal_failures, 1U, __ATOMIC_RELAXED);
    arkm_unlock_irqrestore(&luna_journal_lock, irq);
    return 0;
}

void luna_fs_tx_restore_memory(void) {
    luna_superblock = luna_fs_tx_super_snapshot;
    memcpy(luna_inodes, luna_fs_tx_inode_snapshot, sizeof(luna_inodes));
    memcpy(luna_bitmap_cache, luna_fs_tx_bitmap_snapshot, sizeof(luna_bitmap_cache));
    __atomic_store_n(&luna_bitmap_cache_valid, luna_fs_tx_bitmap_valid_snapshot,
                     __ATOMIC_RELEASE);
    luna_fs_dirty = luna_fs_tx_dirty_snapshot;
}

int luna_fs_tx_begin(void) {
    uint32_t cpu = get_core_id();
    if (__atomic_load_n(&luna_fs_tx_owner, __ATOMIC_ACQUIRE) == cpu) {
        if (luna_fs_tx_depth == UINT32_MAX) return 0;
        luna_fs_tx_depth++;
        return 1;
    }
    spin_lock(&luna_fs_tx_lock);
    __atomic_store_n(&luna_fs_tx_owner, cpu, __ATOMIC_RELEASE);
    luna_fs_tx_depth = 1U;
    luna_fs_tx_count = 0U;
    luna_fs_tx_failed = 0U;
    luna_fs_tx_io_failed = 0U;
    luna_fs_tx_super_snapshot = luna_superblock;
    memcpy(luna_fs_tx_inode_snapshot, luna_inodes, sizeof(luna_inodes));
    memcpy(luna_fs_tx_bitmap_snapshot, luna_bitmap_cache, sizeof(luna_bitmap_cache));
    luna_fs_tx_bitmap_valid_snapshot =
        __atomic_load_n(&luna_bitmap_cache_valid, __ATOMIC_ACQUIRE);
    luna_fs_tx_dirty_snapshot = luna_fs_dirty;
    return 1;
}

int luna_fs_tx_stage_one(uint32_t sector, const uint8_t* image) {
    if (!image) return 0;
    for (uint32_t i = 0U; i < luna_fs_tx_count; ++i) {
        if (luna_fs_tx_sectors[i] == sector) {
            memcpy(luna_fs_tx_images + (size_t)i * 512U, image, 512U);
            return 1;
        }
    }
    if (luna_fs_tx_count >= LUNA_JOURNAL_MAX_ENTRIES) {
        luna_fs_tx_failed = 1U;
        return 0;
    }
    uint32_t index = luna_fs_tx_count++;
    luna_fs_tx_sectors[index] = sector;
    memcpy(luna_fs_tx_images + (size_t)index * 512U, image, 512U);
    return 1;
}

int luna_fs_tx_commit(void) {
    uint32_t cpu = get_core_id();
    if (__atomic_load_n(&luna_fs_tx_owner, __ATOMIC_ACQUIRE) != cpu ||
        luna_fs_tx_depth == 0U) return 0;
    if (--luna_fs_tx_depth != 0U) return luna_fs_tx_failed ? 0 : 1;

    int ok = !luna_fs_tx_failed;
    if (ok && luna_fs_tx_count != 0U) {
        ok = luna_journal_write_batch(luna_fs_tx_sectors, luna_fs_tx_images,
                                      luna_fs_tx_count);
        if (!ok) luna_fs_tx_io_failed = 1U;
    }
    if (!ok) {
        luna_fs_tx_restore_memory();
        /* A failed journal commit may have left a durable PREPARED record.
         * Stop further filesystem mutation until mount-time replay decides. */
        if (luna_fs_tx_io_failed) {
            luna_fs_ready = 0U;
            luna_fs_dirty = 1U;
        }
    }
    luna_fs_tx_count = 0U;
    luna_fs_tx_failed = 0U;
    luna_fs_tx_io_failed = 0U;
    __atomic_store_n(&luna_fs_tx_owner, LUNA_FS_TX_NO_OWNER, __ATOMIC_RELEASE);
    spin_unlock(&luna_fs_tx_lock);
    return ok;
}

void luna_fs_tx_abort(void) {
    uint32_t cpu = get_core_id();
    if (__atomic_load_n(&luna_fs_tx_owner, __ATOMIC_ACQUIRE) != cpu ||
        luna_fs_tx_depth == 0U) return;
    /* Nested abort poisons the outer transaction; only the outermost owner
     * restores state and releases the serialization lock. */
    luna_fs_tx_failed = 1U;
    if (--luna_fs_tx_depth != 0U) return;
    luna_fs_tx_restore_memory();
    luna_fs_tx_count = 0U;
    luna_fs_tx_failed = 0U;
    __atomic_store_n(&luna_fs_tx_owner, LUNA_FS_TX_NO_OWNER, __ATOMIC_RELEASE);
    spin_unlock(&luna_fs_tx_lock);
}

int luna_write_sectors(const uint32_t* sectors, const void* buffers,
                              uint32_t count) {
    if (!sectors || !buffers || count == 0U || count > LUNA_JOURNAL_MAX_ENTRIES)
        return 0;
    uint32_t cpu = get_core_id();
    if (__atomic_load_n(&luna_fs_tx_owner, __ATOMIC_ACQUIRE) == cpu &&
        luna_fs_tx_depth != 0U) {
        const uint8_t* image = (const uint8_t*)buffers;
        for (uint32_t i = 0U; i < count; ++i)
            if (!luna_fs_tx_stage_one(sectors[i], image + (size_t)i * 512U))
                return 0;
        return 1;
    }
    spin_lock(&luna_fs_tx_lock);
    int ok = luna_journal_write_batch(sectors, (const uint8_t*)buffers, count);
    spin_unlock(&luna_fs_tx_lock);
    return ok;
}

int luna_write_sector(uint32_t sector, const void* buffer) {
    if (!buffer) return 0;
    return luna_write_sectors(&sector, buffer, 1U);
}

int luna_bitmap_cache_load(void) {
    uint8_t sector[512];
    __atomic_store_n(&luna_bitmap_cache_valid, 0U, __ATOMIC_RELEASE);
    for (uint32_t s = 0U; s < LUNA_BITMAP_SECTORS; ++s) {
        if (!luna_read_sector(LUNA_BITMAP_SECTOR + s, sector)) {
            qemu_serial_write("[LUNA] bitmap cache load failed at sector ");
            char index_text[20];
            itoa_dec(s, index_text);
            qemu_serial_write(index_text);
            qemu_serial_write("\n");
            return 0;
        }
        memcpy(luna_bitmap_cache + (size_t)s * 512U, sector, sizeof(sector));
    }
    __atomic_store_n(&luna_bitmap_cache_valid, 1U, __ATOMIC_RELEASE);
    qemu_serial_write("[LUNA] bitmap cache loaded; sectors=");
    {
        char count_text[20];
        itoa_dec(LUNA_BITMAP_SECTORS, count_text);
        qemu_serial_write(count_text);
    }
    qemu_serial_write("\n");
    return 1;
}

int luna_bitmap_cache_flush(void) {
    if (!__atomic_load_n(&luna_bitmap_cache_valid, __ATOMIC_ACQUIRE)) return 0;
    uint32_t sectors[LUNA_BITMAP_SECTORS];
    for (uint32_t s = 0U; s < LUNA_BITMAP_SECTORS; ++s)
        sectors[s] = LUNA_BITMAP_SECTOR + s;
    if (!luna_write_sectors(sectors, luna_bitmap_cache, LUNA_BITMAP_SECTORS)) {
        __atomic_store_n(&luna_bitmap_cache_valid, 0U, __ATOMIC_RELEASE);
        qemu_serial_write("[LUNA] bitmap cache batch flush failed\n");
        return 0;
    }
    return 1;
}

int luna_flush_super(void) {
    luna_superblock.checksum = luna_super_checksum(&luna_superblock);
    return luna_write_sector(LUNA_SUPER_SECTOR, &luna_superblock);
}

int luna_read_super(void) {
    uint8_t sector[512];
    if (!luna_read_sector(LUNA_SUPER_SECTOR, sector)) return 0;
    memcpy(&luna_superblock, sector, sizeof(luna_superblock));
    if (luna_superblock.magic != LUNA_MAGIC ||
        luna_superblock.version != 1U ||
        luna_superblock.sector_size != 512U ||
        luna_superblock.total_sectors != luna_volume_sector_count ||
        !((luna_superblock.journal_start == 2U && luna_superblock.journal_sectors == 2U) ||
          (luna_superblock.journal_start == LUNA_JOURNAL_HEADER_SECTOR &&
           (luna_superblock.journal_sectors == 2U ||
            luna_superblock.journal_sectors == LUNA_JOURNAL_SECTORS))))
        return 0;
    uint32_t saved = luna_superblock.checksum;
    luna_superblock.checksum = 0;
    uint32_t calc = luna_crc32(&luna_superblock, sizeof(luna_superblock));
    luna_superblock.checksum = saved;
    return saved == calc;
}

int luna_write_inode(uint32_t inode_id) {
    if (inode_id >= LUNA_MAX_INODES) return 0;
    luna_inode_t* inode = &luna_inodes[inode_id];
    inode->checksum = luna_inode_checksum(inode);

    uint32_t byte_off = inode_id * (uint32_t)sizeof(luna_inode_t);
    uint32_t inode_sector_off = byte_off & 511U;
    uint32_t first_sector = LUNA_INODE_SECTOR + byte_off / 512U;
    uint32_t sector_count =
        ((uint32_t)sizeof(luna_inode_t) + inode_sector_off + 511U) / 512U;
    if (sector_count == 0U || sector_count > 2U) return 0;

    uint8_t* batch = (uint8_t*)kmalloc((size_t)sector_count * 512U);
    if (!batch) return 0;
    uint32_t sectors[2] = {0U, 0U};
    int ok = 1;
    for (uint32_t s = 0U; s < sector_count; ++s) {
        uint32_t sector_start = s == 0U ? inode_sector_off : 0U;
        uint32_t inode_src = s == 0U ? 0U : 512U - inode_sector_off;
        uint32_t remaining = (uint32_t)sizeof(luna_inode_t) - inode_src;
        uint32_t copy_len = remaining;
        if (copy_len > 512U - sector_start) copy_len = 512U - sector_start;
        uint8_t* sector = batch + (size_t)s * 512U;
        sectors[s] = first_sector + s;
        if (!luna_read_sector(sectors[s], sector)) {
            ok = 0;
            break;
        }
        if (copy_len)
            memcpy(sector + sector_start, ((const uint8_t*)inode) + inode_src,
                   copy_len);
    }
    if (ok) ok = luna_write_sectors(sectors, batch, sector_count);
    kfree(batch);
    return ok;
}

int luna_read_inode(uint32_t inode_id, luna_inode_t* out) {
    if (!out || inode_id >= LUNA_MAX_INODES) return 0;
    uint32_t byte_off = inode_id * (uint32_t)sizeof(luna_inode_t);
    uint32_t inode_sector_off = byte_off & 511U;
    uint32_t first_sector = LUNA_INODE_SECTOR + byte_off / 512U;
    uint32_t sector_count =
        ((uint32_t)sizeof(luna_inode_t) + inode_sector_off + 511U) / 512U;
    if (sector_count == 0U || sector_count > 2U) return 0;

    uint8_t sector[512];
    memset(out, 0, sizeof(*out));
    for (uint32_t s = 0U; s < sector_count; ++s) {
        uint32_t sector_src = s == 0U ? inode_sector_off : 0U;
        uint32_t inode_dst = s == 0U ? 0U : 512U - inode_sector_off;
        uint32_t remaining = (uint32_t)sizeof(*out) - inode_dst;
        uint32_t copy_len = remaining;
        if (copy_len > 512U - sector_src) copy_len = 512U - sector_src;
        if (!luna_read_sector(first_sector + s, sector)) return 0;
        if (copy_len)
            memcpy(((uint8_t*)out) + inode_dst, sector + sector_src, copy_len);
    }
    if (!out->valid) return 1;
    return out->checksum == luna_inode_checksum(out);
}

int luna_bitmap_set(uint32_t block) {
    if (block >= LUNA_BITMAP_CACHE_BYTES * 8U) return 0;
    uint32_t byte = block >> 3;
    uint32_t bit = block & 7U;
    uint32_t sector_index = byte >> 9;
    uint32_t sector_offset = byte & 511U;

    if (__atomic_load_n(&luna_bitmap_cache_valid, __ATOMIC_ACQUIRE)) {
        spin_lock(&luna_bitmap_cache_lock);
        uint8_t old_value = luna_bitmap_cache[byte];
        uint8_t new_value = (uint8_t)(old_value | (uint8_t)(1U << bit));
        int ok = 1;
        if (new_value != old_value) {
            luna_bitmap_cache[byte] = new_value;
            if (!luna_write_sector(LUNA_BITMAP_SECTOR + sector_index,
                                   luna_bitmap_cache + (size_t)sector_index * 512U)) {
                luna_bitmap_cache[byte] = old_value;
                arkm_prod_state.luna_metadata_errors++;
                ok = 0;
            }
        }
        spin_unlock(&luna_bitmap_cache_lock);
        return ok;
    }

    uint8_t sector[512];
    if (!luna_read_sector(LUNA_BITMAP_SECTOR + sector_index, sector)) return 0;
    sector[sector_offset] |= (uint8_t)(1U << bit);
    if (!luna_write_sector(LUNA_BITMAP_SECTOR + sector_index, sector)) {
        arkm_prod_state.luna_metadata_errors++;
        return 0;
    }
    return 1;
}

int luna_bitmap_clear(uint32_t block) {
    if (block >= LUNA_BITMAP_CACHE_BYTES * 8U) return 0;
    uint32_t byte = block >> 3;
    uint32_t bit = block & 7U;
    uint32_t sector_index = byte >> 9;
    uint32_t sector_offset = byte & 511U;

    if (__atomic_load_n(&luna_bitmap_cache_valid, __ATOMIC_ACQUIRE)) {
        spin_lock(&luna_bitmap_cache_lock);
        uint8_t old_value = luna_bitmap_cache[byte];
        uint8_t new_value = (uint8_t)(old_value & (uint8_t)~(1U << bit));
        int ok = 1;
        if (new_value != old_value) {
            luna_bitmap_cache[byte] = new_value;
            if (!luna_write_sector(LUNA_BITMAP_SECTOR + sector_index,
                                   luna_bitmap_cache + (size_t)sector_index * 512U)) {
                luna_bitmap_cache[byte] = old_value;
                arkm_prod_state.luna_metadata_errors++;
                ok = 0;
            }
        }
        spin_unlock(&luna_bitmap_cache_lock);
        return ok;
    }

    uint8_t sector[512];
    if (!luna_read_sector(LUNA_BITMAP_SECTOR + sector_index, sector)) return 0;
    sector[sector_offset] &= (uint8_t)~(1U << bit);
    if (!luna_write_sector(LUNA_BITMAP_SECTOR + sector_index, sector)) {
        arkm_prod_state.luna_metadata_errors++;
        return 0;
    }
    return 1;
}

int luna_bitmap_test(uint32_t block) {
    if (block >= LUNA_BITMAP_CACHE_BYTES * 8U) return 0;
    uint32_t byte = block >> 3;
    uint32_t bit = block & 7U;

    if (__atomic_load_n(&luna_bitmap_cache_valid, __ATOMIC_ACQUIRE)) {
        spin_lock(&luna_bitmap_cache_lock);
        int set = (luna_bitmap_cache[byte] & (uint8_t)(1U << bit)) != 0U;
        spin_unlock(&luna_bitmap_cache_lock);
        return set;
    }

    uint8_t sector[512];
    uint32_t sector_index = byte >> 9;
    uint32_t sector_offset = byte & 511U;
    if (!luna_read_sector(LUNA_BITMAP_SECTOR + sector_index, sector)) return 0;
    return (sector[sector_offset] & (uint8_t)(1U << bit)) != 0U;
}

int luna_allocate_blocks(uint32_t count, uint32_t* out_start) {
    if (!count || !out_start || count > 8192U ||
        luna_superblock.free_blocks < count ||
        luna_superblock.total_sectors < LUNA_DATA_SECTOR)
        return 0;
    if (!__atomic_load_n(&luna_bitmap_cache_valid, __ATOMIC_ACQUIRE) &&
        !luna_bitmap_cache_load()) return 0;
    uint32_t data_blocks = luna_superblock.total_sectors - LUNA_DATA_SECTOR;
    uint32_t run_start = 0U, run_len = 0U;
    for (uint32_t b = 0U; b < data_blocks; ++b) {
        if (!luna_bitmap_test(b)) {
            if (!run_len) run_start = b;
            run_len++;
            if (run_len >= count) {
                uint32_t marked = 0U;
                for (; marked < count; ++marked) {
                    if (!luna_bitmap_set(run_start + marked)) break;
                }
                if (marked != count) {
                    /* A transaction owner will restore its memory snapshot on
                     * abort. Outside a transaction, undo any durable prefix. */
                    uint32_t cpu = get_core_id();
                    if (__atomic_load_n(&luna_fs_tx_owner, __ATOMIC_ACQUIRE) != cpu) {
                        while (marked > 0U) {
                            --marked;
                            (void)luna_bitmap_clear(run_start + marked);
                        }
                    } else {
                        luna_fs_tx_failed = 1U;
                    }
                    return 0;
                }
                luna_superblock.free_blocks -= count;
                *out_start = run_start;
                return 1;
            }
        } else {
            run_len = 0U;
        }
    }
    return 0;
}

int luna_free_blocks(uint32_t start, uint32_t count) {
    if (count == 0U) return 1;
    uint32_t data_blocks = luna_superblock.total_sectors >= LUNA_DATA_SECTOR ?
                           luna_superblock.total_sectors - LUNA_DATA_SECTOR : 0U;
    if (start >= data_blocks || count > data_blocks - start ||
        luna_superblock.free_blocks > data_blocks - count)
        return 0;
    for (uint32_t i = 0U; i < count; ++i) {
        if (!luna_bitmap_test(start + i) || !luna_bitmap_clear(start + i)) {
            uint32_t cpu = get_core_id();
            if (__atomic_load_n(&luna_fs_tx_owner, __ATOMIC_ACQUIRE) == cpu)
                luna_fs_tx_failed = 1U;
            return 0;
        }
    }
    luna_superblock.free_blocks += count;
    return 1;
}

int luna_lookup_child(uint32_t parent, const char* name, uint32_t* out_inode) {
    if (!name || !out_inode) return 0;
    for (uint32_t i = 0; i < LUNA_MAX_INODES; i++) {
        luna_inode_t* ino = &luna_inodes[i];
        if (!ino->valid || ino->parent != parent) continue;
        if (strcmp(ino->name, name) == 0) {
            *out_inode = i;
            return 1;
        }
    }
    return 0;
}

int luna_resolve_path(const char* path, uint32_t* out_inode) {
    if (!path || !out_inode || !luna_fs_ready) return 0;
    if (path[0] == '\0') return 0;
    uint32_t current = LUNA_ROOT_INODE;
    char component[LUNA_MAX_NAME];
    size_t pos = 0;
    size_t len = 0;
    while (path[len] && len < LUNA_MAX_PATH) len++;
    if (path[len] != '\0') return 0;
    while (pos < len) {
        while (pos < len && path[pos] == '/') pos++;
        if (pos >= len) break;
        size_t n = 0;
        while (pos < len && path[pos] != '/' && n < LUNA_MAX_NAME - 1) component[n++] = path[pos++];
        component[n] = '\0';
        if (!strcmp(component, ".")) continue;
        if (!strcmp(component, "..")) {
            if (current != LUNA_ROOT_INODE) current = luna_inodes[current].parent;
            continue;
        }
        if (!luna_lookup_child(current, component, &current)) return 0;
    }
    *out_inode = current;
    return 1;
}

int luna_split_parent(const char* path, uint32_t* parent, char* name) {
    if (!path || !parent || !name || path[0] == '\0') return 0;
    size_t len = 0;
    while (path[len] && len < LUNA_MAX_PATH) len++;
    if (path[len] != '\0' || len == 0) return 0;
    while (len && path[len - 1] == '/') len--;
    size_t slash = len;
    while (slash && path[slash - 1] != '/') slash--;
    size_t name_len = len - slash;
    if (name_len == 0 || name_len >= LUNA_MAX_NAME) return 0;
    for (size_t i = 0; i < name_len; i++) name[i] = path[slash + i];
    name[name_len] = '\0';

    if (slash == 0) {
        *parent = LUNA_ROOT_INODE;
        return 1;
    }

    char parent_path[LUNA_MAX_PATH + 1];
    size_t copy_len = slash;
    if (copy_len >= sizeof(parent_path)) return 0;
    memcpy(parent_path, path, copy_len);
    parent_path[copy_len] = '\0';
    while (copy_len > 1 && parent_path[copy_len - 1] == '/') {
        parent_path[--copy_len] = '\0';
    }
    return luna_resolve_path(parent_path, parent);
}

int luna_init_inode(uint32_t id, uint32_t parent, const char* name, uint8_t kind) {
    if (id >= LUNA_MAX_INODES || !name) return 0;
    luna_inode_t* ino = &luna_inodes[id];
    memset(ino, 0, sizeof(*ino));
    ino->valid = 1;
    ino->kind = kind;
    ino->parent = (uint16_t)parent;
    ino->mode = (kind == LUNA_INODE_DIR) ? 0755U : 0644U;
    ino->owner = 0;
    ino->capabilities = LUNA_CAP_READ | LUNA_CAP_WRITE | LUNA_CAP_CREATE |
                        LUNA_CAP_DELETE | LUNA_CAP_SERVER | LUNA_CAP_EXEC;
    strcpy(ino->name, name);
    ino->generation = 1;
    ino->ctime = timer_ticks;
    ino->mtime = timer_ticks;
    return luna_write_inode(id);
}

int luna_find_free_inode(uint32_t* out) {
    if (!out) return 0;
    for (uint32_t i = 1; i < LUNA_MAX_INODES; i++) {
        if (!luna_inodes[i].valid) { *out = i; return 1; }
    }
    return 0;
}

int luna_ensure_loaded_inodes(void) {
    for (uint32_t i = 0; i < LUNA_MAX_INODES; i++) {
        if (!luna_read_inode(i, &luna_inodes[i])) {
            memset(&luna_inodes[i], 0, sizeof(luna_inodes[i]));
        }
    }
    return 1;
}

int luna_rebuild_bitmap(void) {
    if (luna_superblock.total_sectors < LUNA_DATA_SECTOR) return 0;
    uint32_t data_blocks = luna_superblock.total_sectors - LUNA_DATA_SECTOR;
    if (data_blocks > LUNA_BITMAP_CACHE_BYTES * 8U) return 0;

    memset(luna_bitmap_cache, 0, sizeof(luna_bitmap_cache));
    uint32_t used_blocks = 0U;
    for (uint32_t i = 0U; i < LUNA_MAX_INODES; ++i) {
        luna_inode_t* ino = &luna_inodes[i];
        if (!ino->valid || ino->kind != LUNA_INODE_FILE || ino->block_count == 0U)
            continue;
        if (ino->first_block >= data_blocks ||
            ino->block_count > data_blocks - ino->first_block) {
            qemu_serial_write("[LUNA] bitmap rebuild rejected out-of-range inode extent\n");
            __atomic_store_n(&luna_bitmap_cache_valid, 0U, __ATOMIC_RELEASE);
            return 0;
        }
        for (uint32_t b = 0U; b < ino->block_count; ++b) {
            uint32_t block = ino->first_block + b;
            uint32_t byte = block >> 3;
            uint8_t mask = (uint8_t)(1U << (block & 7U));
            if ((luna_bitmap_cache[byte] & mask) == 0U) {
                luna_bitmap_cache[byte] |= mask;
                used_blocks++;
            }
        }
    }

    __atomic_store_n(&luna_bitmap_cache_valid, 1U, __ATOMIC_RELEASE);
    if (!luna_bitmap_cache_flush()) return 0;
    luna_superblock.free_blocks = data_blocks - used_blocks;
    if (!luna_flush_super()) {
        qemu_serial_write("[LUNA] bitmap rebuild superblock update failed\n");
        return 0;
    }
    qemu_serial_write("[LUNA] bitmap rebuild complete; bitmap sectors written=");
    {
        char count_text[20];
        itoa_dec(LUNA_BITMAP_SECTORS, count_text);
        qemu_serial_write(count_text);
    }
    qemu_serial_write("\n");
    return 1;
}

int luna_validate_metadata(void) {
    /* Validation also runs during the mount transaction, before the public
     * filesystem-ready flag is published. Gate on the loaded volume/cache. */
    if (luna_volume_sector_count == 0U ||
        !__atomic_load_n(&luna_bitmap_cache_valid, __ATOMIC_ACQUIRE)) return 0;
    if (luna_superblock.magic != LUNA_MAGIC ||
        luna_superblock.version != 1U ||
        luna_superblock.sector_size != 512U ||
        luna_superblock.total_sectors != luna_volume_sector_count ||
        luna_superblock.data_start != LUNA_DATA_SECTOR) return 0;

    uint32_t used_blocks = 0;
    for (uint32_t i = 0; i < LUNA_MAX_INODES; i++) {
        luna_inode_t* ino = &luna_inodes[i];
        if (!ino->valid) continue;
        if (ino->checksum != luna_inode_checksum(ino)) return 0;
        if (ino->parent >= LUNA_MAX_INODES) return 0;
        if (i != LUNA_ROOT_INODE && !luna_inodes[ino->parent].valid) return 0;
        if (ino->kind == LUNA_INODE_FILE) {
            if (ino->block_count > (LUNA_VOLUME_SECTORS - LUNA_DATA_SECTOR)) return 0;
            if (ino->block_count && ino->first_block + ino->block_count > (LUNA_VOLUME_SECTORS - LUNA_DATA_SECTOR)) return 0;
            used_blocks += ino->block_count;
        }
    }

    if (!__atomic_load_n(&luna_bitmap_cache_valid, __ATOMIC_ACQUIRE)) return 0;
    uint32_t data_blocks = luna_superblock.total_sectors - LUNA_DATA_SECTOR;
    uint32_t bitmap_used = 0U;
    qemu_serial_write("[LUNA] bitmap validation begin; cached bytes=");
    {
        char bytes_text[20];
        itoa_dec(LUNA_BITMAP_CACHE_BYTES, bytes_text);
        qemu_serial_write(bytes_text);
    }
    qemu_serial_write("\n");
    for (uint32_t b = 0U; b < data_blocks; ++b) {
        if ((luna_bitmap_cache[b >> 3] & (uint8_t)(1U << (b & 7U))) != 0U)
            bitmap_used++;
    }
    if (bitmap_used > data_blocks) return 0;
    qemu_serial_write("[LUNA] bitmap validation complete; used blocks=");
    {
        char used_text[20];
        itoa_dec(bitmap_used, used_text);
        qemu_serial_write(used_text);
    }
    qemu_serial_write("\n");
    if (luna_superblock.free_blocks + bitmap_used != (luna_superblock.total_sectors - LUNA_DATA_SECTOR)) return 0;
    (void)used_blocks;
    return 1;
}

int luna_format(void) {
    if (!luna_volume_start_cluster || luna_volume_sector_count < LUNA_VOLUME_SECTORS) {
        qemu_serial_write("[LUNA] format failed: volume not located or too small\n");
        return 0;
    }

    /* Publish the geometry now: the journaled writes below validate target
     * sectors against luna_superblock.total_sectors, which still holds the
     * invalid on-disk contents (zero) until the superblock is built later
     * in this function. */
    luna_superblock.total_sectors = LUNA_VOLUME_SECTORS;
    luna_superblock.journal_start = LUNA_JOURNAL_HEADER_SECTOR;
    luna_superblock.journal_sectors = LUNA_JOURNAL_SECTORS;

    luna_journal_ready = 0U;
    luna_journal_sequence = 0U;
    luna_journal_header_t empty_journal;
    memset(&empty_journal, 0, sizeof(empty_journal));
    for (uint32_t s = 0U; s < LUNA_JOURNAL_SECTORS; ++s) {
        if (!luna_write_sector_raw(LUNA_JOURNAL_HEADER_SECTOR + s, &empty_journal)) {
            qemu_serial_write("[LUNA] format failed: journal sector write failed\n");
            return 0;
        }
    }
    if (!luna_storage_flush()) {
        qemu_serial_write("[LUNA] format failed: storage flush after journal clear failed\n");
        return 0;
    }
    __atomic_store_n(&luna_bitmap_cache_valid, 0U, __ATOMIC_RELEASE);
    memset(luna_bitmap_cache, 0, sizeof(luna_bitmap_cache));
    for (uint32_t s = 0U; s < LUNA_BITMAP_SECTORS; ++s) {
        if (!luna_write_sector(LUNA_BITMAP_SECTOR + s,
                               luna_bitmap_cache + (size_t)s * 512U)) {
            qemu_serial_write("[LUNA] format failed: bitmap sector write failed\n");
            return 0;
        }
    }
    __atomic_store_n(&luna_bitmap_cache_valid, 1U, __ATOMIC_RELEASE);
    qemu_serial_write("[LUNA] bitmap initialized; sectors=");
    {
        char sectors_text[20];
        itoa_dec(LUNA_BITMAP_SECTORS, sectors_text);
        qemu_serial_write(sectors_text);
    }
    qemu_serial_write("\n");

    uint8_t zero[512];
    memset(zero, 0, sizeof(zero));
    for (uint32_t s = LUNA_INODE_SECTOR; s < LUNA_INODE_SECTOR + LUNA_INODE_SECTORS; s++)
        if (!luna_write_sector(s, zero)) {
            qemu_serial_write("[LUNA] format failed: inode sector write failed\n");
            return 0;
        }

    memset(&luna_superblock, 0, sizeof(luna_superblock));
    luna_superblock.magic = LUNA_MAGIC;
    luna_superblock.version = 1;
    luna_superblock.sector_size = 512;
    luna_superblock.total_sectors = LUNA_VOLUME_SECTORS;
    luna_superblock.data_start = LUNA_DATA_SECTOR;
    luna_superblock.inode_count = LUNA_MAX_INODES;
    luna_superblock.inode_start = LUNA_INODE_SECTOR;
    luna_superblock.bitmap_start = LUNA_BITMAP_SECTOR;
    luna_superblock.bitmap_sectors = LUNA_BITMAP_SECTORS;
    luna_superblock.journal_start = LUNA_JOURNAL_HEADER_SECTOR;
    luna_superblock.journal_sectors = LUNA_JOURNAL_SECTORS;
    luna_superblock.free_blocks = LUNA_VOLUME_SECTORS - LUNA_DATA_SECTOR;
    luna_superblock.generation = 1;
    luna_superblock.mount_count = 0;
    luna_superblock.clean_shutdown = 1;
    luna_superblock.feature_flags =
        LUNA_FEATURE_NATIVE_ABI | LUNA_FEATURE_LUNAFS |
        LUNA_FEATURE_CAPABILITIES | LUNA_FEATURE_EVENTS |
        LUNA_FEATURE_SERVICES | LUNA_FEATURE_AMP_AWARE |
        LUNA_FEATURE_SERVER_RUNTIME | LUNA_FEATURE_CRASH_SAFE_META;
    luna_superblock.volume_id =
        ((uint64_t)timer_ticks << 32) ^ (uint64_t)luna_volume_start_cluster ^ 0x4C554E41ULL;

    if (!luna_flush_super()) {
        qemu_serial_write("[LUNA] format failed: initial superblock write failed\n");
        return 0;
    }
    memset(luna_inodes, 0, sizeof(luna_inodes));
    if (!luna_init_inode(LUNA_ROOT_INODE, LUNA_ROOT_INODE, "/", LUNA_INODE_DIR)) {
        qemu_serial_write("[LUNA] format failed: root inode init failed\n");
        return 0;
    }

    uint32_t dirs[4];
    const char* names[4] = {"system","server","apps","data"};
    for (int i = 0; i < 4; i++) {
        if (!luna_find_free_inode(&dirs[i])) {
            qemu_serial_write("[LUNA] format failed: no free inode for default directory\n");
            return 0;
        }
        if (!luna_init_inode(dirs[i], LUNA_ROOT_INODE, names[i], LUNA_INODE_DIR)) {
            qemu_serial_write("[LUNA] format failed: default directory init failed\n");
            return 0;
        }
    }

    luna_fs_dirty = 0;
    luna_superblock.clean_shutdown = 1;
    if (!luna_flush_super()) {
        luna_fs_ready = 0U;
        qemu_serial_write("[LUNA] format failed: final superblock write failed\n");
        return 0;
    }
    luna_journal_ready = 1U;
    luna_fs_ready = 1U;
    qemu_serial_write("[LUNA] format complete; persistent redo journal ONLINE\n");
    return 1;
}

int luna_mount(void) {
    luna_fs_ready = 0U;
    luna_journal_ready = 0U;
    qemu_serial_write("[LUNA] mount sequence begin\n");
    if (!fat32_data_start_lba) {
        qemu_serial_write("[LUNA] mount failed: FAT32 volume not initialized\n");
        return 0;
    }
    qemu_serial_write("[LUNA] locating or creating LUNA.VOL\n");
    if (!fat32_create_luna_volume()) {
        qemu_serial_write("[LUNA] mount failed: cannot locate/create LUNA.VOL\n");
        return 0;
    }
    /* fat32_create_luna_volume() builds the cluster cache on both the
     * existing-volume and newly-created-volume paths. Do not walk the
     * entire FAT chain a second time here. */
    if (luna_volume_lba_cache_count == 0U ||
        luna_volume_sector_count == 0U) {
        qemu_serial_write("[LUNA] mount failed: volume cluster cache is empty\n");
        return 0;
    }
    qemu_serial_write("[LUNA] volume cluster cache ready\n");

    if (!luna_read_super()) {
        qemu_serial_write("[LUNA] superblock invalid; attempting safe volume format\n");
        return luna_format();
    }
    if (luna_superblock.journal_start == 2U && luna_superblock.journal_sectors == 2U) {
        /* Phase 3's pointer overlapped bitmap sector 2; it did not place a
         * persistent journal there. Sectors 20..31 are in the reserved gap
         * before data_start=32. Clear and flush the gap BEFORE publishing
         * the new superblock pointer, so stale bytes cannot look PREPARED. */
        uint8_t empty_gap[512] = {0};
        for (uint32_t sector = 0U; sector < LUNA_JOURNAL_SECTORS; ++sector) {
            if (!luna_write_sector_raw(LUNA_JOURNAL_HEADER_SECTOR + sector, empty_gap)) {
                qemu_serial_write("[LUNA] legacy journal gap initialization failed; refusing mount\n");
                return 0;
            }
        }
        if (!luna_storage_flush()) {
            qemu_serial_write("[LUNA] legacy journal gap flush failed; refusing mount\n");
            return 0;
        }
        luna_superblock.journal_start = LUNA_JOURNAL_HEADER_SECTOR;
        luna_superblock.journal_sectors = LUNA_JOURNAL_SECTORS;
        if (!luna_flush_super() || !luna_storage_flush()) {
            qemu_serial_write("[LUNA] legacy journal layout migration failed; refusing mount\n");
            return 0;
        }
        qemu_serial_write("[LUNA] Phase 3 journal pointer migrated to sectors 20-31\n");
    } else if (luna_superblock.journal_start == LUNA_JOURNAL_HEADER_SECTOR &&
               luna_superblock.journal_sectors == 2U) {
        /* Phase 4's v1 redo descriptor must be replayed using its original
         * format before expanding the reservation to the v2 12-sector log. */
        if (!luna_journal_replay_v1_unlocked()) {
            __atomic_fetch_add(&luna_journal_failures, 1U, __ATOMIC_RELAXED);
            qemu_serial_write("[LUNA] Phase 4 journal replay failed; refusing migration\n");
            return 0;
        }
        luna_superblock.journal_sectors = LUNA_JOURNAL_SECTORS;
        if (!luna_flush_super() || !luna_storage_flush()) {
            qemu_serial_write("[LUNA] v1-to-v2 journal expansion failed; refusing mount\n");
            return 0;
        }
        qemu_serial_write("[LUNA] Phase 4 v1 journal replayed; expanded to sectors 20-31\n");
    }
    if (luna_superblock.journal_start != LUNA_JOURNAL_HEADER_SECTOR ||
        luna_superblock.journal_sectors != LUNA_JOURNAL_SECTORS) {
        qemu_serial_write("[LUNA] unsupported journal layout; refusing mount\n");
        return 0;
    }
    if (!luna_journal_replay()) {
        __atomic_fetch_add(&luna_journal_failures, 1U, __ATOMIC_RELAXED);
        qemu_serial_write("[LUNA] persistent multi-sector journal replay failed; refusing unsafe mount\n");
        return 0;
    }
    luna_journal_ready = 1U;
    qemu_serial_write("[LUNA] persistent redo journal v2 replay/check PASS (max 11 sectors)\n");
    if (!luna_bitmap_cache_load()) {
        qemu_serial_write("[LUNA] mount failed: cannot load allocation bitmap\n");
        return 0;
    }

    luna_ensure_loaded_inodes();
    if (!luna_inodes[LUNA_ROOT_INODE].valid ||
        luna_inodes[LUNA_ROOT_INODE].kind != LUNA_INODE_DIR) {
        qemu_serial_write("[LUNA] root inode invalid; attempting volume format\n");
        return luna_format();
    }

    luna_fs_dirty = (luna_superblock.clean_shutdown == 0);
    if (luna_fs_dirty && !luna_rebuild_bitmap()) {
        qemu_serial_write("[LUNA] mount failed: dirty bitmap reconstruction failed\n");
        return 0;
    }
    if (!luna_validate_metadata()) {
        qemu_serial_write("[LUNA] mount failed: metadata validation failed\n");
        return 0;
    }

    luna_superblock.mount_count++;
    luna_superblock.clean_shutdown = 0;
    if (!luna_flush_super()) {
        qemu_serial_write("[LUNA] mount failed: cannot update superblock\n");
        return 0;
    }
    luna_journal_ready = 1U;
    luna_fs_ready = 1U;
    qemu_serial_write("[LUNA] filesystem mounted ONLINE; redo journal ACTIVE\n");
    return 1;
}

void luna_init(void) {
    memset(luna_handles, 0, sizeof(luna_handles));
    memset(luna_events, 0, sizeof(luna_events));
    memset(luna_services, 0, sizeof(luna_services));
    luna_fs_ready = 0U;
    luna_next_service_id = 1U;
    luna_service_count = 0U;
    luna_event_count = 0U;
    if (!luna_mount()) {
        luna_fs_ready = 0U;
        qemu_serial_write("[LUNA] filesystem remains OFFLINE; see previous mount diagnostic\n");
        return;
    }
}

int luna_update_inode(uint32_t id) {
    if (id >= LUNA_MAX_INODES || !luna_inodes[id].valid) return 0;
    luna_inodes[id].generation++;
    luna_inodes[id].mtime = timer_ticks;
    return luna_write_inode(id);
}

int luna_create_path_unlocked(const char* path, uint32_t kind) {
    uint32_t existing = 0;
    if (luna_resolve_path(path, &existing)) return (int)existing;
    uint32_t parent = 0;
    char name[LUNA_MAX_NAME];
    if (!luna_split_parent(path, &parent, name)) return -1;
    if (parent >= LUNA_MAX_INODES || !luna_inodes[parent].valid ||
        luna_inodes[parent].kind != LUNA_INODE_DIR) return -1;
    if (luna_lookup_child(parent, name, &existing)) return (int)existing;
    uint32_t id = 0;
    if (!luna_find_free_inode(&id)) return -1;
    if (!luna_fs_tx_begin()) return -1;
    if (!luna_mark_metadata_dirty() ||
        !luna_init_inode(id, parent, name, (uint8_t)kind) || !luna_flush_super()) {
        luna_fs_tx_abort();
        return -1;
    }
    if (!luna_fs_tx_commit()) return -1;
    return (int)id;
}

int luna_create_path(const char* path, uint32_t kind) {
    luna_fs_lock_enter();
    int rc = luna_create_path_unlocked(path, kind);
    luna_fs_lock_leave();
    return rc;
}

int luna_unlink_path_unlocked(const char* path) {
    uint32_t id = 0;
    if (!luna_resolve_path(path, &id) || id == LUNA_ROOT_INODE) return -1;
    luna_inode_t* ino = &luna_inodes[id];
    if (!ino->valid) return -1;
    if (ino->kind == LUNA_INODE_DIR) {
        for (uint32_t i = 0; i < LUNA_MAX_INODES; i++)
            if (luna_inodes[i].valid && luna_inodes[i].parent == id) return -2;
    }
    if (!luna_fs_tx_begin()) return -1;
    if (!luna_mark_metadata_dirty()) {
        luna_fs_tx_abort();
        return -1;
    }
    if (ino->block_count && !luna_free_blocks(ino->first_block, ino->block_count)) {
        luna_fs_tx_abort();
        return -1;
    }
    memset(ino, 0, sizeof(*ino));
    if (!luna_write_inode(id) || !luna_flush_super()) {
        luna_fs_tx_abort();
        return -1;
    }
    if (!luna_fs_tx_commit()) return -1;
    return 0;
}

int luna_unlink_path(const char* path) {
    luna_fs_lock_enter();
    int rc = luna_unlink_path_unlocked(path);
    luna_fs_lock_leave();
    return rc;
}

int luna_open_path_unlocked(const char* path, uint32_t flags) {
    if (!luna_fs_ready || !path) return -1;
    uint32_t id = 0;
    uint8_t created_new = 0U;
    if (!luna_resolve_path(path, &id)) {
        if (!(flags & LUNA_O_CREATE)) return -1;
        int created = luna_create_path(path, LUNA_INODE_FILE);
        if (created < 0) return -1;
        id = (uint32_t)created;
        created_new = 1U;
    }
    if (id >= LUNA_MAX_INODES || !luna_inodes[id].valid) return -1;
    luna_inode_t* ino = &luna_inodes[id];
    if ((flags & LUNA_O_DIRECTORY) && ino->kind != LUNA_INODE_DIR) return -1;
    if (ino->kind == LUNA_INODE_DIR && (flags & LUNA_O_WRITE)) return -1;
    uint32_t owner_pid = arkm6_current_pid_fast();
    uint32_t owner_generation = owner_pid ? arkm_rm_generation_for_pid(owner_pid) : 0U;
    if (owner_pid && (!owner_generation ||
        !arkm_rm_reserve_identity(owner_pid, owner_generation, ARKM_RM_HANDLES, 1U))) {
        if (created_new) (void)luna_unlink_path(path);
        return -1;
    }
    if ((flags & LUNA_O_TRUNC) && ino->kind == LUNA_INODE_FILE && ino->block_count) {
        if (!luna_fs_tx_begin()) {
            if (owner_pid) arkm_rm_cancel_identity(owner_pid, owner_generation,
                                                   ARKM_RM_HANDLES, 1U);
            return -1;
        }
        if (!luna_mark_metadata_dirty()) {
            luna_fs_tx_abort();
            if (owner_pid) arkm_rm_cancel_identity(owner_pid, owner_generation,
                                                   ARKM_RM_HANDLES, 1U);
            return -1;
        }
        if (!luna_free_blocks(ino->first_block, ino->block_count)) {
            luna_fs_tx_abort();
            if (owner_pid) arkm_rm_cancel_identity(owner_pid, owner_generation,
                                                   ARKM_RM_HANDLES, 1U);
            return -1;
        }
        ino->first_block = 0;
        ino->block_count = 0;
        ino->size = 0;
        if (!luna_update_inode(id) || !luna_flush_super()) {
            luna_fs_tx_abort();
            if (owner_pid) arkm_rm_cancel_identity(owner_pid, owner_generation,
                                                   ARKM_RM_HANDLES, 1U);
            return -1;
        }
        if (!luna_fs_tx_commit()) {
            if (owner_pid) arkm_rm_cancel_identity(owner_pid, owner_generation,
                                                   ARKM_RM_HANDLES, 1U);
            return -1;
        }
    }

    uint64_t irq;
    arkm_lock_irqsave(&luna_handle_lock, &irq);
    for (uint32_t h = 1; h < LUNA_MAX_HANDLES; h++) {
        if (!luna_handles[h].in_use) {
            luna_handles[h].in_use = 1;
            luna_handles[h].rights = 0;
            if (flags & LUNA_O_READ) luna_handles[h].rights |= LUNA_CAP_READ;
            if (flags & LUNA_O_WRITE) luna_handles[h].rights |= LUNA_CAP_WRITE;
            if (!(flags & (LUNA_O_READ | LUNA_O_WRITE))) luna_handles[h].rights |= LUNA_CAP_READ;
            luna_handles[h].inode = id;
            luna_handles[h].offset = 0;
            luna_handles[h].generation = ino->generation;
            luna_handles[h].owner_pid = owner_pid;
            luna_handles[h].owner_generation = owner_generation;
            luna_handles[h].active_ops = 0U;
            luna_handles[h].closing = 0U;
            luna_handles[h].io_busy = 0U;
            arkm_unlock_irqrestore(&luna_handle_lock, irq);
            arkm_rm_commit_identity(owner_pid, owner_generation, ARKM_RM_HANDLES, 1U);
            return (int)h;
        }
    }
    arkm_unlock_irqrestore(&luna_handle_lock, irq);
    arkm_rm_cancel_identity(owner_pid, owner_generation, ARKM_RM_HANDLES, 1U);
    return -1;
}

int luna_handle_acquire(uint32_t handle, uint8_t required_rights, luna_handle_t** out) {
    if (!out || handle == 0U || handle >= LUNA_MAX_HANDLES) return -1;
    uint32_t current_pid = arkm6_current_pid_fast();
    uint32_t current_generation = current_pid ? arkm_rm_generation_for_pid(current_pid) : 0U;
    uint64_t irq;
    arkm_lock_irqsave(&luna_handle_lock, &irq);
    luna_handle_t* h = &luna_handles[handle];
    if (!h->in_use || h->closing || (h->rights & required_rights) != required_rights ||
        (!h->owner_pid && current_pid != 0U) ||
        (h->owner_pid && (h->owner_pid != current_pid || !current_generation ||
         h->owner_generation != current_generation)) ||
        h->active_ops == UINT16_MAX) {
        arkm_unlock_irqrestore(&luna_handle_lock, irq);
        return -1;
    }
    h->active_ops++;
    arkm_unlock_irqrestore(&luna_handle_lock, irq);
    uint32_t expected = 0U;
    if (!__atomic_compare_exchange_n(&h->io_busy, &expected, 1U, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        uint32_t release_pid = 0U, release_generation = 0U;
        uint64_t rel_irq;
        arkm_lock_irqsave(&luna_handle_lock, &rel_irq);
        if (h->active_ops) h->active_ops--;
        if (h->closing && h->active_ops == 0U && h->in_use) {
            release_pid = h->owner_pid;
            release_generation = h->owner_generation;
            memset(h, 0, sizeof(*h));
        }
        arkm_unlock_irqrestore(&luna_handle_lock, rel_irq);
        if (release_pid)
            arkm_rm_release_identity(release_pid, release_generation, ARKM_RM_HANDLES, 1U);
        return -2;
    }
    *out = h;
    return 0;
}

void luna_handle_release_ref(uint32_t handle, luna_handle_t* h) {
    if (!h || handle == 0U || handle >= LUNA_MAX_HANDLES) return;
    __atomic_store_n(&h->io_busy, 0U, __ATOMIC_RELEASE);
    uint32_t owner_pid = 0U, owner_generation = 0U;
    uint64_t irq;
    arkm_lock_irqsave(&luna_handle_lock, &irq);
    if (h->active_ops) h->active_ops--;
    if (h->closing && h->active_ops == 0U && h->in_use) {
        owner_pid = h->owner_pid;
        owner_generation = h->owner_generation;
        memset(h, 0, sizeof(*h));
    }
    arkm_unlock_irqrestore(&luna_handle_lock, irq);
    if (owner_pid)
        arkm_rm_release_identity(owner_pid, owner_generation, ARKM_RM_HANDLES, 1U);
}

int luna_close_handle_owner(uint32_t handle, uint32_t expected_pid,
                                   uint32_t expected_generation, int force) {
    if (handle == 0U || handle >= LUNA_MAX_HANDLES) return -1;
    uint32_t owner_pid = 0U, owner_generation = 0U;
    uint64_t irq;
    arkm_lock_irqsave(&luna_handle_lock, &irq);
    luna_handle_t* h = &luna_handles[handle];
    if (!h->in_use || (!force && h->owner_pid != expected_pid) ||
        (force && h->owner_pid != expected_pid) ||
        (h->owner_pid && (!expected_generation || h->owner_generation != expected_generation)) ||
        (!h->owner_pid && expected_pid != 0U)) {
        arkm_unlock_irqrestore(&luna_handle_lock, irq);
        return -1;
    }
    h->closing = 1U;
    if (h->active_ops != 0U) {
        arkm_unlock_irqrestore(&luna_handle_lock, irq);
        return -2;
    }
    owner_pid = h->owner_pid;
    owner_generation = h->owner_generation;
    memset(h, 0, sizeof(*h));
    arkm_unlock_irqrestore(&luna_handle_lock, irq);
    if (owner_pid)
        arkm_rm_release_identity(owner_pid, owner_generation, ARKM_RM_HANDLES, 1U);
    return 0;
}

int luna_close_handle(uint32_t handle) {
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = pid ? arkm_rm_generation_for_pid(pid) : 0U;
    return luna_close_handle_owner(handle, pid, generation, 0);
}

int luna_open_path(const char* path, uint32_t flags) {
    luna_fs_lock_enter();
    int rc = luna_open_path_unlocked(path, flags);
    luna_fs_lock_leave();
    return rc;
}

int luna_read_handle_unlocked(uint32_t handle, void* buffer, uint32_t length, uint32_t* out_read) {
    if (out_read) *out_read = 0U;
    if (!buffer || !length) return -1;
    luna_handle_t* h = NULL;
    int acquired = luna_handle_acquire(handle, LUNA_CAP_READ, &h);
    if (acquired != 0) return acquired;
    int rc = -1;
    if (!arkm_rm_periodic_admit(h->owner_pid, h->owner_generation,
                                ARKM_RM_PERIODIC_IO, length)) { rc = -5; goto read_done; }
    if (h->inode >= LUNA_MAX_INODES) goto read_done;
    luna_inode_t* ino = &luna_inodes[h->inode];
    if (!ino->valid || ino->kind != LUNA_INODE_FILE || ino->generation != h->generation) goto read_done;

    uint64_t remaining = ino->size > h->offset ? ino->size - h->offset : 0U;
    uint32_t want = (uint32_t)(remaining < length ? remaining : length);
    uint32_t done = 0U;
    uint8_t* sector = (uint8_t*)kmalloc(512U);
    if (!sector) { rc = -4; goto read_done; }

    while (done < want) {
        uint32_t logical_block = (uint32_t)(h->offset / 512U);
        uint32_t sector_off = (uint32_t)(h->offset & 511U);
        if (logical_block >= ino->block_count) break;
        if (!luna_read_sector(luna_data_lba(ino->first_block + logical_block), sector)) {
            kfree(sector);
            rc = -3;
            goto read_done;
        }
        uint32_t chunk = want - done;
        if (chunk > 512U - sector_off) chunk = 512U - sector_off;
        memcpy((uint8_t*)buffer + done, sector + sector_off, chunk);
        done += chunk;
        h->offset += chunk;
    }
    kfree(sector);
    if (out_read) *out_read = done;
    arkm_rm_io_identity(h->owner_pid, h->owner_generation, done, 0U);
    rc = 0;
read_done:
    luna_handle_release_ref(handle, h);
    return rc;
}

int luna_read_handle(uint32_t handle, void* buffer, uint32_t length, uint32_t* out_read) {
    luna_fs_lock_enter();
    int rc = luna_read_handle_unlocked(handle, buffer, length, out_read);
    luna_fs_lock_leave();
    return rc;
}

int luna_write_handle_unlocked(uint32_t handle, const void* buffer,
                                      uint32_t length, uint32_t* out_written) {
    if (out_written) *out_written = 0U;
    if (!buffer || !length) return -1;
    luna_handle_t* h = NULL;
    int acquired = luna_handle_acquire(handle, LUNA_CAP_WRITE, &h);
    if (acquired != 0) return acquired;
    int rc = -1;
    uint32_t new_start = 0U;
    uint32_t required_blocks = 0U;
    uint32_t old_start = 0U;
    uint32_t old_count = 0U;
    uint64_t old_size = 0ULL;
    uint64_t write_end = 0ULL;
    uint64_t final_size = 0ULL;
    uint8_t allocation_committed = 0U;
    uint8_t inode_published = 0U;

    if (!arkm_rm_periodic_admit(h->owner_pid, h->owner_generation,
                                ARKM_RM_PERIODIC_IO, length)) {
        rc = -5;
        goto write_done;
    }
    if (h->inode >= LUNA_MAX_INODES) goto write_done;
    luna_inode_t* ino = &luna_inodes[h->inode];
    if (!ino->valid || ino->kind != LUNA_INODE_FILE ||
        ino->generation != h->generation) goto write_done;

    write_end = h->offset + (uint64_t)length;
    if (write_end < h->offset || write_end > UINT32_MAX) goto write_done;
    old_start = ino->first_block;
    old_count = ino->block_count;
    old_size = ino->size;
    final_size = old_size > write_end ? old_size : write_end;
    required_blocks = (uint32_t)((final_size + 511ULL) / 512ULL);
    if (required_blocks == 0U || required_blocks > LUNA_VOLUME_SECTORS ||
        old_count > LUNA_VOLUME_SECTORS) goto write_done;

    /* Allocate a completely separate replacement extent. The old inode remains
     * authoritative until every replacement sector has been written and
     * flushed, so writes larger than the bounded 11-sector redo record remain
     * atomically visible at the inode-pointer publication point. */
    if (!luna_fs_tx_begin()) { rc = -3; goto write_done; }
    if (!luna_mark_metadata_dirty() ||
        !luna_allocate_blocks(required_blocks, &new_start) ||
        !luna_flush_super()) {
        luna_fs_tx_abort();
        rc = -3;
        goto write_done;
    }
    if (!luna_fs_tx_commit()) { rc = -3; goto write_done; }
    allocation_committed = 1U;

    uint8_t* sector_image = (uint8_t*)kmalloc(512U);
    uint8_t* batch = (uint8_t*)kmalloc(LUNA_JOURNAL_MAX_ENTRIES * 512U);
    if (!sector_image || !batch) {
        if (sector_image) kfree(sector_image);
        if (batch) kfree(batch);
        rc = -4;
        goto write_cleanup_new;
    }
    uint32_t batch_sectors[LUNA_JOURNAL_MAX_ENTRIES];
    uint32_t batch_count = 0U;

    for (uint32_t block = 0U; block < required_blocks; ++block) {
        uint64_t block_start = (uint64_t)block * 512ULL;
        uint32_t valid_old = 0U;
        memset(sector_image, 0, 512U);
        if (block < old_count && block_start < old_size) {
            uint32_t old_lba = luna_data_lba(old_start + block);
            if (!old_lba || !luna_read_sector(old_lba, sector_image)) {
                rc = -3;
                goto write_data_failed;
            }
            uint64_t remaining_old = old_size - block_start;
            valid_old = (uint32_t)(remaining_old < 512ULL ? remaining_old : 512ULL);
            if (valid_old < 512U) memset(sector_image + valid_old, 0, 512U - valid_old);
        }

        uint64_t copy_start = h->offset > block_start ? h->offset : block_start;
        uint64_t block_end = block_start + 512ULL;
        uint64_t copy_end = write_end < block_end ? write_end : block_end;
        if (copy_start < copy_end) {
            uint32_t dst_off = (uint32_t)(copy_start - block_start);
            uint32_t src_off = (uint32_t)(copy_start - h->offset);
            uint32_t copy_len = (uint32_t)(copy_end - copy_start);
            memcpy(sector_image + dst_off, (const uint8_t*)buffer + src_off, copy_len);
        }

        uint32_t target_lba = luna_data_lba(new_start + block);
        if (!target_lba) { rc = -3; goto write_data_failed; }
        memcpy(batch + (size_t)batch_count * 512U, sector_image, 512U);
        batch_sectors[batch_count++] = target_lba;
        if (batch_count == LUNA_JOURNAL_MAX_ENTRIES ||
            block + 1U == required_blocks) {
            if (!luna_write_sectors(batch_sectors, batch, batch_count)) {
                rc = -3;
                goto write_data_failed;
            }
            batch_count = 0U;
        }
    }
    kfree(sector_image);
    kfree(batch);
    sector_image = NULL;
    batch = NULL;

    /* Make replacement data durable before publishing the new inode pointer. */
    if (!luna_storage_flush()) { rc = -3; goto write_cleanup_new; }

    if (!luna_fs_tx_begin()) { rc = -3; goto write_cleanup_new; }
    /* The filesystem lock prevents the inode changing between snapshot and
     * publication. Validate again before changing its extent. */
    ino = &luna_inodes[h->inode];
    if (!ino->valid || ino->generation != h->generation ||
        ino->first_block != old_start || ino->block_count != old_count ||
        ino->size != old_size) {
        luna_fs_tx_abort();
        rc = -3;
        goto write_cleanup_new;
    }
    ino->first_block = new_start;
    ino->block_count = required_blocks;
    ino->size = final_size;
    if (!luna_update_inode(h->inode) || !luna_flush_super()) {
        luna_fs_tx_abort();
        rc = -3;
        goto write_cleanup_new;
    }
    if (!luna_fs_tx_commit()) {
        /* If the journal commit failed after PREPARED became durable, leave
         * both extents allocated. Mount-time redo decides the authoritative
         * inode; freeing the replacement here could create a dangling inode. */
        rc = -3;
        goto write_done;
    }
    inode_published = 1U;
    allocation_committed = 0U; /* Ownership transferred to the inode. */
    h->generation = ino->generation;
    h->offset = write_end;

    /* Old storage is reclaimed only after the inode switch is durable. A crash
     * before this cleanup can leak space but cannot expose partially written
     * file contents or a pointer to freed blocks. */
    if (old_count != 0U) {
        if (luna_fs_tx_begin()) {
            if (!luna_mark_metadata_dirty() ||
                !luna_free_blocks(old_start, old_count) || !luna_flush_super()) {
                luna_fs_tx_abort();
            } else {
                (void)luna_fs_tx_commit();
            }
        }
    }
    arkm_rm_io_identity(h->owner_pid, h->owner_generation, 0U, length);
    if (out_written) *out_written = length;
    rc = 0;
    goto write_done;

write_data_failed:
    if (sector_image) kfree(sector_image);
    if (batch) kfree(batch);
write_cleanup_new:
    if (allocation_committed && !inode_published && luna_fs_ready) {
        if (luna_fs_tx_begin()) {
            if (!luna_mark_metadata_dirty() ||
                !luna_free_blocks(new_start, required_blocks) || !luna_flush_super())
                luna_fs_tx_abort();
            else
                (void)luna_fs_tx_commit();
        }
    }
write_done:
    luna_handle_release_ref(handle, h);
    return rc;
}

int luna_write_handle(uint32_t handle, const void* buffer, uint32_t length, uint32_t* out_written) {
    luna_fs_lock_enter();
    int rc = luna_write_handle_unlocked(handle, buffer, length, out_written);
    luna_fs_lock_leave();
    return rc;
}

int luna_list_path_unlocked(const char* path, luna_dirent_t* out, uint32_t capacity, uint32_t* out_count) {
    if (out_count) *out_count = 0;
    uint32_t parent = 0;
    if (!luna_resolve_path(path, &parent) ||
        parent >= LUNA_MAX_INODES ||
        !luna_inodes[parent].valid ||
        luna_inodes[parent].kind != LUNA_INODE_DIR) return -1;

    uint32_t count = 0;
    for (uint32_t i = 0; i < LUNA_MAX_INODES && count < capacity; i++) {
        luna_inode_t* ino = &luna_inodes[i];
        if (!ino->valid || ino->parent != parent || i == LUNA_ROOT_INODE) continue;
        out[count].inode = i;
        out[count].kind = ino->kind;
        out[count].flags = (uint8_t)(ino->flags & 0xFFU);
        out[count].name_len = 0;
        while (out[count].name_len < 48 && ino->name[out[count].name_len]) out[count].name_len++;
        out[count].size = ino->size;
        memset(out[count].name, 0, sizeof(out[count].name));
        memcpy(out[count].name, ino->name, out[count].name_len);
        count++;
    }
    if (out_count) *out_count = count;
    return 0;
}

int luna_list_path(const char* path, luna_dirent_t* out, uint32_t capacity, uint32_t* out_count) {
    luna_fs_lock_enter();
    int rc = luna_list_path_unlocked(path, out, capacity, out_count);
    luna_fs_lock_leave();
    return rc;
}

int luna_stat_path_unlocked(const char* path, luna_stat_t* out) {
    if (!out) return -1;
    uint32_t id = 0;
    if (!luna_resolve_path(path, &id) || id >= LUNA_MAX_INODES) return -1;
    luna_inode_t* ino = &luna_inodes[id];
    memset(out, 0, sizeof(*out));
    out->kind = ino->kind;
    out->mode = ino->mode;
    out->size = ino->size;
    out->capabilities = ino->capabilities;
    out->generation = ino->generation;
    memcpy(out->name, ino->name, sizeof(out->name));
    return 0;
}

int luna_stat_path(const char* path, luna_stat_t* out) {
    luna_fs_lock_enter();
    int rc = luna_stat_path_unlocked(path, out);
    luna_fs_lock_leave();
    return rc;
}

int luna_copy_user_string(uint64_t user_ptr, char* out, uint32_t out_size) {
    return aegis_copy_user_string(user_ptr, out, (size_t)out_size);
}

uint64_t sys_luna_open(uint64_t param) {
    luna_open_args_t local_args;
    if (!validate_user_pointer(param, sizeof(local_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&local_args, param, sizeof(local_args))) return (uint64_t)-1;
    char path[LUNA_MAX_PATH + 1];
    if (!luna_copy_user_string((uint64_t)(uintptr_t)local_args.path,
                               path, sizeof(path))) return (uint64_t)-1;
    if (!arkm_x7_ns_path_allowed(path)) return (uint64_t)-1;
    return (uint64_t)(int64_t)luna_open_path(path, local_args.flags);
}

uint64_t sys_luna_read(uint64_t param) {
    luna_sys_io_args_t local_args;
    if (!validate_user_pointer(param, sizeof(local_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&local_args, param, sizeof(local_args))) return (uint64_t)-1;
    luna_sys_io_args_t* args = &local_args;
    if (args->length > 65536U ||
        !validate_user_writable_pointer((uint64_t)args->buffer, args->length)) return (uint64_t)-1;
    void* tmp = kmalloc(args->length ? args->length : 1U);
    if (!tmp) return (uint64_t)-1;
    uint32_t got = 0;
    int rc = luna_read_handle(args->handle, tmp, args->length, &got);
    if (rc == 0 && got && !aegis_copy_to_user((uint64_t)(uintptr_t)args->buffer, tmp, got)) rc = -1;
    kfree(tmp);
    return rc ? (uint64_t)-1 : got;
}

uint64_t sys_luna_write(uint64_t param) {
    luna_sys_io_args_t local_args;
    if (!validate_user_pointer(param, sizeof(local_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&local_args, param, sizeof(local_args))) return (uint64_t)-1;
    luna_sys_io_args_t* args = &local_args;
    if (args->length > 65536U || !validate_user_pointer((uint64_t)args->buffer, args->length)) return (uint64_t)-1;
    void* tmp = kmalloc(args->length ? args->length : 1U);
    if (!tmp) return (uint64_t)-1;
    if (!aegis_copy_from_user(tmp, (uint64_t)(uintptr_t)args->buffer, args->length)) { kfree(tmp); return (uint64_t)-1; }
    uint32_t wrote = 0;
    int rc = luna_write_handle(args->handle, tmp, args->length, &wrote);
    kfree(tmp);
    return rc ? (uint64_t)-1 : wrote;
}

uint64_t sys_luna_close(uint64_t param) {
    return (uint64_t)(int64_t)luna_close_handle((uint32_t)param);
}

uint64_t sys_luna_create(uint64_t param) {
    char path[LUNA_MAX_PATH + 1];
    if (!luna_copy_user_string(param, path, sizeof(path))) return (uint64_t)-1;
    return (uint64_t)(int64_t)luna_create_path(path, LUNA_INODE_FILE);
}

uint64_t sys_luna_mkdir(uint64_t param) {
    char path[LUNA_MAX_PATH + 1];
    if (!luna_copy_user_string(param, path, sizeof(path))) return (uint64_t)-1;
    return (uint64_t)(int64_t)luna_create_path(path, LUNA_INODE_DIR);
}

uint64_t sys_luna_unlink(uint64_t param) {
    char path[LUNA_MAX_PATH + 1];
    if (!luna_copy_user_string(param, path, sizeof(path))) return (uint64_t)-1;
    return (uint64_t)(int64_t)luna_unlink_path(path);
}

uint64_t sys_luna_list(uint64_t param) {
    luna_list_args_t local_args;
    if (!validate_user_pointer(param, sizeof(local_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&local_args, param, sizeof(local_args))) return (uint64_t)-1;
    luna_list_args_t* args = &local_args;
    if (args->capacity == 0 || args->capacity > LUNA_MAX_DIR_ENTRIES) return (uint64_t)-1;
    if (!validate_user_writable_pointer((uint64_t)args->entries,
                                        args->capacity * sizeof(luna_dirent_t))) return (uint64_t)-1;
    char path[LUNA_MAX_PATH + 1];
    if (!luna_copy_user_string((uint64_t)args->path, path, sizeof(path))) return (uint64_t)-1;
    size_t tmp_bytes = (size_t)args->capacity * sizeof(luna_dirent_t);
    luna_dirent_t* tmp = (luna_dirent_t*)kmalloc(tmp_bytes);
    if (!tmp) return (uint64_t)-1;
    uint32_t count = 0;
    int rc = luna_list_path(path, tmp, args->capacity, &count);
    if (rc) {
        kfree(tmp);
        return (uint64_t)-1;
    }
    if (!aegis_copy_to_user((uint64_t)(uintptr_t)args->entries, tmp, count * sizeof(luna_dirent_t))) { kfree(tmp); return (uint64_t)-1; }
    kfree(tmp);
    return count;
}

uint64_t sys_luna_stat(uint64_t param) {
    luna_stat_args_t local_args;
    if (!validate_user_pointer(param, sizeof(local_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&local_args, param, sizeof(local_args))) return (uint64_t)-1;
    luna_stat_args_t* args = &local_args;
    if (!validate_user_writable_pointer((uint64_t)args->out_stat, sizeof(luna_stat_t))) return (uint64_t)-1;
    char path[LUNA_MAX_PATH + 1];
    if (!luna_copy_user_string((uint64_t)args->path, path, sizeof(path))) return (uint64_t)-1;
    luna_stat_t st;
    if (luna_stat_path(path, &st)) return (uint64_t)-1;
    if (!aegis_copy_to_user((uint64_t)(uintptr_t)args->out_stat, &st, sizeof(st))) return (uint64_t)-1;
    return 0;
}

int luna_event_create_native(uint8_t auto_reset, uint32_t owner) {
    uint64_t irq;
    arkm_lock_irqsave(&luna_event_lock, &irq);
    for (uint32_t i = 1; i < 32; i++) {
        if (!luna_events[i].in_use) {
            luna_events[i].in_use = 1;
            luna_events[i].signaled = 0;
            luna_events[i].auto_reset = auto_reset ? 1 : 0;
            luna_events[i].owner = owner;
            luna_events[i].generation++;
            luna_event_count++;
            arkm_unlock_irqrestore(&luna_event_lock, irq);
            return (int)i;
        }
    }
    arkm_unlock_irqrestore(&luna_event_lock, irq);
    return -1;
}

int luna_event_signal_native(uint32_t id) {
    if (id == 0 || id >= 32) return -1;
    uint64_t irq;
    arkm_lock_irqsave(&luna_event_lock, &irq);
    if (!luna_events[id].in_use) {
        arkm_unlock_irqrestore(&luna_event_lock, irq);
        return -1;
    }
    luna_events[id].signaled = 1;
    arkm_unlock_irqrestore(&luna_event_lock, irq);
    return 0;
}

int luna_event_wait_native(uint32_t id) {
    if (id == 0 || id >= 32) return -1;
    for (uint32_t spin = 0; spin < 1000000U; spin++) {
        uint8_t ready = 0;
        uint8_t auto_reset = 0;
        uint64_t irq;
        arkm_lock_irqsave(&luna_event_lock, &irq);
        if (luna_events[id].in_use) {
            ready = luna_events[id].signaled;
            auto_reset = luna_events[id].auto_reset;
            if (ready && auto_reset) luna_events[id].signaled = 0;
        }
        arkm_unlock_irqrestore(&luna_event_lock, irq);
        if (!luna_events[id].in_use) return -1;
        if (ready) return 0;
        __asm__ volatile("pause");
    }
    return -2;
}

uint64_t sys_luna_event_create(uint64_t param) {
    return (uint64_t)(int64_t)luna_event_create_native((uint8_t)(param & 1U),
                                                        (uint32_t)app_context.uid);
}

uint64_t sys_luna_event_signal(uint64_t param) {
    return (uint64_t)(int64_t)luna_event_signal_native((uint32_t)param);
}

uint64_t sys_luna_event_wait(uint64_t param) {
    return (uint64_t)(int64_t)luna_event_wait_native((uint32_t)param);
}

uint64_t sys_luna_query(uint64_t param) {
    if (!validate_user_writable_pointer(param, sizeof(luna_query_t))) return (uint64_t)-1;
    luna_query_t q;
    q.abi_major = LUNA_ABI_MAJOR;
    q.abi_minor = LUNA_ABI_MINOR;
    q.feature_flags =
        LUNA_FEATURE_NATIVE_ABI | LUNA_FEATURE_LUNAFS |
        LUNA_FEATURE_CAPABILITIES | LUNA_FEATURE_EVENTS |
        LUNA_FEATURE_SERVICES | LUNA_FEATURE_AMP_AWARE |
        LUNA_FEATURE_SERVER_RUNTIME | LUNA_FEATURE_CRASH_SAFE_META;
    q.fs_version = luna_fs_ready ? luna_superblock.version : 0;
    q.native_syscalls = 16;
    q.max_handles = LUNA_MAX_HANDLES;
    q.max_inodes = LUNA_MAX_INODES;
    if (!aegis_copy_to_user(param, &q, sizeof(q))) return (uint64_t)-1;
    return 0;
}

uint64_t sys_luna_service_register(uint64_t param) {
    luna_service_register_args_t local_args;
    if (!validate_user_pointer(param, sizeof(local_args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&local_args, param, sizeof(local_args))) return (uint64_t)-1;
    char name[32];
    if (!luna_copy_user_string((uint64_t)(uintptr_t)local_args.name,
                               name, sizeof(name))) return (uint64_t)-1;

    uint64_t irq;
    arkm_lock_irqsave(&luna_service_lock, &irq);
    for (uint32_t i = 0; i < LUNA_MAX_SERVICES; i++) {
        if (!luna_services[i].active) {
            luna_service_t* svc = &luna_services[i];
            memset(svc, 0, sizeof(*svc));
            svc->active = 1;
            svc->state = LUNA_SERVICE_RUNNING;
            svc->role = local_args.role;
            svc->flags = local_args.flags;
            svc->service_id = luna_next_service_id++;
            svc->owner_cr3 = app_context.cr3;
            svc->owner_cpu = get_core_id();
            svc->owner_core_generation = amp_foundation.generation;
            svc->heartbeat = 0;
            svc->last_heartbeat_tick = timer_ticks;
            strcpy(svc->name, name);
            luna_service_count++;
            arkm_unlock_irqrestore(&luna_service_lock, irq);
            return svc->service_id;
        }
    }
    arkm_unlock_irqrestore(&luna_service_lock, irq);
    return (uint64_t)-1;
}

uint64_t sys_luna_service_dependency(uint64_t param) {
    luna_service_dependency_args_t args;
    if (!validate_user_pointer(param, sizeof(args))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&args, param, sizeof(args))) return (uint64_t)-1;
    if (!arkm_service_dependency_set(args.service_id, args.prerequisite_id))
        return (uint64_t)-1;
    return 0U;
}

uint64_t sys_luna_service_heartbeat(uint64_t param) {
    uint32_t id = (uint32_t)param;
    for (uint32_t i = 0; i < LUNA_MAX_SERVICES; i++) {
        luna_service_t* svc = &luna_services[i];
        if (svc->active && svc->service_id == id) {
            svc->heartbeat++;
            svc->last_heartbeat_tick = timer_ticks;
            svc->state = LUNA_SERVICE_RUNNING;
            return 0;
        }
    }
    return (uint64_t)-1;
}

void luna_service_tick(void) {
    uint64_t irq;
    arkm_lock_irqsave(&luna_service_lock, &irq);
    for (uint32_t i = 0; i < LUNA_MAX_SERVICES; i++) {
        luna_service_t* svc = &luna_services[i];
        if (!svc->active) continue;
        uint32_t age = timer_ticks - svc->last_heartbeat_tick;
        if (age > 180 && svc->state == LUNA_SERVICE_RUNNING)
            svc->state = LUNA_SERVICE_DEGRADED;
    }
    arkm_unlock_irqrestore(&luna_service_lock, irq);
}

int luna_self_test(void) {
    if (!luna_fs_ready) return 0;
    if (!luna_validate_metadata()) {
        arkm_prod_state.luna_metadata_errors++;
        return 0;
    }

    const char* msg = "LUNA SELF TEST OK\n";
    uint32_t wrote = 0, read = 0;
    int ok = 1;

    int handle = luna_open_path("/data/luna-selftest.txt",
                                LUNA_O_CREATE | LUNA_O_WRITE | LUNA_O_TRUNC);
    if (handle < 0) return 0;

    if (luna_write_handle((uint32_t)handle, msg, 18, &wrote) != 0 || wrote != 18)
        ok = 0;
    luna_close_handle((uint32_t)handle);

    handle = luna_open_path("/data/luna-selftest.txt", LUNA_O_READ);
    memset(luna_selftest_buffer, 0, sizeof(luna_selftest_buffer));
    if (handle < 0) {
        ok = 0;
    } else {
        if (luna_read_handle((uint32_t)handle, luna_selftest_buffer, 18, &read) != 0 ||
            read != 18 || memcmp(luna_selftest_buffer, msg, 18) != 0)
            ok = 0;
        luna_close_handle((uint32_t)handle);
    }

    uint32_t count = 0;
    if (luna_list_path("/data", luna_selftest_entries, 16, &count) != 0 || count == 0)
        ok = 0;

    int ev = luna_event_create_native(1, 0);
    if (ev < 0) {
        ok = 0;
    } else {
        if (luna_event_signal_native((uint32_t)ev) != 0 ||
            luna_event_wait_native((uint32_t)ev) != 0)
            ok = 0;

        uint64_t irq;
        arkm_lock_irqsave(&luna_event_lock, &irq);
        if (luna_events[ev].in_use) {
            luna_events[ev].in_use = 0;
            if (luna_event_count) luna_event_count--;
        }
        arkm_unlock_irqrestore(&luna_event_lock, irq);
    }

    return ok;
}

int arkm_lba_is_luna_volume(uint64_t lba) {
    if (luna_volume_lba_cache_count == 0U || luna_cluster_sectors == 0U)
        return 0;
    uint32_t clusters = luna_volume_lba_cache_count;
    if (clusters > 8192U) clusters = 8192U;
    for (uint32_t i = 0U; i < clusters; ++i) {
        uint64_t begin = luna_volume_lba_cache[i];
        uint64_t end = begin + luna_cluster_sectors;
        if (lba >= begin && lba < end) return 1;
    }
    return 0;
}

void advanced_journal_begin(uint32_t type, uint64_t lba, uint32_t length) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_journal_lock, &flags);
    uint32_t idx = advanced_journal_head++ % ADV_MAX_JOURNAL;
    advanced_journal[idx].seq = ++advanced_journal_seq;
    advanced_journal[idx].type = type;
    advanced_journal[idx].lba = lba;
    advanced_journal[idx].length = length;
    advanced_journal[idx].checksum = advanced_checksum32((const uint8_t*)&advanced_journal[idx], sizeof(advanced_journal_record_t) - 1);
    advanced_journal[idx].state = ADV_J_ACTIVE;
    arkm_unlock_irqrestore(&advanced_journal_lock, flags);
}

void advanced_journal_commit(void) {
    uint64_t flags;
    arkm_lock_irqsave(&advanced_journal_lock, &flags);
    if (advanced_journal_head) advanced_journal[(advanced_journal_head - 1) % ADV_MAX_JOURNAL].state = ADV_J_COMMITTED;
    arkm_unlock_irqrestore(&advanced_journal_lock, flags);
}
