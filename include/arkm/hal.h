#ifndef ARKM_HAL_H
#define ARKM_HAL_H

#include "arkm/types.h"

extern qemu_hal_state_t qemu_hal_state;
extern arkm_x_virt_state_t arkm_xvirt;
extern uint8_t arkm_x8_qemu_profile;
int qemu_detect_hypervisor(void);
void qemu_serial_init(void);
void qemu_serial_write_char(char c);
void qemu_serial_write(const char* text);
void qemu_hal_init(void);
void qemu_hal_tick(void);
const char* arkm_xvirt_status_name(void);
void arkm_x_write_dec_line(const char* label, uint32_t value);
void arkm_x_write_hex_line(const char* label, uint64_t value);
void arkm_xvirt_probe(void);
int arkm_xselftest_mem(void);
int arkm_xselftest_huge(void);
int arkm_xselftest_vm(void);
int arkm_xselftest_ns(void);
int arkm_xselftest_net(void);
int arkm_xselftest_power(void);
int arkm_xselftest_virt(void);
arkm_x_test_result_t arkm_xselftest_all(void);
void arkm_x7_serial_u32(const char* label, uint32_t value);
int arkm_x7_svm_run_guest(void);
int arkm_x8_detect_qemu(void);
void arkm_x7_write_dec_line(const char* label,uint32_t value);

#endif /* ARKM_HAL_H */
