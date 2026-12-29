/*
  system.c: what the system says about changes. inotify on Linux, FSEvents on a
  Mac. places/system.bx is its only user.

  A watch is a number that BinX chooses. It has sources: on Linux one for each
  folder, on a Mac one for each folder that was asked for, with all that is in it.
  What the system says waits here as hints until `watch_hints` takes them. No call
  waits for anything: a process of BinX sleeps until the system says something about
  the descriptor that `watch_bell` gives.

  A hint: the source (11 letters), what happened (3), the number that joins the two
  halves of a rename (6), the path inside the source, a 0 and a `/`.

  FSEvents and not kqueue on a Mac, because kqueue wants an open file for each
  thing that is watched, and a program may have 256 of them when nobody changed
  that. FSEvents calls a function on a thread of the system, which only writes the
  hint down, under a lock.
*/

#include "common.h"

#include <pthread.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "binx.h"

enum {
    MADE = 1,
    GONE = 2,
    WRITTEN = 4,
    DETAILS = 8,
    MOVED_FROM = 16,
    MOVED_TO = 32,
    IS_FOLDER = 64,
    ITSELF = 128, /* the folder of the source, and not something in it */
    LOST = 256,   /* there was too much to keep: look at everything */
    OPENED = 512,
    READ = 1024,
    CLOSED = 2048,          /* after writing */
    CLOSED_UNWRITTEN = 4096,
    TOUCHED = 8192, /* something happened there, and no more is known */
    RENAMED = 16384, /* on a Mac: it has or had another name */
};

/* What a program can ask for beside the changes: the letters of the setting. */
#define ACCESS (OPENED | READ | CLOSED | CLOSED_UNWRITTEN)

struct watch;

typedef struct source {
    int64_t id;
    struct watch *of;
    struct source *next;
    void *stream;
    char *real; /* the path as the system says it, without a `/` at the end */
    size_t real_len;
    bool flat;
} source;

typedef struct watch {
    int64_t key;
    struct watch *next;
    int64_t wants;
    size_t room;
    pthread_mutex_t lock; /* for the hints alone */
    text hints;
    bool lost;
    source *sources;
    int64_t last;
    int fd;
    int bell[2]; /* on a Mac: a pipe with something in it when there are hints */
    bool rung;
} watch;

static watch *watches; /* one call at a time: see binx.json */

#ifdef __APPLE__
static void ring(watch *w);
#endif

static watch *watch_of(int64_t key) {
    for (watch *w = watches; w; w = w->next) {
        if (w->key == key) return w;
    }
    return NULL;
}

static void hint(watch *w, int64_t id, int what, uint32_t pair, const char *path, size_t len) {
    pthread_mutex_lock(&w->lock);
    if (w->hints.len > w->room || w->hints.full) {
        w->lost = true;
    } else {
        text_number(&w->hints, (uint64_t)id, 11);
        text_number(&w->hints, (uint64_t)what, 3);
        text_number(&w->hints, pair, 6);
        text_name(&w->hints, path, len);
        text_add(&w->hints, "\0/", 2);
    }
#ifdef __APPLE__
    ring(w);
#endif
    pthread_mutex_unlock(&w->lock);
}

/* ================================================================ Linux */

#ifdef __linux__

#include <sys/inotify.h>

static int bell_of(watch *w) {
    return w->fd;
}

static void hush(watch *w) {
    (void)w;
}

static int64_t begin(watch *w) {
    w->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    return w->fd < 0 ? -letter_of(errno) : 0;
}

static void end(watch *w) {
    close(w->fd);
}

static int64_t add(watch *w, const char *path, bool top, bool flat) {
    (void)top;
    (void)flat;
    uint32_t mask = IN_CREATE | IN_DELETE | IN_MODIFY | IN_ATTRIB | IN_MOVED_FROM | IN_MOVED_TO |
                    IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR | IN_EXCL_UNLINK;
    if (w->wants & OPENED) mask |= IN_OPEN;
    if (w->wants & READ) mask |= IN_ACCESS;
    if (w->wants & CLOSED) mask |= IN_CLOSE_WRITE;
    if (w->wants & CLOSED_UNWRITTEN) mask |= IN_CLOSE_NOWRITE;
    int id = inotify_add_watch(w->fd, path, mask);
    return id < 0 ? -letter_of(errno) : id;
}

static void drop(watch *w, int64_t id) {
    inotify_rm_watch(w->fd, (int)id);
}

/* From the system to the hints, as long as there is room. */
static void collect(watch *w) {
    static const struct {
        uint32_t theirs;
        int ours;
    } names[] = {
        {IN_CREATE, MADE}, {IN_DELETE, GONE}, {IN_MODIFY, WRITTEN}, {IN_ATTRIB, DETAILS},
        {IN_MOVED_FROM, MOVED_FROM}, {IN_MOVED_TO, MOVED_TO}, {IN_ISDIR, IS_FOLDER},
        {IN_DELETE_SELF, ITSELF}, {IN_MOVE_SELF, ITSELF}, {IN_UNMOUNT, ITSELF},
        {IN_OPEN, OPENED}, {IN_ACCESS, READ}, {IN_CLOSE_WRITE, CLOSED},
        {IN_CLOSE_NOWRITE, CLOSED_UNWRITTEN},
    };
    char part[65536] __attribute__((aligned(__alignof__(struct inotify_event))));
    while (w->hints.len <= w->room) {
        ssize_t n = read(w->fd, part, sizeof part);
        if (n <= 0) return;
        for (char *p = part; p < part + n;) {
            struct inotify_event *e = (struct inotify_event *)p;
            p += sizeof *e + e->len;
            if (e->mask & IN_Q_OVERFLOW) {
                w->lost = true;
                continue;
            }
            int what = 0;
            for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
                if (e->mask & names[i].theirs) what |= names[i].ours;
            }
            /* A folder that is opened and closed is this package reading it. */
            if (what & IS_FOLDER) what &= ~ACCESS;
            if ((what & ~IS_FOLDER) == 0) continue;
            size_t len = e->len ? strlen(e->name) : 0;
            if (!len) what |= ITSELF;
            hint(w, e->wd, what, e->cookie, e->name, len);
        }
    }
}

#else

/* ================================================================ macOS */

#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <fcntl.h>

/* FSEvents is in a framework, and a package can't ask for one: it's opened here,
   the first time. Everything it needs is named, so no header is needed either. */
typedef const void *ref;
typedef void (*heard)(ref, void *, size_t, void *, const uint32_t *, const uint64_t *);

typedef struct {
    long version;
    void *info;
    void *retain, *release, *describe;
} context;

static struct {
    bool tried;
    ref (*text)(ref, const char *, uint32_t);
    ref (*list)(ref, const void **, long, const void *);
    const void *callbacks;
    void (*release)(ref);
    void *(*make)(ref, heard, context *, ref, uint64_t, double, uint32_t);
    void (*queue)(void *, dispatch_queue_t);
    unsigned char (*start)(void *);
    void (*stop)(void *);
    void (*invalidate)(void *);
    void (*let_go)(void *);
    dispatch_queue_t thread;
} fs;

static bool ready(void) {
    if (!fs.tried) {
        fs.tried = true;
        void *l = dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_LAZY);
        if (l) {
            *(void **)&fs.text = dlsym(l, "CFStringCreateWithCString");
            *(void **)&fs.list = dlsym(l, "CFArrayCreate");
            fs.callbacks = dlsym(l, "kCFTypeArrayCallBacks");
            *(void **)&fs.release = dlsym(l, "CFRelease");
            *(void **)&fs.make = dlsym(l, "FSEventStreamCreate");
            *(void **)&fs.queue = dlsym(l, "FSEventStreamSetDispatchQueue");
            *(void **)&fs.start = dlsym(l, "FSEventStreamStart");
            *(void **)&fs.stop = dlsym(l, "FSEventStreamStop");
            *(void **)&fs.invalidate = dlsym(l, "FSEventStreamInvalidate");
            *(void **)&fs.let_go = dlsym(l, "FSEventStreamRelease");
            fs.thread = dispatch_queue_create("binx.watch", NULL);
        }
    }
    return fs.text && fs.list && fs.callbacks && fs.release && fs.make && fs.queue && fs.start &&
           fs.stop && fs.invalidate && fs.let_go && fs.thread;
}

/* On the thread of the system. */
static void tell(ref stream, void *info, size_t count, void *paths, const uint32_t *flags,
                 const uint64_t *ids) {
    (void)stream;
    (void)ids;
    source *s = info;
    for (size_t i = 0; i < count; i++) {
        const char *path = ((const char **)paths)[i];
        size_t len = strlen(path);
        uint32_t f = flags[i];
        int what = TOUCHED;
        if (f & 0x7) what |= LOST;             /* must look again, dropped by either side */
        if (f & 0xC0) what |= ITSELF;          /* a disk came or went */
        if (f & 0x100) what |= MADE;
        if (f & 0x200) what |= GONE;
        if (f & 0x800) what |= RENAMED;
        if (f & 0x20000) what |= IS_FOLDER;
        while (len > 1 && path[len - 1] == '/') len--;
        bool inside = len > s->real_len && !memcmp(path, s->real, s->real_len) &&
                      path[s->real_len] == '/';
        if (!inside) {
            /* The folder itself: its own dates change with each name in it. */
            if (what & (LOST | ITSELF)) hint(s->of, s->id, what | ITSELF, 0, "", 0);
            else if (len == s->real_len && (f & 0x4F00)) hint(s->of, s->id, ITSELF, 0, "", 0);
            continue;
        }
        const char *rest = path + s->real_len + 1;
        size_t rest_len = len - s->real_len - 1;
        if (s->flat && memchr(rest, '/', rest_len) && !(what & LOST)) continue;
        hint(s->of, s->id, what, 0, rest, rest_len);
    }
}

static int bell_of(watch *w) {
    return w->bell[0];
}

/* With the lock, both. */
static void ring(watch *w) {
    if (!w->rung) w->rung = write(w->bell[1], "", 1) == 1;
}

static void hush(watch *w) {
    char some[8];
    while (w->rung && read(w->bell[0], some, sizeof some) > 0) {
    }
    w->rung = false;
}

static int64_t begin(watch *w) {
    if (!ready()) return -'s';
    if (pipe(w->bell) != 0) return -letter_of(errno);
    for (int i = 0; i < 2; i++) {
        fcntl(w->bell[i], F_SETFL, O_NONBLOCK);
        fcntl(w->bell[i], F_SETFD, FD_CLOEXEC);
    }
    return 0;
}

static void nothing(void *unused) {
    (void)unused;
}

static void forget(source *s) {
    fs.stop(s->stream);
    fs.invalidate(s->stream);
    /* What it was telling just now ends first. */
    dispatch_sync_f(fs.thread, NULL, nothing);
    fs.let_go(s->stream);
    free(s->real);
    free(s);
}

static void end(watch *w) {
    while (w->sources) {
        source *s = w->sources;
        w->sources = s->next;
        forget(s);
    }
    close(w->bell[0]);
    close(w->bell[1]);
}

static int64_t add(watch *w, const char *path, bool top, bool flat) {
    if (!top) return 0; /* the source of the folder above tells about it */
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -letter_of(errno);
    char real[4096];
    int known = fcntl(fd, F_GETPATH, real);
    int code = errno;
    close(fd);
    if (known < 0) return -letter_of(code);
    /* The same folder is the same source, as on Linux. */
    size_t real_len = strcmp(real, "/") ? strlen(real) : 0;
    for (source *s = w->sources; s; s = s->next) {
        if (s->flat == flat && s->real_len == real_len && !memcmp(s->real, real, real_len)) return s->id;
    }
    source *s = calloc(1, sizeof *s);
    char *copy = strdup(real);
    if (!s || !copy) {
        free(s);
        free(copy);
        return -'m';
    }
    s->id = ++w->last;
    s->of = w;
    s->real = copy;
    s->real_len = real_len;
    s->flat = flat;
    ref name = fs.text(NULL, real, 0x08000100); /* UTF-8 */
    ref names = name ? fs.list(NULL, &name, 1, fs.callbacks) : NULL;
    context c = {.info = s};
    /* At once and not in groups, and file by file. Without the flag for the folder
       itself: for each one that would keep all the folders above it open. */
    if (names) s->stream = fs.make(NULL, tell, &c, names, UINT64_MAX, 0, 0x2 | 0x10);
    if (names) fs.release(names);
    if (name) fs.release(name);
    if (!s->stream) {
        free(copy);
        free(s);
        return -'s';
    }
    fs.queue(s->stream, fs.thread);
    if (!fs.start(s->stream)) { /* a sandbox, or too many of them */
        forget(s);
        return -'s';
    }
    s->next = w->sources;
    w->sources = s;
    return s->id;
}

static void drop(watch *w, int64_t id) {
    for (source **at = &w->sources; *at; at = &(*at)->next) {
        source *s = *at;
        if (s->id != id) continue;
        *at = s->next;
        forget(s);
        return;
    }
}

static void collect(watch *w) {
    (void)w;
}

#endif

/* ================================================================ for BinX */

/* A new watch under the number `key`: 0, or a letter below 0 (`k`: taken). `wants`: OPENED and
   its like, where the system can say so. `room`: bytes that may wait here. */
int64_t watch_open(int64_t key, int64_t wants, int64_t room) {
    if (watch_of(key)) return -'k';
    watch *w = calloc(1, sizeof *w);
    if (!w) return -'m';
    w->key = key;
    w->wants = wants;
    w->room = (size_t)room;
    int64_t code = begin(w);
    if (code < 0) {
        free(w);
        return code;
    }
    pthread_mutex_init(&w->lock, NULL);
    text_add(&w->hints, "+", 1); /* the first letter of the next answer */
    w->next = watches;
    watches = w;
    return 0;
}

/* Nothing happens when it's closed already. */
void watch_close(int64_t key) {
    for (watch **at = &watches; *at; at = &(*at)->next) {
        watch *w = *at;
        if (w->key != key) continue;
        *at = w->next;
        end(w);
        pthread_mutex_destroy(&w->lock);
        free(w->hints.data);
        free(w);
        return;
    }
}

/* Listens to a folder: the number of its source, 0 when another source tells about
   it already, or a letter below 0. `top`: it was asked for, or is behind a link.
   `flat`: without what is in its folders. The same folder twice may have the same
   number. */
int64_t watch_folder(int64_t key, binx_text path, bool top, bool flat) {
    watch *w = watch_of(key);
    if (!w) return -'c';
    char *p = path_of(path.data, path.len);
    if (!p) return -letter_of(errno);
    int64_t id = add(w, p, top, flat);
    free(p);
    return id;
}

void watch_drop(int64_t key, int64_t id) {
    watch *w = watch_of(key);
    if (w) drop(w, id);
}

/* The descriptor that has something to read when the system said something, or -1. */
int64_t watch_bell(int64_t key) {
    watch *w = watch_of(key);
    return w ? bell_of(w) : -1;
}

/* What was said since the last time: `+` or, when some of it was lost, `!`, then the
   hints. `-c` when there is no such watch (any more). */
binx_result watch_hints(int64_t key) {
    watch *w = watch_of(key);
    if (!w) return binx_give("-c", 2);
    collect(w);
    pthread_mutex_lock(&w->lock);
    hush(w);
    text t = {0};
    bool lost = w->lost || w->hints.full;
    if (lost || w->hints.len > 1) {
        t = w->hints;
        w->hints = (text){0};
        text_add(&w->hints, "+", 1);
        w->lost = false;
    }
    pthread_mutex_unlock(&w->lock);
    if (t.len > 0 && lost) t.data[0] = '!';
    binx_result r = t.len > 0 && !t.full ? binx_give(t.data, t.len) : binx_give(lost ? "!" : "+", 1);
    free(t.data);
    return r;
}

/* For the tests: as if the system had said it. An empty path is about the folder
   itself, and LOST alone means that the system's own queue was full. */
void watch_say(int64_t key, int64_t id, int64_t what, int64_t pair, binx_text path) {
    watch *w = watch_of(key);
    if (!w) return;
    if (what == LOST) {
        w->lost = true;
        return;
    }
    pthread_mutex_lock(&w->lock);
    text_number(&w->hints, (uint64_t)id, 11);
    text_number(&w->hints, (uint64_t)what, 3);
    text_number(&w->hints, (uint64_t)pair, 6);
    text_add(&w->hints, path.data, path.len);
    text_add(&w->hints, "\0/", 2);
    pthread_mutex_unlock(&w->lock);
}
