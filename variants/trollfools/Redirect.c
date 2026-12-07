/* Local experiment only. Darwin arm64 / iOS 15 ABI; no SDK headers. */
#include <stddef.h>
#include <stdarg.h>
#ifdef RA_TEST
#include <errno.h>
#define RA_ERRNO errno
#else
extern int *__error(void);
#define RA_ERRNO (*__error())
#endif
extern void *dlsym(void *, const char *);
typedef struct { const char *name; void *base; const char *symbol; void *address; } RAImage;
extern int dladdr(const void *, RAImage *);
extern size_t strlen(const char *);
extern int strcmp(const char *, const char *);
extern int strncmp(const char *, const char *, size_t);
extern int memcmp(const void *, const void *, size_t);
extern int snprintf(char *, size_t, const char *, ...);
extern long read(int, void *, size_t);
extern long write(int, const void *, size_t);
extern int open(const char *, int, ...);
extern int _NSGetExecutablePath(char *, unsigned int *);
extern void MSHookFunction(void *, void *, void **) __attribute__((weak_import));
extern int close(int);
extern int fcntl(int, int, ...);
extern char *getcwd(char *, size_t);
extern char *getenv(const char *);
extern void syslog(int, const char *, ...);

/* XNU values, NOT Linux values. mode_t is uint16_t, promoted to int. */
enum { RA_CREAT=0x200, RA_TRUNC=0x400, RA_ACCMODE=3,
       RA_CLOEXEC=0x1000000, RA_NOFOLLOW=0x100, RA_NONBLOCK=4,
       RA_GETPATH=50, RA_CWD=-2, RA_PATHMAX=1024 };
#define RA_MODULE "/var/containers/Bundle/Application/DC4265EE-3174-4CF5-B2DE-EC62AD9007A0/Reynard.app/Frameworks/GeckoView.framework/Frameworks/modules/addons/AddonSettings.sys.mjs"
#define RA_MODULE_SUFFIX "/Frameworks/GeckoView.framework/Frameworks/modules/addons/AddonSettings.sys.mjs"
#ifdef RA_SINGLE_FILE
static char module_path[RA_PATHMAX];
#else
static const char module_path[] = RA_MODULE;
#endif
#ifdef RA_TEST
static const char private_module_path[] = "/private" RA_MODULE;
#endif
#include "payload.h"
static int (*original_open)(const char *, int, ...);
static int (*original_openat)(int, const char *, int, ...);
static char replacement[RA_PATHMAX];
static __thread unsigned busy;
static int enabled; /* Published only after both trampolines are available. */

static void log_error(const char *message, int error) {
    int saved = RA_ERRNO;
    syslog(3, "[ReynardAddonRedirect] %s (errno=%d)", message, error);
    RA_ERRNO = saved;
}
static int equals_path(const char *path, const char *expected) {
    if (!strncmp(path, "/private/", 9)) path += 8;
    return !strcmp(path, expected);
}
static const char *leaf(const char *path) {
    const char *name = path;
    for (; *path; path++) if (*path == '/') name = path + 1;
    return name;
}
static int cache_name(const char *name) {
    if (!strcmp(name, "scriptCache.bin")) return 2;
    if (!strcmp(name, "startupCache.8.little")) return 3;
    return 0;
}
static char cache_dir[RA_PATHMAX];
/* Require the exact startupCache directory of a disposable profile. */
static int configure_cache(const char *home, const char *dir) {
    static const char prefix[] = "/var/mobile/Containers/Data/Application/";
    size_t home_len, dir_len;
    cache_dir[0] = 0;
    if (!home || !dir) return 0;
    if (!strncmp(home, "/private/", 9)) home += 8;
    if (!strncmp(dir, "/private/", 9)) dir += 8;
    if (strncmp(home, prefix, sizeof(prefix)-1)) return 0;
    const char *uuid = home + sizeof(prefix)-1;
    if (strlen(uuid) != 36) return 0;
    for (size_t i = 0; i < 36; i++) {
        char c = uuid[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return 0; }
        else if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') ||
                   (c >= 'a' && c <= 'f'))) return 0;
    }
    home_len = strlen(home); dir_len = strlen(dir);
    if (dir_len <= home_len || dir_len >= sizeof(cache_dir) ||
        strncmp(dir, home, home_len) || dir[home_len] != '/' ||
        strcmp(leaf(dir), "startupCache")) return 0;
    for (const char *p = dir+home_len+1; *p;) {
        const char *end = p;
        while (*end && *end != '/') end++;
        if (end == p || (p[0]=='.' && (end-p==1 || (end-p==2 && p[1]=='.')))) return 0;
        p = *end ? end+1 : end;
    }
    snprintf(cache_dir, sizeof(cache_dir), "%s", dir);
    return 1;
}
static int cache_path(const char *path, int kind) {
    size_t len = strlen(cache_dir);
    if (!kind || !len) return 0;
    if (cache_dir[0] == '*' && cache_dir[1] == '\0') {
        return cache_name(leaf(path)) == kind;
    }
    if (!strncmp(path, "/private/", 9)) path += 8;
    return !strncmp(path, cache_dir, len) && path[len] == '/' &&
           cache_name(path+len+1) == kind;
}
static int match_path(const char *path, int kind) {
    if (kind == 1) return equals_path(path, module_path) ? 1 : 0;
    return cache_path(path, kind) ? kind : 0;
}
static int eligible(const char *path, int flags, int at, int directory) {
    char base[RA_PATHMAX], joined[RA_PATHMAX];
    int n, kind;
    /* Reject writes, creates, truncation, append, locks and unknown flags. */
    if (!path || (flags & RA_ACCMODE) ||
        (flags & ~(RA_CLOEXEC | RA_NOFOLLOW | RA_NONBLOCK))) return 0;
    const char *name = leaf(path);
    kind = !strcmp(name, "AddonSettings.sys.mjs") ? 1 : cache_name(name);
    if (!kind) return 0;
    if (path[0] == '/') return match_path(path, kind);
    if (!at && kind == 1) return 0; /* Relative module open() passes through. */
    if (directory == RA_CWD) {
        if (!getcwd(base, sizeof(base))) return 0;
    } else {
        if (fcntl(directory, RA_GETPATH, base) < 0) return 0;
        base[sizeof(base)-1] = '\0';
    }
    n = snprintf(joined, sizeof(joined), "%s/%s", base, path);
    return n > 0 && (size_t)n < sizeof(joined) ? match_path(joined, kind) : 0;
}
static int forward(int at, int directory, const char *path, int flags, int mode) {
    /* If a broken installer invokes us without publishing a trampoline, do
       not call the now-patched entry point or dereference a null pointer. */
    if ((at && !original_openat) || (!at && !original_open)) {
        RA_ERRNO = 5; /* Darwin EIO */
        return -1;
    }
    if (at) {
        if (flags & RA_CREAT) return original_openat(directory, path, flags, mode);
        return original_openat(directory, path, flags);
    }
    if (flags & RA_CREAT) return original_open(path, flags, mode);
    return original_open(path, flags);
}
static void log_once(unsigned bit, const char *message) {
    static unsigned seen;
    if (!(__atomic_fetch_or(&seen, bit, __ATOMIC_RELAXED) & bit))
        syslog(5, "[ReynardAddonRedirect] %s", message);
}
static int dispatch(int at, int directory, const char *path, int flags, int mode) {
    int result, kind, saved = RA_ERRNO, error;
    if (busy || !__atomic_load_n(&enabled, __ATOMIC_ACQUIRE))
        return forward(at, directory, path, flags, mode);
    busy++;
    kind = eligible(path, flags, at, directory);
    if (kind >= 2) {
        log_once(1u << kind, kind == 2 ? "scriptCache.bin read -> ENOENT" :
                 "startupCache.8.little read -> ENOENT");
        RA_ERRNO = 2; /* Darwin ENOENT: no existing cache presented to Gecko. */
        result = -1;
        goto done;
    }
    if (kind == 1) {
        RA_ERRNO = saved;
        /* Use the same API and flags. An absolute path ignores openat's dirfd. */
        result = forward(at, directory, replacement, flags, mode);
        if (result >= 0) {
            error = RA_ERRNO;
            log_once(1u, "AddonSettings.sys.mjs replacement fd returned");
            RA_ERRNO = error;
            goto done;
        }
        error = RA_ERRNO;
        log_error("replacement open failed; using original", error);
    }
    RA_ERRNO = saved;
    result = forward(at, directory, path, flags, mode);
done:
    error = RA_ERRNO;
    busy--;
    RA_ERRNO = error;
    return result;
}
static int hooked_open(const char *path, int flags, ...) {
    int mode = 0;
    if (flags & RA_CREAT) {
        va_list args; va_start(args, flags); mode = va_arg(args, int); va_end(args);
    }
    return dispatch(0, RA_CWD, path, flags, mode);
}
static int hooked_openat(int directory, const char *path, int flags, ...) {
    int mode = 0;
    if (flags & RA_CREAT) {
        va_list args; va_start(args, flags); mode = va_arg(args, int); va_end(args);
    }
    return dispatch(1, directory, path, flags, mode);
}
#ifdef RA_SINGLE_FILE
static int configure_module_path(void) {
    char executable[RA_PATHMAX];
    unsigned int size = sizeof(executable);
    if (_NSGetExecutablePath(executable, &size)) return 0;
    size_t length = strlen(executable);
    if (length < 9 || strcmp(executable + length - 8, "/Reynard")) return 0;
    int n = snprintf(module_path, sizeof(module_path), "%.*s%s",
                     (int)(length - 8), executable, RA_MODULE_SUFFIX);
    return n > 0 && (size_t)n < sizeof(module_path);
}
static int write_payload(void) {
    int fd = open(replacement, 1 | RA_CREAT | RA_TRUNC | RA_CLOEXEC, 0600);
    if (fd < 0) return 0;
    size_t used = 0;
    while (used < sizeof(expected_patched) - 1) {
        long n = write(fd, expected_patched + used, sizeof(expected_patched) - 1 - used);
        if (n < 0 && RA_ERRNO == 4) continue;
        if (n <= 0) { int error = RA_ERRNO; close(fd); RA_ERRNO = error ? error : 5; return 0; }
        used += (size_t)n;
    }
    int error = RA_ERRNO;
    if (close(fd) < 0) return 0;
    RA_ERRNO = error;
    return 1;
}
#endif
static int verify_file(const char *path, const unsigned char *expected) {
    unsigned char data[sizeof(expected_original)];
    size_t used = 0;
    int fd;
    extern int open(const char *, int, ...);
    /* Preflight runs before this project installs any hooks. */
#ifndef RA_TEST
    fd = open(path, RA_CLOEXEC | RA_NOFOLLOW | RA_NONBLOCK);
#else
    fd = original_open(path, RA_CLOEXEC | RA_NOFOLLOW | RA_NONBLOCK);
#endif
    if (fd < 0) return 0;
    while (used < sizeof(data)) {
        long n = read(fd, data + used, sizeof(data) - used);
        if (n < 0 && RA_ERRNO == 4) continue; /* Darwin EINTR */
        if (n < 0) { int error = RA_ERRNO; close(fd); RA_ERRNO = error; return 0; }
        if (!n) break;
        used += (size_t)n;
    }
    close(fd);
    /* Arrays include a trailing NUL: one extra byte detects overlong files. */
    if (used != sizeof(data)-1 || memcmp(data, expected, used)) {
        RA_ERRNO = 22; /* EINVAL: wrong size or content. */
        return 0;
    }
    return 1;
}
#ifndef RA_TEST
__attribute__((constructor)) static void initialize(void) {
#ifndef RA_SINGLE_FILE
    RAImage image;
    size_t length;
#endif
    void (*hook)(void *, void *, void **);
    void *open_symbol, *openat_symbol;
    int saved = RA_ERRNO;
    busy++;
    open_symbol = dlsym((void *)-2, "open"); /* Darwin RTLD_DEFAULT */
    openat_symbol = dlsym((void *)-2, "openat");
    hook = (void (*)(void *, void *, void **))dlsym((void *)-2, "MSHookFunction");
    if (!hook) hook = (void (*)(void *, void *, void **))&MSHookFunction;
    if (!open_symbol || !openat_symbol || !hook) {
        log_error("disabled: open/openat or loaded MSHookFunction unavailable", 0);
        goto done;
    }
#ifdef RA_SINGLE_FILE
    if (!configure_module_path()) {
        log_error("disabled: executable/bundle path unavailable", 0); goto done;
    }
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp/";
    size_t tmp_length = strlen(tmp);
    int n = snprintf(replacement, sizeof(replacement), "%s%sReynardAddonRedirect.AddonSettings.sys.mjs",
                     tmp, tmp[tmp_length - 1] == '/' ? "" : "/");
    if (n <= 0 || (size_t)n >= sizeof(replacement)) {
        log_error("disabled: temporary resource path too long", 0); goto done;
    }
    if (!verify_file(replacement, expected_patched) && !write_payload()) {
        log_error("disabled: embedded payload write failed", RA_ERRNO); goto done;
    }
    if (!verify_file(replacement, expected_patched)) {
        log_error("disabled: embedded payload verification failed", RA_ERRNO); goto done;
    }
#else
    if (!dladdr((const void *)&initialize, &image) || !image.name || image.name[0] != '/') {
        log_error("disabled: dylib absolute location unavailable", 0); goto done;
    }
    length = strlen(image.name);
    while (length && image.name[length-1] != '/') length--;
    if (!length || length + sizeof("ReynardAddonRedirect/AddonSettings.sys.mjs") > sizeof(replacement)) {
        log_error("disabled: resource path too long", 0); goto done;
    }
    snprintf(replacement, sizeof(replacement), "%.*sReynardAddonRedirect/AddonSettings.sys.mjs",
             (int)length, image.name);
    if (!verify_file(replacement, expected_patched)) {
        log_error("disabled: resource exact-byte preflight failed", RA_ERRNO); goto done;
    }
#endif
    if (!verify_file(module_path, expected_original)) {
        log_error("disabled: original exact-byte preflight failed", RA_ERRNO); goto done;
    }
    if (!configure_cache(getenv("HOME"), getenv("REYNARD_ADDON_TEST_CACHE_DIR"))) {
#ifdef RA_CACHE_WILDCARD
        cache_dir[0] = '*';
        cache_dir[1] = '\0';
        syslog(5, "[ReynardAddonRedirect] startupCache path unavailable; read-only leaf wildcard enabled");
#else
        log_error("disabled: disposable profile startupCache path missing or invalid", 0); goto done;
#endif
    }
    hook(open_symbol, (void *)&hooked_open, (void **)&original_open);
    hook(openat_symbol, (void *)&hooked_openat, (void **)&original_openat);
    /* MSHookFunction returns void. No fabricated success/rollback semantics. */
    if (!original_open || !original_openat) {
        log_error("disabled: missing trampoline after hook request", 0); goto done;
    }
    __atomic_store_n(&enabled, 1, __ATOMIC_RELEASE);
    syslog(5, "[ReynardAddonRedirect] exact-byte preflight passed; hooks requested");
done:
    busy--;
    RA_ERRNO = saved;
}
#endif
