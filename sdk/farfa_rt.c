/* farfa_rt.c - démarrage d'une application FarfaOS et petites fonctions de chaînes.
 * Compilé avec chaque application (construire.sh s'en charge). */
#include "farfa.h"

const FarfaAPI *farfa;

/* point d'entrée appelé par FarfaOS : renvoie 0 si l'application est trop récente pour ce système.
 * FARFA_API_MIN : version de l'API dont l'application a besoin (1 par défaut ; un paquet qui
 * contient des ressources demande de lui-même la version 2, voir farfapack.py). */
#ifndef FARFA_API_MIN
#define FARFA_API_MIN 1
#endif
int farfa_debut(const FarfaAPI *api, int fichier) {
    if (!api || api->version < FARFA_API_MIN) return 0;
    farfa = api;
    principal(fichier);
    return 1;
}

void *memcpy(void *d, const void *s, taille_t n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memmove(void *d, const void *s, taille_t n) {
    char *a = d; const char *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void *memset(void *d, int c, taille_t n) { char *a = d; while (n--) *a++ = (char)c; return d; }
int memcmp(const void *x, const void *y, taille_t n) {
    const unsigned char *a = x, *b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}
taille_t strlen(const char *s) { taille_t n = 0; while (s[n]) n++; return n; }
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)); return r; }
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char *a, const char *b, taille_t n) {
    for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) return 0; }
    return 0;
}
void copier_chaine(char *d, const char *s, int taille) {
    int i = 0;
    if (taille <= 0) return;
    while (s[i] && i < taille - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}
int formater(char *tampon, const char *format, ...) {
    __builtin_va_list a;
    __builtin_va_start(a, format);
    int n = farfa->formater_va(tampon, format, a);
    __builtin_va_end(a);
    return n;
}
int nombre(const char *s) {
    int v = 0, neg = 0;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}
