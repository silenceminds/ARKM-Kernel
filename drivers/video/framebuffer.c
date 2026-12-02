#include "arkm/kernel.h"

uint32_t screen_pitch = 1280 * 4;

int compositor_enabled = 1;

const uint8_t font8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, {0x18,0x3c,0x3c,0x18,0x18,0x00,0x18,0x00}, {0x66,0x66,0x24,0x00,0x00,0x00,0x00,0x00}, {0x6c,0x6c,0xfe,0x6c,0xfe,0x6c,0x6c,0x00},
    {0x18,0x3e,0x60,0x3c,0x06,0x7c,0x18,0x00}, {0x00,0x66,0x6c,0x18,0x30,0x66,0x00,0x00}, {0x38,0x6c,0x38,0x76,0xdc,0xcc,0x76,0x00}, {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00},
    {0x0c,0x18,0x30,0x30,0x30,0x18,0x0c,0x00}, {0x30,0x18,0x0c,0x0c,0x0c,0x18,0x30,0x00}, {0x00,0x66,0x3c,0xff,0x3c,0x66,0x00,0x00}, {0x00,0x18,0x18,0x7e,0x18,0x18,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, {0x00,0x00,0x00,0x7e,0x00,0x00,0x00,0x00}, {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, {0x06,0x0c,0x18,0x30,0x60,0xc0,0x80,0x00},
    {0x3c,0x66,0x6e,0x76,0x66,0x66,0x3c,0x00}, {0x18,0x38,0x18,0x18,0x18,0x18,0x7e,0x00}, {0x3c,0x66,0x06,0x1c,0x30,0x60,0x7e,0x00}, {0x3c,0x66,0x06,0x1c,0x06,0x66,0x3c,0x00},
    {0x1c,0x3c,0x6c,0xcc,0xfe,0x0c,0x1e,0x00}, {0x7e,0x60,0x7c,0x06,0x06,0x66,0x3c,0x00}, {0x3c,0x66,0x60,0x7c,0x66,0x66,0x3c,0x00}, {0x7e,0x06,0x0c,0x18,0x30,0x30,0x30,0x00},
    {0x3c,0x66,0x66,0x3c,0x66,0x66,0x3c,0x00}, {0x3c,0x66,0x66,0x3e,0x06,0x66,0x3c,0x00}, {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00}, {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30},
    {0x0c,0x18,0x30,0x60,0x30,0x18,0x0c,0x00}, {0x00,0x00,0x7e,0x00,0x7e,0x00,0x00,0x00}, {0x30,0x18,0x0c,0x06,0x0c,0x18,0x30,0x00}, {0x3c,0x66,0x06,0x0c,0x18,0x00,0x18,0x00},
    {0x3c,0x66,0x6e,0x6e,0x60,0x66,0x3c,0x00}, {0x3c,0x66,0x66,0x7e,0x66,0x66,0x66,0x00}, {0x7c,0x66,0x66,0x7c,0x66,0x66,0x7c,0x00}, {0x3c,0x66,0x60,0x60,0x60,0x66,0x3c,0x00},
    {0x78,0x6c,0x66,0x66,0x66,0x6c,0x78,0x00}, {0x7e,0x60,0x60,0x7c,0x60,0x60,0x7e,0x00}, {0x7e,0x60,0x60,0x7c,0x60,0x60,0x60,0x00}, {0x3c,0x66,0x60,0x6e,0x66,0x66,0x3c,0x00},
    {0x66,0x66,0x66,0x7e,0x66,0x66,0x66,0x00}, {0x3c,0x18,0x18,0x18,0x18,0x18,0x3c,0x00}, {0x06,0x06,0x06,0x06,0x06,0x66,0x3c,0x00}, {0x66,0x6c,0x78,0x70,0x78,0x6c,0x66,0x00},
    {0x60,0x60,0x60,0x60,0x60,0x60,0x7e,0x00}, {0x63,0x77,0x7f,0x6b,0x63,0x63,0x63,0x00}, {0x66,0x76,0x7e,0x7e,0x6e,0x66,0x66,0x00}, {0x3c,0x66,0x66,0x66,0x66,0x66,0x3c,0x00},
    {0x7c,0x66,0x66,0x7c,0x60,0x60,0x60,0x00}, {0x3c,0x66,0x66,0x66,0x6a,0x6c,0x36,0x00}, {0x7c,0x66,0x66,0x7c,0x78,0x6c,0x66,0x00}, {0x3c,0x66,0x60,0x3c,0x06,0x66,0x3c,0x00},
    {0x7e,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, {0x66,0x66,0x66,0x66,0x66,0x66,0x3c,0x00}, {0x66,0x66,0x66,0x66,0x66,0x3c,0x18,0x00}, {0x63,0x63,0x6b,0x7f,0x77,0x63,0x63,0x00},
    {0x66,0x66,0x3c,0x18,0x3c,0x66,0x66,0x00}, {0x66,0x66,0x66,0x3c,0x18,0x18,0x18,0x00}, {0x7e,0x06,0x0c,0x18,0x30,0x60,0x7e,0x00},
    {0x3c,0x30,0x30,0x30,0x30,0x30,0x3c,0x00}, {0x00,0x40,0x20,0x10,0x08,0x04,0x02,0x00}, {0x3c,0x0c,0x0c,0x0c,0x0c,0x0c,0x3c,0x00}, {0x18,0x3c,0x66,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0xff,0x00}, {0x30,0x18,0x0c,0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x3c,0x06,0x3e,0x66,0x3e,0x00}, {0x60,0x60,0x7c,0x66,0x66,0x66,0x7c,0x00},
    {0x00,0x00,0x3c,0x60,0x60,0x60,0x3c,0x00}, {0x06,0x06,0x3e,0x66,0x66,0x66,0x3e,0x00}, {0x00,0x00,0x3c,0x66,0x7e,0x60,0x3c,0x00}, {0x1c,0x30,0x7c,0x30,0x30,0x30,0x30,0x00},
    {0x00,0x00,0x3e,0x66,0x66,0x3e,0x06,0x3c}, {0x60,0x60,0x7c,0x66,0x66,0x66,0x66,0x00}, {0x18,0x00,0x38,0x18,0x18,0x18,0x3c,0x00}, {0x0c,0x00,0x1c,0x0c,0x0c,0x0c,0xcc,0x78},
    {0x60,0x60,0x66,0x6c,0x78,0x6c,0x66,0x00}, {0x38,0x18,0x18,0x18,0x18,0x18,0x3c,0x00}, {0x00,0x00,0x6c,0xfe,0xd6,0xd6,0xc6,0x00}, {0x00,0x00,0x7c,0x66,0x66,0x66,0x66,0x00},
    {0x00,0x00,0x3c,0x66,0x66,0x66,0x3c,0x00}, {0x00,0x00,0x7c,0x66,0x66,0x7c,0x60,0x60}, {0x00,0x00,0x3e,0x66,0x66,0x3e,0x06,0x06}, {0x00,0x00,0x7c,0x66,0x60,0x60,0x60,0x00},
    {0x00,0x00,0x3e,0x60,0x3c,0x06,0x7c,0x00}, {0x30,0x30,0x7c,0x30,0x30,0x30,0x1c,0x00}, {0x00,0x00,0x66,0x66,0x66,0x66,0x3e,0x00}, {0x00,0x00,0x66,0x66,0x66,0x3c,0x18,0x00},
    {0x00,0x00,0xc6,0xd6,0xd6,0xfe,0x6c,0x00}, {0x00,0x00,0x66,0x3c,0x18,0x3c,0x66,0x00}, {0x00,0x00,0x66,0x66,0x66,0x3e,0x06,0x3c}, {0x00,0x00,0x7e,0x0c,0x18,0x30,0x7e,0x00},
    {0x1c,0x30,0x30,0xe0,0x30,0x30,0x1c,0x00}, {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, {0x38,0x0c,0x0c,0x07,0x0c,0x0c,0x38,0x00}, {0x38,0x44,0x00,0x00,0x00,0x00,0x00,0x00}
};

void map_gpu_64(uint64_t fb_addr) {
    /* P3[3] covers 0xC0000000-0xFFFFFFFF. Map the complete 1-GiB window
     * with 2-MiB identity leaves so MMIO devices do not hit sparse holes. */
    const uint64_t identity_base = 0xC0000000ULL;
    const uint64_t two_mb = 0x200000ULL;
    const uint64_t four_kb = 0x1000ULL;
    const uint64_t pde_flags = 0x9BULL; /* Present | RW | PWT | PCD | PS (UC) */
    uint64_t framebuffer_start = arkm_mb2_framebuffer_valid
        ? arkm_mb2_framebuffer_phys : fb_addr;
    uint64_t framebuffer_bytes = (uint64_t)screen_pitch * (uint64_t)screen_height;
    uint64_t framebuffer_end = framebuffer_start + framebuffer_bytes;
    int framebuffer_range_valid =
        framebuffer_start >= fb_addr && framebuffer_end >= framebuffer_start &&
        fb_addr <= UINT64_MAX - 0x1000000ULL &&
        framebuffer_end <= fb_addr + 0x1000000ULL &&
        framebuffer_start >= identity_base && framebuffer_end <= 0x100000000ULL;
    int framebuffer_wc = framebuffer_range_valid ? arkm_pat_configure_wc() : 0;

    for (uint32_t i = 0U; i < 512U; ++i)
        fb_pd[i] = (identity_base + ((uint64_t)i << 21)) | pde_flags;

    p3_table[3] = ((uint64_t)fb_pd) | 0x03ULL;

    if (framebuffer_wc) {
        /* Keep the direct identity mapping cache type consistent with the
         * WC alias. Only actual framebuffer pages become WC; surrounding MMIO
         * and any padding in the 16-MiB alias remain UC. */
        for (uint32_t i = 0U; i < 8U; ++i) {
            uint64_t chunk_start = fb_addr + (uint64_t)i * two_mb;
            uint64_t chunk_end = chunk_start + two_mb;
            if (chunk_start < identity_base || chunk_start >= 0x100000000ULL ||
                framebuffer_start >= chunk_end || framebuffer_end <= chunk_start)
                continue;
            uint32_t pde_index = (uint32_t)((chunk_start - identity_base) >> 21);
            /* 0xFC000000-0xFCFFFFFF is the intentional 16-MiB framebuffer
             * alias, so it cannot also carry distinct identity mappings. */
            if (pde_index >= 480U && pde_index < 488U) continue;
            if (pde_index >= 512U) continue;
            for (uint32_t page = 0U; page < 512U; ++page) {
                uint64_t phys = chunk_start + (uint64_t)page * four_kb;
                uint64_t page_end = phys + four_kb;
                uint64_t flags = 0x1BULL; /* Present | RW | PWT | PCD = UC */
                if (phys < framebuffer_end && page_end > framebuffer_start)
                    flags = 0x83ULL; /* Present | RW | 4-KiB PAT bit = WC */
                fb_identity_pts[i][page] = phys | flags;
            }
            fb_pd[pde_index] = ((uint64_t)fb_identity_pts[i]) | 0x03ULL;
        }

        /* Stable framebuffer alias at 0xFC000000. Eight page tables cover a
         * 16-MiB window, enough for a 1280x720x64-bpp surface plus alignment.
         * PTE PAT bit 7 selects PAT entry 4 (WC). */
        for (uint32_t i = 0U; i < 8U; ++i) {
            uint64_t chunk_start = fb_addr + (uint64_t)i * two_mb;
            for (uint32_t page = 0U; page < 512U; ++page) {
                uint64_t phys = chunk_start + (uint64_t)page * four_kb;
                uint64_t page_end = phys + four_kb;
                uint64_t flags = 0x1BULL; /* UC for unused padding */
                if (phys < framebuffer_end && page_end > framebuffer_start)
                    flags = 0x83ULL; /* WC for actual framebuffer pages */
                fb_alias_pts[i][page] = phys | flags;
            }
            fb_pd[480U + i] = ((uint64_t)fb_alias_pts[i]) | 0x03ULL;
        }
    } else {
        /* PAT unsupported, custom PAT slot, or framebuffer outside the known
         * 3-4-GiB identity window: retain the original conservative UC alias. */
        for (uint32_t i = 0U; i < 8U; ++i)
            fb_pd[480U + i] = (fb_addr + ((uint64_t)i << 21)) | pde_flags;
    }

    qemu_serial_write(framebuffer_wc
        ? "[FRAMEBUFFER] PAT write-combining enabled with 4-KiB cache-consistent leaves\n"
        : "[FRAMEBUFFER] PAT WC unsafe/unavailable; using UC mapping\n");
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

void init_gpu() {
    /* Bochs VBE writes can override an active UEFI GOP mode. Only use this
     * legacy mode switch on the BIOS path when GOP information is absent. */
    if (arkm_efi_boot_path || arkm_mb2_framebuffer_valid) {
        qemu_serial_write("[UEFI] legacy Bochs VBE mode switch suppressed\n");
        return;
    }
    outw(0x01CE, 4); outw(0x01CF, 0);
    outw(0x01CE, 1); outw(0x01CF, 1280);
    outw(0x01CE, 2); outw(0x01CF, 720);
    outw(0x01CE, 3); outw(0x01CF, 32);
    outw(0x01CE, 4); outw(0x01CF, 0x41);
}

void window_put_pixel(int screen_x, int screen_y, uint32_t color) {
    if (active_window_id < 0) return;
    window_t* win = &windows[active_window_id];
    int local_x = screen_x - win->x;
    int local_y = screen_y - win->y;
    if (local_x < 0 || local_x >= win->w || local_y < 0 || local_y >= win->h) return;
    win->buffer[(uint32_t)local_y * WINDOW_BUFFER_STRIDE + (uint32_t)local_x] = color;
    compositor_mark_damage(screen_x, screen_y, 1, 1);
}

void draw_pixel(uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b) {
    if (!compositor_enabled) {
        if (!framebuffer || x >= screen_width || y >= screen_height) return;
        arkm_fb_write_pixel(x, y, ((uint32_t)r << 16) | ((uint32_t)g << 8) | b);
    }
    else {
        window_put_pixel(x, y, (r << 16) | (g << 8) | b);
    }
}

void window_draw_rect(int win_id, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    if (win_id < 0 || win_id >= num_windows || w <= 0 || h <= 0) return;
    window_t* win = &windows[win_id];
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > win->content_w) x1 = win->content_w;
    if (y1 > win->content_h) y1 = win->content_h;
    if (x1 > (int)WINDOW_BUFFER_STRIDE) x1 = (int)WINDOW_BUFFER_STRIDE;
    if (y1 > (int)WINDOW_BUFFER_HEIGHT) y1 = (int)WINDOW_BUFFER_HEIGHT;
    if (x0 >= x1 || y0 >= y1) return;
    uint32_t color = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    uint32_t width = (uint32_t)(x1 - x0);
    for (int py = y0; py < y1; py++) {
        uint32_t* row = &win->buffer[(uint32_t)py * WINDOW_BUFFER_STRIDE + (uint32_t)x0];
        for (uint32_t px = 0; px < width; px++) row[px] = color;
    }
    compositor_mark_damage(win->x + x0, win->y + y0, x1 - x0, y1 - y0);
}

void draw_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b) {
    if (w == 0U || h == 0U) return;
    if (!compositor_enabled) {
        if (!framebuffer || x >= screen_width || y >= screen_height) return;
        uint32_t x1 = x + w;
        uint32_t y1 = y + h;
        if (x1 < x || x1 > screen_width) x1 = screen_width;
        if (y1 < y || y1 > screen_height) y1 = screen_height;
        uint32_t color = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        for (uint32_t py = y; py < y1; py++) {
            for (uint32_t px = x; px < x1; px++)
                arkm_fb_write_pixel(px, py, color);
        }
    } else if (active_window_id >= 0 && active_window_id < num_windows) {
        window_t* win = &windows[active_window_id];
        int64_t lx = (int64_t)x - win->x;
        int64_t ly = (int64_t)y - win->y;
        if (lx < -2147483647LL || lx > 2147483647LL || ly < -2147483647LL || ly > 2147483647LL) return;
        window_draw_rect(active_window_id, (int)lx, (int)ly, (int)w, (int)h, r, g, b);
    }
}

void window_print_string(int win_id, int x, int y, const char* str, uint8_t r, uint8_t g, uint8_t b) {
    int cur_x = x;
    for (size_t i = 0; str[i] != '\0'; i++) {
        window_draw_char(win_id, cur_x, y, str[i], r, g, b);
        cur_x += 16;
    }
}

void print_string(uint32_t x, uint32_t y, const char* str, uint8_t r, uint8_t g, uint8_t b) {
    uint64_t flags;
    arkm_lock_irqsave(&screen_lock, &flags);
    uint32_t cur_x = x;
    if (!compositor_enabled) {
        for (size_t i = 0; str[i] != '\0'; i++) {
            draw_char(cur_x, y, str[i], r, g, b);
            cur_x += 16;
        }
    }
    else {
        if (active_window_id >= 0) {
            window_t* win = &windows[active_window_id];
            window_print_string(active_window_id, x - win->x, y - win->y, str, r, g, b);
        }
    }
    /* window_draw_char() records the affected glyph area. */
    arkm_unlock_irqrestore(&screen_lock, flags);
}

uint64_t sys_draw_rect_ui(uint64_t param) {
    ui_rect_t rect;
    if (!validate_user_pointer(param, sizeof(rect))) return (uint64_t)-1;
    if (!aegis_copy_from_user(&rect, param, sizeof(rect))) return (uint64_t)-1;
    if (rect.w <= 0 || rect.h <= 0 || rect.w > 4096 || rect.h > 4096)
        return (uint64_t)-1;
    if (app_context.valid) {
        for (int i = 0; i < registered_services_count; i++) {
            if (micro_registry[i].cr3 == app_context.cr3) {
                window_draw_rect(micro_registry[i].win_id, rect.x, rect.y,
                                 rect.w, rect.h,
                                 (rect.color >> 16) & 0xFF,
                                 (rect.color >> 8) & 0xFF,
                                 rect.color & 0xFF);
                if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
                return 1;
            }
        }
    }
    return 0;
}

int arkm_fb_bpp_storage_valid(uint8_t bpp) {
    return bpp == 8U || bpp == 15U || bpp == 16U ||
           (bpp >= 24U && bpp <= 64U && (bpp & 7U) == 0U);
}

int arkm_fb_rgb_layout_valid(uint8_t bpp, uint8_t type,
                                    uint8_t red_pos, uint8_t red_size,
                                    uint8_t green_pos, uint8_t green_size,
                                    uint8_t blue_pos, uint8_t blue_size) {
    if (type != 1U || !arkm_fb_bpp_storage_valid(bpp)) return 0;
    if (red_size == 0U || red_size > 32U ||
        green_size == 0U || green_size > 32U ||
        blue_size == 0U || blue_size > 32U) return 0;
    if ((uint32_t)red_pos + red_size > bpp ||
        (uint32_t)green_pos + green_size > bpp ||
        (uint32_t)blue_pos + blue_size > bpp) return 0;

    uint64_t red_mask = ((1ULL << red_size) - 1ULL) << red_pos;
    uint64_t green_mask = ((1ULL << green_size) - 1ULL) << green_pos;
    uint64_t blue_mask = ((1ULL << blue_size) - 1ULL) << blue_pos;
    if ((red_mask & green_mask) != 0ULL ||
        (red_mask & blue_mask) != 0ULL ||
        (green_mask & blue_mask) != 0ULL) return 0;
    return 1;
}

uint64_t arkm_fb_pack_channel(uint8_t component,
                                     uint8_t size, uint8_t position) {
    if (size == 0U || size > 32U || (uint32_t)position + size > 64U)
        return 0ULL;
    uint64_t maximum = (1ULL << size) - 1ULL;
    uint64_t scaled = ((uint64_t)component * maximum + 127ULL) / 255ULL;
    return scaled << position;
}

void arkm_fb_write_pixel(uint32_t x, uint32_t y, uint32_t rgb) {
    if (!framebuffer || !arkm_fb_format.valid ||
        x >= screen_width || y >= screen_height ||
        arkm_fb_format.bytes_per_pixel == 0U ||
        arkm_fb_format.bytes_per_pixel > 8U || screen_pitch == 0U) return;

    uint64_t bytes_per_pixel = arkm_fb_format.bytes_per_pixel;
    uint64_t pixel_x_offset = (uint64_t)x * bytes_per_pixel;
    if (pixel_x_offset > screen_pitch ||
        bytes_per_pixel > (uint64_t)screen_pitch - pixel_x_offset) return;

    uint64_t byte_offset = (uint64_t)y * (uint64_t)screen_pitch + pixel_x_offset;
    uint64_t total_bytes = (uint64_t)screen_pitch * (uint64_t)screen_height;
    if (byte_offset > total_bytes || bytes_per_pixel > total_bytes - byte_offset)
        return;

    uint8_t red = (uint8_t)(rgb >> 16);
    uint8_t green = (uint8_t)(rgb >> 8);
    uint8_t blue = (uint8_t)rgb;
    uint64_t packed =
        arkm_fb_pack_channel(red, arkm_fb_format.red_size,
                             arkm_fb_format.red_position) |
        arkm_fb_pack_channel(green, arkm_fb_format.green_size,
                             arkm_fb_format.green_position) |
        arkm_fb_pack_channel(blue, arkm_fb_format.blue_size,
                             arkm_fb_format.blue_position);

    volatile uint8_t *dst = (volatile uint8_t *)(uintptr_t)framebuffer + byte_offset;
    for (uint32_t i = 0U; i < arkm_fb_format.bytes_per_pixel; ++i)
        dst[i] = (uint8_t)(packed >> (i * 8U));
}

void arkm_fb_blit_backbuffer_rect(uint32_t x0, uint32_t y0,
                                         uint32_t x1, uint32_t y1,
                                         uint32_t source_stride) {
    if (!framebuffer || !arkm_fb_format.valid || source_stride == 0U) return;
    if (x0 > screen_width) x0 = screen_width;
    if (x1 > screen_width) x1 = screen_width;
    if (y0 > screen_height) y0 = screen_height;
    if (y1 > screen_height) y1 = screen_height;
    if (x0 >= x1 || y0 >= y1 || x1 > source_stride ||
        x1 > WINDOW_BUFFER_STRIDE || y1 > WINDOW_BUFFER_HEIGHT) return;

    /* Preserve the efficient original path for the common 32-bit 0x00RRGGBB
     * physical format, while still respecting the detected byte pitch. */
    if (arkm_fb_format.bits_per_pixel == 32U &&
        arkm_fb_format.bytes_per_pixel == 4U &&
        arkm_fb_format.red_position == 16U && arkm_fb_format.red_size == 8U &&
        arkm_fb_format.green_position == 8U && arkm_fb_format.green_size == 8U &&
        arkm_fb_format.blue_position == 0U && arkm_fb_format.blue_size == 8U &&
        (screen_pitch & 3U) == 0U &&
        (((uintptr_t)framebuffer & 3ULL) == 0ULL)) {
        for (uint32_t y = y0; y < y1; ++y) {
            const uint32_t *src = &back_buffer[(size_t)y * source_stride + x0];
            volatile uint32_t *dst = (volatile uint32_t *)
                ((volatile uint8_t *)(uintptr_t)framebuffer +
                 (uint64_t)y * screen_pitch + (uint64_t)x0 * 4ULL);
            for (uint32_t x = x0; x < x1; ++x) *dst++ = *src++;
        }
        return;
    }

    for (uint32_t y = y0; y < y1; ++y) {
        const uint32_t *src = &back_buffer[(size_t)y * source_stride + x0];
        for (uint32_t x = x0; x < x1; ++x)
            arkm_fb_write_pixel(x, y, *src++);
    }
}

void draw_char(uint32_t x, uint32_t y, char c, uint8_t r, uint8_t g, uint8_t b) {
    if (c < 32 || c > 126) return;
    if (!compositor_enabled) {
        const uint8_t* glyph = font8x8[(uint8_t)c - 32U];
        uint32_t color = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        for (uint32_t cy = 0; cy < 8U; cy++) {
            uint8_t bits = glyph[cy];
            if (!bits) continue;
            uint32_t py = y + cy * 2U;
            for (uint32_t cx = 0; cx < 8U; cx++) {
                if ((bits & (uint8_t)(1U << (7U - cx))) == 0U) continue;
                uint32_t px = x + cx * 2U;
                for (uint32_t dy = 0; dy < 2U; dy++) {
                    uint32_t yy = py + dy;
                    if (yy >= screen_height) continue;
                    if (px < screen_width) arkm_fb_write_pixel(px, yy, color);
                    if (px + 1U < screen_width)
                        arkm_fb_write_pixel(px + 1U, yy, color);
                }
            }
        }
    } else if (active_window_id >= 0 && active_window_id < num_windows) {
        window_t* win = &windows[active_window_id];
        int64_t lx = (int64_t)x - win->x;
        int64_t ly = (int64_t)y - win->y;
        if (lx < -2147483647LL || lx > 2147483647LL || ly < -2147483647LL || ly > 2147483647LL) return;
        window_draw_char(active_window_id, (int)lx, (int)ly, c, r, g, b);
    }
}

void arkm_panic_draw_char_unlocked(uint32_t x, uint32_t y,
                                           char c, uint32_t rgb) {
    if (c < 32 || c > 126) return;
    if (!framebuffer || !arkm_fb_format.valid) return;
    const uint8_t *glyph = font8x8[(uint8_t)c - 32U];
    for (uint32_t gy = 0U; gy < 8U; ++gy) {
        uint8_t bits = glyph[gy];
        for (uint32_t gx = 0U; gx < 8U; ++gx) {
            if ((bits & (uint8_t)(1U << (7U - gx))) == 0U) continue;
            uint32_t px = x + gx * 2U;
            uint32_t py = y + gy * 2U;
            if (px < screen_width && py < screen_height)
                arkm_fb_write_pixel(px, py, rgb);
            if (px + 1U < screen_width && py < screen_height)
                arkm_fb_write_pixel(px + 1U, py, rgb);
            if (px < screen_width && py + 1U < screen_height)
                arkm_fb_write_pixel(px, py + 1U, rgb);
            if (px + 1U < screen_width && py + 1U < screen_height)
                arkm_fb_write_pixel(px + 1U, py + 1U, rgb);
        }
    }
}
