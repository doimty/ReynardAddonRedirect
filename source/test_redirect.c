/* Host harness: emulates Darwin flags and F_GETPATH, never loads the dylib. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define RA_TEST 1
#define fcntl fake_fcntl
#define getcwd fake_getcwd
#define syslog fake_syslog
#define read fake_read
#define close fake_close
#include "Redirect.c"
#undef fcntl
#undef getcwd
#undef syslog
#undef read
#undef close

static char paths[16][RA_PATHMAX], directory_path[RA_PATHMAX];
static int calls, logs, seen_flags, seen_mode, seen_directory, seen_at;
static int fail_replacement, fail_original, recurse, log_recurse, lookup_fail;
static const unsigned char *stream;
static size_t stream_size, cursor;
static int interrupt_once, assertions;
#define CHECK(x) do { assertions++; if (!(x)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static int record(int at, int directory, const char *path, int flags, int mode) {
    snprintf(paths[calls++], RA_PATHMAX, "%s", path ? path : "<null>");
    seen_at=at; seen_directory=directory; seen_flags=flags; seen_mode=mode; cursor=0;
    if (path && !strcmp(path, replacement)) {
        if (recurse) { recurse=0; hooked_open(module_path, 0); }
        if (fail_replacement) { errno=13; return -1; }
    } else if (fail_original) { errno=2; return -1; }
    errno=9;
    return 77;
}
static int fake_open(const char *path, int flags, ...) {
    int mode=0;
    if (flags & RA_CREAT) { va_list a; va_start(a, flags); mode=va_arg(a,int); va_end(a); }
    return record(0, RA_CWD, path, flags, mode);
}
static int fake_openat(int directory, const char *path, int flags, ...) {
    int mode=0;
    if (flags & RA_CREAT) { va_list a; va_start(a, flags); mode=va_arg(a,int); va_end(a); }
    return record(1, directory, path, flags, mode);
}
int fake_fcntl(int fd, int command, ...) {
    va_list a; char *out;
    (void)fd;
    if (lookup_fail) { errno=9; return -1; }
    CHECK(command == RA_GETPATH);
    va_start(a,command); out=va_arg(a,char *); va_end(a);
    snprintf(out, RA_PATHMAX, "%s", directory_path); errno=66; return 0;
}
char *fake_getcwd(char *out, size_t size) {
    if (lookup_fail) { errno=2; return NULL; }
    snprintf(out,size,"%s",directory_path); errno=66; return out;
}
void fake_syslog(int priority, const char *format, ...) {
    (void)priority; (void)format; logs++;
    if (log_recurse) { log_recurse=0; hooked_open(module_path,0); }
    errno=123;
}
long fake_read(int fd, void *out, size_t size) {
    size_t n;
    (void)fd;
    if (interrupt_once) { interrupt_once=0; errno=4; return -1; }
    n=stream_size-cursor;
    if (n>size) n=size;
    if (n>17) n=17; /* Exercise partial reads. */
    memcpy(out,stream+cursor,n); cursor+=n; return (long)n;
}
int fake_close(int fd) { (void)fd; return 0; }
static void reset(void) {
    original_open=fake_open; original_openat=fake_openat; enabled=1; busy=0;
    snprintf(replacement,sizeof(replacement),"/trusted/ReynardAddonRedirect/AddonSettings.sys.mjs");
    snprintf(directory_path,sizeof(directory_path),"%.*s", (int)(strlen(module_path)-strlen("/AddonSettings.sys.mjs")),module_path);
    calls=logs=fail_replacement=fail_original=recurse=log_recurse=lookup_fail=0;
    seen_mode=-1; errno=42;
}
int main(void) {
    const int denied[]={1,2,RA_CREAT,RA_TRUNC,8,0x800,0x10,0x20,0x100000,0x8000,0x40000000};
    reset(); CHECK(hooked_open(module_path,0)==77); CHECK(calls==1 && !strcmp(paths[0],replacement)); CHECK(errno==9);
    reset(); CHECK(hooked_open(private_module_path,RA_CLOEXEC|RA_NOFOLLOW|RA_NONBLOCK)==77); CHECK(!strcmp(paths[0],replacement)); CHECK(seen_flags==(RA_CLOEXEC|RA_NOFOLLOW|RA_NONBLOCK));
    for (size_t i=0;i<sizeof(denied)/sizeof(*denied);i++) {
        reset(); hooked_open(module_path,denied[i],0640);
        CHECK(calls==1 && !strcmp(paths[0],module_path)); CHECK(seen_flags==denied[i]);
    }
    reset(); hooked_open(module_path,RA_CREAT|RA_TRUNC|2,0640); CHECK(seen_mode==0640);
    reset(); hooked_openat(31,module_path,RA_CREAT|RA_TRUNC|2,0600); CHECK(seen_mode==0600 && seen_directory==31 && seen_at);
    reset(); hooked_open(module_path,RA_TRUNC); CHECK(seen_mode==0 && seen_flags==RA_TRUNC);
    reset(); hooked_open("AddonSettings.sys.mjs",0); CHECK(!strcmp(paths[0],"AddonSettings.sys.mjs"));
    reset(); hooked_open("/other/Reynard.app/Frameworks/GeckoView.framework/Frameworks/modules/addons/AddonSettings.sys.mjs",0); CHECK(strcmp(paths[0],replacement));
    reset(); hooked_open(NULL,0); CHECK(!strcmp(paths[0],"<null>"));
    reset(); hooked_openat(31,module_path,RA_CLOEXEC); CHECK(!strcmp(paths[0],replacement) && seen_directory==31 && seen_at);
    reset(); hooked_openat(31,"AddonSettings.sys.mjs",0); CHECK(!strcmp(paths[0],replacement) && seen_at && seen_directory==31);
    reset(); hooked_openat(RA_CWD,"AddonSettings.sys.mjs",0); CHECK(!strcmp(paths[0],replacement));
    reset(); hooked_openat(31,"./AddonSettings.sys.mjs",0); CHECK(!strcmp(paths[0],"./AddonSettings.sys.mjs"));
    reset(); lookup_fail=1; hooked_openat(31,"AddonSettings.sys.mjs",0); CHECK(!strcmp(paths[0],"AddonSettings.sys.mjs"));
    reset(); busy=1; hooked_open(module_path,0); CHECK(!strcmp(paths[0],module_path) && busy==1);
    reset(); enabled=0; hooked_open(module_path,0); CHECK(!strcmp(paths[0],module_path));
    reset(); recurse=1; hooked_open(module_path,0); CHECK(calls==2 && !strcmp(paths[1],module_path) && busy==0);
    reset(); fail_replacement=1; log_recurse=1; CHECK(hooked_open(module_path,0)==77); CHECK(calls==3 && logs==1 && !strcmp(paths[2],module_path) && errno==9 && busy==0);
    reset(); fail_replacement=fail_original=1; CHECK(hooked_open(module_path,0)==-1); CHECK(errno==2 && logs==1 && calls==2);
    reset(); stream=expected_original; stream_size=sizeof(expected_original)-1; interrupt_once=1; CHECK(verify_file(module_path,expected_original));
    reset(); stream=expected_patched; stream_size=sizeof(expected_patched)-1; CHECK(verify_file(replacement,expected_patched));
    reset(); stream=expected_patched; stream_size=sizeof(expected_patched)-1; CHECK(!verify_file(module_path,expected_original) && errno==22);
    reset(); stream=expected_original; stream_size=sizeof(expected_original)-2; CHECK(!verify_file(module_path,expected_original));
    reset(); stream=expected_original; stream_size=sizeof(expected_original); CHECK(!verify_file(module_path,expected_original));
    static const char home[]="/var/mobile/Containers/Data/Application/AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE";
    char dir[RA_PATHMAX], path[RA_PATHMAX];
    snprintf(dir,sizeof(dir),"%s/Library/Caches/Test/startupCache",home);
    CHECK(!configure_cache(home,NULL));
    CHECK(!configure_cache("/var/mobile",dir));
    CHECK(!configure_cache(home,"/tmp/startupCache"));
    snprintf(path,sizeof(path),"%s/../startupCache",home);
    CHECK(!configure_cache(home,path));
    CHECK(configure_cache(home,dir));
    snprintf(path,sizeof(path),"%s/scriptCache.bin",dir);
    reset(); log_recurse=1; CHECK(hooked_open(path,RA_CLOEXEC)==-1);
    CHECK(errno==2 && logs==1 && calls==1 && !strcmp(paths[0],module_path) && busy==0);
    reset(); CHECK(hooked_open(path,RA_CLOEXEC)==-1 && errno==2 && calls==0 && logs==0);
    reset(); CHECK(hooked_open(path,RA_CREAT|RA_TRUNC|2,0600)==77 && calls==1 && seen_mode==0600);
    reset(); CHECK(hooked_openat(31,path,RA_TRUNC)==77 && calls==1 && seen_flags==RA_TRUNC);
    snprintf(path,sizeof(path),"/private%s/startupCache.8.little",dir);
    reset(); CHECK(hooked_openat(31,path,0)==-1 && errno==2 && calls==0 && logs==1);
    reset(); snprintf(directory_path,sizeof(directory_path),"%s",dir);
    CHECK(hooked_openat(31,"startupCache.8.little",0)==-1 && errno==2 && calls==0);
    reset(); snprintf(directory_path,sizeof(directory_path),"%s",dir);
    CHECK(hooked_open("scriptCache.bin",0)==-1 && errno==2 && calls==0);
    reset(); CHECK(hooked_open("/tmp/startupCache/scriptCache.bin",0)==77 && calls==1);
    snprintf(path,sizeof(path),"%s/Library/Caches/Other/startupCache/scriptCache.bin",home);
    reset(); CHECK(hooked_open(path,0)==77 && calls==1);
    snprintf(path,sizeof(path),"%s/./scriptCache.bin",dir);
    reset(); CHECK(hooked_open(path,0)==77 && calls==1);
    /* apply_patch: pin REQUIRE_SIGNING / LANGPACKS_REQUIRE_SIGNING to false */
    {
        static unsigned char out[8192], other[8192]; size_t out_len=0, olen;
        CHECK(apply_patch(expected_original,sizeof(expected_original)-1,out,sizeof(out),&out_len));
        CHECK(out_len==sizeof(expected_patched)-1 && !memcmp(out,expected_patched,out_len));
        CHECK(out_len==sizeof(expected_original)+1);
        CHECK(strstr((char*)expected_patched,"makeConstant(\"REQUIRE_SIGNING\", false)")!=NULL);
        CHECK(strstr((char*)expected_patched,"makeConstant(\"LANGPACKS_REQUIRE_SIGNING\", false)")!=NULL);
        CHECK(strstr((char*)expected_patched,"makeConstant(\"REQUIRE_SIGNING\", true)")==NULL);
        /* already patched: nothing to do -> refused (module left alone) */
        CHECK(!apply_patch(expected_patched,sizeof(expected_patched)-1,out,sizeof(out),&out_len));
        /* another Gecko build with extra text still patches, tail preserved */
        static const char pre[]="// newer Reynard header line\n";
        memcpy(other,pre,sizeof(pre)-1); memcpy(other+sizeof(pre)-1,expected_original,sizeof(expected_original)-1);
        olen=sizeof(pre)-1+sizeof(expected_original)-1;
        CHECK(apply_patch(other,olen,out,sizeof(out),&out_len) && out_len==olen+2);
        CHECK(!memcmp(out,pre,sizeof(pre)-1));
        CHECK(!memcmp(out+out_len-40,other+olen-40,40));
        /* constant absent / no room */
        static const unsigned char none[]="no signing gate here";
        CHECK(!apply_patch(none,sizeof(none)-1,out,sizeof(out),&out_len));
        CHECK(!apply_patch(expected_original,sizeof(expected_original)-1,out,100,&out_len));
        CHECK(!apply_patch(expected_original,sizeof(expected_original)-1,out,sizeof(expected_original)-1,&out_len));
    }
    printf("PASS: %d host assertions (mocked Darwin ABI; no device execution)\n", assertions);
    return 0;
}
