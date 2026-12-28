/*
  common.h: what the two C files share. How names and numbers are written is
  explained in places/disk.bx, which reads them.
*/
#ifndef WATCH_COMMON_H
#define WATCH_COMMON_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ================================================================ text that grows */

typedef struct {
    char *data;
    size_t len;
    size_t room;
    bool full; /* there was no memory */
} text;

static inline char *text_more(text *t, size_t len) {
    if (t->full) return NULL;
    if (t->len + len > t->room) {
        size_t room = (t->len + len) * 2 + 256;
        char *data = realloc(t->data, room);
        if (!data) {
            t->full = true;
            return NULL;
        }
        t->data = data;
        t->room = room;
    }
    char *at = t->data + t->len;
    t->len += len;
    return at;
}

static inline void text_add(text *t, const char *data, size_t len) {
    char *at = text_more(t, len);
    if (at) memcpy(at, data, len);
}

/* A number, 6 bits to a letter from '0' to 'o', the lowest first. */
static inline void text_number(text *t, uint64_t n, int letters) {
    char *at = text_more(t, (size_t)letters);
    if (!at) return;
    for (int i = 0; i < letters; i++) {
        at[i] = (char)('0' + (n & 63));
        n >>= 6;
    }
}

/* ================================================================ names */

/* How many bytes the letter at `p` has, or 0 when it isn't UTF-8. */
static inline size_t letter_at(const unsigned char *p, size_t left) {
    unsigned char c = p[0];
    if (c < 0x80) return c ? 1 : 0;
    size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
    if (c < 0xC2 || c > 0xF4 || left < n) return 0;
    for (size_t i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) return 0;
    }
    if (c == 0xE0 && p[1] < 0xA0) return 0;
    if (c == 0xED && p[1] > 0x9F) return 0;
    if (c == 0xF0 && p[1] < 0x90) return 0;
    if (c == 0xF4 && p[1] > 0x8F) return 0;
    return n;
}

/* A name or a path as text: a byte that isn't UTF-8 is a 0 and two letters. */
static inline void text_name(text *t, const char *name, size_t len) {
    static const char hex[] = "0123456789abcdef";
    const unsigned char *p = (const unsigned char *)name;
    size_t from = 0;
    for (size_t i = 0; i < len;) {
        size_t n = letter_at(p + i, len - i);
        if (n > 0) {
            i += n;
            continue;
        }
        text_add(t, name + from, i - from);
        char odd[3] = {0, hex[p[i] >> 4], hex[p[i] & 15]};
        text_add(t, odd, 3);
        from = ++i;
    }
    text_add(t, name + from, len - from);
}

static inline int hex_of(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* The other way round: a path for the system, to free. NULL, with errno, when a
   0 in it isn't one of ours: the system would end the path there. */
static inline char *path_of(const char *data, size_t len) {
    char *out = malloc(len + 1);
    if (!out) {
        errno = ENOMEM;
        return NULL;
    }
    size_t at = 0;
    for (size_t i = 0; i < len; i++) {
        if (data[i]) {
            out[at++] = data[i];
            continue;
        }
        int high = i + 2 < len ? hex_of(data[i + 1]) : -1;
        int low = i + 2 < len ? hex_of(data[i + 2]) : -1;
        if (high < 0 || low < 0 || high * 16 + low < 128) {
            free(out);
            errno = EINVAL;
            return NULL;
        }
        out[at++] = (char)(high * 16 + low);
        i += 2;
    }
    out[at] = 0;
    return out;
}

/* What went wrong, as a letter: places/disk.bx has their meaning. */
static inline char letter_of(int code) {
    switch (code) {
    case ENOENT: case ENOTDIR: case ESTALE: return 'n';
    case EACCES: case EPERM: return 'p';
    case ENOSPC: return 'w';
    case EMFILE: return 'f';
    case ENFILE: return 'F';
    case ENOMEM: return 'm';
    case ENOSYS: case EOPNOTSUPP: return 's';
    case EINVAL: case ENAMETOOLONG: case ELOOP: return 'i';
    case EBADF: return 'c';
    default: return 'o';
    }
}

#endif
