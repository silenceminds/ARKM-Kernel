#include "arkm/kernel.h"



static inline uint64_t arkm_syscall(uint64_t sys_num, uint64_t param) {
    uint64_t ret;
    __asm__ volatile ("int $0x80" : "=a" (ret) : "D" (sys_num), "S" (param) : "memory");
    return ret;
}

int socket(int domain, int type, int protocol) {
    (void)domain; (void)type; (void)protocol;
    return (int)arkm_syscall(11, 0);
}

int bind(int sockfd, uint16_t port) {
    (void)sockfd;
    return (int)arkm_syscall(12, (uint64_t)port);
}

int listen(int sockfd, int backlog) {
    (void)sockfd;
    return (int)arkm_syscall(13, (uint64_t)backlog);
}

int accept(int sockfd) {
    (void)sockfd;
    return (int)arkm_syscall(16, (uint64_t)sockfd);
}

ssize_t recv(int sockfd, void *buf, size_t len, int flags) {
    (void)sockfd; (void)len; (void)flags;
    return (ssize_t)arkm_syscall(17, (uint64_t)buf);
}

ssize_t send(int sockfd, const void *buf, size_t len, int flags) {
    sys_send_args_t args = {sockfd, buf, len, flags};
    return (ssize_t)arkm_syscall(19, (uint64_t)&args);
}

int open(const char *pathname, int flags) {
    (void)flags;
    return (int)arkm_syscall(21, (uint64_t)pathname);
}

ssize_t read(int fd, void *buf, size_t count) {
    sys_read_args_t args = {fd, buf, count};
    return (ssize_t)arkm_syscall(22, (uint64_t)&args);
}

int close(int fd) {
    return (int)arkm_syscall(23, (uint64_t)fd);
}

void* malloc(size_t size) {
    static uint64_t current_brk = 0;
    if (current_brk == 0) {
        current_brk = arkm_syscall(18, 0);
    }
    uint64_t allocated_mem = current_brk;
    current_brk += size;
    arkm_syscall(18, current_brk);
    return (void*)allocated_mem;
}

void printf(const char* format) {
    ui_text_t txt;
    txt.x = 20;
    txt.y = 40;
    txt.color = 0xFFFFFF;
    int i = 0;
    while(format[i] && i < 63) { txt.text[i] = format[i]; i++; }
    txt.text[i] = '\0';
    arkm_syscall(10, (uint64_t)&txt);
}

int luna_open(const char* path, uint32_t flags) {
    luna_open_args_t args;
    args.path = path;
    args.flags = flags;
    return (int)arkm_syscall(31, (uint64_t)&args);
}

ssize_t luna_read(int handle, void* buffer, size_t length) {
    luna_io_args_t args;
    args.handle = (uint32_t)handle;
    args.buffer = buffer;
    args.length = (uint32_t)length;
    return (ssize_t)arkm_syscall(32, (uint64_t)&args);
}

ssize_t luna_write(int handle, const void* buffer, size_t length) {
    luna_io_args_t args;
    args.handle = (uint32_t)handle;
    args.buffer = (void*)buffer;
    args.length = (uint32_t)length;
    return (ssize_t)arkm_syscall(33, (uint64_t)&args);
}

int luna_close(int handle) {
    return (int)arkm_syscall(34, (uint64_t)handle);
}

int luna_create(const char* path) {
    return (int)arkm_syscall(35, (uint64_t)path);
}

int luna_mkdir(const char* path) {
    return (int)arkm_syscall(36, (uint64_t)path);
}

int luna_unlink(const char* path) {
    return (int)arkm_syscall(37, (uint64_t)path);
}

int luna_stat(const char* path, luna_stat_t* out) {
    luna_stat_args_t args;
    args.path = path;
    args.out_stat = out;
    return (int)arkm_syscall(39, (uint64_t)&args);
}

int luna_event_create(int auto_reset) {
    return (int)arkm_syscall(40, (uint64_t)(auto_reset ? 1U : 0U));
}

int luna_event_signal(int event_id) {
    return (int)arkm_syscall(41, (uint64_t)event_id);
}

int luna_event_wait(int event_id) {
    return (int)arkm_syscall(42, (uint64_t)event_id);
}

int luna_query(luna_query_t* out) {
    return (int)arkm_syscall(43, (uint64_t)out);
}

int luna_service_register(const char* name, uint8_t role, uint8_t flags) {
    luna_service_register_args_t args;
    args.name = name;
    args.role = role;
    args.flags = flags;
    args.reserved = 0;
    return (int)arkm_syscall(44, (uint64_t)&args);
}

int luna_service_heartbeat(int service_id) {
    return (int)arkm_syscall(45, (uint64_t)service_id);
}

int getpid(void) { return (int)arkm_syscall(46, 0); }

int getuid(void) { return (int)arkm_syscall(47, 0); }

int getgid(void) { return (int)arkm_syscall(48, 0); }

int getppid(void) { return (int)arkm_syscall(53, 0); }

int kill(int pid, int sig) {
    arkm6_proc_args_t a;
    memset(&a, 0, sizeof(a));
    a.pid = (uint32_t)pid;
    a.sig_or_status = (uint32_t)sig;
    return (int)arkm_syscall(54, (uint64_t)&a);
}

int waitpid(int pid, int* status, int options) {
    arkm6_proc_args_t a;
    memset(&a, 0, sizeof(a));
    a.pid = (uint32_t)pid;
    a.options = (uint32_t)options;
    int rc = (int)arkm_syscall(55, (uint64_t)&a);
    if (rc >= 0 && status) *status = (int)a.sig_or_status;
    return rc;
}

int pipe(int fds[2]) {
    if (!fds) return -1;
    return (int)arkm_syscall(56, (uint64_t)fds);
}

ssize_t write(int fd, const void* buffer, size_t length) {
    arkm6_io_args_t a;
    a.fd = fd; a.buffer = (void*)buffer; a.length = (uint32_t)length;
    return (ssize_t)arkm_syscall(58, (uint64_t)&a);
}

void* mmap(void* addr, size_t length, int prot, int flags, int fd, long offset) {
    (void)fd; (void)offset;
    arkm6_vm_args_t a;
    a.op = ARKM6_VM_MAP; a.addr = (uint64_t)addr; a.length = length;
    a.prot = (uint32_t)prot; a.flags = (uint32_t)flags;
    uint64_t ret = arkm_syscall(59, (uint64_t)&a);
    return (ret == (uint64_t)-1) ? (void*)0 : (void*)ret;
}

int munmap(void* addr, size_t length) {
    arkm6_vm_args_t a;
    a.op = ARKM6_VM_UNMAP; a.addr = (uint64_t)addr; a.length = length;
    a.prot = 0; a.flags = 0;
    return (int)arkm_syscall(59, (uint64_t)&a);
}

int mprotect(void* addr, size_t length, int prot) {
    arkm6_vm_args_t a;
    a.op = ARKM6_VM_PROTECT; a.addr = (uint64_t)addr; a.length = length;
    a.prot = (uint32_t)prot; a.flags = 0;
    return (int)arkm_syscall(59, (uint64_t)&a);
}

uint64_t luna_capabilities(void) {
    arkm6_cap_args_t a;
    a.op = ARKM6_CAP_QUERY; a.value = 0;
    return arkm_syscall(60, (uint64_t)&a);
}

int luna_sched_setaffinity(int pid, uint64_t cpu_mask) {
    arkm6_sched_policy_args_t a;
    memset(&a, 0, sizeof(a));
    a.op = 1U; a.pid = (uint32_t)pid; a.cpu_mask = cpu_mask;
    return (int)arkm_syscall(64, (uint64_t)&a);
}

int luna_sched_set_amp_role(int pid, uint32_t role) {
    arkm6_sched_policy_args_t a;
    memset(&a, 0, sizeof(a));
    a.op = 2U; a.pid = (uint32_t)pid; a.amp_role = role;
    return (int)arkm_syscall(64, (uint64_t)&a);
}

int luna_sched_get_policy(int pid, arkm6_sched_policy_args_t* out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->op = 0U; out->pid = (uint32_t)pid;
    return (int)arkm_syscall(64, (uint64_t)out);
}

int luna_event_next(arkm6_event_t* out) {
    if (!out) return -1;
    arkm6_event_read_args_t a;
    memset(&a, 0, sizeof(a));
    int rc = (int)arkm_syscall(65, (uint64_t)&a);
    if (rc == 0) *out = a.event;
    return rc;
}

int luna_audit_latest(arkm6_audit_event_t* out) {
    if (!out) return -1;
    arkm6_audit_read_args_t a;
    memset(&a, 0, sizeof(a));
    int rc = (int)arkm_syscall(66, (uint64_t)&a);
    if (rc == 0) *out = a.event;
    return rc;
}

int chdir(const char* path) {
    arkm6_path_args_t a;
    memset(&a, 0, sizeof(a));
    if (!path) return -1;
    size_t i = 0; while (path[i] && i + 1U < sizeof(a.path)) { a.path[i] = path[i]; i++; }
    a.path[i] = '\0';
    return (int)arkm_syscall(67, (uint64_t)&a);
}

char* getcwd(char* buf, size_t size) {
    if (!buf || size == 0 || size < ARKM6_MAX_CWD) return (char*)0;
    arkm6_path_args_t a;
    memset(&a, 0, sizeof(a));
    if (arkm_syscall(68, (uint64_t)&a) != 0) return (char*)0;
    memcpy(buf, a.path, size < sizeof(a.path) ? size : sizeof(a.path));
    buf[size - 1U] = '\0';
    return buf;
}

uint64_t luna_fs_free_bytes(void) {
    return arkm_syscall(69, 0);
}
