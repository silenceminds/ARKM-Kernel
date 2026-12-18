#include "arkm/kernel.h"

int active_window_id = -1;

char cmd_buffer[256];

uint32_t cmd_idx = 0;

char sys_clipboard[256] = {0};

mouse_state_t sys_mouse = {
    .x = 640, .y = 360,
    .left_click = 0, .right_click = 0, .prev_left_click = 0,
    .active_window_focus = -1, .is_dragging = 0,
    .drag_offset_x = 0, .drag_offset_y = 0,
    .is_resizing = 0, .resize_start_x = 0, .resize_start_y = 0,
    .resize_start_w = 0, .resize_start_h = 0,
    .is_scroll_dragging = 0, .scroll_drag_start_y = 0,
    .scroll_drag_start_offset = 0, .wheel_delta = 0
};

const char kbd_us[128] = {
    0,  27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
  '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0,  'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0, '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
  '*', 0,  ' ', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '-',
    0, 0, 0, '+', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

const char kbd_us_shift[128] = {
    0,  27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
  '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0,  'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0, '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,
  '*', 0,  ' ', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '-',
    0, 0, 0, '+', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

uint8_t mouse_has_wheel = 0;

uint8_t mouse_cycle = 0;

uint8_t mouse_byte[4];

int mouse_wait(uint8_t a_type) {
    uint32_t timeout = 1000000U;
    if (a_type == 0U) {
        while (timeout--) {
            if (inb(0x64) & 0x01U) return 1;
            __asm__ volatile("pause");
        }
        return 0;
    }
    while (timeout--) {
        if ((inb(0x64) & 0x02U) == 0U) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

void mouse_write(uint8_t a_write) {
    if (!mouse_wait(1U)) return;
    outb(0x64, 0xD4U);
    if (!mouse_wait(1U)) return;
    outb(0x60, a_write);
}

uint8_t mouse_read(void) {
    if (!mouse_wait(0U)) return 0xFFU;
    return inb(0x60);
}

int arkm_i8042_read_config(uint8_t *config) {
    if (!config || !mouse_wait(1U)) return 0;
    outb(0x64, 0x20U);
    if (!mouse_wait(0U)) return 0;
    *config = inb(0x60);
    return 1;
}

int arkm_i8042_write_config(uint8_t config) {
    if (!mouse_wait(1U)) return 0;
    outb(0x64, 0x60U);
    if (!mouse_wait(1U)) return 0;
    outb(0x60, config);
    return 1;
}

int arkm_i8042_mouse_command(uint8_t command, uint8_t *response) {
    if (!mouse_wait(1U)) return 0;
    outb(0x64, 0xD4U);
    if (!mouse_wait(1U)) return 0;
    outb(0x60, command);
    if (!mouse_wait(0U)) return 0;
    if (inb(0x60) != 0xFAU) return 0; /* Every device command must ACK. */
    if (response) {
        if (!mouse_wait(0U)) return 0;
        *response = inb(0x60);
    }
    return 1;
}

void init_mouse(void) {
    uint8_t config = 0U;
    mouse_has_wheel = 0U;
    mouse_cycle = 0U;

    /* Initialize the legacy controller as a real fallback path. Both IRQ bits
     * are required; bit 6 translates keyboard set-2 codes to set-1 expected by
     * keyboard_handler(). USB remains optional and does not own host input. */
    if (mouse_wait(1U)) outb(0x64, 0xADU); /* disable keyboard port while reconfiguring */
    if (mouse_wait(1U)) outb(0x64, 0xA7U); /* disable auxiliary port */
    for (uint32_t i = 0U; i < 64U && (inb(0x64) & 0x01U); ++i)
        (void)inb(0x60);

    if (!arkm_i8042_read_config(&config)) {
        qemu_serial_write("[INPUT] i8042 config read failed; attempting IRQ-enabled defaults\n");
        config = 0x00U;
    }
    config = (uint8_t)((config & (uint8_t)~0x30U) | 0x43U); /* IRQ1, IRQ12, translation */
    if (!arkm_i8042_write_config(config))
        qemu_serial_write("[INPUT] i8042 config write timed out\n");
    if (mouse_wait(1U)) outb(0x64, 0xAEU); /* enable keyboard port */
    if (mouse_wait(1U)) outb(0x64, 0xA8U); /* enable auxiliary port */

    /* Explicitly enable keyboard scanning; a missing ACK is non-fatal because
     * some firmware leaves scanning enabled already. */
    if (mouse_wait(1U)) {
        outb(0x60, 0xF4U);
        if (mouse_wait(0U)) (void)inb(0x60);
    }

    int mouse_ok = arkm_i8042_mouse_command(0xF6U, NULL);
    if (mouse_ok) {
        /* IntelliMouse negotiation: each command ACK is consumed before the
         * next command; F2 returns ACK followed by the device ID. */
        mouse_ok = arkm_i8042_mouse_command(0xF3U, NULL) &&
                   arkm_i8042_mouse_command(200U, NULL) &&
                   arkm_i8042_mouse_command(0xF3U, NULL) &&
                   arkm_i8042_mouse_command(100U, NULL) &&
                   arkm_i8042_mouse_command(0xF3U, NULL) &&
                   arkm_i8042_mouse_command(80U, NULL);
    }
    uint8_t device_id = 0U;
    if (mouse_ok && arkm_i8042_mouse_command(0xF2U, &device_id))
        mouse_has_wheel = (device_id == 3U || device_id == 4U);
    else
        mouse_has_wheel = 0U;

    if (!arkm_i8042_mouse_command(0xF4U, NULL))
        qemu_serial_write("[INPUT] PS/2 mouse streaming ACK missing\n");
    qemu_serial_write("[INPUT] i8042 IRQ1/IRQ12 enabled; PS/2 input fallback initialized\n");
}

void mouse_process_packet(int dx, int dy, uint8_t buttons, int wheel) {
    __atomic_fetch_add(&arkm_x_mouse_input_events, 1U, __ATOMIC_RELAXED);
    int old_x = sys_mouse.x;
    int old_y = sys_mouse.y;
    int old_left = sys_mouse.left_click;
    int old_right = sys_mouse.right_click;

    sys_mouse.x += dx;
    sys_mouse.y -= dy;
    if (sys_mouse.x < 0) sys_mouse.x = 0;
    if (sys_mouse.x >= (int)screen_width) sys_mouse.x = (int)screen_width - 1;
    if (sys_mouse.y < 0) sys_mouse.y = 0;
    if (sys_mouse.y >= (int)screen_height) sys_mouse.y = (int)screen_height - 1;

    sys_mouse.left_click = (buttons & 0x01U) != 0U;
    sys_mouse.right_click = (buttons & 0x02U) != 0U;
    sys_mouse.wheel_delta = wheel;

    int pointer_changed = (old_x != sys_mouse.x) || (old_y != sys_mouse.y);
    int button_changed = (old_left != sys_mouse.left_click) || (old_right != sys_mouse.right_click);
    int changed = pointer_changed || button_changed || wheel != 0;

    if (wheel != 0) {
        int wheel_target = window_at_screen_point(sys_mouse.x, sys_mouse.y);
        if (wheel_target == WINDOW_SPECIAL_CONSOLE) {
            console_scroll_by(wheel * 3);
        } else if (window_is_app(wheel_target) &&
                   (windows[wheel_target].flags & WINDOW_FLAG_SCROLLABLE)) {
            window_scroll_by(wheel_target, 0, -wheel * 24);
        }
    }

    if (sys_mouse.left_click) {
        if (!sys_mouse.prev_left_click) {
            int clicked_win = -1;
            int highest_z = -1;
            for (int i = 0; i < num_windows; i++) {
                if (!windows[i].visible) continue;
                if (sys_mouse.x >= windows[i].x &&
                    sys_mouse.x < windows[i].x + windows[i].w &&
                    sys_mouse.y >= windows[i].y &&
                    sys_mouse.y < windows[i].y + windows[i].h) {
                    if (windows[i].z > highest_z) {
                        highest_z = windows[i].z;
                        clicked_win = i;
                    }
                }
            }

            if (clicked_win == WINDOW_SPECIAL_DASHBOARD) {
                int rel_x = sys_mouse.x - windows[WINDOW_SPECIAL_DASHBOARD].x;
                int rel_y = sys_mouse.y - windows[WINDOW_SPECIAL_DASHBOARD].y;
                if (screen_height < 700U || windows[WINDOW_SPECIAL_DASHBOARD].w < 240) {
                    /* Compact dashboard rows: SCHED=250, BG=272, NIC=294. */
                    if (rel_x >= 64 && rel_x < 150 && rel_y >= 246 && rel_y < 270)
                        kconf_sched = !kconf_sched;
                    else if (rel_x >= 64 && rel_x < 150 && rel_y >= 268 && rel_y < 292)
                        kconf_bg = !kconf_bg;
                    else if (rel_x >= 64 && rel_x < 150 && rel_y >= 290 && rel_y < 314)
                        kconf_nic = !kconf_nic;
                } else {
                    if (rel_x >= 95 && rel_x <= 125 && rel_y >= 546 && rel_y <= 566) kconf_sched = !kconf_sched;
                    else if (rel_x >= 95 && rel_x <= 125 && rel_y >= 576 && rel_y <= 596) kconf_bg = !kconf_bg;
                    else if (rel_x >= 95 && rel_x <= 125 && rel_y >= 606 && rel_y <= 626) kconf_nic = !kconf_nic;
                }
                changed = 1;
                sys_mouse.active_window_focus = WINDOW_SPECIAL_CONSOLE;
                window_set_active(WINDOW_SPECIAL_CONSOLE);
            }

            if (clicked_win >= 0 && clicked_win != WINDOW_SPECIAL_DASHBOARD) {
                sys_mouse.active_window_focus = clicked_win;
                window_set_active(clicked_win);
                int old_z = windows[clicked_win].z;
                for (int j = 0; j < num_windows; j++)
                    if (windows[j].z > old_z) windows[j].z--;
                windows[clicked_win].z = num_windows - 1;
                changed = 1;

                if (clicked_win == WINDOW_SPECIAL_CONSOLE) {
                    window_t* win = &windows[WINDOW_SPECIAL_CONSOLE];
                    int rel_x = sys_mouse.x - win->x;
                    uint32_t bottom = console_shell_bottom((uint32_t)win->h);
                    int rel_y = sys_mouse.y - win->y;
                    if (console_history_count > 0U && rel_x >= win->w - (int)CONSOLE_SCROLLBAR_W &&
                        rel_y >= (int)CONSOLE_TEXT_TOP && rel_y < (int)bottom) {
                        sys_mouse.is_scroll_dragging = 1;
                        sys_mouse.is_resizing = 0;
                        sys_mouse.is_dragging = 0;
                        sys_mouse.scroll_drag_start_y = sys_mouse.y;
                        sys_mouse.scroll_drag_start_offset = console_scrollbar_grab_offset(sys_mouse.y);
                        console_scrollbar_drag_to(sys_mouse.y, sys_mouse.scroll_drag_start_offset);
                    } else {
                        sys_mouse.is_scroll_dragging = 0;
                        sys_mouse.is_resizing = 0;
                        sys_mouse.is_dragging = 0;
                        console_scroll_to_bottom();
                    }
                } else if (window_is_app(clicked_win)) {
                    window_t* win = &windows[clicked_win];
                    int rel_x = sys_mouse.x - win->x;
                    int rel_y = sys_mouse.y - win->y;
                    int grip_x = win->w - WINDOW_RESIZE_GRIP;
                    int grip_y = win->h - WINDOW_RESIZE_GRIP;
                    int max_y = win->content_h - win->h;
                    if ((win->flags & WINDOW_FLAG_SCROLLABLE) && max_y > 0 &&
                        rel_x >= win->w - WINDOW_SCROLLBAR_WIDTH) {
                        sys_mouse.is_scroll_dragging = 1;
                        sys_mouse.is_resizing = 0;
                        sys_mouse.is_dragging = 0;
                        sys_mouse.scroll_drag_start_y = sys_mouse.y;
                        sys_mouse.scroll_drag_start_offset = window_scrollbar_grab_offset(clicked_win, sys_mouse.y);
                        window_scrollbar_drag_to(clicked_win, sys_mouse.y, sys_mouse.scroll_drag_start_offset);
                    } else if ((win->flags & WINDOW_FLAG_RESIZABLE) &&
                               rel_x >= grip_x && rel_y >= grip_y) {
                        sys_mouse.is_resizing = 1;
                        sys_mouse.is_scroll_dragging = 0;
                        sys_mouse.is_dragging = 0;
                        sys_mouse.resize_start_x = sys_mouse.x;
                        sys_mouse.resize_start_y = sys_mouse.y;
                        sys_mouse.resize_start_w = win->w;
                        sys_mouse.resize_start_h = win->h;
                    } else if (win->flags & WINDOW_FLAG_MOVABLE) {
                        sys_mouse.is_dragging = 1;
                        sys_mouse.is_resizing = 0;
                        sys_mouse.is_scroll_dragging = 0;
                        sys_mouse.drag_offset_x = sys_mouse.x - win->x;
                        sys_mouse.drag_offset_y = sys_mouse.y - win->y;
                    }
                } else {
                    sys_mouse.is_dragging = 0;
                    sys_mouse.is_resizing = 0;
                    sys_mouse.is_scroll_dragging = 0;
                }
            }
        } else if (sys_mouse.active_window_focus >= 0) {
            int id = sys_mouse.active_window_focus;
            if (sys_mouse.is_scroll_dragging) {
                if (pointer_changed) {
                    if (id == WINDOW_SPECIAL_CONSOLE)
                        console_scrollbar_drag_to(sys_mouse.y, sys_mouse.scroll_drag_start_offset);
                    else
                        window_scrollbar_drag_to(id, sys_mouse.y, sys_mouse.scroll_drag_start_offset);
                    changed = 1;
                }
            } else if (pointer_changed && id >= 2 && window_is_app(id) && sys_mouse.is_resizing) {
                window_resize(id,
                              sys_mouse.resize_start_w + (sys_mouse.x - sys_mouse.resize_start_x),
                              sys_mouse.resize_start_h + (sys_mouse.y - sys_mouse.resize_start_y));
                changed = changed || pointer_changed;
            } else if (pointer_changed && id >= 2 && window_is_app(id) && sys_mouse.is_dragging) {
                window_move(id,
                            sys_mouse.x - sys_mouse.drag_offset_x,
                            sys_mouse.y - sys_mouse.drag_offset_y);
                changed = 1;
            }
        }
    } else {
        if (sys_mouse.is_dragging || sys_mouse.is_resizing || sys_mouse.is_scroll_dragging) changed = 1;
        sys_mouse.is_dragging = 0;
        sys_mouse.is_resizing = 0;
        sys_mouse.is_scroll_dragging = 0;
        sys_mouse.scroll_drag_start_y = 0;
        sys_mouse.scroll_drag_start_offset = 0;
    }
    sys_mouse.prev_left_click = sys_mouse.left_click;

    /* HID mice report even when motion/buttons are unchanged.  Avoid copying
     * the whole 1280x720 frame for those idle reports. */
    if (changed) {
        if (pointer_changed && !button_changed && wheel == 0 &&
            !sys_mouse.left_click && !sys_mouse.is_dragging &&
            !sys_mouse.is_resizing && !sys_mouse.is_scroll_dragging) {
            compositor_mark_damage(old_x, old_y, 18, 20);
            compositor_mark_damage(sys_mouse.x, sys_mouse.y, 18, 20);
        } else {
            compositor_mark_full_dirty();
        }
        if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    }
}

void mouse_handler() {
    static uint8_t first_mouse_packet_logged = 0U;
    __sync_fetch_and_add(&arkm_irq_vector2c_count, 1U);
    uint8_t status = inb(0x64);
    if (!(status & 0x01U) || !(status & 0x20U)) {
        arkm_apic_eoi();
        return;
    }

    uint8_t data = inb(0x60);
    if (mouse_cycle == 0U && !(data & 0x08U)) {
        arkm_apic_eoi();
        return;
    }
    mouse_byte[mouse_cycle++] = data;
    uint8_t packet_len = mouse_has_wheel ? 4U : 3U;
    if (mouse_cycle == packet_len) {
        mouse_cycle = 0U;
        if (!(mouse_byte[0] & 0xC0U)) {
            int dx = (int)(int8_t)mouse_byte[1];
            int dy = (int)(int8_t)mouse_byte[2];
            int wheel = mouse_has_wheel ? (int)(mouse_byte[3] & 0x0FU) : 0;
            if (mouse_has_wheel && (wheel & 0x08)) wheel |= ~0x0F;
            if (!first_mouse_packet_logged) {
                qemu_serial_write("[INPUT] first PS/2 mouse packet received\n");
                first_mouse_packet_logged = 1U;
            }
            mouse_process_packet(dx, dy, mouse_byte[0], wheel);
        }
    }
    arkm_apic_eoi();
}

void keyboard_handler() {
    static uint8_t first_keyboard_scancode_logged = 0U;
    __sync_fetch_and_add(&arkm_irq_vector21_count, 1U);
    static int shift_pressed = 0;
    static int ctrl_pressed = 0;
    static int alt_pressed = 0;
    static int caps_lock = 0;
    static int text_selected = 0;
    static uint8_t e0_prefix = 0;

    uint8_t status = inb(0x64);
    if ((status & 0x01) && !(status & 0x20)) {
        uint8_t scancode = inb(0x60);
        if (!first_keyboard_scancode_logged) {
            qemu_serial_write("[INPUT] first PS/2 keyboard scancode received\n");
            first_keyboard_scancode_logged = 1U;
        }
        if (scancode == 0xE0) { e0_prefix = 1; arkm_apic_eoi(); return; }

        int extended = e0_prefix;
        e0_prefix = 0;
        int released = (scancode & 0x80) != 0;
        uint8_t code = scancode & 0x7F;

        if (code == 0x2A || code == 0x36) { shift_pressed = !released; arkm_apic_eoi(); return; }
        if (code == 0x1D) { ctrl_pressed = !released; arkm_apic_eoi(); return; }
        if (!extended && code == 0x38) { alt_pressed = !released; arkm_apic_eoi(); return; }
        if (extended && code == 0x38) { alt_pressed = !released; arkm_apic_eoi(); return; }
        if (!released && !extended && code == 0x3A) { caps_lock = !caps_lock; arkm_apic_eoi(); return; }

        if (released) { arkm_apic_eoi(); return; }

        uint16_t modifiers = 0;
        if (shift_pressed) modifiers |= 1U;
        if (ctrl_pressed) modifiers |= 2U;
        if (alt_pressed) modifiers |= 4U;

        /* Full-screen kernel UI.  This changes the guest display layout;
         * the host/QEMU window itself remains under QEMU's control. */
        if (!extended && code == 0x57) {
            toggle_kernel_fullscreen();
            arkm_apic_eoi();
            return;
        }
        if (!extended && code == 0x01 && kernel_ui_fullscreen) { /* Esc */
            toggle_kernel_fullscreen();
            arkm_apic_eoi();
            return;
        }
        if (!extended && code == 0x1C && alt_pressed) { /* Alt+Enter */
            window_toggle_maximize(active_window_id);
            arkm_apic_eoi();
            return;
        }

        /* Window manager control keys. */
        if (extended) {
            int handled = 1;
            int dx = 0, dy = 0;
            switch (code) {
                case 0x48: dy = -16; break; /* Up */
                case 0x50: dy = 16;  break; /* Down */
                case 0x4B: dx = -16; break; /* Left */
                case 0x4D: dx = 16;  break; /* Right */
                case 0x49: if (active_window_id == WINDOW_SPECIAL_CONSOLE) console_scroll_by(12); else window_scroll_by(active_window_id, 0, -(active_window_id >= 2 ? windows[active_window_id].h - 32 : 120)); break; /* PgUp */
                case 0x51: if (active_window_id == WINDOW_SPECIAL_CONSOLE) console_scroll_by(-12); else window_scroll_by(active_window_id, 0,  (active_window_id >= 2 ? windows[active_window_id].h - 32 : 120)); break; /* PgDn */
                case 0x47: if (active_window_id == WINDOW_SPECIAL_CONSOLE) console_scroll_to_top(); else if (window_is_app(active_window_id)) { windows[active_window_id].scroll_y = 0; windows[active_window_id].scroll_x = 0; compositor_mark_full_dirty(); } break; /* Home */
                case 0x4F: if (active_window_id == WINDOW_SPECIAL_CONSOLE) console_scroll_to_bottom(); else window_scroll_to_bottom(active_window_id); break; /* End */
                case 0x53: /* Delete */ handled = 0; break;
                default: handled = 0; break;
            }

            if (dx || dy) {
                int scroll_key_handled = 0;
                if (window_is_app(active_window_id)) {
                    if (ctrl_pressed && alt_pressed) {
                        window_resize(active_window_id,
                                      windows[active_window_id].w + dx,
                                      windows[active_window_id].h + dy);
                    } else if (alt_pressed) {
                        window_move(active_window_id,
                                    windows[active_window_id].x + dx,
                                    windows[active_window_id].y + dy);
                    } else if ((code == 0x48 || code == 0x50) && !ctrl_pressed) {
                        /* Up/Down scroll the active app window without Ctrl. */
                        window_scroll_by(active_window_id, 0, dy < 0 ? -24 : 24);
                        scroll_key_handled = 1;
                    } else if (ctrl_pressed) {
                        window_scroll_by(active_window_id, dx, dy);
                    } else {
                        send_key_event_to_active_service(code, modifiers, 0);
                    }
                } else if (active_window_id == WINDOW_SPECIAL_CONSOLE &&
                           (code == 0x48 || code == 0x50) && !ctrl_pressed && !alt_pressed) {
                    /* Console Up/Down moves through captured output history. */
                    console_scroll_by(dy < 0 ? 3 : -3);
                    scroll_key_handled = 1;
                }
                if (scroll_key_handled) {
                    compositor_mark_full_dirty();
                    if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
                    arkm_apic_eoi();
                    return;
                }
                handled = 1;
            }

            if (ctrl_pressed && alt_pressed && code == 0x3B) { /* E0 F2-style extension ignored safely */ }
            if (handled) {
                send_key_event_to_active_service(code, modifiers, 0);
                compositor_mark_full_dirty();
                if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
                arkm_apic_eoi();
                return;
            }
        }

        if (!extended && code == 0x0F) { /* Tab */
            if (ctrl_pressed || alt_pressed) {
                int start = active_window_id;
                int next = start;
                for (int n = 0; n < num_windows; n++) {
                    next++;
                    if (next >= num_windows) next = 2;
                    if (window_is_app(next)) break;
                }
                if (window_is_app(next)) {
                    active_window_id = next;
                    windows[next].z = MAX_WINDOWS - 1;
                    compositor_mark_full_dirty();
                }
                arkm_apic_eoi();
                return;
            }
        }

        if (!extended && code == 0x3E && alt_pressed) { /* F4 */
            if (window_is_app(active_window_id)) {
                int closing = active_window_id;
                uint64_t service_irq = 0ULL;
                arkm_lock_irqsave(&arkm_service_graph_lock, &service_irq);
                for (int i = 0; i < registered_services_count; i++) {
                    if (micro_registry[i].win_id == closing) {
                        micro_registry[i].active_status = 0;
                        micro_registry[i].restart_pending = 0U;
                        if (micro_registry[i].cr3 == app_context.cr3) app_context.valid = 0;
                    }
                }
                arkm_unlock_irqrestore(&arkm_service_graph_lock, service_irq);
                windows[closing].visible = 0;
                active_window_id = 0;
                compositor_mark_full_dirty();
            }
            arkm_apic_eoi();
            return;
        }

        if (!extended && code == 0x44 && alt_pressed) { /* F10 */
            window_toggle_maximize(active_window_id);
            arkm_apic_eoi();
            return;
        }

        /* Send control/special keys to native app services. */
        if (window_is_app(active_window_id) && (ctrl_pressed || alt_pressed)) {
            uint16_t keycode = (uint16_t)code | (extended ? 0x0100U : 0U);
            send_key_event_to_active_service(keycode, modifiers, 0);
            compositor_mark_full_dirty();
            if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
            arkm_apic_eoi();
            return;
        }

        if (!extended && code < 128U) {
            char c = shift_pressed ? kbd_us_shift[code] : kbd_us[code];
            /* Keyboard telemetry is sampled rather than taking the telemetry
             * lock on every character; the UI input path stays responsive. */
            static uint32_t key_telemetry_sample = 0U;
            if ((++key_telemetry_sample & 0x0FU) == 0U) log_telemetry(1, scancode);
            if (c >= 'A' && c <= 'Z') {
                int is_upper = shift_pressed ^ caps_lock;
                if (!is_upper) c = (char)(c + 32);
            } else if (c >= 'a' && c <= 'z') {
                int is_upper = shift_pressed ^ caps_lock;
                if (is_upper) c = (char)(c - 32);
            }

            if (window_is_app(active_window_id)) {
                send_key_event_to_active_service(code, modifiers, c);
            } else if (active_window_id == 0) {
                /* Typing always returns a scrolled console to its live bottom. */
                console_scroll_to_bottom();
                int prev_win = active_window_id;
                window_set_active(0);
                uint32_t console_w = windows[0].w;

                if (ctrl_pressed) {
                    if (c == 'c' || c == 'C') {
                        if (text_selected) { memcpy(sys_clipboard, cmd_buffer, cmd_idx); sys_clipboard[cmd_idx] = '\0'; }
                    } else if (c == 'v' || c == 'V') {
                        if (text_selected) {
                            draw_rect(20 + (16 * 6), cursor_y, cmd_idx * 16, 16, 20, 25, 30);
                            cmd_idx = 0; cursor_x = 20 + (16 * 6); text_selected = 0;
                        }
                        for (int i = 0; sys_clipboard[i] != '\0' && cmd_idx < 255; i++) {
                            cmd_buffer[cmd_idx++] = sys_clipboard[i];
                            draw_char(cursor_x, cursor_y, sys_clipboard[i], 0, 255, 255);
                            cursor_x += 16;
                            if (cursor_x >= console_w - 40) { cursor_x = 20; shell_newline(); }
                        }
                    } else if (c == 'a' || c == 'A') {
                        text_selected = 1;
                        uint32_t temp_x = 20 + (16 * 6);
                        for (uint32_t i = 0; i < cmd_idx; i++) {
                            draw_rect(temp_x, cursor_y, 16, 16, 0, 100, 200);
                            draw_char(temp_x, cursor_y, cmd_buffer[i], 255, 255, 255);
                            temp_x += 16;
                        }
                    } else if (c == 's' || c == 'S') execute_command("SAVE");
                    window_set_active(prev_win);
                    arkm_apic_eoi();
                    return;
                }

                if (text_selected && c != 0) {
                    draw_rect(20 + (16 * 6), cursor_y, cmd_idx * 16, 16, 20, 25, 30);
                    cmd_idx = 0; cursor_x = 20 + (16 * 6); text_selected = 0;
                }
                if (c == '\b') {
                    if (cmd_idx > 0) { cmd_idx--; cursor_x -= 16; draw_rect(cursor_x, cursor_y, 16, 16, 20, 25, 30); }
                } else if (c == '\n') {
                    cmd_buffer[cmd_idx] = '\0'; execute_command(cmd_buffer);
                } else if (c == '\t') {
                    if (cmd_idx < 255) { cmd_buffer[cmd_idx++] = ' '; cmd_buffer[cmd_idx++] = ' '; cmd_buffer[cmd_idx++] = ' '; cmd_buffer[cmd_idx++] = ' '; }
                } else if (c != 0 && cmd_idx < 255) {
                    cmd_buffer[cmd_idx++] = c; draw_char(cursor_x, cursor_y, c, 0, 255, 255); cursor_x += 16;
                    if (cursor_x >= console_w - 40) { cursor_x = 20; shell_newline(); }
                }
                window_set_active(prev_win);
            }
        }
    }
    if (active_window_id == WINDOW_SPECIAL_CONSOLE) {
        compositor_mark_damage((int)cursor_x - 16, (int)cursor_y, 34, 16);
    } else {
        compositor_mark_full_dirty();
    }
    if (total_cpu_cores > 2U) apic_send_wakeup(local_apic_ids[2]);
    arkm_apic_eoi();
}

void arkm_i8042_poll_fallback(void) {
    uint64_t saved_flags = 0U;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(saved_flags) :: "memory");
    for (uint32_t drained = 0U; drained < 16U; ++drained) {
        uint8_t status = inb(0x64U);
        if ((status & 0x01U) == 0U) break;
        if (status & 0x20U) mouse_handler();
        else keyboard_handler();
    }
    if (saved_flags & (1ULL << 9)) __asm__ volatile("sti" ::: "memory");
}

void compositor_draw_mouse_pointer(uint32_t* dst, uint32_t pitch) {
    /* 12x16 arrow: '#' is a dark outline, 'W' is its bright fill. */
    static const char pointer[16][13] = {
        "#...........", "##..........", "#W#.........", "#WW#........",
        "#WWW#.......", "#WWWW#......", "#WWWWW#.....", "#WWWWWW#....",
        "#WWWWWWW#...", "#WWWWWWWW#..", "#WWWWWWWW#..", "#WWWW#WW#...",
        "#WW#..WW#...", "#W#....WW#..", "##.....WW#..", "........##.."
    };
    int base_x = sys_mouse.x;
    int base_y = sys_mouse.y;
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 12; x++) {
            char px = pointer[y][x];
            if (px == '.') continue;
            int sx = base_x + x;
            int sy = base_y + y;
            if (sx < 0 || sy < 0 || sx >= (int)screen_width || sy >= (int)screen_height) continue;
            dst[(uint32_t)sy * pitch + (uint32_t)sx] = (px == '#') ? 0x000000U : 0xF5FBFFU;
        }
    }
}

void arkm_x7_hid_mouse_apply(const uint8_t* r,uint32_t len) {
    static uint8_t first_motion_logged = 0;
    if (!r || len < 3U) return;
    int dx = (int)(int8_t)r[1];
    int dy = (int)(int8_t)r[2];
    int wheel = (len > 3U) ? (int)(int8_t)r[3] : 0;
    if (!first_motion_logged && (dx || dy)) {
        qemu_serial_write("[ARKM-HID] first mouse motion report received\n");
        first_motion_logged = 1U;
    }
    mouse_process_packet(dx, dy, r[0], wheel);
    arkm_x_hid_mouse_events++;
}
