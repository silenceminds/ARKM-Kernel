// lib.c - minimal user-space library for ARKM Ring 3 programs.
//
// This file previously used a Linux-style five-argument syscall ABI and
// did not compile (missing ssize_t/off_t, placeholder printf).  The kernel
// syscall gate (int 0x80) takes exactly two parameters - syscall number in
// rdi and one parameter pointer/value in rsi, return value in rax - see
// userspace/app.c and kernel/syscall.c.  This library now follows that ABI.
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

typedef long ssize_t;
typedef long off_t;

/* Kernel syscall numbers used here (kernel/syscall.c syscall_table). */
#define SYS_EXIT        7
#define SYS_BRK         18
#define SYS_OPEN        21
#define SYS_READ_FD     22
#define SYS_CLOSE_FD    23
#define SYS_LUNA_CREATE 35
#define SYS_WRITE_FD    58

#define STDOUT 1

/* Argument block for SYS_READ_FD; layout must match sys_read_args_t in
 * include/arkm/types.h. */
typedef struct { int fd; void* buf; size_t count; } sys_read_args_t;
/* Argument block for SYS_WRITE_FD; layout must match arkm6_io_args_t. */
typedef struct { int32_t fd; void* buffer; uint32_t length; } arkm6_io_args_t;

static inline uint64_t arkm_syscall2(uint64_t num, uint64_t param) {
    uint64_t ret;
    __asm__ volatile ("int $0x80" : "=a" (ret) : "D" (num), "S" (param) : "memory");
    return ret;
}

void* malloc(size_t size) {
    static uint64_t current_brk = 0;
    if (size == 0) return NULL;
    /* Bump allocator over the kernel brk heap; free() cannot reclaim. */
    size_t rounded = (size + 15U) & ~(size_t)15U;
    if (rounded < size) return NULL;
    if (current_brk == 0) {
        current_brk = arkm_syscall2(SYS_BRK, 0);
        if (current_brk == 0 || current_brk == (uint64_t)-1) return NULL;
    }
    uint64_t allocated = current_brk;
    current_brk += rounded;
    if (arkm_syscall2(SYS_BRK, current_brk) == (uint64_t)-1) return NULL;
    return (void*)(uintptr_t)allocated;
}

void free(void* ptr) {
    /* The brk bump heap does not support per-allocation release. */
    (void)ptr;
}

int open(const char* path, int flags) {
    (void)flags; /* Kernel sys_open resolves the path only. */
    if (!path) return -1;
    return (int)arkm_syscall2(SYS_OPEN, (uint64_t)(uintptr_t)path);
}

int creat(const char* path) {
    if (!path) return -1;
    return (int)arkm_syscall2(SYS_LUNA_CREATE, (uint64_t)(uintptr_t)path);
}

int close(int fd) {
    return (int)arkm_syscall2(SYS_CLOSE_FD, (uint64_t)(int64_t)fd);
}

ssize_t read(int fd, void* buf, size_t count) {
    sys_read_args_t args = {fd, buf, count};
    return (ssize_t)arkm_syscall2(SYS_READ_FD, (uint64_t)(uintptr_t)&args);
}

/* Kernel SYS_WRITE_FD only accepts pipe write ends (fd type 3); there is no
 * console stdout fd.  putchar/printf below therefore only produce output
 * when fd 1 has been replaced by a pipe. */
ssize_t write(int fd, const void* buf, size_t count) {
    arkm6_io_args_t args = {fd, (void*)buf, (uint32_t)count};
    return (ssize_t)arkm_syscall2(SYS_WRITE_FD, (uint64_t)(uintptr_t)&args);
}

off_t lseek(int fd, off_t offset, int whence) {
    /* The kernel exposes no lseek syscall; file offsets are kernel-side. */
    (void)fd; (void)offset; (void)whence;
    return (off_t)-1;
}

void putchar(char c) {
    (void)write(STDOUT, &c, 1);
}

void puts(const char* str) {
    if (!str) return;
    while (*str) putchar(*str++);
    putchar('\n');
}

static void print_u64(uint64_t value, unsigned base) {
    char buf[24];
    int i = 0;
    if (value == 0) { putchar('0'); return; }
    while (value) {
        unsigned digit = (unsigned)(value % base);
        buf[i++] = (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
        value /= base;
    }
    while (i > 0) putchar(buf[--i]);
}

void printf(const char* fmt, ...) {
    if (!fmt) return;
    va_list ap;
    va_start(ap, fmt);
    while (*fmt) {
        if (*fmt != '%') { putchar(*fmt++); continue; }
        fmt++;
        if (*fmt == '\0') break;
        switch (*fmt) {
            case 's': {
                const char* s = va_arg(ap, const char*);
                if (!s) s = "(null)";
                while (*s) putchar(*s++);
                break;
            }
            case 'd': case 'i': {
                int32_t v = va_arg(ap, int32_t);
                if (v < 0) { putchar('-'); print_u64((uint64_t)(-(int64_t)v), 10); }
                else print_u64((uint64_t)v, 10);
                break;
            }
            case 'u': print_u64(va_arg(ap, uint32_t), 10); break;
            case 'x': print_u64(va_arg(ap, uint32_t), 16); break;
            case 'c': putchar((char)va_arg(ap, int)); break;
            case '%': putchar('%'); break;
            default: putchar('%'); putchar(*fmt); break;
        }
        fmt++;
    }
    va_end(ap);
}

void exit(int status) {
    (void)arkm_syscall2(SYS_EXIT, (uint64_t)(int64_t)status);
    while (1) { }
}
