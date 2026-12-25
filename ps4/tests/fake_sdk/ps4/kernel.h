// The console's kernel as ps4/prx/game.c sees it, made up by the test that includes game.c.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
extern const intptr_t KERNEL_ADDRESS_ALLPROC;
uint32_t kernel_get_fw_version(void);
uint64_t kernel_getlong(intptr_t);
uint32_t kernel_getint(intptr_t);
int kernel_copyout(intptr_t, void *, size_t);
int kernel_copyin(const void *, intptr_t, size_t);
int kernel_dynlib_handle(pid_t, const char *, uint32_t *);
intptr_t kernel_dynlib_mapbase_addr(pid_t, uint32_t);
uint64_t kernel_get_ucred_authid(pid_t);
uint64_t kernel_get_ucred_attrs(pid_t);
int kernel_get_ucred_caps(pid_t, uint8_t[16]);
int kernel_set_ucred_authid(pid_t, uint64_t);
int kernel_set_ucred_caps(pid_t, const uint8_t[16]);
int kernel_set_ucred_attrs(pid_t, uint64_t);
