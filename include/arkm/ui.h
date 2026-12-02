#ifndef ARKM_UI_H
#define ARKM_UI_H

#include "arkm/types.h"

extern int compositor_enabled;
extern volatile uint32_t dashboard_refresh_pending;
extern volatile uint32_t compositor_frames;
extern volatile uint8_t kernel_ui_fullscreen;
extern int fullscreen_saved_console_x, fullscreen_saved_console_y;
extern int fullscreen_saved_console_w, fullscreen_saved_console_h;
extern int fullscreen_saved_dashboard_x, fullscreen_saved_dashboard_y;
extern int fullscreen_saved_dashboard_w, fullscreen_saved_dashboard_h;
extern uint8_t fullscreen_saved_dashboard_visible;
extern volatile uint32_t console_history_head;
extern volatile uint32_t console_history_count;
extern volatile uint32_t virtual_scroll_pos;
extern uint8_t console_caret_visible;
extern uint8_t console_caret_was_active;
extern uint32_t console_caret_last_blink_tick;
extern int last_intent;
extern char sys_clipboard[256];
void compositor_mark_full_dirty(void);
void compositor_mark_damage(int x, int y, int w, int h);
uint32_t console_shell_bottom(uint32_t console_h);
void console_history_push_top(void);
void console_scroll_by(int rows);
void console_scroll_to_bottom(void);
void console_scroll_to_top(void);
void draw_scrollbar(uint32_t console_w, uint32_t console_h);
void shell_newline();
int kernel_scroll_active_vertical(int direction);
void toggle_kernel_fullscreen(void);
void draw_hardware_discovery_drawer(void);
void shell_dashboard_print_label_value(const char* label, const char* value, uint8_t lr, uint8_t lg, uint8_t lb, uint8_t vr, uint8_t vg, uint8_t vb);
uint32_t* console_view_source_row(uint32_t buffer_y);
void compositor_draw_console_scrollbar(uint32_t* dst, uint32_t pitch);
void compositor_draw_console_caret(uint32_t* dst, uint32_t pitch);
void compositor_run();
void dashboard_compact_text(int win_id, int x, int y, const char *text, uint8_t r, uint8_t g, uint8_t b);
void dashboard_compact_row(int y, const char *label, const char *value, uint8_t vr, uint8_t vg, uint8_t vb);
void draw_dashboard();
void print_prompt();
void tokenize_intent(char* raw_cmd, char* clean_cmd);
int classify_intent(char* clean_cmd);
void shell_send_ping(void);
void execute_command(char* cmd);
int arkm6_shell_resolve_path(const char* input, char* out, size_t out_size);
int arkm6_shell_contains(const char* hay, const char* needle);
int arkm6_shell_copy_file(const char* src, const char* dst);
int arkm6_shell_read_all(const char* path, uint8_t** out_buf, uint32_t* out_len);
int arkm6_posix_shell_command(const char* command);
int arkm_x_shell_command(const char* command);
int arkm_x_completion_shell(const char* command);
int arkm_x7_shell(const char* c);

#endif /* ARKM_UI_H */
