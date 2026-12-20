#include <stdint.h>
#include <stddef.h>

#define SYS_EXIT        7
#define SYS_DRAW_RECT   9
#define SYS_DRAW_TEXT  10

typedef struct { int x, y, w, h; uint32_t color; } ui_rect_t;
typedef struct { int x, y; uint32_t color; char text[64]; } ui_text_t;

void* memset(void* dest, int val, size_t count) {
    uint8_t* d = (uint8_t*)dest;
    for (size_t i = 0; i < count; i++) d[i] = (uint8_t)val;
    return dest;
}

void* memcpy(void* dest, const void* src, size_t count) {
    uint8_t* d = (uint8_t*)dest;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < count; i++) d[i] = s[i];
    return dest;
}

static uint64_t arkm_syscall(uint64_t sys_num, uint64_t param) {
    uint64_t ret;
    __asm__ volatile ("int $0x80" : "=a" (ret) : "D" (sys_num), "S" (param) : "memory");
    return ret;
}

static void copy_text(char* dst, const char* src, size_t cap) {
    size_t i = 0;
    if (!cap) return;
    while (src[i] != '\0' && i + 1U < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void draw_rect(int x, int y, int w, int h, uint32_t color) {
    ui_rect_t rect;
    rect.x = x;
    rect.y = y;
    rect.w = w;
    rect.h = h;
    rect.color = color;
    (void)arkm_syscall(SYS_DRAW_RECT, (uint64_t)&rect);
}

static void draw_text(int x, int y, uint32_t color, const char* str) {
    ui_text_t txt;
    txt.x = x;
    txt.y = y;
    txt.color = color;
    copy_text(txt.text, str, sizeof(txt.text));
    (void)arkm_syscall(SYS_DRAW_TEXT, (uint64_t)&txt);
}

void _start(void) {
    /* Container application surface. The engine launches this ELF inside a
     * fresh ARKM-X namespace with a dedicated 200x200 window. */
    draw_rect(0, 0, 200, 200, 0x14233A);
    draw_rect(0, 0, 200, 30, 0x0E4D64);
    draw_text(10, 8, 0xFFFFFF, "ARKM DOCKER");
    draw_rect(20, 48, 160, 2, 0x35C4E8);
    draw_text(20, 68, 0x9BF6FF, "CONTAINER ONLINE");
    draw_text(20, 90, 0xE6FF9B, "ROOTFS MERGED");
    draw_text(20, 112, 0xFFE08A, "NS + SERVICE OK");
    draw_rect(40, 150, 120, 28, 0x1E88A8);
    draw_text(54, 157, 0xFFFFFF, "EXIT 0");

    (void)arkm_syscall(SYS_EXIT, 0ULL);
    for (;;) {
        __asm__ volatile ("pause");
    }
}
