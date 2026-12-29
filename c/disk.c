/*
  disk.c: what is at a path, what a folder holds, and parts of files. BinX's own
  `fs` can't yet read a name that isn't UTF-8, say when a file was made, or read
  from a pipe without waiting. places/disk.bx is its only user.

  Nothing is kept between two calls, but for the files that are followed, which
  have a number (`watch_follow`). No call waits for anything but a disk.
*/

#include "common.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#else
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/vnode.h>
#endif

#include "binx.h"

/* ================================================================ one record */

typedef struct {
    char kind; /* f, d, l or o */
    bool linked; /* it's what a link leads to */
    uint64_t size, changed, touched, made, disk, number;
    uint32_t mode, owner, group;
} facts;

static char kind_of(uint32_t mode) {
    switch (mode & S_IFMT) {
    case S_IFREG: return 'f';
    case S_IFDIR: return 'd';
    case S_IFLNK: return 'l';
    default: return 'o';
    }
}

static uint64_t ns(int64_t seconds, int64_t rest) {
    return (uint64_t)seconds * 1000000000u + (uint64_t)rest;
}

static facts of_stat(const struct stat *s) {
    return (facts){
        .kind = kind_of(s->st_mode),
        .size = (uint64_t)s->st_size,
#ifdef __linux__
        .changed = ns(s->st_mtim.tv_sec, s->st_mtim.tv_nsec),
        .touched = ns(s->st_ctim.tv_sec, s->st_ctim.tv_nsec),
        .disk = (uint64_t)major(s->st_dev) << 32 | minor(s->st_dev),
#else
        .changed = ns(s->st_mtimespec.tv_sec, s->st_mtimespec.tv_nsec),
        .touched = ns(s->st_ctimespec.tv_sec, s->st_ctimespec.tv_nsec),
        .made = ns(s->st_birthtimespec.tv_sec, s->st_birthtimespec.tv_nsec),
        .disk = (uint64_t)(uint32_t)s->st_dev,
#endif
        .number = s->st_ino,
        .mode = s->st_mode & 07777,
        .owner = s->st_uid,
        .group = s->st_gid,
    };
}

/* The facts of a name in an open folder, or of the open file itself (""). */
static bool ask(int folder, const char *name, bool follow, facts *out) {
#ifdef __linux__
    /* `stat` doesn't say when a file was made. Where the kernel or a container
       refuses `statx`, it's `stat` all the same. */
    struct statx x;
    int flags = (follow ? 0 : AT_SYMLINK_NOFOLLOW) | (*name ? 0 : AT_EMPTY_PATH);
    if (syscall(SYS_statx, folder, name, flags, STATX_BASIC_STATS | STATX_BTIME, &x) == 0) {
        *out = (facts){
            .kind = kind_of(x.stx_mode),
            .size = x.stx_size,
            .changed = ns(x.stx_mtime.tv_sec, x.stx_mtime.tv_nsec),
            .touched = ns(x.stx_ctime.tv_sec, x.stx_ctime.tv_nsec),
            .made = x.stx_mask & STATX_BTIME ? ns(x.stx_btime.tv_sec, x.stx_btime.tv_nsec) : 0,
            .disk = (uint64_t)x.stx_dev_major << 32 | x.stx_dev_minor,
            .number = x.stx_ino,
            .mode = x.stx_mode & 07777,
            .owner = x.stx_uid,
            .group = x.stx_gid,
        };
        return true;
    }
    if (errno != ENOSYS && errno != EPERM) return false;
#endif
    struct stat s;
    int gone = *name ? fstatat(folder, name, &s, follow ? 0 : AT_SYMLINK_NOFOLLOW)
                     : fstat(folder, &s);
    if (gone) return false;
    *out = of_stat(&s);
    return true;
}

/* What is at a name. With `follow`, of a link: what it leads to, if anything. */
static bool facts_of(int folder, const char *name, bool follow, facts *out) {
    if (!ask(folder, name, false, out)) return false;
    if (follow && out->kind == 'l') {
        facts behind;
        if (ask(folder, name, true, &behind)) {
            *out = behind;
            out->linked = true;
        }
    }
    return true;
}

/* places/disk.bx reads these by their place. */
#define FACTS 82

static void add_facts(text *t, const facts *f) {
    char head[2] = {f->kind, f->linked ? 'y' : 'n'};
    text_add(t, head, 2);
    text_number(t, f->disk, 11);
    text_number(t, f->number, 11);
    text_number(t, f->made, 11);
    text_number(t, f->size, 11);
    text_number(t, f->changed, 11);
    text_number(t, f->mode, 2);
    text_number(t, f->owner, 6);
    text_number(t, f->group, 6);
    text_number(t, f->touched, 11);
}

static binx_result answer(text *t) {
    binx_result r = t->full ? binx_give("-m", 2) : binx_give(t->data ? t->data : "", t->len);
    free(t->data);
    return r;
}

static binx_result failed(int code) {
    char out[2] = {'-', letter_of(code)};
    return binx_give(out, 2);
}

/* For the tests: what is at paths that start like this can't be looked at (1), listed
   (2) or both (3), and the letter says why. 4: no memory for several
   at once. Everything else goes on as it is. */
static struct {
    char *path;
    int64_t what;
    char letter;
} pretended;

void watch_pretend(binx_text path, int64_t what, int64_t letter) {
    free(pretended.path);
    pretended.path = what ? path_of(path.data, path.len) : NULL;
    pretended.what = what;
    pretended.letter = (char)letter;
}

static bool is_pretended(const char *path, int64_t what) {
    return pretended.path && (pretended.what & what) &&
           !strncmp(path, pretended.path, strlen(pretended.path));
}

static binx_result pretend(char *path) {
    char out[2] = {'-', pretended.letter};
    free(path);
    return binx_give(out, 2);
}

/* What is at `path`: `+` and its facts, or `-` and why not. */
binx_result watch_look(binx_text path, bool follow) {
    char *p = path_of(path.data, path.len);
    if (!p) return failed(errno);
    if (is_pretended(p, 1)) return pretend(p);
    facts f;
    bool there = facts_of(AT_FDCWD, p, follow, &f);
    int code = errno;
    free(p);
    if (!there) return failed(code);
    text t = {0};
    text_add(&t, "+", 1);
    add_facts(&t, &f);
    return answer(&t);
}

/* ================================================================ a folder */

typedef struct {
    size_t at; /* where it starts in the text */
    size_t len;
} row;

typedef struct {
    const char *data;
    size_t len;
} line;

/* What one folder holds, while it's read. The memory is used again for the next one. */
typedef struct {
    text raw;
    row *rows;
    size_t count, room;
    line *lines;
    size_t lines_room;
    bool folders; /* only these are kept */
} holding;

static void let_go(holding *h) {
    free(h->raw.data);
    free(h->rows);
    free(h->lines);
}

static void hold(holding *h, const char *name, const facts *f) {
    if (h->folders && f->kind != 'd') return;
    if (h->count == h->room) {
        size_t room = h->room * 2 + 64;
        row *more = realloc(h->rows, room * sizeof *more);
        if (!more) {
            h->raw.full = true;
            return;
        }
        h->rows = more;
        h->room = room;
    }
    size_t at = h->raw.len;
    text_add(&h->raw, "/", 1);
    text_name(&h->raw, name, strlen(name));
    size_t len = h->raw.len - at;
    text_add(&h->raw, "\0/", 2);
    add_facts(&h->raw, f);
    h->rows[h->count++] = (row){at, len};
}

/* One name, asked by itself. The code is why the whole folder can't be read, or 0. */
static int hold_one(holding *h, int fd, const char *name, bool follow) {
    if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) return 0;
    facts f;
    if (facts_of(fd, name, follow, &f)) {
        hold(h, name, &f);
        return 0;
    }
    /* Gone since: as if it had never been there. But a folder that shows its names and
       nothing else can't be read. */
    return errno == EACCES ? EACCES : 0;
}

#ifdef __linux__
/* As the kernel gives them: `opendir` would take memory and three more calls for
   each folder. */
typedef struct {
    uint64_t number;
    int64_t next;
    uint16_t length;
    uint8_t kind;
    char name[];
} kernel_name;

static int read_names(holding *h, int fd, bool follow) {
    _Alignas(8) char part[16384];
    int code = 0;
    long got;
    while (!h->raw.full && (got = syscall(SYS_getdents64, fd, part, sizeof part)) != 0) {
        if (got < 0) return errno;
        for (long at = 0; at < got;) {
            const kernel_name *e = (const void *)(part + at);
            at += e->length;
            if (h->folders && e->kind != DT_DIR && e->kind != DT_UNKNOWN && !(follow && e->kind == DT_LNK)) continue;
            int why = hold_one(h, fd, e->name, follow);
            if (why) code = why;
        }
    }
    return code;
}
#else
static int read_names(holding *h, int fd, bool follow) {
    int own = dup(fd); /* closedir closes it */
    DIR *d = own < 0 ? NULL : fdopendir(own);
    if (!d) {
        int code = errno;
        if (own >= 0) close(own);
        return code;
    }
    int code = 0;
    struct dirent *e;
    while (errno = 0, (e = readdir(d)) != NULL) {
        int why = hold_one(h, fd, e->d_name, follow);
        if (why) code = why;
        if (h->raw.full) break;
    }
    /* Half a folder isn't one: what is missing would be told as removed. */
    if (errno && !h->raw.full) code = errno;
    closedir(d);
    return code;
}

/* A Mac gives the names of a folder with all their facts, many at a time. It's asked
   that way for plain files, and what else is there one by one: a folder's size, for
   instance, isn't in the answer. -1 when this disk can't. */
static int read_many(holding *h, int fd, bool follow) {
    struct attrlist want = {
        .bitmapcount = ATTR_BIT_MAP_COUNT,
        .commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_ERROR | ATTR_CMN_NAME | ATTR_CMN_DEVID |
                      ATTR_CMN_OBJTYPE | ATTR_CMN_CRTIME | ATTR_CMN_MODTIME | ATTR_CMN_CHGTIME |
                      ATTR_CMN_OWNERID | ATTR_CMN_GRPID | ATTR_CMN_ACCESSMASK | ATTR_CMN_FLAGS |
                      ATTR_CMN_FILEID,
        .fileattr = ATTR_FILE_DATALENGTH,
    };
    const attrgroup_t all = want.commonattr & ~ATTR_CMN_ERROR;
    size_t size = 65536;
    char *part = malloc(size);
    if (!part) return -1;
    int code = 0, got;
    bool begun = false;
    while (!h->raw.full && (got = getattrlistbulk(fd, &want, part, size, 0)) != 0) {
        if (got < 0) {
            code = begun ? errno : -1;
            break;
        }
        begun = true;
        const char *entry = part;
        for (int i = 0; i < got; i++) {
            uint32_t length;
            attribute_set_t given;
            memcpy(&length, entry, 4);
            memcpy(&given, entry + 4, sizeof given);
            const char *p = entry + 4 + sizeof given;
            entry += length;
#define TAKE(what, to) (given.commonattr & (what) ? (memcpy(&(to), p, sizeof(to)), p += sizeof(to), 0) : 0)
            uint32_t trouble = 0, type = 0, owner = 0, group = 0, mode = 0, flags = 0;
            attrreference_t name = {0};
            dev_t disk = 0;
            struct timespec made = {0}, changed = {0}, touched = {0};
            uint64_t number = 0;
            off_t bytes = 0;
            TAKE(ATTR_CMN_ERROR, trouble);
            const char *name_at = p;
            TAKE(ATTR_CMN_NAME, name);
            TAKE(ATTR_CMN_DEVID, disk);
            TAKE(ATTR_CMN_OBJTYPE, type);
            TAKE(ATTR_CMN_CRTIME, made);
            TAKE(ATTR_CMN_MODTIME, changed);
            TAKE(ATTR_CMN_CHGTIME, touched);
            TAKE(ATTR_CMN_OWNERID, owner);
            TAKE(ATTR_CMN_GRPID, group);
            TAKE(ATTR_CMN_ACCESSMASK, mode);
            TAKE(ATTR_CMN_FLAGS, flags);
            TAKE(ATTR_CMN_FILEID, number);
#undef TAKE
            if (!(given.commonattr & ATTR_CMN_NAME)) continue;
            if (h->folders && type == VREG) continue;
            const char *n = name_at + name.attr_dataoffset;
            bool whole = !trouble && (given.commonattr & all) == all && (given.fileattr & ATTR_FILE_DATALENGTH);
            if (!whole || type != VREG || flags & UF_COMPRESSED) {
                int why = hold_one(h, fd, n, follow);
                if (why) code = why;
                continue;
            }
            memcpy(&bytes, p, sizeof bytes);
            hold(h, n, &(facts){
                .kind = 'f',
                .size = (uint64_t)bytes,
                .changed = ns(changed.tv_sec, changed.tv_nsec),
                .touched = ns(touched.tv_sec, touched.tv_nsec),
                .made = ns(made.tv_sec, made.tv_nsec),
                .disk = (uint64_t)(uint32_t)disk,
                .number = number,
                .mode = mode & 07777,
                .owner = owner,
                .group = group,
            });
        }
    }
    free(part);
    return code;
}
#endif

static int by_name(const void *a, const void *b) {
    const line *x = a, *y = b;
    int d = memcmp(x->data, y->data, x->len < y->len ? x->len : y->len);
    if (d) return d;
    return x->len < y->len ? -1 : x->len > y->len;
}

/* What a folder holds, sorted: `+`, then `/`, the name, a 0 and a `/`, and the
   facts, for each. Or `-` and why not. Several threads may be here. */
static void list_to(text *out, holding *h, const char *data, size_t len, bool follow) {
    h->raw.len = h->count = 0;
    h->raw.full = false;
    char letter = 0;
    char *p = path_of(data, len);
    int fd = -1;
    if (!p) {
        letter = letter_of(errno);
    } else if (is_pretended(p, 2)) {
        letter = pretended.letter;
    } else if ((fd = open(p, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) < 0) {
        letter = letter_of(errno);
    }
    free(p);
    if (!letter) {
#ifdef __APPLE__
        int code = read_many(h, fd, follow);
        if (code < 0) code = read_names(h, fd, follow);
#else
        int code = read_names(h, fd, follow);
#endif
        close(fd);
        if (code) letter = letter_of(code);
    }
    if (!letter && h->count > h->lines_room) {
        free(h->lines);
        h->lines_room = h->count * 2;
        h->lines = malloc(h->lines_room * sizeof *h->lines);
        if (!h->lines) h->lines_room = 0, h->raw.full = true;
    }
    if (!letter && h->raw.full) letter = letter_of(ENOMEM);
    if (letter) {
        text_add(out, "-", 1);
        text_add(out, &letter, 1);
        return;
    }
    text_add(out, "+", 1);
    for (size_t i = 0; i < h->count; i++) h->lines[i] = (line){h->raw.data + h->rows[i].at, h->rows[i].len};
    if (h->count) qsort(h->lines, h->count, sizeof *h->lines, by_name);
    char *to = text_more(out, h->raw.len);
    for (size_t i = 0; to && i < h->count; i++) {
        size_t whole = h->lines[i].len + 2 + FACTS;
        memcpy(to, h->lines[i].data, whole);
        to += whole;
    }
}

/* Several folders at once: most of the time goes to waiting for the system, and it
   can answer more than one. */
#define HANDS 4

typedef struct {
    size_t from, len; /* its path */
    int hand;         /* whose answer it is, and where */
    size_t at, end;
} asked;

typedef struct {
    const char *paths;
    asked *all;
    size_t count;
    bool follow, folders;
    text out[HANDS];
    atomic_size_t next;
    atomic_int hands;
} work;

static void *hand(void *arg) {
    work *w = arg;
    int me = atomic_fetch_add(&w->hands, 1);
    text out = {0};
    holding h = {.folders = w->folders};
    size_t i;
    while ((i = atomic_fetch_add(&w->next, 1)) < w->count) {
        asked *a = &w->all[i];
        a->hand = me;
        a->at = out.len;
        list_to(&out, &h, w->paths + a->from, a->len, w->follow);
        a->end = out.len;
    }
    let_go(&h);
    w->out[me] = out;
    return NULL;
}

/* `paths` has a `\0/` between two of them. For each, in the same order: how long its
   answer is, in 8 letters, and the answer. */
binx_result watch_lists(binx_text paths, bool follow, bool folders) {
    size_t count = 1;
    for (size_t i = 0; i + 1 < paths.len; i++) count += !paths.data[i] && paths.data[i + 1] == '/';
    work w = {.paths = paths.data, .count = count, .follow = follow, .folders = folders, .all = calloc(count, sizeof(asked))};
    text all = {.full = !w.all || pretended.what & 4};
    if (!all.full) {
        size_t from = 0, at = 0;
        for (size_t i = 0; i < paths.len; i++) {
            if (paths.data[i] || i + 1 == paths.len || paths.data[i + 1] != '/') continue;
            w.all[at].from = from;
            w.all[at++].len = i - from;
            from = i + 2;
        }
        w.all[at] = (asked){.from = from, .len = paths.len - from};

        /* A thread costs about as much as reading a few folders. */
        size_t more = count / 8 < HANDS - 1 ? count / 8 : HANDS - 1, begun = 0;
        pthread_t others[HANDS];
        while (begun < more && !pthread_create(&others[begun], NULL, hand, &w)) begun++;
        hand(&w);
        for (size_t i = 0; i < begun; i++) pthread_join(others[i], NULL);
        size_t whole = count * 8;
        for (int i = 0; i < HANDS; i++) {
            whole += w.out[i].len;
            all.full = all.full || w.out[i].full;
        }
        all.data = all.full ? NULL : malloc(whole);
        all.room = whole;
        all.full = !all.data;
        for (size_t i = 0; i < count; i++) {
            const asked *a = &w.all[i];
            text_number(&all, a->end - a->at, 8);
            if (!all.full) text_add(&all, w.out[a->hand].data + a->at, a->end - a->at);
        }
        for (int i = 0; i < HANDS; i++) free(w.out[i].data);
    }
    free(w.all);
    return answer(&all);
}

binx_result watch_list(binx_text path, bool follow, bool folders) {
    text one = {0};
    holding h = {.folders = folders};
    list_to(&one, &h, path.data, path.len, follow);
    let_go(&h);
    return answer(&one);
}

/* What is written in a link: `+` and the path, or why not. */
binx_result watch_link(binx_text path) {
    char *p = path_of(path.data, path.len);
    if (!p) return failed(errno);
    char to[4097];
    ssize_t n = readlink(p, to, sizeof to);
    int code = errno;
    free(p);
    if (n < 0) return failed(code);
    text t = {0};
    text_add(&t, "+", 1);
    text_name(&t, to, (size_t)n);
    return answer(&t);
}

/* The path from `/`, without links and `..`: `+` and the path, or why not. */
binx_result watch_real(binx_text path) {
    char *p = path_of(path.data, path.len);
    if (!p) return failed(errno);
    char *real = realpath(p, NULL);
    int code = errno;
    free(p);
    if (!real) return failed(code);
    text t = {0};
    text_add(&t, "+", 1);
    text_name(&t, real, strlen(real));
    free(real);
    return answer(&t);
}

/* A small file, at most so many bytes of it. */
binx_result watch_text(binx_text path, int64_t most) {
    char *p = path_of(path.data, path.len);
    if (!p) return binx_none();
    int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    free(p);
    if (fd < 0) return binx_none();
    text t = {0};
    bool good = true;
    while (good && (int64_t)t.len < most) {
        size_t want = (size_t)most - t.len < 65536 ? (size_t)most - t.len : 65536;
        char *at = text_more(&t, want);
        if (!at) break;
        ssize_t n = read(fd, at, want);
        t.len -= want - (n > 0 ? (size_t)n : 0);
        good = n > 0;
    }
    close(fd);
    binx_result r = t.full ? binx_none() : binx_give(t.data ? t.data : "", t.len);
    free(t.data);
    return r;
}

/* Whether the system tells about changes on the disk that a folder is on. Of one
   on another computer it only tells what this one does. */
bool watch_is_told(binx_text path) {
    char *p = path_of(path.data, path.len);
    if (!p) return true;
    struct statfs s;
    int failed_to = statfs(p, &s);
    free(p);
    if (failed_to) return true;
#ifdef __linux__
    switch ((uint32_t)s.f_type) {
    case 0x6969:     /* nfs */
    case 0x517B:     /* smb */
    case 0xFF534D42: /* cifs */
    case 0xFE534D42: /* smb2 */
    case 0x01021997: /* 9p, as virtual machines share folders */
    case 0x65735546: /* fuse and virtiofs: sshfs, Docker Desktop */
    case 0x00C36400: /* ceph */
    case 0x5346414F: /* afs */
    case 0x73757245: /* coda */
    case 0x9FA0:     /* proc */
    case 0x62656572: /* sysfs */
        return false;
    default:
        return true;
    }
#else
    return (s.f_flags & MNT_LOCAL) != 0;
#endif
}

/* ================================================================ contents */

/* A number for the bytes from `from` on, at most `count` of them, that goes on
   from `sum`: FNV-1a, 8 bytes at a time. -1 when it can't be read. */
bool watch_sum(binx_text path, int64_t from, int64_t count, int64_t sum, int64_t *out) {
    char *p = path_of(path.data, path.len);
    if (!p) return false;
    int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    free(p);
    if (fd < 0) return false;
    uint64_t h = (uint64_t)sum;
    unsigned char *part = malloc(65536);
    bool good = part != NULL;
    while (good && count > 0) {
        size_t want = count < 65536 ? (size_t)count : 65536;
        ssize_t n = pread(fd, part, want, from);
        if (n < 0) good = false;
        if (n <= 0) break;
        ssize_t i = 0;
        for (; i + 8 <= n; i += 8) {
            uint64_t word;
            memcpy(&word, part + i, 8);
            h = (h ^ word) * 0x100000001b3u;
            h ^= h >> 29;
        }
        for (; i < n; i++) h = (h ^ part[i]) * 0x100000001b3u;
        from += n;
        count -= n;
    }
    free(part);
    close(fd);
    *out = (int64_t)(h & INT64_MAX);
    return good;
}

/* ================================================================ files that are followed */

typedef struct open_file {
    int64_t key;
    int fd;
    struct open_file *next;
} open_file;

static open_file *files;

static open_file *file_of(int64_t key) {
    for (open_file *f = files; f; f = f->next) {
        if (f->key == key) return f;
    }
    return NULL;
}

void watch_leave(int64_t key) {
    for (open_file **at = &files; *at; at = &(*at)->next) {
        open_file *f = *at;
        if (f->key != key) continue;
        *at = f->next;
        close(f->fd);
        free(f);
        return;
    }
}

/* Opens a file under the number `key`: `+` and its facts, or why not (`k`: taken). A pipe
   without a writer doesn't make it wait. */
binx_result watch_follow(int64_t key, binx_text path) {
    if (file_of(key)) return binx_give("-k", 2);
    char *p = path_of(path.data, path.len);
    if (!p) return failed(errno);
    int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    int code = errno;
    free(p);
    if (fd < 0) return failed(code);
    facts f;
    open_file *one = malloc(sizeof *one);
    if (!one || !ask(fd, "", false, &f)) {
        code = one ? errno : ENOMEM;
        free(one);
        close(fd);
        return failed(code);
    }
    if (f.kind == 'd') {
        free(one);
        close(fd);
        return binx_give("-d", 2);
    }
    *one = (open_file){key, fd, files};
    files = one;
    text t = {0};
    text_add(&t, "+", 1);
    add_facts(&t, &f);
    return answer(&t);
}

/* Up to `count` bytes from `from` (-1: the next ones of a pipe). Empty at the end,
   none when it can't be read. */
binx_result watch_read(int64_t key, int64_t from, int64_t count) {
    open_file *f = file_of(key);
    if (!f) return binx_none();
    char *part = malloc((size_t)count);
    if (!part) return binx_none();
    ssize_t n = from < 0 ? read(f->fd, part, (size_t)count) : pread(f->fd, part, (size_t)count, from);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) n = 0;
    binx_result r = n < 0 ? binx_none() : binx_give(part, (size_t)n);
    free(part);
    return r;
}

