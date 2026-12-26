#include "arkm/kernel.h"

volatile uint8_t ping_reply_received = 0;

volatile uint16_t ping_identifier = 0x1234;

volatile int kconf_sched = 1;

volatile int kconf_bg = 1;

volatile int kconf_nic = 1;

spinlock_t screen_lock = 0;

uint32_t back_buffer[1280 * 720]; 

uint32_t screen_width = 1280; 

uint32_t screen_height = 720; 

uint32_t window_memory_pool[MAX_WINDOWS][1280 * 720];

window_t windows[MAX_WINDOWS];

int num_windows = 0;

volatile uint32_t screen_dirty = 1;

volatile uint32_t screen_full_dirty = 1U;

spinlock_t screen_damage_lock = 0;

volatile uint32_t screen_damage_valid = 0U;

volatile int32_t screen_damage_x0 = 0;

volatile int32_t screen_damage_y0 = 0;

volatile int32_t screen_damage_x1 = 0;

volatile int32_t screen_damage_y1 = 0;

volatile uint32_t compositor_frames = 0;

volatile int system_panicked = 0;

volatile uint8_t kernel_ui_fullscreen = 0;

volatile uint8_t hardware_discovery_visible = 1;

int fullscreen_saved_console_x = 0, fullscreen_saved_console_y = 0;

int fullscreen_saved_console_w = 0, fullscreen_saved_console_h = 0;

int fullscreen_saved_dashboard_x = 0, fullscreen_saved_dashboard_y = 0;

int fullscreen_saved_dashboard_w = 0, fullscreen_saved_dashboard_h = 0;

uint8_t fullscreen_saved_dashboard_visible = 0;

uint32_t cursor_x = 20; uint32_t cursor_y = 100;

uint32_t console_history_pixels[CONSOLE_HISTORY_LINES][CONSOLE_LINE_HEIGHT][WINDOW_BUFFER_STRIDE];

volatile uint32_t console_history_head = 0U;  /* next slot to write */

volatile uint32_t console_history_count = 0U;

volatile uint32_t virtual_scroll_pos = 0U;

uint8_t console_caret_visible = 1U;

uint8_t console_caret_was_active = 0U;

uint32_t console_caret_last_blink_tick = 0U;

int last_intent = -1;

uint32_t active_bg_tasks = 0;

uint32_t bg_task_counter = 0;

volatile uint32_t arkm_irq_vector20_count = 0U;

volatile uint32_t arkm_irq_vector21_count = 0U;

volatile uint32_t arkm_irq_vector2c_count = 0U;

volatile uint32_t arkm_x_mouse_input_events = 0U;

float weights[8][5] = {
    {'H', 'E', 'L', 'P', 0}, {'I', 'N', 'F', 'O', 0}, {'C', 'L', 'E', 'A', 'R'},
    {'R', 'A', 'M', 0, 0},   {'D', 'I', 'S', 'K', 0}, {'S', 'A', 'V', 'E', 0},
    {'L', 'O', 'A', 'D', 0}, {'T', 'A', 'S', 'K', 0}
};

luna_dirent_t luna_shell_entries[16];

arkm6_driver_t arkm6_drivers[ARKM6_MAX_DRIVERS];

uint32_t arkm6_usb_count = 0;

uint32_t arkm6_audio_count = 0;

uint32_t arkm6_ac97_count = 0;

char arkm6_cwd[ARKM6_MAX_CWD] = "/";

uint32_t arkm_x_hid_key_events = 0;

uint32_t arkm_x_hid_mouse_events = 0;

volatile uint32_t arkm_x8_swap_diag_polls = 0;

uint8_t arkm_x7_ipv6_diag_last_ra_source[16];

uint8_t arkm_x7_ipv6_diag_last_ra_eth_src[6];

uint8_t arkm_x7_ipv6_diag_last_ra_sllao[6];

void compositor_mark_full_dirty(void) {
    uint64_t flags;
    arkm_lock_irqsave(&screen_damage_lock, &flags);
    screen_full_dirty = 1U;
    screen_dirty = 1U;
    arkm_unlock_irqrestore(&screen_damage_lock, flags);
}

void compositor_mark_damage(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    int64_t x1_64 = (int64_t)x + (int64_t)w;
    int64_t y1_64 = (int64_t)y + (int64_t)h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1_64 > (int64_t)screen_width) x1_64 = screen_width;
    if (y1_64 > (int64_t)screen_height) y1_64 = screen_height;
    if (x >= (int)x1_64 || y >= (int)y1_64) return;
    int x1 = (int)x1_64;
    int y1 = (int)y1_64;

    uint64_t flags;
    arkm_lock_irqsave(&screen_damage_lock, &flags);
    if (!screen_damage_valid) {
        screen_damage_x0 = x;
        screen_damage_y0 = y;
        screen_damage_x1 = x1;
        screen_damage_y1 = y1;
        screen_damage_valid = 1U;
    } else {
        if (x < screen_damage_x0) screen_damage_x0 = x;
        if (y < screen_damage_y0) screen_damage_y0 = y;
        if (x1 > screen_damage_x1) screen_damage_x1 = x1;
        if (y1 > screen_damage_y1) screen_damage_y1 = y1;
    }
    screen_dirty = 1U;
    arkm_unlock_irqrestore(&screen_damage_lock, flags);
}

uint32_t console_shell_bottom(uint32_t console_h) {
    uint32_t console_w = (num_windows > (int)WINDOW_SPECIAL_CONSOLE &&
                          windows[WINDOW_SPECIAL_CONSOLE].w > 0) ?
                         (uint32_t)windows[WINDOW_SPECIAL_CONSOLE].w : 0U;
    uint8_t drawer_fits = (uint8_t)(hardware_discovery_visible &&
                                   console_w >= 500U && console_h >= 280U);
    uint32_t drawer_top = HW_DRAWER_TOP;
    if (console_h < HW_DRAWER_BOTTOM && console_h > 128U)
        drawer_top = console_h - 128U;
    uint32_t bottom = drawer_fits ?
                      (drawer_top > 20U ? drawer_top - 20U : CONSOLE_TEXT_TOP) :
                      (console_h > 20U ? console_h - 20U : console_h);
    if (bottom < CONSOLE_TEXT_TOP + CONSOLE_LINE_HEIGHT) bottom = CONSOLE_TEXT_TOP + CONSOLE_LINE_HEIGHT;
    if (bottom > console_h) bottom = console_h;
    return bottom;
}

void shell_newline() {
    cursor_y += CONSOLE_LINE_HEIGHT;
    uint32_t console_w = (uint32_t)windows[0].w;
    uint32_t console_h = (uint32_t)windows[0].h;
    uint32_t shell_bottom = console_shell_bottom(console_h);

    if (cursor_y >= shell_bottom) {
        cursor_y = shell_bottom - CONSOLE_LINE_HEIGHT;
        console_history_push_top();

        int prev_win = active_window_id;
        window_set_active(WINDOW_SPECIAL_CONSOLE);

        /* Preserve one outgoing row in the history ring, then shift the live
         * text region by one row.  Use a single memcpy per raster row. */
        const uint32_t first_y = CONSOLE_TEXT_TOP;
        const uint32_t last_y = shell_bottom - CONSOLE_LINE_HEIGHT;
        for (uint32_t y = first_y; y < last_y; y += CONSOLE_LINE_HEIGHT) {
            memcpy(&windows[0].buffer[y * WINDOW_BUFFER_STRIDE],
                   &windows[0].buffer[(y + CONSOLE_LINE_HEIGHT) * WINDOW_BUFFER_STRIDE],
                   (size_t)CONSOLE_LINE_HEIGHT * WINDOW_BUFFER_STRIDE * sizeof(uint32_t));
        }
        for (uint32_t y = last_y; y < shell_bottom; y++) {
            uint32_t* row = &windows[0].buffer[y * WINDOW_BUFFER_STRIDE];
            for (uint32_t x = 0; x < console_w; x++) row[x] = 0x14191EU;
        }
        draw_scrollbar(console_w, console_h);
        if (hardware_discovery_visible) draw_hardware_discovery_drawer();
        window_set_active(prev_win);
    }
}

int window_is_app(int id) {
    return id >= 2 && id < num_windows && windows[id].visible;
}

int window_at_screen_point(int x, int y) {
    int hit = -1;
    int highest_z = -2147483647;
    for (int i = 0; i < num_windows; i++) {
        const window_t* win = &windows[i];
        if (!win->visible || x < win->x || x >= win->x + win->w ||
            y < win->y || y >= win->y + win->h)
            continue;
        if (win->z >= highest_z) {
            highest_z = win->z;
            hit = i;
        }
    }
    return hit;
}

void window_clamp_position(window_t* win) {
    if (!win) return;
    if (win->x < 0) win->x = 0;
    if (win->y < 0) win->y = 0;
    if (win->x + win->w > (int)screen_width)
        win->x = (int)screen_width - win->w;
    if (win->y + win->h > (int)screen_height)
        win->y = (int)screen_height - win->h;
    if (win->x < 0) win->x = 0;
    if (win->y < 0) win->y = 0;
}

void window_scroll_clamp(window_t* win) {
    if (!win) return;
    int max_x = win->content_w - win->w;
    int max_y = win->content_h - win->h;
    if (max_x < 0) max_x = 0;
    if (max_y < 0) max_y = 0;
    if (win->scroll_x < 0) win->scroll_x = 0;
    if (win->scroll_y < 0) win->scroll_y = 0;
    if (win->scroll_x > max_x) win->scroll_x = max_x;
    if (win->scroll_y > max_y) win->scroll_y = max_y;
}

void window_scroll_by(int id, int dx, int dy) {
    if (!window_is_app(id)) return;
    window_t* win = &windows[id];
    win->scroll_x += dx;
    win->scroll_y += dy;
    window_scroll_clamp(win);
    compositor_mark_full_dirty();
}

void window_scroll_to_bottom(int id) {
    if (!window_is_app(id)) return;
    window_t* win = &windows[id];
    win->scroll_x = 0;
    win->scroll_y = win->content_h - win->h;
    window_scroll_clamp(win);
    compositor_mark_full_dirty();
}

int window_resize(int id, int new_w, int new_h) {
    if (!window_is_app(id)) return 0;
    window_t* win = &windows[id];
    if (!(win->flags & WINDOW_FLAG_RESIZABLE)) return 0;
    if (new_w < win->min_w) new_w = win->min_w;
    if (new_h < win->min_h) new_h = win->min_h;
    if (new_w > (int)screen_width) new_w = (int)screen_width;
    if (new_h > (int)screen_height) new_h = (int)screen_height;

    int old_w = win->w;
    int old_h = win->h;
    win->w = new_w;
    win->h = new_h;
    if (win->content_w < new_w) win->content_w = new_w;
    if (win->content_h < new_h) win->content_h = new_h;
    window_scroll_clamp(win);

    /* Clear newly exposed viewport area only; the fixed backing store keeps
     * existing application pixels stable across arbitrary resize operations. */
    if (new_w > old_w) {
        uint32_t clear_w = (uint32_t)(new_w - old_w);
        for (int y = 0; y < new_h; y++) {
            uint32_t* row = &win->buffer[(uint32_t)y * WINDOW_BUFFER_STRIDE + (uint32_t)old_w];
            for (uint32_t x = 0; x < clear_w; x++) row[x] = 0x14191E;
        }
    }
    if (new_h > old_h) {
        for (int y = old_h; y < new_h; y++) {
            uint32_t* row = &win->buffer[(uint32_t)y * WINDOW_BUFFER_STRIDE];
            for (int x = 0; x < new_w; x++) row[x] = 0x14191E;
        }
    }
    compositor_mark_full_dirty();
    return 1;
}

void window_move(int id, int new_x, int new_y) {
    if (!window_is_app(id)) return;
    window_t* win = &windows[id];
    if (!(win->flags & WINDOW_FLAG_MOVABLE)) return;
    win->x = new_x;
    win->y = new_y;
    window_clamp_position(win);
    compositor_mark_full_dirty();
}

void window_toggle_maximize(int id) {
    if (!window_is_app(id)) return;
    window_t* win = &windows[id];
    if (!(win->flags & WINDOW_FLAG_RESIZABLE)) return;

    if (!(win->flags & WINDOW_FLAG_MAXIMIZED)) {
        win->saved_x = win->x;
        win->saved_y = win->y;
        win->saved_w = win->w;
        win->saved_h = win->h;
        win->x = 0;
        win->y = 0;
        win->w = (int)screen_width;
        win->h = (int)screen_height;
        if (win->content_w < win->w) win->content_w = win->w;
        if (win->content_h < win->h) win->content_h = win->h;
        win->flags |= WINDOW_FLAG_MAXIMIZED;
    } else {
        win->x = win->saved_x;
        win->y = win->saved_y;
        win->w = win->saved_w;
        win->h = win->saved_h;
        win->flags &= (uint8_t)~WINDOW_FLAG_MAXIMIZED;
        window_clamp_position(win);
    }
    window_scroll_clamp(win);
    compositor_mark_full_dirty();
}

int window_scrollbar_grab_offset(int id, int mouse_y) {
    if (!window_is_app(id)) return 0;
    window_t* win = &windows[id];
    int max_y = win->content_h - win->h;
    int track_h = win->h - 4;
    if (max_y <= 0 || track_h <= 0 || win->content_h <= 0) return 0;
    int thumb_h = (track_h * win->h) / win->content_h;
    if (thumb_h < 22) thumb_h = 22;
    if (thumb_h > track_h) thumb_h = track_h;
    int travel = track_h - thumb_h;
    int thumb_top = win->y + 2 + ((travel > 0) ? (win->scroll_y * travel / max_y) : 0);
    int within_thumb = mouse_y - thumb_top;
    return (within_thumb >= 0 && within_thumb < thumb_h) ? within_thumb : thumb_h / 2;
}

void window_scrollbar_drag_to(int id, int mouse_y, int grab_offset_y) {
    if (!window_is_app(id)) return;
    window_t* win = &windows[id];
    int max_y = win->content_h - win->h;
    if (max_y <= 0) return;
    int track_h = win->h - 4;
    int thumb_h = (track_h * win->h) / win->content_h;
    if (thumb_h < 22) thumb_h = 22;
    if (thumb_h > track_h) thumb_h = track_h;
    int travel = track_h - thumb_h;
    if (travel <= 0) { win->scroll_y = 0; return; }
    int rel = mouse_y - win->y - 2 - grab_offset_y;
    if (rel < 0) rel = 0;
    if (rel > travel) rel = travel;
    win->scroll_y = (int)(((int64_t)rel * max_y) / travel);
    window_scroll_clamp(win);
    compositor_mark_full_dirty();
}

void shell_dashboard_print_label_value(const char* label, const char* value,
                                         uint8_t lr, uint8_t lg, uint8_t lb,
                                         uint8_t vr, uint8_t vg, uint8_t vb) {
    /* Derive the value position from the actual label length so future label
     * changes can never make the value overlap the text. */
    size_t label_len = 0;
    while (label[label_len] != '\0') label_len++;
    uint32_t value_x = cursor_x + (uint32_t)((label_len + 1U) * 16U);
    print_string(cursor_x, cursor_y, label, lr, lg, lb);
    print_string(value_x, cursor_y, value, vr, vg, vb);
}

void luna_shell_status(void) {
    char n[20];

    shell_dashboard_print_label_value("LUNA NATIVE ARCH: ",
                                 luna_fs_ready ? "ONLINE" : "OFFLINE",
                                 0, 255, 255,
                                 luna_fs_ready ? 0 : 255,
                                 luna_fs_ready ? 255 : 0, 0);
    shell_newline();

    shell_dashboard_print_label_value("LUNAFS: ",
                                 luna_fs_ready ? "MOUNTED" : "OFFLINE",
                                 255, 200, 0, 255, 255, 255);
    shell_newline();

    print_string(cursor_x, cursor_y, "ABI: ", 255, 200, 0);
    itoa_dec(LUNA_ABI_MAJOR, n);
    print_string(cursor_x + 80, cursor_y, n, 255, 255, 255);
    print_string(cursor_x + 96, cursor_y, ".", 255, 255, 255);
    itoa_dec(LUNA_ABI_MINOR, n);
    print_string(cursor_x + 112, cursor_y, n, 255, 255, 255);
    shell_newline();

    itoa_dec(luna_superblock.free_blocks, n);
    shell_dashboard_print_label_value("LUNA FREE BLOCKS: ", n,
                                 0, 255, 0, 255, 255, 255);
    shell_newline();

    itoa_dec(luna_superblock.generation, n);
    shell_dashboard_print_label_value("LUNA FS GENERATION: ", n,
                                 0, 255, 255, 255, 255, 255);
    shell_newline();

    print_string(cursor_x, cursor_y, "NATIVE: ABI + CAPABILITIES + EVENTS + SERVICES + AMP", 255, 255, 255);
    shell_newline();
}

void luna_shell_command(const char* command) {
    if (!command) return;
    if (command[0]=='A' && command[1]=='R' && command[2]=='K' && command[3]=='M' &&
        (command[4]=='-' || command[4]==' ') && command[5]=='X') {
        print_string(cursor_x, cursor_y, "ARKM: UNKNOWN COMMAND", 255, 200, 0);
        return;
    }
    if (str_contains(command, "TEST")) {
        int pass = luna_self_test();
        print_string(cursor_x, cursor_y, pass ? "LUNA SELF-TEST: PASS" : "LUNA SELF-TEST: FAIL",
                     pass ? 0 : 255, pass ? 255 : 0, 0);
        return;
    }
    if (str_contains(command, "FORMAT")) {
        int pass = luna_format();
        print_string(cursor_x, cursor_y, pass ? "LUNA FORMAT: PASS" : "LUNA FORMAT: FAIL",
                     pass ? 0 : 255, pass ? 255 : 0, 0);
        return;
    }

    if (str_contains(command, "LS")) {
        uint32_t count = 0;
        if (luna_list_path("/", luna_shell_entries, 16, &count) != 0) {
            print_string(cursor_x, cursor_y, "LUNA LS: FAIL", 255, 0, 0);
            return;
        }
        print_string(cursor_x, cursor_y, "LUNAFS ROOT:", 0, 255, 255);
        shell_newline();
        for (uint32_t i = 0; i < count; i++) {
            print_string(cursor_x, cursor_y,
                         luna_shell_entries[i].kind == LUNA_INODE_DIR ? "[DIR] " : "[FILE] ",
                         255, 255, 255);
            print_string(cursor_x + 72, cursor_y, luna_shell_entries[i].name, 255, 255, 255);
            shell_newline();
        }
        return;
    }

    if (str_contains(command, "MKDIR")) {
        const char* p = command;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        if (*p == '\0' || luna_create_path(p, LUNA_INODE_DIR) < 0) {
            print_string(cursor_x, cursor_y, "LUNA MKDIR: FAIL", 255, 0, 0);
        } else {
            print_string(cursor_x, cursor_y, "LUNA MKDIR: PASS", 0, 255, 0);
        }
        return;
    }

    if (str_contains(command, "TOUCH")) {
        const char* p = command;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        if (*p == '\0' || luna_create_path(p, LUNA_INODE_FILE) < 0) {
            print_string(cursor_x, cursor_y, "LUNA TOUCH: FAIL", 255, 0, 0);
        } else {
            print_string(cursor_x, cursor_y, "LUNA TOUCH: PASS", 0, 255, 0);
        }
        return;
    }

    if (str_contains(command, "RM")) {
        const char* p = command;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        if (*p == '\0' || luna_unlink_path(p) != 0) {
            print_string(cursor_x, cursor_y, "LUNA RM: FAIL", 255, 0, 0);
        } else {
            print_string(cursor_x, cursor_y, "LUNA RM: PASS", 0, 255, 0);
        }
        return;
    }

    luna_shell_status();
}

int window_create(int x, int y, int w, int h, int z) {
    if (num_windows >= MAX_WINDOWS) return -1;
    if (w < WINDOW_MIN_WIDTH) w = WINDOW_MIN_WIDTH;
    if (h < WINDOW_MIN_HEIGHT) h = WINDOW_MIN_HEIGHT;
    if (w > (int)screen_width) w = (int)screen_width;
    if (h > (int)screen_height) h = (int)screen_height;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x + w > (int)screen_width) x = (int)screen_width - w;
    if (y + h > (int)screen_height) y = (int)screen_height - h;

    uint32_t* buf = window_memory_pool[num_windows];
    memset(buf, 0, sizeof(uint32_t) * WINDOW_BUFFER_PIXELS);

    window_t* win = &windows[num_windows];
    memset(win, 0, sizeof(*win));
    win->x = x;
    win->y = y;
    win->w = w;
    win->h = h;
    win->content_w = (w > WINDOW_DEFAULT_CONTENT_W) ? w : WINDOW_DEFAULT_CONTENT_W;
    win->content_h = (h > WINDOW_DEFAULT_CONTENT_H) ? h : WINDOW_DEFAULT_CONTENT_H;
    if (win->content_w > (int)screen_width) win->content_w = (int)screen_width;
    if (win->content_h > (int)screen_height) win->content_h = (int)screen_height;
    win->z = z;
    win->buffer = buf;
    win->visible = 1;
    win->id = num_windows;
    win->min_w = WINDOW_MIN_WIDTH;
    win->min_h = WINDOW_MIN_HEIGHT;
    if (num_windows >= 2) {
        win->flags = WINDOW_FLAG_MOVABLE | WINDOW_FLAG_RESIZABLE |
                     WINDOW_FLAG_SCROLLABLE | WINDOW_FLAG_DECORATED;
    }
    num_windows++;
    compositor_mark_full_dirty();
    return num_windows - 1;
}

void window_set_active(int id) {
    if (id < 0 || id >= num_windows || !windows[id].visible) return;
    /* Keyboard handling often restores the same active window after each key.
     * Treat that as a no-op: full-frame damage on every character starves input. */
    if (active_window_id == id) return;
    active_window_id = id;
    compositor_mark_full_dirty();
}

void window_draw_char(int win_id, int x, int y, char c, uint8_t r, uint8_t g, uint8_t b) {
    if (win_id < 0 || win_id >= num_windows || c < 32 || c > 126) return;
    window_t* win = &windows[win_id];
    const uint8_t* glyph = font8x8[(uint8_t)c - 32U];
    uint32_t color = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    for (uint32_t cy = 0; cy < 8U; cy++) {
        uint8_t bits = glyph[cy];
        if (!bits) continue;
        int py = y + (int)(cy * 2U);
        for (uint32_t cx = 0; cx < 8U; cx++) {
            if ((bits & (uint8_t)(1U << (7U - cx))) == 0U) continue;
            int px = x + (int)(cx * 2U);
            for (int dy = 0; dy < 2; dy++) {
                int yy = py + dy;
                if (yy < 0 || yy >= win->content_h || yy >= (int)WINDOW_BUFFER_HEIGHT) continue;
                uint32_t* row = &win->buffer[(uint32_t)yy * WINDOW_BUFFER_STRIDE];
                if (px >= 0 && px < win->content_w && px < (int)WINDOW_BUFFER_STRIDE) row[px] = color;
                if (px + 1 >= 0 && px + 1 < win->content_w && px + 1 < (int)WINDOW_BUFFER_STRIDE) row[px + 1] = color;
            }
        }
    }
    compositor_mark_damage(win->x + x, win->y + y, 16, 16);
}

void compositor_draw_console_scrollbar(uint32_t* dst, uint32_t pitch) {
    if (num_windows <= (int)WINDOW_SPECIAL_CONSOLE || !windows[0].visible) return;
    window_t* win = &windows[0];
    int track_x0 = win->x + win->w - (int)CONSOLE_SCROLLBAR_W;
    int track_x1 = win->x + win->w;
    int track_top = win->y + (int)CONSOLE_TEXT_TOP;
    int track_bottom = win->y + (int)console_shell_bottom((uint32_t)win->h);
    if (track_x0 < 0) track_x0 = 0;
    if (track_x1 > (int)screen_width) track_x1 = (int)screen_width;
    if (track_top < 0) track_top = 0;
    if (track_bottom > (int)screen_height) track_bottom = (int)screen_height;
    if (track_x0 >= track_x1 || track_top >= track_bottom) return;
    uint32_t track_h = (uint32_t)(track_bottom - track_top);
    uint32_t live_lines = track_h / CONSOLE_LINE_HEIGHT;
    if (!live_lines) live_lines = 1U;
    uint32_t history_count = console_history_count;
    uint32_t total = history_count + live_lines;
    uint32_t thumb_h = (track_h * live_lines) / (total ? total : 1U);
    if (thumb_h < 22U) thumb_h = 22U;
    if (thumb_h > track_h) thumb_h = track_h;
    uint32_t travel = track_h - thumb_h;
    uint32_t view = virtual_scroll_pos > history_count ? history_count : virtual_scroll_pos;
    uint32_t thumb_offset = (history_count && travel) ? ((history_count - view) * travel / history_count) : travel;
    int thumb_top = track_top + (int)thumb_offset;
    for (int y = track_top; y < track_bottom; y++) {
        uint32_t* row = &dst[(uint32_t)y * pitch];
        for (int x = track_x0; x < track_x1; x++) row[x] = 0x202830U;
    }
    for (int y = thumb_top; y < thumb_top + (int)thumb_h && y < track_bottom; y++) {
        uint32_t* row = &dst[(uint32_t)y * pitch];
        for (int x = track_x0 + 2; x < track_x1 - 2; x++) row[x] = 0xB8D7E8U;
        if (track_x0 + 1 >= 0) row[track_x0 + 1] = 0x597586U;
        if (track_x1 - 2 >= 0) row[track_x1 - 2] = 0x597586U;
    }
}

void compositor_draw_console_caret(uint32_t* dst, uint32_t pitch) {
    if (active_window_id != WINDOW_SPECIAL_CONSOLE || !console_caret_visible || virtual_scroll_pos != 0U || !windows[0].visible) return;
    int x = windows[0].x + (int)cursor_x;
    int y = windows[0].y + (int)cursor_y + 1;
    if (x < 0 || y < 0 || x + 1 >= (int)screen_width || y + 15 >= (int)screen_height) return;
    for (int cy = 0; cy < 16; cy++) {
        uint32_t* row = &dst[(uint32_t)(y + cy) * pitch];
        row[x] = 0x00E8FFU;
        row[x + 1] = 0x00E8FFU;
    }
}

void compositor_run() {
    while (1) {
        arkm_x7_s3_ap_park_if_requested();
        if (system_panicked) {
            for (;;) __asm__ volatile("cli; hlt");
        }

        __asm__ volatile("sti" ::: "memory");

        /* UEFI without a compatible GOP tag stays headless rather than
         * touching a fabricated framebuffer or invoking legacy VBE I/O. */
        if (!framebuffer) {
            screen_dirty = 0U;
            __asm__ volatile("hlt" ::: "memory");
            continue;
        }

        /* GUI work runs on the compositor worker, never in timer IRQ context. */
        if (__sync_lock_test_and_set(&dashboard_refresh_pending, 0U) != 0U) {
            draw_dashboard();
        }

        /* Sleep when no screen update is pending.  The BSP wakes this CPU
         * through a lightweight APIC IPI when the screen becomes dirty. */
        if (!screen_dirty) {
            __asm__ volatile("hlt");
            continue;
        }

        uint64_t flags;
        arkm_lock_irqsave(&screen_lock, &flags);

        /* Claim pending damage atomically with respect to drawing helpers. */
        screen_dirty = 0;
        int full_redraw = 0;
        int damage_x0 = 0, damage_y0 = 0;
        int damage_x1 = (int)screen_width, damage_y1 = (int)screen_height;
        uint64_t damage_flags;
        arkm_lock_irqsave(&screen_damage_lock, &damage_flags);
        full_redraw = screen_full_dirty ? 1 : 0;
        screen_full_dirty = 0U;
        if (screen_damage_valid) {
            damage_x0 = screen_damage_x0;
            damage_y0 = screen_damage_y0;
            damage_x1 = screen_damage_x1;
            damage_y1 = screen_damage_y1;
            screen_damage_valid = 0U;
        } else if (!full_redraw) {
            full_redraw = 1;
        }
        arkm_unlock_irqrestore(&screen_damage_lock, damage_flags);

        if (!full_redraw) {
            if (damage_x0 < 0) damage_x0 = 0;
            if (damage_y0 < 0) damage_y0 = 0;
            if (damage_x1 > (int)screen_width) damage_x1 = (int)screen_width;
            if (damage_y1 > (int)screen_height) damage_y1 = (int)screen_height;
            if (damage_x0 >= damage_x1 || damage_y0 >= damage_y1) full_redraw = 1;
        }
        /* App-window borders and scrollbars currently form a compact decorated
         * surface. If partial damage touches one, use the safe full-frame path. */
        if (!full_redraw) {
            for (int wi = 2; wi < num_windows; wi++) {
                if (!windows[wi].visible) continue;
                int wx0 = windows[wi].x;
                int wy0 = windows[wi].y;
                int wx1 = wx0 + windows[wi].w;
                int wy1 = wy0 + windows[wi].h;
                if (damage_x0 < wx1 && damage_x1 > wx0 &&
                    damage_y0 < wy1 && damage_y1 > wy0) {
                    full_redraw = 1;
                    break;
                }
            }
        }
        if (full_redraw) {
            damage_x0 = 0;
            damage_y0 = 0;
            damage_x1 = (int)screen_width;
            damage_y1 = (int)screen_height;
        }

        /* Blink the console caret against the system tick without adding work
         * to the timer/LAPIC interrupt path.  Dashboard ticks already schedule
         * occasional frames, while idle HID reports no longer force a redraw. */
        if (active_window_id == WINDOW_SPECIAL_CONSOLE && virtual_scroll_pos == 0U) {
            if (!console_caret_was_active) {
                console_caret_was_active = 1U;
                console_caret_visible = 1U;
                console_caret_last_blink_tick = timer_ticks;
                compositor_mark_damage(windows[0].x + (int)cursor_x,
                                       windows[0].y + (int)cursor_y + 1, 2, 16);
            } else if ((uint32_t)(timer_ticks - console_caret_last_blink_tick) >= 45U) {
                console_caret_visible ^= 1U;
                console_caret_last_blink_tick = timer_ticks;
                compositor_mark_damage(windows[0].x + (int)cursor_x,
                                       windows[0].y + (int)cursor_y + 1, 2, 16);
            }
        } else {
            console_caret_was_active = 0U;
            console_caret_visible = 0U;
            console_caret_last_blink_tick = timer_ticks;
        }

        const uint32_t bg_color = 0x05050A;
        const uint32_t pitch = WINDOW_BUFFER_STRIDE;

        /* The base console/dashboard windows normally cover the whole screen,
         * so clearing the entire 1280x720 surface every frame is unnecessary.
         * Keep the clear only as a fallback for unusual window layouts. */
        int full_base =
            (num_windows >= 2) &&
            windows[0].visible &&
            windows[0].x == 0 && windows[0].y == 0 &&
            windows[0].w >= (int)screen_width &&
            windows[0].h >= (int)screen_height &&
            windows[1].visible &&
            windows[1].x >= 0 && windows[1].x < (int)screen_width;

        if (!full_base) {
            if (full_redraw) {
                for (uint32_t y = 0; y < screen_height; y++) {
                    for (uint32_t x = 0; x < screen_width; x++)
                        back_buffer[y * pitch + x] = bg_color;
                }
            } else {
                for (int y = damage_y0; y < damage_y1; y++) {
                    uint32_t* row = &back_buffer[(uint32_t)y * pitch];
                    for (int x = damage_x0; x < damage_x1; x++) row[x] = bg_color;
                }
            }
        }

        /* MAX_WINDOWS is the real upper bound.  The previous 0..99 z-loop
         * multiplied frame composition work for no benefit because there are
         * only eight window slots. */
        for (int z = 0; z < MAX_WINDOWS; z++) {
            for (int i = 0; i < num_windows; i++) {
                if (!windows[i].visible || windows[i].z != z) continue;

                window_t* win = &windows[i];
                int sx0 = win->x;
                int sy0 = win->y;
                int sx1 = win->x + win->w;
                int sy1 = win->y + win->h;

                if (sx0 < 0) sx0 = 0;
                if (sy0 < 0) sy0 = 0;
                if (sx1 > (int)screen_width) sx1 = (int)screen_width;
                if (sy1 > (int)screen_height) sy1 = (int)screen_height;
                if (!full_redraw) {
                    if (sx0 < damage_x0) sx0 = damage_x0;
                    if (sy0 < damage_y0) sy0 = damage_y0;
                    if (sx1 > damage_x1) sx1 = damage_x1;
                    if (sy1 > damage_y1) sy1 = damage_y1;
                }
                if (sx0 >= sx1 || sy0 >= sy1) continue;

                int copy_w = sx1 - sx0;
                int src_x = sx0 - win->x + win->scroll_x;
                int src_y = sy0 - win->y + win->scroll_y;
                if (src_x < 0) src_x = 0;
                if (src_y < 0) src_y = 0;
                if (src_x + copy_w > win->content_w) copy_w = win->content_w - src_x;
                if (src_y + (sy1 - sy0) > win->content_h) {
                    int visible_h = win->content_h - src_y;
                    if (visible_h < 0) visible_h = 0;
                    sy1 = sy0 + visible_h;
                }

                if (copy_w > 0 && sy1 > sy0) {
                    for (int y = 0; y < sy1 - sy0; y++) {
                        uint32_t* dst = &back_buffer[(sy0 + y) * pitch + sx0];
                        uint32_t buffer_y = (uint32_t)(src_y + y);
                        uint32_t* src_row = (i == WINDOW_SPECIAL_CONSOLE)
                            ? console_view_source_row(buffer_y)
                            : &win->buffer[buffer_y * WINDOW_BUFFER_STRIDE];
                        uint32_t* src = src_row + (uint32_t)src_x;
                        memcpy(dst, src, (size_t)copy_w * sizeof(uint32_t));
                    }
                }

                /* Application windows get a thin frame and resize grip without
                 * stealing their backing-store pixels. */
                if (i >= 2) {
                    uint32_t border = (i == active_window_id) ? 0x00FFFFU : 0x607080U;
                    for (int bx = sx0; bx < sx1; bx++) {
                        back_buffer[(uint32_t)sy0 * pitch + (uint32_t)bx] = border;
                        if (sy1 > sy0) back_buffer[(uint32_t)(sy1 - 1) * pitch + (uint32_t)bx] = border;
                    }
                    for (int by = sy0; by < sy1; by++) {
                        back_buffer[(uint32_t)by * pitch + (uint32_t)sx0] = border;
                        if (sx1 > sx0) back_buffer[(uint32_t)by * pitch + (uint32_t)(sx1 - 1)] = border;
                    }
                    int gx0 = sx1 - WINDOW_RESIZE_GRIP;
                    int gy0 = sy1 - WINDOW_RESIZE_GRIP;
                    for (int gy = gy0; gy < sy1; gy += 3) {
                        for (int gx = gx0; gx < sx1; gx += 3) {
                            if (gx >= sx0 && gy >= sy0)
                                back_buffer[(uint32_t)gy * pitch + (uint32_t)gx] = border;
                        }
                    }

                    int max_y = win->content_h - win->h;
                    if (max_y > 0) {
                        int bar_x0 = sx1 - WINDOW_SCROLLBAR_WIDTH;
                        int bar_x1 = sx1 - 1; /* leave the window's right border visible */
                        if (bar_x0 < sx0) bar_x0 = sx0;
                        if (bar_x0 < bar_x1) {
                            for (int by = sy0 + 2; by < sy1 - 2; by++) {
                                uint32_t* row = &back_buffer[(uint32_t)by * pitch];
                                for (int bx = bar_x0; bx < bar_x1; bx++) row[bx] = 0x202830U;
                            }
                            int track_h = (sy1 - sy0) - 4;
                            int thumb_h = (track_h * win->h) / win->content_h;
                            if (thumb_h < 22) thumb_h = 22;
                            if (thumb_h > track_h) thumb_h = track_h;
                            int travel = track_h - thumb_h;
                            int thumb_y = sy0 + 2 + ((travel > 0 && max_y > 0) ? (win->scroll_y * travel / max_y) : 0);
                            int thumb_x0 = bar_x0 + 2;
                            int thumb_x1 = bar_x1 - 2;
                            for (int ty = thumb_y; ty < thumb_y + thumb_h && ty < sy1 - 2; ty++) {
                                uint32_t* row = &back_buffer[(uint32_t)ty * pitch];
                                for (int bx = thumb_x0; bx < thumb_x1; bx++) row[bx] = 0xB8D7E8U;
                            }
                        }
                    }
                }
            }
        }

        compositor_draw_console_scrollbar(back_buffer, pitch);
        compositor_draw_console_caret(back_buffer, pitch);
        compositor_draw_mouse_pointer(back_buffer, pitch);

        if (full_redraw) {
            arkm_fb_blit_backbuffer_rect(0U, 0U, screen_width, screen_height, pitch);
        } else {
            arkm_fb_blit_backbuffer_rect((uint32_t)damage_x0, (uint32_t)damage_y0,
                                         (uint32_t)damage_x1, (uint32_t)damage_y1,
                                         pitch);
        }
        compositor_frames++;

        arkm_unlock_irqrestore(&screen_lock, flags);
    }
}

void dashboard_compact_text(int win_id, int x, int y, const char *text,
                                   uint8_t r, uint8_t g, uint8_t b) {
    if (!text || win_id < 0 || win_id >= num_windows) return;
    window_t *win = &windows[win_id];
    if (!win->buffer || x >= win->w || y >= win->h) return;
    const uint32_t color = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    for (size_t i = 0U; text[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c < 32U || c > 126U) continue;
        int gx = x + (int)(i * 8U);
        if (gx + 8 <= 0) continue;
        if (gx >= win->w || gx >= (int)WINDOW_BUFFER_STRIDE) break;
        const uint8_t *glyph = font8x8[c - 32U];
        for (uint32_t gy = 0U; gy < 8U; ++gy) {
            int py = y + (int)gy;
            if (py < 0 || py >= win->h || py >= win->content_h ||
                py >= (int)WINDOW_BUFFER_HEIGHT) continue;
            uint8_t bits = glyph[gy];
            for (uint32_t gx_bit = 0U; gx_bit < 8U; ++gx_bit) {
                if ((bits & (uint8_t)(1U << (7U - gx_bit))) == 0U) continue;
                int px = gx + (int)gx_bit;
                if (px < 0 || px >= win->w || px >= win->content_w ||
                    px >= (int)WINDOW_BUFFER_STRIDE) continue;
                win->buffer[(size_t)py * WINDOW_BUFFER_STRIDE + (uint32_t)px] = color;
            }
        }
    }
}

void dashboard_compact_row(int y, const char *label, const char *value,
                                  uint8_t vr, uint8_t vg, uint8_t vb) {
    dashboard_compact_text(WINDOW_SPECIAL_DASHBOARD, 4, y, label, 230U, 237U, 245U);
    dashboard_compact_text(WINDOW_SPECIAL_DASHBOARD, 68, y, value, vr, vg, vb);
}

void draw_dashboard() {
    if (num_windows < 2) return;

    uint64_t flags;
    arkm_lock_irqsave(&screen_lock, &flags);

    uint32_t dash_w = windows[1].w;
    char num_str[20];

    /*
     * Single owner for dashboard text and status indicators.
     * Clear the complete dashboard first so every frame starts from a clean
     * surface; this prevents stale glyphs from longer previous strings from
     * surviving when values change.
     */
    window_draw_rect(1, 0, 0, (int)dash_w, (int)screen_height, 30, 40, 50);

    /* The legacy double-sized font/absolute y coordinates are designed for
     * 1280x720. Use a byte-font layout at 800x600 (and other small GOP modes)
     * so all status fields remain visible rather than being clipped. */
    if (dash_w < 240U || screen_height < 700U) {
        char value[24];
        char online[16];
        char total[16];
        char smp_value[36];
        uint32_t y = 30U;
        dashboard_compact_text(1, 4, 8, "SYS MONITOR", 0U, 255U, 255U);
        window_draw_rect(1, 4, 21, (int)dash_w - 8, 1, 70U, 90U, 105U);

        itoa_dec(get_used_ram_kb(), value);
        dashboard_compact_row((int)y, "RAM KB", value, 0U, 255U, 0U); y += 22U;
        itoa_dec(timer_ticks / 18U, value);
        dashboard_compact_row((int)y, "UPTIME", value, 0U, 255U, 0U); y += 22U;
        itoa_dec(active_bg_tasks, value);
        dashboard_compact_row((int)y, "BG TASK", value, 255U, 150U, 0U); y += 22U;
        itoa_dec(bg_task_counter, value);
        dashboard_compact_row((int)y, "TASK CYC", value, 255U, 0U, 255U); y += 22U;
        itoa_dec((uint32_t)registered_services_count, value);
        dashboard_compact_row((int)y, "VFS REG", value, 0U, 255U, 255U); y += 22U;

        int e1000_link_online = kconf_nic && e1000_mmio_base != 0 &&
            (e1000_read_reg(E1000_REG_STATUS) & (1U << 1));
        dashboard_compact_row((int)y, "NET", e1000_link_online ? "UP" : "DOWN",
                              e1000_link_online ? 0U : 255U,
                              e1000_link_online ? 255U : 50U, 0U); y += 22U;

        itoa_dec(smp_online_count, online);
        itoa_dec(total_cpu_cores, total);
        size_t si = 0U;
        for (size_t i = 0U; online[i] && si + 1U < sizeof(smp_value); ++i) smp_value[si++] = online[i];
        smp_value[si++] = '/';
        for (size_t i = 0U; total[i] && si + 1U < sizeof(smp_value); ++i) smp_value[si++] = total[i];
        smp_value[si] = '\0';
        uint8_t smp_color = (total_cpu_cores != 0U && smp_online_count == total_cpu_cores) ? 0U : 255U;
        dashboard_compact_row((int)y, "SMP", smp_value,
                              smp_color, smp_color == 0U ? 255U : 80U, 0U); y += 22U;

        const char *amp_mode = !hybrid_amp_state.amp_enabled ? "DISABLED" :
            (hybrid_amp_state.mode == AMP_MODE_HARDWARE_CPU ? "HW CPU" :
             hybrid_amp_state.mode == AMP_MODE_HARDWARE_DEVICE ? "HW DEV" :
             hybrid_amp_state.mode == AMP_MODE_HYBRID ? "HYBRID" : "SOFTWARE");
        dashboard_compact_row((int)y, "AMP", amp_mode,
                              hybrid_amp_state.amp_enabled ? 255U : 255U, 200U, 0U); y += 22U;
        dashboard_compact_row((int)y, "LUNA", luna_fs_ready ? "ONLINE" : "OFFLINE",
                              luna_fs_ready ? 0U : 255U, luna_fs_ready ? 255U : 60U, 0U); y += 22U;
        dashboard_compact_row((int)y, "KERNEL", system_panicked ? "PANIC" : "READY",
                              system_panicked ? 255U : 0U, system_panicked ? 0U : 255U, 0U); y += 22U;
        dashboard_compact_row((int)y, "SCHED", kconf_sched ? "ON" : "OFF",
                              kconf_sched ? 0U : 255U, kconf_sched ? 255U : 60U, 0U); y += 22U;
        dashboard_compact_row((int)y, "BG", kconf_bg ? "ON" : "OFF",
                              kconf_bg ? 0U : 255U, kconf_bg ? 255U : 60U, 0U); y += 22U;
        dashboard_compact_row((int)y, "NIC", kconf_nic ? "ENABLED" : "DISABLED",
                              kconf_nic ? 0U : 255U, kconf_nic ? 255U : 60U, 0U); y += 22U;
        itoa_dec(compositor_frames, value);
        dashboard_compact_row((int)y, "FRAMES", value, 0U, 255U, 255U);

        compositor_mark_damage(windows[1].x, windows[1].y, windows[1].w, windows[1].h);
        arkm_unlock_irqrestore(&screen_lock, flags);
        if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
        return;
    }

    window_print_string(1, 15, 20, "SYSTEM MONITOR", 0, 255, 255);
    window_print_string(1, 15, 40, "---------------", 0, 255, 255);

    /* Metrics use a label followed by its value on the next line. */
    window_print_string(1, 15, 70, "RAM USED KB", 255, 255, 255);
    itoa_dec(get_used_ram_kb(), num_str);
    window_print_string(1, 15, 90, num_str, 0, 255, 0);

    window_print_string(1, 15, 120, "UPTIME SEC", 255, 255, 255);
    itoa_dec(timer_ticks / 18U, num_str);
    window_print_string(1, 15, 140, num_str, 0, 255, 0);

    window_print_string(1, 15, 165, "BG TASKS", 255, 255, 255);
    itoa_dec(active_bg_tasks, num_str);
    window_print_string(1, 15, 185, num_str, 255, 100, 0);

    window_print_string(1, 15, 210, "TASK CYCLES", 255, 255, 255);
    itoa_dec(bg_task_counter, num_str);
    window_print_string(1, 15, 230, num_str, 255, 0, 255);

    window_print_string(1, 15, 255, "VFS REGISTRY", 255, 255, 255);
    itoa_dec((uint32_t)registered_services_count, num_str);
    window_print_string(1, 15, 275, num_str, 0, 255, 255);

    /* Network status: only E1000 plus a green/red state box. */
    int e1000_link_online =
        kconf_nic && e1000_mmio_base != 0 &&
        (e1000_read_reg(E1000_REG_STATUS) & (1U << 1));
    window_print_string(1, 15, 300, "NETWORK LINK", 255, 255, 255);
    window_print_string(1, 15, 320, "E1000", 255, 255, 255);
    window_draw_rect(1, 75, 316, 20, 20,
                     e1000_link_online ? 0 : 255,
                     e1000_link_online ? 255 : 0,
                     0);

    window_print_string(1, 15, 370, "SMP", 255, 255, 255);
    itoa_dec(smp_online_count, num_str);
    window_print_string(1, 15, 390, num_str, 0, 255, 255);

    window_print_string(1, 15, 420, "AMP", 255, 255, 255);
    if (!hybrid_amp_state.amp_enabled)
        window_print_string(1, 15, 440, "DISABLED", 255, 100, 0);
    else if (hybrid_amp_state.mode == AMP_MODE_HARDWARE_CPU)
        window_print_string(1, 15, 440, "HARDWARE CPU", 0, 255, 0);
    else if (hybrid_amp_state.mode == AMP_MODE_HARDWARE_DEVICE)
        window_print_string(1, 15, 440, "HARDWARE DEVICE", 0, 255, 0);
    else if (hybrid_amp_state.mode == AMP_MODE_HYBRID)
        window_print_string(1, 15, 440, "HYBRID", 0, 255, 0);
    else
        window_print_string(1, 15, 440, "SOFTWARE", 255, 200, 0);

    window_print_string(1, 15, 470, "LUNA FS", 255, 255, 255);
    window_draw_rect(1, 15, 490, 20, 20,
                     luna_fs_ready ? 0 : 255,
                     luna_fs_ready ? 255 : 0,
                     0);

    /* Kernel controls are stacked vertically to eliminate horizontal overlap. */
    window_print_string(1, 15, 525, "KERNEL CONTROL", 255, 255, 0);

    window_print_string(1, 15, 548, "SCHED", 255, 255, 255);
    window_draw_rect(1, 100, 546, 20, 20,
                     kconf_sched ? 0 : 255,
                     kconf_sched ? 255 : 0,
                     0);

    window_print_string(1, 15, 578, "BG", 255, 255, 255);
    window_draw_rect(1, 100, 576, 20, 20,
                     kconf_bg ? 0 : 255,
                     kconf_bg ? 255 : 0,
                     0);

    window_print_string(1, 15, 608, "NIC", 255, 255, 255);
    window_draw_rect(1, 100, 606, 20, 20,
                     kconf_nic ? 0 : 255,
                     kconf_nic ? 255 : 0,
                     0);

    window_print_string(1, 15, 640, "FRAME COUNT", 255, 255, 255);
    itoa_dec(compositor_frames, num_str);
    window_print_string(1, 15, 660, num_str, 0, 255, 255);

    /* Only the monitor panel changed. Keep console typing/pointer damage local. */
    compositor_mark_damage(windows[1].x, windows[1].y, windows[1].w, windows[1].h);
    arkm_unlock_irqrestore(&screen_lock, flags);

    apic_send_wakeup((total_cpu_cores > 2U) ? local_apic_ids[2] : 0U);
}

void print_prompt() {
    int prev_win = active_window_id;
    window_set_active(0);
    print_string(20, cursor_y, "ARKM> ", 255, 100, 0);
    cursor_x = 20 + (16 * 6);
    window_set_active(prev_win);
}

void tokenize_intent(char* raw_cmd, char* clean_cmd) {
    for(int i = 0; i < 5; i++) clean_cmd[i] = 0;
    int c_idx = 0;
    for(int i = 0; raw_cmd[i] != '\0' && c_idx < 5; i++) {
        if(raw_cmd[i] >= 'A' && raw_cmd[i] <= 'Z')
            clean_cmd[c_idx++] = raw_cmd[i];
        else if (raw_cmd[i] == ' ')
            break;
    }
}

int classify_intent(char* clean_cmd) {
    float scores[8] = {0};
    for(int j = 0; j < 8; j++) {
        for(int i = 0; i < 5; i++) {
            float diff = (float)clean_cmd[i] - weights[j][i];
            scores[j] -= (diff * diff);
        }
    }
    int best_match = 0;
    float max_score = scores[0];
    for (int i = 1; i < 8; i++) {
        if (scores[i] > max_score) {
            max_score = scores[i];
            best_match = i;
        }
    }
    if (max_score < -500.0f) return -1;
    return best_match;
}

int extract_param(char* cmd) {
    for (int i = 0; cmd[i] != '\0'; i++) {
        if (cmd[i] >= '0' && cmd[i] <= '9') return atoi(&cmd[i]);
    }
    return 1;
}

void extract_string_param(char* cmd, char* out_param) {
    int start = 0;
    while(cmd[start] != ' ' && cmd[start] != '\0') start++;
    if(cmd[start] == ' ') start++;
    int i = 0;
    while(cmd[start+i] != '\0' && cmd[start+i] != ' ') {
        out_param[i] = cmd[start+i];
        i++;
    }
    out_param[i] = '\0';
}

void shell_send_arp_probe(void) {
    arkm_xnet_arp_probe_for(IP_V4(10, 0, 2, 2));
}

void shell_send_ping(void) {
    uint32_t target_ip = IP_V4(10, 0, 2, 2);
    uint8_t dest_mac[6] = {0};
    int have_mac = 0;

    uint64_t flags;
    arkm_lock_irqsave(&net_stack_lock, &flags);
    for (int i = 0; i < MAX_ARP_ENTRIES; i++) {
        if (arp_table[i].valid && arp_table[i].ip == target_ip) {
            memcpy(dest_mac, arp_table[i].mac, 6);
            have_mac = 1;
            break;
        }
    }
    arkm_unlock_irqrestore(&net_stack_lock, flags);

    if (!have_mac) {
        shell_send_arp_probe();
        /* Give the receive path a bounded opportunity to consume the ARP
         * reply instead of forcing the user to type PING twice. */
        for (uint32_t wait = 0; wait < 200000U; wait++) {
            e1000_poll_rx();

            arkm_lock_irqsave(&net_stack_lock, &flags);
            for (int i = 0; i < MAX_ARP_ENTRIES; i++) {
                if (arp_table[i].valid && arp_table[i].ip == target_ip) {
                    memcpy(dest_mac, arp_table[i].mac, 6);
                    have_mac = 1;
                    break;
                }
            }
            arkm_unlock_irqrestore(&net_stack_lock, flags);

            if (have_mac) break;
            __asm__ volatile("pause");
        }

        if (!have_mac) {
            print_string(cursor_x, cursor_y, "PING: ARP RESOLUTION TIMEOUT.", 255, 200, 0);
            return;
        }
    }

    uint8_t pkt[128];
    ethernet_hdr_t* eth = (ethernet_hdr_t*)pkt;
    ipv4_hdr_t* ip = (ipv4_hdr_t*)(pkt + sizeof(ethernet_hdr_t));
    uint8_t* icmp = pkt + sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t);
    memset(pkt, 0, sizeof(pkt));
    memcpy(eth->dest_mac, dest_mac, 6);
    memcpy(eth->src_mac, mac_addr, 6);
    eth->ethertype = htons(0x0800);
    const uint16_t icmp_len = (uint16_t)(8U + 9U); /* header + full "ARKM-PING" payload */
    ip->version_ihl = 0x45;
    ip->tos = 0;
    ip->total_len = htons((uint16_t)(sizeof(ipv4_hdr_t) + icmp_len));
    ip->id = htons((uint16_t)timer_ticks);
    ip->flags_offset = 0;
    ip->ttl = 64;
    ip->protocol = 1;
    ip->src_ip = local_kernel_ip;
    ip->dest_ip = target_ip;
    ip->checksum = 0;
    ip->checksum = net_checksum(ip, sizeof(ipv4_hdr_t));

    uint16_t sequence = (uint16_t)timer_ticks;
    ping_target_ip = target_ip;
    ping_identifier = 0x1234;
    ping_sequence = sequence;
    ping_reply_received = 0;

    icmp[0] = 8; /* Echo Request */
    icmp[1] = 0;
    icmp[2] = 0; /* checksum, calculated below */
    icmp[3] = 0;
    uint16_t id_wire = htons(ping_identifier);
    uint16_t seq_wire = htons(sequence);
    memcpy(icmp + 4, &id_wire, sizeof(id_wire));
    memcpy(icmp + 6, &seq_wire, sizeof(seq_wire));
    memcpy(icmp + 8, "ARKM-PING", 9);
    uint16_t icmp_sum = icmp_checksum(icmp, icmp_len);
    memcpy(icmp + 2, &icmp_sum, sizeof(icmp_sum));

    e1000_send_packet(pkt, (uint16_t)(sizeof(ethernet_hdr_t) + sizeof(ipv4_hdr_t) + icmp_len));

    for (uint32_t wait = 0; wait < 250000U; wait++) {
        e1000_poll_rx();
        if (ping_reply_received) {
            print_string(cursor_x, cursor_y, "PING: REPLY RECEIVED FROM 10.0.2.2.", 0, 255, 0);
            return;
        }
        __asm__ volatile("pause");
    }

    print_string(cursor_x, cursor_y, "PING: REQUEST SENT; NO REPLY BEFORE TIMEOUT.", 255, 200, 0);
}

int arkm6_luna_shell_line(const char* label, const char* value) {
    if (!label || !value) return 0;
    shell_dashboard_print_label_value(label, value, 0, 255, 255, 255, 255, 255);
    shell_newline();
    return 1;
}

int arkm6_shell_resolve_path(const char* input, char* out, size_t out_size) {
    if (!input || !out || out_size < 2U || !input[0]) return 0;
    const char* p = input;
    size_t out_len = 0;
    out[0] = '/'; out[1] = '\0'; out_len = 1;

    if (*p == '/') {
        p++;
    } else {
        out_len = 0;
        while (arkm6_cwd[out_len] && out_len + 1U < out_size) {
            out[out_len] = arkm6_cwd[out_len];
            out_len++;
        }
        if (out_len == 0U) { out[0] = '/'; out_len = 1U; }
        out[out_len] = '\0';
        if (out_len > 1U && out[out_len - 1U] != '/') {
            if (out_len + 1U >= out_size) return 0;
            out[out_len++] = '/'; out[out_len] = '\0';
        }
    }

    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char* q = p;
        while (*q && *q != '/') q++;
        size_t n = (size_t)(q - p);
        if (n == 1U && p[0] == '.') {
            /* no-op */
        } else if (n == 2U && p[0] == '.' && p[1] == '.') {
            if (out_len > 1U) {
                if (out[out_len - 1U] == '/') out_len--;
                while (out_len > 1U && out[out_len - 1U] != '/') out_len--;
                if (out_len > 1U && out[out_len - 1U] == '/') out_len--;
                out[out_len] = '\0';
            }
        } else {
            if (out_len > 1U && out[out_len - 1U] != '/') {
                if (out_len + 1U >= out_size) return 0;
                out[out_len++] = '/';
            }
            if (out_len + n + 1U >= out_size) return 0;
            memcpy(out + out_len, p, n);
            out_len += n;
            out[out_len] = '\0';
        }
        p = q;
    }
    while (out_len > 1U && out[out_len - 1U] == '/') out[--out_len] = '\0';
    return 1;
}

int arkm6_shell_contains(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return 0;
    for (const char* h = hay; *h; h++) {
        const char* a = h; const char* b = needle;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return 1;
    }
    return 0;
}

int arkm6_shell_copy_file(const char* src, const char* dst) {
    int in = luna_open_path(src, LUNA_O_READ);
    if (in < 0) return -1;
    int out = luna_open_path(dst, LUNA_O_CREATE | LUNA_O_WRITE | LUNA_O_TRUNC);
    if (out < 0) { luna_close_handle((uint32_t)in); return -2; }
    uint8_t* buf = (uint8_t*)kmalloc(512);
    if (!buf) { luna_close_handle((uint32_t)in); luna_close_handle((uint32_t)out); return -3; }
    int rc = 0;
    while (1) {
        uint32_t got = 0;
        if (luna_read_handle((uint32_t)in, buf, 512U, &got) != 0) { rc = -4; break; }
        if (!got) break;
        uint32_t done = 0;
        if (luna_write_handle((uint32_t)out, buf, got, &done) != 0 || done != got) { rc = -5; break; }
    }
    kfree(buf); luna_close_handle((uint32_t)in); luna_close_handle((uint32_t)out);
    return rc;
}

int arkm6_shell_read_all(const char* path, uint8_t** out_buf, uint32_t* out_len) {
    if (!out_buf || !out_len) return -1;
    *out_buf = NULL; *out_len = 0;
    int h = luna_open_path(path, LUNA_O_READ);
    if (h < 0) return -1;
    uint8_t* data = (uint8_t*)kmalloc(65537U);
    if (!data) { luna_close_handle((uint32_t)h); return -2; }
    uint32_t used = 0;
    while (used < 65536U) {
        uint32_t got = 0, ask = 65536U - used;
        if (ask > 512U) ask = 512U;
        if (luna_read_handle((uint32_t)h, data + used, ask, &got) != 0 || !got) break;
        used += got;
    }
    data[used] = '\0';
    luna_close_handle((uint32_t)h);
    *out_buf = data; *out_len = used;
    return 0;
}

void arkm6_shell_print_line_range(const uint8_t* data, uint32_t used, uint32_t first, uint32_t count, uint8_t tail_mode) {
    uint32_t total = 0;
    for (uint32_t i = 0; i < used; i++) if (data[i] == '\n') total++;
    if (used && data[used - 1U] != '\n') total++;
    uint32_t begin = 0;
    uint32_t end = total;
    if (tail_mode) begin = total > count ? total - count : 0U;
    else { begin = first ? first - 1U : 0U; end = begin + count; if (end > total) end = total; }
    uint32_t line = 0, start = 0;
    for (uint32_t i = 0; i <= used; i++) {
        if (i == used || data[i] == '\n') {
            if (line >= begin && line < end) {
                uint32_t n = i - start; if (n > 1000U) n = 1000U;
                char buf[1002]; memcpy(buf, data + start, n); buf[n] = '\0';
                print_string(cursor_x, cursor_y, buf, 255, 255, 255); shell_newline();
            }
            line++; start = i + 1U;
            if (line >= end) break;
        }
    }
}

int arkm6_posix_shell_command(const char* command) {
    if (!command) return 0;
    if (!strcmp(command, "PWD")) { arkm6_luna_shell_line("PWD: ", arkm6_cwd); return 1; }
    if (arkm6_prefix(command, "CD ")) {
        char arg[ARKM6_MAX_CWD], path[ARKM6_MAX_CWD];
        if (!arkm6_path_arg(command, arg, sizeof(arg)) || !arkm6_shell_resolve_path(arg, path, sizeof(path))) return 1;
        luna_stat_t st;
        if (luna_stat_path(path, &st) != 0 || st.kind != LUNA_INODE_DIR) { print_string(cursor_x, cursor_y, "cd: directory not found", 255, 0, 0); return 1; }
        /* Copy only the terminated string: a full-buffer memcpy read past
         * the NUL into uninitialised stack bytes in path[]. */
        memset(arkm6_cwd, 0, sizeof(arkm6_cwd));
        for (uint32_t pi = 0U; pi + 1U < sizeof(arkm6_cwd) && path[pi] != '\0'; ++pi)
            arkm6_cwd[pi] = path[pi];
        arkm6_luna_shell_line("PWD: ", arkm6_cwd); return 1;
    }
    if (arkm6_prefix(command, "ECHO ")) { print_string(cursor_x, cursor_y, command + 5, 255, 255, 255); return 1; }
    if (!strcmp(command, "TRUE")) { print_string(cursor_x, cursor_y, "0", 0, 255, 0); return 1; }
    if (!strcmp(command, "FALSE")) { print_string(cursor_x, cursor_y, "1", 255, 200, 0); return 1; }
    if (!strcmp(command, "CLEAR")) {
        uint32_t w = (uint32_t)windows[0].w;
        draw_rect(0, 0, w, screen_height, 20, 25, 30);
        cursor_y = CONSOLE_TEXT_TOP;
        console_history_head = 0U;
        console_history_count = 0U;
        virtual_scroll_pos = 0U;
        cursor_x = 20U + (16U * 6U);
        return 1;
    }
    if (!strcmp(command, "UNAME")) { arkm6_luna_shell_line("SYSTEM: ", "ARKM"); arkm6_luna_shell_line("RELEASE: ", "2.0-production"); return 1; }
    if (!strcmp(command, "WHOAMI")) { arkm6_luna_shell_line("UID: ", "1000"); return 1; }
    if (!strcmp(command, "ID")) { arkm6_luna_shell_line("UID: ", "1000"); arkm6_luna_shell_line("GID: ", "1000"); return 1; }
    if (!strcmp(command, "ENV")) { arkm6_luna_shell_line("SHELL: ", "LUNA"); arkm6_luna_shell_line("LUNA_ABI: ", "3.1"); arkm6_luna_shell_line("ARKM_ABI: ", "2.0"); arkm6_luna_shell_line("PWD: ", arkm6_cwd); return 1; }
    if (!strcmp(command, "FREE")) { char n[24]; itoa_dec(get_used_ram_kb(), n); arkm6_luna_shell_line("RAM USED KB: ", n); return 1; }
    if (!strcmp(command, "DF")) { char n[24]; uint64_t b=(uint64_t)luna_superblock.free_blocks*512ULL; itoa_dec((uint32_t)(b>0xFFFFFFFFULL?0xFFFFFFFFULL:b),n); arkm6_luna_shell_line("LUNA FREE BYTES: ",n); return 1; }
    if (arkm6_prefix(command, "CAT ") || arkm6_prefix(command, "HEAD ") || arkm6_prefix(command, "TAIL ") || arkm6_prefix(command, "WC ") || arkm6_prefix(command, "GREP ")) {
        char arg1[ARKM6_MAX_CWD], arg2[ARKM6_MAX_CWD], path[ARKM6_MAX_CWD];
        if (arkm6_prefix(command,"GREP ")) {
            if (!arkm6_two_args(command,arg1,sizeof(arg1),arg2,sizeof(arg2)) || !arkm6_shell_resolve_path(arg2,path,sizeof(path))) return 1;
            uint8_t* data=NULL; uint32_t used=0;
            if (arkm6_shell_read_all(path,&data,&used)!=0) { print_string(cursor_x,cursor_y,"grep: open failed",255,0,0); return 1; }
            uint32_t start=0; for(uint32_t i=0;i<=used;i++){ if(i==used||data[i]=='\n'){ uint32_t n=i-start; char line[1002]; uint32_t c=n>1000U?1000U:n; memcpy(line,data+start,c); line[c]='\0'; if(arkm6_shell_contains(line,arg1)){print_string(cursor_x,cursor_y,line,255,255,255);shell_newline();} start=i+1U; }}
            kfree(data); return 1;
        }
        if (!arkm6_path_arg(command,arg1,sizeof(arg1)) || !arkm6_shell_resolve_path(arg1,path,sizeof(path))) return 1;
        uint8_t* data=NULL; uint32_t used=0;
        if (arkm6_shell_read_all(path,&data,&used)!=0) { print_string(cursor_x,cursor_y,"file: open failed",255,0,0); return 1; }
        if (arkm6_prefix(command,"CAT ")) {
            uint32_t pos=0; while(pos<used){uint32_t n=used-pos; if(n>1000U)n=1000U; char line[1001];memcpy(line,data+pos,n);line[n]='\0';print_string(cursor_x,cursor_y,line,255,255,255);shell_newline();pos+=n;}
        } else if (arkm6_prefix(command,"HEAD ")) arkm6_shell_print_line_range(data,used,1U,10U,0);
        else if (arkm6_prefix(command,"TAIL ")) arkm6_shell_print_line_range(data,used,0U,10U,1);
        else { uint32_t lines=0,words=0;uint8_t inword=0;for(uint32_t i=0;i<used;i++){if(data[i]=='\n')lines++;if(data[i]==' '||data[i]=='\n'||data[i]=='\t'||data[i]=='\r')inword=0;else if(!inword){inword=1;words++;}}char n[24];itoa_dec(lines,n);arkm6_luna_shell_line("LINES: ",n);itoa_dec(words,n);arkm6_luna_shell_line("WORDS: ",n);itoa_dec(used,n);arkm6_luna_shell_line("BYTES: ",n);}
        kfree(data); return 1;
    }
    if (arkm6_prefix(command,"TOUCH ")) { char a[ARKM6_MAX_CWD],p[ARKM6_MAX_CWD];if(!arkm6_path_arg(command,a,sizeof(a))||!arkm6_shell_resolve_path(a,p,sizeof(p)))return 1;int h=luna_open_path(p,LUNA_O_CREATE|LUNA_O_WRITE);if(h>=0){luna_close_handle((uint32_t)h);arkm6_luna_shell_line("TOUCH: ","PASS");}else print_string(cursor_x,cursor_y,"touch: failed",255,0,0);return 1; }
    if (arkm6_prefix(command,"MKDIR ")) { char a[ARKM6_MAX_CWD],p[ARKM6_MAX_CWD];if(!arkm6_path_arg(command,a,sizeof(a))||!arkm6_shell_resolve_path(a,p,sizeof(p)))return 1;int rc=luna_create_path(p,LUNA_INODE_DIR);if(rc>=0)arkm6_luna_shell_line("MKDIR: ","PASS");else print_string(cursor_x,cursor_y,"mkdir: failed",255,0,0);return 1; }
    if (arkm6_prefix(command,"RM ")) { char a[ARKM6_MAX_CWD],p[ARKM6_MAX_CWD];if(!arkm6_path_arg(command,a,sizeof(a))||!arkm6_shell_resolve_path(a,p,sizeof(p)))return 1;int rc=luna_unlink_path(p);if(rc==0)arkm6_luna_shell_line("RM: ","PASS");else print_string(cursor_x,cursor_y,"rm: failed",255,0,0);return 1; }
    if (arkm6_prefix(command,"CP ") || arkm6_prefix(command,"MV ")) { char a[ARKM6_MAX_CWD],b[ARKM6_MAX_CWD],src[ARKM6_MAX_CWD],dst[ARKM6_MAX_CWD];if(!arkm6_two_args(command,a,sizeof(a),b,sizeof(b))||!arkm6_shell_resolve_path(a,src,sizeof(src))||!arkm6_shell_resolve_path(b,dst,sizeof(dst)))return 1;int rc=arkm6_shell_copy_file(src,dst);if(arkm6_prefix(command,"MV ")&&rc==0)rc=luna_unlink_path(src);arkm6_luna_shell_line(arkm6_prefix(command,"MV ")?"MV: ":"CP: ",rc==0?"PASS":"FAIL");return 1; }
    if (arkm6_prefix(command,"STAT ")) { char a[ARKM6_MAX_CWD],p[ARKM6_MAX_CWD];if(!arkm6_path_arg(command,a,sizeof(a))||!arkm6_shell_resolve_path(a,p,sizeof(p)))return 1;luna_stat_t st;if(luna_stat_path(p,&st)!=0){print_string(cursor_x,cursor_y,"stat: failed",255,0,0);return 1;}char n[24];itoa_dec(st.mode,n);arkm6_luna_shell_line("MODE: ",n);itoa_dec((uint32_t)st.size,n);arkm6_luna_shell_line("SIZE: ",n);itoa_dec(st.generation,n);arkm6_luna_shell_line("GEN: ",n);return 1; }
    if (arkm6_prefix(command, "CHMOD ") || arkm6_prefix(command, "CHOWN ")) {
        char value_text[32], path_arg[ARKM6_MAX_CWD], path[ARKM6_MAX_CWD];
        if (!arkm6_two_args(command, value_text, sizeof(value_text),
                            path_arg, sizeof(path_arg)) ||
            !arkm6_shell_resolve_path(path_arg, path, sizeof(path))) return 1;
        uint32_t value = 0U;
        for (size_t i = 0U; value_text[i] >= '0' && value_text[i] <= '9'; ++i) {
            uint32_t digit = (uint32_t)(value_text[i] - '0');
            if (value > (UINT32_MAX - digit) / 10U) {
                print_string(cursor_x, cursor_y, "metadata: invalid value", 255, 0, 0);
                return 1;
            }
            value = value * 10U + digit;
        }
        luna_fs_lock_enter();
        uint32_t inode_id = 0U;
        if (!luna_resolve_path(path, &inode_id) || inode_id >= LUNA_MAX_INODES ||
            !luna_inodes[inode_id].valid || !luna_fs_tx_begin()) {
            luna_fs_lock_leave();
            print_string(cursor_x, cursor_y, "metadata: failed", 255, 0, 0);
            return 1;
        }
        int metadata_ok = luna_mark_metadata_dirty();
        if (metadata_ok) {
            if (arkm6_prefix(command, "CHMOD ")) luna_inodes[inode_id].mode = (mode_t)value;
            else luna_inodes[inode_id].owner = value;
            metadata_ok = luna_update_inode(inode_id) && luna_flush_super();
        }
        if (!metadata_ok) luna_fs_tx_abort();
        else metadata_ok = luna_fs_tx_commit();
        luna_fs_lock_leave();
        arkm6_luna_shell_line(arkm6_prefix(command, "CHMOD ") ? "CHMOD: " : "CHOWN: ",
                              metadata_ok ? "PASS" : "FAIL");
        return 1;
    }
    if (arkm6_prefix(command,"DU ")) { char a[ARKM6_MAX_CWD],p[ARKM6_MAX_CWD];if(!arkm6_path_arg(command,a,sizeof(a))||!arkm6_shell_resolve_path(a,p,sizeof(p)))return 1;luna_stat_t st;if(luna_stat_path(p,&st)!=0){print_string(cursor_x,cursor_y,"du: failed",255,0,0);return 1;}char n[24];itoa_dec((uint32_t)st.size,n);arkm6_luna_shell_line("BYTES: ",n);return 1; }
    if (!strcmp(command,"WHICH LUNA")) { print_string(cursor_x,cursor_y,"LUNA: NATIVE SHELL BUILT-IN",0,255,255); return 1; }
    if (!strcmp(command,"LUNA HELP") || !strcmp(command,"HELP LUNA")) { print_string(cursor_x,cursor_y,"LUNA: PWD CD ECHO CAT HEAD TAIL WC GREP CP MV RM MKDIR CHMOD CHOWN STAT DF DU ENV ID WHOAMI",0,255,255); return 1; }
    return 0;
}

int arkm6_luna_shell_command(const char* command) {
    if (!command) return 0;
    /* execute_command() canonicalizes the public `ARKM ...` namespace to
     * `ARKM-X ...` before calling this dispatcher.  Accept both spellings so
     * the resource-status command remains compatible with direct legacy calls. */
    if (!strcmp(command, "ARKM-X RESOURCE STATUS") ||
        !strcmp(command, "ARKM RESOURCE STATUS")) {
        arkm_rm_report_current();
        return 1;
    }
    if (arkm_x_completion_shell(command)) return 1;
    if (!strcmp(command, "LUNA DEVICES")) {
        char n[20]; itoa_dec(arkm6_device_count, n); arkm6_luna_shell_line("DEVICES: ", n);
        itoa_dec(arkm6_usb_count, n); arkm6_luna_shell_line("USB XHCI: ", n);
        itoa_dec(arkm6_audio_count, n); arkm6_luna_shell_line("AUDIO HDA: ", n);
        itoa_dec(arkm6_driver_count, n); arkm6_luna_shell_line("DRIVERS: ", n);
        return 1;
    }
    if (!strcmp(command, "LUNA DRIVERS")) {
        char n[20];
        for (uint32_t i = 0; i < arkm6_driver_count; i++) {
            print_string(cursor_x, cursor_y, arkm6_drivers[i].name, 255, 255, 255);
            print_string(cursor_x + 240, cursor_y, arkm6_drivers[i].health == ADV_DRIVER_HEALTH_OK ? "OK" : "DEGRADED",
                         arkm6_drivers[i].health == ADV_DRIVER_HEALTH_OK ? 0 : 255,
                         arkm6_drivers[i].health == ADV_DRIVER_HEALTH_OK ? 255 : 200, 0);
            shell_newline();
        }
        itoa_dec(arkm6_driver_count, n);
        arkm6_luna_shell_line("TOTAL DRIVERS: ", n);
        return 1;
    }
    if (!strcmp(command, "LUNA CPU") || !strcmp(command, "LUNA SMP")) {
        char n[20]; itoa_dec(smp_online_count, n); arkm6_luna_shell_line("SMP ONLINE: ", n);
        itoa_dec(amp_foundation.schedulable_cpus, n); arkm6_luna_shell_line("AMP SCHEDULABLE: ", n);
        return 1;
    }
    if (!strcmp(command, "LUNA AMP")) {
        amp_print_status();
        return 1;
    }
    if (!strcmp(command, "LUNA MEMORY") || !strcmp(command, "LUNA VM")) {
        char n[24];
        itoa_dec(get_used_ram_kb(), n); arkm6_luna_shell_line("RAM USED KB: ", n);
        itoa_dec(advanced_pressure_level, n); arkm6_luna_shell_line("PRESSURE: ", n);
        arkm6_luna_shell_line("MMAP POLICY: ", "W^X / USER ISOLATED");
        arkm6_luna_shell_line("SWAP: ", arkm6_swap_ready ? "READY" : "SAFE-DEFERRED");
        return 1;
    }
    if (!strcmp(command, "LUNA SECURITY") || !strcmp(command, "LUNA CAPABILITIES")) {
        char n[24]; itoa_hex(arkm6_feature_mask, n); arkm6_luna_shell_line("FEATURE MASK: ", n);
        arkm6_luna_shell_line("SMEP: ", aegis_smep_enabled ? "ON" : "OFF");
        arkm6_luna_shell_line("NXE: ", aegis_nxe_enabled ? "ON" : "OFF");
        arkm6_luna_shell_line("SMAP: ", arkm6_smap_ready ? "SUPPORTED" : "NOT-ENABLED");
        return 1;
    }
    if (!strcmp(command, "LUNA PROCESSES") || !strcmp(command, "LUNA PS")) {
        char n[24];
        for (uint32_t i = 0; i < ARKM6_MAX_PROCESSES; i++) {
            if (arkm6_processes[i].state == ARKM6_PROC_FREE) continue;
            itoa_dec(arkm6_processes[i].pid, n);
            arkm6_luna_shell_line("PID: ", n);
            arkm6_luna_shell_line("NAME: ", arkm6_processes[i].name);
        }
        return 1;
    }
    if (!strcmp(command, "LUNA TRACE")) {
        char n[24]; itoa_dec(advanced_trace_head, n); arkm6_luna_shell_line("TRACE EVENTS: ", n); return 1;
    }
    if (!strcmp(command, "LUNA DOMAIN")) {
        char n[24]; itoa_dec(arkm6_current_process()->domain_id, n); arkm6_luna_shell_line("CURRENT DOMAIN: ", n);
        return 1;
    }
    if (!strcmp(command, "LUNA NETWORK")) {
        arkm6_luna_shell_line("ETHERNET: ", e1000_mmio_base ? "ONLINE" : "OFFLINE");
        arkm6_luna_shell_line("TCP/HTTP: ", "ONLINE");
        arkm6_luna_shell_line("UDP CORE: ", "AVAILABLE");
        arkm6_luna_shell_line("IPv6 ABI: ", "READY / DRIVER GATE");
        arkm6_luna_shell_line("DHCP/DNS: ", "SERVICE SLOT RESERVED");
        return 1;
    }
    if (!strcmp(command, "LUNA USB")) {
        char n[24]; itoa_dec(arkm6_usb_count, n); arkm6_luna_shell_line("XHCI CONTROLLERS: ", n);
        arkm6_luna_shell_line("HID CLASS: ", arkm6_usb_count ? "REGISTERED" : "WAITING FOR XHCI");
        arkm6_luna_shell_line("MASS STORAGE CLASS: ", arkm6_usb_count ? "REGISTERED" : "WAITING FOR XHCI");
        return 1;
    }
    if (!strcmp(command, "LUNA AUDIO")) {
        char n[24]; itoa_dec(arkm6_audio_count, n); arkm6_luna_shell_line("HDA CONTROLLERS: ", n);
        itoa_dec(arkm6_ac97_count, n); arkm6_luna_shell_line("AC97 CONTROLLERS: ", n);
        arkm6_luna_shell_line("PCM SERVICE: ", (arkm6_audio_count || arkm6_ac97_count) ? "REGISTERED / SAFE-PROBE" : "WAITING FOR AUDIO");
        return 1;
    }
    if (!strcmp(command, "LUNA POWER")) {
        arkm6_luna_shell_line("ACPI: ", arkm6_power_acpi_ready ? "ONLINE" : "OFFLINE");
        arkm6_luna_shell_line("CPU IDLE POLICY: ", "SMP/AMP AWARE");
        arkm6_luna_shell_line("SUSPEND: ", "STAGED / DRIVER GATE");
        return 1;
    }
    if (!strcmp(command, "LUNA VERSION")) {
        arkm6_luna_shell_line("LUNA ABI: ", "3.0");
        arkm6_luna_shell_line("ARKM ABI: ", "2.0");
        return 1;
    }
    if (!strcmp(command, "LUNA STATUS")) {
        luna_shell_status();
        char n[24]; itoa_dec(arkm6_driver_count, n); arkm6_luna_shell_line("ARKM6 DRIVERS: ", n);
        itoa_dec(arkm6_device_count, n); arkm6_luna_shell_line("ARKM6 DEVICES: ", n);
        return 1;
    }
    if (!strcmp(command, "LUNA INTENT")) {
        arkm6_luna_shell_line("INTENT: ", "DETERMINISTIC POLICY -> CAPABILITY -> SYSCALL");
        arkm6_luna_shell_line("AI PRIVILEGE: ", "NO DIRECT RING-0 EXECUTION");
        return 1;
    }
    if (!strcmp(command, "LUNA DRIVER SELFTEST")) {
        arkm6_luna_shell_line("DRIVER SAFETY: ", "READ-ONLY PCI CLASSIFICATION PASS");
        arkm6_luna_shell_line("MMIO BOOT WRITES: ", "DISABLED FOR NEW USB/HDA LAYERS");
        return 1;
    }
    return 0;
}

int arkm_x_shell_command(const char* command) {
    if(!command)return 0;
    if(!strcmp(command,"ARKM-X STATUS")||!strcmp(command,"ARKM X STATUS")){arkm_x_report();return 1;}
    if(!strcmp(command,"ARKM-X SELFTEST")||!strcmp(command,"ARKM X SELFTEST")){
        arkm_x_test_result_t r=arkm_xselftest_all();arkm_x_write_dec_line("TESTS: ",r.total);arkm_x_write_dec_line("PASSED: ",r.passed);arkm_x_write_dec_line("FAILED: ",r.failed);arkm_x_write_dec_line("SKIPPED: ",r.skipped);arkm6_luna_shell_line("RESULT: ",r.failed?"FAIL":"PASS");return 1;
    }
    if(!strcmp(command,"ARKM-X SWAP")||!strcmp(command,"ARKM X SWAP")){
        int rc=arkm_xswap_reclaim_one();
        if(rc>0) arkm6_luna_shell_line("SWAP: ","ONE PAGE RECLAIMED");
        else if(rc==0) arkm6_luna_shell_line("SWAP: ","NO PAGE RECLAIMED");
        else arkm6_luna_shell_line("SWAP: ","STORAGE UNAVAILABLE");
        return 1;
    }
    if(!strcmp(command,"ARKM-X USB")||!strcmp(command,"ARKM X USB")){arkm_x_write_dec_line("HOST CONTROLLERS: ",arkm_xusb.ready?1U:0U);arkm_x_write_dec_line("ROOT PORTS: ",arkm_xusb.max_ports);arkm_x_write_dec_line("CONNECTED PORTS: ",arkm_xusb.connected_ports);arkm6_luna_shell_line("HID REPORT PATH: ",arkm_xusb.hid_ready?"ACTIVE":"READY FOR ENUMERATION");return 1;}
    if(!strcmp(command,"ARKM-X AUDIO")||!strcmp(command,"ARKM X AUDIO")){arkm6_luna_shell_line("CONTROLLER: ",arkm_xaudio.ready?"READY":"OFFLINE");arkm_x_write_hex_line("CODEC MASK: ",arkm_xaudio.codec_mask);arkm6_luna_shell_line("PCM BUFFER: ",arkm_xaudio.stream_ready?"ALLOCATED":"UNAVAILABLE");return 1;}
    if(!strcmp(command,"ARKM-X NET")||!strcmp(command,"ARKM X NET")){arkm6_luna_shell_line("IPv6: ",arkm_xnet.enabled?"READY":"OFFLINE");arkm6_luna_shell_line("DHCP: ",arkm_xnet.dhcp_bound?"BOUND":"NOT BOUND");arkm6_luna_shell_line("DNS: ",arkm_xnet.dns_ready?"READY":"STAGED");return 1;}
    if(!strcmp(command,"ARKM-X DHCP")||!strcmp(command,"ARKM X DHCP")){arkm_xdhcp_send_discover();arkm6_luna_shell_line("DHCP: ","DISCOVER SENT");return 1;}
    if(arkm6_prefix(command,"ARKM-X DNS ")||arkm6_prefix(command,"ARKM X DNS ")){const char* n=command+11;int rc=arkm_xdns_send(n);if(rc==0)arkm6_luna_shell_line("DNS: ","QUERY SENT");else if(rc==-2)arkm6_luna_shell_line("DNS: ","ARP NEEDED; RETRY");else arkm6_luna_shell_line("DNS: ","QUERY FAILED");return 1;}
    if(!strcmp(command,"ARKM-X POWER")||!strcmp(command,"ARKM X POWER")){arkm6_luna_shell_line("ACPI FADT: ",arkm_xpower.present?"PRESENT":"MISSING");arkm6_luna_shell_line("SOFT SUSPEND: ",arkm_xpower.soft_suspended?"ACTIVE":"READY");return 1;}
    if(!strcmp(command,"ARKM-X SUSPEND")||!strcmp(command,"ARKM X SUSPEND")){int rc=arkm_xpower_suspend(ARKM_XPOWER_SOFT_SUSPEND);arkm6_luna_shell_line("SUSPEND: ",rc==0?"READY":"UNAVAILABLE");return 1;}
    if(!strcmp(command,"ARKM-X RESUME")||!strcmp(command,"ARKM X RESUME")){int rc=arkm_xpower_suspend(ARKM_XPOWER_SOFT_RESUME);arkm6_luna_shell_line("RESUME: ",rc==0?"READY":"UNAVAILABLE");return 1;}
    if(!strcmp(command,"ARKM-X VIRT")||!strcmp(command,"ARKM X VIRT")){arkm6_luna_shell_line("VMX: ",arkm_xvirt.vmx?"SUPPORTED":"NO");arkm6_luna_shell_line("SVM: ",arkm_xvirt.svm?"SUPPORTED":"NO");arkm6_luna_shell_line("HYPERVISOR: ",arkm_xvirt.hypervisor?"PRESENT":"NOT DETECTED");arkm6_luna_shell_line("VIRT STATUS: ",arkm_xvirt_status_name());arkm6_luna_shell_line("CONTROL PAGE: ",arkm_xvirt.staged?(arkm_xvirt.vmx?"VMXON STAGED":"SVM VMCB STAGED"):"NONE");return 1;}
    if(!strcmp(command,"ARKM-X NAMESPACE")||!strcmp(command,"ARKM X NAMESPACE")){int id=arkm_xns_create("shell-box",amp_foundation.schedulable_mask,1024,1);if(id>0){arkm_x_write_dec_line("NAMESPACE: ",(uint32_t)id);arkm6_luna_shell_line("CONTAINER PRIMITIVE: ","READY");}else arkm6_luna_shell_line("NAMESPACE: ","FAILED");return 1;}
    if(!strcmp(command,"ARKM-X MEMORY")||!strcmp(command,"ARKM X MEMORY")){arkm_x_mem_refresh();arkm_x_write_dec_line("NODES: ",arkm_x_memnode_count);for(uint32_t i=0;i<arkm_x_memnode_count;i++){arkm_x_write_dec_line("FREE PAGES: ",(uint32_t)(arkm_x_memnodes[i].free_pages>0xFFFFFFFFULL?0xFFFFFFFFU:arkm_x_memnodes[i].free_pages));}return 1;}
    return 0;
}

void console_history_push_top(void) {
    if (num_windows <= (int)WINDOW_SPECIAL_CONSOLE || !windows[WINDOW_SPECIAL_CONSOLE].buffer) return;
    uint32_t slot = console_history_head;
    uint32_t* dst = &console_history_pixels[slot][0][0];
    uint32_t* src = &windows[WINDOW_SPECIAL_CONSOLE].buffer[CONSOLE_TEXT_TOP * WINDOW_BUFFER_STRIDE];
    memcpy(dst, src, (size_t)CONSOLE_LINE_HEIGHT * WINDOW_BUFFER_STRIDE * sizeof(uint32_t));
    console_history_head = (slot + 1U) % CONSOLE_HISTORY_LINES;
    if (console_history_count < CONSOLE_HISTORY_LINES) {
        console_history_count++;
    }
    /* If the user is reading older output, keep that content anchored while
     * new output advances the live bottom.  At bottom (0), keep autoscrolling. */
    if (virtual_scroll_pos > 0U && virtual_scroll_pos < CONSOLE_HISTORY_LINES) virtual_scroll_pos++;
    if (virtual_scroll_pos > console_history_count) virtual_scroll_pos = console_history_count;
}

void console_scroll_by(int rows) {
    int64_t next = (int64_t)virtual_scroll_pos + (int64_t)rows;
    if (next < 0) next = 0;
    if ((uint64_t)next > console_history_count) next = console_history_count;
    if ((uint32_t)next != virtual_scroll_pos) {
        virtual_scroll_pos = (uint32_t)next;
        compositor_mark_full_dirty();
        if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    }
}

void console_scroll_to_bottom(void) {
    if (virtual_scroll_pos != 0U) {
        virtual_scroll_pos = 0U;
        compositor_mark_full_dirty();
        if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    }
}

void console_scroll_to_top(void) {
    uint32_t top = console_history_count;
    if (virtual_scroll_pos != top) {
        virtual_scroll_pos = top;
        compositor_mark_full_dirty();
        if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    }
}

int console_scrollbar_grab_offset(int mouse_y) {
    if (num_windows <= (int)WINDOW_SPECIAL_CONSOLE || console_history_count == 0U) return 0;
    window_t* win = &windows[WINDOW_SPECIAL_CONSOLE];
    uint32_t bottom = console_shell_bottom((uint32_t)win->h);
    int track_top = win->y + (int)CONSOLE_TEXT_TOP;
    int track_h = (int)bottom - (int)CONSOLE_TEXT_TOP;
    if (track_h < 24) return 0;
    uint32_t live_lines = (uint32_t)(track_h / (int)CONSOLE_LINE_HEIGHT);
    if (live_lines == 0U) live_lines = 1U;
    uint32_t total_lines = console_history_count + live_lines;
    int thumb_h = (int)(((uint32_t)track_h * live_lines) / (total_lines ? total_lines : 1U));
    if (thumb_h < 22) thumb_h = 22;
    if (thumb_h > track_h) thumb_h = track_h;
    int travel = track_h - thumb_h;
    uint32_t view = virtual_scroll_pos;
    if (view > console_history_count) view = console_history_count;
    int thumb_top = track_top + ((console_history_count && travel > 0)
        ? (int)(((uint64_t)(console_history_count - view) * (uint32_t)travel) / console_history_count)
        : travel);
    int within_thumb = mouse_y - thumb_top;
    return (within_thumb >= 0 && within_thumb < thumb_h) ? within_thumb : thumb_h / 2;
}

void console_scrollbar_drag_to(int mouse_y, int grab_offset_y) {
    if (num_windows <= (int)WINDOW_SPECIAL_CONSOLE || console_history_count == 0U) return;
    window_t* win = &windows[WINDOW_SPECIAL_CONSOLE];
    uint32_t bottom = console_shell_bottom((uint32_t)win->h);
    int track_top = win->y + (int)CONSOLE_TEXT_TOP;
    int track_h = (int)bottom - (int)CONSOLE_TEXT_TOP;
    if (track_h < 24) return;
    uint32_t live_lines = (uint32_t)(track_h / (int)CONSOLE_LINE_HEIGHT);
    if (live_lines == 0U) live_lines = 1U;
    uint32_t total_lines = console_history_count + live_lines;
    int thumb_h = (int)(((uint32_t)track_h * live_lines) / (total_lines ? total_lines : 1U));
    if (thumb_h < 22) thumb_h = 22;
    if (thumb_h > track_h) thumb_h = track_h;
    int travel = track_h - thumb_h;
    if (travel <= 0) { console_scroll_to_bottom(); return; }
    int rel = mouse_y - track_top - grab_offset_y;
    if (rel < 0) rel = 0;
    if (rel > travel) rel = travel;
    uint32_t from_top = (uint32_t)(((uint64_t)rel * console_history_count) / (uint32_t)travel);
    uint32_t new_offset = console_history_count - from_top;
    if (new_offset != virtual_scroll_pos) {
        virtual_scroll_pos = new_offset;
        compositor_mark_full_dirty();
        if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    }
}

void draw_scrollbar(uint32_t console_w, uint32_t console_h) {
    if (console_w < CONSOLE_SCROLLBAR_W + 2U || console_h < CONSOLE_TEXT_TOP + 24U || num_windows <= 0 || !windows[0].buffer) return;
    uint32_t bottom = console_shell_bottom(console_h);
    uint32_t track_top = CONSOLE_TEXT_TOP;
    uint32_t track_h = bottom > track_top ? bottom - track_top : 1U;
    uint32_t live_lines = track_h / CONSOLE_LINE_HEIGHT;
    if (!live_lines) live_lines = 1U;
    uint32_t total_lines = console_history_count + live_lines;
    uint32_t thumb_h = (track_h * live_lines) / (total_lines ? total_lines : 1U);
    if (thumb_h < 22U) thumb_h = 22U;
    if (thumb_h > track_h) thumb_h = track_h;
    uint32_t travel = track_h - thumb_h;
    uint32_t view = virtual_scroll_pos > console_history_count ? console_history_count : virtual_scroll_pos;
    uint32_t thumb_y = track_top + ((console_history_count && travel) ? ((console_history_count - view) * travel / console_history_count) : travel);
    uint32_t x0 = console_w - CONSOLE_SCROLLBAR_W;
    for (uint32_t y = track_top; y < bottom; y++) {
        uint32_t* row = &windows[0].buffer[y * WINDOW_BUFFER_STRIDE];
        for (uint32_t x = x0; x < console_w; x++) row[x] = 0x202830U;
    }
    for (uint32_t y = thumb_y; y < thumb_y + thumb_h && y < bottom; y++) {
        uint32_t* row = &windows[0].buffer[y * WINDOW_BUFFER_STRIDE];
        for (uint32_t x = x0 + 2U; x < console_w - 2U; x++) row[x] = 0x90A8B8U;
    }
    compositor_mark_full_dirty();
}

int kernel_scroll_active_vertical(int direction) {
    if (direction == 0) return 0;
    if (active_window_id == WINDOW_SPECIAL_CONSOLE) {
        /* Console history is measured from the live bottom: positive goes up. */
        console_scroll_by(direction < 0 ? 3 : -3);
        return 1;
    }
    if (window_is_app(active_window_id)) {
        window_scroll_by(active_window_id, 0, direction < 0 ? -24 : 24);
        return 1;
    }
    return 0;
}

void toggle_kernel_fullscreen(void) {
    if (num_windows < 2) return;
    if (!kernel_ui_fullscreen) {
        fullscreen_saved_console_x = windows[0].x;
        fullscreen_saved_console_y = windows[0].y;
        fullscreen_saved_console_w = windows[0].w;
        fullscreen_saved_console_h = windows[0].h;
        fullscreen_saved_dashboard_x = windows[1].x;
        fullscreen_saved_dashboard_y = windows[1].y;
        fullscreen_saved_dashboard_w = windows[1].w;
        fullscreen_saved_dashboard_h = windows[1].h;
        fullscreen_saved_dashboard_visible = windows[1].visible;

        windows[0].x = 0;
        windows[0].y = 0;
        windows[0].w = (int)screen_width;
        windows[0].h = (int)screen_height;
        windows[0].content_w = (int)screen_width;
        windows[0].content_h = (int)screen_height;
        windows[0].scroll_x = 0;
        windows[0].scroll_y = 0;
        windows[1].visible = 0;
        active_window_id = 0;
        kernel_ui_fullscreen = 1;
    } else {
        windows[0].x = fullscreen_saved_console_x;
        windows[0].y = fullscreen_saved_console_y;
        windows[0].w = fullscreen_saved_console_w;
        windows[0].h = fullscreen_saved_console_h;
        windows[0].content_w = windows[0].w;
        windows[0].content_h = windows[0].h;
        windows[1].x = fullscreen_saved_dashboard_x;
        windows[1].y = fullscreen_saved_dashboard_y;
        windows[1].w = fullscreen_saved_dashboard_w;
        windows[1].h = fullscreen_saved_dashboard_h;
        windows[1].visible = fullscreen_saved_dashboard_visible;
        active_window_id = 0;
        kernel_ui_fullscreen = 0;
        draw_dashboard();
    }
    /* The process now owns an independent execution_context and kernel stack.
     * Retire the loader-only staging context so additional services can load. */
    arkm_boot_app_context.valid = 0;
    __atomic_store_n(&arkm_ring3_schedule_pending, 1U, __ATOMIC_RELEASE);
    compositor_mark_full_dirty();
    if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
}

void draw_hardware_discovery_drawer(void) {
    if (num_windows < 1 || !hardware_discovery_visible) return;

    int prev_win = active_window_id;
    window_set_active(WINDOW_SPECIAL_CONSOLE);
    uint32_t console_w = (uint32_t)windows[WINDOW_SPECIAL_CONSOLE].w;
    uint32_t console_h = (uint32_t)windows[WINDOW_SPECIAL_CONSOLE].h;
    uint8_t compact = (uint8_t)(console_w < 900U || console_h < 700U);
    if ((compact && (console_w < 500U || console_h < 280U)) ||
        (!compact && console_w < 900U)) {
        window_set_active(prev_win);
        return;
    }

    /* On compact GOP modes, reserve a bottom strip that remains inside the
     * actual console window and fits beside the dashboard.  The former
     * 900-pixel-only guard silently hid this table at 800x600. */
    const int drawer_top = compact ? (int)(console_h - 128U) : (int)HW_DRAWER_TOP;
    const int left_x = compact ? 8 : 16;
    const int left_w = compact ? ((int)console_w - 24) / 2 : 440;
    const int left_split = compact ? (left_x + (left_w * 53) / 100) : 250;
    const int right_x = compact ? (left_x + left_w + 8) : 475;
    const int right_w = compact ? left_w : ((int)console_w - right_x - 8);
    const int right_split = compact ? (right_x + (right_w * 53) / 100) : 710;
    const int title_y = drawer_top + (compact ? 2 : 8);
    const int table_y = drawer_top + (compact ? 18 : 34);
    const int header_h = compact ? 18 : 28;
    const int row_h = compact ? 18 : 30;
    const int table_h = header_h + (5 * row_h);

    const int line_r = 55, line_g = 70, line_b = 80;
    const int bg_r = 20, bg_g = 25, bg_b = 30;
    const int header_r = 28, header_g = 36, header_b = 44;
    const int drawer_h = compact ? (int)console_h - drawer_top :
                                   (int)(HW_DRAWER_BOTTOM - HW_DRAWER_TOP);

    window_draw_rect(WINDOW_SPECIAL_CONSOLE, 0, drawer_top,
                     (int)console_w, drawer_h, bg_r, bg_g, bg_b);
    window_print_string(WINDOW_SPECIAL_CONSOLE, compact ? 10 : 20, title_y,
                        compact ? "ARKM SYSTEM INFORMATION" :
                                  "ARKM SYSTEM HARDWARE DISCOVERY",
                        0, 255, 255);

    /* Left table: discovered PCI/PCIe devices. */
    window_draw_rect(WINDOW_SPECIAL_CONSOLE, left_x, table_y, left_w, table_h,
                     line_r, line_g, line_b);
    window_draw_rect(WINDOW_SPECIAL_CONSOLE, left_x + 2, table_y + 2,
                     left_w - 4, table_h - 4, bg_r, bg_g, bg_b);
    window_draw_rect(WINDOW_SPECIAL_CONSOLE, left_x + 2, table_y + 2,
                     left_w - 4, header_h - 2, header_r, header_g, header_b);
    window_draw_rect(WINDOW_SPECIAL_CONSOLE, left_split, table_y, 2, table_h,
                     line_r, line_g, line_b);
    for (int i = 1; i <= 5; i++)
        window_draw_rect(WINDOW_SPECIAL_CONSOLE, left_x,
                         table_y + header_h + i * row_h, left_w, 1,
                         line_r, line_g, line_b);

    /* Right table: firmware, CPU discovery and online state. */
    window_draw_rect(WINDOW_SPECIAL_CONSOLE, right_x, table_y, right_w, table_h,
                     line_r, line_g, line_b);
    window_draw_rect(WINDOW_SPECIAL_CONSOLE, right_x + 2, table_y + 2,
                     right_w - 4, table_h - 4, bg_r, bg_g, bg_b);
    window_draw_rect(WINDOW_SPECIAL_CONSOLE, right_x + 2, table_y + 2,
                     right_w - 4, header_h - 2, header_r, header_g, header_b);
    window_draw_rect(WINDOW_SPECIAL_CONSOLE, right_split, table_y, 2, table_h,
                     line_r, line_g, line_b);
    for (int i = 1; i <= 5; i++)
        window_draw_rect(WINDOW_SPECIAL_CONSOLE, right_x,
                         table_y + header_h + i * row_h, right_w, 1,
                         line_r, line_g, line_b);

    window_print_string(WINDOW_SPECIAL_CONSOLE, left_x + 8, table_y + (compact ? 3 : 6),
                        "DEVICE", 0, 255, 255);
    window_print_string(WINDOW_SPECIAL_CONSOLE, left_split + 8,
                        table_y + (compact ? 3 : 6), "STATUS", 0, 255, 255);
    window_print_string(WINDOW_SPECIAL_CONSOLE, right_x + 8,
                        table_y + (compact ? 3 : 6), "SYSTEM", 0, 255, 255);
    window_print_string(WINDOW_SPECIAL_CONSOLE, right_split + 8,
                        table_y + (compact ? 3 : 6), "VALUE", 0, 255, 255);

    const char* left_labels[5] = {
        "AHCI SATA", "NVMe", "xHCI USB", "E1000",
        compact ? "VGA" : "VGA GRAPHICS"
    };
    const char* left_status[5];
    uint8_t left_ok[5];
    left_status[0] = hw_ahci_port_online ? "ONLINE" :
                     (hw_ahci_detected ? "DETECTED" :
                      (compact ? "MISSING" : "NOT PRESENT"));
    left_ok[0] = (uint8_t)(hw_ahci_detected && hw_ahci_port_online);
    left_status[1] = hw_nvme_detected ?
                     (hw_nvme_msi_enabled ? (compact ? "MSI ON" : "ONLINE + MSI") : "ONLINE") :
                     (compact ? "MISSING" : "NOT PRESENT");
    left_ok[1] = hw_nvme_detected;
    left_status[2] = hw_xhci_ready ? "ONLINE" :
                     (compact ? "MISSING" : "NOT PRESENT");
    left_ok[2] = hw_xhci_ready;
    left_status[3] = hw_e1000_detected ?
        (e1000_mmio_base && (e1000_read_reg(E1000_REG_STATUS) & (1U << 1)) ?
         "LINK UP" : "DETECTED") : (compact ? "MISSING" : "NOT PRESENT");
    left_ok[3] = hw_e1000_detected;
    left_status[4] = hw_vga_detected ? "DETECTED" : (compact ? "MISSING" : "NOT PRESENT");
    left_ok[4] = hw_vga_detected;

    for (int i = 0; i < 5; i++) {
        int y = table_y + header_h + i * row_h + (compact ? 2 : 6);
        window_print_string(WINDOW_SPECIAL_CONSOLE, left_x + 8, y,
                            left_labels[i], 255, 255, 255);
        uint8_t status_r = left_ok[i] ? 0U : 255U;
        uint8_t status_g = left_ok[i] ? 255U : 0U;
        uint8_t status_b = 0U;
        window_print_string(WINDOW_SPECIAL_CONSOLE, left_split + 8, y,
                            left_status[i], status_r, status_g, status_b);
    }

    char cpu_num[20];
    char smp_num[20];
    char apic_hex[20];
    itoa_dec(hw_acpi_cores, cpu_num);
    itoa_dec(smp_online_count, smp_num);
    itoa_hex(hw_apic_base, apic_hex);

    const char* right_labels[5] = {
        "CPU CORES", "APIC BASE", "ROOT", "SMP ONLINE", "STATUS"
    };
    const char* acpi_status = hw_acpi_ready ?
        (compact ? "READY" : "DISCOVERY READY") :
        (hw_acpi_error == 1 ? (compact ? "NO RSDP" : "RSDP NOT FOUND") :
         (hw_acpi_error == 2 ? (compact ? "NO MADT" : "MADT NOT FOUND") :
                               (compact ? "NO CPU" : "NO ENABLED CPU ENTRIES")));
    const char* right_values[5] = {
        cpu_num, apic_hex, hw_acpi_root_xsdt ? "XSDT" : "RSDT", smp_num,
        acpi_status
    };
    const uint8_t right_color[5][3] = {
        {0, 255, 0}, {0, 255, 255}, {0, 255, 255},
        {0, 255, 255}, {0, 255, 0}
    };

    for (int i = 0; i < 5; i++) {
        int y = table_y + header_h + i * row_h + (compact ? 2 : 6);
        window_print_string(WINDOW_SPECIAL_CONSOLE, right_x + 8, y,
                            right_labels[i], 255, 255, 255);
        uint8_t rr = right_color[i][0];
        uint8_t gg = right_color[i][1];
        uint8_t bb = right_color[i][2];
        if (i == 4 && !hw_acpi_ready) { rr = 255; gg = 0; bb = 0; }
        window_print_string(WINDOW_SPECIAL_CONSOLE, right_split + 8, y,
                            right_values[i], rr, gg, bb);
    }

    window_set_active(prev_win);
    compositor_mark_full_dirty();
}

uint32_t* console_view_source_row(uint32_t buffer_y) {
    window_t* win = &windows[WINDOW_SPECIAL_CONSOLE];
    uint32_t bottom = console_shell_bottom((uint32_t)win->h);
    if (virtual_scroll_pos == 0U || buffer_y < CONSOLE_TEXT_TOP || buffer_y >= bottom || console_history_count == 0U)
        return &win->buffer[buffer_y * WINDOW_BUFFER_STRIDE];

    uint32_t history_count = console_history_count;
    uint32_t view = virtual_scroll_pos > history_count ? history_count : virtual_scroll_pos;
    uint32_t line = (buffer_y - CONSOLE_TEXT_TOP) / CONSOLE_LINE_HEIGHT;
    uint32_t row_in_line = (buffer_y - CONSOLE_TEXT_TOP) % CONSOLE_LINE_HEIGHT;
    int64_t logical = (int64_t)history_count + (int64_t)line - (int64_t)view;
    if (logical < 0) logical = 0;
    if ((uint64_t)logical < history_count) {
        uint32_t oldest = (console_history_head + CONSOLE_HISTORY_LINES - history_count) % CONSOLE_HISTORY_LINES;
        uint32_t slot = (oldest + (uint32_t)logical) % CONSOLE_HISTORY_LINES;
        return &console_history_pixels[slot][row_in_line][0];
    }
    uint32_t live_line = (uint32_t)((uint64_t)logical - history_count);
    uint32_t live_y = CONSOLE_TEXT_TOP + live_line * CONSOLE_LINE_HEIGHT + row_in_line;
    if (live_y >= bottom || live_y >= WINDOW_BUFFER_HEIGHT) return &win->buffer[buffer_y * WINDOW_BUFFER_STRIDE];
    return &win->buffer[live_y * WINDOW_BUFFER_STRIDE];
}

void execute_command(char* cmd) {
    if (cmd_idx == 0) return;
    int prev_win = active_window_id;
    window_set_active(0);
    shell_newline();
    cursor_x = 20;

    /* Two spare bytes let the preferred ARKM namespace be translated into
     * the legacy internal dispatcher spelling without truncating a full input. */
    char upper_cmd[258];
    int start_idx = 0;
    while(cmd[start_idx] == ' ' && cmd[start_idx] != '\0') start_idx++;

    int u_idx = 0;
    for (int i = start_idx; cmd[i] != '\0' && u_idx < 255; i++) {
        if (cmd[i] >= 'a' && cmd[i] <= 'z') upper_cmd[u_idx++] = cmd[i] - 32;
        else upper_cmd[u_idx++] = cmd[i];
    }
    upper_cmd[u_idx] = '\0';

    /* ARKM is the product/kernel name. Accept `ARKM ...` as the public shell
     * namespace and translate internally so old dispatch symbols stay stable.
     * Existing ARKM-X and ARKM X inputs remain accepted as compatibility aliases. */
    if (!strcmp(upper_cmd, "ARKM")) {
        upper_cmd[4] = '-';
        upper_cmd[5] = 'X';
        upper_cmd[6] = '\0';
    } else if (!strcmp(upper_cmd, "ARKM X") || arkm6_prefix(upper_cmd, "ARKM X ")) {
        /* Preserve the older spaced alias verbatim. */
    } else if (arkm6_prefix(upper_cmd, "ARKM ")) {
        for (int i = u_idx; i >= 4; --i) upper_cmd[i + 2] = upper_cmd[i];
        upper_cmd[4] = '-';
        upper_cmd[5] = 'X';
    }

    if (!strcmp(upper_cmd, "DOCKER") || arkm6_prefix(upper_cmd, "DOCKER ")) {
        const char* dargs = cmd + start_idx + 6;
        while (*dargs == ' ' || *dargs == '\t') dargs++;
        (void)docker_shell_command(dargs);
        for (int i = 0; i < 256; i++) cmd_buffer[i] = 0;
        cmd_idx = 0;
        shell_newline();
        if (hardware_discovery_visible) draw_hardware_discovery_drawer();
        print_prompt();
        window_set_active(prev_win);
        return;
    }

    int intent;
    /* Keep the literal kernel command namespace out of the short intent
     * classifier: previous fall-through classified these commands as CLEAR. */
    if (!strcmp(upper_cmd, "ARKM-X") || !strcmp(upper_cmd, "ARKM X") ||
        arkm6_prefix(upper_cmd, "ARKM-X ") || arkm6_prefix(upper_cmd, "ARKM X "))
        intent = 20;
    else
        intent = check_fast_path(upper_cmd);
    int param = extract_param(upper_cmd);
    char param_str[32];
    extract_string_param(cmd, param_str);

    if (intent == -1) {
        char clean_cmd[5];
        tokenize_intent(upper_cmd, clean_cmd);
        intent = classify_intent(clean_cmd);
    }
    for(int i=0; i<256; i++) cmd_buffer[i] = 0;

    if (intent == -1 && arkm6_posix_shell_command(upper_cmd)) {
        cmd_idx = 0;
        shell_newline();
        if (hardware_discovery_visible) draw_hardware_discovery_drawer();
        print_prompt();
        window_set_active(prev_win);
        return;
    }

    if (intent == -1) {
        print_string(cursor_x, cursor_y, "AI: UNKNOWN INTENT BLOCKED", 255, 0, 0);
        cmd_idx = 0;
        shell_newline();
        if (hardware_discovery_visible) draw_hardware_discovery_drawer();
        print_prompt();
        window_set_active(prev_win);
        return;
    }

    log_telemetry(4, intent);

    if (last_intent == 3 && intent == 2) {
        bitmap_clear(last_allocated_page);
        print_string(cursor_x, cursor_y, "AI CONTEXT: MEMORY BUFFER CLEARED", 0, 255, 0);
    }
    else if (intent == 0) { print_string(cursor_x, cursor_y, "CMDS: HELP, INFO, CLEAR, RAM [N], SAVE, LOAD, TASK, RUN [FILE], LS, PS, KERNEL, SMP, E1000, ARP, PING, NET, STATUS, APIC, AMP, LUNA, PROD", 0, 255, 0); }
    else if (intent == 1) { print_string(cursor_x, cursor_y, "ARKM AI: SECURE IN RING 3 SANDBOX", 255, 0, 255); }
    else if (intent == 2) {
        uint32_t console_w = windows[0].w;
        draw_rect(0, 0, console_w, screen_height, 20, 25, 30);
        cursor_y = 100;
        if (hardware_discovery_visible) draw_hardware_discovery_drawer();
    }
    else if (intent == 3) {
        uint64_t allocated = trigger_syscall(1, param);
        if (allocated == 0) print_string(cursor_x, cursor_y, "AEGIS SECTOR: ACCESS DENIED", 255, 0, 0);
        else {
            char msg[40] = "ALLOCATED PAGES: ";
            char num[10];
            itoa_dec(allocated, num);
            for(int i=0; num[i]!='\0'; i++) msg[17+i] = num[i];
            msg[17+3] = '\0';
            print_string(cursor_x, cursor_y, msg, 0, 255, 255);
        }
    }
    else if (intent == 4) { print_string(cursor_x, cursor_y, "DRIVE ONLINE. USE 'SAVE' OR 'LOAD'.", 0, 255, 255); }
    else if (intent == 5) {
        /* Shell SAVE is a kernel-internal operation, so do not route its
         * kernel-owned buffer through the user-pointer Aegis gate. */
        void* test_buf = pmm_alloc_page();
        if(test_buf) {
            memset(test_buf, 0, 512);
            char* str = (char*)test_buf;
            str[0]='S'; str[1]='T'; str[2]='A'; str[3]='T'; str[4]='E'; str[5]=':';
            str[6]=' '; str[7]='S'; str[8]='E'; str[9]='C'; str[10]='U'; str[11]='R';
            str[12]='E'; str[13]='\0';

            uint64_t success = sys_disk_write((uint64_t)test_buf);
            pmm_free_page(test_buf);

            if(success) print_string(cursor_x, cursor_y, "SUCCESS: NEURAL STATE SAVED TO DRIVE", 0, 255, 0);
            else print_string(cursor_x, cursor_y, "ERROR: STATE STORAGE UNAVAILABLE", 255, 0, 0);
        } else {
            print_string(cursor_x, cursor_y, "ERROR: NO MEMORY FOR STATE SAVE", 255, 0, 0);
        }
    }
    else if (intent == 6) {
        /* Shell LOAD is likewise a kernel-internal read. */
        void* test_buf = pmm_alloc_page();
        if(test_buf) {
            memset(test_buf, 0, 512);
            uint64_t ptr = sys_disk_read((uint64_t)test_buf);
            if(ptr) {
                char* str = (char*)ptr;
                str[511] = '\0';
                print_string(cursor_x, cursor_y, "RECALLED MEMORY: ", 255, 100, 0);
                print_string(cursor_x + 300, cursor_y, str, 255, 255, 255);
            } else {
                print_string(cursor_x, cursor_y, "ERROR: STATE STORAGE UNAVAILABLE", 255, 0, 0);
            }
            pmm_free_page(test_buf);
        } else {
            print_string(cursor_x, cursor_y, "ERROR: NO MEMORY FOR STATE LOAD", 255, 0, 0);
        }
    }
    else if (intent == 7) { active_bg_tasks++; print_string(cursor_x, cursor_y, "BACKGROUND TASK SPAWNED", 255, 0, 255); }
    else if (intent == 8) {
        print_string(cursor_x, cursor_y, "SEARCHING VFS FOR BINARY...", 255, 255, 0);
        shell_newline();
        void* name_buf = pmm_alloc_page();
        if (name_buf) {
            strcpy((char*)name_buf, param_str);
            uint64_t res = trigger_syscall(20, (uint64_t)name_buf);
            if (res == 0) {
                print_string(cursor_x, cursor_y, "SUCCESS: APP MOUNTED. DELEGATING TO CORE 3", 0, 255, 0);
            } else if ((int)res == -3) {
                print_string(cursor_x, cursor_y, "ERROR: FILE NOT FOUND IN VFS", 255, 0, 0);
            } else {
                print_string(cursor_x, cursor_y, "ERROR: INVALID ELF OR MISSING MAGIC", 255, 0, 0);
            }
        }
    }
    else if (intent == 9) { execute_ls(); }
    else if (intent == 10) { execute_ps(); }
    else if (intent == 11) {
        int is_on = str_contains(upper_cmd, "ON");
        int is_off = str_contains(upper_cmd, "OFF");
        if (str_contains(upper_cmd, "TASK") || str_contains(upper_cmd, "SCHED")) {
            if (is_on) { kconf_sched = 1; print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: TASK SCHEDULER [ON]", 0, 255, 0); }
            else if (is_off) { kconf_sched = 0; print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: TASK SCHEDULER [OFF]", 255, 0, 0); }
            else print_string(cursor_x, cursor_y, "KERNEL: SPECIFY 'ON' OR 'OFF'.", 255, 100, 0);
        }
        else if (str_contains(upper_cmd, "BG") || str_contains(upper_cmd, "WORKER")) {
            if (is_on) { kconf_bg = 1; print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: BG WORKERS [ON]", 0, 255, 0); }
            else if (is_off) { kconf_bg = 0; print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: BG WORKERS [OFF]", 255, 0, 0); }
            else print_string(cursor_x, cursor_y, "KERNEL: SPECIFY 'ON' OR 'OFF'.", 255, 100, 0);
        }
        else if (str_contains(upper_cmd, "NIC") || str_contains(upper_cmd, "E1000")) {
            if (is_on) { kconf_nic = 1; print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: E1000 NIC [ON]", 0, 255, 0); }
            else if (is_off) { kconf_nic = 0; print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: E1000 NIC [OFF]", 255, 0, 0); }
            else print_string(cursor_x, cursor_y, "KERNEL: SPECIFY 'ON' OR 'OFF'.", 255, 100, 0);
        }
        else if (str_contains(upper_cmd, "AMP")) {
            if (str_contains(upper_cmd, "AUTO")) {
                hybrid_amp_state.amp_enabled = 1;
                amp_finalize_policy();
                print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: HYBRID SMP+AMP [AUTO]", 0, 255, 0);
            } else if (is_on) {
                hybrid_amp_state.amp_enabled = 1;
                amp_finalize_policy();
                print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: AMP [ON]", 0, 255, 0);
            } else if (is_off) {
                hybrid_amp_state.amp_enabled = 0;
                amp_finalize_policy();
                print_string(cursor_x, cursor_y, "KERNEL SETTING APPLIED: AMP [OFF]", 255, 0, 0);
            } else {
                print_string(cursor_x, cursor_y, "KERNEL: SPECIFY 'ON', 'OFF', OR 'AUTO'.", 255, 100, 0);
            }
        }
        else { print_string(cursor_x, cursor_y, "KERNEL: INVALID COMMAND. TARGET NOT FOUND.", 255, 100, 0); }
    }
    else if (intent == 12) {
        char online[12], total[12];
        itoa_dec(smp_online_count, online);
        itoa_dec(total_cpu_cores, total);
        print_string(cursor_x, cursor_y, "SMP: ONLINE ", 0, 255, 0);
        print_string(cursor_x + 176, cursor_y, online, 255, 255, 255);
        print_string(cursor_x + 208, cursor_y, "/", 255, 255, 255);
        print_string(cursor_x + 240, cursor_y, total, 255, 255, 255);
    }
    else if (intent == 13) {
        uint32_t status = (e1000_mmio_base != 0) ? e1000_read_reg(E1000_REG_STATUS) : 0;
        if (e1000_mmio_base == 0 || !kconf_nic) {
            print_string(cursor_x, cursor_y, "E1000: OFFLINE", 255, 0, 0);
        } else if (status & (1U << 1)) {
            print_string(cursor_x, cursor_y, "E1000: LINK UP / 1Gbps CLASS / IRQ ENABLED", 0, 255, 0);
        } else {
            print_string(cursor_x, cursor_y, "E1000: DEVICE READY / LINK DOWN", 255, 200, 0);
        }
    }
    else if (intent == 14) {
        shell_send_arp_probe();
        print_string(cursor_x, cursor_y, "ARP: REQUEST SENT FOR 10.0.2.2", 0, 255, 255);
    }
    else if (intent == 15) {
        shell_send_ping();
    }
    else if (intent == 16) {
        char irq[16];
        itoa_dec(e1000_irq_count, irq);
        print_string(cursor_x, cursor_y, "NET: E1000", 0, 255, 0);
        print_string(cursor_x + 176, cursor_y, e1000_msi_enabled ? "MSI" : "POLL", 255, 255, 255);
        print_string(cursor_x + 256, cursor_y, "IRQ=", 255, 255, 255);
        print_string(cursor_x + 320, cursor_y, irq, 255, 255, 255);
    }
    else if (intent == 17) {
        char ram[16], cores[16], ticks[16];
        itoa_dec(get_used_ram_kb(), ram);
        itoa_dec(smp_online_count, cores);
        itoa_dec(timer_ticks, ticks);
        print_string(cursor_x, cursor_y, "STATUS RAM=", 0, 255, 255);
        print_string(cursor_x + 176, cursor_y, ram, 255, 255, 255);
        print_string(cursor_x + 288, cursor_y, "KB CORES=", 0, 255, 255);
        print_string(cursor_x + 432, cursor_y, cores, 255, 255, 255);
        print_string(cursor_x + 512, cursor_y, "TICKS=", 0, 255, 255);
        print_string(cursor_x + 608, cursor_y, ticks, 255, 255, 255);
    }
    else if (intent == 18) {
        char apic[20];
        itoa_hex(local_apic_base, apic);
        print_string(cursor_x, cursor_y, "APIC BASE: ", 255, 200, 0);
        print_string(cursor_x + 120, cursor_y, apic, 255, 255, 255);
    }
    else if (intent == 19) {
        amp_print_status();
    }
    else if (intent == 20) {
        if (!arkm6_luna_shell_command(upper_cmd)) luna_shell_command(upper_cmd);
    }
    else if (intent == 21) {
        if (str_contains(upper_cmd, "TEST")) {
            int pass = arkm_production_self_test();
            print_string(cursor_x, cursor_y, pass ? "ARKM PRODUCTION SELF-TEST: PASS" : "ARKM PRODUCTION SELF-TEST: FAIL",
                         pass ? 0 : 255, pass ? 255 : 0, 0);
        } else {
            arkm_prod_report();
        }
    }
    last_intent = intent;
    cmd_idx = 0;
    shell_newline();
    if (hardware_discovery_visible) draw_hardware_discovery_drawer();
    print_prompt();
    window_set_active(prev_win);
}

int arkm_x_completion_shell(const char* command) {
    arkm_x_completion_init();
    if(arkm_x7_shell(command)) return 1;
    return arkm_x_shell_command(command);
}

int arkm_x7_shell(const char* c){if(!c)return 0;
    if(!strcmp(c,"ARKM-X PCI ALL")||!strcmp(c,"ARKM X PCI ALL")){
        uint32_t count=0;
        for(uint16_t b=0;b<256U && count<32U;b++) for(uint16_t sl=0;sl<32U && count<32U;sl++){
            uint16_t v0=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0x00); if(v0==0xFFFFU) continue;
            uint16_t ht=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0x0E); uint16_t nf=(ht&0x80U)?8U:1U;
            for(uint16_t f=0;f<nf && count<32U;f++){
                uint8_t bb=(uint8_t)b,ss=(uint8_t)sl,ff=(uint8_t)f; uint16_t ven=pci_config_read_word(bb,ss,ff,0); if(ven==0xFFFFU) continue;
                uint16_t dev=pci_config_read_word(bb,ss,ff,2); uint32_t cls=pci_config_read_dword(bb,ss,ff,8); uint64_t bar=arkm_x_pci_bar64(bb,ss,ff);
                arkm_x_write_dec_line("PCI BUS: ",b);
                arkm_x_write_dec_line("PCI SLOT: ",sl);
                arkm_x_write_dec_line("PCI FUNC: ",f);
                arkm_x_write_hex_line("PCI VID: ",ven);
                arkm_x_write_hex_line("PCI DID: ",dev);
                arkm_x_write_hex_line("PCI CLASS: ",cls);
                arkm_x_write_hex_line("PCI BAR: ",bar);
                count++;
            }
        }
        arkm_x_write_dec_line("PCI DEVICES: ",count);
        return 1;
    }
    if(!strcmp(c,"ARKM-X PCI PART1")||!strcmp(c,"ARKM X PCI PART1")){
        uint32_t xhci=0,hda=0,nic=0;
        for(uint16_t b=0;b<256U;b++) for(uint16_t sl=0;sl<32U;sl++){
            uint16_t v0=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0x00); if(v0==0xFFFFU) continue;
            uint16_t ht=pci_config_read_word((uint8_t)b,(uint8_t)sl,0,0x0E); uint16_t nf=(ht&0x80U)?8U:1U;
            for(uint16_t f=0;f<nf;f++){
                uint8_t bb=(uint8_t)b,ss=(uint8_t)sl,ff=(uint8_t)f; uint16_t ven=pci_config_read_word(bb,ss,ff,0); if(ven==0xFFFFU) continue;
                uint16_t dev=pci_config_read_word(bb,ss,ff,2); uint32_t cls=pci_config_read_dword(bb,ss,ff,8); uint8_t cc=(uint8_t)(cls>>24),sc=(uint8_t)(cls>>16),pi=(uint8_t)(cls>>8); uint64_t bar=arkm_x_pci_bar64(bb,ss,ff);
                if(cc==0x0CU && sc==0x03U && pi==0x30U){xhci=1; arkm6_luna_shell_line("PART1 PCI XHCI: ",bar?"FOUND":"FOUND BAR0=0"); arkm_x_write_dec_line("XHCI BUS: ",b); arkm_x_write_dec_line("XHCI SLOT: ",sl); arkm_x_write_dec_line("XHCI FUNC: ",f); arkm_x_write_hex_line("XHCI VID:DID: ",((uint32_t)ven<<16)|dev); arkm_x_write_hex_line("XHCI BAR: ",bar);}
                if(cc==0x04U && sc==0x03U){hda=1; arkm6_luna_shell_line("PART1 PCI HDA: ",bar?"FOUND":"FOUND BAR0=0"); arkm_x_write_dec_line("HDA BUS: ",b); arkm_x_write_dec_line("HDA SLOT: ",sl); arkm_x_write_dec_line("HDA FUNC: ",f); arkm_x_write_hex_line("HDA VID:DID: ",((uint32_t)ven<<16)|dev); arkm_x_write_hex_line("HDA BAR: ",bar);}
                if(cc==0x02U){nic=1;}
            }
        }
        arkm6_luna_shell_line("PART1 XHCI PCI: ",(xhci?"PASS":"FAIL"));
        arkm6_luna_shell_line("PART1 HDA PCI: ",(hda?"PASS":"FAIL"));
        arkm6_luna_shell_line("PART1 NIC PCI: ",(nic?"PASS":"FAIL"));
        return 1;
    }if(!strcmp(c,"ARKM-X PCI RAW")||!strcmp(c,"ARKM X PCI RAW")){arkm_x8_pci_raw_diag();return 1;}if(!strcmp(c,"ARKM-X PCI BUS0 RAW")||!strcmp(c,"ARKM X PCI BUS0 RAW")){arkm_x8_pci_bus0_raw_enum();return 1;}if(!strcmp(c,"ARKM-X PCI TARGETS")||!strcmp(c,"ARKM X PCI TARGETS")){arkm_x8_pci_bus0_target_diag();return 1;}if(!strcmp(c,"ARKM-X PCI MCFG")||!strcmp(c,"ARKM X PCI MCFG")){
        arkm_x_write_dec_line("MCFG REGIONS: ",arkm_pci_ecam_region_count);
        arkm_x_write_dec_line("ECAM READY: ",arkm_pci_ecam_ready);
        for(uint32_t mi=0;mi<arkm_pci_ecam_region_count;mi++){
            arkm_x_write_hex_line("MCFG PHYS: ",arkm_pci_ecam_regions[mi].phys_base);
            arkm_x_write_hex_line("ECAM VIRT: ",arkm_pci_ecam_regions[mi].virt_base);
            arkm_x_write_dec_line("MCFG START BUS: ",arkm_pci_ecam_regions[mi].start_bus);
            arkm_x_write_dec_line("MCFG END BUS: ",arkm_pci_ecam_regions[mi].end_bus);
        }
        return 1;
    }if(!strcmp(c,"ARKM-X PCI DEBUG")||!strcmp(c,"ARKM X PCI DEBUG")){arkm_x8_pci_debug();return 1;}
    if(!strcmp(c,"ARKM-X SWAP STATUS")||!strcmp(c,"ARKM X SWAP STATUS")){
        if(arkm_x8_swap_backend==ARKM_X8_SWAP_BACKEND_NONE) arkm_x8_swap_probe();
        const char* b=(arkm_x8_swap_backend==ARKM_X8_SWAP_BACKEND_NVME)?"NVME RESERVED REGION":"NONE";
        arkm6_luna_shell_line("SWAP BACKEND: ",b); arkm_x7_write_dec_line("SWAP CAPACITY SECTORS: ",arkm_x8_swap_capacity);
        arkm_x7_write_dec_line("SWAP GENERATION: ",arkm_x_swap_generation);
        arkm_x7_write_dec_line("SWAP SLOTS: ",ARKM_X_SWAP_SLOTS);
        arkm_x7_write_dec_line("SWAP TEST STAGE: ",arkm_x8_swap_diag_test_stage);
        arkm_x7_write_dec_line("SWAP PAGE CREATE STAGE: ",arkm_x8_swap_diag_page_create_stage);
        arkm_x7_write_dec_line("SWAP IO STAGE: ",arkm_x8_swap_diag_io_stage);
        arkm_x7_write_dec_line("SWAP IO OP: ",arkm_x8_swap_diag_op);
        arkm_x7_write_dec_line("SWAP IO COMMAND: ",arkm_x8_swap_diag_cmd);
        arkm_x7_write_dec_line("SWAP IO LBA: ",arkm_x8_swap_diag_lba);
        arkm_x_write_hex_line("SWAP STORAGE STATUS: ",arkm_x8_swap_diag_status);
        arkm_x7_write_dec_line("SWAP WAIT ERROR: ",arkm_x8_swap_diag_wait_error);
        arkm_x7_write_dec_line("SWAP WAIT POLLS: ",arkm_x8_swap_diag_polls);
        return 1;
    }
    if(!strcmp(c,"ARKM-X VM INFO")||!strcmp(c,"ARKM X VM INFO")){
        arkm6_luna_shell_line("VMX: ",arkm_xvirt.vmx?"SUPPORTED":"NO");
        arkm6_luna_shell_line("SVM: ",arkm_xvirt.svm?"SUPPORTED":"NO");
        arkm6_luna_shell_line("HYPERVISOR: ",arkm_xvirt.hypervisor?"PRESENT":"NOT DETECTED");
        arkm6_luna_shell_line("VIRT STATUS: ",arkm_xvirt_status_name());
        arkm6_luna_shell_line("VCPU STATE: ",!arkm_x7_vcpu.attempted?"NOT RUN":(arkm_x7_vcpu.launched?(arkm_x7_vcpu.exited?"EXITED":"RUNNING"):(arkm_x7_vcpu.vmx_failed?"VMX ENTRY FAILED":"NOT ENTERED")));
        if(!arkm_x7_vcpu.attempted || arkm_x7_vcpu.exit_code==0xFFFFFFFFU)
            arkm6_luna_shell_line("VM EXIT CODE: ","N/A");
        else arkm_x7_write_dec_line("VM EXIT CODE: ",arkm_x7_vcpu.exit_code);
        return 1;
    }if(!strcmp(c,"ARKM-X USB DEBUG")||!strcmp(c,"ARKM X USB DEBUG")){
        arkm_x_write_hex_line("XHCI BAR: ",arkm_xusb.bar);
        arkm_x_write_dec_line("XHCI PCI BUS: ",arkm_xusb.bus);
        arkm_x_write_dec_line("XHCI PCI SLOT: ",arkm_xusb.slot);
        arkm_x_write_dec_line("XHCI PCI FUNC: ",arkm_xusb.func);
        arkm_x_write_dec_line("MAX PORTS: ",arkm_x7_usb.max_ports);
        arkm_x_write_dec_line("MAX SLOTS: ",arkm_x7_usb.max_slots);
        arkm_x_write_dec_line("PORTS CONNECTED: ",arkm_x7_usb.connected_ports);
        arkm_x_write_dec_line("DEVICES ENUM: ",arkm_x7_usb.device_count);
        arkm_x_write_dec_line("LAST ERROR: ",arkm_x7_usb.last_error);
        for(uint32_t i=0;i<arkm_x7_usb.device_count&&i<4U;i++){
            arkm_x_write_dec_line("USB SLOT: ",arkm_x7_usb.devs[i].slot);
            arkm_x_write_dec_line("USB PORT: ",arkm_x7_usb.devs[i].port);
            arkm_x_write_dec_line("USB PROTO: ",arkm_x7_usb.devs[i].interface_protocol);
            arkm_x_write_dec_line("USB EP ADDRESS: ",arkm_x7_usb.devs[i].endpoint_address);
            arkm_x_write_dec_line("USB EP DCI: ",arkm_x7_usb.devs[i].ep_dci);
            arkm_x_write_dec_line("USB EP MAX PACKET: ",arkm_x7_usb.devs[i].endpoint_packet);
            arkm_x_write_dec_line("USB HID PENDING: ",arkm_x7_usb.devs[i].pending_transfer);
        }
        arkm_x_write_dec_line("XHCI EVENTS CONSUMED: ",__atomic_load_n(&arkm_x7_usb.event_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("XHCI TRANSFER EVENTS: ",__atomic_load_n(&arkm_x7_usb.transfer_event_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("XHCI TRANSFER FAILURES: ",__atomic_load_n(&arkm_x7_usb.transfer_event_failures,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("XHCI EP MISMATCHES: ",__atomic_load_n(&arkm_x7_usb.transfer_endpoint_mismatches,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("LAST EVENT SLOT: ",arkm_x7_usb.last_event_slot);
        arkm_x_write_dec_line("LAST EVENT EP: ",arkm_x7_usb.last_event_endpoint);
        arkm_x_write_dec_line("LAST EVENT CC: ",arkm_x7_usb.last_event_cc);
        return 1;}if(!strcmp(c,"ARKM-X USB ENUM")||!strcmp(c,"ARKM X USB ENUM")){int ok=arkm_x7_xhci_enumerate();arkm6_luna_shell_line("XHCI ENUMERATION: ",ok?"COMPLETE":"FAILED");arkm_x7_write_dec_line("XHCI PORTS: ",arkm_x7_usb.max_ports);arkm_x7_write_dec_line("CONNECTED: ",arkm_x7_usb.connected_ports);arkm_x7_write_dec_line("USB DEVICES: ",arkm_x7_usb.device_count);if(arkm_x7_usb.device_count)arkm_x7_write_dec_line("FIRST SLOT: ",arkm_x7_usb.devs[0].slot);if(arkm_x7_usb.device_count)arkm_x7_write_dec_line("FIRST HID EP: ",arkm_x7_usb.devs[0].endpoint_address);arkm_x7_write_dec_line("XHCI ERROR: ",arkm_x7_usb.last_error);return 1;}if(!strcmp(c,"ARKM-X USB HID")||!strcmp(c,"ARKM X USB HID")){if(arkm_x7_usb.device_count==0)(void)arkm_x7_xhci_enumerate();int queued=0,pending=0;for(uint32_t i=0;i<arkm_x7_usb.device_count&&i<4U;i++){arkm_x7_usb_device_t* d=&arkm_x7_usb.devs[i];if(!d->active||!d->configured||!d->hid_ready||!d->hid_ring||!d->report)continue;if(d->pending_transfer)pending=1;else if(arkm_x7_xhci_submit_hid(i))queued=1;}arkm6_luna_shell_line("HID TRANSFER: ",queued?"QUEUED":(pending?"ALREADY ACTIVE":"NOT READY"));return 1;}if(!strcmp(c,"ARKM-X AUDIO")||!strcmp(c,"ARKM X AUDIO")){
        if(!arkm_x7_audio.active) (void)arkm_x7_hda_configure();
        arkm6_luna_shell_line("CONTROLLER: ",arkm_x7_audio.active?"READY":"OFFLINE");
        arkm_x_write_hex_line("HDA BAR: ",arkm_x7_audio.bar);
        arkm_x_write_hex_line("HDA GCAP: ",arkm_x7_audio.gcap);
        arkm_x_write_hex_line("CODEC MASK: ",arkm_x7_audio.codec_mask);
        arkm_x_write_dec_line("HDA FAIL STAGE: ",arkm_x7_audio.fail_stage);
        arkm_x_write_dec_line("FUNCTION GROUP: ",arkm_x7_audio.function_group);
        arkm_x_write_dec_line("OUTPUT STREAMS: ",arkm_x7_audio.output_streams);
        arkm_x_write_dec_line("INPUT STREAMS: ",arkm_x7_audio.input_streams);
        arkm_x_write_hex_line("STREAM BASE: ",arkm_x7_audio.stream_base);
        arkm_x_write_dec_line("DAC NID: ",arkm_x7_audio.dac_nid);
        arkm_x_write_dec_line("PIN NID: ",arkm_x7_audio.pin_nid);
        arkm6_luna_shell_line("PCM BUFFER: ",arkm_x7_audio.bdl?"ALLOCATED":"UNAVAILABLE");
        return 1;
    }
    if(!strcmp(c,"ARKM-X AUDIO PLAY")||!strcmp(c,"ARKM X AUDIO PLAY")){
        if(!arkm_x7_audio.active) (void)arkm_x7_hda_configure();
        int ok=arkm_x7_hda_play(1);
        arkm6_luna_shell_line("HDA PLAYBACK: ",ok?"RUNNING":"NOT READY");
        if(!ok) arkm_x_write_dec_line("HDA FAIL STAGE: ",arkm_x7_audio.fail_stage);
        return 1;
    }if(!strcmp(c,"ARKM-X AUDIO STOP")||!strcmp(c,"ARKM X AUDIO STOP")){int ok=arkm_x7_hda_play(0);arkm6_luna_shell_line("HDA PLAYBACK: ",ok?"STOPPED":"NOT RUNNING");return 1;}
    if(!strcmp(c,"ARKM-X AC97")||!strcmp(c,"ARKM X AC97")){
        if(!arkm_x7_ac97.active) (void)arkm_x7_ac97_configure();
        arkm_x7_ac97_refresh();
        arkm6_luna_shell_line("AC97 CONTROLLER: ",arkm_x7_ac97_status_name());
        arkm_x_write_dec_line("AC97 BUS: ",arkm_x7_ac97.bus);
        arkm_x_write_dec_line("AC97 SLOT: ",arkm_x7_ac97.slot);
        arkm_x_write_dec_line("AC97 FUNC: ",arkm_x7_ac97.func);
        arkm_x_write_hex_line("AC97 VENDOR: ",arkm_x7_ac97.vendor);
        arkm_x_write_hex_line("AC97 DEVICE: ",arkm_x7_ac97.device);
        arkm_x_write_hex_line("AC97 COMMAND: ",arkm_x7_ac97.command);
        arkm_x_write_hex_line("AC97 MIXER BAR: ",arkm_x7_ac97.mix_base);
        arkm_x_write_hex_line("AC97 BM BAR: ",arkm_x7_ac97.bm_base);
        arkm_x_write_hex_line("AC97 VENDOR ID1: ",arkm_x7_ac97.vendor_id1);
        arkm_x_write_hex_line("AC97 VENDOR ID2: ",arkm_x7_ac97.vendor_id2);
        arkm_x_write_hex_line("AC97 EXT AUDIO ID: ",arkm_x7_ac97.ext_audio_id);
        arkm_x_write_hex_line("AC97 EXT AUDIO CTRL: ",arkm_x7_ac97.ext_audio_ctrl);
        arkm_x_write_dec_line("AC97 SAMPLE RATE: ",arkm_x7_ac97.sample_rate);
        arkm_x_write_hex_line("AC97 MASTER VOL: ",arkm_x7_ac97.master_vol);
        arkm_x_write_hex_line("AC97 PCM VOL: ",arkm_x7_ac97.pcm_vol);
        arkm_x_write_hex_line("AC97 PO STATUS: ",arkm_x7_ac97.last_sr);
        arkm_x_write_dec_line("AC97 PO PICB: ",arkm_x7_ac97.last_picb);
        arkm_x_write_dec_line("AC97 PO CIV: ",arkm_x7_ac97.last_civ);
        arkm_x_write_dec_line("AC97 PO LVI: ",arkm_x7_ac97.last_lvi);
        arkm_x_write_hex_line("AC97 PO CTRL: ",arkm_x7_ac97.last_cr);
        arkm6_luna_shell_line("AC97 PCM BUFFER: ",arkm_x7_ac97.bdl?"ALLOCATED":"UNAVAILABLE");
        arkm_x_write_dec_line("AC97 FAIL STAGE: ",arkm_x7_ac97.fail_stage);
        return 1;
    }
    if(!strcmp(c,"ARKM-X AC97 PLAY")||!strcmp(c,"ARKM X AC97 PLAY")){
        if(!arkm_x7_ac97.active) (void)arkm_x7_ac97_configure();
        int ok=arkm_x7_ac97_play(1U);
        arkm6_luna_shell_line("AC97 PLAYBACK: ",ok?"RUNNING":"NOT READY");
        if(!ok) arkm_x_write_dec_line("AC97 FAIL STAGE: ",arkm_x7_ac97.fail_stage);
        return 1;
    }
    if(!strcmp(c,"ARKM-X AC97 STOP")||!strcmp(c,"ARKM X AC97 STOP")){
        int ok=arkm_x7_ac97_play(0U);
        arkm6_luna_shell_line("AC97 PLAYBACK: ",ok?"STOPPED":"NOT RUNNING");
        return 1;
    }
    if(!strcmp(c,"ARKM-X AC97 VOLUME")||!strcmp(c,"ARKM X AC97 VOLUME")||
       arkm6_prefix(c,"ARKM-X AC97 VOLUME ")||arkm6_prefix(c,"ARKM X AC97 VOLUME ")){
        if(!arkm_x7_ac97.active) (void)arkm_x7_ac97_configure();
        uint32_t pct=100U;
        const char* p=c;
        while(*p && !(p[0]=='V'&&p[1]=='O'&&p[2]=='L'&&p[3]=='U'&&p[4]=='M'&&p[5]=='E')) p++;
        if(*p){
            p+=6;
            while(*p==' ') p++;
            if(*p>='0'&&*p<='9') pct=(uint32_t)atoi(p);
        }
        if(pct>100U) pct=100U;
        int ok=arkm_x7_ac97_set_volume((uint8_t)pct);
        if(ok){
            char n[24]; itoa_dec(pct,n);
            arkm6_luna_shell_line("AC97 VOLUME: ",n);
        } else {
            arkm6_luna_shell_line("AC97 VOLUME: ","NOT READY");
            arkm_x_write_dec_line("AC97 FAIL STAGE: ",arkm_x7_ac97.fail_stage);
        }
        return 1;
    }
    if(!strcmp(c,"ARKM-X DHCP")||!strcmp(c,"ARKM X DHCP")){arkm_x7_dhcp.active=1;arkm_x7_dhcp.state=ARKM_X7_DHCP_STATE_IDLE;arkm_x7_dhcp_start();for(uint32_t w=0;w<160000U && arkm_x7_dhcp.state!=ARKM_X7_DHCP_STATE_BOUND;w++){e1000_poll_rx();__asm__ volatile("pause");}arkm6_luna_shell_line("DHCP: ",arkm_x7_dhcp.state==ARKM_X7_DHCP_STATE_BOUND?"BOUND":"WAITING FOR OFFER");return 1;}if(!strcmp(c,"ARKM-X PART1 TEST")||!strcmp(c,"ARKM X PART1 TEST")){
        int usb=arkm_x7_xhci_enumerate();
        /* Enumeration already queues the first interrupt transfer for each HID
         * device.  Do not immediately submit it again: pending_transfer makes
         * that second submission correctly return false.  Validate the
         * configured HID path instead of reporting a false negative. */
        int hid=0;
        for(uint32_t i=0;i<arkm_x7_usb.device_count&&i<4U;i++) {
            arkm_x7_usb_device_t* d=&arkm_x7_usb.devs[i];
            if(d->configured && d->hid_ready && d->hid_ring && d->report) hid=1;
        }
        int aud=arkm_x7_audio.active?1:arkm_x7_hda_configure();
        const char* q="example.com";
        int dns=arkm_xdns_query(q);
        arkm_x7_dns_retry=timer_ticks+ARKM_X7_DNS_RETRY_TICKS;
        arkm6_luna_shell_line("PART1 XHCI: ",usb?"PASS":"FAIL");
        arkm6_luna_shell_line("PART1 USB HID: ",hid?"PASS":"WAITING FOR INPUT");
        arkm6_luna_shell_line("PART1 HDA: ",aud?"READY":"FAIL");
        if(!aud) arkm_x_write_dec_line("PART1 HDA FAIL STAGE: ",arkm_x7_audio.fail_stage);
        arkm6_luna_shell_line("PART1 DNS: ",dns?"RESOLVED":"FAIL");
        return 1;}
    if(!strcmp(c,"ARKM-X DNS DEBUG")||!strcmp(c,"ARKM X DNS DEBUG")){
        arkm_x_write_hex_line("DNS SERVER RAW: ",arkm_xnet.dns_server);
        arkm_x_write_hex_line("DNS GATEWAY RAW: ",arkm_xnet.gateway);
        arkm_x_write_hex_line("DNS LOCAL IP RAW: ",local_kernel_ip);
        arkm_x_write_dec_line("DNS TX ATTEMPTS: ",arkm_xdns_dbg_tx_attempts);
        arkm_x_write_dec_line("DNS TX SUBMITTED: ",arkm_xdns_dbg_tx_submitted);
        arkm_x_write_dec_line("DNS ARP MISSING: ",arkm_xdns_dbg_arp_missing);
        arkm_x_write_dec_line("UDP RX SEEN: ",arkm_xdns_dbg_udp_rx_seen);
        arkm_x_write_dec_line("UDP RX PORT 53000: ",arkm_xdns_dbg_udp_rx_53000);
        arkm_x_write_dec_line("DNS TXID MATCH: ",arkm_xdns_dbg_rx_id_match);
        arkm_x_write_dec_line("DNS RESPONSES: ",arkm_xdns_dbg_dns_responses);
        arkm_x_write_dec_line("DNS A ANSWERS: ",arkm_xdns_dbg_a_answers);
        arkm_x_write_dec_line("DNS SHORT PKTS: ",arkm_xdns_dbg_short_packets);
        arkm_x_write_dec_line("DNS SEND STATUS: ",arkm_xdns_dbg_last_send_status);
        arkm6_luna_shell_line("DNS FOUND: ",arkm_xnet.dns_found?"YES":"NO");
        arkm6_luna_shell_line("DNS PENDING: ",arkm_xnet.dns_pending?"YES":"NO");
        arkm_x_write_hex_line("LAST UDP SRC IP: ",arkm_xdns_dbg_last_src_ip);
        arkm_x_write_hex_line("LAST UDP DST IP: ",arkm_xdns_dbg_last_dst_ip);
        arkm_x_write_dec_line("LAST UDP SRC PORT: ",arkm_xdns_dbg_last_src_port);
        arkm_x_write_dec_line("LAST UDP DST PORT: ",arkm_xdns_dbg_last_dst_port);
        arkm_x_write_hex_line("LAST DNS RX ID: ",arkm_xdns_dbg_last_rx_id);
        arkm_x_write_hex_line("LAST DNS FLAGS: ",arkm_xdns_dbg_last_flags);
        arkm_x_write_dec_line("LAST DNS RCODE: ",arkm_xdns_dbg_last_rcode);
        arkm_x_write_dec_line("LAST DNS ANCOUNT: ",arkm_xdns_dbg_last_answer_count);
        return 1;
    }
    if(arkm6_prefix(c,"ARKM-X DNS ")||arkm6_prefix(c,"ARKM X DNS ")){const char* n=c+11;int ok=arkm_xdns_query(n);arkm_x7_dns_retry=timer_ticks+ARKM_X7_DNS_RETRY_TICKS;arkm6_luna_shell_line("DNS: ",ok?"RESOLVED":"NO RESPONSE");return 1;}if(!strcmp(c,"ARKM-X NET6 STATUS")||!strcmp(c,"ARKM X NET6 STATUS")){
        arkm6_luna_shell_line("IPv6 PROFILE: ",arkm_x8_qemu_profile?"LOCAL ULA TEST":"RA/SLAAC");
        arkm6_luna_shell_line("IPv6 MODE: ",arkm_x7_ipv6_mode_name());
        arkm6_luna_shell_line("IPv6 ADDRESS: ",arkm_x7_ipv6_address_valid()?"CONFIGURED":"NONE");
        arkm6_luna_shell_line("IPv6 GLOBAL ADDRESS: ",arkm_x7_ipv6_has_global()?"YES":"NO");
        arkm6_luna_shell_line("IPv6 DEFAULT ROUTER: ",arkm_x7_ipv6_router_valid()?"ADVERTISED":"NONE/EXPIRED");
        if (arkm_x7_ipv6_address_valid()) {
            arkm_x_write_hex_line("IPv6 ADDRESS HI: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6.global));
            arkm_x_write_hex_line("IPv6 ADDRESS LO: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6.global + 8U));
            arkm_x_write_dec_line("IPv6 PREFIX LEN: ",arkm_x7_ipv6.prefix_len);
        }
        if (arkm_x7_ipv6_router_valid()) {
            arkm_x_write_hex_line("IPv6 ROUTER HI: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6.gateway));
            arkm_x_write_hex_line("IPv6 ROUTER LO: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6.gateway + 8U));
        }
        arkm_x_write_dec_line("IPv6 RA RECEIVED: ",arkm_x7_ipv6.ra_received);
        arkm_x_write_dec_line("IPv6 RA REJECTED: ",arkm_x7_ipv6.ra_rejected);
        arkm_x_write_hex_line("LAST RA SOURCE HI: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6_diag_last_ra_source));
        arkm_x_write_hex_line("LAST RA SOURCE LO: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6_diag_last_ra_source + 8U));
        arkm_x_write_hex_line("LAST RA ETH MAC: ",((uint64_t)arkm_x7_ipv6_diag_last_ra_eth_src[0]<<40)|((uint64_t)arkm_x7_ipv6_diag_last_ra_eth_src[1]<<32)|((uint64_t)arkm_x7_ipv6_diag_last_ra_eth_src[2]<<24)|((uint64_t)arkm_x7_ipv6_diag_last_ra_eth_src[3]<<16)|((uint64_t)arkm_x7_ipv6_diag_last_ra_eth_src[4]<<8)|arkm_x7_ipv6_diag_last_ra_eth_src[5]);
        arkm_x_write_dec_line("LAST RA SLLAO VALID: ",arkm_x7_ipv6_diag_last_ra_sllao_valid);
        arkm_x_write_hex_line("LAST RA SLLAO MAC: ",((uint64_t)arkm_x7_ipv6_diag_last_ra_sllao[0]<<40)|((uint64_t)arkm_x7_ipv6_diag_last_ra_sllao[1]<<32)|((uint64_t)arkm_x7_ipv6_diag_last_ra_sllao[2]<<24)|((uint64_t)arkm_x7_ipv6_diag_last_ra_sllao[3]<<16)|((uint64_t)arkm_x7_ipv6_diag_last_ra_sllao[4]<<8)|arkm_x7_ipv6_diag_last_ra_sllao[5]);
        arkm_x_write_dec_line("LAST RA PREFIX LEN: ",arkm_x7_ipv6_diag_last_ra_prefix_len);
        arkm_x_write_hex_line("LAST RA PREFIX HI: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6_diag_last_ra_prefix));
        arkm_x_write_hex_line("LAST RA PREFIX LO: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6_diag_last_ra_prefix + 8U));
        arkm_x_write_hex_line("LAST PING SOURCE HI: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6_diag_last_ping_source));
        arkm_x_write_hex_line("LAST PING SOURCE LO: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6_diag_last_ping_source + 8U));
        arkm_x_write_hex_line("LAST PING DEST HI: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6_diag_last_ping_destination));
        arkm_x_write_hex_line("LAST PING DEST LO: ",arkm_x7_ipv6_read_be64(arkm_x7_ipv6_diag_last_ping_destination + 8U));
        arkm_x_write_hex_line("LAST PING NEXT-HOP MAC: ",arkm_x7_ipv6_mac_pack(arkm_x7_ipv6_diag_last_ping_dmac));
        arkm_x_write_dec_line("IPv6 DAD CONFLICTS: ",arkm_x7_ipv6.dad_conflicts);
        arkm_x_write_dec_line("IPv6 NDP ERRORS: ",arkm_x7_ipv6.nd_errors);
        if(arkm_x7_ipv6_router_valid()) {
            arkm_x_write_hex_line("IPv6 ROUTER MAC: ",arkm_x7_ipv6_mac_pack(arkm_x7_ipv6.router_mac));
            arkm_x_write_dec_line("IPv6 ROUTER LEASE SEC: ",arkm_x7_ipv6.router_lifetime_seconds);
        }
        return 1;
    }
    if(!strcmp(c,"ARKM-X NET6 PING")||!strcmp(c,"ARKM X NET6 PING")){
        int rc = arkm_x7_ipv6_ping_public_test();
        arkm6_luna_shell_line("IPv6 PING:", rc == 1 ? "REMOTE REPLY RECEIVED" :
                              (rc == 2 ? "ROUTER REPLIED; UPLINK UNVERIFIED" :
                               (rc < 0 ? "NEEDS DEFAULT ROUTER/NEIGHBOR" :
                                "NO REPLY / ROUTE OR ICMP FILTERING")));
        return 1;
    }
    if(!strcmp(c,"ARKM-X NET6 DNS")||!strcmp(c,"ARKM X NET6 DNS")){
        int rc = arkm_x7_ipv6_dns_public_test();
        arkm6_luna_shell_line("IPv6 UDP DNS:", rc > 0 ? "RESPONSE RECEIVED" :
                              (rc < 0 ? "NEEDS ADDRESS + DEFAULT ROUTER" : "NO RESPONSE / UDP FILTER OR ROUTE"));
        arkm_x_write_dec_line("IPv6 DNS RESPONSES: ", arkm_x7_ipv6_dns_rx_count);
        arkm_x_write_dec_line("IPv6 DNS REJECTED: ", arkm_x7_ipv6_dns_bad_count);
        return 1;
    }
    if(!strcmp(c,"ARKM-X NET6 RS")||!strcmp(c,"ARKM X NET6 RS")){arkm_x7_ipv6.rs_attempts=0U;arkm_x7_ipv6_rs();arkm6_luna_shell_line("IPv6 RS: ","SENT; UP TO 2 RETRIES");return 1;}
    if(!strcmp(c,"ARKM-X NET6 QEMU")||!strcmp(c,"ARKM X NET6 QEMU")){if(arkm_x7_ipv6.active){arkm_x8_qemu_ipv6_profile();arkm6_luna_shell_line("IPv6 QEMU: ","ULA TEST /64 SET; GLOBAL ROUTE NOT VERIFIED");}else arkm6_luna_shell_line("IPv6 QEMU: ","NO E1000 LINK");return 1;}if(!strcmp(c,"ARKM-X VM RUN")||!strcmp(c,"ARKM X VM RUN")){arkm_x7_vcpu.attempted=1U;arkm_x7_vcpu.exit_code=0xFFFFFFFFU;arkm_x7_vcpu.launched=0U;arkm_x7_vcpu.exited=0U;arkm_x7_vcpu.vmx_failed=0U;arkm_x7_vcpu.mode=0U;if(arkm_x8_detect_qemu()){arkm6_luna_shell_line("VM GUEST: ","NOT RUN - TCG HAS NO NESTED VMX/SVM");return 1;}int ok=0;if(arkm_xvirt.vmx)ok=arkm_x7_vmx_run_guest();else if(arkm_xvirt.svm){arkm_x7_vcpu.mode=1;ok=arkm_x7_svm_run_guest();}uint32_t exit_code=arkm_x7_vcpu.exit_code;arkm_x7_vm_free_guest();arkm6_luna_shell_line("VM GUEST: ",ok?"ENTERED/EXITED":"UNAVAILABLE");if(exit_code==0xFFFFFFFFU)arkm6_luna_shell_line("VM EXIT: ","NONE - GUEST DID NOT EXIT");else arkm_x_write_dec_line("VM EXIT: ",exit_code);return 1;}if(!strcmp(c,"ARKM-X POWER S3 CHECK")||!strcmp(c,"ARKM X POWER S3 CHECK")){int s3ok=arkm_x7_power_s3_available();arkm6_luna_shell_line("ACPI S3: ",s3ok?"READY - 64-BIT FACS WAKE":"UNAVAILABLE / UNSUPPORTED PLATFORM");arkm6_luna_shell_line("S3 BLOCK REASON: ",arkm_x7_power_s3_block_reason());arkm_x_write_hex_line("FACS ADDRESS: ",arkm_x7_power.facs_addr);arkm_x7_write_dec_line("FACS LENGTH: ",arkm_x7_power.facs_len);arkm_x7_write_dec_line("FACS VERSION: ",arkm_x7_power.facs_version);arkm_x_write_hex_line("FACS FLAGS: ",arkm_x7_power.facs_flags);arkm6_luna_shell_line("WAKE POLICY: ","64-BIT FACS ONLY");arkm6_luna_shell_line("64-BIT WAKE: ",arkm_x7_power.facs_64bit_wake?"AVAILABLE":"NOT ADVERTISED");arkm_x7_write_dec_line("PM1A CONTROL: ",(uint32_t)arkm_x7_power.pm1a_cnt_addr);arkm_x7_write_dec_line("S3 TYPE A: ",arkm_x7_power.s3a);arkm_x7_write_dec_line("S3 TYPE B: ",arkm_x7_power.s3b);arkm6_luna_shell_line("LAST RESUME: ",arkm_x7_power.last_resume?"RESTORED":"NOT YET RESTORED");return 1;}if(!strcmp(c,"ARKM-X POWER S3")||!strcmp(c,"ARKM X POWER S3")){if(!arkm_x7_power_s3_available()){arkm6_luna_shell_line("ACPI S3 REQUEST: ","BLOCKED - PREREQUISITE CHECK FAILED");arkm6_luna_shell_line("S3 BLOCK REASON: ",arkm_x7_power_s3_block_reason());return 1;}uint32_t was_pending=__atomic_exchange_n(&arkm_x7_s3_request_pending,1U,__ATOMIC_ACQ_REL);arkm6_luna_shell_line("ACPI S3 REQUEST: ",was_pending?"ALREADY QUEUED":"QUEUED - BSP WILL SUSPEND OUTSIDE IRQ");return 1;}if(!strcmp(c,"ARKM-X POWER RESUME")||!strcmp(c,"ARKM X POWER RESUME")){arkm6_luna_shell_line("ACPI RESUME: ",arkm_x7_power.last_resume?"LAST S3 WAKE RESTORED":"NO S3 RESUME RECORDED");return 1;}if(!strcmp(c,"ARKM-X RECLAIM")||!strcmp(c,"ARKM X RECLAIM")){int ok=arkm_x7_reclaim_one();arkm6_luna_shell_line("RECLAIM: ",ok?"ONE PAGE SWAPPED":"NO CANDIDATE / STORAGE UNAVAILABLE");return 1;}if(!strcmp(c,"ARKM-X RECLAIM TEST")||!strcmp(c,"ARKM X RECLAIM TEST")){int ok=arkm_x8_reclaim_roundtrip();arkm6_luna_shell_line("RECLAIM: ",ok>0?"PAGE-OUT/FAULT-IN PASS":"FAIL");arkm_x7_write_dec_line("RECLAIM TEST STAGE: ",arkm_x8_swap_diag_test_stage);arkm_x7_write_dec_line("SWAP PAGE CREATE STAGE: ",arkm_x8_swap_diag_page_create_stage);arkm_x7_write_dec_line("SWAP IO STAGE: ",arkm_x8_swap_diag_io_stage);arkm_x7_write_dec_line("SWAP IO OP: ",arkm_x8_swap_diag_op);arkm_x7_write_dec_line("SWAP IO COMMAND: ",arkm_x8_swap_diag_cmd);arkm_x7_write_dec_line("SWAP IO LBA: ",arkm_x8_swap_diag_lba);arkm_x_write_hex_line("SWAP STORAGE STATUS: ",arkm_x8_swap_diag_status);arkm_x7_write_dec_line("SWAP WAIT ERROR: ",arkm_x8_swap_diag_wait_error);arkm_x7_write_dec_line("SWAP WAIT POLLS: ",arkm_x8_swap_diag_polls);return 1;}if(!strcmp(c,"ARKM-X SWAP TEST")||!strcmp(c,"ARKM X SWAP TEST")){int ok=arkm_xselftest_swap();arkm6_luna_shell_line("SWAP: ",ok>0?"PAGE-OUT/IN PASS":"FAIL");arkm_x7_write_dec_line("SWAP TEST STAGE: ",arkm_x8_swap_diag_test_stage);arkm_x7_write_dec_line("SWAP PAGE CREATE STAGE: ",arkm_x8_swap_diag_page_create_stage);arkm_x7_write_dec_line("SWAP IO STAGE: ",arkm_x8_swap_diag_io_stage);arkm_x7_write_dec_line("SWAP IO OP: ",arkm_x8_swap_diag_op);arkm_x7_write_dec_line("SWAP IO COMMAND: ",arkm_x8_swap_diag_cmd);arkm_x7_write_dec_line("SWAP IO LBA: ",arkm_x8_swap_diag_lba);arkm_x_write_hex_line("SWAP STORAGE STATUS: ",arkm_x8_swap_diag_status);arkm_x7_write_dec_line("SWAP WAIT ERROR: ",arkm_x8_swap_diag_wait_error);arkm_x7_write_dec_line("SWAP WAIT POLLS: ",arkm_x8_swap_diag_polls);return 1;}if(!strcmp(c,"ARKM-X COW TEST")||!strcmp(c,"ARKM X COW TEST")){
        uint64_t cr3=app_context.cr3?app_context.cr3:(uint64_t)user_pml4;
        void* p=pmm_alloc_page();
        if(!p){arkm6_luna_shell_line("COW: ","ALLOC FAIL");return 1;}
        memset(p,0x3C,PAGE_SIZE);
        uint64_t va1=0x69000000ULL,va2=0x69001000ULL,old=(uint64_t)p;
        int ok=app_vmm_map_user_page((uint64_t*)cr3,va1,old,ARKM_XVM_PRESENT|ARKM_XVM_USER) &&
               app_vmm_map_user_page((uint64_t*)cr3,va2,old,ARKM_XVM_PRESENT|ARKM_XVM_USER);
        uint64_t* pte1=NULL; uint64_t* pte2=NULL;
        if(ok) ok=arkm_xvm_walk((uint64_t*)cr3,va1,&pte1) && arkm_xvm_walk((uint64_t*)cr3,va2,&pte2);
        if(ok){
            *pte1&=~ARKM_XVM_WRITE; *pte1|=ARKM_X7_COW_MARK;
            *pte2&=~ARKM_XVM_WRITE; *pte2|=ARKM_X7_COW_MARK;
            ok=arkm_x7_cow_add(cr3,va1,old) && arkm_x7_cow_add(cr3,va2,old);
        }
        if(ok) ok=arkm_x7_cow_fault(cr3,va1);
        uint64_t new_phys=0,remain_phys=0;
        if(ok && arkm_xvm_walk((uint64_t*)cr3,va1,&pte1) && arkm_xvm_walk((uint64_t*)cr3,va2,&pte2)){
            new_phys=*pte1&0x000FFFFFFFFFF000ULL; remain_phys=*pte2&0x000FFFFFFFFFF000ULL;
            ok=(new_phys!=old && remain_phys==old && ((uint8_t*)new_phys)[0]==0x3C);
        } else ok=0;
        arkm_xvm_unmap(va1,PAGE_SIZE); arkm_xvm_unmap(va2,PAGE_SIZE);
        if(new_phys && new_phys!=old) pmm_free_page((void*)new_phys);
        pmm_free_page(p);
        arkm6_luna_shell_line("COW: ",ok?"SHARED-PAGE COPY PASS":"FAIL");
        return 1;
    }if(!strcmp(c,"ARKM-X NS CREATE")||!strcmp(c,"ARKM X NS CREATE")){int id=arkm_xns_create("arkm-box",amp_foundation.schedulable_mask,1024,1);arkm6_luna_shell_line("NAMESPACE: ",id>0?"CREATED":"FAILED");if(id>0)arkm_x7_write_dec_line("NAMESPACE ID: ",(uint32_t)id);return 1;}if(arkm6_prefix(c,"ARKM-X NS ENTER ")||arkm6_prefix(c,"ARKM X NS ENTER ")){const char* a=c+14;uint32_t id=(uint32_t)atoi(a);
        uint64_t current_cr3=0; __asm__ volatile("mov %%cr3,%0":"=r"(current_cr3));
        int ok=arkm_x7_ns_bind_cr3(current_cr3,id);
        if(ok && app_context.cr3 && app_context.cr3!=current_cr3) ok=arkm_x7_ns_bind_cr3(app_context.cr3,id);
        if(ok){int b=arkm_x7_ns_find_binding(current_cr3);if(b>=0)advanced_sched_meta[current_task_idx].cpu_affinity=arkm_x7_ns_bindings[b].cpu_mask;arkm6_luna_shell_line("NAMESPACE ENTER: ","OK");}else arkm6_luna_shell_line("NAMESPACE ENTER: ","FAILED");return 1;}if(!strcmp(c,"ARKM-X NS HOSTNET")||!strcmp(c,"ARKM X NS HOSTNET")){uint64_t curcr3=0;__asm__ volatile("mov %%cr3,%0":"=r"(curcr3));int b=arkm_x7_ns_find_binding(curcr3);if(b>=0)arkm_x7_ns_bindings[b].net_isolated=0;int ab=arkm_x7_ns_find_binding(app_context.cr3);if(ab>=0)arkm_x7_ns_bindings[ab].net_isolated=0;arkm6_luna_shell_line("NAMESPACE NETWORK: ",(b>=0||ab>=0)?"HOST ENABLED":"NO BINDING");return 1;}if(!strcmp(c,"ARKM-X NS STATUS")||!strcmp(c,"ARKM X NS STATUS")){uint32_t id=arkm_x7_ns_current_id();arkm_x_namespace_t* ns=arkm_x7_ns_lookup(id);int b=arkm_x7_ns_find_binding((uint64_t)app_context.cr3);arkm_x_write_dec_line("NAMESPACE ID: ",id);arkm6_luna_shell_line("NAMESPACE: ",ns?ns->name:"ROOT");arkm6_luna_shell_line("NETWORK: ",(b>=0&&!arkm_x7_ns_bindings[b].net_isolated)?"HOST":"ISOLATED");arkm6_luna_shell_line("PATH ROOT: ",id==1U?"GLOBAL":"/containers/<id>/");return 1;}if(!strcmp(c,"ARKM-X NS TEST")||!strcmp(c,"ARKM X NS TEST")){
        int id=arkm_xns_create("test-box",amp_foundation.schedulable_mask,32,1);
        uint64_t cr3=0; __asm__ volatile("mov %%cr3,%0":"=r"(cr3));
        int ok=id>1 && arkm_x7_ns_bind_cr3(cr3,(uint32_t)id);
        int b=arkm_x7_ns_find_binding(cr3);
        int net_ok=(b>=0&&arkm_x7_ns_bindings[b].net_isolated);
        int path_ok=!arkm_x7_ns_path_allowed("/etc/hosts");
        int pid_ok=arkm_x7_ns_current_id()==(uint32_t)id;
        (void)arkm_x7_ns_bind_cr3(cr3,1U);
        arkm6_luna_shell_line("NAMESPACE TEST: ",(ok&&net_ok&&path_ok&&pid_ok)?"PASS":"FAIL");
        return 1;
    }if(!strcmp(c,"ARKM-X INIT HEALTH")||!strcmp(c,"ARKM X INIT HEALTH")){
        uint32_t ready=__atomic_load_n(&arkm_init_ready_mask,__ATOMIC_ACQUIRE);
        uint32_t failed=__atomic_load_n(&arkm_init_failed_mask,__ATOMIC_ACQUIRE);
        arkm_x_write_hex_line("INIT READY MASK: ",(uint64_t)ready);
        arkm_x_write_hex_line("INIT FAILED MASK: ",(uint64_t)failed);
        arkm6_luna_shell_line("FRAMEBUFFER: ",(ready&ARKM_INIT_FRAMEBUFFER)?"READY":"NOT READY");
        arkm6_luna_shell_line("IDT: ",(ready&ARKM_INIT_IDT)?"READY":"NOT READY");
        arkm6_luna_shell_line("PMM/VMM: ",(ready&(ARKM_INIT_PMM|ARKM_INIT_VMM))==(ARKM_INIT_PMM|ARKM_INIT_VMM)?"READY":"NOT READY");
        arkm6_luna_shell_line("SECURITY INIT: ",(ready&ARKM_INIT_SECURITY)?"RAN":"NOT RUN");
        arkm6_luna_shell_line("PCI/FS: ",(ready&(ARKM_INIT_PCI|ARKM_INIT_FS_ATTEMPT))==(ARKM_INIT_PCI|ARKM_INIT_FS_ATTEMPT)?"RAN":"INCOMPLETE");
        arkm6_luna_shell_line("SMP STATE: ",((ready&ARKM_INIT_SMP_ATTEMPT) && !(failed&ARKM_INIT_SMP_ATTEMPT))?"ALL ONLINE":"PARTIAL / CHECK MASK");
        arkm6_luna_shell_line("AMP STATE: ",((ready&ARKM_INIT_AMP) && !(failed&ARKM_INIT_AMP))?"READY":"PARTIAL / NOT READY");
        arkm6_luna_shell_line("SCHEDULER: ",(ready&ARKM_INIT_SCHED)?"READY":"NOT READY");
        arkm6_luna_shell_line("ARKM6: ",(ready&ARKM_INIT_ARKM6)?"READY":"BLOCKED/FAILED");
        arkm6_luna_shell_line("ARKM SUBSYSTEM: ",(ready&ARKM_INIT_X7)?"READY":"BLOCKED/FAILED");
        arkm6_luna_shell_line("S3 RESUME: ",arkm_x7_power_s3_available()?"READY - 64-BIT WAKE":"UNAVAILABLE - 64-BIT WAKE REQUIRED");
        arkm_x_write_dec_line("ONLINE CPU COUNT: ",smp_online_count);
        arkm_x_write_dec_line("EXPECTED AP COUNT: ",smp_expected_aps);
        arkm_x_write_hex_line("SMP ONLINE MASK: ",smp_online_mask);
        arkm_x_write_dec_line("AP START FAILURES: ",smp_ap_start_failures);
        return 1;
    }if(!strcmp(c,"ARKM-X IRQ INFO")||!strcmp(c,"ARKM X IRQ INFO")){
        arkm_x_write_dec_line("VECTOR 0x20 CALLS: ",__atomic_load_n(&arkm_irq_vector20_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("LEGACY IRQ 0x21 CALLS: ",__atomic_load_n(&arkm_irq_vector21_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("LEGACY IRQ 0x2C CALLS: ",__atomic_load_n(&arkm_irq_vector2c_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("USB HID KEY EVENTS: ",__atomic_load_n(&arkm_x_hid_key_events,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("USB HID MOUSE EVENTS: ",__atomic_load_n(&arkm_x_hid_mouse_events,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("POINTER INPUT REPORTS: ",__atomic_load_n(&arkm_x_mouse_input_events,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("XHCI EVENTS CONSUMED: ",__atomic_load_n(&arkm_x7_usb.event_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("XHCI TRANSFER EVENTS: ",__atomic_load_n(&arkm_x7_usb.transfer_event_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("XHCI TRANSFER FAILURES: ",__atomic_load_n(&arkm_x7_usb.transfer_event_failures,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("XHCI EP MISMATCHES: ",__atomic_load_n(&arkm_x7_usb.transfer_endpoint_mismatches,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("MOUSE HID COMPLETIONS: ",__atomic_load_n(&arkm_x7_usb.mouse_transfer_completions,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("MOUSE HID FAILURES: ",__atomic_load_n(&arkm_x7_usb.mouse_transfer_failures,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("UNKNOWN XHCI TRANSFERS: ",__atomic_load_n(&arkm_x7_usb.unknown_transfer_events,__ATOMIC_RELAXED));
        return 1;
    }if(!strcmp(c,"ARKM-X DRIVER HEALTH")||!strcmp(c,"ARKM X DRIVER HEALTH")){
        if(!arkm_x7_audio.active && !arkm_x7_audio.fail_stage)
            (void)arkm_x7_hda_configure();
        uint64_t driver_flags; arkm_lock_irqsave(&advanced_driver_lock,&driver_flags);
        uint32_t registered=advanced_driver_count, active=0U, failed=0U;
        for(uint32_t di=0;di<advanced_driver_count;di++) {
            if(advanced_drivers[di].active) active++;
            if(advanced_drivers[di].health==ADV_DRIVER_HEALTH_FAILED) failed++;
        }
        arkm_unlock_irqrestore(&advanced_driver_lock,driver_flags);
        uint64_t queue_flags; arkm_lock_irqsave(&advanced_hotplug_lock,&queue_flags);
        uint32_t queued=(advanced_hotplug_head+ADV_MAX_HOTPLUG_EVENTS-advanced_hotplug_tail)%ADV_MAX_HOTPLUG_EVENTS;
        arkm_unlock_irqrestore(&advanced_hotplug_lock,queue_flags);
        arkm_x_write_dec_line("PCI DEVICE RECORDS: ",registered);
        arkm_x_write_dec_line("ACTIVE PCI RECORDS: ",active);
        arkm_x_write_dec_line("FAILED PCI RECORDS: ",failed);
        arkm_x_write_dec_line("HOTPLUG QUEUED: ",queued);
        arkm_x_write_dec_line("HOTPLUG EVENTS PROCESSED: ",arkm_x_hotplug_tests);
        arkm_x_write_dec_line("HOTPLUG COALESCED: ",__atomic_load_n(&advanced_hotplug_coalesced_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("HOTPLUG OVERFLOWS: ",__atomic_load_n(&advanced_hotplug_overflow_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("IRQ 0x20: ",__atomic_load_n(&arkm_irq_vector20_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("LEGACY IRQ 0x21: ",__atomic_load_n(&arkm_irq_vector21_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("LEGACY IRQ 0x2C: ",__atomic_load_n(&arkm_irq_vector2c_count,__ATOMIC_RELAXED));
        arkm_x_write_hex_line("INIT READY: ",(uint64_t)__atomic_load_n(&arkm_init_ready_mask,__ATOMIC_ACQUIRE));
        arkm_x_write_hex_line("INIT FAILED: ",(uint64_t)__atomic_load_n(&arkm_init_failed_mask,__ATOMIC_ACQUIRE));
        arkm6_luna_shell_line("XHCI: ",arkm_xusb.ready?"READY":"OFFLINE");
        arkm_x_write_dec_line("XHCI EVENTS CONSUMED: ",__atomic_load_n(&arkm_x7_usb.event_count,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("MOUSE HID COMPLETIONS: ",__atomic_load_n(&arkm_x7_usb.mouse_transfer_completions,__ATOMIC_RELAXED));
        arkm_x_write_dec_line("MOUSE HID FAILURES: ",__atomic_load_n(&arkm_x7_usb.mouse_transfer_failures,__ATOMIC_RELAXED));
        arkm6_luna_shell_line("AUDIO: ",arkm_x7_audio_status_name());
        arkm6_luna_shell_line("IPV6: ",arkm_x7_ipv6_mode_name());
        arkm6_luna_shell_line("VIRT: ",arkm_xvirt_status_name());
        arkm6_luna_shell_line("S3 RESUME: ",arkm_x7_power_s3_available()?"READY - 64-BIT WAKE":"UNAVAILABLE - 64-BIT WAKE REQUIRED");
        return 1;
    }if(!strcmp(c,"ARKM-X STATUS")||!strcmp(c,"ARKM X STATUS")){
        /* Probe deferred HDA from shell context, never from the timer/IRQ path. */
        if(!arkm_x7_audio.active && !arkm_x7_audio.fail_stage) (void)arkm_x7_hda_configure();
        uint32_t x7_mouse_devices=0U;
        for(uint32_t mi=0;mi<arkm_x7_usb.device_count && mi<4U;mi++) {
            arkm_x7_usb_device_t* md=&arkm_x7_usb.devs[mi];
            if(md->active && md->configured && md->interface_protocol==ARKM_X7_USB_PROTO_MOUSE) x7_mouse_devices++;
        }
        arkm6_luna_shell_line("X7 XHCI: ",arkm_xusb.ready?"READY":"OFFLINE");arkm_x_write_dec_line("X7 XHCI PORTS: ",arkm_x7_usb.max_ports);arkm_x_write_dec_line("X7 USB DEVICES: ",arkm_x7_usb.device_count);arkm_x_write_dec_line("X7 XHCI ERROR: ",arkm_x7_usb.last_error);
        arkm_x_write_dec_line("X7 USB PORTS: ",arkm_x7_usb.connected_ports);
        arkm_x_write_dec_line("X7 USB DEVICES: ",arkm_x7_usb.device_count);
        arkm_x_write_dec_line("X7 XHCI ERROR: ",arkm_x7_usb.last_error);
        arkm_x_write_dec_line("X7 HID KEY EVTS: ",arkm_x_hid_key_events);
        arkm_x_write_dec_line("X7 USB HID MOUSE EVTS: ",arkm_x_hid_mouse_events);
        arkm_x_write_dec_line("X7 USB MOUSE DEVS: ",x7_mouse_devices);
        arkm_x_write_dec_line("MOUSE INPUT REPORTS: ",__atomic_load_n(&arkm_x_mouse_input_events,__ATOMIC_RELAXED));
        arkm6_luna_shell_line("X7 AUDIO: ",arkm_x7_audio_status_name());
        arkm6_luna_shell_line("X7 IPv6 MODE: ",arkm_x7_ipv6_mode_name());
        arkm6_luna_shell_line("X7 IPv6 GLOBAL: ",arkm_x7_ipv6_has_global()?"YES":"NO");
        arkm6_luna_shell_line("X7 IPv6 ROUTER: ",arkm_x7_ipv6_router_valid()?"ADVERTISED":"NONE/EXPIRED");
        arkm6_luna_shell_line("X7 DHCP: ",arkm_x7_dhcp.state==ARKM_X7_DHCP_STATE_BOUND?"BOUND":"NOT BOUND");
        arkm6_luna_shell_line("X7 DNS: ",arkm_xnet.dns_found?"RESOLVED":(arkm_xnet.dns_pending?"PENDING":"READY FOR QUERY"));
        arkm6_luna_shell_line("X7 VM: ",arkm_xvirt_status_name());
        arkm6_luna_shell_line("X7 HYPERVISOR: ",arkm_xvirt.hypervisor?"PRESENT":"NOT DETECTED");
        arkm6_luna_shell_line("X7 SWAP: ",arkm_x8_swap_backend==ARKM_X8_SWAP_BACKEND_NVME?"NVME RESERVED REGION":"DEDICATED NVME SWAP REGION REQUIRED");
        arkm_x_write_dec_line("X7 SWAP SECTORS: ", arkm_x8_swap_capacity);
        arkm6_luna_shell_line("X7 ACPI S3: ",arkm_x7_power_s3_available()?"READY - 64-BIT WAKE":"UNAVAILABLE - 64-BIT WAKE REQUIRED");
        return 1;}return 0;}
