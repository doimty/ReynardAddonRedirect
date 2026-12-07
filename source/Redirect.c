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
extern void *memcpy(void *, const void *, size_t);
extern void *memmove(void *, const void *, size_t);
extern int snprintf(char *, size_t, const char *, ...);
extern long read(int, void *, size_t);
extern int close(int);
extern int fcntl(int, int, ...);
extern char *getcwd(char *, size_t);
extern char *getenv(const char *);
extern void syslog(int, const char *, ...);
extern long write(int, const void *, size_t);
extern int rename(const char *, const char *);
extern void *dlopen(const char *, int);
extern int open(const char *, int, ...);

/* XNU values, NOT Linux values. mode_t is uint16_t, promoted to int. */
enum { RA_WRONLY=1, RA_CREAT=0x200, RA_TRUNC=0x400, RA_ACCMODE=3,
       RA_CLOEXEC=0x1000000, RA_NOFOLLOW=0x100, RA_NONBLOCK=4,
       RA_GETPATH=50, RA_CWD=-2, RA_PATHMAX=1024 };
#include "payload.h"
#ifdef RA_TEST
#define RA_MODULE "/var/containers/Bundle/Application/00000000-0000-0000-0000-000000000000/Reynard.app/Frameworks/GeckoView.framework/Frameworks/modules/addons/AddonSettings.sys.mjs"
static const char module_path[] = RA_MODULE;
static const char private_module_path[] = "/private" RA_MODULE;
#else
extern int _NSGetExecutablePath(char *, unsigned int *);
static char module_path[RA_PATHMAX];
#endif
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
    if (!strncmp(expected, "/private/", 9)) expected += 8;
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
#ifndef RA_TEST
static int configure_module_path(void) {
    static const char suffix[] = "/Frameworks/GeckoView.framework/Frameworks/modules/addons/AddonSettings.sys.mjs";
    static const char executable_name[] = "/Reynard";
    char executable[RA_PATHMAX];
    unsigned int size = sizeof(executable);
    size_t length;
    int n;
    if (_NSGetExecutablePath(executable, &size)) return 0;
    length = strlen(executable);
    if (length <= sizeof(executable_name)-1 ||
        strcmp(executable + length - (sizeof(executable_name)-1), executable_name)) return 0;
    length -= sizeof(executable_name)-1;
    n = snprintf(module_path, sizeof(module_path), "%.*s%s",
                 (int)length, executable, suffix);
    return n > 0 && (size_t)n < sizeof(module_path);
}
#endif

/* Force unsigned extensions on, with no pref to flip: turn
   makeConstant("REQUIRE_SIGNING", true) into (..., false), plus the langpack
   twin. On official builds the MOZ_REQUIRE_SIGNING branch runs and pins the
   constant to false; on unbranded builds the else branch already defaults the
   pref to false. Either way xpinstall.signatures.required stops mattering, so
   nobody has to set it over the 6000 debugging port any more. Output is one
   or two bytes longer than the input. Returns 0 (leave the module alone) when
   the REQUIRE_SIGNING constant is not present. */
static int replace_once(unsigned char *buf, size_t *len, size_t cap,
                        const char *find, const char *with) {
    size_t find_len = strlen(find), with_len = strlen(with), i;
    for (i = 0; i + find_len <= *len; i++) {
        if (memcmp(buf + i, find, find_len)) continue;
        if (*len - find_len + with_len > cap) return 0;
        memmove(buf + i + with_len, buf + i + find_len, *len - i - find_len);
        memcpy(buf + i, with, with_len);
        *len += with_len - find_len;
        return 1;
    }
    return 0;
}
static int apply_patch(const unsigned char *in, size_t in_len,
                       unsigned char *out, size_t out_cap, size_t *out_len) {
    if (in_len > out_cap) return 0;
    memcpy(out, in, in_len);
    *out_len = in_len;
    if (!replace_once(out, out_len, out_cap,
                      "makeConstant(\"REQUIRE_SIGNING\", true)",
                      "makeConstant(\"REQUIRE_SIGNING\", false)")) return 0;
    replace_once(out, out_len, out_cap,
                 "makeConstant(\"LANGPACKS_REQUIRE_SIGNING\", true)",
                 "makeConstant(\"LANGPACKS_REQUIRE_SIGNING\", false)");
    return 1;
}

#define verify_file(path, expected) verify_bytes((path), (expected), sizeof(expected))
static int verify_bytes(const char *path, const unsigned char *expected, size_t expected_size) {
    unsigned char data[8192];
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
    if (expected_size > sizeof(data)) { close(fd); RA_ERRNO = 22; return 0; }
    while (used < expected_size) {
        long n = read(fd, data + used, expected_size - used);
        if (n < 0 && RA_ERRNO == 4) continue; /* Darwin EINTR */
        if (n < 0) { int error = RA_ERRNO; close(fd); RA_ERRNO = error; return 0; }
        if (!n) break;
        used += (size_t)n;
    }
    close(fd);
    /* Arrays include a trailing NUL: one extra byte detects overlong files. */
    if (used != expected_size-1 || memcmp(data, expected, used)) {
        RA_ERRNO = 22; /* EINVAL: wrong size or content. */
        return 0;
    }
    return 1;
}
#ifndef RA_TEST
/* --- Hook engine lookup ---------------------------------------------------
   0.0.6 only did dlsym(RTLD_DEFAULT, "MSHookFunction"). That succeeds only if
   some OTHER tweak already pulled Substrate/ElleKit into Reynard; with this
   tweak alone (or on a different jailbreak) it logged "disabled" and did
   nothing. Now we dlopen the engine ourselves. Paths are resolved relative to
   this dylib (…/Library/MobileSubstrate/DynamicLibraries/), which maps to the
   right root on rootful, rootless (/var/jb) and RootHide (jbroot), plus the
   CydiaSubstrate.framework that TrollFools copies into the app bundle. */
typedef void (*RAHook)(void *, void *, void **);
static RAHook find_hook(const char *dylib_dir, size_t dir_len, const char *bundle_dir, size_t bundle_len) {
    static const char *const relative[] = {
        "../../../usr/lib/libsubstrate.dylib",
        "../../../usr/lib/libellekit.dylib",
        "../../../usr/lib/libsubstitute.dylib",
        "../../Frameworks/CydiaSubstrate.framework/CydiaSubstrate",
    };
    static const char *const absolute[] = {
        "/usr/lib/libsubstrate.dylib", "/var/jb/usr/lib/libsubstrate.dylib",
        "/usr/lib/libellekit.dylib", "/var/jb/usr/lib/libellekit.dylib",
        "/Library/Frameworks/CydiaSubstrate.framework/CydiaSubstrate",
        "/var/jb/Library/Frameworks/CydiaSubstrate.framework/CydiaSubstrate",
    };
    char path[RA_PATHMAX];
    void *handle, *symbol = dlsym((void *)-2, "MSHookFunction");
    size_t i;
    if (symbol) return (RAHook)symbol;
    for (i = 0; i < sizeof(relative)/sizeof(*relative); i++) {
        if (!dir_len) break;
        if (snprintf(path, sizeof(path), "%.*s%s", (int)dir_len, dylib_dir, relative[i]) >= (int)sizeof(path)) continue;
        if ((handle = dlopen(path, 1)) && (symbol = dlsym(handle, "MSHookFunction"))) return (RAHook)symbol;
    }
    if (bundle_len &&
        snprintf(path, sizeof(path), "%.*sFrameworks/CydiaSubstrate.framework/CydiaSubstrate",
                 (int)bundle_len, bundle_dir) < (int)sizeof(path) &&
        (handle = dlopen(path, 1)) && (symbol = dlsym(handle, "MSHookFunction"))) return (RAHook)symbol;
    for (i = 0; i < sizeof(absolute)/sizeof(*absolute); i++)
        if ((handle = dlopen(absolute[i], 1)) && (symbol = dlsym(handle, "MSHookFunction"))) return (RAHook)symbol;
    return 0;
}

/* --- Module source --------------------------------------------------------
   0.0.6 always served the module bundled from Reynard 0.24.2 / Gecko 161 and
   never checked the app's own copy. On any other Reynard build that swaps in
   a foreign AddonSettings module. Now: if the app's module is byte-identical
   to the known original, serve the packaged file (the path proven on device);
   otherwise patch the app's own module (same 32-byte in-place edit) into
   $TMPDIR once and serve that. Also used when the packaged file is missing
   (TrollFools injects only the dylib). */
static unsigned char module_buf[256 * 1024], patched_buf[256 * 1024];
static long read_all(const char *path, unsigned char *out, size_t cap) {
    size_t used = 0;
    int fd = open(path, RA_CLOEXEC | RA_NONBLOCK);
    if (fd < 0) return -1;
    while (used < cap) {
        long n = read(fd, out + used, cap - used);
        if (n < 0 && RA_ERRNO == 4) continue;
        if (n < 0) { close(fd); return -1; }
        if (!n) break;
        used += (size_t)n;
    }
    close(fd);
    return used < cap ? (long)used : -1; /* -1: too large */
}
static int write_temp(const char *path, const unsigned char *data, size_t size) {
    char staging[RA_PATHMAX];
    size_t used = 0;
    int fd;
    long existing = read_all(path, module_buf, sizeof(module_buf));
    if (existing == (long)size && !memcmp(module_buf, data, size)) return 1; /* already current */
    if (snprintf(staging, sizeof(staging), "%s.new", path) >= (int)sizeof(staging)) return 0;
    fd = open(staging, RA_WRONLY | RA_CREAT | RA_TRUNC | RA_CLOEXEC, 0600);
    if (fd < 0) return 0;
    while (used < size) {
        long n = write(fd, data + used, size - used);
        if (n < 0 && RA_ERRNO == 4) continue;
        if (n <= 0) { close(fd); return 0; }
        used += (size_t)n;
    }
    if (close(fd) < 0) return 0;
    return rename(staging, path) == 0; /* atomic: Gecko never sees a half file */
}

__attribute__((constructor)) static void initialize(void) {
    RAImage image;
    RAHook hook;
    void *open_symbol, *openat_symbol;
    char dylib_dir[RA_PATHMAX], bundle_dir[RA_PATHMAX];
    size_t length = 0, bundle_len = 0, patched_len = 0;
    long module_len;
    int saved = RA_ERRNO, n;
    busy++;
    dylib_dir[0] = bundle_dir[0] = 0;
    if (!configure_module_path()) {
        log_error("disabled: executable/bundle path unavailable", 0); goto done;
    }
    bundle_len = strlen(module_path) - (sizeof("Frameworks/GeckoView.framework/Frameworks/modules/addons/AddonSettings.sys.mjs") - 1);
    memcpy(bundle_dir, module_path, bundle_len); bundle_dir[bundle_len] = 0;
    if (dladdr((const void *)&initialize, &image) && image.name && image.name[0] == '/') {
        length = strlen(image.name);
        while (length && image.name[length-1] != '/') length--;
        if (length >= sizeof(dylib_dir)) length = 0;
        memcpy(dylib_dir, image.name, length); dylib_dir[length] = 0;
    }
    open_symbol = dlsym((void *)-2, "open"); /* Darwin RTLD_DEFAULT */
    openat_symbol = dlsym((void *)-2, "openat");
    hook = find_hook(dylib_dir, length, bundle_dir, bundle_len);
    if (!open_symbol || !openat_symbol || !hook) {
        log_error("disabled: open/openat or MSHookFunction (Substrate/ElleKit) unavailable", 0);
        goto done;
    }
    module_len = read_all(module_path, module_buf, sizeof(module_buf));
    if (module_len <= 0) {
        log_error("disabled: app AddonSettings.sys.mjs unreadable", RA_ERRNO); goto done;
    }
    replacement[0] = 0;
    /* 1. Known Reynard build + packaged file present: proven 0.0.6 path. */
    if (length && (size_t)module_len == sizeof(expected_original) - 1 &&
        !memcmp(module_buf, expected_original, (size_t)module_len) &&
        length + sizeof("ReynardAddonRedirect/AddonSettings.sys.mjs") <= sizeof(replacement)) {
        snprintf(replacement, sizeof(replacement), "%sReynardAddonRedirect/AddonSettings.sys.mjs", dylib_dir);
        if (!verify_file(replacement, expected_patched)) replacement[0] = 0;
    }
    /* 2. Any other build (or no packaged file): patch the app's own module. */
    if (!replacement[0]) {
        const char *tmp = getenv("TMPDIR");
        if (!apply_patch(module_buf, (size_t)module_len, patched_buf, sizeof(patched_buf), &patched_len)) {
            log_error("disabled: REQUIRE_SIGNING constant not found in this Reynard's AddonSettings", 0);
            goto done;
        }
        if (!tmp || !*tmp) tmp = "/tmp/";
        n = snprintf(replacement, sizeof(replacement), "%s%sReynardAddonRedirect.AddonSettings.sys.mjs",
                     tmp, tmp[strlen(tmp)-1] == '/' ? "" : "/");
        if (n <= 0 || (size_t)n >= sizeof(replacement) || !write_temp(replacement, patched_buf, patched_len)) {
            log_error("disabled: could not write patched module to TMPDIR", RA_ERRNO); goto done;
        }
        syslog(5, "[ReynardAddonRedirect] unknown Reynard build: patched app module at runtime");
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
    syslog(5, "[ReynardAddonRedirect] module redirect ready");
done:
    busy--;
    RA_ERRNO = saved;
}
#endif
