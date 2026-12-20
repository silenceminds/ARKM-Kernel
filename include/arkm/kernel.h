#ifndef ARKM_KERNEL_H
#define ARKM_KERNEL_H

#include "arkm/types.h"
#include "arkm/arch.h"
#include "arkm/mm.h"
#include "arkm/sched.h"
#include "arkm/security.h"
#include "arkm/drivers.h"
#include "arkm/fs.h"
#include "arkm/net.h"
#include "arkm/ui.h"
#include "arkm/syscall.h"
#include "arkm/hal.h"
#include "arkm/docker.h"

extern uint32_t local_kernel_ip;
extern volatile uint8_t ping_reply_received;
extern volatile uint32_t ping_target_ip;
extern volatile uint16_t ping_identifier;
extern volatile uint16_t ping_sequence;
extern posix_inode_t inode_table[MAX_FILES];
extern volatile uint8_t arkm_x7_ready;
extern volatile uint32_t arkm_init_ready_mask;
extern volatile uint32_t arkm_init_failed_mask;
extern arkm_prod_state_t arkm_prod_state;
extern volatile int kconf_bg;
extern volatile int kconf_nic;
extern uint8_t arkm_ramdisk[ARKM_RAMDISK_SECTORS * 512U] __attribute__((aligned(4096)));
extern uint8_t arkm_ramdisk_active;
extern uint32_t state_file_lba;
extern uint32_t state_file_size;
extern uint64_t user_pml4[512] __attribute__((aligned(4096)));
extern uint64_t user_pdp[512] __attribute__((aligned(4096)));
extern uint64_t user_pd[512] __attribute__((aligned(4096)));
extern uint8_t arkm_efi_boot_path;
extern struct RSDPDescriptor arkm_mb2_rsdp_copy;
extern uint32_t arkm_mb2_rsdp_valid;
extern uint32_t back_buffer[1280 * 720];
extern uint32_t screen_height;
extern uint32_t screen_pitch;
extern volatile uint32_t screen_dirty;
extern volatile uint32_t screen_full_dirty;
extern volatile uint32_t screen_damage_valid;
extern volatile int32_t screen_damage_x0;
extern volatile int32_t screen_damage_y0;
extern volatile int32_t screen_damage_x1;
extern volatile int32_t screen_damage_y1;
extern volatile uint8_t hardware_discovery_visible;
extern uint8_t hw_vga_detected;
extern char cmd_buffer[256];
extern uint32_t cmd_idx;
extern uint8_t ring0_stack[8192] __attribute__((aligned(16)));
extern uint8_t ist1_stack[8192] __attribute__((aligned(16)));
extern uint8_t ring0_stack_ap_array[32][8192] __attribute__((aligned(16)));
extern uint8_t ist1_stack_ap_array[32][8192] __attribute__((aligned(16)));
extern volatile uint32_t fault_chain_counter;
extern arkm_irq_override_t arkm_irq_overrides[ARKM_IRQ_OVERRIDE_MAX];
extern uint32_t arkm_irq_override_count;
extern volatile uint16_t* cores_awake_count;
extern volatile uint64_t arkm_oom_stop_cr3;
extern volatile uint32_t arkm_oom_stop_pid;
extern volatile uint32_t arkm_oom_stop_ack;
extern volatile uint32_t arkm_oom_stop_reason;
extern volatile uint32_t arkm_oom_request_pending;
extern volatile uint32_t arkm_oom_inflight;
extern volatile uint64_t arkm_oom_last_request_tick;
extern volatile uint32_t arkm_x7_s3_request_pending;
extern volatile uint32_t arkm_x7_s3_requested;
extern volatile uint64_t arkm_x7_s3_parked_mask;
extern uint32_t timer_ticks;
extern volatile uint32_t arkm_irq_vector20_count;
extern volatile uint32_t arkm_irq_vector21_count;
extern volatile uint32_t arkm_irq_vector2c_count;
extern uint16_t rx_tail;
extern uint16_t tx_tail;
extern float weights[8][5];
extern const char kbd_us[128];
extern const char kbd_us_shift[128];
extern const uint8_t font8x8[95][8];
extern uint32_t arkm_resource_generation;
extern volatile uint8_t arkm_resource_ready;
extern uint8_t arkm_efi_static_memory_map[ARKM_EFI_STATIC_MAP_BYTES] __attribute__((aligned(16)));
extern uint32_t advanced_pressure_level;
extern advanced_trace_event_t advanced_trace_buffer[ADV_TRACE_SIZE];
extern volatile uint32_t advanced_trace_head;
extern advanced_probe_t advanced_probes[64];
extern advanced_dma_mapping_t advanced_dma_mappings[64];
extern uint64_t advanced_watchdog_last_tick;
extern uint32_t advanced_watchdog_counter;
extern uint32_t advanced_watchdog_failures;
extern uint64_t advanced_features;
extern arkm_x_memnode_t arkm_x_memnodes[ARKM_X_MEM_NODES];
extern uint32_t arkm_x_memnode_count;
extern arkm_x_huge_area_t arkm_x_huge_areas[ARKM_X_HUGE_AREAS];
extern arkm_x_dma_slot_t arkm_x_dma_slots[ARKM_X_DMA_SLOTS];
extern uint32_t arkm_x_hid_key_events;
extern uint8_t arkm_x_initialized;
extern arkm_x7_power_t arkm_x7_power;
extern volatile uint32_t arkm_x7_hid_pollers;
extern volatile uint8_t arkm_x7_ready;
void arkm_init_mark(uint32_t mask);
void arkm_init_fail(uint32_t mask);
int arkm_init_has(uint32_t mask);
int arkm_x_map_mmio_identity(uint64_t phys_base, uint64_t length);
uint64_t arkm_x_map_mmio_alias(uint64_t phys_base, uint64_t length, uint64_t virt_base);
int extract_param(char* cmd);
void extract_string_param(char* cmd, char* out_param);
int check_fast_path(const char* cmd);
void ap_core3_loop(void);
void stability_check_bug();
__attribute__((noinline)) int arkm_capture_ring3_fault(uint64_t vector, uint64_t error_code, arkm_ring3_fault_snapshot_t* out);
void arkm_report_ring3_fault(uint64_t vector, uint64_t error_code, const arkm_ring3_fault_snapshot_t* f);
void user_idle_loop();
void enter_ring_3();
int arkm_efi_read_memory_map( arkm_efi_get_memory_map_fn get_memory_map, arkm_efi_allocate_pool_fn allocate_pool, uint8_t **buffer, uint64_t *capacity, uint64_t *map_key);
void arkm_efi_debug_hex64(const char *label, uint64_t value);
int arkm_efi_prepare_multiboot2(uint64_t mbi_phys);
void advanced_trace(uint16_t type, uint64_t a, uint64_t b);
int advanced_dma_map(uint64_t phys, uint32_t length, uint32_t flags_in, uint64_t device);
void advanced_dma_unmap(int slot);
int advanced_map_2m(uint64_t* pml4_base, uint64_t virt, uint64_t phys, uint64_t flags_in);
void advanced_watchdog_tick(void);
int arkm_prod_validate_invariants(void);
void arkm_prod_init(void);
void arkm_prod_tick(void);
void arkm_prod_report(void);
int arkm_production_self_test(void);
void advanced_kernel_tick(void);
void advanced_kernel_init(void);
void kernel_main();
void arkm_x_mem_init(void);
void arkm_x_mem_refresh(void);
int arkm_x_vm_range_safe(uint64_t addr, uint64_t length);
void arkm_x_report(void);
void arkm_x_init(void);
void arkm_x_tick(void);
void arkm_x_completion_init(void);
void arkm_x_completion_tick(void);
uint64_t arkm_x_completion_vm_map(uint64_t addr, uint64_t length, uint32_t prot, uint32_t flags);
int arkm_x_completion_vm_unmap(uint64_t addr, uint64_t length);
int arkm_x_completion_vm_protect(uint64_t addr, uint64_t length, uint32_t prot);
int arkm_x7_clone_user_tables(uint64_t* parent, uint64_t* child);
int arkm_x7_prepare_fork(uint64_t* parent_pml4, uint64_t* child_pml4);
int arkm_x_owned_frame(uint64_t phys);
void arkm_resource_manager_worker(void);
int arkm_x7_net6_ingress(uint8_t* raw, uint16_t len);
int arkm_x7_vmx_write(uint64_t field,uint64_t value);
int arkm_x7_vmx_read(uint64_t field,uint64_t* value);
int arkm_x7_vmx_basic_setup(void);
void arkm_x7_vmcs_segment(uint64_t sel_field,uint64_t limit_field,uint64_t ar_field,uint16_t sel,uint32_t limit,uint32_t ar);
int arkm_x7_vmx_run_guest(void);
void arkm_x7_vm_free_guest(void);
int arkm_x7_power_s3_available(void);
int arkm_x7_power_probe_deep(void);
int arkm_x7_power_s3(void);
void arkm_x7_init(void);
void arkm_x7_tick(void);

#endif /* ARKM_KERNEL_H */
