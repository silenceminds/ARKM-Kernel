#include "arkm/kernel.h"

uint8_t pmm_page_state[TOTAL_PAGES];

uint8_t pmm_cpu_cache_count[32];

uint32_t pmm_cpu_cache[32][PMM_CPU_CACHE_CAP];

uint8_t aegis_nxe_enabled = 0;

uint32_t last_allocated_page = 0;

heap_block_t* heap_head = NULL;

spinlock_t pmm_lock = 0;

spinlock_t heap_lock = 0;

arkm6_vm_area_t arkm6_vm_areas[ARKM6_MAX_VM_AREAS];

volatile uint32_t advanced_reclaim_last_pressure = 0U;

advanced_page_meta_t advanced_page_meta[ADV_PAGE_META_COUNT];

spinlock_t advanced_page_meta_lock = 0;

uint32_t advanced_pressure_level = 0;

advanced_dma_mapping_t advanced_dma_mappings[64];

spinlock_t advanced_dma_lock = 0;

arkm_x_memnode_t arkm_x_memnodes[ARKM_X_MEM_NODES];

uint32_t arkm_x_memnode_count = 0;

arkm_x_huge_area_t arkm_x_huge_areas[ARKM_X_HUGE_AREAS];

arkm_x_swap_entry_t arkm_x_swap_entries[ARKM_X_SWAP_SLOTS];

arkm_x_dma_slot_t arkm_x_dma_slots[ARKM_X_DMA_SLOTS];

spinlock_t arkm_x_memory_lock = 0;

spinlock_t arkm_x_swap_lock = 0;

spinlock_t arkm_x_dma_lock = 0;

uint32_t arkm_x_swap_generation = 1;

uint8_t arkm_x8_swap_backend = ARKM_X8_SWAP_BACKEND_NONE;

uint32_t arkm_x8_swap_capacity = 0;

volatile uint32_t arkm_x8_swap_diag_io_stage = 0;

volatile uint32_t arkm_x8_swap_diag_test_stage = 0;

volatile uint32_t arkm_x8_swap_diag_page_create_stage = 0;

volatile uint32_t arkm_x8_swap_diag_lba = 0;

volatile uint8_t arkm_x8_swap_diag_op = 0;       /* 1=read, 2=write */

volatile uint8_t arkm_x8_swap_diag_cmd = 0;

volatile uint8_t arkm_x8_swap_diag_status = 0;

volatile uint8_t arkm_x8_swap_diag_wait_error = 0; /* 0=OK, 1=NVMe block-I/O failure */

uint32_t arkm_x8_swap_base_lba = 0U;

uint8_t arkm_x8_swap_disabled_logged = 0U;

arkm_x7_cow_t arkm_x7_cow_table[ARKM_X7_COW_MAX];

arkm_x7_vcpu_t arkm_x7_vcpu = {.exit_code = 0xFFFFFFFFU};

spinlock_t arkm_x7_cow_lock = 0;

uint32_t arkm_x7_last_reclaim_scan = 0;

void pmm_init() {
    memset(memory_bitmap, 0, BITMAP_SIZE);
    memset(pmm_page_state, 0, sizeof(pmm_page_state));
    memset(pmm_cpu_cache_count, 0, sizeof(pmm_cpu_cache_count));
    memset(pmm_cpu_cache, 0, sizeof(pmm_cpu_cache));

    /* Reserve the low 64 MiB.  This protects the framebuffer/window pools,
     * low-memory DMA/trampoline regions and other statically addressed state. */
    uint32_t protected_pages = (64 * 1024 * 1024) / PAGE_SIZE;
    if (protected_pages > TOTAL_PAGES) protected_pages = TOTAL_PAGES;
    for (uint32_t i = 0; i < protected_pages; i++) {
        bitmap_set(i);
        pmm_page_state[i] = PMM_PAGE_RESERVED;
    }
    last_allocated_page = protected_pages ? (protected_pages - 1U) : 0U;
    arkm_prod_state.boot_stage = ARKM_PROD_STAGE_MEMORY;
    log_telemetry(2, protected_pages);
}

uint32_t pmm_cache_slot(void) {
    return get_core_id() & 31U;
}

void pmm_cache_flush_slot(uint32_t slot) {
    if (slot >= 32U) return;
    uint64_t flags;
    arkm_lock_irqsave(&pmm_lock, &flags);
    while (pmm_cpu_cache_count[slot] > 0) {
        uint32_t idx = pmm_cpu_cache[slot][pmm_cpu_cache_count[slot] - 1U];
        pmm_cpu_cache_count[slot]--;
        if (idx < TOTAL_PAGES && pmm_page_state[idx] == PMM_PAGE_CACHED) {
            pmm_page_state[idx] = PMM_PAGE_FREE;
            bitmap_clear(idx);
        }
    }
    arkm_unlock_irqrestore(&pmm_lock, flags);
}

uint32_t pmm_cache_flush_all(void) {
    uint32_t flushed = 0U;
    uint64_t flags;
    arkm_lock_irqsave(&pmm_lock, &flags);
    for (uint32_t slot = 0U; slot < 32U; ++slot) {
        while (pmm_cpu_cache_count[slot] > 0U) {
            uint32_t idx = pmm_cpu_cache[slot][--pmm_cpu_cache_count[slot]];
            if (idx < TOTAL_PAGES && pmm_page_state[idx] == PMM_PAGE_CACHED) {
                pmm_page_state[idx] = PMM_PAGE_FREE;
                bitmap_clear(idx);
                flushed++;
            }
        }
    }
    arkm_unlock_irqrestore(&pmm_lock, flags);
    return flushed;
}

uint32_t pmm_pressure_level(void) {
    uint32_t used = get_used_ram_kb();
    uint32_t total = TOTAL_PAGES * (PAGE_SIZE / 1024U);
    if (!total) return 3U;
    uint32_t pct = (uint32_t)(((uint64_t)used * 100ULL) / total);
    if (pct >= 95U) return 3U;
    if (pct >= 85U) return 2U;
    if (pct >= 70U) return 1U;
    return 0U;
}

void* pmm_alloc_page() {
    uint32_t slot = pmm_cache_slot();
    uint64_t flags;

    arkm_lock_irqsave(&pmm_lock, &flags);
    if (slot < 32U && pmm_cpu_cache_count[slot] > 0U) {
        uint32_t idx = pmm_cpu_cache[slot][--pmm_cpu_cache_count[slot]];
        if (idx < TOTAL_PAGES && pmm_page_state[idx] == PMM_PAGE_CACHED) {
            pmm_page_state[idx] = PMM_PAGE_ALLOCATED;
            arkm_prod_state.pmm_cache_hits++;
            advanced_page_allocated(idx);
            last_allocated_page = idx;
            arkm_unlock_irqrestore(&pmm_lock, flags);
            return (void*)(uint64_t)(idx * PAGE_SIZE);
        }
    }
    arkm_prod_state.pmm_cache_misses++;
    arkm_unlock_irqrestore(&pmm_lock, flags);

    if (!check_memory_guardrail(1U)) {
        (void)pmm_cache_flush_all();
        /* Reclaim only pages whose advanced reference metadata says they
         * are unreferenced. Never terminate a service as an OOM shortcut. */
        (void)advanced_reclaim();
        if (!check_memory_guardrail(1U)) {
            __atomic_store_n(&arkm_oom_request_pending, 1U, __ATOMIC_RELEASE);
            arkm_prod_state.invariant_failures++;
            log_telemetry(9U, 0x504D4D4F4F4D0001ULL);
            return NULL;
        }
    }

    arkm_lock_irqsave(&pmm_lock, &flags);
    const uint32_t words = (TOTAL_PAGES + 63U) / 64U;
    const uint32_t start_page = (last_allocated_page + 1U) % TOTAL_PAGES;
    const uint32_t start_word = start_page / 64U;
    const uint32_t start_bit = start_page & 63U;

    /* Two-phase next-fit scan: ctzll finds free candidates in each 64-bit
     * bitmap word, and the page-state array remains the final authority. */
    for (uint32_t pass = 0U; pass < 2U; ++pass) {
        uint32_t begin = (pass == 0U) ? start_word : 0U;
        uint32_t end = (pass == 0U) ? words : (start_word + 1U);
        for (uint32_t w = begin; w < end; ++w) {
            uint64_t occupied = 0ULL;
            memcpy(&occupied, &memory_bitmap[w * 8U], sizeof(occupied));
            uint64_t candidates = ~occupied;
            if (pass == 0U && w == start_word && start_bit != 0U)
                candidates &= (~0ULL << start_bit);
            if (pass == 1U && w == start_word)
                candidates &= (start_bit == 0U) ? 0ULL : ((1ULL << start_bit) - 1ULL);

            while (candidates != 0ULL) {
                uint32_t bit = (uint32_t)__builtin_ctzll(candidates);
                candidates &= candidates - 1ULL;
                uint32_t idx = w * 64U + bit;
                if (idx >= TOTAL_PAGES) continue;
                if (pmm_page_state[idx] != PMM_PAGE_FREE || bitmap_test(idx))
                    continue;

                bitmap_set(idx);
                pmm_page_state[idx] = PMM_PAGE_ALLOCATED;
                advanced_page_allocated(idx);
                last_allocated_page = idx;
                log_telemetry(2U, (uint64_t)idx * PAGE_SIZE);
                arkm_unlock_irqrestore(&pmm_lock, flags);
                return (void*)((uint64_t)idx * PAGE_SIZE);
            }
        }
    }
    arkm_unlock_irqrestore(&pmm_lock, flags);
    return NULL;
}

void pmm_free_page(void* page) {
    if (!page) return;

    uint64_t addr = (uint64_t)page;
    if ((addr & (PAGE_SIZE - 1)) != 0) {
        arkm_prod_state.invalid_pointer_errors++;
        return;
    }

    uint64_t page_index64 = addr / PAGE_SIZE;
    if (page_index64 >= TOTAL_PAGES) {
        arkm_prod_state.invalid_pointer_errors++;
        return;
    }

    uint32_t page_index = (uint32_t)page_index64;
    uint32_t slot = pmm_cache_slot();
    uint64_t flags;
    arkm_lock_irqsave(&pmm_lock, &flags);

    if (pmm_page_state[page_index] == PMM_PAGE_RESERVED ||
        pmm_page_state[page_index] == PMM_PAGE_FREE ||
        pmm_page_state[page_index] == PMM_PAGE_CACHED) {
        arkm_prod_state.double_free_errors++;
        arkm_prod_state.invariant_failures++;
        log_telemetry(9, ((uint64_t)0xD0 << 56) | page_index);
        arkm_unlock_irqrestore(&pmm_lock, flags);
        return;
    }

    advanced_page_released(page_index);
    if (advanced_page_reference_count(page_index) != 0U) {
        /* Another COW/address-space reference still owns this physical frame. */
        arkm_unlock_irqrestore(&pmm_lock, flags);
        return;
    }

    if (slot < 32U && pmm_cpu_cache_count[slot] < PMM_CPU_CACHE_CAP) {
        pmm_cpu_cache[slot][pmm_cpu_cache_count[slot]++] = page_index;
        pmm_page_state[page_index] = PMM_PAGE_CACHED;
        /* Keep the bitmap set while cached so accounting cannot hand the page
         * to a second CPU before its owner reuses or flushes it. */
    } else {
        pmm_page_state[page_index] = PMM_PAGE_FREE;
        bitmap_clear(page_index);
    }

    arkm_unlock_irqrestore(&pmm_lock, flags);
}

void* pmm_alloc_contiguous_pages(uint32_t count) {
    if (count == 0U || count > TOTAL_PAGES) return NULL;
    if (!check_memory_guardrail(count)) {
        (void)pmm_cache_flush_all();
        (void)advanced_reclaim();
        if (!check_memory_guardrail(count)) return NULL;
    }

    uint64_t flags;
    arkm_lock_irqsave(&pmm_lock, &flags);
    uint32_t run = 0U;
    uint32_t start = 0U;
    for (uint32_t i = 0U; i < TOTAL_PAGES; ++i) {
        if (pmm_page_state[i] == PMM_PAGE_FREE && !bitmap_test(i)) {
            if (run == 0U) start = i;
            run++;
            if (run == count) {
                for (uint32_t j = 0U; j < count; ++j) {
                    uint32_t idx = start + j;
                    bitmap_set(idx);
                    pmm_page_state[idx] = PMM_PAGE_ALLOCATED;
                    advanced_page_allocated(idx);
                }
                last_allocated_page = start + count - 1U;
                arkm_unlock_irqrestore(&pmm_lock, flags);
                return (void*)((uint64_t)start * PAGE_SIZE);
            }
        } else {
            run = 0U;
        }
    }
    arkm_unlock_irqrestore(&pmm_lock, flags);
    return NULL;
}

void pmm_free_contiguous_pages(void* base, uint32_t count) {
    if (!base || !count) return;
    uint64_t address = (uint64_t)(uintptr_t)base;
    if ((address & (PAGE_SIZE - 1ULL)) ||
        count > (UINT64_MAX - address) / PAGE_SIZE ||
        address / PAGE_SIZE + count > TOTAL_PAGES) return;
    for (uint32_t i = 0U; i < count; ++i)
        pmm_free_page((void*)(uintptr_t)(address + (uint64_t)i * PAGE_SIZE));
}

void kmalloc_init() {
    void* initial_heap = pmm_alloc_page();
    /* Reserve all four heap pages from the PMM. Reserving only three while
     * advertising a four-page heap let the allocator hand the fourth page
     * to another subsystem, corrupting the heap tail. */
    pmm_alloc_page();
    pmm_alloc_page();
    pmm_alloc_page();
    if (!initial_heap) return;
    heap_head = (heap_block_t*)initial_heap;
    heap_head->size = (PAGE_SIZE * 4) - sizeof(heap_block_t);
    heap_head->is_free = 1; 
    heap_head->next = NULL;
    heap_head->canary = HEAP_CANARY; // Set initial canary
}

void* kmalloc(size_t size) {
    if (size == 0) return NULL;
    /* Reject sizes that would overflow the rounding below before rounding. */
    if (size > (size_t)-1 - sizeof(heap_block_t) - 8 - 7) return NULL;
    size = (size + 7) & ~7;
    uint64_t flags;
    arkm_lock_irqsave(&heap_lock, &flags);
    heap_block_t* curr = heap_head;
    while (curr) {
        if (curr->is_free && curr->size >= size) {
            if (curr->size > size + sizeof(heap_block_t) + 8) {
                heap_block_t* new_block = (heap_block_t*)((uint8_t*)curr + sizeof(heap_block_t) + size);
                new_block->size = curr->size - size - sizeof(heap_block_t);
                new_block->is_free = 1; 
                new_block->next = curr->next;
                new_block->canary = HEAP_CANARY;
                curr->size = size; 
                curr->next = new_block;
            }
            curr->is_free = 0; 
            curr->canary = HEAP_CANARY; // Set canary for allocated block
            arkm_unlock_irqrestore(&heap_lock, flags);
            return (void*)((uint8_t*)curr + sizeof(heap_block_t));
        }
        curr = curr->next;
    }
    arkm_unlock_irqrestore(&heap_lock, flags); 
    return NULL; 
}

void kfree(void* ptr) {
    if (!ptr) return;
    uint64_t flags;
    arkm_lock_irqsave(&heap_lock, &flags);
    heap_block_t* block = (heap_block_t*)((uint8_t*)ptr - sizeof(heap_block_t));
    if (block->canary != HEAP_CANARY) {
        // Memory corruption detected! Safely ignore the free to prevent a crash.
        arkm_unlock_irqrestore(&heap_lock, flags);
        return;
    }
    block->canary = 0; // Clear canary before marking free
    block->is_free = 1; 
    heap_block_t* curr = heap_head;
    while (curr) {
        if (curr->is_free && curr->next && curr->next->is_free) {
            curr->size += sizeof(heap_block_t) + curr->next->size;
            curr->next = curr->next->next;
            /* Stay on curr: the merged-in block may leave it adjacent to
             * another free block, which must be coalesced in the same pass. */
            continue;
        }
        curr = curr->next;
    }
    arkm_unlock_irqrestore(&heap_lock, flags);
}

void init_vmm_and_sandbox() {
    /*
     * The boot identity map uses 2-MiB PDEs. Clear U/S on those shared
     * kernel leaves before Aegis enables CR4.SMEP; otherwise the next kernel
     * instruction fetch faults because supervisor execution is coming from a
     * page marked user-accessible. Ring-3 mappings are installed explicitly
     * as 4-KiB user leaves in each application's private address space.
     */
    for (uint32_t i = 0; i < 512U; i++) {
        p2_table[i] &= ~(1ULL << 2);
    }

    user_pml4[0] = p4_table[0] | 0b111;
    user_pml4[3] = p4_table[3] | 0b111;
    user_pml4[1] = ((uint64_t)user_pdp) | 0b111;
    user_pdp[0]  = ((uint64_t)user_pd)  | 0b111;
    user_pd[0] = (uint64_t)pmm_alloc_page() | 0b10000111;
    __asm__ volatile("mov %0, %%cr3" : : "r"(user_pml4) : "memory");
}

void arkm_vmm_flush_if_active(uint64_t* pml4_base,
                                     uint64_t virt_addr,
                                     int split_huge) {
    uint64_t target_cr3 = (uint64_t)pml4_base & ~0xFFFULL;
    uint64_t active_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(active_cr3));
    if ((active_cr3 & ~0xFFFULL) == target_cr3) {
        (void)arkm_tlb_shootdown_cr3(target_cr3,
                                    split_huge ? UINT64_MAX : virt_addr);
    }
}

int vmm_is_mapped(uint64_t* pml4_base, uint64_t virt_addr) {
    uint64_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    uint64_t pdp_idx  = (virt_addr >> 30) & 0x1FF;
    uint64_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    uint64_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    if (!(pml4_base[pml4_idx] & 1)) return 0;
    uint64_t* pdp = (uint64_t*)(pml4_base[pml4_idx] & ~0xFFF);
    if (!(pdp[pdp_idx] & 1)) return 0;
    uint64_t* pd = (uint64_t*)(pdp[pdp_idx] & ~0xFFF);
    if (!(pd[pd_idx] & 1)) return 0;
    /* A present PS PDE maps the complete 2-MiB range; it is not a PT pointer. */
    if (pd[pd_idx] & (1ULL << 7)) return 1;
    uint64_t* pt = (uint64_t*)(pd[pd_idx] & ~0xFFF);
    return (pt[pt_idx] & 1);
}

void vmm_map_page(uint64_t* pml4_base, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags) {
    uint64_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    uint64_t pdp_idx  = (virt_addr >> 30) & 0x1FF;
    uint64_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    uint64_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    if (!(pml4_base[pml4_idx] & 1)) {
        uint64_t* new_pdp = (uint64_t*)pmm_alloc_page();
        if (!new_pdp) return;
        memset(new_pdp, 0, PAGE_SIZE);
        pml4_base[pml4_idx] = (uint64_t)new_pdp | 0x07;
    }
    if (flags & 0x04) pml4_base[pml4_idx] |= 0x04;

    uint64_t* pdp = (uint64_t*)(pml4_base[pml4_idx] & ~0xFFF);
    if (!(pdp[pdp_idx] & 1)) {
        uint64_t* new_pd = (uint64_t*)pmm_alloc_page();
        if (!new_pd) return;
        memset(new_pd, 0, PAGE_SIZE);
        pdp[pdp_idx] = (uint64_t)new_pd | 0x07;
    }
    if (flags & 0x04) pdp[pdp_idx] |= 0x04;

    uint64_t* pd = (uint64_t*)(pdp[pdp_idx] & ~0xFFF);
    int split_huge = 0;

    /*
     * Split an inherited 2-MiB identity-map leaf before treating the PDE as
     * a page-table pointer. Preserve its physical range and relevant leaf
     * flags, but keep inherited kernel leaves supervisor-only. The selected
     * 4-KiB page receives the caller's permissions below.
     */
    if ((pd[pd_idx] & 1ULL) && (pd[pd_idx] & (1ULL << 7))) {
        uint64_t huge_pde = pd[pd_idx];
        uint64_t huge_base = huge_pde & 0x000FFFFFFFE00000ULL;
        uint64_t leaf_flags = huge_pde & 0x800000000000017FULL;
        leaf_flags &= ~(1ULL << 2); /* inherited kernel pages stay supervisor-only */
        if (huge_pde & (1ULL << 12)) leaf_flags |= (1ULL << 7); /* large-page PAT -> PTE PAT */

        uint64_t* new_pt = (uint64_t*)pmm_alloc_page();
        if (!new_pt) return;
        for (uint64_t i = 0; i < 512U; i++) {
            new_pt[i] = (huge_base + (i * PAGE_SIZE)) | leaf_flags;
        }
        pd[pd_idx] = (uint64_t)new_pt | 0x07ULL;
        split_huge = 1;
    } else if (!(pd[pd_idx] & 1ULL)) {
        uint64_t* new_pt = (uint64_t*)pmm_alloc_page();
        if (!new_pt) return;
        memset(new_pt, 0, PAGE_SIZE);
        pd[pd_idx] = (uint64_t)new_pt | 0x07;
    }

    /* The PT pointer and the selected leaf must both permit Ring-3 access. */
    if (flags & 0x04) pd[pd_idx] |= 0x04;
    uint64_t* pt = (uint64_t*)(pd[pd_idx] & ~0xFFF);
    pt[pt_idx] = (phys_addr & ~0xFFFULL) | (flags & 0x8000000000000FFFULL) | 0x1ULL;
    arkm_vmm_flush_if_active(pml4_base, virt_addr, split_huge);
}

uint64_t* app_vmm_create_address_space(void) {
    uint64_t* app_pml4 = (uint64_t*)pmm_alloc_page();
    uint64_t* app_pdp0 = (uint64_t*)pmm_alloc_page();
    uint64_t* app_pd0  = (uint64_t*)pmm_alloc_page();
    uint64_t* app_pd1  = (uint64_t*)pmm_alloc_page();
    if (!app_pml4 || !app_pdp0 || !app_pd0 || !app_pd1) {
        if (app_pd1) pmm_free_page(app_pd1);
        if (app_pd0) pmm_free_page(app_pd0);
        if (app_pdp0) pmm_free_page(app_pdp0);
        if (app_pml4) pmm_free_page(app_pml4);
        return NULL;
    }

    memset(app_pml4, 0, PAGE_SIZE);
    memset(app_pdp0, 0, PAGE_SIZE);

    /* PDP[0] and PDP[1] are private: AEGIS_USER_TOP is 2 GiB, and user
     * mappings must never mutate the kernel's shared identity page directory. */
    memcpy(app_pd0, p2_table, PAGE_SIZE);
    for (uint32_t i = 0U; i < 512U; ++i)
        app_pd0[i] &= ~(1ULL << 2);

    if (p3_table[1] & 1ULL) {
        uint64_t* inherited_pd1 = (uint64_t*)(p3_table[1] & ~0xFFFULL);
        memcpy(app_pd1, inherited_pd1, PAGE_SIZE);
        for (uint32_t i = 0U; i < 512U; ++i)
            app_pd1[i] &= ~(1ULL << 2);
    } else {
        memset(app_pd1, 0, PAGE_SIZE);
    }

    app_pdp0[0] = (uint64_t)app_pd0 | 0x07ULL;
    app_pdp0[1] = (uint64_t)app_pd1 | 0x07ULL;

    /* Preserve the shared supervisor-only low MMIO identity windows above
     * 2 GiB: 2-3 GiB (PDP[2]), 3-4 GiB (PDP[3], including the Local APIC at
     * 0xFEE00000 and IOAPIC) and 4-5 GiB (PDP[4], PCI ECAM).  Kernel code
     * running under a process CR3 (interrupt handlers, scheduler EOI, TLB
     * shootdowns) still needs these mappings, while user mappings are capped
     * at AEGIS_USER_TOP (2 GiB) and never modify these shared entries. */
    for (uint32_t i = 2U; i <= 4U; ++i)
        app_pdp0[i] = p3_table[i] & ~0x04ULL;

    app_pml4[0] = (uint64_t)app_pdp0 | 0x07ULL;

    /* Higher-half mappings remain shared, supervisor-owned roots. */
    for (uint32_t i = 1U; i < 512U; ++i)
        app_pml4[i] = user_pml4[i];

    return app_pml4;
}

int app_vmm_user_page_mapped(uint64_t* pml4_base, uint64_t virt_addr) {
    /* User mappings are confined below AEGIS_USER_TOP (2 GiB).  In
     * particular, never let a malformed ELF/VM request set U/S on one of the
     * shared higher-half PML4 entries. */
    if (!pml4_base || virt_addr >= AEGIS_USER_TOP) return 0;
    uint64_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    uint64_t pdp_idx  = (virt_addr >> 30) & 0x1FF;
    uint64_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    uint64_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    if (!(pml4_base[pml4_idx] & 1)) return 0;
    if (!(pml4_base[pml4_idx] & 0x4ULL)) return 0;
    uint64_t* pdp = (uint64_t*)(pml4_base[pml4_idx] & ~0xFFFULL);
    if (!(pdp[pdp_idx] & 1)) return 0;
    if (!(pdp[pdp_idx] & 0x4ULL)) return 0;
    uint64_t* pd = (uint64_t*)(pdp[pdp_idx] & ~0xFFFULL);
    if (!(pd[pd_idx] & 1)) return 0;

    if (pd[pd_idx] & (1ULL << 7)) return 0; /* supervisor-only 2 MiB leaf */

    uint64_t* pt = (uint64_t*)(pd[pd_idx] & ~0xFFFULL);
    uint64_t pte = pt[pt_idx];
    return ((pte & 0x1ULL) != 0) && ((pte & 0x4ULL) != 0);
}

int app_vmm_map_user_page(uint64_t* pml4_base,
                                 uint64_t virt_addr,
                                 uint64_t phys_addr,
                                 uint64_t flags) {
    if (!pml4_base || virt_addr >= AEGIS_USER_TOP ||
        (virt_addr & (PAGE_SIZE - 1ULL)) != 0ULL ||
        (phys_addr & (PAGE_SIZE - 1ULL)) != 0ULL ||
        phys_addr >= (uint64_t)TOTAL_PAGES * PAGE_SIZE)
        return 0;
    uint64_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    uint64_t pdp_idx  = (virt_addr >> 30) & 0x1FF;
    uint64_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    uint64_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    if (!(pml4_base[pml4_idx] & 1)) {
        uint64_t* new_pdp = (uint64_t*)pmm_alloc_page();
        if (!new_pdp) return 0;
        memset(new_pdp, 0, PAGE_SIZE);
        pml4_base[pml4_idx] = (uint64_t)new_pdp | 0x07ULL;
    }

    uint64_t* pdp = (uint64_t*)(pml4_base[pml4_idx] & ~0xFFFULL);
    if (!(pdp[pdp_idx] & 1)) {
        uint64_t* new_pd = (uint64_t*)pmm_alloc_page();
        if (!new_pd) return 0;
        memset(new_pd, 0, PAGE_SIZE);
        pdp[pdp_idx] = (uint64_t)new_pd | 0x07ULL;
    }

    /* A user leaf requires U/S=1 through all upper levels. */
    pml4_base[pml4_idx] |= 0x04ULL;
    pdp[pdp_idx] |= 0x04ULL;

    uint64_t* pd = (uint64_t*)(pdp[pdp_idx] & ~0xFFFULL);
    int split_huge = 0;

    if ((pd[pd_idx] & 1ULL) && (pd[pd_idx] & (1ULL << 7))) {
        uint64_t huge_pde = pd[pd_idx];
        uint64_t huge_base = huge_pde & 0x000FFFFFFFE00000ULL;
        uint64_t leaf_flags = huge_pde & 0x800000000000017FULL;
        leaf_flags &= ~(1ULL << 2); /* inherited kernel pages stay supervisor-only */
        if (huge_pde & (1ULL << 12)) leaf_flags |= (1ULL << 7); /* large-page PAT -> PTE PAT */
        uint64_t* new_pt = (uint64_t*)pmm_alloc_page();
        if (!new_pt) return 0;

        /* Preserve the inherited 2-MiB mapping as supervisor-only 4-KiB leaves. */
        for (uint64_t i = 0; i < 512U; i++) {
            new_pt[i] = (huge_base + (i * PAGE_SIZE)) | leaf_flags;
        }

        pd[pd_idx] = (uint64_t)new_pt | 0x07ULL;
        split_huge = 1;
    } else if (!(pd[pd_idx] & 1ULL)) {
        uint64_t* new_pt = (uint64_t*)pmm_alloc_page();
        if (!new_pt) return 0;
        memset(new_pt, 0, PAGE_SIZE);
        pd[pd_idx] = (uint64_t)new_pt | 0x07ULL;
    }

    uint64_t* pt = (uint64_t*)(pd[pd_idx] & ~0xFFFULL);
    pt[pt_idx] = (phys_addr & ~0xFFFULL) |
                 (flags & 0x8000000000000FFFULL) | 0x01ULL | 0x04ULL;
    arkm_vmm_flush_if_active(pml4_base, virt_addr, split_huge);
    return 1;
}

int app_vmm_user_page_writable(uint64_t* pml4_base, uint64_t virt_addr) {
    if (!pml4_base || virt_addr >= AEGIS_USER_TOP) return 0;
    uint64_t pml4_idx = (virt_addr >> 39) & 0x1FFULL;
    uint64_t pdp_idx  = (virt_addr >> 30) & 0x1FFULL;
    uint64_t pd_idx   = (virt_addr >> 21) & 0x1FFULL;
    uint64_t pt_idx   = (virt_addr >> 12) & 0x1FFULL;
    uint64_t e = pml4_base[pml4_idx];
    if ((e & 0x7ULL) != 0x7ULL) return 0;
    uint64_t* pdp = (uint64_t*)(e & ~0xFFFULL);
    e = pdp[pdp_idx];
    if ((e & 0x7ULL) != 0x7ULL || (e & (1ULL << 7))) return 0;
    uint64_t* pd = (uint64_t*)(e & ~0xFFFULL);
    e = pd[pd_idx];
    if ((e & 0x7ULL) != 0x7ULL || (e & (1ULL << 7))) return 0;
    uint64_t* pt = (uint64_t*)(e & ~0xFFFULL);
    e = pt[pt_idx];
    return (e & 0x7ULL) == 0x7ULL;
}

void advanced_page_allocated(uint32_t page_index) {
    if (page_index >= ADV_PAGE_META_COUNT) return;
    __atomic_store_n(&advanced_page_meta[page_index].refcount, 1U, __ATOMIC_RELEASE);
    __atomic_store_n(&advanced_page_meta[page_index].numa_node, (uint16_t)(get_core_id() % 4), __ATOMIC_RELAXED);
    __atomic_store_n(&advanced_page_meta[page_index].flags, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&advanced_page_meta[page_index].last_used, timer_ticks, __ATOMIC_RELAXED);
}

void advanced_page_released(uint32_t page_index) {
    if (page_index >= ADV_PAGE_META_COUNT) return;
    uint32_t refs = __atomic_load_n(&advanced_page_meta[page_index].refcount, __ATOMIC_ACQUIRE);
    while (refs != 0U &&
           !__atomic_compare_exchange_n(&advanced_page_meta[page_index].refcount,
                                        &refs, refs - 1U, 1,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) { }
    __atomic_store_n(&advanced_page_meta[page_index].last_used, timer_ticks, __ATOMIC_RELAXED);
}

uint32_t advanced_page_reference_count(uint32_t page_index) {
    if (page_index >= ADV_PAGE_META_COUNT) return 0U;
    return __atomic_load_n(&advanced_page_meta[page_index].refcount, __ATOMIC_ACQUIRE);
}

int arkm_xvm_walk(uint64_t* pml4, uint64_t va, uint64_t** out_pte) {
    if (!pml4 || !out_pte) return 0;
    uint64_t a = (va >> 39) & 0x1FFULL;
    uint64_t b = (va >> 30) & 0x1FFULL;
    uint64_t c = (va >> 21) & 0x1FFULL;
    uint64_t d = (va >> 12) & 0x1FFULL;
    if (!(pml4[a] & 1ULL)) return 0;
    uint64_t* pdp = (uint64_t*)(pml4[a] & ~0xFFFULL);
    if (!(pdp[b] & 1ULL)) return 0;
    uint64_t* pd = (uint64_t*)(pdp[b] & ~0xFFFULL);
    if (!(pd[c] & 1ULL) || (pd[c] & ARKM_XVM_PS)) return 0;
    uint64_t* pt = (uint64_t*)(pd[c] & ~0xFFFULL);
    *out_pte = &pt[d];
    return 1;
}

int arkm_xvm_gap(uint64_t* out_addr, uint64_t length) {
    uint64_t base = 0x20000000ULL;
    uint64_t limit = 0x70000000ULL;
    uint64_t candidate = base;
    for (;;) {
        uint64_t next = limit;
        for (uint32_t i = 0; i < ARKM6_MAX_VM_AREAS; i++) {
            if (!arkm6_vm_areas[i].active) continue;
            uint64_t s = arkm6_vm_areas[i].virt;
            uint64_t e = s + arkm6_vm_areas[i].length;
            if (e <= candidate) continue;
            if (s < next) next = s;
        }
        if (candidate + length <= next && candidate + length <= limit) {
            *out_addr = candidate;
            return 1;
        }
        if (next <= candidate || next >= limit) return 0;
        candidate = (next + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    }
}

uint64_t arkm_xvm_unmap_pages(uint64_t cr3, uint64_t start, uint64_t end) {
    uint64_t released_pages = 0U;
    for (uint64_t va = start; va < end; va += PAGE_SIZE) {
        uint64_t* pte = NULL;
        if (!arkm_xvm_walk((uint64_t*)cr3, va, &pte)) continue;
        uint64_t old = *pte;
        if (!(old & ARKM_XVM_PRESENT)) continue;
        uint64_t phys = old & 0x000FFFFFFFFFF000ULL;
        *pte = 0;
        __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
        if (!(old & ARKM_XVM_PS)) { pmm_free_page((void*)phys); released_pages++; }
    }
    return released_pages;
}

uint64_t arkm_xvm_map(uint64_t addr, uint64_t length, uint32_t prot, uint32_t flags) {
    if (!length || length > (32ULL * 1024ULL * 1024ULL)) return (uint64_t)-1;
    if ((prot & 0x2U) && (prot & 0x4U)) return (uint64_t)-1;
    if (!(arkm6_caps_allow(ARKM6_CAP_VM))) return (uint64_t)-1;
    uint64_t pages = (length + PAGE_SIZE - 1ULL) / PAGE_SIZE;
    length = pages * PAGE_SIZE;
    uint64_t cr3 = arkm_x8_swap_context_cr3();
    if (!cr3) return (uint64_t)-1;
    arkm6_process_t* p = arkm6_current_process();
    uint32_t owner_pid = p ? p->pid : arkm6_current_pid_fast();
    uint32_t owner_generation = p ? p->identity_generation : arkm_rm_generation_for_pid(owner_pid);
    if (!owner_pid || !owner_generation ||
        !arkm_rm_reserve_identity(owner_pid, owner_generation, ARKM_RM_MEMORY, length)) return (uint64_t)-1;
    if (arkm_x7_vm_map_charge(cr3, pages) == (uint64_t)-1) {
        arkm_rm_cancel(owner_pid, ARKM_RM_MEMORY, length);
        return (uint64_t)-1;
    }
    if ((flags & ARKM_X_VM_HUGE_FLAG) && pages >= 512U && !(addr & 0x1FFFFFULL)) {
        if (addr == 0) {
            arkm_x7_vm_unmap_release(cr3, pages);
            arkm_rm_cancel(owner_pid, ARKM_RM_MEMORY, length);
            return (uint64_t)-1;
        }
        uint64_t hp = arkm_xhuge_map(addr, prot, flags);
        if (hp != (uint64_t)-1) {
            arkm_rm_commit(owner_pid, ARKM_RM_MEMORY, length);
            if (p) { p->vm_bytes += length; if (p->vm_bytes > p->vm_peak) p->vm_peak = p->vm_bytes; }
            return hp;
        }
    }
    if (addr == 0) {
        if (!arkm_xvm_gap(&addr, length)) {
            arkm_x7_vm_unmap_release(cr3, pages);
            arkm_rm_cancel(owner_pid, ARKM_RM_MEMORY, length);
            return (uint64_t)-1;
        }
    }
    addr &= ~(PAGE_SIZE - 1ULL);
    if (!arkm_x_vm_range_safe(addr, length)) {
        arkm_x7_vm_unmap_release(cr3, pages);
        arkm_rm_cancel(owner_pid, ARKM_RM_MEMORY, length);
        return (uint64_t)-1;
    }
    uint64_t mapped = 0;
    for (uint64_t i = 0; i < pages; i++) {
        uint64_t va = addr + i * PAGE_SIZE;
        if (app_vmm_user_page_mapped((uint64_t*)cr3, va)) { arkm_xvm_unmap_pages(cr3, addr, va); arkm_x7_vm_unmap_release(cr3, mapped); arkm_rm_cancel(owner_pid, ARKM_RM_MEMORY, length); return (uint64_t)-1; }
        void* page = pmm_alloc_page();
        if (!page) { arkm_xvm_unmap_pages(cr3, addr, va); arkm_x7_vm_unmap_release(cr3, mapped); arkm_rm_cancel(owner_pid, ARKM_RM_MEMORY, length); return (uint64_t)-1; }
        uint64_t pte_flags = ARKM_XVM_PRESENT | ARKM_XVM_USER;
        if (prot & 0x2U) pte_flags |= ARKM_XVM_WRITE;
        if (!(prot & 0x4U) && aegis_nxe_enabled) pte_flags |= ARKM_XVM_NX;
        if (!app_vmm_map_user_page((uint64_t*)cr3, va, (uint64_t)page, pte_flags)) {
            pmm_free_page(page); arkm_xvm_unmap_pages(cr3, addr, va); arkm_x7_vm_unmap_release(cr3, mapped); arkm_rm_cancel(owner_pid, ARKM_RM_MEMORY, length); return (uint64_t)-1;
        }
        memset(page, 0, PAGE_SIZE);
        mapped++;
    }
    for (uint32_t i = 0; i < ARKM6_MAX_VM_AREAS; i++) {
        if (!arkm6_vm_areas[i].active) {
            memset(&arkm6_vm_areas[i], 0, sizeof(arkm6_vm_areas[i]));
            arkm6_vm_areas[i].active = 1;
            arkm6_vm_areas[i].virt = addr;
            arkm6_vm_areas[i].length = length;
            arkm6_vm_areas[i].pages = mapped;
            arkm6_vm_areas[i].prot = prot;
            arkm6_vm_areas[i].flags = flags;
            arkm6_vm_areas[i].owner_pid = p ? p->pid : 1U;
            if (p) { p->vm_bytes += length; if (p->vm_bytes > p->vm_peak) p->vm_peak = p->vm_bytes; }
            arkm_rm_commit(owner_pid, ARKM_RM_MEMORY, length);
            arkm6_event_push(ARKM6_EVT_VM, addr, length);
            arkm6_audit_record(ARKM6_EVT_VM, 0x3010U, addr, length);
            return addr;
        }
    }
    arkm_xvm_unmap_pages(cr3, addr, addr + length);
    arkm_x7_vm_unmap_release(cr3, mapped);
    arkm_rm_cancel(owner_pid, ARKM_RM_MEMORY, length);
    return (uint64_t)-1;
}

int arkm_xvm_unmap(uint64_t addr, uint64_t length) {
    if (!arkm6_caps_allow(ARKM6_CAP_VM) || !length) return -1;
    addr &= ~(PAGE_SIZE - 1ULL);
    length = (length + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    if (!arkm_x_vm_range_safe(addr, length)) return -1;
    uint64_t cr3 = arkm_x8_swap_context_cr3();
    if (!cr3) return -1;
    uint64_t end = addr + length;
    uint64_t released_pages = arkm_xvm_unmap_pages(cr3, addr, end);
    if (released_pages) arkm_x7_vm_unmap_release(cr3, released_pages);
    arkm6_process_t* p = arkm6_current_process();
    uint32_t owner_pid = p ? p->pid : arkm6_current_pid_fast();
    uint32_t owner_generation = p ? p->identity_generation : arkm_rm_generation_for_pid(owner_pid);
    if (released_pages && owner_pid && owner_generation)
        arkm_rm_release_identity(owner_pid, owner_generation, ARKM_RM_MEMORY,
                                 released_pages * PAGE_SIZE);
    for (uint32_t i = 0; i < ARKM6_MAX_VM_AREAS; i++) {
        arkm6_vm_area_t* a = &arkm6_vm_areas[i];
        if (!a->active || a->virt >= end || a->virt + a->length <= addr) continue;
        uint64_t as = a->virt, ae = as + a->length;
        if (addr <= as && end >= ae) {
            if (p && p->vm_bytes >= a->length) p->vm_bytes -= a->length;
            memset(a, 0, sizeof(*a));
        } else if (addr <= as) {
            uint64_t cut = end - as;
            a->virt = end;
            a->length = ae - end;
            a->pages = a->length / PAGE_SIZE;
            if (p && p->vm_bytes >= cut) p->vm_bytes -= cut;
        } else if (end >= ae) {
            uint64_t cut = ae - addr;
            a->length = addr - as;
            a->pages = a->length / PAGE_SIZE;
            if (p && p->vm_bytes >= cut) p->vm_bytes -= cut;
        } else {
            for (uint32_t j = 0; j < ARKM6_MAX_VM_AREAS; j++) {
                if (arkm6_vm_areas[j].active) continue;
                arkm6_vm_areas[j] = *a;
                arkm6_vm_areas[j].virt = end;
                arkm6_vm_areas[j].length = ae - end;
                arkm6_vm_areas[j].pages = arkm6_vm_areas[j].length / PAGE_SIZE;
                a->length = addr - as;
                a->pages = a->length / PAGE_SIZE;
                if (p && p->vm_bytes >= length) p->vm_bytes -= length;
                break;
            }
        }
    }
    arkm6_event_push(ARKM6_EVT_VM, addr, length);
    arkm6_audit_record(ARKM6_EVT_VM, 0x3011U, addr, length);
    return 0;
}

int arkm_xvm_protect(uint64_t addr, uint64_t length, uint32_t prot) {
    if (!arkm6_caps_allow(ARKM6_CAP_VM) || !length) return -1;
    if ((prot & 0x2U) && (prot & 0x4U)) return -1;
    addr &= ~(PAGE_SIZE - 1ULL);
    length = (length + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    if (!arkm_x_vm_range_safe(addr, length)) return -1;
    uint64_t end = addr + length;
    for (uint64_t va = addr; va < end; va += PAGE_SIZE) {
        uint64_t* pte = NULL;
        if (!arkm_xvm_walk((uint64_t*)app_context.cr3, va, &pte)) return -1;
        uint64_t x = *pte;
        if (!(x & ARKM_XVM_PRESENT)) return -1;
        x &= ~(ARKM_XVM_WRITE | ARKM_XVM_NX);
        x |= ARKM_XVM_USER;
        if (prot & 0x2U) x |= ARKM_XVM_WRITE;
        if (!(prot & 0x4U) && aegis_nxe_enabled) x |= ARKM_XVM_NX;
        *pte = x;
        if (!arkm_tlb_shootdown_cr3(app_context.cr3, va)) return -1;
    }
    for (uint32_t i = 0; i < ARKM6_MAX_VM_AREAS; i++) {
        if (!arkm6_vm_areas[i].active) continue;
        if (arkm6_vm_areas[i].virt <= addr && arkm6_vm_areas[i].virt + arkm6_vm_areas[i].length >= end)
            arkm6_vm_areas[i].prot = prot;
    }
    arkm6_audit_record(ARKM6_EVT_VM, 0x3012U, addr, prot);
    return 0;
}

uint64_t arkm_xhuge_map(uint64_t virt, uint32_t prot, uint32_t flags) {
    (void)flags;
    if ((virt & 0x1FFFFFULL) || virt < 0x20000000ULL || virt + 0x200000ULL > 0x70000000ULL) return (uint64_t)-1;
    if ((prot & 0x2U) && (prot & 0x4U)) return (uint64_t)-1;
    for (uint32_t i = 0; i < ARKM_X_HUGE_AREAS; i++) if (arkm_x_huge_areas[i].active && arkm_x_huge_areas[i].virt == virt) return (uint64_t)-1;
    uint64_t phys = arkm_x_alloc_contiguous_aligned(512U, 512U);
    if (!phys || (phys & 0x1FFFFFULL)) return (uint64_t)-1;
    uint64_t* pml4 = (uint64_t*)app_context.cr3;
    if (!pml4) { arkm_x_free_contiguous(phys, 512U); return (uint64_t)-1; }
    uint64_t pi = (virt >> 39) & 0x1FFULL;
    uint64_t di = (virt >> 30) & 0x1FFULL;
    uint64_t ti = (virt >> 21) & 0x1FFULL;
    if (!(pml4[pi] & 1ULL)) {
        uint64_t* p = (uint64_t*)pmm_alloc_page(); if (!p) { arkm_x_free_contiguous(phys,512U); return (uint64_t)-1; }
        memset(p,0,PAGE_SIZE); pml4[pi] = (uint64_t)p | 0x07ULL;
    }
    pml4[pi] |= 0x04ULL;
    uint64_t* pdp = (uint64_t*)(pml4[pi] & ~0xFFFULL);
    if (!(pdp[di] & 1ULL)) {
        uint64_t* p = (uint64_t*)pmm_alloc_page(); if (!p) { arkm_x_free_contiguous(phys,512U); return (uint64_t)-1; }
        memset(p,0,PAGE_SIZE); pdp[di] = (uint64_t)p | 0x07ULL;
    }
    pdp[di] |= 0x04ULL;
    uint64_t* pd = (uint64_t*)(pdp[di] & ~0xFFFULL);
    uint64_t pf = ARKM_XVM_PRESENT | ARKM_XVM_PS | ARKM_XVM_USER;
    if (prot & 0x2U) pf |= ARKM_XVM_WRITE;
    if (!(prot & 0x4U) && aegis_nxe_enabled) pf |= ARKM_XVM_NX;
    pd[ti] = phys | pf;
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    for (uint32_t i = 0; i < ARKM_X_HUGE_AREAS; i++) if (!arkm_x_huge_areas[i].active) {
        arkm_x_huge_areas[i].active = 1;
        arkm_x_huge_areas[i].virt = virt;
        arkm_x_huge_areas[i].phys = phys;
        arkm_x_huge_areas[i].pages = 512U;
        arkm_x_huge_areas[i].owner_pid = arkm6_current_pid_fast();
        arkm_x_huge_areas[i].owner_generation = arkm_rm_generation_for_pid(arkm_x_huge_areas[i].owner_pid);
        arkm_x_huge_areas[i].prot = prot;
        arkm_x_huge_areas[i].flags = flags;
        return virt;
    }
    pd[ti] = 0;
    arkm_x_free_contiguous(phys,512U);
    return (uint64_t)-1;
}

int arkm_xhuge_unmap(uint64_t virt) {
    if (virt & 0x1FFFFFULL) return -1;
    uint64_t pi=(virt>>39)&0x1FFULL, di=(virt>>30)&0x1FFULL, ti=(virt>>21)&0x1FFULL;
    uint64_t* pml4=(uint64_t*)app_context.cr3;
    if (!pml4 || !(pml4[pi]&1ULL)) return -1;
    uint64_t* pdp=(uint64_t*)(pml4[pi]&~0xFFFULL);
    if (!(pdp[di]&1ULL)) return -1;
    uint64_t* pd=(uint64_t*)(pdp[di]&~0xFFFULL);
    uint64_t e=pd[ti];
    if (!(e&ARKM_XVM_PRESENT) || !(e&ARKM_XVM_PS)) return -1;
    for (uint32_t i=0;i<ARKM_X_HUGE_AREAS;i++) if (arkm_x_huge_areas[i].active && arkm_x_huge_areas[i].virt==virt) {
        uint64_t phys=arkm_x_huge_areas[i].phys;
        pd[ti]=0;
        arkm_x_huge_areas[i].active=0;
        arkm_x_free_contiguous(phys,512U);
        uint32_t owner_pid = arkm_x_huge_areas[i].owner_pid;
        uint32_t owner_generation = arkm_x_huge_areas[i].owner_generation;
        arkm_rm_release_identity(owner_pid, owner_generation, ARKM_RM_MEMORY,
                                 512ULL * PAGE_SIZE);
        arkm6_process_t* owner = arkm6_find_process(owner_pid);
        if (owner && owner->vm_bytes >= 512ULL * PAGE_SIZE) owner->vm_bytes -= 512ULL * PAGE_SIZE;
        __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
        return 0;
    }
    return -1;
}

int arkm_xdma_map(uint64_t phys, uint32_t length, uint32_t flags_in, uint64_t device) {
    /* This public resource-manager API is still a software ownership registry.
     * The hardware IOMMU domain mapper above is used only by kernel drivers;
     * Ring-3 callers cannot create a mapping and mistake this registry for
     * enforced device isolation. */
    if (aegis_currently_ring3()) {
        __atomic_fetch_add(&arkm_prod_state.aegis_rejections, 1U, __ATOMIC_RELAXED);
        __atomic_fetch_add(&arkm_prod_state.syscall_denials, 1U, __ATOMIC_RELAXED);
        return -1;
    }
    if (!length || !device || (flags_in & ~0x3U) != 0U ||
        (phys & (PAGE_SIZE - 1ULL)) || length > (16U*1024U*1024U)) return -1;
    uint64_t end=phys+(uint64_t)length-1ULL;
    if (end<phys || end >= (uint64_t)TOTAL_PAGES*PAGE_SIZE) return -1;
    uint32_t first=(uint32_t)(phys/PAGE_SIZE), pages=(length+PAGE_SIZE-1U)/PAGE_SIZE;
    for (uint32_t i=0;i<pages;i++) if (pmm_page_state[first+i] != PMM_PAGE_ALLOCATED) return -1;
    uint32_t owner_pid = arkm6_current_pid_fast();
    uint32_t owner_generation = owner_pid ? arkm_rm_generation_for_pid(owner_pid) : 0U;
    if (!owner_pid || !owner_generation ||
        !arkm_rm_reserve_identity(owner_pid, owner_generation, ARKM_RM_DMA, 1U)) return -1;
    uint64_t irq; arkm_lock_irqsave(&arkm_x_dma_lock,&irq);
    /* A physical range may not be concurrently exposed to two device IDs.
     * This is not an IOMMU substitute, but prevents software ownership aliasing. */
    for (uint32_t i=0;i<ARKM_X_DMA_SLOTS;i++) {
        arkm_x_dma_slot_t* live = &arkm_x_dma_slots[i];
        if (!live->active) continue;
        uint64_t live_end = live->phys + (uint64_t)live->length;
        uint64_t new_end = phys + (uint64_t)length;
        if (live_end < live->phys || new_end < phys ||
            (phys < live_end && live->phys < new_end)) {
            arkm_unlock_irqrestore(&arkm_x_dma_lock,irq);
            arkm_rm_cancel_identity(owner_pid, owner_generation, ARKM_RM_DMA, 1U);
            return -1;
        }
    }
    for (uint32_t i=0;i<ARKM_X_DMA_SLOTS;i++) if (!arkm_x_dma_slots[i].active) {
        memset(&arkm_x_dma_slots[i], 0, sizeof(arkm_x_dma_slots[i]));
        arkm_x_dma_slots[i].active=1; arkm_x_dma_slots[i].phys=phys; arkm_x_dma_slots[i].length=length; arkm_x_dma_slots[i].flags=flags_in; arkm_x_dma_slots[i].device=device;
        arkm_x_dma_slots[i].owner_pid=owner_pid;
        arkm_x_dma_slots[i].owner_generation=owner_generation;
        arkm_unlock_irqrestore(&arkm_x_dma_lock,irq);
        arkm_rm_commit_identity(owner_pid, owner_generation, ARKM_RM_DMA, 1U);
        return (int)i;
    }
    arkm_unlock_irqrestore(&arkm_x_dma_lock,irq);
    arkm_rm_cancel_identity(owner_pid, owner_generation, ARKM_RM_DMA, 1U);
    return -1;
}

int arkm_xdma_unmap_identity(int slot, uint32_t expected_pid,
                                    uint32_t expected_generation) {
    if (slot < 0 || (uint32_t)slot >= ARKM_X_DMA_SLOTS ||
        !expected_pid || !expected_generation) return -1;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_x_dma_lock, &irq);
    arkm_x_dma_slot_t* entry = &arkm_x_dma_slots[slot];
    if (!entry->active || entry->owner_pid != expected_pid ||
        entry->owner_generation != expected_generation) {
        arkm_unlock_irqrestore(&arkm_x_dma_lock, irq);
        return -1;
    }
    entry->closing = 1U;
    if (entry->in_flight != 0U) {
        /* Keep the mapping pinned until the device completion path calls end. */
        arkm_unlock_irqrestore(&arkm_x_dma_lock, irq);
        return -2;
    }
    memset(entry, 0, sizeof(*entry));
    arkm_unlock_irqrestore(&arkm_x_dma_lock, irq);
    arkm_rm_release_identity(expected_pid, expected_generation, ARKM_RM_DMA, 1U);
    return 0;
}

int arkm_xdma_begin_transfer(int slot, uint32_t pid, uint32_t generation) {
    if (slot < 0 || (uint32_t)slot >= ARKM_X_DMA_SLOTS || !pid || !generation)
        return 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_x_dma_lock, &irq);
    arkm_x_dma_slot_t* entry = &arkm_x_dma_slots[slot];
    int ok = entry->active && !entry->closing &&
             entry->owner_pid == pid && entry->owner_generation == generation &&
             entry->in_flight != UINT16_MAX;
    if (ok) entry->in_flight++;
    arkm_unlock_irqrestore(&arkm_x_dma_lock, irq);
    return ok;
}

int arkm_xdma_end_transfer(int slot, uint32_t pid, uint32_t generation) {
    if (slot < 0 || (uint32_t)slot >= ARKM_X_DMA_SLOTS || !pid || !generation)
        return 0;
    int released = 0;
    uint64_t irq;
    arkm_lock_irqsave(&arkm_x_dma_lock, &irq);
    arkm_x_dma_slot_t* entry = &arkm_x_dma_slots[slot];
    if (!entry->active || entry->owner_pid != pid ||
        entry->owner_generation != generation || entry->in_flight == 0U) {
        arkm_unlock_irqrestore(&arkm_x_dma_lock, irq);
        return 0;
    }
    entry->in_flight--;
    if (entry->closing && entry->in_flight == 0U) {
        memset(entry, 0, sizeof(*entry));
        released = 1;
    }
    arkm_unlock_irqrestore(&arkm_x_dma_lock, irq);
    if (released) arkm_rm_release_identity(pid, generation, ARKM_RM_DMA, 1U);
    return 1;
}

int arkm_xdma_unmap(int slot) {
    uint32_t pid = arkm6_current_pid_fast();
    uint32_t generation = arkm_rm_generation_for_pid(pid);
    return arkm_xdma_unmap_identity(slot, pid, generation);
}

void arkm_xdma_cleanup_owner(uint32_t pid, uint32_t generation) {
    if (!pid || !generation) return;
    for (uint32_t i = 0U; i < ARKM_X_DMA_SLOTS; ++i)
        (void)arkm_xdma_unmap_identity((int)i, pid, generation);
}

int arkm_xswap_disk_write(uint64_t lba, const void* buf, uint32_t sectors) {
    if (!buf || sectors == 0U || arkm_x8_swap_backend != ARKM_X8_SWAP_BACKEND_NVME ||
        lba < arkm_x8_swap_base_lba || lba > arkm_x8_swap_capacity ||
        (uint64_t)sectors > (uint64_t)arkm_x8_swap_capacity - lba)
        return 0;
    arkm_x8_swap_diag_op = 2U;
    arkm_x8_swap_diag_lba = (uint32_t)lba;
    arkm_x8_swap_diag_io_stage = 1U;
    int ok = nvme_write_blocks(lba, sectors, (void*)buf) != 0;
    arkm_x8_swap_diag_io_stage = ok ? 2U : 3U;
    arkm_x8_swap_diag_cmd = 0U;
    arkm_x8_swap_diag_status = 0U;
    arkm_x8_swap_diag_wait_error = ok ? 0U : 1U;
    return ok;
}

int arkm_xswap_disk_read(uint64_t lba, void* buf, uint32_t sectors) {
    if (!buf || sectors == 0U || arkm_x8_swap_backend != ARKM_X8_SWAP_BACKEND_NVME ||
        lba < arkm_x8_swap_base_lba || lba > arkm_x8_swap_capacity ||
        (uint64_t)sectors > (uint64_t)arkm_x8_swap_capacity - lba)
        return 0;
    arkm_x8_swap_diag_op = 1U;
    arkm_x8_swap_diag_lba = (uint32_t)lba;
    arkm_x8_swap_diag_io_stage = 4U;
    int ok = nvme_read_blocks(lba, sectors, buf) != 0;
    arkm_x8_swap_diag_io_stage = ok ? 5U : 6U;
    arkm_x8_swap_diag_cmd = 0U;
    arkm_x8_swap_diag_status = 0U;
    arkm_x8_swap_diag_wait_error = ok ? 0U : 1U;
    return ok;
}

int arkm_xswap_find_slot(void) {
    for (uint32_t i=0;i<ARKM_X_SWAP_SLOTS;i++) if (!arkm_x_swap_entries[i].active) return (int)i;
    return -1;
}

int arkm_xswap_out(uint64_t cr3, uint64_t va, uint32_t prot) {
    if (!cr3 || (va & (PAGE_SIZE - 1ULL)) != 0ULL ||
        arkm_x8_swap_backend == ARKM_X8_SWAP_BACKEND_NONE) return -1;
    spin_lock(&arkm_x_swap_lock);
    uint64_t* pte=NULL;
    if (!arkm_xvm_walk((uint64_t*)cr3,va,&pte)) { spin_unlock(&arkm_x_swap_lock); return -1; }
    uint64_t old=*pte;
    if (!(old&ARKM_XVM_PRESENT) || (old&ARKM_XVM_PS) ||
        (old & (ARKM_X7_COW_MARK | ADV_VM_COW))) {
        spin_unlock(&arkm_x_swap_lock); return -1;
    }
    uint64_t phys=old&0x000FFFFFFFFFF000ULL;
    int slot=arkm_xswap_find_slot(); if (slot<0) { spin_unlock(&arkm_x_swap_lock); return -1; }
    uint8_t page[PAGE_SIZE]; memcpy(page,(void*)phys,PAGE_SIZE);
    if (!arkm_xswap_disk_write(arkm_x8_swap_lba((uint32_t)slot),page,8U)) { spin_unlock(&arkm_x_swap_lock); return -1; }
    arkm_x_swap_entries[slot].active=1;
    arkm_x_swap_entries[slot].cr3=cr3;
    arkm_x_swap_entries[slot].virt=va;
    arkm_x_swap_entries[slot].slot=(uint32_t)slot;
    arkm_x_swap_entries[slot].prot=prot;
    arkm_x_swap_entries[slot].pte_flags=old & ~0x000FFFFFFFFFF000ULL;
    *pte=ARKM_X_SWAP_MARK | ((uint64_t)(slot+1U)<<ARKM_X_SWAP_SLOT_SHIFT);
    pmm_free_page((void*)phys);
    __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
    arkm_x_swap_generation++;
    spin_unlock(&arkm_x_swap_lock);
    return slot;
}

int arkm_xswap_in(uint64_t cr3, uint64_t va) {
    if (!cr3 || (va & (PAGE_SIZE - 1ULL)) != 0ULL ||
        arkm_x8_swap_backend == ARKM_X8_SWAP_BACKEND_NONE) return -1;
    spin_lock(&arkm_x_swap_lock);
    uint64_t* pte=NULL;
    if (!arkm_xvm_walk((uint64_t*)cr3,va,&pte)) { spin_unlock(&arkm_x_swap_lock); return -1; }
    uint64_t sw=*pte;
    if (!(sw&ARKM_X_SWAP_MARK) || (sw&ARKM_XVM_PRESENT)) { spin_unlock(&arkm_x_swap_lock); return -1; }
    uint64_t enc=(sw>>ARKM_X_SWAP_SLOT_SHIFT)&0xFFFFFU;
    if (!enc) { spin_unlock(&arkm_x_swap_lock); return -1; }
    uint32_t slot=(uint32_t)(enc-1U);
    if (slot>=ARKM_X_SWAP_SLOTS || !arkm_x_swap_entries[slot].active ||
        arkm_x_swap_entries[slot].slot != slot ||
        arkm_x_swap_entries[slot].cr3 != cr3 ||
        arkm_x_swap_entries[slot].virt != va) {
        spin_unlock(&arkm_x_swap_lock); return -1;
    }
    void* page=pmm_alloc_page(); if(!page) { spin_unlock(&arkm_x_swap_lock); return -1; }
    if (!arkm_xswap_disk_read(arkm_x8_swap_lba(slot),page,8U)) { pmm_free_page(page); spin_unlock(&arkm_x_swap_lock); return -1; }
    uint64_t restored_flags = arkm_x_swap_entries[slot].pte_flags;
    restored_flags &= ~(0x000FFFFFFFFFF000ULL | ARKM_X_SWAP_MARK |
                        (0xFFFFFULL << ARKM_X_SWAP_SLOT_SHIFT));
    restored_flags |= ARKM_XVM_PRESENT;
    *pte=((uint64_t)page)|restored_flags;
    arkm_x_swap_entries[slot].active=0;
    __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
    arkm_x_swap_generation++;
    spin_unlock(&arkm_x_swap_lock);
    return 1;
}

int arkm_xswap_fault(uint64_t cr3, uint64_t fault_addr) {
    uint64_t va=fault_addr&~(PAGE_SIZE-1ULL);
    return arkm_xswap_in(cr3,va);
}

uint32_t arkm_xswap_reclaim_for_process(uint64_t cr3, uint32_t owner_pid) {
    if (arkm_x8_swap_backend == ARKM_X8_SWAP_BACKEND_NONE || !cr3 || !owner_pid ||
        arkm_cr3_active_on_any_cpu(cr3)) return 0U;
    for (uint32_t i = 0U; i < ARKM6_MAX_VM_AREAS; ++i) {
        arkm6_vm_area_t* area = &arkm6_vm_areas[i];
        if (!area->active || area->huge || area->owner_pid != owner_pid) continue;
        uint64_t start = area->virt;
        if (area->length == 0ULL || area->length > UINT64_MAX - start) continue;
        uint64_t end = start + area->length;
        for (uint64_t va = start; va < end; va += PAGE_SIZE) {
            uint64_t* pte = NULL;
            if (!arkm_xvm_walk((uint64_t*)cr3, va, &pte) || !pte) continue;
            uint64_t entry = *pte;
            if (!(entry & ARKM_XVM_PRESENT) || (entry & ARKM_XVM_PS) ||
                (entry & (ARKM_X7_COW_MARK | ADV_VM_COW))) continue;
            if (arkm_xswap_out(cr3, va, area->prot) >= 0) return 1U;
        }
    }
    return 0U;
}

uint32_t arkm_xswap_reclaim_one(void) {
    uint64_t cr3 = arkm_x8_swap_context_cr3();
    uint32_t pid = cr3 ? arkm_process_pid_for_cr3(cr3) : 0U;
    return arkm_xswap_reclaim_for_process(cr3, pid);
}

uint64_t arkm_x7_vm_map_charge(uint64_t cr3, uint64_t pages) {
    if(!pages) return 0;
    int b=arkm_x7_ns_find_binding(cr3); if(b<0) return 0;
    arkm_x_namespace_t* ns=arkm_x7_ns_lookup(arkm_x7_ns_bindings[b].namespace_id);
    if(!ns || ns->id==1U) return 0;
    uint64_t irq; arkm_lock_irqsave(&arkm_x7_ns_lock,&irq);
    if(arkm_x7_ns_bindings[b].charged_pages + pages > ns->memory_limit_pages) {
        arkm_unlock_irqrestore(&arkm_x7_ns_lock,irq); return (uint64_t)-1;
    }
    arkm_x7_ns_bindings[b].charged_pages += pages;
    arkm_unlock_irqrestore(&arkm_x7_ns_lock,irq);
    return arkm_x7_ns_bindings[b].charged_pages;
}

void arkm_x7_vm_unmap_release(uint64_t cr3, uint64_t pages) {
    int b=arkm_x7_ns_find_binding(cr3); if(b<0) return;
    uint64_t irq; arkm_lock_irqsave(&arkm_x7_ns_lock,&irq);
    if(arkm_x7_ns_bindings[b].charged_pages >= pages) arkm_x7_ns_bindings[b].charged_pages -= pages;
    else arkm_x7_ns_bindings[b].charged_pages=0;
    arkm_unlock_irqrestore(&arkm_x7_ns_lock,irq);
}

void arkm_x7_cow_recount(uint64_t phys) {
    uint32_t count=0;
    for(uint32_t i=0;i<ARKM_X7_COW_MAX;i++) if(arkm_x7_cow_table[i].active && arkm_x7_cow_table[i].phys==phys) count++;
    for(uint32_t i=0;i<ARKM_X7_COW_MAX;i++) if(arkm_x7_cow_table[i].active && arkm_x7_cow_table[i].phys==phys) arkm_x7_cow_table[i].refs=count;
}

int arkm_x7_cow_add(uint64_t cr3, uint64_t virt, uint64_t phys) {
    uint64_t irq; arkm_lock_irqsave(&arkm_x7_cow_lock,&irq);
    int free_slot=-1;
    for(uint32_t i=0;i<ARKM_X7_COW_MAX;i++){
        if(arkm_x7_cow_table[i].active && arkm_x7_cow_table[i].cr3==cr3 && arkm_x7_cow_table[i].virt==virt){free_slot=(int)i;break;}
        if(free_slot<0 && !arkm_x7_cow_table[i].active) free_slot=(int)i;
    }
    if(free_slot<0){arkm_unlock_irqrestore(&arkm_x7_cow_lock,irq);return 0;}
    arkm_x7_cow_table[free_slot].active=1; arkm_x7_cow_table[free_slot].cr3=cr3; arkm_x7_cow_table[free_slot].virt=virt; arkm_x7_cow_table[free_slot].phys=phys;
    arkm_x7_cow_recount(phys);
    arkm_unlock_irqrestore(&arkm_x7_cow_lock,irq);
    return 1;
}

int arkm_x7_cow_fault(uint64_t cr3, uint64_t fault_addr) {
    uint64_t va=fault_addr&~(PAGE_SIZE-1ULL); uint64_t phys=0; uint32_t refs=0; int slot=-1;
    uint64_t irq; arkm_lock_irqsave(&arkm_x7_cow_lock,&irq);
    for(uint32_t i=0;i<ARKM_X7_COW_MAX;i++) if(arkm_x7_cow_table[i].active && arkm_x7_cow_table[i].cr3==cr3 && arkm_x7_cow_table[i].virt==va){slot=(int)i;phys=arkm_x7_cow_table[i].phys;refs=arkm_x7_cow_table[i].refs;break;}
    if(slot<0){arkm_unlock_irqrestore(&arkm_x7_cow_lock,irq);return 0;}
    uint64_t* pte=NULL; int ok=arkm_xvm_walk((uint64_t*)cr3,va,&pte); if(!ok||!pte||!(*pte&ARKM_XVM_PRESENT)){arkm_unlock_irqrestore(&arkm_x7_cow_lock,irq);return 0;}
    if(!(*pte & ARKM_X7_COW_MARK)){arkm_x7_cow_table[slot].active=0; arkm_x7_cow_recount(phys); arkm_unlock_irqrestore(&arkm_x7_cow_lock,irq); return 0;}
    if(refs>1){
        void* np=pmm_alloc_page(); if(!np){arkm_unlock_irqrestore(&arkm_x7_cow_lock,irq);return 0;}
        memcpy(np,(void*)phys,PAGE_SIZE);
        uint64_t old=*pte;
        *pte=(old&~0x000FFFFFFFFFF000ULL)|((uint64_t)np&0x000FFFFFFFFFF000ULL)|ARKM_XVM_WRITE;
        *pte&=~ARKM_X7_COW_MARK;
        __asm__ volatile("invlpg (%0)"::"r"(va):"memory");
        arkm_x7_cow_table[slot].active=0; arkm_x7_cow_recount(phys);
        arkm_unlock_irqrestore(&arkm_x7_cow_lock,irq);
        pmm_free_page((void*)(uintptr_t)phys);
        (void)arkm_tlb_shootdown_cr3(cr3, va);
        return 1;
    }
    *pte |= ARKM_XVM_WRITE; *pte &= ~ARKM_X7_COW_MARK;
    arkm_x7_cow_table[slot].active=0; arkm_unlock_irqrestore(&arkm_x7_cow_lock,irq);
    __asm__ volatile("invlpg (%0)"::"r"(va):"memory");
    return 1;
}

uint64_t arkm_address_space_resident_pages(uint64_t cr3) {
    if (!cr3 || cr3 == (uint64_t)p4_table || cr3 == (uint64_t)user_pml4 ||
        (cr3 & (PAGE_SIZE - 1ULL))) return 0U;
    uint64_t* root = (uint64_t*)(uintptr_t)(cr3 & ~0xFFFULL);
    if (!(root[0] & ARKM_XVM_PRESENT) || !(root[0] & ARKM_XVM_USER)) return 0U;
    uint64_t* pdp = (uint64_t*)(uintptr_t)(root[0] & ~0xFFFULL);
    uint64_t count = 0U;
    for (uint32_t di = 0U; di < 2U; ++di) {
        uint64_t pdpe = pdp[di];
        if (!(pdpe & ARKM_XVM_PRESENT) || !(pdpe & ARKM_XVM_USER) ||
            (pdpe & ARKM_XVM_PS)) continue;
        uint64_t* pd = (uint64_t*)(uintptr_t)(pdpe & ~0xFFFULL);
        for (uint32_t pi = 0U; pi < 512U; ++pi) {
            uint64_t pde = pd[pi];
            if (!(pde & ARKM_XVM_PRESENT) || !(pde & ARKM_XVM_USER)) continue;
            if (pde & ARKM_XVM_PS) {
                count += 512U;
                continue;
            }
            uint64_t* pt = (uint64_t*)(uintptr_t)(pde & ~0xFFFULL);
            for (uint32_t ti = 0U; ti < 512U; ++ti) {
                uint64_t pte = pt[ti];
                if ((pte & (ARKM_XVM_PRESENT | ARKM_XVM_USER)) ==
                    (ARKM_XVM_PRESENT | ARKM_XVM_USER)) count++;
            }
        }
    }
    return count;
}

int arkm_address_space_destroy(uint64_t cr3, uint32_t pid) {
    if (!cr3 || !pid || cr3 == (uint64_t)p4_table || cr3 == (uint64_t)user_pml4 ||
        (cr3 & (PAGE_SIZE - 1ULL)) || arkm_cr3_active_on_any_cpu(cr3)) return 0;
    uint64_t* root = (uint64_t*)(uintptr_t)(cr3 & ~0xFFFULL);
    if (!arkm_x_owned_frame((uint64_t)(uintptr_t)root) ||
        !(root[0] & ARKM_XVM_PRESENT) || !(root[0] & ARKM_XVM_USER)) return 0;
    uint64_t pdp_phys = root[0] & ~0xFFFULL;
    uint64_t* pdp = (uint64_t*)(uintptr_t)pdp_phys;
    if (!arkm_x_owned_frame(pdp_phys)) return 0;

    /* Preflight every object before mutating anything. Private user page-table
     * branches belong to this CR3; shared kernel mappings in higher PML4 slots
     * are never visited. Huge-page leaves must have an exact owner record. */
    for (uint32_t di = 0U; di < 2U; ++di) {
        uint64_t pdpe = pdp[di];
        if (!(pdpe & ARKM_XVM_PRESENT)) continue;
        if (!(pdpe & ARKM_XVM_USER) || (pdpe & ARKM_XVM_PS)) return 0;
        uint64_t pd_phys = pdpe & ~0xFFFULL;
        if (!arkm_x_owned_frame(pd_phys)) return 0;
        uint64_t* pd = (uint64_t*)(uintptr_t)pd_phys;
        for (uint32_t pi = 0U; pi < 512U; ++pi) {
            uint64_t pde = pd[pi];
            if (!(pde & ARKM_XVM_PRESENT) || !(pde & ARKM_XVM_USER)) continue;
            if (pde & ARKM_XVM_PS) {
                uint64_t virt = ((uint64_t)di << 30) | ((uint64_t)pi << 21);
                uint64_t phys = pde & 0x000FFFFFFFE00000ULL;
                int record_found = 0;
                for (uint32_t hi = 0U; hi < ARKM_X_HUGE_AREAS; ++hi) {
                    arkm_x_huge_area_t* h = &arkm_x_huge_areas[hi];
                    if (!h->active || h->owner_pid != pid || h->virt != virt) continue;
                    if (h->phys != phys || h->pages != 512U ||
                        (h->phys & 0x1FFFFFULL)) return 0;
                    record_found = 1;
                    break;
                }
                if (!record_found) return 0;
                for (uint32_t page = 0U; page < 512U; ++page) {
                    uint64_t frame = phys + (uint64_t)page * PAGE_SIZE;
                    if (!arkm_x_owned_frame(frame) ||
                        advanced_page_reference_count((uint32_t)(frame / PAGE_SIZE)) == 0U)
                        return 0;
                }
                continue;
            }
            uint64_t pt_phys = pde & ~0xFFFULL;
            if (!arkm_x_owned_frame(pt_phys)) return 0;
            uint64_t* pt = (uint64_t*)(uintptr_t)pt_phys;
            for (uint32_t ti = 0U; ti < 512U; ++ti) {
                uint64_t pte = pt[ti];
                if (!(pte & ARKM_XVM_USER)) continue;
                if (pte & ARKM_XVM_PRESENT) {
                    uint64_t data_phys = pte & 0x000FFFFFFFFFF000ULL;
                    if (!arkm_x_owned_frame(data_phys) ||
                        advanced_page_reference_count((uint32_t)(data_phys / PAGE_SIZE)) == 0U)
                        return 0;
                } else if (pte & ARKM_X_SWAP_MARK) {
                    uint64_t enc = (pte >> ARKM_X_SWAP_SLOT_SHIFT) & 0xFFFFFULL;
                    if (enc == 0U || enc > ARKM_X_SWAP_SLOTS) return 0;
                }
            }
        }
    }

    /* Compute namespace charge from every registered mapping, including pages
     * already swapped out. This is distinct from resident physical pages. */
    uint64_t charged_pages = 0U;
    uint64_t proc_irq;
    arkm_lock_irqsave(&arkm6_process_lock, &proc_irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_VM_AREAS; ++i) {
        if (arkm6_vm_areas[i].active && arkm6_vm_areas[i].owner_pid == pid) {
            uint64_t pages = arkm6_vm_areas[i].pages;
            charged_pages = (UINT64_MAX - charged_pages < pages) ?
                            UINT64_MAX : charged_pages + pages;
        }
    }
    arkm_unlock_irqrestore(&arkm6_process_lock, proc_irq);
    for (uint32_t hi = 0U; hi < ARKM_X_HUGE_AREAS; ++hi) {
        if (arkm_x_huge_areas[hi].active && arkm_x_huge_areas[hi].owner_pid == pid) {
            uint64_t pages = arkm_x_huge_areas[hi].pages;
            charged_pages = (UINT64_MAX - charged_pages < pages) ?
                            UINT64_MAX : charged_pages + pages;
        }
    }

    /* Remove this CR3's COW records and recompute remaining shared-frame
     * counts. Physical references are released exactly once per mapped PTE. */
    uint64_t cow_irq;
    arkm_lock_irqsave(&arkm_x7_cow_lock, &cow_irq);
    for (uint32_t i = 0U; i < ARKM_X7_COW_MAX; ++i) {
        if (arkm_x7_cow_table[i].active && arkm_x7_cow_table[i].cr3 == cr3)
            arkm_x7_cow_table[i].active = 0U;
    }
    for (uint32_t i = 0U; i < ARKM_X7_COW_MAX; ++i) {
        if (!arkm_x7_cow_table[i].active) continue;
        uint32_t refs = 0U;
        for (uint32_t j = 0U; j < ARKM_X7_COW_MAX; ++j)
            if (arkm_x7_cow_table[j].active &&
                arkm_x7_cow_table[j].phys == arkm_x7_cow_table[i].phys) refs++;
        arkm_x7_cow_table[i].refs = refs;
    }
    arkm_unlock_irqrestore(&arkm_x7_cow_lock, cow_irq);

    uint64_t swap_irq;
    arkm_lock_irqsave(&arkm_x_swap_lock, &swap_irq);
    for (uint32_t i = 0U; i < ARKM_X_SWAP_SLOTS; ++i) {
        if (arkm_x_swap_entries[i].active && arkm_x_swap_entries[i].cr3 == cr3)
            memset(&arkm_x_swap_entries[i], 0, sizeof(arkm_x_swap_entries[i]));
    }
    arkm_unlock_irqrestore(&arkm_x_swap_lock, swap_irq);

    uint64_t released_pages = 0U;
    for (uint32_t di = 0U; di < 2U; ++di) {
        uint64_t pdpe = pdp[di];
        if (!(pdpe & ARKM_XVM_PRESENT)) continue;
        uint64_t pd_phys = pdpe & ~0xFFFULL;
        uint64_t* pd = (uint64_t*)(uintptr_t)pd_phys;
        for (uint32_t pi = 0U; pi < 512U; ++pi) {
            uint64_t pde = pd[pi];
            if (!(pde & ARKM_XVM_PRESENT) || !(pde & ARKM_XVM_USER)) continue;
            if (pde & ARKM_XVM_PS) {
                uint64_t virt = ((uint64_t)di << 30) | ((uint64_t)pi << 21);
                for (uint32_t hi = 0U; hi < ARKM_X_HUGE_AREAS; ++hi) {
                    arkm_x_huge_area_t* h = &arkm_x_huge_areas[hi];
                    if (!h->active || h->owner_pid != pid || h->virt != virt) continue;
                    uint64_t phys = h->phys;
                    uint32_t pages = h->pages;
                    pd[pi] = 0U;
                    h->active = 0U;
                    arkm_x_free_contiguous(phys, pages);
                    released_pages += pages;
                    break;
                }
                continue;
            }
            uint64_t pt_phys = pde & ~0xFFFULL;
            uint64_t* pt = (uint64_t*)(uintptr_t)pt_phys;
            for (uint32_t ti = 0U; ti < 512U; ++ti) {
                uint64_t pte = pt[ti];
                if ((pte & (ARKM_XVM_PRESENT | ARKM_XVM_USER)) ==
                    (ARKM_XVM_PRESENT | ARKM_XVM_USER)) {
                    uint64_t data_phys = pte & 0x000FFFFFFFFFF000ULL;
                    pt[ti] = 0U;
                    pmm_free_page((void*)(uintptr_t)data_phys);
                    released_pages++;
                } else {
                    pt[ti] = 0U;
                }
            }
            pd[pi] = 0U;
            pmm_free_page((void*)(uintptr_t)pt_phys);
        }
        pdp[di] = 0U;
        pmm_free_page((void*)(uintptr_t)pd_phys);
    }

    root[0] = 0U;
    pmm_free_page((void*)(uintptr_t)pdp_phys);
    pmm_free_page((void*)(uintptr_t)cr3);

    /* Drop all process metadata only after physical mappings are gone. */
    arkm_lock_irqsave(&arkm6_process_lock, &proc_irq);
    for (uint32_t i = 0U; i < ARKM6_MAX_VM_AREAS; ++i) {
        if (arkm6_vm_areas[i].active && arkm6_vm_areas[i].owner_pid == pid)
            memset(&arkm6_vm_areas[i], 0, sizeof(arkm6_vm_areas[i]));
    }
    for (uint32_t i = 0U; i < ARKM6_MAX_THREADS; ++i) {
        if (arkm6_threads[i].state != 0U && arkm6_threads[i].pid == pid)
            memset(&arkm6_threads[i], 0, sizeof(arkm6_threads[i]));
    }
    arkm6_process_t* process = arkm6_find_process(pid);
    if (process) process->vm_bytes = 0U;
    arkm_unlock_irqrestore(&arkm6_process_lock, proc_irq);

    (void)released_pages;
    if (charged_pages) arkm_x7_vm_unmap_release(cr3, charged_pages);
    if (app_context.cr3 == cr3 && app_context.valid == 0) {
        app_context.cr3 = 0U;
        app_context.rsp = 0U;
        app_context.entry = 0U;
        app_context.window_buffer = NULL;
    }
    return 1;
}

void arkm_x7_vmx_adjust(uint64_t msr,uint32_t desired,uint32_t* out){uint64_t allowed=arkm_x7_read_msr((uint32_t)msr);uint32_t lo=(uint32_t)allowed,hi=(uint32_t)(allowed>>32);*out=(desired|lo)&hi;}

int arkm_x7_vmx_write(uint64_t field,uint64_t value){uint8_t fail;__asm__ volatile("vmwrite %1,%2; setna %0" : "=r"(fail) : "r"(value),"r"(field) : "cc","memory");return fail?0:1;}

int arkm_x7_vmx_read(uint64_t field,uint64_t* value){uint8_t fail;__asm__ volatile("vmread %2,%1; setna %0" : "=r"(fail),"=r"(*value) : "r"(field) : "cc","memory");return fail?0:1;}

int arkm_x7_vmx_basic_setup(void){
    if(!arkm_xvirt.vmx) return 0;
    uint64_t fc=arkm_x7_read_msr(ARKM_X7_MSR_FEATURE_CONTROL);
    if(!(fc&1ULL)){ fc|=0x5ULL; arkm_x7_write_msr(ARKM_X7_MSR_FEATURE_CONTROL,fc); }
    else if(!(fc&(1ULL<<2))) return 0;
    uint64_t basic=arkm_x7_read_msr(ARKM_X7_MSR_VMX_BASIC);
    if(!arkm_x7_vcpu.vmxon){ arkm_x7_vcpu.vmxon=pmm_alloc_page(); }
    if(!arkm_x7_vcpu.vmcb){ arkm_x7_vcpu.vmcb=pmm_alloc_page(); }
    if(!arkm_x7_vcpu.vmxon||!arkm_x7_vcpu.vmcb) return 0;
    arkm_x7_vcpu.vmxon_phys=(uint64_t)arkm_x7_vcpu.vmxon;
    arkm_x7_vcpu.vmcb_phys=(uint64_t)arkm_x7_vcpu.vmcb;
    memset(arkm_x7_vcpu.vmxon,0,PAGE_SIZE);
    memset(arkm_x7_vcpu.vmcb,0,PAGE_SIZE);
    *(uint32_t*)arkm_x7_vcpu.vmxon=(uint32_t)basic & ARKM_X7_VMX_VMXON_REV_MASK;
    *(uint32_t*)arkm_x7_vcpu.vmcb=(uint32_t)basic & ARKM_X7_VMX_VMXON_REV_MASK;
    uint64_t cr4; __asm__ volatile("mov %%cr4,%0":"=r"(cr4));
    if(!(cr4&(1ULL<<13))){ cr4|=1ULL<<13; arkm_x7_vcpu.vmx_cr4_owned=1U; __asm__ volatile("mov %0,%%cr4"::"r"(cr4):"memory"); } else { arkm_x7_vcpu.vmx_cr4_owned=0U; }
    if(!arkm_x7_vcpu.vmx_active){
        uint8_t fail=0;
        __asm__ volatile("vmxon %1; setna %0" : "=r"(fail) : "m"(arkm_x7_vcpu.vmxon_phys) : "cc","memory");
        if(fail) { arkm_x7_vcpu.vmx_failed=1; return 0; }
        arkm_x7_vcpu.vmx_active=1;
    }
    return 1;
}

void arkm_x7_vmcs_segment(uint64_t sel_field,uint64_t limit_field,uint64_t ar_field,uint16_t sel,uint32_t limit,uint32_t ar){arkm_x7_vmx_write(sel_field,sel);arkm_x7_vmx_write(limit_field,limit);arkm_x7_vmx_write(ar_field,ar);}

int arkm_x7_vmx_run_guest(void){
    if(!arkm_x7_vmx_basic_setup()) return 0;
    uint64_t eptcaps=arkm_x7_read_msr(ARKM_X7_MSR_EPT_VPID_CAP); if((eptcaps&(1ULL<<6))==0 || (eptcaps&(1ULL<<14))==0 || (eptcaps&(1ULL<<16))==0) return 0;
    if(!arkm_x7_vcpu.ept_pml4){
        arkm_x7_vcpu.ept_pml4=pmm_alloc_page(); arkm_x7_vcpu.ept_pdpt=pmm_alloc_page(); arkm_x7_vcpu.ept_pd=pmm_alloc_page();
        if(!arkm_x7_vcpu.ept_pml4||!arkm_x7_vcpu.ept_pdpt||!arkm_x7_vcpu.ept_pd) return 0;
        memset(arkm_x7_vcpu.ept_pml4,0,PAGE_SIZE); memset(arkm_x7_vcpu.ept_pdpt,0,PAGE_SIZE); memset(arkm_x7_vcpu.ept_pd,0,PAGE_SIZE);
        ((uint64_t*)arkm_x7_vcpu.ept_pml4)[0]=(uint64_t)arkm_x7_vcpu.ept_pdpt|7ULL;
        ((uint64_t*)arkm_x7_vcpu.ept_pdpt)[0]=(uint64_t)arkm_x7_vcpu.ept_pd|7ULL;
        for(uint32_t i=0;i<512;i++)((uint64_t*)arkm_x7_vcpu.ept_pd)[i]=((uint64_t)i<<21)|0x87ULL;
        arkm_x7_vcpu.ept_phys=(uint64_t)arkm_x7_vcpu.ept_pml4;
    }
    arkm_x7_vcpu.guest_code=pmm_alloc_page(); arkm_x7_vcpu.guest_stack=pmm_alloc_page();
    if(!arkm_x7_vcpu.guest_code||!arkm_x7_vcpu.guest_stack) return 0;
    memset(arkm_x7_vcpu.guest_code,0,PAGE_SIZE); memset(arkm_x7_vcpu.guest_stack,0,PAGE_SIZE);
    uint8_t* gc=(uint8_t*)arkm_x7_vcpu.guest_code; gc[0]=0x0F;gc[1]=0x01;gc[2]=0xC1;gc[3]=0xF4;
    uint64_t old_cr0,old_cr3,old_cr4; __asm__ volatile("mov %%cr0,%0":"=r"(old_cr0)); __asm__ volatile("mov %%cr3,%0":"=r"(old_cr3)); __asm__ volatile("mov %%cr4,%0":"=r"(old_cr4));
    uint64_t cr0=(old_cr0|arkm_x7_read_msr(ARKM_X7_VMX_CR0_FIXED0))&arkm_x7_read_msr(ARKM_X7_VMX_CR0_FIXED1);
    uint64_t cr4=(old_cr4|arkm_x7_read_msr(ARKM_X7_VMX_CR4_FIXED0))&arkm_x7_read_msr(ARKM_X7_VMX_CR4_FIXED1);
    __asm__ volatile("vmclear %0"::"m"(arkm_x7_vcpu.vmcb_phys):"memory");
    __asm__ volatile("vmptrld %0"::"m"(arkm_x7_vcpu.vmcb_phys):"memory");
    uint32_t pin=0,proc=0,proc2=0,exitctl=0,entryctl=0;
    arkm_x7_vmx_adjust(ARKM_X7_VMX_MSR_PIN_CTLS,ARKM_X7_VMX_PIN_NMI_EXIT,&pin);
    arkm_x7_vmx_adjust(ARKM_X7_VMX_MSR_PROC_CTLS,ARKM_X7_VMX_PROC_HLT_EXIT|ARKM_X7_VMX_PROC_VMCALL_EXIT|ARKM_X7_VMX_PROC_USE_SECONDARY,&proc);
    arkm_x7_vmx_adjust(ARKM_X7_VMX_MSR_PROC2_CTLS,ARKM_X7_VMX_PROC2_EPT,&proc2);
    arkm_x7_vmx_adjust(ARKM_X7_VMX_MSR_EXIT_CTLS,ARKM_X7_VMX_EXIT_HOST_64,&exitctl);
    arkm_x7_vmx_adjust(ARKM_X7_VMX_MSR_ENTRY_CTLS,ARKM_X7_VMX_ENTRY_GUEST_64,&entryctl);
    if(!arkm_x7_vmx_write(ARKM_X7_VMX_PIN_BASED,pin)||!arkm_x7_vmx_write(ARKM_X7_VMX_PROC_BASED,proc)||!arkm_x7_vmx_write(ARKM_X7_VMX_PROC2_CTLS,proc2)||!arkm_x7_vmx_write(ARKM_X7_VMX_EXIT_CTLS,exitctl)||!arkm_x7_vmx_write(ARKM_X7_VMX_ENTRY_CTLS,entryctl)) return 0;
    arkm_x7_vmx_write(ARKM_X7_VMX_EXC_BITMAP,0); arkm_x7_vmx_write(ARKM_X7_VMX_EPTP,arkm_x7_vcpu.ept_phys|0x1EU);
    arkm_x7_vmx_write(ARKM_X7_VMX_CR0,cr0); arkm_x7_vmx_write(ARKM_X7_VMX_CR3,old_cr3); arkm_x7_vmx_write(ARKM_X7_VMX_CR4,cr4);
    arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_RIP,(uint64_t)gc); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_RSP,(uint64_t)arkm_x7_vcpu.guest_stack+PAGE_SIZE-16U); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_RFLAGS,0x2);
    arkm_x7_vmcs_segment(ARKM_X7_VMX_GUEST_CS,ARKM_X7_VMX_GUEST_CS_LIMIT,ARKM_X7_VMX_GUEST_CS_AR,0x08,0xFFFFFFFFU,0xA09BU);
    arkm_x7_vmcs_segment(ARKM_X7_VMX_GUEST_SS,ARKM_X7_VMX_GUEST_SS_LIMIT,ARKM_X7_VMX_GUEST_SS_AR,0x10,0xFFFFFFFFU,0xC093U);
    arkm_x7_vmcs_segment(ARKM_X7_VMX_GUEST_DS,ARKM_X7_VMX_GUEST_DS_LIMIT,ARKM_X7_VMX_GUEST_DS_AR,0x10,0xFFFFFFFFU,0xC093U);
    arkm_x7_vmcs_segment(ARKM_X7_VMX_GUEST_ES,ARKM_X7_VMX_GUEST_ES_LIMIT,ARKM_X7_VMX_GUEST_ES_AR,0x10,0xFFFFFFFFU,0xC093U);
    arkm_x7_vmcs_segment(ARKM_X7_VMX_GUEST_FS,ARKM_X7_VMX_GUEST_FS_LIMIT,ARKM_X7_VMX_GUEST_FS_AR,0,0,0x10000U);
    arkm_x7_vmcs_segment(ARKM_X7_VMX_GUEST_GS,ARKM_X7_VMX_GUEST_GS_LIMIT,ARKM_X7_VMX_GUEST_GS_AR,0,0,0x10000U);
    arkm_x7_vmcs_segment(ARKM_X7_VMX_GUEST_LDTR,ARKM_X7_VMX_GUEST_LDTR_LIMIT,ARKM_X7_VMX_LDTR_AR,0,0,0x10000U);
    arkm_x7_vmcs_segment(ARKM_X7_VMX_GUEST_TR,ARKM_X7_VMX_GUEST_TR_LIMIT,ARKM_X7_VMX_GUEST_TR_AR,0x28,(uint32_t)sizeof(tss)-1U,0x008BU);
    arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_ES_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_CS_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_SS_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_DS_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_FS_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_GS_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_LDTR_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_TR_BASE,(uint64_t)&tss);
    arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_GDTR_BASE,sys_gdtr.base); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_IDTR_BASE,idtp.base); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_GDTR_LIMIT,sys_gdtr.limit); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_IDTR_LIMIT,idtp.limit);
    arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_IA32_EFER,arkm_x7_read_msr(ARKM_X7_MSR_EFER)); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_DR7,0x400); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_ACTIVITY,0); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_INTR_STATE,0); arkm_x7_vmx_write(ARKM_X7_VMX_GUEST_LINK,~0ULL);
    arkm_x7_vmx_write(ARKM_X7_VMX_HOST_CR0,cr0); arkm_x7_vmx_write(ARKM_X7_VMX_HOST_CR3,(uint64_t)p4_table); arkm_x7_vmx_write(ARKM_X7_VMX_HOST_CR4,cr4);
    uint64_t host_rsp=0; __asm__ volatile("mov %%rsp,%0":"=r"(host_rsp)); arkm_x7_vmx_write(ARKM_X7_VMX_HOST_RSP,host_rsp);
    arkm_x7_vmx_write(ARKM_X7_VMX_HOST_ES,0x10);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_CS,0x08);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_SS,0x10);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_DS,0x10);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_FS,0);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_GS,0);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_TR,0x28);
    arkm_x7_vmx_write(ARKM_X7_VMX_HOST_FS_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_GS_BASE,0);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_TR_BASE,(uint64_t)&tss);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_GDTR_BASE,sys_gdtr.base);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_IDTR_BASE,idtp.base);arkm_x7_vmx_write(ARKM_X7_VMX_HOST_IA32_EFER,arkm_x7_read_msr(ARKM_X7_MSR_EFER));
    uint64_t entered=0,entry_failed=0;
    __asm__ volatile("lea 1f(%%rip),%%rax\n\tmov $0x6C16,%%rcx\n\tvmwrite %%rax,%%rcx\n\tvmlaunch\n\tsetc %%al\n\tsetz %%dl\n\torb %%al,%%dl\n\tmovzbq %%dl,%%rax\n\tmov %%rax,%[fail]\n\tjmp 2f\n1:\n\tmovq $1,%[entered]\n2:" : [entered] "+m"(entered), [fail] "=m"(entry_failed) :: "rax","rcx","rdx","memory","cc");
    /* VM-exit returns through the host RIP label above. */
    if(!entered){ arkm_x7_vcpu.vmx_failed=entry_failed?1U:0U; return 0; }
    uint64_t reason=0; arkm_x7_vmx_read(ARKM_X7_VMX_EXIT_REASON,&reason); arkm_x7_vcpu.launched=1; arkm_x7_vcpu.exited=1; arkm_x7_vcpu.exit_code=(uint32_t)(reason&0xFFFFU);
    __asm__ volatile("vmxoff" ::: "memory"); arkm_x7_vcpu.vmx_active=0;
    if((old_cr4&(1ULL<<13))==0){ __asm__ volatile("mov %0,%%cr4"::"r"(old_cr4):"memory"); }
    return 1;
}

void arkm_x7_vm_free_guest(void){
    uint8_t last_mode=arkm_x7_vcpu.mode, last_launched=arkm_x7_vcpu.launched;
    uint8_t last_exited=arkm_x7_vcpu.exited, last_vmx_failed=arkm_x7_vcpu.vmx_failed;
    uint8_t last_attempted=arkm_x7_vcpu.attempted;
    uint32_t last_exit_code=arkm_x7_vcpu.exit_code;
    if(arkm_x7_vcpu.vmx_active){__asm__ volatile("vmxoff":::"memory");arkm_x7_vcpu.vmx_active=0;}
    if(arkm_x7_vcpu.vmx_cr4_owned){uint64_t cr4;__asm__ volatile("mov %%cr4,%0":"=r"(cr4));if(cr4&(1ULL<<13)){cr4&=~(1ULL<<13);__asm__ volatile("mov %0,%%cr4"::"r"(cr4):"memory");}arkm_x7_vcpu.vmx_cr4_owned=0;}
    if(arkm_x7_vcpu.guest_code)pmm_free_page(arkm_x7_vcpu.guest_code);
    if(arkm_x7_vcpu.guest_stack)pmm_free_page(arkm_x7_vcpu.guest_stack);
    if(arkm_x7_vcpu.host_stack)pmm_free_page(arkm_x7_vcpu.host_stack);
    if(arkm_x7_vcpu.hsave)pmm_free_page(arkm_x7_vcpu.hsave);
    if(arkm_x7_vcpu.ept_pml4)pmm_free_page(arkm_x7_vcpu.ept_pml4);
    if(arkm_x7_vcpu.ept_pdpt)pmm_free_page(arkm_x7_vcpu.ept_pdpt);
    if(arkm_x7_vcpu.ept_pd)pmm_free_page(arkm_x7_vcpu.ept_pd);
    if(arkm_x7_vcpu.vmcb)pmm_free_page(arkm_x7_vcpu.vmcb);
    if(arkm_x7_vcpu.vmxon)pmm_free_page(arkm_x7_vcpu.vmxon);
    memset(&arkm_x7_vcpu,0,sizeof(arkm_x7_vcpu));
    arkm_x7_vcpu.mode=last_mode; arkm_x7_vcpu.launched=last_launched;
    arkm_x7_vcpu.exited=last_exited; arkm_x7_vcpu.vmx_failed=last_vmx_failed;
    arkm_x7_vcpu.attempted=last_attempted; arkm_x7_vcpu.exit_code=last_exit_code;
}

void bitmap_set(uint32_t index) { memory_bitmap[index / 8] |= (1 << (index % 8)); }

void bitmap_clear(uint32_t index) { memory_bitmap[index / 8] &= ~(1 << (index % 8)); }

int bitmap_test(uint32_t index) { return memory_bitmap[index / 8] & (1 << (index % 8)); }

uint32_t get_used_ram_kb() {
    uint32_t used_pages = 0U;
    for (uint32_t byte_off = 0U; byte_off < BITMAP_SIZE; byte_off += 8U) {
        uint64_t word = 0ULL;
        memcpy(&word, &memory_bitmap[byte_off], sizeof(word));
        used_pages += (uint32_t)__builtin_popcountll(word);
    }
    return used_pages * (PAGE_SIZE / 1024U);
}

int check_memory_guardrail(uint32_t requested_pages) {
    uint32_t used_kb = get_used_ram_kb();
    uint32_t req_kb = requested_pages * 4;
    if (used_kb + req_kb < used_kb) return 0;
    if (((used_kb + req_kb) * 100) / (TOTAL_PAGES * 4) > 95) return 0;
    return 1;
}

int arkm_x_mmio_translate(uint64_t* root, uint64_t virt,
                                 uint64_t* phys_out, uint64_t* leaf_out,
                                 uint8_t* large_page_out) {
    if (!root || !phys_out || !leaf_out || !large_page_out) return 0;
    uint64_t pml4_idx = (virt >> 39) & 0x1FFULL;
    uint64_t pdp_idx  = (virt >> 30) & 0x1FFULL;
    uint64_t pd_idx   = (virt >> 21) & 0x1FFULL;
    uint64_t pt_idx   = (virt >> 12) & 0x1FFULL;
    if (!(root[pml4_idx] & 1ULL)) return 0;
    uint64_t* pdp = (uint64_t*)(root[pml4_idx] & ~0xFFFULL);
    uint64_t pdpe = pdp[pdp_idx];
    if (!(pdpe & 1ULL)) return 0;
    if (pdpe & (1ULL << 7)) {
        *phys_out = (pdpe & 0x000FFFFFC0000000ULL) |
                    (virt & 0x3FFFFFFFULL);
        *leaf_out = pdpe;
        *large_page_out = 1U;
        return 1;
    }
    uint64_t* pd = (uint64_t*)(pdpe & ~0xFFFULL);
    uint64_t pde = pd[pd_idx];
    if (!(pde & 1ULL)) return 0;
    if (pde & (1ULL << 7)) {
        *phys_out = (pde & 0x000FFFFFFFE00000ULL) |
                    (virt & 0x1FFFFFULL);
        *leaf_out = pde;
        *large_page_out = 1U;
        return 1;
    }
    uint64_t* pt = (uint64_t*)(pde & ~0xFFFULL);
    uint64_t pte = pt[pt_idx];
    if (!(pte & 1ULL)) return 0;
    *phys_out = (pte & 0x000FFFFFFFFFF000ULL) |
                (virt & 0xFFFULL);
    *leaf_out = pte;
    *large_page_out = 0U;
    return 1;
}

void arkm_loader_discard_address_space(uint64_t* root,
                                               uint64_t restore_cr3,
                                               uint32_t diagnostic) {
    __asm__ volatile("mov %0, %%cr3" : : "r"(restore_cr3) : "memory");
    if (root && !arkm_address_space_destroy((uint64_t)root, UINT32_MAX)) {
        /* A failed preflight is safer as a bounded leak than a partial free. */
        advanced_trace(0x6E0U, (uint64_t)root, diagnostic);
    }
}

void advanced_retain_page(uint64_t phys) {
    uint32_t idx = (uint32_t)(phys / PAGE_SIZE);
    if (idx >= ADV_PAGE_META_COUNT) return;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_page_meta_lock, &flags);
    if (advanced_page_meta[idx].refcount != 0xFFFFFFFFU) advanced_page_meta[idx].refcount++;
    advanced_page_meta[idx].last_used = timer_ticks;
    arkm_unlock_irqrestore(&advanced_page_meta_lock, flags);
}

void advanced_release_page(uint64_t phys) {
    uint32_t idx = (uint32_t)(phys / PAGE_SIZE);
    if (idx >= ADV_PAGE_META_COUNT) return;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_page_meta_lock, &flags);
    if (advanced_page_meta[idx].refcount) advanced_page_meta[idx].refcount--;
    advanced_page_meta[idx].last_used = timer_ticks;
    arkm_unlock_irqrestore(&advanced_page_meta_lock, flags);
}

int advanced_cow_insert(uint64_t virt, uint64_t phys) {
    uint64_t cr3 = (uint64_t)app_context.cr3;
    if (!cr3) return 0;
    return arkm_x_cow_register(cr3, virt, phys);
}

int advanced_handle_cow_fault(uint64_t fault_addr) {
    uint64_t cr3 = (uint64_t)app_context.cr3;
    if (!cr3) return 0;
    return arkm_x_cow_fault(cr3, fault_addr);
}

int advanced_fork_cow(uint64_t* parent_pml4, uint64_t* child_pml4) {
    /* Use the same address-space cloning and COW registry as ARKM-X7. The
     * legacy shallow-PML4 copy shared page tables across parent and child. */
    if (!parent_pml4 || !child_pml4) return 0;
    return arkm_x7_clone_user_tables(parent_pml4, child_pml4);
}

int advanced_dma_map(uint64_t phys, uint32_t length, uint32_t flags_in, uint64_t device) {
    /* This registry does not program VT-d/AMD-Vi. Keep it privileged-only so
     * a Ring-3 process cannot confuse software bookkeeping with DMA isolation. */
    if (aegis_currently_ring3() || !device || (flags_in & ~0x3U) != 0U ||
        !length || (phys & (PAGE_SIZE - 1ULL)) || length > (16U * 1024U * 1024U)) {
        arkm_prod_state.dma_validation_errors++;
        return -1;
    }
    uint64_t end = phys + (uint64_t)length - 1ULL;
    if (end < phys || end >= (uint64_t)TOTAL_PAGES * PAGE_SIZE) {
        arkm_prod_state.dma_validation_errors++;
        return -1;
    }
    uint64_t flags;
    arkm_lock_irqsave(&advanced_dma_lock, &flags);
    for (uint32_t i = 0; i < 64; i++) if (advanced_dma_mappings[i].length == 0) {
        advanced_dma_mappings[i].phys = phys;
        advanced_dma_mappings[i].length = length;
        advanced_dma_mappings[i].flags = flags_in;
        advanced_dma_mappings[i].device = device;
        arkm_unlock_irqrestore(&advanced_dma_lock, flags);
        return (int)i;
    }
    arkm_unlock_irqrestore(&advanced_dma_lock, flags);
    return -1;
}

void advanced_dma_unmap(int slot) {
    if (slot < 0 || slot >= 64) return;
    uint64_t flags;
    arkm_lock_irqsave(&advanced_dma_lock, &flags);
    advanced_dma_mappings[slot].length = 0;
    advanced_dma_mappings[slot].phys = 0;
    advanced_dma_mappings[slot].device = 0;
    advanced_dma_mappings[slot].flags = 0;
    arkm_unlock_irqrestore(&advanced_dma_lock, flags);
}

int advanced_map_2m(uint64_t* pml4_base, uint64_t virt, uint64_t phys, uint64_t flags_in) {
    if ((virt & 0x1FFFFFULL) || (phys & 0x1FFFFFULL)) return 0;
    uint64_t pml4_idx = (virt >> 39) & 0x1FF, pdp_idx = (virt >> 30) & 0x1FF, pd_idx = (virt >> 21) & 0x1FF;
    if (!(pml4_base[pml4_idx] & 1)) {
        uint64_t* p = (uint64_t*)pmm_alloc_page(); if (!p) return 0; memset(p,0,PAGE_SIZE); pml4_base[pml4_idx]=(uint64_t)p|0x07;
    }
    uint64_t* pdp=(uint64_t*)(pml4_base[pml4_idx]&~0xFFFULL);
    if (!(pdp[pdp_idx]&1)) {
        uint64_t* p=(uint64_t*)pmm_alloc_page(); if(!p)return 0; memset(p,0,PAGE_SIZE); pdp[pdp_idx]=(uint64_t)p|0x07;
    }
    uint64_t* pd=(uint64_t*)(pdp[pdp_idx]&~0xFFFULL);
    pd[pd_idx]=(phys & ~0x1FFFFFULL) | (flags_in & 0xFFFULL) | 0x80ULL | 0x1ULL;
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    return 1;
}

uint32_t advanced_reclaim(void) {
    uint32_t reclaimed = 0U;
    uint32_t cache_released = 0U;
    uint64_t pmm_irq = 0U;
    uint64_t meta_irq = 0U;
    __atomic_fetch_add(&advanced_reclaim_runs, 1U, __ATOMIC_RELAXED);

    /* PMM is the authority for bitmap/page-state mutations. Acquire PMM
     * before page metadata, matching allocation/free serialization and
     * preventing a concurrent allocator from receiving a reclaimed page. */
    arkm_lock_irqsave(&pmm_lock, &pmm_irq);
    arkm_lock_irqsave(&advanced_page_meta_lock, &meta_irq);
    for (uint32_t i = 0U; i < ADV_PAGE_META_COUNT && i < TOTAL_PAGES; ++i) {
        if (advanced_page_meta[i].refcount == 0U &&
            pmm_page_state[i] == PMM_PAGE_ALLOCATED && bitmap_test(i)) {
            bitmap_clear(i);
            pmm_page_state[i] = PMM_PAGE_FREE;
            advanced_page_meta[i].flags = 0U;
            reclaimed++;
        }
    }
    arkm_unlock_irqrestore(&advanced_page_meta_lock, meta_irq);
    arkm_unlock_irqrestore(&pmm_lock, pmm_irq);

    advanced_pressure_level = pmm_pressure_level();
    if (advanced_pressure_level >= 1U)
        cache_released = advanced_cache_reclaim_clean(ADV_PAGE_CACHE);
    if (advanced_pressure_level >= 2U)
        cache_released += pmm_cache_flush_all();
    __atomic_fetch_add(&advanced_reclaimed_pages, reclaimed, __ATOMIC_RELAXED);
    __atomic_fetch_add(&advanced_reclaimed_cache_pages, cache_released, __ATOMIC_RELAXED);
    __atomic_store_n(&advanced_reclaim_last_pressure, advanced_pressure_level, __ATOMIC_RELAXED);
    if (reclaimed == 0U && cache_released == 0U && advanced_pressure_level >= 2U) {
        __atomic_fetch_add(&advanced_reclaim_failures, 1U, __ATOMIC_RELAXED);
        __atomic_store_n(&arkm_oom_request_pending, 1U, __ATOMIC_RELEASE);
    }
    return reclaimed + cache_released;
}

uint64_t arkm_x_phys_of_page(uint32_t idx) {
    return (uint64_t)idx * PAGE_SIZE;
}

int arkm_x_page_is_free(uint32_t idx) {
    if (idx >= TOTAL_PAGES) return 0;
    return pmm_page_state[idx] == PMM_PAGE_FREE && !bitmap_test(idx);
}

uint64_t arkm_x_alloc_contiguous(uint32_t pages) {
    if (!pages || pages > TOTAL_PAGES) return 0;
    uint64_t flags;
    arkm_lock_irqsave(&pmm_lock, &flags);
    uint32_t start_min = (64U * 1024U * 1024U) / PAGE_SIZE;
    if (start_min >= TOTAL_PAGES) {
        arkm_unlock_irqrestore(&pmm_lock, flags);
        return 0;
    }
    for (uint32_t start = start_min; start + pages <= TOTAL_PAGES; start++) {
        uint32_t i = 0;
        for (; i < pages; i++) if (!arkm_x_page_is_free(start + i)) break;
        if (i != pages) { start += i; continue; }
        for (i = 0; i < pages; i++) {
            uint32_t idx = start + i;
            bitmap_set(idx);
            pmm_page_state[idx] = PMM_PAGE_ALLOCATED;
            advanced_page_allocated(idx);
            memset((void*)arkm_x_phys_of_page(idx), 0, PAGE_SIZE);
        }
        last_allocated_page = start + pages - 1U;
        arkm_unlock_irqrestore(&pmm_lock, flags);
        return arkm_x_phys_of_page(start);
    }
    arkm_unlock_irqrestore(&pmm_lock, flags);
    return 0;
}

uint64_t arkm_x_alloc_contiguous_aligned(uint32_t pages, uint32_t align_pages) {
    if (align_pages == 1U) return arkm_x_alloc_contiguous(pages);
    if (!pages || !align_pages || pages > TOTAL_PAGES) return 0;
    uint64_t irq;
    arkm_lock_irqsave(&pmm_lock, &irq);
    uint32_t start_min=(64U*1024U*1024U)/PAGE_SIZE;
    if (start_min>=TOTAL_PAGES) { arkm_unlock_irqrestore(&pmm_lock, irq); return 0; }
    uint32_t start=(start_min + align_pages - 1U) & ~(align_pages - 1U);
    for (; start + pages <= TOTAL_PAGES; start += align_pages) {
        uint32_t i=0;
        for (; i<pages; i++) if (!arkm_x_page_is_free(start+i)) break;
        if (i!=pages) continue;
        for (i=0; i<pages; i++) {
            uint32_t idx=start+i;
            bitmap_set(idx); pmm_page_state[idx]=PMM_PAGE_ALLOCATED; advanced_page_allocated(idx);
            memset((void*)arkm_x_phys_of_page(idx),0,PAGE_SIZE);
        }
        last_allocated_page=start+pages-1U;
        arkm_unlock_irqrestore(&pmm_lock, irq);
        return arkm_x_phys_of_page(start);
    }
    arkm_unlock_irqrestore(&pmm_lock, irq);
    return 0;
}

void arkm_x_free_contiguous(uint64_t phys, uint32_t pages) {
    if (!pages || (phys & (PAGE_SIZE - 1ULL))) return;
    uint32_t start = arkm_x_page_index(phys);
    if (start + pages > TOTAL_PAGES) return;
    uint64_t flags;
    arkm_lock_irqsave(&pmm_lock, &flags);
    for (uint32_t i = 0; i < pages; i++) {
        uint32_t idx = start + i;
        if (pmm_page_state[idx] == PMM_PAGE_ALLOCATED) {
            advanced_page_released(idx);
            if (advanced_page_reference_count(idx) == 0U) {
                pmm_page_state[idx] = PMM_PAGE_FREE;
                bitmap_clear(idx);
            }
        }
    }
    arkm_unlock_irqrestore(&pmm_lock, flags);
}

void arkm_x_mem_init(void) {
    spin_lock(&arkm_x_memory_lock);
    memset(arkm_x_memnodes, 0, sizeof(arkm_x_memnodes));
    arkm_x_memnode_count = 1;
    arkm_x_memnodes[0].active = 1;
    arkm_x_memnodes[0].id = 0;
    arkm_x_memnodes[0].page_base = 0;
    arkm_x_memnodes[0].page_end = TOTAL_PAGES;
    arkm_x_memnodes[0].cpu_mask = (total_cpu_cores >= 64U) ? ~0ULL :
                                   (total_cpu_cores ? ((1ULL << total_cpu_cores) - 1ULL) : 1ULL);
    for (uint32_t i = 0; i < TOTAL_PAGES; i++)
        if (pmm_page_state[i] == PMM_PAGE_FREE) arkm_x_memnodes[0].free_pages++;
    spin_unlock(&arkm_x_memory_lock);
}

void arkm_x_mem_refresh(void) {
    spin_lock(&arkm_x_memory_lock);
    if (!arkm_x_memnode_count) { spin_unlock(&arkm_x_memory_lock); return; }
    for (uint32_t n = 0; n < arkm_x_memnode_count; n++) arkm_x_memnodes[n].free_pages = 0;
    for (uint32_t i = 0; i < TOTAL_PAGES; i++) {
        if (pmm_page_state[i] != PMM_PAGE_FREE) continue;
        for (uint32_t n = 0; n < arkm_x_memnode_count; n++) {
            if (i >= arkm_x_memnodes[n].page_base && i < arkm_x_memnodes[n].page_end) {
                arkm_x_memnodes[n].free_pages++;
                break;
            }
        }
    }
    spin_unlock(&arkm_x_memory_lock);
}

int arkm_x_cow_register(uint64_t cr3, uint64_t virt, uint64_t phys) {
    /* Single registration path: the same CR3-aware table is used by clone,
     * page-fault recovery and legacy advanced_* entry points. */
    return arkm_x7_cow_add(cr3, virt, phys);
}

int arkm_x_cow_fault(uint64_t cr3, uint64_t fault_addr) {
    return arkm_x7_cow_fault(cr3, fault_addr);
}

uint64_t arkm_x8_swap_context_cr3(void) {
    if (app_context.cr3) return (uint64_t)app_context.cr3;
    if ((uint64_t)user_pml4) return (uint64_t)user_pml4;
    return 0;
}

int arkm_x_vm_range_safe(uint64_t addr, uint64_t length) {
    if (!length || addr < 0x20000000ULL || addr >= 0x70000000ULL) return 0;
    if (addr + length < addr || addr + length > 0x70000000ULL) return 0;
    return 1;
}

void arkm_x8_swap_probe(void) {
    arkm_x8_swap_backend = ARKM_X8_SWAP_BACKEND_NONE;
    arkm_x8_swap_capacity = 0U;
    arkm_x8_swap_base_lba = 0U;

    /* Do not guess that sectors near LBA 0 are free. Enabling swap on the boot
     * NVMe drive requires an explicit, reserved base + length from the build. */
    if (nvme_ready && ARKM_X8_NVME_SWAP_BASE_LBA > 0U &&
        ARKM_X8_NVME_SWAP_SECTORS >= ARKM_X8_SWAP_SECTORS &&
        ((uint64_t)ARKM_X8_NVME_SWAP_BASE_LBA +
         (uint64_t)ARKM_X8_NVME_SWAP_SECTORS) <= 0xFFFFFFFFULL) {
        arkm_x8_swap_base_lba = (uint32_t)ARKM_X8_NVME_SWAP_BASE_LBA;
        arkm_x8_swap_capacity = arkm_x8_swap_base_lba + (uint32_t)ARKM_X8_NVME_SWAP_SECTORS;
        arkm_x8_swap_backend = ARKM_X8_SWAP_BACKEND_NVME;
        qemu_serial_write("[SWAP] using explicitly reserved NVMe LBA region\n");
        return;
    }
    if (!arkm_x8_swap_disabled_logged) {
        qemu_serial_write("[SWAP] disabled: configure a dedicated NVMe swap LBA region\n");
        arkm_x8_swap_disabled_logged = 1U;
    }
}

uint64_t arkm_x8_swap_lba(uint32_t slot){
    return (uint64_t)arkm_x8_swap_base_lba + (uint64_t)slot * 8ULL;
}

void arkm_x8_swap_diag_clear_io(void) {
    arkm_x8_swap_diag_io_stage=0U;
    arkm_x8_swap_diag_lba=0U;
    arkm_x8_swap_diag_polls=0U;
    arkm_x8_swap_diag_op=0U;
    arkm_x8_swap_diag_cmd=0U;
    arkm_x8_swap_diag_status=0U;
    arkm_x8_swap_diag_wait_error=0U;
}

int arkm_x8_swap_test_page_create(arkm_x8_swap_test_page_t* t) {
    arkm_x8_swap_diag_page_create_stage=0U;
    if (!t) { arkm_x8_swap_diag_page_create_stage=1U; return 0; }
    memset(t,0,sizeof(*t));

    /* Separate each allocation failure so stage 2 is no longer ambiguous. */
    t->root=(uint64_t*)pmm_alloc_page();
    if (!t->root) { arkm_x8_swap_diag_page_create_stage=2U; goto fail; }
    t->pdp0=(uint64_t*)pmm_alloc_page();
    if (!t->pdp0) { arkm_x8_swap_diag_page_create_stage=3U; goto fail; }
    t->pd0=(uint64_t*)pmm_alloc_page();
    if (!t->pd0) { arkm_x8_swap_diag_page_create_stage=4U; goto fail; }

    memcpy(t->root,user_pml4,PAGE_SIZE);
    memcpy(t->pdp0,p3_table,PAGE_SIZE);
    for(uint32_t i=0;i<512U;i++) t->pd0[i]=p2_table[i]&~(1ULL<<2);
    t->pdp0[0]=(uint64_t)t->pd0|0x07ULL;
    t->root[0]=(uint64_t)t->pdp0|0x07ULL;
    arkm_x8_swap_diag_page_create_stage=6U;

    /* Select a supervisor-only 2-MiB identity leaf in the private low map. */
    for(uint64_t va=0x20000000ULL;va<0x40000000ULL;va+=0x200000ULL) {
        uint32_t pi=(uint32_t)((va>>21)&0x1FFULL);
        uint64_t pde=t->pd0[pi];
        if((pde&(ARKM_XVM_PRESENT|ARKM_XVM_PS))!=(ARKM_XVM_PRESENT|ARKM_XVM_PS)) continue;
        t->va=va;
        t->pd_index=pi;
        t->original_pde=pde;
        arkm_x8_swap_diag_page_create_stage=7U;
        void* page=pmm_alloc_page();
        if(!page) { arkm_x8_swap_diag_page_create_stage=8U; goto fail; }
        memset(page,0,PAGE_SIZE);
        uint64_t flags=ARKM_XVM_PRESENT|ARKM_XVM_USER|ARKM_XVM_WRITE;
        if(aegis_nxe_enabled) flags|=ARKM_XVM_NX;
        if(!app_vmm_map_user_page(t->root,va,(uint64_t)page,flags)) {
            pmm_free_page(page);
            arkm_x8_swap_diag_page_create_stage=9U;
            goto fail;
        }
        t->mapped=1U;
        uint64_t* pte=NULL;
        if(!arkm_xvm_walk(t->root,va,&pte)||!pte||!(*pte&ARKM_XVM_PRESENT)) {
            arkm_x8_swap_diag_page_create_stage=10U;
            goto fail;
        }
        arkm_x8_swap_diag_page_create_stage=11U;
        return 1;
    }
    /* No suitable inherited 2-MiB identity leaf exists in the selected range. */
    arkm_x8_swap_diag_page_create_stage=12U;
fail:
    /* Release the mapped test page too if validation failed after mapping. */
    if(t->mapped && t->root) {
        uint64_t* pte=NULL;
        if(arkm_xvm_walk(t->root,t->va,&pte) && pte) {
            uint64_t entry=*pte;
            *pte=0U;
            if((entry&ARKM_X_SWAP_MARK) && !(entry&ARKM_XVM_PRESENT)) {
                uint64_t enc=(entry>>ARKM_X_SWAP_SLOT_SHIFT)&0xFFFFFU;
                if(enc>0U && enc-1U<ARKM_X_SWAP_SLOTS)
                    arkm_x_swap_entries[(uint32_t)(enc-1U)].active=0U;
            } else if(entry&ARKM_XVM_PRESENT) {
                pmm_free_page((void*)(entry&0x000FFFFFFFFFF000ULL));
            }
        }
    }
    /* Release a partially built private page-directory split. */
    if(t->pd0 && t->va) {
        uint64_t cur=t->pd0[t->pd_index];
        if(cur!=t->original_pde && (cur&ARKM_XVM_PRESENT) && !(cur&ARKM_XVM_PS)) {
            t->pd0[t->pd_index]=t->original_pde;
            pmm_free_page((void*)(cur&~0xFFFULL));
        }
    }
    if(t->pd0) pmm_free_page(t->pd0);
    if(t->pdp0) pmm_free_page(t->pdp0);
    if(t->root) pmm_free_page(t->root);
    memset(t,0,sizeof(*t));
    return 0;
}

void arkm_x8_swap_test_page_destroy(arkm_x8_swap_test_page_t* t) {
    if(!t) return;
    if(t->root && t->mapped) {
        uint64_t* pte=NULL;
        if(arkm_xvm_walk(t->root,t->va,&pte) && pte) {
            uint64_t entry=*pte;
            *pte=0U;
            if((entry&ARKM_X_SWAP_MARK) && !(entry&ARKM_XVM_PRESENT)) {
                uint64_t enc=(entry>>ARKM_X_SWAP_SLOT_SHIFT)&0xFFFFFU;
                if(enc>0U && enc-1U<ARKM_X_SWAP_SLOTS) {
                    uint32_t slot=(uint32_t)(enc-1U);
                    if(arkm_x_swap_entries[slot].cr3==(uint64_t)t->root &&
                       arkm_x_swap_entries[slot].virt==t->va)
                        arkm_x_swap_entries[slot].active=0U;
                }
            } else if(entry&ARKM_XVM_PRESENT) {
                pmm_free_page((void*)(entry&0x000FFFFFFFFFF000ULL));
            }
        }
    }
    if(t->pd0 && t->va) {
        uint64_t cur=t->pd0[t->pd_index];
        t->pd0[t->pd_index]=t->original_pde;
        if(cur!=t->original_pde && (cur&ARKM_XVM_PRESENT) && !(cur&ARKM_XVM_PS))
            pmm_free_page((void*)(cur&~0xFFFULL));
    }
    if(t->pd0) pmm_free_page(t->pd0);
    if(t->pdp0) pmm_free_page(t->pdp0);
    if(t->root) pmm_free_page(t->root);
    memset(t,0,sizeof(*t));
}

int arkm_x_completion_cow_fault(uint64_t cr3, uint64_t fault_addr) {
    return arkm_x_cow_fault(cr3, fault_addr);
}

int arkm_x_completion_swap_fault(uint64_t cr3, uint64_t fault_addr) {
    return arkm_xswap_fault(cr3, fault_addr);
}

uint64_t arkm_x_completion_vm_map(uint64_t addr, uint64_t length, uint32_t prot, uint32_t flags) { return arkm_xvm_map(addr, length, prot, flags); }

int arkm_x_completion_vm_unmap(uint64_t addr, uint64_t length) { return arkm_xvm_unmap(addr, length); }

int arkm_x_completion_vm_protect(uint64_t addr, uint64_t length, uint32_t prot) { return arkm_xvm_protect(addr, length, prot); }

int arkm_x7_clone_user_tables(uint64_t* parent, uint64_t* child) {
    uint64_t p4e=parent[0];
    if(!(p4e&ARKM_XVM_PRESENT)) return 1;
    uint64_t* ppdp=(uint64_t*)(p4e&~0xFFFULL);
    /* The current COW metadata is page-granular. Do not silently share a
     * writable 2-MiB user leaf without 512 page references and split support. */
    for (uint32_t di = 0U; di < 2U; ++di) {
        if (!(ppdp[di] & (ARKM_XVM_PRESENT | ARKM_XVM_USER))) continue;
        uint64_t* preflight_pd = (uint64_t*)(ppdp[di] & ~0xFFFULL);
        for (uint32_t pi = 0U; pi < 512U; ++pi) {
            uint64_t pde = preflight_pd[pi];
            if ((pde & (ARKM_XVM_PRESENT | ARKM_XVM_USER | ARKM_XVM_PS)) ==
                (ARKM_XVM_PRESENT | ARKM_XVM_USER | ARKM_XVM_PS))
                return 0;
        }
    }
    uint64_t* cpdp=(uint64_t*)pmm_alloc_page(); if(!cpdp)return 0; memset(cpdp,0,PAGE_SIZE);
    for(uint32_t i=0;i<512;i++) cpdp[i]=ppdp[i];
    child[0]=(uint64_t)cpdp|0x07ULL;
    for(uint32_t di=0;di<512;di++){
        if(!(ppdp[di]&ARKM_XVM_PRESENT) || !(ppdp[di]&ARKM_XVM_USER)) continue;
        if(ppdp[di]&ARKM_XVM_PS) continue;
        uint64_t* ppd=(uint64_t*)(ppdp[di]&~0xFFFULL); uint64_t* cpd=(uint64_t*)pmm_alloc_page(); if(!cpd)return 0; memset(cpd,0,PAGE_SIZE); cpdp[di]=(uint64_t)cpd|0x07ULL;
        for(uint32_t pi=0;pi<512;pi++){
            if(!(ppd[pi]&ARKM_XVM_PRESENT) || !(ppd[pi]&ARKM_XVM_USER)) { cpd[pi]=ppd[pi]; continue; }
            if(ppd[pi]&ARKM_XVM_PS){ cpd[pi]=ppd[pi]&~ARKM_XVM_WRITE; continue; }
            uint64_t* ppt=(uint64_t*)(ppd[pi]&~0xFFFULL); uint64_t* cpt=(uint64_t*)pmm_alloc_page(); if(!cpt)return 0; memset(cpt,0,PAGE_SIZE); cpd[pi]=(uint64_t)cpt|0x07ULL;
            for(uint32_t ti=0;ti<512;ti++){
                uint64_t e=ppt[ti]; if(!(e&ARKM_XVM_PRESENT) || !(e&ARKM_XVM_USER)){cpt[ti]=e;continue;}
                uint64_t va=((uint64_t)di<<30)|((uint64_t)pi<<21)|((uint64_t)ti<<12);
                uint64_t phys=e&0x000FFFFFFFFFF000ULL;
                e&=~ARKM_XVM_WRITE; e|=ARKM_X7_COW_MARK;
                ppt[ti]=e; cpt[ti]=e;
                if(!arkm_x7_cow_add((uint64_t)parent,va,phys) || !arkm_x7_cow_add((uint64_t)child,va,phys)) return 0;
                advanced_retain_page(phys);
                if((uint64_t)parent==((uint64_t)app_context.cr3))
                    (void)arkm_tlb_shootdown_cr3((uint64_t)parent, va);
            }
        }
    }
    return 1;
}

int arkm_x7_prepare_fork(uint64_t* parent_pml4, uint64_t* child_pml4) {
    if(!parent_pml4||!child_pml4) return 0;
    if(!arkm_x7_clone_user_tables(parent_pml4,child_pml4)) return 0;
    uint32_t nsid=arkm_x7_ns_current_id();
    (void)arkm_x7_ns_bind_cr3((uint64_t)child_pml4,nsid);
    return 1;
}

int arkm_x7_swap_fault(uint64_t cr3, uint64_t fault_addr) {
    uint64_t va=fault_addr&~(PAGE_SIZE-1ULL); uint64_t* pte=NULL;
    if(!arkm_xvm_walk((uint64_t*)cr3,va,&pte)||!pte) return 0;
    if(!(*pte & ARKM_X_SWAP_MARK) || (*pte&ARKM_XVM_PRESENT)) return 0;
    return arkm_xswap_fault(cr3,va);
}

int arkm_x7_reclaim_for_process(uint64_t cr3, uint32_t owner_pid) {
    if (!cr3 || !owner_pid || arkm_cr3_active_on_any_cpu(cr3)) return 0;
    uint64_t best_va = 0ULL;
    uint64_t best_age = 0ULL;
    uint32_t best_prot = 3U;
    int found = 0;
    for (uint32_t i = 0U; i < ARKM6_MAX_VM_AREAS; ++i) {
        arkm6_vm_area_t* area = &arkm6_vm_areas[i];
        if (!area->active || area->owner_pid != owner_pid || area->huge) continue;
        if (area->length == 0ULL || area->length > UINT64_MAX - area->virt) continue;
        for (uint64_t off = 0ULL; off < area->length; off += PAGE_SIZE) {
            uint64_t va = area->virt + off;
            uint64_t* pte = NULL;
            if (!arkm_xvm_walk((uint64_t*)cr3, va, &pte) || !pte ||
                !(*pte & ARKM_XVM_PRESENT)) continue;
            if (*pte & (ARKM_X7_COW_MARK | ADV_VM_COW)) continue;
            uint64_t phys = *pte & 0x000FFFFFFFFFF000ULL;
            uint32_t page_index = (uint32_t)(phys / PAGE_SIZE);
            if (page_index >= TOTAL_PAGES ||
                pmm_page_state[page_index] == PMM_PAGE_RESERVED) continue;
            if (*pte & ARKM_X7_PTE_ACCESSED) {
                *pte &= ~ARKM_X7_PTE_ACCESSED;
                continue;
            }
            uint64_t age = timer_ticks > arkm_x7_last_reclaim_scan ?
                           timer_ticks - arkm_x7_last_reclaim_scan : 0ULL;
            if (!found || age >= best_age) {
                best_age = age;
                best_va = va;
                best_prot = area->prot;
                found = 1;
            }
        }
    }
    if (!found) return 0;
    arkm_x7_last_reclaim_scan = timer_ticks;
    return arkm_xswap_out(cr3, best_va, best_prot) >= 0 ? 1 : 0;
}

int arkm_x7_reclaim_one(void) {
    uint64_t cr3 = arkm_x8_swap_context_cr3();
    uint32_t pid = cr3 ? arkm_process_pid_for_cr3(cr3) : 0U;
    return arkm_x7_reclaim_for_process(cr3, pid);
}

int arkm_x_owned_frame(uint64_t phys) {
    if ((phys & (PAGE_SIZE - 1ULL)) != 0ULL) return 0;
    uint64_t idx64 = phys / PAGE_SIZE;
    if (idx64 >= TOTAL_PAGES) return 0;
    return pmm_page_state[(uint32_t)idx64] == PMM_PAGE_ALLOCATED;
}

int arkm_x8_reclaim_roundtrip(void) {
    arkm_x8_swap_diag_test_stage=20U;
    arkm_x8_swap_diag_clear_io();
    if(arkm_x8_swap_backend==ARKM_X8_SWAP_BACKEND_NONE) { arkm_x8_swap_diag_test_stage=21U; return -1; }
    arkm_x8_swap_test_page_t test_page;
    if(!arkm_x8_swap_test_page_create(&test_page)) { arkm_x8_swap_diag_test_stage=22U; return 0; }
    uint64_t cr3=(uint64_t)test_page.root;
    uint64_t va=test_page.va;
    uint64_t* pte=NULL;
    int ok=arkm_xvm_walk((uint64_t*)cr3,va,&pte) && pte && (*pte&ARKM_XVM_PRESENT);
    int swapped=0, restored_ok=0;
    const uint8_t first=0xA9U, last=0x5AU;
    if(!ok) arkm_x8_swap_diag_test_stage=23U;
    if(ok) {
        uint64_t phys=*pte&0x000FFFFFFFFFF000ULL;
        ((uint8_t*)phys)[0]=first;
        ((uint8_t*)phys)[PAGE_SIZE-1U]=last;
        *pte&=~ARKM_X7_PTE_ACCESSED;
        __asm__ volatile("invlpg (%0)"::"r"(va):"memory");
        arkm_x8_swap_diag_test_stage=24U;
        swapped=arkm_xswap_out(cr3,va,0x3U)>=0;
        ok=swapped;
        arkm_x8_swap_diag_test_stage=ok?25U:26U;
    }
    if(ok) {
        restored_ok=arkm_x7_swap_fault(cr3,va)>0;
        ok=restored_ok;
        arkm_x8_swap_diag_test_stage=ok?27U:28U;
    }
    if(ok) {
        if(arkm_xvm_walk((uint64_t*)cr3,va,&pte) && pte && (*pte&ARKM_XVM_PRESENT)) {
            uint64_t phys=*pte&0x000FFFFFFFFFF000ULL;
            ok=((uint8_t*)phys)[0]==first && ((uint8_t*)phys)[PAGE_SIZE-1U]==last;
            arkm_x8_swap_diag_test_stage=ok?29U:30U;
        } else { ok=0; arkm_x8_swap_diag_test_stage=31U; }
    }

    /* Cleanup owns the private root and page tables; it also releases a slot
       if page-in failed, without unmapping or freeing anything in the active root. */
    arkm_x8_swap_test_page_destroy(&test_page);
    return ok;
}
