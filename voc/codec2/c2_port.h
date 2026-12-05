/*
 * c2_port.h - force-included (-include) into every upstream Codec 2 file of the cfw build.
 *
 * Keeps the upstream sources unmodified:
 *  - __EMBEDDED__: tables const, codec2_malloc/calloc/free come from c2_alloc.c (a fixed pool, no heap)
 *  - plain malloc/calloc/free calls in nlp.c / kiss_fft*.c are mapped to the same pool
 *  - stdio: fprintf/printf/fopen/fwrite compiled out (no newlib stdio in the firmware), assert off (NDEBUG),
 *    abort() / exit() -> trap (only reached on internal errors)
 */
#ifndef C2_PORT_H
#define C2_PORT_H

#ifndef __EMBEDDED__
#define __EMBEDDED__ 1
#endif
#ifndef NDEBUG
#define NDEBUG 1
#endif

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

void *codec2_malloc(size_t size);
void *codec2_calloc(size_t nmemb, size_t size);
void codec2_free(void *ptr);

#define malloc(n) codec2_malloc(n)
#define calloc(n, s) codec2_calloc((n), (s))
#define free(p) codec2_free(p)

#ifndef C2_PORT_KEEP_STDIO
#define fprintf(...) ((void)0)
#define printf(...) ((void)0)
/* codec2.c can dump ML features to files (codec2_open_mlfeat, never called here): no files in the firmware */
static inline FILE *c2_fopen(const char *n, const char *m) { (void)n; (void)m; return (FILE *)0; }
static inline int c2_fclose(FILE *f) { (void)f; return 0; }
static inline size_t c2_fwrite(const void *p, size_t s, size_t n, FILE *f) { (void)p; (void)s; (void)n; (void)f; return 0; }
#define fopen c2_fopen
#define fclose c2_fclose
#define fwrite c2_fwrite
#endif
#define abort() __builtin_trap()
#define exit(c) ((void)(c), __builtin_trap())

#endif
