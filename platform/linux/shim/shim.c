/* SPDX-License-Identifier: GPL-3.0-or-later
 * POSIX implementation of the Win32 subset declared in shim/windows.h and shim/bcrypt.h. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "windows.h"
#include "bcrypt.h"

static __thread DWORD last_error;
typedef struct { int fd; char *path; int delete_on_close; } file_handle;

static DWORD map_errno(int e)
{
    switch (e) {
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EEXIST: return ERROR_FILE_EXISTS;
    case EACCES: case EPERM: case EROFS: return ERROR_ACCESS_DENIED;
    default: return 1000u + (DWORD)e;
    }
}
DWORD GetLastError(void) { return last_error; }
void SetLastError(DWORD e) { last_error = e; }

/* wchar_t is UTF-32 on Linux: encode to UTF-8 for the file system. */
static char *to_utf8(const wchar_t *text)
{
    size_t cap = wcslen(text) * 4 + 1, n = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    for (const wchar_t *p = text; *p; ++p) {
        uint32_t c = (uint32_t)*p;
        if (c < 0x80) out[n++] = (char)c;
        else if (c < 0x800) { out[n++] = (char)(0xc0 | c >> 6); out[n++] = (char)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { out[n++] = (char)(0xe0 | c >> 12); out[n++] = (char)(0x80 | ((c >> 6) & 0x3f)); out[n++] = (char)(0x80 | (c & 0x3f)); }
        else { out[n++] = (char)(0xf0 | c >> 18); out[n++] = (char)(0x80 | ((c >> 12) & 0x3f)); out[n++] = (char)(0x80 | ((c >> 6) & 0x3f)); out[n++] = (char)(0x80 | (c & 0x3f)); }
    }
    out[n] = 0;
    return out;
}
wchar_t *boothush_shim_from_utf8(const char *text)
{
    size_t n = 0, cap = strlen(text) + 1;
    wchar_t *out = malloc(cap * sizeof *out);
    if (!out) return NULL;
    for (const unsigned char *p = (const unsigned char *)text; *p;) {
        uint32_t c = *p++; unsigned extra = 0;
        if (c >= 0xf0) { c &= 7; extra = 3; } else if (c >= 0xe0) { c &= 15; extra = 2; } else if (c >= 0xc0) { c &= 31; extra = 1; }
        while (extra-- && (*p & 0xc0) == 0x80) c = c << 6 | (*p++ & 0x3f);
        out[n++] = (wchar_t)c;
    }
    out[n] = 0;
    return out;
}

HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, void *security, DWORD disposition, DWORD flags, HANDLE tmpl)
{
    (void)share; (void)security; (void)flags; (void)tmpl;
    char *name = to_utf8(path);
    if (!name) { last_error = 8; return INVALID_HANDLE_VALUE; }
    int mode = (access & GENERIC_WRITE) ? ((access & GENERIC_READ) ? O_RDWR : O_WRONLY) : O_RDONLY;
    if (disposition == CREATE_NEW) mode |= O_CREAT | O_EXCL;
    else if (disposition == CREATE_ALWAYS) mode |= O_CREAT | O_TRUNC;
    int fd = open(name, mode | O_CLOEXEC, 0644);
    if (fd < 0) { last_error = map_errno(errno); free(name); return INVALID_HANDLE_VALUE; }
    file_handle *h = calloc(1, sizeof *h);
    if (!h) { close(fd); free(name); last_error = 8; return INVALID_HANDLE_VALUE; }
    h->fd = fd; h->path = name;
    return h;
}
BOOL ReadFile(HANDLE handle, LPVOID buffer, DWORD size, LPDWORD done, void *overlapped)
{
    (void)overlapped;
    file_handle *h = handle; DWORD total = 0;
    while (total < size) {
        ssize_t n = read(h->fd, (char *)buffer + total, size - total);
        if (n < 0) { if (errno == EINTR) continue; last_error = map_errno(errno); if (done) *done = total; return FALSE; }
        if (n == 0) break;
        total += (DWORD)n;
    }
    if (done) *done = total;
    return TRUE;
}
BOOL WriteFile(HANDLE handle, LPCVOID buffer, DWORD size, LPDWORD done, void *overlapped)
{
    (void)overlapped;
    file_handle *h = handle; DWORD total = 0;
    while (total < size) {
        ssize_t n = write(h->fd, (const char *)buffer + total, size - total);
        if (n < 0) { if (errno == EINTR) continue; last_error = map_errno(errno); if (done) *done = total; return FALSE; }
        total += (DWORD)n;
    }
    if (done) *done = total;
    return TRUE;
}
BOOL CloseHandle(HANDLE handle)
{
    file_handle *h = handle;
    if (!h || handle == INVALID_HANDLE_VALUE) return FALSE;
    int rc = close(h->fd);
    if (h->delete_on_close) unlink(h->path);
    free(h->path); free(h);
    return rc == 0;
}
BOOL FlushFileBuffers(HANDLE handle) { return fsync(((file_handle *)handle)->fd) == 0; }
BOOL GetFileSizeEx(HANDLE handle, LARGE_INTEGER *size)
{
    struct stat st;
    if (fstat(((file_handle *)handle)->fd, &st) != 0) { last_error = map_errno(errno); return FALSE; }
    size->QuadPart = st.st_size;
    return TRUE;
}
DWORD GetFileType(HANDLE handle)
{
    struct stat st;
    return fstat(((file_handle *)handle)->fd, &st) == 0 && S_ISREG(st.st_mode) ? FILE_TYPE_DISK : 0;
}
DWORD GetFileAttributesW(LPCWSTR path)
{
    char *name = to_utf8(path); struct stat st;
    int rc = name ? stat(name, &st) : -1;
    free(name);
    if (rc != 0) { last_error = map_errno(errno); return INVALID_FILE_ATTRIBUTES; }
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
BOOL SetFileInformationByHandle(HANDLE handle, FILE_INFO_BY_HANDLE_CLASS kind, LPVOID info, DWORD size)
{
    if (kind != FileDispositionInfo || size < sizeof(FILE_DISPOSITION_INFO)) return FALSE;
    ((file_handle *)handle)->delete_on_close = ((FILE_DISPOSITION_INFO *)info)->DeleteFile != 0;
    return TRUE;
}
BOOL DeleteFileW(LPCWSTR path)
{
    char *name = to_utf8(path); int rc = name ? unlink(name) : -1; free(name);
    if (rc) last_error = map_errno(errno);
    return rc == 0;
}
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags)
{
    (void)flags;
    char *a = to_utf8(from), *b = to_utf8(to); int rc = a && b ? rename(a, b) : -1; free(a); free(b);
    if (rc) last_error = map_errno(errno);
    return rc == 0;
}
DWORD GetFullPathNameW(LPCWSTR path, DWORD capacity, LPWSTR out, LPWSTR *file_part)
{
    char *name = to_utf8(path), cwd[PATH_MAX], full[PATH_MAX * 2];
    if (!name) return 0;
    if (name[0] == '/') snprintf(full, sizeof full, "%s", name);
    else if (getcwd(cwd, sizeof cwd)) snprintf(full, sizeof full, "%s/%s", cwd, name);
    else { free(name); return 0; }
    free(name);
    wchar_t *wide = boothush_shim_from_utf8(full);
    if (!wide) return 0;
    DWORD need = (DWORD)wcslen(wide);
    if (need + 1 <= capacity) {
        wcscpy(out, wide);
        if (file_part) { wchar_t *slash = wcsrchr(out, L'/'); *file_part = slash ? slash + 1 : out; }
    } else need += 1;
    free(wide);
    return need;
}
DWORD GetModuleFileNameW(void *module, LPWSTR out, DWORD capacity)
{
    (void)module; char path[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n <= 0) return 0;
    path[n] = 0;
    wchar_t *wide = boothush_shim_from_utf8(path);
    if (!wide) return 0;
    DWORD len = (DWORD)wcslen(wide);
    if (len + 1 > capacity) { free(wide); return 0; }
    wcscpy(out, wide); free(wide);
    return len;
}
DWORD GetCurrentProcessId(void) { return (DWORD)getpid(); }
HANDLE OpenEventW(DWORD access, BOOL inherit, LPCWSTR name) { (void)access; (void)inherit; (void)name; last_error = ERROR_FILE_NOT_FOUND; return NULL; }
DWORD WaitForSingleObject(HANDLE handle, DWORD ms) { (void)handle; (void)ms; return WAIT_TIMEOUT; }
DWORD MsgWaitForMultipleObjectsEx(DWORD n, const HANDLE *h, DWORD ms, DWORD mask, DWORD flags)
{ (void)n; (void)h; (void)mask; (void)flags; if (ms) usleep(ms * 1000u); return WAIT_TIMEOUT; }
unsigned SetErrorMode(unsigned mode) { (void)mode; return 0; }

static PHANDLER_ROUTINE console_handler;
static void on_signal(int sig) { if (console_handler) console_handler(sig == SIGINT ? CTRL_C_EVENT : CTRL_BREAK_EVENT); }
BOOL SetConsoleCtrlHandler(PHANDLER_ROUTINE handler, BOOL add)
{
    console_handler = add ? handler : NULL;
    signal(SIGINT, add ? on_signal : SIG_DFL);
    signal(SIGTERM, add ? on_signal : SIG_DFL);
    return TRUE;
}
uint64_t GetTickCount64(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }
BOOL QueryPerformanceCounter(LARGE_INTEGER *v) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); v->QuadPart = (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec; return TRUE; }
BOOL QueryPerformanceFrequency(LARGE_INTEGER *v) { v->QuadPart = 1000000000LL; return TRUE; }
HMODULE LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags) { (void)name; (void)file; (void)flags; last_error = ERROR_FILE_NOT_FOUND; return NULL; }
void *GetProcAddress(HMODULE module, const char *name) { (void)module; (void)name; last_error = ERROR_PROC_NOT_FOUND; return NULL; }
BOOL FreeLibrary(HMODULE module) { (void)module; return TRUE; }

/* ---- SHA-256 (FIPS 180-4) behind the CNG calls ---- */
typedef struct { uint32_t h[8]; uint64_t bytes; uint8_t block[64]; unsigned used; } sha256;
static const uint32_t K[64] = {
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_init(sha256 *s)
{
    static const uint32_t iv[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(s->h, iv, sizeof iv); s->bytes = 0; s->used = 0;
}
static void sha_block(sha256 *s, const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; ++i) w[i] = (uint32_t)p[4*i] << 24 | (uint32_t)p[4*i+1] << 16 | (uint32_t)p[4*i+2] << 8 | p[4*i+3];
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = ROR(w[i-15], 7) ^ ROR(w[i-15], 18) ^ (w[i-15] >> 3), s1 = ROR(w[i-2], 17) ^ ROR(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
static void sha_update(sha256 *s, const uint8_t *p, size_t n)
{
    s->bytes += n;
    while (n) {
        size_t take = 64 - s->used < n ? 64 - s->used : n;
        memcpy(s->block + s->used, p, take); s->used += (unsigned)take; p += take; n -= take;
        if (s->used == 64) { sha_block(s, s->block); s->used = 0; }
    }
}
static void sha_final(sha256 *s, uint8_t out[32])
{
    uint64_t bits = s->bytes * 8; uint8_t pad = 0x80, zero = 0;
    sha_update(s, &pad, 1);
    while (s->used != 56) sha_update(s, &zero, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; ++i) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_update(s, len, 8);
    for (int i = 0; i < 8; ++i) { out[4*i] = (uint8_t)(s->h[i] >> 24); out[4*i+1] = (uint8_t)(s->h[i] >> 16); out[4*i+2] = (uint8_t)(s->h[i] >> 8); out[4*i+3] = (uint8_t)s->h[i]; }
}
NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *alg, LPCWSTR id, LPCWSTR impl, ULONG flags)
{ (void)impl; (void)flags; if (wcscmp(id, L"SHA256")) return -1; *alg = (void *)1; return 0; }
NTSTATUS BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE alg, ULONG flags) { (void)alg; (void)flags; return 0; }
NTSTATUS BCryptHash(BCRYPT_ALG_HANDLE alg, PUCHAR secret, ULONG secret_size, PUCHAR input, ULONG input_size, PUCHAR out, ULONG out_size)
{
    (void)alg; (void)secret; (void)secret_size;
    if (out_size != 32) return -1;
    sha256 s; sha_init(&s); sha_update(&s, input, input_size); sha_final(&s, out);
    return 0;
}
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE alg, BCRYPT_HASH_HANDLE *hash, PUCHAR object, ULONG object_size, PUCHAR secret, ULONG secret_size, ULONG flags)
{
    (void)alg; (void)object; (void)object_size; (void)secret; (void)secret_size; (void)flags;
    sha256 *s = malloc(sizeof *s);
    if (!s) return -1;
    sha_init(s); *hash = s;
    return 0;
}
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE hash, PUCHAR data, ULONG size, ULONG flags) { (void)flags; sha_update(hash, data, size); return 0; }
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE hash, PUCHAR out, ULONG size, ULONG flags) { (void)flags; if (size != 32) return -1; sha_final(hash, out); return 0; }
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE hash) { free(hash); return 0; }
