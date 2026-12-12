/* inc/stdlib.h - le strict nécessaire pour les bibliothèques de lib/ (FarfaOS n'a pas de libc) */
#ifndef FARFA_STDLIB_H
#define FARFA_STDLIB_H
#include <stddef.h>
void *malloc(size_t n);
void *calloc(size_t n, size_t m);
void *realloc(void *p, size_t n);
void free(void *p);
static inline int abs(int x) { return x < 0 ? -x : x; }
#endif
