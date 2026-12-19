/* See the headers beside this file. Built with -fno-builtin, or the loops
 * below would be compiled back into calls to themselves; the __builtin_ forms
 * become one memory.copy / memory.fill instruction. */
#include "string.h"

void *memcpy(void *d, const void *s, size_t n)
{
    return __builtin_memcpy(d, s, n);
}

void *memmove(void *d, const void *s, size_t n)
{
    return __builtin_memmove(d, s, n);
}

void *memset(void *d, int c, size_t n)
{
    return __builtin_memset(d, c, n);
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (; n > 0; n--, x++, y++) {
        if (*x != *y) {
            return *x - *y;
        }
    }
    return 0;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n > 0; n--, a++, b++) {
        if (*a != *b || *a == '\0') {
            return (unsigned char)*a - (unsigned char)*b;
        }
    }
    return 0;
}

int strcmp(const char *a, const char *b)
{
    return strncmp(a, b, (size_t)-1);
}

char *strchr(const char *s, int c)
{
    for (; *s != (char)c; s++) {
        if (*s == '\0') {
            return NULL;
        }
    }
    return (char *)s;
}

char *strcpy(char *d, const char *s)
{
    return __builtin_memcpy(d, s, strlen(s) + 1);
}
