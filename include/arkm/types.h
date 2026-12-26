#ifndef ARKM_TYPES_H
#define ARKM_TYPES_H

#include <stdint.h>
#include <stddef.h>
extern void idt_flush(uint64_t);
extern void keyboard_stub();
extern void timer_stub();
extern void syscall_stub();
extern void mouse_stub();
extern void arkm_tlb_shootdown_stub(void);
extern void arkm_process_stop_stub(void);
extern void arkm_ring3_oom_trampoline(void);
extern uint8_t ap_trampoline[];
extern uint8_t ap_trampoline_end[];
extern uint64_t p4_table[512];
extern uint64_t p3_table[512];
extern uint64_t p2_table[512];
extern void isr8_stub(void);
extern void isr13_stub(void);
extern void isr14_stub(void);
typedef volatile int spinlock_t;
#define ARKM_RM_MEMORY  1U
#define ARKM_RM_STORAGE 2U
#define ARKM_RM_HANDLES 3U
#define ARKM_RM_IPC     4U
#define ARKM_RM_DMA     5U
#define ARKM_RM_CHILDREN 6U
#define ARKM_RM_SOCKETS  7U
int arkm_rm_reserve(uint32_t pid, uint32_t resource, uint64_t amount);
int arkm_rm_reserve_identity(uint32_t pid, uint32_t generation,
                                    uint32_t resource, uint64_t amount);
void arkm_rm_commit(uint32_t pid, uint32_t resource, uint64_t amount);
void arkm_rm_commit_identity(uint32_t pid, uint32_t generation,
                                    uint32_t resource, uint64_t amount);
void arkm_rm_cancel(uint32_t pid, uint32_t resource, uint64_t amount);
void arkm_rm_cancel_identity(uint32_t pid, uint32_t generation,
                                    uint32_t resource, uint64_t amount);
void arkm_rm_release(uint32_t pid, uint32_t resource, uint64_t amount);
void arkm_rm_release_identity(uint32_t pid, uint32_t generation, uint32_t resource, uint64_t amount);
void arkm_rm_io_identity(uint32_t pid, uint32_t generation,
                                uint64_t read_bytes, uint64_t write_bytes);
void arkm_rm_network_identity(uint32_t pid, uint32_t generation,
                                     uint64_t rx_bytes, uint64_t tx_bytes);
void arkm_rm_capabilities(uint32_t pid, uint64_t caps);
void arkm_rm_fault(uint32_t pid);
void arkm_rm_exit(uint32_t pid, uint32_t generation);
void arkm_rm_begin_stop(uint32_t pid, uint32_t generation);
void arkm_rm_cleanup_owner(uint32_t pid, uint32_t generation, uint64_t cr3);
int luna_close_handle_owner(uint32_t handle, uint32_t expected_pid, uint32_t expected_generation, int force);
void arkm_xdma_cleanup_owner(uint32_t pid, uint32_t generation);
int arkm_rm_set_domain(uint32_t pid, uint32_t domain_id, uint64_t memory_pages);
void arkm_rm_init(void);
void arkm_tsc_init(void);
void arkm_tsc_calibrate_cross_core(void);
uint64_t arkm_tsc_read_raw(void);
int advanced_cache_lookup(uint64_t lba, uint8_t* out);
uint32_t advanced_page_reference_count(uint32_t page_index);
uint32_t arkm_xswap_reclaim_one(void);
int arkm_address_space_destroy(uint64_t cr3, uint32_t pid);
uint64_t arkm_address_space_resident_pages(uint64_t cr3);
void arkm_x7_ns_release_binding(uint64_t cr3);
int advanced_cache_store(uint64_t lba, const uint8_t* data, uint8_t dirty);
uint32_t advanced_cache_reclaim_clean(uint32_t limit);
uint32_t advanced_cache_retry_dirty(uint32_t limit);
void advanced_cache_invalidate_clean(uint64_t lba);
int arkm_storage_write_sector_raw(uint32_t lba, const uint8_t* buffer);
void microkernel_restart_worker(void);
void arkm_service_capture_process_policy(uint32_t service_id, uint64_t cr3);
void arkm_service_restore_process_policy(uint64_t cr3, uint64_t capabilities,
                                               uint64_t affinity_mask, uint32_t domain_id,
                                               uint32_t uid, uint32_t gid);
int advanced_capability_set(uint64_t cr3, uint32_t caps);
uint32_t arkm6_capabilities_to_advanced(uint64_t caps);
int arkm_rm_periodic_admit(uint32_t pid, uint32_t generation, uint32_t kind, uint64_t bytes);
#define ARKM_RM_PERIODIC_IO 1U
#define ARKM_RM_PERIODIC_NETWORK 2U
int arkm_rm_attach(uint32_t slot, uint32_t pid, uint64_t cr3, uint32_t domain_id, uint64_t capabilities, uint32_t* out_generation);
uint32_t arkm_rm_generation_for_pid(uint32_t pid);
void arkm_rm_user_enter(void);
void arkm_rm_user_leave(void);
int arkm_rm_cpu_throttled(uint32_t pid);
#ifndef _SSIZE_T_DEFINED
#define _SSIZE_T_DEFINED
typedef long ssize_t;
#endif
typedef struct {
    uint32_t timestamp;
    uint8_t event_type;
    uint64_t data;
} telemetry_event_t;
typedef struct heap_block {
    size_t size;
    int is_free;
    struct heap_block* next;
    uint64_t canary;                    // Canary value added for strict memory safety
} heap_block_t;
#define HEAP_CANARY 0xDEADBEEFCAFEBEEFULL
struct fat32_bpb {
    uint8_t  jmp[3];
    char     oem[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  num_fats;
    uint16_t root_entries;
    uint16_t total_sectors_16;
    uint8_t  media;
    uint16_t sectors_per_fat_16;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    uint32_t sectors_per_fat_32;
    uint16_t flags;
    uint16_t version;
    uint32_t root_cluster;
} __attribute__((packed));
struct fat_dir_entry {
    char     name[8];
    char     ext[3];
    uint8_t  attr;
    uint8_t  nt_res;
    uint8_t  crt_time_tenth;
    uint16_t crt_time;
    uint16_t crt_date;
    uint16_t last_acc_date;
    uint16_t first_cluster_high;
    uint16_t wrt_time;
    uint16_t wrt_date;
    uint16_t first_cluster_low;
    uint32_t file_size;
} __attribute__((packed));
typedef struct {
    int in_use;
    int type; 
    uint32_t current_offset;
    uint32_t start_lba;
    uint32_t file_size;
    char target_stream[32];
} file_descriptor_t;
typedef struct { 
    char name[32]; 
    uint32_t start_lba; 
    uint32_t size_bytes; 
    int valid; 
} vfs_node_t;
#define WINDOW_BUFFER_STRIDE        1280U
#define WINDOW_BUFFER_HEIGHT        720U
#define WINDOW_BUFFER_PIXELS        (WINDOW_BUFFER_STRIDE * WINDOW_BUFFER_HEIGHT)
#define WINDOW_MIN_WIDTH            160
#define WINDOW_MIN_HEIGHT           100
#define WINDOW_BORDER_SIZE          2
#define WINDOW_SCROLLBAR_WIDTH      12
#define WINDOW_RESIZE_GRIP          14
#define WINDOW_DEFAULT_CONTENT_W    640
#define WINDOW_DEFAULT_CONTENT_H    480
#define WINDOW_FLAG_MOVABLE         0x01U
#define WINDOW_FLAG_RESIZABLE       0x02U
#define WINDOW_FLAG_SCROLLABLE      0x04U
#define WINDOW_FLAG_DECORATED       0x08U
#define WINDOW_FLAG_MAXIMIZED       0x10U
#define WINDOW_SPECIAL_CONSOLE      0U
#define WINDOW_SPECIAL_DASHBOARD    1U
typedef struct { 
    int x, y, w, h, z, id; 
    int content_w, content_h;
    int scroll_x, scroll_y;
    int saved_x, saved_y, saved_w, saved_h;
    int min_w, min_h;
    uint32_t* buffer; 
    uint8_t visible; 
    uint8_t flags;
} window_t;
struct idt_entry_64 { 
    uint16_t offset_low; 
    uint16_t selector; 
    uint8_t ist; 
    uint8_t type_attr; 
    uint16_t offset_mid; 
    uint32_t offset_high; 
    uint32_t zero; 
} __attribute__((packed));
struct idt_ptr_64 { 
    uint16_t limit; 
    uint64_t base; 
} __attribute__((packed));
struct tss_entry_64 { 
    uint32_t reserved0; 
    uint64_t rsp0; 
    uint64_t rsp1; 
    uint64_t rsp2; 
    uint64_t reserved1; 
    uint64_t ist[7]; 
    uint32_t reserved2; 
    uint32_t reserved3; 
    uint16_t reserved4; 
    uint16_t iopb_offset; 
} __attribute__((packed));
struct gdt_ptr_64 { 
    uint16_t limit; 
    uint64_t base; 
} __attribute__((packed));
#define EI_NIDENT 16
struct Elf64_Ehdr { 
    unsigned char e_ident[EI_NIDENT]; 
    uint16_t e_type; 
    uint16_t e_machine; 
    uint32_t e_version; 
    uint64_t e_entry; 
    uint64_t e_phoff; 
    uint64_t e_shoff; 
    uint32_t e_flags; 
    uint16_t e_ehsize; 
    uint16_t e_phentsize; 
    uint16_t e_phnum; 
    uint16_t e_shentsize; 
    uint16_t e_shnum; 
    uint16_t e_shstrndx; 
} __attribute__((packed));
struct Elf64_Phdr { 
    uint32_t p_type; 
    uint32_t p_flags; 
    uint64_t p_offset; 
    uint64_t p_vaddr; 
    uint64_t p_paddr; 
    uint64_t p_filesz; 
    uint64_t p_memsz; 
    uint64_t p_align; 
} __attribute__((packed));
struct ACPISDTHeader { 
    char Signature[4]; 
    uint32_t Length; 
    uint8_t Revision; 
    uint8_t Checksum; 
    char OEMID[6]; 
    char OEMTableID[8]; 
    uint32_t OEMRevision; 
    uint32_t CreatorID; 
    uint32_t CreatorRevision; 
} __attribute__((packed));
struct RSDPDescriptor { 
    char Signature[8]; 
    uint8_t Checksum; 
    char OEMID[6]; 
    uint8_t Revision; 
    uint32_t RsdtAddress; 

    /* ACPI 2.0+ extension. */
    uint32_t Length; 
    uint64_t XsdtAddress; 
    uint8_t ExtendedChecksum; 
    uint8_t Reserved[3]; 
} __attribute__((packed));
typedef struct {
    struct ACPISDTHeader h;
    uint64_t reserved;
} __attribute__((packed)) arkm_pci_mcfg_header_t;
typedef struct {
    uint64_t base_address;
    uint16_t segment_group;
    uint8_t start_bus;
    uint8_t end_bus;
    uint32_t reserved;
} __attribute__((packed)) arkm_pci_mcfg_entry_t;
struct MADT { 
    struct ACPISDTHeader h; 
    uint32_t LocalApicAddress; 
    uint32_t Flags; 
} __attribute__((packed));
#define ARKM_IOAPIC_MAX       4U
#define ARKM_IRQ_OVERRIDE_MAX 16U
#define ARKM_IOAPIC_MASKED    (1U << 16)
typedef struct {
    uint32_t phys_base;
    uint32_t gsi_base;
    uint32_t redirection_count;
    uint8_t valid;
} arkm_ioapic_desc_t;
typedef struct {
    uint8_t source_irq;
    uint8_t bus;
    uint16_t flags;
    uint32_t gsi;
    uint8_t valid;
} arkm_irq_override_t;
#define MAX_TASKS 8
#define ARKM_SCHED_BOOTSTRAP_SLOT (MAX_TASKS - 1U)
#define TASK_FREE 0
#define TASK_RUNNING 1
#define TASK_SLEEPING 2
typedef struct {
    uint32_t id;
    int state;
    uint32_t execution_count;
    void (*entry_point)();
} task_t;
#define MAX_WINDOWS 8
#define MAX_FILES 16
#define PT_LOAD 1
#define TELEMETRY_SIZE 256
#define MAX_IPC_MESSAGES 64
typedef struct {
    uint32_t sender_id;
    uint32_t receiver_id;
    uint32_t type;       
    char payload[128];
    int valid;
} ipc_message_t;
typedef struct {
    int x, y;
    int left_click, right_click;
    int prev_left_click;
    int active_window_focus;
    int is_dragging;
    int drag_offset_x;
    int drag_offset_y;
    int is_resizing;
    int resize_start_x, resize_start_y;
    int resize_start_w, resize_start_h;
    int is_scroll_dragging;
    int scroll_drag_start_y;
    int scroll_drag_start_offset;
    int wheel_delta;
} mouse_state_t;
typedef struct { 
    uint64_t ptr; 
    uint16_t len; 
} net_packet_t;
typedef struct { 
    int x, y, w, h; 
    uint32_t color; 
} ui_rect_t;
typedef struct { 
    int x, y; 
    uint32_t color; 
    char text[64]; 
} ui_text_t;
typedef struct {
    /* SAVE_GPRS order from idt.s, followed by the five-qword long-mode IRET frame. */
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t rip, cs, rflags;
    /* In 64-bit mode IRETQ consumes RSP and SS for same-CPL and privilege returns. */
    uint64_t rsp, ss;
} cpu_context_t;
_Static_assert(offsetof(cpu_context_t, rip) == 15U * sizeof(uint64_t),
               "timer GPR save order must match cpu_context_t");
_Static_assert(offsetof(cpu_context_t, rsp) == 18U * sizeof(uint64_t),
               "long-mode IRET RSP/SS tail must follow RIP/CS/RFLAGS");
typedef struct {
    uint32_t id;
    int state;               // 0: FREE, 1: RUNNING, 2: PAUSED
    uint32_t time_slice;     
    cpu_context_t* context;  
} preemptive_thread_t;
#define TASK_STACK_SIZE 16384
typedef volatile struct {
    uint32_t clb, clbu, fb, fbu, is, ie, cmd, res0, tfd, sig, ssts, sctl, serr, sact, ci, sntf, fbs;
    uint32_t res1[11];
    uint32_t vendor[4];
} hba_port_t;
typedef volatile struct {
    uint32_t cap, ghc, is, pi, vs, ccc_ctl, ccc_pts, em_loc, em_ctl, cap2, bohc;
    uint8_t res[0x74];
    uint8_t vendor[0x60];
    hba_port_t ports[32];
} hba_mem_t;
typedef enum {
    FIS_TYPE_REG_H2D    = 0x27, 
    FIS_TYPE_REG_D2H    = 0x34, 
    FIS_TYPE_DMA_ACT    = 0x39, 
    FIS_TYPE_DMA_SETUP  = 0x41, 
    FIS_TYPE_DATA       = 0x46, 
    FIS_TYPE_BIST       = 0x58, 
    FIS_TYPE_PIO_SETUP  = 0x5F, 
    FIS_TYPE_DEV_BITS   = 0xA1, 
} fis_type_t;
typedef struct {
    uint8_t  fis_type;     
    uint8_t  pmport:4;     
    uint8_t  rsv0:3;       
    uint8_t  c:1;          
    uint8_t  command;      
    uint8_t  featurel;     
    uint8_t  lba0;         
    uint8_t  lba1;         
    uint8_t  lba2;         
    uint8_t  device;       
    uint8_t  lba3;         
    uint8_t  lba4;         
    uint8_t  lba5;         
    uint8_t  featureh;     
    uint8_t  countl;       
    uint8_t  counth;       
    uint8_t  icc;          
    uint8_t  control;      
    uint32_t rsv1;         
} __attribute__((packed)) fis_reg_h2d_t;
typedef struct {
    uint8_t  cfl:5;        
    uint8_t  a:1;          
    uint8_t  c:1;          
    uint8_t  p:1;          
    uint8_t  r:1;          
    uint8_t  b:1;          
    uint8_t  c_clear:1;    
    uint8_t  rsv0:1;       
    uint8_t  pmp:4;        
    uint16_t prdtl;        
    volatile uint32_t prdbc; 
    uint32_t ctba;         
    uint32_t ctbau;        
    uint32_t rsv1[4];      
} __attribute__((packed)) ahci_cmd_header_t;
typedef struct {
    uint32_t dba;
    uint32_t dbau;
    uint32_t reserved;
    uint32_t dbc_ioc;
} __attribute__((packed)) ahci_prdt_entry_t;
typedef struct {
    uint8_t  cfis[64];
    uint8_t  acmd[16];
    uint8_t  rsv[48];
    ahci_prdt_entry_t prdt_entry[1];
} __attribute__((packed)) ahci_cmd_tbl_t;
_Static_assert(sizeof(ahci_prdt_entry_t) == 16U,
               "AHCI PRDT entry must be exactly 16 bytes");
_Static_assert(offsetof(ahci_cmd_tbl_t, prdt_entry) == 128U,
               "AHCI PRDT must begin at command-table offset 128");
#define E1000_REG_CTRL     0x0000
#define E1000_REG_STATUS   0x0008
#define E1000_REG_RCTRL    0x0100
#define E1000_RCTRL_MPE    (1U << 4) /* Accept IPv6 Neighbor Discovery multicast traffic. */
#define E1000_REG_RXDESCLO 0x2800
#define E1000_REG_RXDESCHI 0x2804
#define E1000_REG_RXDESCLEN 0x2808
#define E1000_REG_RXDESCHEAD 0x2810
#define E1000_REG_RXDESCTAIL 0x2818
#define E1000_REG_TCTRL    0x0400
#define E1000_REG_TXDESCLO 0x3800
#define E1000_REG_TXDESCHI 0x3804
#define E1000_REG_TXDESCLEN 0x3808
#define E1000_REG_TXDESCHEAD 0x3810
#define E1000_REG_TXDESCTAIL 0x3818
#define E1000_REG_MTA      0x5200 
#define E1000_REG_ICR      0x00C0
#define E1000_REG_IMS      0x00D0
#define E1000_REG_IMC      0x00D8
#define E1000_REG_RAL      0x5400
#define E1000_REG_RAH      0x5404
#define E1000_MSI_VECTOR  46
struct e1000_rx_desc {
    volatile uint64_t addr;
    volatile uint16_t length;
    volatile uint16_t checksum;
    volatile uint8_t  status;
    volatile uint8_t  errors;
    volatile uint16_t special;
} __attribute__((packed));
struct e1000_tx_desc {
    volatile uint64_t addr;
    volatile uint16_t length;
    volatile uint8_t  cso;
    volatile uint8_t  cmd;
    volatile uint8_t  status;
    volatile uint8_t  css;
    volatile uint16_t special;
} __attribute__((packed));
typedef struct {
    uint8_t  dest_mac[6];
    uint8_t  src_mac[6];
    uint16_t ethertype; // 0x0800 = IPv4, 0x0806 = ARP
} __attribute__((packed)) ethernet_hdr_t;
typedef struct {
    uint16_t hw_type;      // 0x0001 = Ethernet
    uint16_t proto_type;   // 0x0800 = IPv4
    uint8_t  hw_len;       // 6
    uint8_t  proto_len;    // 4
    uint16_t opcode;       // 1 = Request, 2 = Reply
    uint8_t  src_mac[6];
    uint32_t src_ip;
    uint8_t  dest_mac[6];
    uint32_t dest_ip;
} __attribute__((packed)) arp_hdr_t;
typedef struct {
    uint8_t  version_ihl; // Version (4 bits) + IHL (4 bits)
    uint8_t  tos;
    uint16_t total_len;
    uint16_t id;
    uint16_t flags_offset;
    uint8_t  ttl;
    uint8_t  protocol;    // 1 = ICMP, 6 = TCP, 17 = UDP
    uint16_t checksum;
    uint32_t src_ip;
    uint32_t dest_ip;
} __attribute__((packed)) ipv4_hdr_t;
typedef struct {
    uint16_t src_port;
    uint16_t dest_port;
    uint16_t length;
    uint16_t checksum;
} __attribute__((packed)) udp_hdr_t;
typedef struct {
    uint16_t src_port;
    uint16_t dest_port;
    uint32_t seq_num;
    uint32_t ack_num;
    uint8_t  data_offset; // Header length (4 bits) + Reserved (4 bits)
    uint8_t  flags;       // FIN(1), SYN(2), RST(4), PSH(8), ACK(16), URG(32)
    uint16_t window_size;
    uint16_t checksum;
    uint16_t urgent_ptr;
} __attribute__((packed)) tcp_hdr_t;
#define MAX_SOCKETS 32
#define MAX_ARP_ENTRIES 16
typedef enum {
    SOCK_STATE_CLOSED = 0,
    SOCK_STATE_LISTEN,
    SOCK_STATE_SYN_SENT,
    SOCK_STATE_SYN_RECEIVED,
    SOCK_STATE_ESTABLISHED,
    SOCK_STATE_CLOSE_WAIT,
    SOCK_STATE_LAST_ACK,
    SOCK_STATE_FIN_WAIT_1,
    SOCK_STATE_FIN_WAIT_2,
    SOCK_STATE_CLOSING,
    SOCK_STATE_TIME_WAIT
} socket_state_t;
typedef struct {
    int id;
    int domain;        // AF_INET (2)
    int type;          // SOCK_STREAM (1), SOCK_DGRAM (2)
    int protocol;      // IPPROTO_TCP (6), IPPROTO_UDP (17)
    socket_state_t state;
    uint32_t local_ip;
    uint16_t local_port;
    uint32_t remote_ip;
    uint16_t remote_port;
    uint32_t rx_buffer_head;
    uint32_t rx_buffer_tail;
    uint8_t  rx_ring[4096]; // Socket RX Buffer
    uint32_t expected_ack;  // TCP Sequence Tracker
    // --- TCP Congestion & Sliding Window Variables ---
    uint32_t snd_una;         // Oldest unacknowledged sequence
    uint32_t snd_nxt;         // Next sequence to send
    uint32_t snd_wnd;         // Peer advertised window
    uint32_t rcv_nxt;         // Next expected receive sequence
    uint32_t cwnd;            // Congestion window
    uint32_t rwnd;            // Receiver window
    uint32_t ssthresh;        // Slow start threshold
    uint32_t dup_ack_count;   // Duplicate ACK counter
    uint32_t last_ack;        // Last sequence acknowledged
    uint8_t  fast_retransmit; // Fast retransmit flag
    uint8_t  accept_claimed;  // Socket already handed to a userspace worker
    uint8_t  fin_sent;        // Local FIN transmitted
    uint8_t  fin_acked;       // Local FIN acknowledged by peer
    uint32_t time_wait_until; // TIME_WAIT expiration tick
    uint32_t owner_pid;
    uint32_t owner_generation;
    uint32_t rx_high_watermark;
    uint64_t rx_dropped_bytes;
    uint64_t rx_quota_drops;
    // -------------------------------------------------
    spinlock_t lock;
    int in_use;
} arkm_socket_t;
typedef struct {
    uint32_t ip;
    uint8_t  mac[6];
    int valid;
} arp_entry_t;
#define IP_V4(a, b, c, d) ((a) | ((b) << 8) | ((c) << 16) | ((d) << 24))
typedef uint32_t uid_t;
typedef uint32_t gid_t;
typedef uint16_t mode_t;
#define S_IRWXU 00700
#define S_IRUSR 00400
#define S_IWUSR 00200
#define S_IXUSR 00100
#define S_IRWXG 00070
#define S_IRGRP 00040
#define S_IWGRP 00020
#define S_IXGRP 00010
#define S_IRWXO 00007
#define S_IROTH 00004
#define S_IWOTH 00002
#define S_IXOTH 00001
typedef struct {
    uint32_t ino_number;
    char     name[64];
    uint32_t size_bytes;
    uint32_t start_lba;
    uid_t    uid;
    gid_t    gid;
    mode_t   mode;
    uint32_t nlink;
    int      is_directory;
    int      valid;
} posix_inode_t;
typedef struct { 
    uint64_t cr3; 
    uint64_t rsp; 
    uint64_t entry; 
    uint32_t* window_buffer; 
    volatile int valid; 
    file_descriptor_t fd_table[16]; 
    uid_t uid;
    gid_t gid;
    uid_t euid;
    gid_t egid;
    uint64_t brk_start;
    uint64_t brk_current;
} process_context_t_extended;
typedef struct { int sockfd; const void* buf; size_t len; int flags; } sys_send_args_t;
typedef struct { int sockfd; void* buf; size_t len; int flags; } sys_recv_fd_args_t;
typedef struct { int fd; void* buf; size_t count; } sys_read_args_t;
void print_string(uint32_t x, uint32_t y, const char* str, uint8_t r, uint8_t g, uint8_t b);
void* memset(void* dest, int val, size_t count);
void* memcpy(void* dest, const void* src, size_t count);
int memcmp(const void* s1, const void* s2, size_t n);
int strcmp(const char* s1, const char* s2);
void strcpy(char* dest, const char* src);
int str_contains(const char* str, const char* sub); 
void itoa_dec(uint32_t val, char* buf);
void itoa_hex(uint64_t val, char* buf);
int atoi(const char* str);
void spin_lock(spinlock_t* lock);
void spin_unlock(spinlock_t* lock);
void arkm_lock_irqsave(spinlock_t* lock, uint64_t* rflags);
void arkm_unlock_irqrestore(spinlock_t* lock, uint64_t rflags);
void log_telemetry(uint8_t type, uint64_t data);
void bitmap_set(uint32_t index);
void bitmap_clear(uint32_t index);
int bitmap_test(uint32_t index);
void pmm_init(void);
uint32_t get_used_ram_kb(void);
int check_memory_guardrail(uint32_t requested_pages);
void* pmm_alloc_page(void);
void kmalloc_init(void);
void* kmalloc(size_t size);
void kfree(void* ptr);
void outb(uint16_t port, uint8_t val);
uint8_t inb(uint16_t port);
uint16_t inw(uint16_t port);
uint32_t ind(uint16_t port);
void outd(uint16_t port, uint32_t val);
void outw(uint16_t port, uint16_t val);
int ata_is_busy(void);
int ata_read_sector(uint32_t lba, uint8_t* buffer);
int ata_write_sector(uint32_t lba, const uint8_t* buffer);
int ata_flush_cache(void);
extern volatile uint8_t nvme_ready;
uint16_t pci_config_read_word(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
void pci_config_write_word(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint16_t value);
void pci_config_write_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value);
uint32_t pci_config_read_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
int ecam_init(void);
uint32_t pci_ecam_read_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
struct ACPISDTHeader* arkm_x_acpi_table(const char sig[4]);
void nvme_init(uint32_t bar0);
uint64_t e1000_virt_to_phys(uint64_t virt);
int pci_enable_msi(uint8_t bus, uint8_t slot, uint8_t func, uint8_t vector);
void nvme_msi_handler_c(void);
void nvme_stub(void);
int nvme_read_blocks(uint64_t lba, uint32_t count, void* buffer);
int nvme_write_blocks(uint64_t lba, uint32_t count, const void* buffer);
int nvme_flush_namespace(void);
void pci_probe(void);
int arkm_x_map_mmio_identity(uint64_t phys_base, uint64_t length);
void acpi_probe_cores(void);
uint32_t get_core_id(void);
void delay_loop(int count);
void wake_up_cores(void);
void qemu_serial_init(void);
void qemu_serial_write(const char* text);
void enable_fpu(void);
void format_fat_name(const char* input, char* output);
void vfs_init(void);
int fat32_read_fat_entry(uint32_t cluster, uint32_t* value);
int fat32_write_fat_entry(uint32_t cluster, uint32_t value);
int vfs_get_file_info(const char* filename, uint32_t* out_lba, uint32_t* out_size);
int vfs_find_file(const char* filename);
void pmm_free_page(void* page);
void execute_ls(void); 
void execute_ps(void); 
void map_gpu_64(uint64_t fb_addr);
void init_vmm_and_sandbox(void);
void vmm_map_page(uint64_t* pml4_base, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags);
int vmm_is_mapped(uint64_t* pml4_base, uint64_t virt_addr);
int app_vmm_user_page_mapped(uint64_t* pml4_base, uint64_t virt_addr);
int app_vmm_map_user_page(uint64_t* pml4_base, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags);
uint64_t* app_vmm_create_address_space(void);
void init_gpu(void);
int arkm_ioapic_init_legacy_routes(void);
void arkm_apic_eoi(void);
int apic_enable_current_cpu(void);
int smp_tss_slot_for_apic_id(uint32_t apic_id);
void arkm_cpu_set_active_cr3(uint64_t cr3);
int arkm_tlb_shootdown_cr3(uint64_t cr3, uint64_t virt_addr);
void arkm_resource_manager_worker(void);
void arkm_iommu_discover(void);
int arkm_iommu_prepare_dma(uint8_t bus, uint8_t slot, uint8_t func,
                                  uint64_t phys, uint64_t length,
                                  uint32_t permissions, uint64_t *dma_address);
int arkm_iommu_map_iova(uint8_t bus, uint8_t slot, uint8_t func,
                               uint64_t iova, uint64_t phys, uint64_t length,
                               uint32_t permissions);
int arkm_iommu_map_dma_alloc(uint8_t bus, uint8_t slot, uint8_t func,
                             uint64_t phys, uint64_t length,
                             uint32_t permissions, uint64_t *dma_address);
int arkm_iommu_pci_command_allowed(uint8_t bus, uint8_t slot,
                                           uint8_t func, uint16_t command);
int arkm_iommu_domain_has_dma(uint8_t bus, uint8_t slot, uint8_t func);
int arkm_iommu_amd_device_is_covered(uint16_t devid);
int arkm_iommu_verify_busmaster_coverage(void);
void arkm_iommu_report_busmaster_coverage(void);
int arkm6_exit_process_identity(uint32_t pid, uint64_t cr3,
                                      uint8_t code, uint8_t reason);
void arkm_tlb_shootdown_handler(void);
void arkm_process_stop_ipi_handler(cpu_context_t* interrupted_context);
void arkm_ring3_oom_exit_c(void);
int arkm_pat_configure_wc(void);
int window_create(int x, int y, int w, int h, int z);
void window_set_active(int id);
void window_scroll_by(int id, int dx, int dy);
void window_scroll_to_bottom(int id);
int window_resize(int id, int new_w, int new_h);
void window_move(int id, int new_x, int new_y);
void window_toggle_maximize(int id);
void toggle_kernel_fullscreen(void);
void window_put_pixel(int screen_x, int screen_y, uint32_t color);
void draw_pixel(uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b);
void window_draw_rect(int win_id, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b);
void draw_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b);
void window_draw_char(int win_id, int x, int y, char c, uint8_t r, uint8_t g, uint8_t b);
void draw_char(uint32_t x, uint32_t y, char c, uint8_t r, uint8_t g, uint8_t b);
void window_print_string(int win_id, int x, int y, const char* str, uint8_t r, uint8_t g, uint8_t b);
void compositor_run(void);
void background_task_worker(void);
void draw_dashboard(void);
void e1000_send_packet(const uint8_t* payload, uint16_t length);
void e1000_poll_rx(void); 
void e1000_irq_handler_c(void);
void e1000_stub(void);
void init_syscall_interface(void);
int validate_user_pointer(uint64_t ptr, size_t size);
int validate_user_writable_pointer(uint64_t ptr, size_t size);
int aegis_copy_from_user(void* dst, uint64_t src, size_t size);
int aegis_copy_to_user(uint64_t dst, const void* src, size_t size);
int aegis_copy_user_u32(uint64_t src, uint32_t* out);
int aegis_copy_user_string(uint64_t src, char* dst, size_t dst_size);
int aegis_validate_extended(int sys_num, uint64_t param);
int load_elf_from_vfs(const char* filename);
uint64_t trigger_syscall(uint64_t sys_num, uint64_t param);
uint64_t syscall_handler(uint64_t sys_num, uint64_t param);
uint64_t sys_exit(uint64_t code); 
uint64_t sys_net_send(uint64_t param);
uint64_t sys_draw_rect_ui(uint64_t param);
uint64_t sys_draw_text_ui(uint64_t param);
uint64_t sys_posix_fork(uint64_t unused);
uint64_t sys_socket(uint64_t param);
uint64_t sys_bind(uint64_t param);
uint64_t sys_listen(uint64_t param);
uint64_t sys_chmod(uint64_t param);
uint64_t sys_accept(uint64_t param);
uint64_t sys_recv(uint64_t param);
uint64_t sys_arkm_brk(uint64_t param);
uint64_t sys_send(uint64_t param);
uint64_t sys_execve(uint64_t param);
uint64_t sys_open(uint64_t param);
uint64_t sys_read_fd(uint64_t param);
uint64_t sys_close_fd(uint64_t param);
uint64_t sys_accept_next(uint64_t param);
uint64_t sys_recv_fd(uint64_t param);
uint64_t sys_yield(uint64_t param);
void print_prompt(void);
void tokenize_intent(char* raw_cmd, char* clean_cmd);
int classify_intent(char* clean_cmd);
int extract_param(char* cmd);
void extract_string_param(char* cmd, char* out_param);
int check_fast_path(const char* cmd);
void draw_scrollbar(uint32_t console_w, uint32_t console_h); 
void shell_newline(void);
void shell_dashboard_print_label_value(const char* label, const char* value,
                                         uint8_t lr, uint8_t lg, uint8_t lb,
                                         uint8_t vr, uint8_t vg, uint8_t vb);
void execute_command(char* cmd);
void shell_send_arp_probe(void);
void arkm_xnet_arp_probe_for(uint32_t target_ip);
uint32_t arkm_xdns_next_hop(void);
int arkm_xdns_query(const char* name);
void shell_send_ping(void);
void idt_set_gate(uint8_t num, uint64_t base, uint16_t sel, uint8_t flags, uint8_t ist);
uint64_t calculate_checksum(uint8_t* start, size_t length);
void stability_check_bug(void);
cpu_context_t* timer_handler(cpu_context_t* current_context);
void keyboard_handler(void);
void mouse_handler(void); 
void init_mouse(void);     
void init_tss(void);
void ap_main(void);
void ap_core3_loop(void); 
void user_idle_loop(void);
void enter_ring_3(void);
void kernel_main(void);
void init_scheduler(void);
int create_task(void (*entry_point)());
void scheduler_tick(void);
void task_a_mem_monitor(void);
void task_b_watchdog(void);
uint64_t amp_role_capability_mask(uint8_t role);
int amp_core_can_run_task(uint32_t task_id, uint32_t cpu_slot);
uint32_t amp_role_for_task(uint32_t task_id);
void amp_queue_reset_all(void);
void amp_queue_add(uint32_t cpu_slot, uint32_t task_id);
void amp_queue_remove(uint32_t cpu_slot, uint32_t task_id);
int amp_pick_task_from_queue(uint32_t cpu_slot);
void amp_direct_execute_task(uint32_t cpu_slot, uint32_t task_id);
int microkernel_register_service(const char* name, uint64_t cr3, uint64_t rsp, uint64_t entry, int win_id);
void microkanel_supervise_and_recover(uint32_t service_id);
void exception_handler(uint64_t vector, uint64_t error_code);
int aegis_demand_page_controller(uint64_t fault_addr, uint64_t error_code);
cpu_context_t* aegis_schedule_next(cpu_context_t* current_context);
void advanced_kernel_init(void);
void advanced_kernel_tick(void);
void apic_send_wakeup(uint32_t apic_id);
void draw_hardware_discovery_drawer(void);
void arkm_prod_init(void);
void arkm_prod_tick(void);
int arkm_prod_validate_invariants(void);
void arkm_prod_report(void);
int arkm_production_self_test(void);
void aegis_cpu_security_init(void);
int aegis_syscall_capability_ok(uint32_t sys_num);
int luna_validate_metadata(void);
void advanced_page_allocated(uint32_t page_index);
void advanced_page_released(uint32_t page_index);
uint32_t advanced_reclaim(void);
extern uint32_t advanced_pressure_level;
int advanced_handle_cow_fault(uint64_t fault_addr);
int advanced_fork_cow(uint64_t* parent_pml4, uint64_t* child_pml4);
uint64_t advanced_futex_wait(uint64_t addr, uint32_t expected);
uint64_t advanced_futex_wake(uint64_t addr, uint32_t count);
int advanced_capability_check(uint32_t cap);
int advanced_capability_grant(uint64_t cr3, uint32_t caps);
void advanced_security_attach_process(uint64_t cr3, uint32_t uid, uint32_t gid);
int advanced_security_detach_process(uint64_t cr3);
void advanced_trace(uint16_t type, uint64_t a, uint64_t b);
void advanced_watchdog_tick(void);
void arkm_x_completion_init(void);
void arkm_x_completion_tick(void);
int arkm_x_completion_shell(const char* command);
int arkm6_prefix(const char* s, const char* prefix);
void arkm_x7_dhcp_start(void);
int arkm_x_completion_cow_fault(uint64_t cr3, uint64_t fault_addr);
int arkm_x_completion_swap_fault(uint64_t cr3, uint64_t fault_addr);
uint64_t arkm_x_completion_vm_map(uint64_t addr, uint64_t length, uint32_t prot, uint32_t flags);
int arkm_x_completion_vm_unmap(uint64_t addr, uint64_t length);
int arkm_x_completion_vm_protect(uint64_t addr, uint64_t length, uint32_t prot);
void arkm_x7_init(void);
void arkm_x8_swap_probe(void);
void arkm_x8_pci_debug(void);
void arkm_x8_pci_raw_diag(void);
void arkm_x8_pci_bus0_raw_enum(void);
void arkm_x8_pci_bus0_target_diag(void);
int arkm_x8_reclaim_roundtrip(void);
int arkm_x8_detect_qemu(void);
void arkm_x8_qemu_ipv6_profile(void);
void arkm_x7_tick(void);
int arkm_x7_shell(const char* command);
int arkm_x7_cow_add(uint64_t cr3, uint64_t virt, uint64_t phys);
int arkm_x7_cow_fault(uint64_t cr3, uint64_t fault_addr);
int arkm_x7_clone_user_tables(uint64_t* parent, uint64_t* child);
int arkm_x_cow_register(uint64_t cr3, uint64_t virt, uint64_t phys);
int arkm_x_cow_fault(uint64_t cr3, uint64_t fault_addr);
int arkm_x7_swap_fault(uint64_t cr3, uint64_t fault_addr);
int arkm_x7_power_s3(void);
int arkm_x7_acpi_resume(void);
int arkm_x7_power_s3_available(void);
void arkm_x7_s3_ap_park_if_requested(void);
extern const uint8_t arkm_x7_s3_tramp_start[];
extern const uint8_t arkm_x7_s3_tramp_64_entry[];
extern const uint8_t arkm_x7_s3_tramp_ctx[];
extern const uint8_t arkm_x7_s3_tramp_end[];
uint64_t arkm_x7_vm_map_charge(uint64_t cr3, uint64_t pages);
void arkm_x7_vm_unmap_release(uint64_t cr3, uint64_t pages);
int arkm_x7_prepare_fork(uint64_t* parent_pml4, uint64_t* child_pml4);
int arkm_x7_ns_path_allowed(const char* path);
int arkm_x7_ns_visible_pid(uint64_t viewer_cr3, uint64_t target_cr3);
int arkm_x7_net6_ingress(uint8_t* raw, uint16_t len);
int arkm_x7_net_udp_hook(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len);
int arkm_x7_ns_visible_pid(uint64_t viewer_cr3, uint64_t target_cr3);
int arkm_x7_ns_net_allowed(void);
int arkm_x7_net6_ingress(uint8_t* raw, uint16_t len);
int arkm_x7_net_udp_hook(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len);
void arkm_xnet6_ingress(uint8_t* raw, uint16_t len);
int arkm_xnet_udp_hook(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len);
void advanced_tcp_tick(void);
void qemu_hal_init(void);
void qemu_hal_tick(void);
void qemu_hal_register_pci_device(uint8_t bus, uint8_t slot, uint8_t func);
int advanced_register_driver(const char* name, uint8_t bus, uint8_t slot, uint8_t func, uint16_t vendor, uint16_t device, uint32_t bar0, uint8_t hotplug);
void amp_record_cpu_profile(uint32_t apic_id);
void amp_finalize_policy(void);
void amp_note_pci_device(uint8_t bus, uint8_t slot, uint8_t func, uint16_t vendor, uint16_t device, uint8_t class_code, uint8_t subclass, uint32_t bar0);
void amp_mark_pci_device_active(uint8_t bus, uint8_t slot, uint8_t func);
void amp_core_heartbeat(uint32_t apic_id);
void amp_print_status(void);
void amp_foundation_init(void);
void amp_core_online(uint32_t apic_id);
void amp_rebuild_task_queues(void);
void amp_rebalance_tasks(void);
void arkm6_init_all(void);
void arkm6_tick(void);
void arkm6_amp_role_tick(uint32_t apic_id);
int arkm6_posix_shell_command(const char* command);
int arkm6_luna_shell_command(const char* command);
int arkm6_luna_shell_line(const char* label, const char* value);
int arkm6_shell_resolve_path(const char* input, char* out, size_t out_size);
uint64_t sys_luna6_getppid(uint64_t param);
uint64_t sys_luna6_kill(uint64_t param);
uint64_t sys_luna6_waitpid(uint64_t param);
uint64_t sys_luna6_pipe(uint64_t param);
uint64_t sys_luna6_read(uint64_t param);
uint64_t sys_luna6_write(uint64_t param);
uint64_t sys_luna6_vm(uint64_t param);
uint64_t sys_luna6_capability(uint64_t param);
uint64_t sys_luna6_domain(uint64_t param);
uint64_t sys_luna6_driver_query(uint64_t param);
uint64_t sys_luna6_system_query(uint64_t param);
uint64_t sys_luna6_sched_policy(uint64_t param);
uint64_t sys_luna6_resource_policy(uint64_t param);
uint64_t sys_luna6_event_read(uint64_t param);
uint64_t sys_luna6_audit_read(uint64_t param);
uint64_t sys_luna6_chdir(uint64_t param);
uint64_t sys_luna6_getcwd(uint64_t param);
uint32_t arkm6_register_process(uint64_t cr3, uint32_t ppid, const char* name, uint8_t amp_role);
uint32_t arkm6_current_pid_fast(void);
void arkm6_mark_current_exit(uint8_t code);
typedef struct {
    const char* path;
    uint32_t flags;
} luna_open_args_t;
typedef struct {
    uint32_t handle;
    void* buffer;
    uint32_t length;
} luna_io_args_t;
typedef struct {
    const char* path;
    void* entries;
    uint32_t capacity;
} luna_list_args_t;
typedef struct {
    const char* path;
    void* out_stat;
} luna_stat_args_t;
typedef struct {
    uint32_t kind;
    uint32_t mode;
    uint64_t size;
    uint64_t capabilities;
    uint32_t generation;
    char name[48];
} luna_stat_t;
typedef struct {
    uint32_t inode;
    uint8_t kind;
    uint8_t flags;
    uint16_t name_len;
    uint64_t size;
    char name[48];
} luna_dirent_t;
typedef struct {
    uint32_t abi_major;
    uint32_t abi_minor;
    uint64_t feature_flags;
    uint32_t fs_version;
    uint32_t native_syscalls;
    uint32_t max_handles;
    uint32_t max_inodes;
} luna_query_t;
typedef struct {
    const char* name;
    uint8_t role;
    uint8_t flags;
    uint16_t reserved;
} luna_service_register_args_t;
typedef struct {
    uint32_t service_id;
    uint32_t prerequisite_id;
} luna_service_dependency_args_t;
int amp_dispatch_once(uint32_t apic_id);
void amp_run_role_work(uint32_t apic_id);
int amp_assign_task_to_cpu(uint32_t task_id, uint32_t cpu_slot);
uint32_t amp_select_cpu_for_task(uint32_t task_id);
void luna_init(void);
int luna_mount(void);
int luna_format(void);
int luna_self_test(void);
void luna_shell_status(void);
void luna_shell_command(const char* command);
int luna_open_path(const char* path, uint32_t flags);
int luna_read_handle(uint32_t handle, void* buffer, uint32_t length, uint32_t* out_read);
int luna_write_handle(uint32_t handle, const void* buffer, uint32_t length, uint32_t* out_written);
int luna_close_handle(uint32_t handle);
int luna_create_path(const char* path, uint32_t kind);
int luna_unlink_path(const char* path);
int luna_list_path(const char* path, luna_dirent_t* out, uint32_t capacity, uint32_t* out_count);
int luna_stat_path(const char* path, luna_stat_t* out);
uint64_t sys_luna_open(uint64_t param);
uint64_t sys_luna_read(uint64_t param);
uint64_t sys_luna_write(uint64_t param);
uint64_t sys_luna_close(uint64_t param);
uint64_t sys_luna_create(uint64_t param);
uint64_t sys_luna_mkdir(uint64_t param);
uint64_t sys_luna_unlink(uint64_t param);
uint64_t sys_luna_list(uint64_t param);
uint64_t sys_luna_stat(uint64_t param);
uint64_t sys_luna_event_create(uint64_t param);
uint64_t sys_luna_event_signal(uint64_t param);
uint64_t sys_luna_event_wait(uint64_t param);
uint64_t sys_luna_query(uint64_t param);
uint64_t sys_luna_service_register(uint64_t param);
uint64_t sys_luna_service_dependency(uint64_t param);
uint64_t sys_luna_service_heartbeat(uint64_t param);
void luna_service_tick(void);
int fat32_read_fat_entry(uint32_t cluster, uint32_t* value);
int fat32_write_fat_entry(uint32_t cluster, uint32_t value);
typedef enum {
    AMP_ROLE_GENERAL = 0,
    AMP_ROLE_SYSTEM,
    AMP_ROLE_MONITOR,
    AMP_ROLE_COMPUTE,
    AMP_ROLE_NETWORK,
    AMP_ROLE_STORAGE,
    AMP_ROLE_GRAPHICS,
    AMP_ROLE_IO,
    AMP_ROLE_PERFORMANCE,
    AMP_ROLE_EFFICIENCY,
    AMP_ROLE_ACCELERATOR,
    AMP_ROLE_MAX
} amp_role_t;
#define AMP_MODE_DISABLED       0
#define AMP_MODE_SOFTWARE      1
#define AMP_MODE_HARDWARE_CPU  2
#define AMP_MODE_HARDWARE_DEVICE 3
#define AMP_MODE_HYBRID        4
typedef struct {
    uint8_t enabled;
    uint8_t priority;
    uint16_t reserved;
    uint32_t timeslice;
    uint32_t budget;
    uint32_t runtime;
    uint64_t cpu_affinity;
    uint64_t deadline;
    uint32_t cpu_owner;
    uint8_t amp_role;
    uint8_t amp_flags;
    uint16_t amp_reserved;
} advanced_sched_meta_t;
typedef struct {
    uint8_t amp_enabled;
    uint8_t mode;
    uint8_t hardware_cpu_hybrid;
    uint8_t hardware_accelerator_present;
    uint8_t core_types_seen;
    uint8_t reserved0[3];
    uint32_t generation;
    uint8_t core_type[32];
    uint8_t core_role[32];
    uint32_t heartbeat[32];
    uint32_t workload_ticks[32];
    uint64_t preferred_core_mask[AMP_ROLE_MAX];
    uint32_t hardware_accelerator_count;
} hybrid_amp_state_t;
typedef struct {
    uint8_t active;
    uint8_t claimed;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t amp_role;
    uint16_t vendor;
    uint16_t device;
    uint32_t bar0;
    uint64_t preferred_core_mask;
} amp_hardware_device_t;
#define AMP_MAX_HARDWARE_DEVICES 32
#define AMP_CAP_GENERAL       (1ULL << 0)
#define AMP_CAP_SYSTEM        (1ULL << 1)
#define AMP_CAP_MONITOR       (1ULL << 2)
#define AMP_CAP_COMPUTE       (1ULL << 3)
#define AMP_CAP_NETWORK       (1ULL << 4)
#define AMP_CAP_STORAGE       (1ULL << 5)
#define AMP_CAP_GRAPHICS      (1ULL << 6)
#define AMP_CAP_IO            (1ULL << 7)
#define AMP_CAP_PERFORMANCE   (1ULL << 8)
#define AMP_CAP_EFFICIENCY    (1ULL << 9)
#define AMP_CAP_ACCELERATOR   (1ULL << 10)
#define AMP_CAP_SCHEDULER     (1ULL << 11)
#define AMP_TASK_FLAG_DIRECT_EXEC 0x01U
#define AMP_TASK_FLAG_MIGRATABLE  0x02U
#define AMP_TASK_FLAG_PINNED      0x04U
typedef struct {
    spinlock_t lock;
    uint32_t task_mask;
} amp_runqueue_t;
typedef struct {
    uint32_t apic_id;
    uint32_t logical_id;
    uint8_t online;
    uint8_t enabled;
    uint8_t scheduler_ready;
    uint8_t reserved_service;
    uint8_t cpu_type;
    uint8_t amp_role;
    uint8_t amp_flags;
    uint8_t reserved0;
    uint64_t capability_mask;
    uint32_t current_task;
    uint32_t queued_tasks;
    uint32_t dispatch_ticks;
    uint32_t idle_ticks;
    uint32_t migration_count;
    uint32_t placement_count;
    uint32_t last_task;
    uint32_t software_ops;
    uint64_t load_score;
} amp_cpu_state_t;
typedef struct {
    uint32_t generation;
    uint32_t online_cpus;
    uint32_t schedulable_cpus;
    uint64_t online_mask;
    uint64_t schedulable_mask;
    uint64_t performance_mask;
    uint64_t efficiency_mask;
    uint64_t accelerator_mask;
    uint8_t software_ready;
    uint8_t hardware_cpu_ready;
    uint8_t hardware_device_ready;
    uint8_t hybrid_ready;
    uint8_t foundation_ready;
    uint8_t reserved[3];
} amp_foundation_t;
extern advanced_sched_meta_t advanced_sched_meta[MAX_TASKS];
typedef struct { uint64_t addr; uint32_t expected; } advanced_futex_args_t;
typedef struct { uint64_t addr; uint32_t count; } advanced_futex_wake_args_t;
typedef struct { uint32_t cap; } advanced_cap_args_t;
typedef struct { uint32_t start; uint32_t count; uint64_t user_ptr; } advanced_trace_read_args_t;
#define PAGE_SIZE 4096
#define TOTAL_PAGES 32768
#define AEGIS_USER_TOP 0x80000000ULL
#define BITMAP_SIZE (TOTAL_PAGES / 8)
#define PMM_PAGE_FREE      0U
#define PMM_PAGE_ALLOCATED 1U
#define PMM_PAGE_RESERVED  2U
#define PMM_PAGE_CACHED    3U
#define PMM_CPU_CACHE_CAP  8U
typedef struct {
    uint32_t magic;
    uint32_t version;
    volatile uint32_t boot_stage;
    volatile uint32_t invariant_failures;
    volatile uint32_t double_free_errors;
    volatile uint32_t invalid_pointer_errors;
    volatile uint32_t scheduler_collisions;
    volatile uint32_t stale_cpu_owners;
    volatile uint32_t dma_validation_errors;
    volatile uint32_t driver_errors;
    volatile uint32_t luna_metadata_errors;
    volatile uint32_t aegis_rejections;
    volatile uint32_t watchdog_ticks;
    volatile uint32_t recovery_actions;
    volatile uint32_t syscall_audits;
    volatile uint32_t syscall_denials;
    volatile uint32_t pmm_cache_hits;
    volatile uint32_t pmm_cache_misses;
    uint64_t security_features;
    uint64_t last_progress_tick;
} arkm_prod_state_t;
#define ARKM_PROD_MAGIC 0x41524B50U
#define ARKM_PROD_VERSION 1U
#define ARKM_PROD_STAGE_BOOT      1U
#define ARKM_PROD_STAGE_SMP       2U
#define ARKM_PROD_STAGE_AMP       3U
#define ARKM_PROD_STAGE_MEMORY    4U
#define ARKM_PROD_STAGE_RUNTIME   5U
#define ARKM_PROD_STAGE_LUNA      6U
#define ARKM_PROD_STAGE_READY     7U
#define ARKM_PROD_SECURITY_SMEP   (1ULL << 0)
#define ARKM_PROD_SECURITY_NXE    (1ULL << 1)
#define ARKM_PROD_SECURITY_SMAP   (1ULL << 2)
#define ARKM_PROD_SECURITY_WX     (1ULL << 3)
#define ARKM_PROD_SECURITY_CAPS   (1ULL << 4)
#define ARKM_INIT_FRAMEBUFFER (1U << 0)
#define ARKM_INIT_IDT         (1U << 1)
#define ARKM_INIT_PMM         (1U << 2)
#define ARKM_INIT_VMM         (1U << 3)
#define ARKM_INIT_SECURITY    (1U << 4)
#define ARKM_INIT_PCI         (1U << 5)
#define ARKM_INIT_FS_ATTEMPT  (1U << 6)
#define ARKM_INIT_SMP_ATTEMPT (1U << 7)
#define ARKM_INIT_AMP         (1U << 8)
#define ARKM_INIT_SCHED       (1U << 9)
#define ARKM_INIT_ARKM6       (1U << 10)
#define ARKM_INIT_X7          (1U << 11)
#define ARKM_INIT_READY       (1U << 12)
#define ARKM_RAMDISK_SECTORS 4096U /* 2 MiB memory-backed fallback. */
#define ARKM_PCI_MCFG_MAX_REGIONS      4U
#define ARKM_PCI_ECAM_WINDOW_BYTES    (256ULL * 1024ULL * 1024ULL)
#define ARKM_PCI_ECAM_WINDOW_BASE     0x0000000100000000ULL /* 4 GiB */
#define ARKM_PCI_ECAM_WINDOW_END       (ARKM_PCI_ECAM_WINDOW_BASE + \
                                         (ARKM_PCI_MCFG_MAX_REGIONS * \
                                          ARKM_PCI_ECAM_WINDOW_BYTES))
#define ARKM_PCI_ECAM_PDE_FLAGS       0x9BULL /* P|RW|PWT|PCD|PS: UC */
typedef struct {
    uint64_t phys_base;
    uint64_t phys_map_base;
    uint64_t virt_base;
    uint64_t map_size;
    uint16_t segment_group;
    uint8_t start_bus;
    uint8_t end_bus;
    uint8_t valid;
} arkm_pci_ecam_region_t;
typedef struct {
    uint8_t bits_per_pixel;
    uint8_t bytes_per_pixel;
    uint8_t framebuffer_type;
    uint8_t red_position;
    uint8_t red_size;
    uint8_t green_position;
    uint8_t green_size;
    uint8_t blue_position;
    uint8_t blue_size;
    uint8_t valid;
} arkm_framebuffer_format_t;
#define HW_DRAWER_TOP 480U
#define HW_DRAWER_BOTTOM 720U
process_context_t_extended* arkm_get_app_context(void);
#define app_context (*arkm_get_app_context())
#define CONSOLE_HISTORY_LINES 96U
#define CONSOLE_LINE_HEIGHT   20U
#define CONSOLE_TEXT_TOP      100U
#define CONSOLE_SCROLLBAR_W   15U
#define AEGIS_FAULT_SCORE_LIMIT 8
#define AEGIS_QUARANTINE_TICKS 180
uint64_t arkm_ring3_cpu_affinity_default(void);
void arkm_process_cpu_idle_loop(void);
cpu_context_t* arkm_ring3_scheduler_ipi_handler(cpu_context_t* interrupted_context);
cpu_context_t* arkm_process_prepare_idle_resume(void);
void arkm_ring3_scheduler_kick(void);
extern void arkm_ring3_scheduler_stub(void);
extern void arkm_resume_idle_after_ring3(void);
#define ARKM_TLB_SHOOTDOWN_VECTOR 0xF1U
#define ARKM_PROCESS_STOP_VECTOR  0xF2U
#define ARKM_PROCESS_SCHED_VECTOR 0xF3U
#define ARKM_STOP_REASON_NONE 0U
#define ARKM_STOP_REASON_OOM 1U
#define ARKM_STOP_REASON_DEPENDENCY 2U
#define E1000_NUM_RX_DESC 32
#define E1000_NUM_TX_DESC 8
#define MAX_MICRO_SERVICES 100
typedef struct {
    uint32_t service_id;
    char name[32];
    uint64_t cr3;
    uint64_t retired_cr3;
    uint64_t rsp;
    uint64_t entry;
    int active_status; /* 0 stopped, 1 running, 2 restart pending, 3 quarantined */
    uint32_t crash_count;
    uint32_t restart_attempts;
    uint64_t restart_after_tick;
    uint64_t last_fault_tick;
    uint32_t last_fault_reason;
    uint8_t restart_pending;
    uint8_t reserved[3];
    int win_id;
    /* Bitset of prerequisite service slots. Two words cover all 100 slots. */
    uint64_t dependency_mask[2];
    uint64_t crash_window_start;
    uint64_t quarantine_until_tick;
    uint32_t crash_window_count;
    uint32_t dependency_generation;
    /* Persist the service security/resource policy across address-space restart. */
    uint64_t saved_capabilities;
    uint64_t saved_affinity_mask;
    uint32_t saved_domain_id;
    uint32_t saved_uid;
    uint32_t saved_gid;
    uint8_t saved_policy_valid;
    uint8_t saved_policy_reserved[7];
} micro_service_slot_t;
typedef struct {
    spinlock_t lock;
    uint32_t owner_tid;
    uint32_t recursion;
} mutex_t;
typedef struct {
    spinlock_t lock;
    uint32_t count;
    uint32_t max_count;
    uint32_t waiters;
} semaphore_t;
extern uint8_t mouse_cycle; /* Defined with the PS/2 packet state below. */
#define NVME_REG_CAP   0x0000
#define NVME_REG_VS    0x0008
#define NVME_REG_INTMS 0x000C
#define NVME_REG_INTMC 0x0010
#define NVME_REG_CC    0x0014
#define NVME_REG_CSTS  0x001C
#define NVME_REG_AQA   0x0024
#define NVME_REG_ASQ   0x0028
#define NVME_REG_ACQ   0x0030
#define NVME_CC_EN       0x00000001U
#define NVME_CSTS_RDY    0x00000001U
#define NVME_CSTS_CFS    0x00000002U
#define NVME_ADMIN_IDENTIFY 0x06
#define NVME_ADMIN_CREATE_IO_CQ 0x05
#define NVME_ADMIN_CREATE_IO_SQ 0x01
#define NVME_NVM_READ  0x02
#define NVME_NVM_WRITE 0x01
#define NVME_ADMIN_Q_DEPTH 16
#define NVME_IO_Q_DEPTH 32
#define NVME_PAGE_BYTES 4096
typedef struct __attribute__((packed)) {
    uint8_t  opcode;
    uint8_t  flags;
    uint16_t cid;
    uint32_t nsid;
    uint32_t cdw2;
    uint32_t cdw3;
    uint64_t metadata;
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10;
    uint32_t cdw11;
    uint32_t cdw12;
    uint32_t cdw13;
    uint32_t cdw14;
    uint32_t cdw15;
} nvme_cmd_t;
typedef struct __attribute__((packed)) {
    uint32_t dw0;
    uint32_t dw1;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t cid;
    uint16_t status;
} nvme_cqe_t;
#define NVME_MSI_VECTOR 45
int smp_tss_slot_for_apic_id(uint32_t apic_id);
#define LUNA_ABI_MAJOR 1U
#define LUNA_ABI_MINOR 0U
#define LUNA_FEATURE_NATIVE_ABI       (1ULL << 0)
#define LUNA_FEATURE_LUNAFS           (1ULL << 1)
#define LUNA_FEATURE_CAPABILITIES     (1ULL << 2)
#define LUNA_FEATURE_EVENTS           (1ULL << 3)
#define LUNA_FEATURE_SERVICES         (1ULL << 4)
#define LUNA_FEATURE_AMP_AWARE        (1ULL << 5)
#define LUNA_FEATURE_SERVER_RUNTIME   (1ULL << 6)
#define LUNA_FEATURE_CRASH_SAFE_META  (1ULL << 7)
#define LUNA_CAP_READ        (1ULL << 0)
#define LUNA_CAP_WRITE       (1ULL << 1)
#define LUNA_CAP_EXEC        (1ULL << 2)
#define LUNA_CAP_CREATE      (1ULL << 3)
#define LUNA_CAP_DELETE      (1ULL << 4)
#define LUNA_CAP_SERVER      (1ULL << 5)
#define LUNA_CAP_ADMIN       (1ULL << 6)
#define LUNA_O_READ         0x0001U
#define LUNA_O_WRITE        0x0002U
#define LUNA_O_CREATE       0x0004U
#define LUNA_O_TRUNC        0x0008U
#define LUNA_O_DIRECTORY    0x0010U
#define LUNA_INODE_FREE     0U
#define LUNA_INODE_FILE     1U
#define LUNA_INODE_DIR      2U
#define LUNA_MAX_INODES     64U
#define LUNA_MAX_HANDLES    32U
#define LUNA_VOLUME_SECTORS 8192U   /* 4 MiB at 512 bytes/sector */
#define LUNA_SUPER_SECTOR   0U
#define LUNA_BITMAP_SECTOR  1U
#define LUNA_BITMAP_SECTORS 2U
#define LUNA_INODE_SECTOR   4U
#define LUNA_INODE_SECTORS  16U
#define LUNA_DATA_SECTOR    32U
#define LUNA_MAX_NAME       48U
#define LUNA_MAX_PATH       127U
#define LUNA_MAX_DIR_ENTRIES 64U
#define LUNA_MAGIC          0x314653414E554CULL /* "LUNASF1" little-endian */
#define LUNA_EOC            0x0FFFFFFFULL
#define LUNA_ROOT_INODE     0U
typedef struct __attribute__((packed)) {
    uint64_t magic;
    uint32_t version;
    uint32_t flags;
    uint32_t sector_size;
    uint32_t total_sectors;
    uint32_t data_start;
    uint32_t inode_count;
    uint32_t inode_start;
    uint32_t bitmap_start;
    uint32_t bitmap_sectors;
    uint32_t journal_start;
    uint32_t journal_sectors;
    uint32_t free_blocks;
    uint32_t generation;
    uint32_t mount_count;
    uint8_t clean_shutdown;
    uint8_t reserved0[3];
    uint64_t feature_flags;
    uint64_t volume_id;
    uint32_t checksum;
    /* The on-disk superblock occupies exactly one 512-byte sector. */
    uint8_t reserved[424];
} luna_superblock_t;
_Static_assert(sizeof(luna_superblock_t) == 512U,
               "LUNA superblock must fit exactly one 512-byte sector");
#define LUNA_JOURNAL_HEADER_SECTOR 20U
#define LUNA_JOURNAL_DATA_SECTOR   21U
#define LUNA_JOURNAL_SECTORS       12U
#define LUNA_JOURNAL_MAX_ENTRIES   (LUNA_JOURNAL_SECTORS - 1U)
#define LUNA_JOURNAL_MAGIC         0x314C4E524A414D4FULL /* OMAJRN1 */
#define LUNA_JOURNAL_VERSION       2U
#define LUNA_JOURNAL_V1_VERSION    1U
#define LUNA_JOURNAL_EMPTY         0U
#define LUNA_JOURNAL_PREPARED      1U
typedef struct __attribute__((packed)) {
    uint64_t magic;
    uint32_t version;
    uint32_t state;
    uint64_t sequence;
    uint32_t target_sector;
    uint32_t payload_crc;
    uint32_t header_crc;
    uint32_t reserved0;
    uint8_t reserved[472];
} luna_journal_header_v1_t;
_Static_assert(sizeof(luna_journal_header_v1_t) == 512U,
               "LUNA v1 journal header must fit one sector");
typedef struct __attribute__((packed)) {
    uint32_t target_sector;
    uint32_t payload_crc;
} luna_journal_entry_t;
typedef struct __attribute__((packed)) {
    uint64_t magic;
    uint32_t version;
    uint32_t state;
    uint64_t sequence;
    uint32_t entry_count;
    uint32_t header_crc;
    luna_journal_entry_t entries[LUNA_JOURNAL_MAX_ENTRIES];
    uint8_t reserved[392];
} luna_journal_header_t;
_Static_assert(sizeof(luna_journal_header_t) == 512U,
               "LUNA v2 journal header must fit one sector");
typedef struct __attribute__((packed)) {
    uint8_t valid;
    uint8_t kind;
    uint16_t parent;
    uint32_t flags;
    uint32_t mode;
    uint32_t owner;
    uint64_t size;
    uint32_t first_block;
    uint32_t block_count;
    uint64_t capabilities;
    uint64_t ctime;
    uint64_t mtime;
    uint32_t generation;
    uint32_t checksum;
    char name[LUNA_MAX_NAME];
    uint8_t reserved[16];
} luna_inode_t;
typedef struct {
    uint8_t in_use;
    uint8_t rights;
    uint8_t closing;
    uint8_t reserved;
    uint16_t active_ops;
    uint16_t reserved_ops;
    uint32_t inode;
    uint64_t offset;
    uint32_t generation;          /* Inode generation. */
    uint32_t owner_pid;           /* Runtime identity; never written to disk. */
    uint32_t owner_generation;    /* Prevents stale PID reuse. */
    volatile uint32_t io_busy;    /* Serializes offset-changing handle operations. */
} luna_handle_t;
typedef struct {
    uint8_t in_use;
    uint8_t signaled;
    uint8_t auto_reset;
    uint8_t reserved;
    uint32_t owner;
    uint32_t generation;
} luna_event_t;
#define LUNA_MAX_SERVICES 32U
#define LUNA_SERVICE_STOPPED   0U
#define LUNA_SERVICE_STARTING  1U
#define LUNA_SERVICE_RUNNING   2U
#define LUNA_SERVICE_DEGRADED  3U
typedef struct {
    uint8_t active;
    uint8_t state;
    uint8_t role;
    uint8_t flags;
    uint32_t service_id;
    uint32_t owner_cpu;
    uint32_t owner_core_generation;
    uint64_t owner_cr3;
    uint32_t heartbeat;
    uint32_t last_heartbeat_tick;
    uint32_t restarts;
    char name[32];
} luna_service_t;
#define LUNA_BITMAP_CACHE_BYTES (LUNA_BITMAP_SECTORS * 512U)
#define LUNA_FS_TX_NO_OWNER 0xFFFFFFFFU
typedef struct {
    uint32_t handle;
    void* buffer;
    uint32_t length;
} luna_sys_io_args_t;
typedef struct {
    uint32_t event;
} luna_event_arg_t;
typedef struct {
    uint32_t service_id;
} luna_service_arg_t;
void task_bootstrap(uint64_t task_id);
#define ARKM6_ABI_MAJOR             3U
#define ARKM6_ABI_MINOR             0U
#define ARKM6_MAX_PROCESSES         64U
#define ARKM6_MAX_THREADS           128U
#define ARKM6_MAX_DOMAINS           16U
#define ARKM6_MAX_AUDIT             256U
#define ARKM6_MAX_EVENTS            128U
#define ARKM6_MAX_PIPES             32U
#define ARKM6_PIPE_CAPACITY         4096U
#define ARKM6_MAX_VM_AREAS          64U
#define ARKM6_MAX_DEVICES           64U
#define ARKM6_MAX_DRIVERS           64U
#define ARKM6_MAX_CWD               128U
#define ARKM6_FEATURE_POSIX_PROCESS (1ULL << 0)
#define ARKM6_FEATURE_POSIX_PIPE    (1ULL << 1)
#define ARKM6_FEATURE_POSIX_SHELL   (1ULL << 2)
#define ARKM6_FEATURE_LIBC_ABI      (1ULL << 3)
#define ARKM6_FEATURE_AEGIS_CAPS    (1ULL << 4)
#define ARKM6_FEATURE_AUDIT         (1ULL << 5)
#define ARKM6_FEATURE_WX            (1ULL << 6)
#define ARKM6_FEATURE_GUARD         (1ULL << 7)
#define ARKM6_FEATURE_MMAP          (1ULL << 8)
#define ARKM6_FEATURE_VM_ACCOUNTING (1ULL << 9)
#define ARKM6_FEATURE_NUMA_POLICY   (1ULL << 10)
#define ARKM6_FEATURE_DEVICE_CORE   (1ULL << 11)
#define ARKM6_FEATURE_USB_XHCI      (1ULL << 12)
#define ARKM6_FEATURE_USB_HID       (1ULL << 13)
#define ARKM6_FEATURE_USB_STORAGE   (1ULL << 14)
#define ARKM6_FEATURE_AUDIO_HDA     (1ULL << 15)
#define ARKM6_FEATURE_AUDIO_AC97    (1ULL << 34)
#define ARKM6_FEATURE_NET_UDP       (1ULL << 16)
#define ARKM6_FEATURE_NET_IPV6_ABI  (1ULL << 17)
#define ARKM6_FEATURE_LUNA_NATIVE   (1ULL << 18)
#define ARKM6_FEATURE_LUNA_INTENT   (1ULL << 19)
#define ARKM6_FEATURE_LUNA_DOMAIN   (1ULL << 20)
#define ARKM6_FEATURE_LUNA_EVENTBUS (1ULL << 21)
#define ARKM6_FEATURE_SMP_AWARE     (1ULL << 22)
#define ARKM6_FEATURE_AMP_AWARE     (1ULL << 23)
#define ARKM6_FEATURE_HUGEPAGE_ABI  (1ULL << 24)
#define ARKM6_FEATURE_SWAP_GUARD    (1ULL << 25)
#define ARKM6_FEATURE_POWER_ABI     (1ULL << 26)
#define ARKM6_FEATURE_VM_ABI        (1ULL << 27)
#define ARKM6_FEATURE_PROC_AFFINITY (1ULL << 28)
#define ARKM6_FEATURE_EVENT_READ    (1ULL << 29)
#define ARKM6_FEATURE_AUDIT_READ    (1ULL << 30)
#define ARKM6_FEATURE_POSIX_CWD     (1ULL << 31)
#define ARKM6_FEATURE_SHELL_UTILS   (1ULL << 32)
#define ARKM6_FEATURE_DRIVER_GATE   (1ULL << 33)
#define ARKM6_CAP_PROCESS   (1ULL << 0)
#define ARKM6_CAP_SIGNAL    (1ULL << 1)
#define ARKM6_CAP_PIPE      (1ULL << 2)
#define ARKM6_CAP_VM        (1ULL << 3)
#define ARKM6_CAP_FS        (1ULL << 4)
#define ARKM6_CAP_NET       (1ULL << 5)
#define ARKM6_CAP_DEVICE    (1ULL << 6)
#define ARKM6_CAP_AUDIO     (1ULL << 7)
#define ARKM6_CAP_USB       (1ULL << 8)
#define ARKM6_CAP_DOMAIN    (1ULL << 9)
#define ARKM6_CAP_ADMIN     (1ULL << 10)
#define ARKM6_CAP_TRACE     (1ULL << 11)
#define ARKM6_CAP_POWER     (1ULL << 12)
#define ARKM6_CAP_TRANSFER  (1ULL << 13)
#define ARKM6_PROC_FREE     0U
#define ARKM6_PROC_READY    1U
#define ARKM6_PROC_RUNNING  2U
#define ARKM6_PROC_SLEEPING 3U
#define ARKM6_PROC_EXITED   4U
#define ARKM6_PROC_STOPPED  5U
#define ARKM6_LIFE_CREATED  0U
#define ARKM6_LIFE_LOADING  1U
#define ARKM6_LIFE_READY    2U
#define ARKM6_LIFE_RUNNING  3U
#define ARKM6_LIFE_BLOCKED  4U
#define ARKM6_LIFE_STOPPING 5U
#define ARKM6_LIFE_EXITED   6U
#define ARKM6_LIFE_REAPED   7U
#define ARKM6_VM_MAP        1U
#define ARKM6_VM_UNMAP      2U
#define ARKM6_VM_PROTECT    3U
#define ARKM6_VM_QUERY      4U
#define ARKM6_VM_HUGE_QUERY 5U
#define ARKM6_CAP_QUERY     1U
#define ARKM6_CAP_GRANT     2U
#define ARKM6_CAP_REVOKE    3U
#define ARKM6_CAP_TRANSFER_OP 4U
typedef struct {
    uint32_t op;       /* First field preserves syscall operation dispatch. */
    uint32_t version;
    uint32_t size;
    uint32_t target_pid;
    uint64_t capability_mask;
} arkm6_cap_transfer_args_t;
#define ARKM6_DOMAIN_CREATE 1U
#define ARKM6_DOMAIN_GET    2U
#define ARKM6_DOMAIN_JOIN   3U
#define ARKM6_EVT_GENERIC   1U
#define ARKM6_EVT_SECURITY  2U
#define ARKM6_EVT_DEVICE    3U
#define ARKM6_EVT_VM        4U
#define ARKM6_EVT_PROCESS   5U
#define ARKM6_EVT_NETWORK   6U
#define ARKM6_EVT_AUDIO     7U
#define ARKM6_EVT_USB       8U
#define ARKM6_DRIVER_UNKNOWN    0U
#define ARKM6_DRIVER_XHCI      1U
#define ARKM6_DRIVER_HID       2U
#define ARKM6_DRIVER_USB_MASS  3U
#define ARKM6_DRIVER_HDA       4U
#define ARKM6_DRIVER_WIFI      5U
#define ARKM6_DRIVER_BLUETOOTH 6U
#define ARKM6_DRIVER_CAMERA    7U
#define ARKM6_DRIVER_PRINTER   8U
#define ARKM6_DRIVER_STORAGE   9U
#define ARKM6_DRIVER_NETWORK   10U
#define ARKM6_DRIVER_AC97      11U
#define ARKM6_DEVICE_DISCOVERED 0x01U
#define ARKM6_DEVICE_ONLINE     0x02U
#define ARKM6_DEVICE_DEGRADED   0x04U
#define ARKM6_DEVICE_USER_SAFE  0x08U
#define ARKM6_SIGNAL_TERM  15U
#define ARKM6_SIGNAL_KILL   9U
#define ARKM6_SIGNAL_STOP  19U
#define ARKM6_SIGNAL_CONT  18U
typedef struct {
    uint32_t pid;
    uint32_t ppid;
    uint32_t uid;
    uint32_t gid;
    uint32_t domain_id;
    uint64_t cr3;
    uint64_t affinity_mask;
    uint64_t capabilities;
    uint8_t amp_role;
    uint8_t state;
    uint8_t exit_code;
    uint8_t thread_count;
    uint8_t lifecycle;
    uint8_t lifecycle_reserved[2];
    uint8_t cleanup_started;
    uint8_t exit_reason;
    uint8_t exit_status_consumed;
    uint8_t address_space_owned;
    uint8_t reap_pending;
    uint8_t reaping;
    uint8_t oom_protected;
    uint16_t lifecycle_generation;
    uint32_t identity_generation;
    uint64_t pending_signals;
    uint64_t vm_bytes;
    uint64_t vm_peak;
    uint64_t start_tick;
    uint64_t last_tick;
    uint32_t cpu_last;
    /* Independent execution resources: one kernel stack and saved IRET frame
     * per process. cpu_owner is a logical TSS slot or ARKM6_CPU_NONE. */
    process_context_t_extended execution_context;
    cpu_context_t* saved_context;
    uint64_t kernel_stack_top;
    uint64_t run_after_tick;
    uint64_t scheduler_runtime;
    uint32_t cpu_owner;
    uint32_t scheduler_quantum;
    uint8_t scheduler_ready;
    uint8_t scheduler_priority;
    uint8_t scheduler_flags;
    uint8_t scheduler_reserved;
    char name[32];
    char cwd[ARKM6_MAX_CWD];
} arkm6_process_t;
#define ARKM6_CPU_NONE 0xFFFFFFFFU
#define ARKM6_RING3_QUANTUM_TICKS 3U
#define ARKM6_PROCESS_KERNEL_STACK_SIZE 16384U
typedef struct {
    uint32_t tid;
    uint32_t pid;
    uint8_t state;
    uint8_t amp_role;
    uint16_t reserved;
    uint64_t affinity_mask;
    uint64_t runtime;
} arkm6_thread_t;
typedef struct {
    uint32_t id;
    uint32_t parent_id;
    uint64_t caps;
    uint64_t resource_limit_pages;
    uint64_t cpu_mask;
    uint8_t active;
    uint8_t reserved[7];
    char name[32];
} arkm6_domain_t;
typedef struct {
    uint64_t tick;
    uint16_t type;
    uint16_t cpu;
    uint32_t pid;
    uint32_t code;
    uint64_t a;
    uint64_t b;
} arkm6_audit_event_t;
typedef struct {
    uint16_t type;
    uint16_t cpu;
    uint32_t pid;
    uint64_t a;
    uint64_t b;
} arkm6_event_t;
typedef struct {
    uint8_t in_use;
    uint8_t closed_read;
    uint8_t closed_write;
    uint8_t reserved;
    uint32_t read_pos;
    uint32_t write_pos;
    uint32_t count;
    uint32_t owner_pid;
    uint32_t owner_generation;
    uint8_t endpoint_refs;
    uint8_t reserved_owner[3];
    spinlock_t lock;
    uint8_t buffer[ARKM6_PIPE_CAPACITY];
} arkm6_pipe_t;
typedef struct {
    uint64_t virt;
    uint64_t length;
    uint32_t prot;
    uint32_t flags;
    uint64_t pages;
    uint8_t active;
    uint8_t huge;
    uint16_t reserved;
    uint32_t owner_pid;
    uint32_t owner_generation;
} arkm6_vm_area_t;
typedef struct {
    uint8_t present;
    uint8_t active;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t prog_if;
    uint8_t amp_role;
    uint16_t vendor;
    uint16_t device;
    uint32_t bus_slot_func;
    uint64_t bar0;
    uint32_t kind;
    uint32_t flags;
    char name[32];
} arkm6_device_t;
typedef struct {
    uint8_t active;
    uint8_t kind;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t amp_role;
    uint8_t health;
    uint8_t reserved;
    uint16_t vendor;
    uint16_t device;
    uint32_t bar0;
    uint64_t last_tick;
    uint64_t events;
    char name[32];
} arkm6_driver_t;
typedef struct {
    uint32_t op;
    uint64_t addr;
    uint64_t length;
    uint32_t prot;
    uint32_t flags;
} arkm6_vm_args_t;
typedef struct {
    uint32_t op;
    uint32_t value;
} arkm6_cap_args_t;
typedef struct {
    uint32_t op;
    uint32_t domain;
    uint64_t cpu_mask;
    uint64_t memory_pages;
    char name[32];
} arkm6_domain_args_t;
typedef struct {
    uint32_t pid;
    int32_t fd;
    uint32_t sig_or_status;
    uint32_t options;
} arkm6_proc_args_t;
typedef struct {
    int32_t fd;
    void* buffer;
    uint32_t length;
} arkm6_io_args_t;
typedef struct {
    uint32_t feature_low;
    uint32_t feature_high;
    uint32_t pid;
    uint32_t tid;
    uint32_t domain;
    uint32_t online_cpus;
    uint32_t schedulable_cpus;
    uint32_t driver_count;
    uint32_t device_count;
    uint32_t usb_xhci_count;
    uint32_t audio_hda_count;
    uint32_t numa_nodes;
    uint32_t swap_ready;
    uint32_t power_acpi_ready;
    uint64_t capabilities;
    uint64_t cpu_mask;
    uint64_t memory_bytes;
} arkm6_system_query_t;
typedef struct {
    uint32_t driver_count;
    uint32_t device_count;
    uint32_t usb_count;
    uint32_t audio_count;
    uint32_t wifi_count;
    uint32_t bluetooth_count;
    uint32_t camera_count;
    uint32_t printer_count;
} arkm6_driver_query_t;
typedef struct {
    uint32_t op;
    uint32_t pid;
    uint32_t amp_role;
    uint32_t flags;
    uint64_t cpu_mask;
} arkm6_sched_policy_args_t;
typedef struct {
    uint32_t op;                 /* 0=query PID, 1=set PID limits, 2=set domain limits */
    uint32_t pid;                /* PID for op 0/1; domain ID for op 2 */
    uint32_t priority_class;     /* 0=best effort, 1=background, 2=interactive, 3=service, 4=critical */
    uint32_t flags;
    uint64_t cpu_cycle_quota;    /* TSC cycles per period; 0=unlimited */
    uint64_t cpu_cycle_period;   /* TSC cycles; 0=unlimited */
    uint64_t memory_limit_bytes;
    uint64_t storage_limit_bytes;
    uint64_t handles_limit;
    uint64_t ipc_limit;
    uint64_t dma_limit;
    uint64_t child_limit;
    uint64_t sockets_limit;
    uint64_t affinity_mask;
    uint64_t cpu_time_cycles;
    uint64_t cpu_period_used;
    uint64_t cpu_overruns;
    uint64_t memory_current;
    uint64_t memory_peak;
    uint64_t storage_current;
    uint64_t open_handles;
    uint64_t ipc_channels;
    uint64_t dma_buffers;
    uint64_t open_sockets;
    uint64_t allocation_failures;
    uint64_t quota_failures;
    uint64_t release_errors;
    uint32_t generation;
    uint32_t state;
} arkm6_resource_policy_args_t;
typedef struct {
    arkm6_resource_policy_args_t base;
    uint32_t version;
    uint32_t size;
    uint32_t scope;
    uint32_t period_ticks;
    uint64_t network_bytes_per_period;
    uint64_t network_ops_per_period;
    uint64_t io_bytes_per_period;
    uint64_t io_ops_per_period;
} arkm6_resource_policy_ext_args_t;
typedef struct {
    char path[ARKM6_MAX_CWD];
} arkm6_path_args_t;
typedef struct {
    arkm6_event_t event;
} arkm6_event_read_args_t;
typedef struct {
    arkm6_audit_event_t event;
} arkm6_audit_read_args_t;
_Static_assert(sizeof(cpu_context_t) == 20U * sizeof(uint64_t),
               "long-mode context must include GPRs and five-word IRET frame");
#define ARKM_RM_VERSION             1U
#define ARKM_RM_STATE_ACTIVE        1U
#define ARKM_RM_STATE_STOPPING      2U
#define ARKM_RM_STATE_EXITED        3U
#define ARKM_RM_LIMIT_UNLIMITED     UINT64_MAX
#define ARKM_RM_DEFAULT_HANDLES     16ULL
#define ARKM_RM_DEFAULT_IPC         8ULL
#define ARKM_RM_DEFAULT_DMA         64ULL
#define ARKM_RM_DEFAULT_CHILDREN    32ULL
#define ARKM_RM_PRIORITY_BEST_EFFORT 0U
#define ARKM_RM_PRIORITY_BACKGROUND 1U
#define ARKM_RM_PRIORITY_INTERACTIVE 2U
#define ARKM_RM_PRIORITY_SERVICE 3U
#define ARKM_RM_PRIORITY_CRITICAL 4U
#define ARKM_RM_EXIT_VOLUNTARY 1U
#define ARKM_RM_EXIT_SIGNAL 2U
#define ARKM_RM_EXIT_FAULT 3U
#define ARKM_RM_EXIT_RESOURCE 4U
#define ARKM_RM_EXIT_OOM 5U
#define ARKM_RM_ACTION_REJECT       1U
#define ARKM_RM_ACTION_BACKPRESSURE 2U
#define ARKM_RM_DOMAIN_SLOTS        (ARKM6_MAX_DOMAINS + 1U)
typedef struct {
    uint32_t id;
    uint8_t active;
    uint8_t cpu_quota_exceeded;
    uint16_t reserved;
    uint64_t cpu_quota_cycles;
    uint64_t cpu_period_cycles;
    uint64_t cpu_period_start_tsc;
    uint64_t cpu_period_used;
    uint64_t cpu_time_cycles;
    uint64_t cpu_overruns;
    uint64_t memory_limit;
    uint64_t storage_limit;
    uint64_t handles_limit;
    uint64_t ipc_limit;
    uint64_t dma_limit;
    uint64_t children_limit;
    uint64_t sockets_limit;
    uint32_t io_period_ticks;
    uint32_t network_period_ticks;
    uint64_t io_bytes_limit_period;
    uint64_t io_ops_limit_period;
    uint64_t io_bytes_period_used;
    uint64_t io_ops_period_used;
    uint64_t io_period_start_tick;
    uint64_t network_bytes_limit_period;
    uint64_t network_ops_limit_period;
    uint64_t network_bytes_period_used;
    uint64_t network_ops_period_used;
    uint64_t network_period_start_tick;
} arkm_rm_domain_account_t;
typedef struct {
    uint32_t version;
    uint32_t pid;
    uint32_t domain_id;
    uint32_t generation;
    uint64_t cr3;
    uint64_t capability_mask;
    /* CPU consumption is recorded in invariant-TSC cycles, not falsely
     * labelled nanoseconds. Hard preemption requires the per-process timer
     * scheduler, which this kernel does not yet have. */
    uint64_t cpu_time_cycles;
    uint64_t cpu_cycle_quota;
    uint64_t cpu_cycle_period;
    uint64_t cpu_period_start_tsc;
    uint64_t cpu_period_used;
    uint64_t cpu_overruns;
    uint64_t cpu_core_cycles[32];
    uint64_t cpu_core_last_tsc[32];
    uint64_t cpu_affinity_mask;
    uint64_t cpu_deadline_tick;
    uint64_t cpu_starvation_ticks;
    uint32_t cpu_priority_class;
    uint32_t cpu_last_slot;
    uint8_t cpu_quota_exceeded;
    uint8_t cpu_reserved[7];
    uint64_t memory_current;
    uint64_t memory_reserved;
    uint64_t memory_limit;
    uint64_t memory_peak;
    uint64_t storage_current;
    uint64_t storage_reserved;
    uint64_t storage_limit;
    uint64_t io_read_bytes;
    uint64_t io_write_bytes;
    uint64_t io_bandwidth_limit;
    uint64_t network_rx_bytes;
    uint64_t network_tx_bytes;
    uint64_t network_bandwidth_limit;
    uint32_t io_period_ticks;
    uint32_t network_period_ticks;
    uint64_t io_bytes_limit_period;
    uint64_t io_ops_limit_period;
    uint64_t io_bytes_period_used;
    uint64_t io_ops_period_used;
    uint64_t io_period_start_tick;
    uint64_t network_bytes_limit_period;
    uint64_t network_ops_limit_period;
    uint64_t network_bytes_period_used;
    uint64_t network_ops_period_used;
    uint64_t network_period_start_tick;
    uint64_t open_handles;
    uint64_t open_handles_limit;
    uint64_t ipc_channels;
    uint64_t ipc_channels_limit;
    uint64_t dma_buffers;
    uint64_t dma_buffers_limit;
    uint64_t child_processes;
    uint64_t child_processes_limit;
    uint64_t open_sockets;
    uint64_t open_sockets_limit;
    uint64_t allocation_failures;
    uint64_t quota_failures;
    uint64_t release_errors;
    uint64_t io_denials;
    uint64_t network_denials;
    uint64_t reclaimed_bytes;
    uint64_t fault_count;
    uint64_t pressure_denials;
    uint32_t last_denied_resource;
    uint32_t last_pressure_action;
    uint8_t state;
    uint8_t reserved_padding[7];
    uint64_t reservations[5];
} arkm_resource_account_t;
typedef struct {
    uint64_t frequency_hz;
    uint64_t boot_sample;
    uint64_t min_read_overhead;
    uint64_t per_core_last[32];
    uint64_t per_core_samples[32];
    uint64_t regression_count;
    uint64_t cross_core_max_uncertainty;
    uint32_t cross_core_sample_count;
    uint32_t cross_core_missing_mask;
    uint32_t cpuid_denominator;
    uint32_t cpuid_numerator;
    uint32_t crystal_hz;
    uint8_t initialized;
    uint8_t invariant;
    uint8_t rdtscp;
    uint8_t frequency_exact;
    uint8_t cross_core_sync_verified;
    uint8_t reserved[3];
} arkm_tsc_diagnostics_t;
#define MAX_SYSCALLS 96
#define KERNEL_SPACE_BOUNDARY 0x00100000
typedef uint64_t (*syscall_ptr_t)(uint64_t);
#define AEGIS_MAX_COPY  0x00100000ULL
typedef struct {
    uint64_t tv_sec;
    uint64_t tv_nsec;
} posix_timespec_t;
typedef struct {
    char sysname[32];
    char nodename[32];
    char release[32];
    char version[32];
    char machine[32];
} posix_uname_t;
uint64_t advanced_sys_futex_wait(uint64_t param);
uint64_t advanced_sys_futex_wake(uint64_t param);
uint64_t advanced_sys_capability_check(uint64_t param);
uint64_t advanced_sys_trace_read(uint64_t param);
#define AEGIS_SWAP_START_LBA 200000
arkm6_process_t* arkm6_find_process(uint32_t pid);
uint32_t arkm_process_pid_for_cr3(uint64_t cr3);
typedef struct {
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t user_rsp;
    uint64_t ss;
    uint64_t cr2;
    uint64_t cr3;
    uint64_t frame_ptr;
    uint8_t from_ring3;
} arkm_ring3_fault_snapshot_t;
#define QEMU_HAL_MAGIC 0x51554D55U
#define QEMU_SERIAL_COM1 0x3F8
typedef struct {
    uint32_t magic;
    uint8_t hypervisor_present;
    uint8_t serial_ready;
    uint8_t pci_ready;
    uint8_t storage_ready;
    uint8_t network_ready;
    uint8_t graphics_ready;
    uint8_t smp_ready;
    uint32_t cpu_count;
    uint32_t e1000_bar;
    uint32_t ahci_bar;
    uint32_t nvme_bar;
} qemu_hal_state_t;
static inline void qemu_cpuid(uint32_t leaf, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}
typedef uint64_t (__attribute__((ms_abi)) *arkm_efi_get_memory_map_fn)(
    uint64_t *memory_map_size,
    void *memory_map,
    uint64_t *map_key,
    uint64_t *descriptor_size,
    uint32_t *descriptor_version);
typedef uint64_t (__attribute__((ms_abi)) *arkm_efi_allocate_pool_fn)(
    uint32_t pool_type,
    uint64_t size,
    void **buffer);
typedef uint64_t (__attribute__((ms_abi)) *arkm_efi_exit_boot_services_fn)(
    void *image_handle,
    uint64_t map_key);
#define ARKM_MB2_TAG_FRAMEBUFFER       8U
#define ARKM_MB2_TAG_ACPI_OLD 14U
#define ARKM_MB2_TAG_ACPI_NEW 15U
#define ARKM_MB2_TAG_EFI64_SYSTEM      12U
#define ARKM_MB2_TAG_EFI_BS_ACTIVE      18U
#define ARKM_MB2_TAG_EFI64_IMAGE_HANDLE 20U
#define ARKM_EFI_ERROR_BIT              0x8000000000000000ULL
#define ARKM_EFI_BUFFER_TOO_SMALL       (ARKM_EFI_ERROR_BIT | 5ULL)
#define ARKM_EFI_LOADER_DATA             2U
#define ARKM_EFI_STATIC_MAP_BYTES        (256U * 1024U)
#define ARKM_EFI_MAX_MAP_BYTES           (16U * 1024U * 1024U)
#define ARKM_FB_VIRTUAL_BASE             0xFC000000ULL
#define ARKM_FB_MAP_BYTES                (16ULL * 1024ULL * 1024ULL)
#define ARKM_FB_2M_MASK                  (~(2ULL * 1024ULL * 1024ULL - 1ULL))
#define ADV_MAX_CPUS 32
#define ADV_TRACE_SIZE 1024
#define ADV_FUTEX_BUCKETS 64
#define ADV_MAX_FUTEX_WAITERS 128
#define ADV_MAX_CAPABILITIES 32
#define ADV_MAX_DRIVERS 64
#define ADV_MAX_HOTPLUG_EVENTS 64
#define ADV_MAX_JOURNAL 256
#define ADV_PAGE_META_COUNT TOTAL_PAGES
#define ADV_CAP_IPC        (1U << 0)
#define ADV_CAP_NET        (1U << 1)
#define ADV_CAP_FS         (1U << 2)
#define ADV_CAP_DEVICE     (1U << 3)
#define ADV_CAP_ADMIN      (1U << 4)
#define ADV_CAP_EXEC       (1U << 5)
#define ADV_CAP_MEM        (1U << 6)
#define ARKM_ABI_VERSION_MAJOR 2
#define ARKM_ABI_VERSION_MINOR 0
#define ARKM_FEATURE_COW       (1ULL << 0)
#define ARKM_FEATURE_NUMA      (1ULL << 1)
#define ARKM_FEATURE_FUTEX     (1ULL << 2)
#define ARKM_FEATURE_CAPS      (1ULL << 3)
#define ARKM_FEATURE_TRACE     (1ULL << 4)
#define ARKM_FEATURE_JOURNAL   (1ULL << 5)
#define ARKM_FEATURE_HOTPLUG   (1ULL << 6)
#define ARKM_FEATURE_DMA       (1ULL << 7)
#define ARKM_FEATURE_RT        (1ULL << 8)
#define ARKM_FEATURE_HUGEPAGE  (1ULL << 9)
#define ADV_VM_PRESENT 0x001ULL
#define ADV_VM_WRITE   0x002ULL
#define ADV_VM_USER    0x004ULL
#define ADV_VM_COW     0x200ULL
#define ADV_VM_HUGE    0x080ULL
#define ARKM_X7_COW_MARK (1ULL << 10)
#define ADV_WAIT_FREE 0
#define ADV_WAIT_WAITING 1
#define ADV_WAIT_WOKEN 2
typedef struct {
    volatile uint32_t state;
    uint32_t tid;
    uint64_t key;
    uint64_t wake_tick;
} advanced_waiter_t;
typedef struct {
    spinlock_t lock;
    uint64_t key;
    uint32_t wait_count;
    advanced_waiter_t waiters[ADV_MAX_FUTEX_WAITERS];
} advanced_futex_bucket_t;
typedef struct {
    uint32_t refcount;
    uint16_t numa_node;
    uint16_t flags;
    uint64_t last_used;
} advanced_page_meta_t;
#define ADV_MAX_SECURITY_PROCS 32
typedef struct {
    uint64_t cr3;
    uint32_t uid, gid, euid, egid;
    uint32_t capabilities;
    uint64_t sandbox_lo;
    uint64_t sandbox_hi;
    uint8_t active;
} advanced_security_proc_t;
#define ADV_TRACE_BOOT 1
typedef struct {
    uint64_t tick;
    uint16_t type;
    uint16_t cpu;
    uint32_t task;
    uint64_t a;
    uint64_t b;
} advanced_trace_event_t;
typedef struct {
    uint64_t key;
    uint64_t start_tick;
    uint64_t last_tick;
    uint32_t hits;
    uint8_t active;
} advanced_probe_t;
#define ADV_J_ACTIVE 1
#define ADV_J_COMMITTED 2
typedef struct {
    uint32_t seq;
    uint32_t type;
    uint64_t lba;
    uint32_t length;
    uint32_t checksum;
    uint8_t state;
} advanced_journal_record_t;
typedef struct {
    uint64_t lba;
    uint8_t data[512];
    uint32_t age;
    uint8_t valid;
    uint8_t dirty;
} advanced_cache_entry_t;
#define ADV_PAGE_CACHE 64
typedef struct {
    char name[32];
    uint16_t vendor;
    uint16_t device;
    uint8_t bus, slot, func;
    uint32_t bar0;
    uint8_t hotpluggable;
    uint8_t active;
    uint8_t health;
    uint8_t error_count;
    uint32_t last_heartbeat;
} advanced_driver_t;
#define ADV_DRIVER_HEALTH_OK 1U
#define ADV_DRIVER_HEALTH_DEGRADED 2U
#define ADV_DRIVER_HEALTH_FAILED 3U
typedef struct {
    uint16_t type;
    uint8_t bus, slot, func;
    uint32_t data;
} advanced_hotplug_event_t;
typedef struct {
    uint64_t phys;
    uint32_t length;
    uint32_t flags;
    uint64_t device;
} advanced_dma_mapping_t;
void arkm6_audit_record(uint16_t type, uint32_t code, uint64_t a, uint64_t b);
int arkm6_event_push(uint16_t type, uint64_t a, uint64_t b);
#define ARKM_X_MEM_NODES             8U
#define ARKM_X_HUGE_AREAS            8U
#define ARKM_X_SWAP_SLOTS            64U
#define ARKM_X_DMA_SLOTS             64U
#define ARKM_X_NS_MAX                16U
#define ARKM_X_SELFTEST_COUNT        15U
#define ARKM_X_VM_HUGE_FLAG          0x40000000U
#define ARKM_X_SWAP_MARK             (1ULL << 9)
#define ARKM_X_SWAP_SLOT_SHIFT       12U
#define ARKM_X_IPV6_TYPE             0x86DDU
#define ARKM_X_DHCP_CLIENT_PORT      68U
#define ARKM_X_DHCP_SERVER_PORT      67U
#define ARKM_X_DNS_PORT              53U
#define ARKM_X_DHCP_XID              0x41524B58U
#define ARKM_X_DNS_TXID              0x5841U
#define ARKM_X_GATEWAY_V4            IP_V4(10, 0, 2, 2)
#define ARKM_X_DEFAULT_DNS_V4        IP_V4(10, 0, 2, 3)
#define ARKM_X_FADT_SIGNATURE        0x50434146U /* FACP little endian */
#define ARKM_X_OK                    0
#define ARKM_X_ERR                  -1
#define ARKM_X_BUSY                 -2
#define ARKM_X_UNSUPPORTED          -3
#define ARKM_XHCI_MMIO_VIRTUAL_BASE 0x0000000140000000ULL /* 5 GiB; ECAM owns 4-5 GiB */
#define ARKM_XHCI_MMIO_WINDOW_BYTES  0x0000000000010000ULL /* 64-KiB xHCI register window */
#define ARKM_XHCI_CAPLENGTH          0x00U
#define ARKM_XHCI_HCSPARAMS1         0x04U
#define ARKM_XHCI_HCCPARAMS1         0x10U
#define ARKM_XHCI_DBOFF              0x14U
#define ARKM_XHCI_RTSOFF             0x18U
#define ARKM_XHCI_USBCMD             0x00U
#define ARKM_XHCI_USBSTS             0x04U
#define ARKM_XHCI_PAGESIZE           0x08U
#define ARKM_XHCI_CRCR               0x18U
#define ARKM_XHCI_DCBAAP             0x30U
#define ARKM_XHCI_CONFIG             0x38U
#define ARKM_XHCI_PORT_BASE          0x400U
#define ARKM_XHCI_PORT_STRIDE        0x10U
#define ARKM_XHCI_USBCMD_RS          (1U << 0)
#define ARKM_XHCI_USBCMD_HCRST       (1U << 1)
#define ARKM_XHCI_USBSTS_HCH         (1U << 0)
#define ARKM_XHCI_USBSTS_CNR         (1U << 11)
#define ARKM_XHCI_PORT_CCS           (1U << 0)
#define ARKM_XHCI_PORT_PED           (1U << 1)
#define ARKM_XHCI_PORT_PR            (1U << 4)
#define ARKM_XHCI_PORT_PLS_MASK      (0xFULL << 5)
#define ARKM_XHCI_PORT_SPEED_MASK    (0xFULL << 10)
#define ARKM_XHCI_TRB_LINK           6U
#define ARKM_XHCI_TRB_EVENT          32U
#define ARKM_XHCI_TRB_CMD_COMPLETE   33U
#define ARKM_XHCI_TRB_TRANSFER_EVT   32U
#define ARKM_XHDA_GCAP               0x00U
#define ARKM_XHDA_GCTL               0x08U
#define ARKM_XHDA_STATESTS           0x0EU
#define ARKM_XHDA_CORBLBASE          0x40U
#define ARKM_XHDA_CORBUBASE          0x44U
#define ARKM_XHDA_CORBWP             0x48U
#define ARKM_XHDA_CORBRP             0x4AU
#define ARKM_XHDA_CORBCTL            0x4CU
#define ARKM_XHDA_CORBSTS            0x4DU
#define ARKM_XHDA_CORBSIZE           0x4EU
#define ARKM_XHDA_RIRBLBASE          0x50U
#define ARKM_XHDA_RIRBUBASE          0x54U
#define ARKM_XHDA_RIRBWP             0x58U
#define ARKM_XHDA_RINTCNT            0x5AU
#define ARKM_XHDA_RIRBCTL            0x5CU
#define ARKM_XHDA_RIRBSTS            0x5DU
#define ARKM_XHDA_RIRBSIZE           0x5EU
#define ARKM_XHDA_ICOI               0x60U
#define ARKM_XHDA_ICII               0x64U
#define ARKM_XHDA_ICIS               0x68U
#define ARKM_XHDA_STREAM_BASE        0x80U
#define ARKM_XHDA_STREAM_STRIDE      0x20U
#define ARKM_XHDA_STREAM_CTL         0x00U
#define ARKM_XHDA_STREAM_CBL         0x08U
#define ARKM_XHDA_STREAM_LVI         0x0CU
#define ARKM_XHDA_STREAM_FMT         0x12U
#define ARKM_XHDA_STREAM_BDPL        0x18U
#define ARKM_XHDA_STREAM_BDPU        0x1CU
#define ARKM_XHDA_GCTL_CRST          (1U << 0)
#define ARKM_XHDA_RIRBCTL_RUN        (1U << 1)
#define ARKM_XHDA_CORBCTL_RUN        (1U << 1)
#define ARKM_XHDA_STREAM_RUN         (1U << 1)
#define ARKM_XAC97_PCI_CLASS         0x04U
#define ARKM_XAC97_PCI_SUBCLASS      0x01U
#define ARKM_XAC97_PCI_BAR0          0x10U
#define ARKM_XAC97_PCI_BAR1          0x14U
#define ARKM_XAC97_PCI_CMD_IO        (1U << 0)
#define ARKM_XAC97_PCI_CMD_BM        (1U << 2)
#define ARKM_XAC97_MIX_RESET         0x00U
#define ARKM_XAC97_MIX_MASTER_VOL    0x02U
#define ARKM_XAC97_MIX_PCM_OUT_VOL   0x18U
#define ARKM_XAC97_MIX_POWERDOWN     0x26U
#define ARKM_XAC97_MIX_EXT_AUDIO_ID  0x28U
#define ARKM_XAC97_MIX_EXT_AUDIO_CTL 0x2AU
#define ARKM_XAC97_MIX_FRONT_DAC_RATE 0x2CU
#define ARKM_XAC97_MIX_VENDOR_ID1    0x7CU
#define ARKM_XAC97_MIX_VENDOR_ID2    0x7EU
#define ARKM_XAC97_EXT_VRA           (1U << 0)
#define ARKM_XAC97_EXT_VRM           (1U << 3)
#define ARKM_XAC97_RATE_48000        0xBB80U
#define ARKM_XAC97_BM_PO_BDBAR       0x10U
#define ARKM_XAC97_BM_PO_CIV         0x14U
#define ARKM_XAC97_BM_PO_LVI         0x15U
#define ARKM_XAC97_BM_PO_SR          0x16U
#define ARKM_XAC97_BM_PO_PICB        0x18U
#define ARKM_XAC97_BM_PO_PIV         0x1AU
#define ARKM_XAC97_BM_PO_CR          0x1BU
#define ARKM_XAC97_BM_CR_RPBM        (1U << 0)
#define ARKM_XAC97_BM_CR_RR          (1U << 1)
#define ARKM_XAC97_BM_CR_IOCE        (1U << 4)
#define ARKM_XAC97_BM_SR_DCH         (1U << 0)
#define ARKM_XAC97_BM_SR_CELV        (1U << 1)
#define ARKM_XAC97_BM_SR_LVBCI       (1U << 2)
#define ARKM_XAC97_BM_SR_BCIS        (1U << 3)
#define ARKM_XAC97_BM_SR_FIFOE       (1U << 4)
#define ARKM_XAC97_BM_GLOB_CNT       0x2CU
#define ARKM_XAC97_BM_GLOB_STA       0x30U
#define ARKM_XAC97_BM_CAS            0x34U
#define ARKM_XAC97_BM_SR_CLEAR       0x001FU
#define ARKM_XAC97_BD_IOC            (1U << 31)
#define ARKM_XAC97_BD_BUP            (1U << 30)
#define ARKM_XVM_PRESENT              0x001ULL
#define ARKM_XVM_WRITE                0x002ULL
#define ARKM_XVM_USER                 0x004ULL
#define ARKM_XVM_PS                   0x080ULL
#define ARKM_XVM_NX                   (1ULL << 63)
#define ARKM_XNET6_ICMP_ECHO_REQUEST  128U
#define ARKM_XNET6_ICMP_ECHO_REPLY    129U
#define ARKM_XNET6_NEXT_ICMPV6        58U
#define ARKM_XNET6_NEXT_UDP           17U
#define ARKM_XNET6_DNS_PORT           53U
#define ARKM_XNET6_DNS_CLIENT_PORT     53001U
#define ARKM_XPOWER_SOFT_SUSPEND      1U
#define ARKM_XPOWER_SOFT_RESUME       2U
#define ARKM_XPOWER_PROBE             3U
#define ARKM_XNS_CREATE                1U
#define ARKM_XNS_QUERY                 2U
#define ARKM_XNS_JOIN                  3U
typedef struct {
    uint8_t active;
    uint8_t reserved[3];
    uint32_t id;
    uint64_t page_base;
    uint64_t page_end;
    uint64_t free_pages;
    uint64_t cpu_mask;
} arkm_x_memnode_t;
typedef struct {
    uint8_t active;
    uint8_t reserved[3];
    uint64_t virt;
    uint64_t phys;
    uint32_t pages;
    uint32_t owner_pid;
    uint32_t owner_generation;
    uint32_t prot;
    uint32_t flags;
} arkm_x_huge_area_t;
typedef struct {
    uint8_t active;
    uint8_t reserved[3];
    uint64_t cr3;
    uint64_t virt;
    uint32_t slot;
    uint32_t prot;
    uint64_t pte_flags; /* Original non-frame PTE bits, restored on page-in. */
} arkm_x_swap_entry_t;
typedef struct {
    uint8_t active;
    uint8_t direction;
    uint8_t closing;
    uint8_t reserved0;
    uint16_t in_flight;
    uint16_t reserved1;
    uint64_t phys;
    uint64_t device;
    uint32_t length;
    uint32_t flags;
    uint32_t owner_pid;
    uint32_t owner_generation;
} arkm_x_dma_slot_t;
typedef struct {
    uint32_t id;
    uint32_t parent_id;
    uint64_t cpu_mask;
    uint64_t memory_limit_pages;
    uint64_t root_pid_mask;
    uint32_t pid_base;
    uint32_t mount_id;
    uint32_t net_id;
    uint32_t ipc_id;
    uint8_t active;
    char name[32];
} arkm_x_namespace_t;
typedef struct {
    uint8_t ready;
    uint8_t running;
    uint8_t hid_ready;
    uint8_t reserved;
    uint32_t bus, slot, func;
    uint64_t bar;       /* Kernel virtual MMIO base used by register accesses. */
    uint64_t bar_phys;  /* Physical PCI BAR value reported by ECAM. */
    uint32_t cap_length;
    uint32_t op_base;
    uint32_t rt_base;
    uint32_t db_base;
    uint32_t max_ports;
    uint32_t max_slots;
    uint64_t dcbaa_phys;
    uint64_t cmd_ring_phys;
    uint64_t evt_ring_phys;
    uint64_t erst_phys;
    void* dcbaa;
    void* cmd_ring;
    void* evt_ring;
    void* erst;
    uint32_t command_cycle;
    uint32_t event_cycle;
    uint32_t event_index;
    uint32_t connected_ports;
    uint32_t interrupt_count;
    uint32_t last_port_state;
} arkm_xusb_state_t;
typedef struct {
    uint8_t ready;
    uint8_t codec_ready;
    uint8_t stream_ready;
    uint8_t reserved;
    uint32_t bus, slot, func;
    uint64_t bar;
    uint16_t gcap;
    uint16_t codec_mask;
    uint8_t codec_vendor;
    uint8_t codec_device;
    uint8_t output_streams;
    uint8_t input_streams;
    void* bdl;
    void* audio_buffer;
    uint64_t bdl_phys;
    uint64_t audio_phys;
} arkm_xaudio_state_t;
typedef struct {
    uint8_t enabled;
    uint8_t dhcp_bound;
    uint8_t dns_ready;
    uint8_t reserved;
    uint32_t dhcp_xid;
    uint32_t dns_server;
    uint32_t gateway;
    uint32_t netmask;
    uint32_t lease_seconds;
    uint64_t ipv6_lo;
    uint64_t ipv6_hi;
    uint8_t dns_name[64];
    uint8_t dns_answer[16];
    uint16_t dns_txid;
    uint8_t dns_pending;
    uint8_t dns_found;
} arkm_x_net_state_t;
typedef struct {
    uint8_t vmx;
    uint8_t svm;
    uint8_t hypervisor;
    uint8_t staged;
    uint64_t feature_control;
    uint64_t efer;
    void* control_page;
    uint64_t control_phys;
} arkm_x_virt_state_t;
typedef struct {
    uint8_t present;
    uint8_t soft_suspended;
    uint8_t resume_ready;
    uint8_t reserved;
    uint32_t pm1a_cnt;
    uint32_t pm1b_cnt;
    uint8_t pm1_cnt_len;
    uint8_t acpi_version;
    uint16_t sci_irq;
    uint32_t saved_cr3_low;
    uint64_t suspend_tick;
} arkm_x_power_state_t;
typedef struct {
    uint32_t total;
    uint32_t passed;
    uint32_t failed;
    uint32_t skipped;
} arkm_x_test_result_t;
const char* arkm_x7_audio_status_name(void);
int arkm_x_cow_fault(uint64_t cr3, uint64_t fault_addr);
int arkm_xswap_fault(uint64_t cr3, uint64_t fault_addr);
uint64_t arkm_xvm_map(uint64_t addr, uint64_t length, uint32_t prot, uint32_t flags);
int arkm_xvm_unmap(uint64_t addr, uint64_t length);
int arkm_xvm_protect(uint64_t addr, uint64_t length, uint32_t prot);
uint64_t arkm_xhuge_map(uint64_t virt, uint32_t prot, uint32_t flags);
int arkm_x_vm_range_safe(uint64_t addr, uint64_t length);
uint64_t arkm_x_pci_bar64(uint8_t bus, uint8_t slot, uint8_t func);
void arkm_x_pci_enable_memory_only(uint8_t bus,uint8_t slot,uint8_t func);
void arkm_x_pci_enable_mem_busmaster(uint8_t bus,uint8_t slot,uint8_t func);
int arkm_x_map_mmio_identity(uint64_t phys_base, uint64_t length);
uint64_t arkm_x_pci_find_mmio_bar(uint8_t bus,uint8_t slot,uint8_t func);
void arkm_xnet6_ingress(uint8_t* raw, uint16_t len);
int arkm_xnet_udp_hook(ipv4_hdr_t* ip, udp_hdr_t* udp, uint8_t* payload, uint16_t len);
#define ARKM_X8_SWAP_BACKEND_NONE      0U
#define ARKM_X8_SWAP_BACKEND_NVME      1U
#define ARKM_X8_SWAP_SECTORS          (ARKM_X_SWAP_SLOTS * 8U)
#ifndef ARKM_X8_NVME_SWAP_BASE_LBA
#define ARKM_X8_NVME_SWAP_BASE_LBA 0U
#endif
#ifndef ARKM_X8_NVME_SWAP_SECTORS
#define ARKM_X8_NVME_SWAP_SECTORS 0U
#endif
#define ARKM_IOMMU_MAX_DOMAINS          64U
#define ARKM_IOMMU_MAX_DRHD             8U
#define ARKM_IOMMU_MAX_IVHD             8U
#define ARKM_IOMMU_DTE_ENTRIES         65536U
#define ARKM_IOMMU_DTE_BYTES            (ARKM_IOMMU_DTE_ENTRIES * 32U)
#define ARKM_IOMMU_DTE_PAGES            (ARKM_IOMMU_DTE_BYTES / PAGE_SIZE)
#define ARKM_IOMMU_PAGE_MASK            0x000FFFFFFFFFF000ULL
#define ARKM_IOMMU_ADDR_LIMIT           0x0001000000000000ULL
#define ARKM_IOMMU_PERM_READ            0x1U
#define ARKM_IOMMU_PERM_WRITE           0x2U
#define ARKM_IOMMU_BACKEND_NONE         0U
#define ARKM_IOMMU_BACKEND_VTD          1U
#define ARKM_IOMMU_BACKEND_AMDVI        2U
#define ARKM_IOMMU_BACKEND_SOFTWARE     3U
#define ARKM_IOMMU_CONTEXT_PRESENT      0x1ULL
#define ARKM_IOMMU_VTD_GCMD_SRTP        (1U << 30)
#define ARKM_IOMMU_VTD_GCMD_TE          (1U << 31)
#define ARKM_IOMMU_VTD_GSTS_RTPS        (1U << 30)
#define ARKM_IOMMU_VTD_GSTS_TES         (1U << 31)
typedef struct __attribute__((packed)) {
    struct ACPISDTHeader h;
    uint8_t host_address_width;
    uint8_t flags;
    uint8_t reserved[10];
} arkm_dmar_header_t;
typedef struct __attribute__((packed)) {
    uint16_t type;
    uint16_t length;
} arkm_dmar_subheader_t;
typedef struct __attribute__((packed)) {
    uint16_t type;
    uint16_t length;
    uint8_t flags;
    uint8_t reserved;
    uint16_t segment;
    uint64_t register_base;
} arkm_dmar_drhd_t;
typedef struct __attribute__((packed)) {
    uint16_t type;
    uint16_t length;
    uint16_t reserved;
    uint16_t segment;
    uint64_t base_address;
    uint64_t limit_address;
} arkm_dmar_rmrr_t;
typedef struct __attribute__((packed)) {
    struct ACPISDTHeader h;
    uint32_t iv_info;
    uint8_t reserved[8];
} arkm_ivrs_header_t;
typedef struct __attribute__((packed)) {
    uint8_t type;
    uint8_t flags;
    uint16_t length;
    uint16_t device_id;
    uint16_t capability_offset;
    uint64_t register_base;
    uint16_t segment;
    uint16_t iommu_info;
    uint32_t reserved;
} arkm_ivrs_ivhd_t;
typedef struct __attribute__((packed)) {
    uint64_t lo;
    uint64_t hi;
} arkm_iommu_128_t;
typedef struct __attribute__((packed)) {
    uint64_t qword[4];
} arkm_iommu_amd_dte_t;
_Static_assert(sizeof(arkm_dmar_header_t) == 48U, "DMAR header layout");
_Static_assert(sizeof(arkm_dmar_drhd_t) == 16U, "DMAR DRHD layout");
_Static_assert(sizeof(arkm_dmar_rmrr_t) == 24U, "DMAR RMRR layout");
_Static_assert(sizeof(arkm_ivrs_header_t) == 48U, "IVRS header layout");
_Static_assert(sizeof(arkm_ivrs_ivhd_t) == 24U, "IVHD base header layout");
_Static_assert(sizeof(arkm_iommu_128_t) == 16U, "VT-d entry layout");
_Static_assert(sizeof(arkm_iommu_amd_dte_t) == 32U, "AMD DTE layout");
typedef struct {
    uint8_t present;
    uint8_t valid;
    uint8_t unsupported_topology;
    uint8_t translation_active;
    uint8_t vtd_eligible;
    uint8_t amdvi_eligible;
    uint8_t dmar_present;
    uint8_t ivrs_present;
    uint8_t dmar_valid;
    uint8_t ivrs_valid;
    uint8_t drhd_count;
    uint8_t ivhd_count;
    uint8_t include_all_count;
    uint8_t rmrr_count;
    uint8_t ivmd_count;
    uint8_t ats_scope_count;
    uint16_t segment;
    uint8_t host_address_width;
    uint8_t reserved0;
    uint64_t first_drhd_base;
    uint64_t first_ivhd_base;
    uint32_t malformed_entries;
} arkm_iommu_discovery_t;
typedef struct {
    uint8_t active;
    uint8_t backend;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t poisoned;
    uint16_t domain_id;
    uint32_t mapped_pages;
    uint32_t generation;
    uint64_t next_iova;
    uint64_t *pml4;
    uint64_t pml4_phys;
    spinlock_t lock;
} arkm_iommu_domain_t;
typedef struct {
    struct ACPISDTHeader h;
    uint32_t firmware_ctrl;
    uint32_t dsdt;
    uint8_t reserved0;
    uint8_t preferred_pm_profile;
    uint16_t sci_int;
    uint32_t smi_cmd;
    uint8_t acpi_enable;
    uint8_t acpi_disable;
    uint8_t s4bios_req;
    uint8_t pstate_cnt;
    uint32_t pm1a_evt_blk;
    uint32_t pm1b_evt_blk;
    uint32_t pm1a_cnt_blk;
    uint32_t pm1b_cnt_blk;
    uint32_t pm2_cnt_blk;
    uint32_t pm_tmr_blk;
    uint32_t gpe0_blk;
    uint32_t gpe1_blk;
    uint8_t pm1_evt_len;
    uint8_t pm1_cnt_len;
    uint8_t pm2_cnt_len;
    uint8_t pm_tmr_len;
} __attribute__((packed)) arkm_x_fadt_head_t;
struct arkm_x_eth_ipv6 { uint8_t dst[6]; uint8_t src[6]; uint16_t type; } __attribute__((packed));
struct arkm_x_ipv6 { uint32_t vtcfl; uint16_t payload_len; uint8_t next; uint8_t hop; uint64_t src_hi,src_lo,dst_hi,dst_lo; } __attribute__((packed));
struct arkm_x_icmp6 { uint8_t type,code; uint16_t checksum; uint32_t rest; } __attribute__((packed));
uint16_t arkm_x7_ipv6_checksum_bytes(const uint8_t src[16],
                                             const uint8_t dst[16],
                                             uint8_t next,
                                             const uint8_t* payload,
                                             uint32_t len);
int arkm_xnet_ensure_dhcp(void);
typedef struct {
    uint64_t* root;
    uint64_t* pdp0;
    uint64_t* pd0;
    uint64_t va;
    uint64_t original_pde;
    uint32_t pd_index;
    uint8_t mapped;
} arkm_x8_swap_test_page_t;
void arkm_x7_write_dec_line(const char* label,uint32_t value);
#define ARKM_X7_COW_MAX              512U
#define ARKM_X7_NS_BIND_MAX          64U
#define ARKM_X7_USB_TRBS             256U
#define ARKM_X7_USB_BUFSIZE          PAGE_SIZE
#define ARKM_X7_HDA_PAGES            4U
#define ARKM_X7_HDA_CBL              (ARKM_X7_HDA_PAGES * PAGE_SIZE)
#define ARKM_X7_HDA_TAG              1U
#define ARKM_X7_AC97_PAGES           4U
#define ARKM_X7_AC97_CBL             (ARKM_X7_AC97_PAGES * PAGE_SIZE)
#define ARKM_X7_VM_GUEST_CODE_SIZE   PAGE_SIZE
#define ARKM_X7_VM_GUEST_STACK_SIZE  PAGE_SIZE
#define ARKM_X7_DNS_RETRY_TICKS      512U
#define ARKM_X7_DHCP_RETRY_TICKS     256U
#define ARKM_X7_RECLAIM_AGE          2048U
#define ARKM_X7_PTE_ACCESSED         (1ULL << 5)
#define ARKM_X7_PTE_DIRTY            (1ULL << 6)
#define ARKM_X7_VMCS_REVISION        0x00000000U
#define ARKM_X7_MSR_FEATURE_CONTROL  0x0000003AU
#define ARKM_X7_MSR_VMX_BASIC        0x00000480U
#define ARKM_X7_MSR_EPT_VPID_CAP     0x0000048CU
#define ARKM_X7_MSR_EFER             0xC0000080U
#define ARKM_X7_MSR_VM_HSAVE_PA      0xC0010117U
#define ARKM_X7_MSR_VM_CR            0xC0010114U
#define ARKM_X7_EFER_SVME            (1ULL << 12)
#define ARKM_X7_VMCR_SVMDIS          (1ULL << 4)
#define ARKM_X7_VMX_CR0_FIXED0       0x486U
#define ARKM_X7_VMX_CR0_FIXED1       0x487U
#define ARKM_X7_VMX_CR4_FIXED0       0x488U
#define ARKM_X7_VMX_CR4_FIXED1       0x489U
#define ARKM_X7_VMX_PIN_BASED        0x4000U
#define ARKM_X7_VMX_PROC_BASED       0x4002U
#define ARKM_X7_VMX_EXIT_CTLS        0x400CU
#define ARKM_X7_VMX_ENTRY_CTLS       0x4012U
#define ARKM_X7_VMX_PROC2_CTLS       0x401EU
#define ARKM_X7_VMX_LDTR_AR           0x4820U
#define ARKM_X7_VMX_VMXON_REV_MASK    0x7FFFFFFFU
#define ARKM_X7_VMX_MSR_PIN_CTLS      0x481U
#define ARKM_X7_VMX_MSR_PROC_CTLS     0x482U
#define ARKM_X7_VMX_MSR_EXIT_CTLS     0x483U
#define ARKM_X7_VMX_MSR_ENTRY_CTLS    0x484U
#define ARKM_X7_VMX_MSR_PROC2_CTLS    0x48BU
#define ARKM_X7_VMX_EXC_BITMAP       0x4004U
#define ARKM_X7_VMX_EPTP              0x201AU
#define ARKM_X7_VMX_CR0               0x6800U
#define ARKM_X7_VMX_CR3               0x6802U
#define ARKM_X7_VMX_CR4               0x6804U
#define ARKM_X7_VMX_GUEST_RSP         0x681CU
#define ARKM_X7_VMX_GUEST_RIP         0x681EU
#define ARKM_X7_VMX_GUEST_RFLAGS      0x6820U
#define ARKM_X7_VMX_GUEST_ES          0x0800U
#define ARKM_X7_VMX_GUEST_CS          0x0802U
#define ARKM_X7_VMX_GUEST_SS          0x0804U
#define ARKM_X7_VMX_GUEST_DS          0x0806U
#define ARKM_X7_VMX_GUEST_FS          0x0808U
#define ARKM_X7_VMX_GUEST_GS          0x080AU
#define ARKM_X7_VMX_GUEST_LDTR        0x080CU
#define ARKM_X7_VMX_GUEST_TR          0x080EU
#define ARKM_X7_VMX_GUEST_ES_LIMIT    0x4800U
#define ARKM_X7_VMX_GUEST_CS_LIMIT    0x4802U
#define ARKM_X7_VMX_GUEST_SS_LIMIT    0x4804U
#define ARKM_X7_VMX_GUEST_DS_LIMIT    0x4806U
#define ARKM_X7_VMX_GUEST_FS_LIMIT    0x4808U
#define ARKM_X7_VMX_GUEST_GS_LIMIT    0x480AU
#define ARKM_X7_VMX_GUEST_LDTR_LIMIT  0x480CU
#define ARKM_X7_VMX_GUEST_TR_LIMIT    0x480EU
#define ARKM_X7_VMX_GUEST_CS_AR       0x4816U
#define ARKM_X7_VMX_GUEST_SS_AR       0x4818U
#define ARKM_X7_VMX_GUEST_DS_AR       0x481AU
#define ARKM_X7_VMX_GUEST_ES_AR       0x481CU
#define ARKM_X7_VMX_GUEST_FS_AR       0x481EU
#define ARKM_X7_VMX_GUEST_GS_AR       0x4820U
#define ARKM_X7_VMX_GUEST_TR_AR       0x4822U
#define ARKM_X7_VMX_GUEST_GDTR_BASE   0x6816U
#define ARKM_X7_VMX_GUEST_IDTR_BASE   0x6818U
#define ARKM_X7_VMX_GUEST_GDTR_LIMIT  0x4810U
#define ARKM_X7_VMX_GUEST_IDTR_LIMIT  0x4812U
#define ARKM_X7_VMX_GUEST_IA32_EFER   0x2806U
#define ARKM_X7_VMX_GUEST_DR7         0x681AU
#define ARKM_X7_VMX_GUEST_ACTIVITY    0x4826U
#define ARKM_X7_VMX_GUEST_INTR_STATE  0x4824U
#define ARKM_X7_VMX_GUEST_LINK        0x2800U
#define ARKM_X7_VMX_GUEST_ES_BASE     0x6806U
#define ARKM_X7_VMX_GUEST_CS_BASE     0x6808U
#define ARKM_X7_VMX_GUEST_SS_BASE     0x680AU
#define ARKM_X7_VMX_GUEST_DS_BASE     0x680CU
#define ARKM_X7_VMX_GUEST_FS_BASE     0x680EU
#define ARKM_X7_VMX_GUEST_GS_BASE     0x6810U
#define ARKM_X7_VMX_GUEST_LDTR_BASE   0x6812U
#define ARKM_X7_VMX_GUEST_TR_BASE     0x6814U
#define ARKM_X7_VMX_HOST_CR0          0x6C00U
#define ARKM_X7_VMX_HOST_CR3          0x6C02U
#define ARKM_X7_VMX_HOST_CR4          0x6C04U
#define ARKM_X7_VMX_HOST_RSP          0x6C14U
#define ARKM_X7_VMX_HOST_RIP          0x6C16U
#define ARKM_X7_VMX_HOST_ES           0x0C00U
#define ARKM_X7_VMX_HOST_CS           0x0C02U
#define ARKM_X7_VMX_HOST_SS           0x0C04U
#define ARKM_X7_VMX_HOST_DS           0x0C06U
#define ARKM_X7_VMX_HOST_FS           0x0C08U
#define ARKM_X7_VMX_HOST_GS           0x0C0AU
#define ARKM_X7_VMX_HOST_TR           0x0C0CU
#define ARKM_X7_VMX_HOST_FS_BASE      0x6C06U
#define ARKM_X7_VMX_HOST_GS_BASE      0x6C08U
#define ARKM_X7_VMX_HOST_TR_BASE      0x6C0AU
#define ARKM_X7_VMX_HOST_GDTR_BASE    0x6C0CU
#define ARKM_X7_VMX_HOST_IDTR_BASE    0x6C0EU
#define ARKM_X7_VMX_HOST_IA32_EFER    0x2C02U
#define ARKM_X7_VMX_EXIT_REASON       0x4402U
#define ARKM_X7_VMX_PIN_NMI_EXIT      (1U << 3)
#define ARKM_X7_VMX_PROC_HLT_EXIT     (1U << 7)
#define ARKM_X7_VMX_PROC_VMCALL_EXIT  0U
#define ARKM_X7_VMX_PROC_USE_SECONDARY (1U << 31)
#define ARKM_X7_VMX_PROC2_EPT         (1U << 1)
#define ARKM_X7_VMX_EXIT_HOST_64      (1U << 9)
#define ARKM_X7_VMX_ENTRY_GUEST_64    (1U << 9)
#define ARKM_X7_XHCI_EP0_DCI          1U
#define ARKM_X7_XHCI_HID_REQ          0x00000000U
#define ARKM_X7_XHCI_TRB_NORMAL       1U
#define ARKM_X7_XHCI_TRB_SETUP        2U
#define ARKM_X7_XHCI_TRB_DATA         3U
#define ARKM_X7_XHCI_TRB_STATUS       4U
#define ARKM_X7_XHCI_TRB_ENABLE_SLOT  9U
#define ARKM_X7_XHCI_TRB_ADDRESS      11U
#define ARKM_X7_XHCI_TRB_CONFIG_EP    12U
#define ARKM_X7_XHCI_TRB_EVAL_CTX     13U
#define ARKM_X7_XHCI_TRB_LINK          6U
#define ARKM_X7_XHCI_CC_SUCCESS       1U
#define ARKM_X7_XHCI_EVENT_RING_SIZE  256U
#define ARKM_X7_XHCI_MAX_CONFIG       1024U
#define ARKM_X7_USB_CLASS_HID          0x03U
#define ARKM_X7_USB_SUBCLASS_BOOT      0x01U
#define ARKM_X7_USB_PROTO_KBD          0x01U
#define ARKM_X7_USB_PROTO_MOUSE        0x02U
#define ARKM_X7_USB_EP_INT             0x03U
#define ARKM_X7_ACPI_SLP_EN            (1U << 13)
#define ARKM_X7_ACPI_SCI_EN            (1U << 0)
#define ARKM_X7_ACPI_PM1_STS_ALL       0xFFFFU
#define ARKM_X7_DHCP_STATE_IDLE         0U
#define ARKM_X7_DHCP_STATE_DISCOVER     1U
#define ARKM_X7_DHCP_STATE_REQUEST     2U
#define ARKM_X7_DHCP_STATE_BOUND        3U
#define ARKM_X7_DHCP_STATE_RENEW       4U
typedef struct {
    uint32_t parameter_lo;
    uint32_t parameter_hi;
    uint32_t status;
    uint32_t control;
} __attribute__((packed, aligned(16))) arkm_x7_trb_t;
typedef struct {
    uint64_t base;
    uint32_t size;
    uint32_t reserved;
} __attribute__((packed)) arkm_x7_erst_entry_t;
typedef struct {
    uint8_t active;
    uint8_t configured;
    uint8_t pending_transfer;
    uint8_t speed;
    uint8_t slot;
    uint8_t port;
    uint8_t interface_number;
    uint8_t interface_protocol;
    uint8_t config_value;
    uint8_t endpoint_address;
    uint16_t endpoint_packet;
    uint8_t interval;
    uint8_t ep_dci;
    uint16_t reserved0;
    uint64_t input_phys;
    uint64_t output_phys;
    uint64_t ep0_ring_phys;
    uint64_t hid_ring_phys;
    uint64_t report_phys;
    uint16_t ep0_index;
    uint8_t ep0_cycle;
    uint16_t hid_index;
    uint8_t hid_cycle;
    uint8_t reserved1;
    void* input_ctx;
    void* output_ctx;
    void* ep0_ring;
    void* hid_ring;
    void* report;
    uint8_t hid_ready;
} arkm_x7_usb_device_t;
typedef struct {
    uint8_t active;
    uint8_t controller_ready;
    uint8_t device_count;
    uint8_t ctx_size;
    uint64_t bar;
    uint32_t cap_length;
    uint32_t op_base;
    uint32_t rt_base;
    uint32_t db_base;
    uint32_t max_slots;
    uint32_t max_ports;
    uint32_t event_index;
    uint8_t event_cycle;
    uint8_t command_cycle;
    uint8_t command_busy;
    uint8_t reserved;
    uint16_t command_index;
    uint8_t last_command_slot;
    /* Preserve command-level failure details separately from last_error,
     * because the enumeration stage currently overwrites last_error. */
    uint8_t last_command_cc;
    uint8_t last_command_completion_slot;
    uint8_t last_command_timeout;
    uint8_t reserved_cmd[2];
    void* erst;
    void* event_ring;
    uint32_t connected_ports;
    uint32_t last_error;
    uint32_t hid_fail_step;
    uint8_t last_transfer_cc;
    uint8_t reserved_hid_diag[3];
    /* Event-ring diagnostics are distinct from legacy xHCI IRQ counters: this
     * implementation polls the event ring from the BSP timer path. */
    volatile uint32_t event_count;
    volatile uint32_t transfer_event_count;
    volatile uint32_t transfer_event_failures;
    volatile uint32_t transfer_endpoint_mismatches;
    volatile uint32_t mouse_transfer_completions;
    volatile uint32_t mouse_transfer_failures;
    volatile uint32_t unknown_transfer_events;
    volatile uint8_t last_event_slot;
    volatile uint8_t last_event_endpoint;
    volatile uint8_t last_event_cc;
    uint8_t reserved_event_diag;
    arkm_x7_usb_device_t devs[4];
} arkm_x7_usb_host_t;
typedef struct {
    uint8_t active;
    uint8_t playing;
    uint8_t codec;
    uint8_t stream;
    uint8_t dac_nid;
    uint8_t pin_nid;
    uint8_t sample_bits;
    uint8_t channels;
    uint64_t bar;
    uint16_t gcap;
    uint16_t codec_mask;
    uint16_t format;
    uint32_t stream_base;
    uint32_t fail_stage;
    uint8_t function_group;
    uint8_t output_streams;
    uint8_t input_streams;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t reserved_diag[2];
    void* bdl;
    uint64_t bdl_phys;
    void* audio_pages[ARKM_X7_HDA_PAGES];
    uint32_t audio_phys[ARKM_X7_HDA_PAGES];
} arkm_x7_audio_t;
typedef struct {
    uint8_t active;
    uint8_t playing;
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint8_t fail_stage;
    uint16_t vendor;
    uint16_t device;
    uint16_t command;
    uint16_t mix_base;
    uint16_t bm_base;
    uint16_t vendor_id1;
    uint16_t vendor_id2;
    uint16_t ext_audio_id;
    uint16_t ext_audio_ctrl;
    uint16_t powerdown;
    uint16_t sample_rate;
    uint16_t master_vol;
    uint16_t pcm_vol;
    uint16_t last_sr;
    uint16_t last_picb;
    uint32_t bdl_dma;
    uint32_t page_dma[ARKM_X7_AC97_PAGES];
    uint8_t last_civ;
    uint8_t last_lvi;
    uint8_t last_cr;
    uint8_t reserved_diag;
    void* bdl;
    void* audio_pages[ARKM_X7_AC97_PAGES];
} arkm_x7_ac97_t;
typedef struct {
    uint8_t active;
    uint8_t state;
    uint8_t have_offer;
    uint8_t have_server;
    uint32_t xid;
    uint32_t offered_ip;
    uint32_t server_ip;
    uint32_t lease_seconds;
    uint32_t lease_tick;
    uint32_t next_retry_tick;
} arkm_x7_dhcp_state_t;
typedef struct {
    uint8_t active;
    uint8_t link_ready;
    uint8_t address_ready; /* Set only after an SLAAC address passes DAD. */
    uint8_t nd_ready;
    uint8_t link_local[16];
    uint8_t global[16];       /* Current non-link-local IPv6 address. */
    uint8_t gateway[16];      /* Default router link-local address from an RA. */
    uint8_t dns6[16];
    uint8_t prefix_len;
    uint8_t router_mac[6];
    uint8_t router_ready;
    uint8_t address_origin;   /* 0 none, 1 RA/SLAAC, 2 explicit QEMU test profile. */
    uint8_t dad_pending;
    uint8_t dad_conflict;
    uint8_t rs_attempts;
    uint8_t reserved_diag;
    uint32_t rs_last_tick;
    uint32_t router_lifetime_seconds;
    uint32_t router_update_tick;
    uint32_t address_valid_lifetime_seconds;
    uint32_t address_preferred_lifetime_seconds;
    uint32_t address_update_tick;
    uint32_t dad_deadline_tick;
    uint32_t ra_received;
    uint32_t ra_rejected;
    uint32_t dad_conflicts;
    uint32_t nd_errors;
} arkm_x7_ipv6_state_t;
typedef struct {
    uint8_t active;
    uint8_t namespace_id;
    uint8_t net_isolated;
    uint8_t reserved;
    uint64_t cr3;
    uint64_t charged_pages;
    uint64_t cpu_mask;
} arkm_x7_ns_binding_t;
typedef struct {
    uint8_t active;
    uint8_t reserved0[3];
    uint64_t cr3;
    uint64_t virt;
    uint64_t phys;
    uint32_t refs;
    uint32_t reserved1;
} arkm_x7_cow_t;
typedef struct {
    uint8_t active;
    uint8_t in_s3;
    uint8_t has_s3;
    uint8_t facs_64bit_wake;
    uint16_t s3a;
    uint16_t s3b;
    uint64_t dsdt;
    uint32_t smi_cmd;
    uint8_t acpi_enable;
    uint32_t pm1a_evt;
    uint32_t pm1b_evt;
    uint32_t pm1a_cnt;
    uint32_t pm1b_cnt;
    uint8_t pm1_evt_len;
    uint8_t pm1_cnt_len;
    uint16_t sci_irq;
    uint64_t facs_addr;
    uint64_t pm1a_evt_addr;
    uint64_t pm1b_evt_addr;
    uint64_t pm1a_cnt_addr;
    uint64_t pm1b_cnt_addr;
    uint8_t pm1a_evt_space;
    uint8_t pm1b_evt_space;
    uint8_t pm1a_cnt_space;
    uint8_t pm1b_cnt_space;
    uint8_t hardware_reduced;
    uint8_t last_resume;
    uint8_t audio_was_playing;
    uint32_t facs_len;
    uint32_t facs_flags;
    uint8_t facs_version;
    uint32_t old_facs_ospm_flags;
    uint64_t old_facs_x_wake;
    void* s3_trampoline_page;
} arkm_x7_power_t;
typedef struct {
    uint8_t active;
    uint8_t mode;
    uint8_t launched;
    uint8_t exited;
    uint8_t vmx_active;
    uint8_t vmx_failed;
    uint8_t vmx_cr4_owned;
    uint8_t attempted;
    uint64_t vmcb_phys;
    uint64_t hsave_phys;
    uint64_t vmxon_phys;
    void* vmcb;
    void* hsave;
    void* vmxon;
    void* host_stack;
    void* guest_code;
    void* guest_stack;
    uint64_t ept_phys;
    void* ept_pml4;
    void* ept_pdpt;
    void* ept_pd;
    uint32_t exit_code;
} arkm_x7_vcpu_t;
void arkm_x7_hda_free(void);
int arkm_x7_ipv6_mac_is_valid(const uint8_t mac[6]);
typedef struct __attribute__((packed)) {
    uint64_t cr3;
    uint64_t rsp;
    uint64_t rip;
    uint64_t rbx;
    uint64_t rbp;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t resumed;
    struct gdt_ptr_64 gdtr;
    struct idt_ptr_64 idtr;
    uint8_t alignment_pad[4];
    uint64_t fs_base;
    uint64_t gs_base;
    uint64_t kernel_gs_base;
    uint64_t efer;
    uint64_t cr0;
    uint64_t cr4;
} arkm_x7_s3_context_t;
_Static_assert(offsetof(arkm_x7_s3_context_t, gdtr) == 80U, "S3 trampoline GDTR offset");
_Static_assert(offsetof(arkm_x7_s3_context_t, idtr) == 90U, "S3 trampoline IDTR offset");
_Static_assert(offsetof(arkm_x7_s3_context_t, fs_base) == 104U, "S3 trampoline FS base offset");
_Static_assert(offsetof(arkm_x7_s3_context_t, efer) == 128U, "S3 trampoline EFER offset");
_Static_assert(offsetof(arkm_x7_s3_context_t, cr0) == 136U, "S3 trampoline CR0 offset");
_Static_assert(offsetof(arkm_x7_s3_context_t, cr4) == 144U, "S3 trampoline CR4 offset");
typedef struct __attribute__((packed)) {
    uint8_t space_id;
    uint8_t bit_width;
    uint8_t bit_offset;
    uint8_t access_size;
    uint64_t address;
} arkm_x7_acpi_gas_t;

#endif /* ARKM_TYPES_H */
