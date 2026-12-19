/* The few libc names the panel code uses, for the WebAssembly build. */
#pragma once
#include <stdarg.h>
#include <stddef.h>
int lv_snprintf(char *buf, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#define snprintf lv_snprintf
#define printf(...) ((void)0)
