/* SPDX-License-Identifier: GPL-3.0-or-later
 * Minimal Win32 compatibility layer so BootHush's headless CLI builds on Linux.
 * It covers only what src/main.c, video_capture.c and media_convert.c use. Live windows,
 * named events and external capture conversion are not available here. */
#ifndef BOOTHUSH_LINUX_WINDOWS_H
#define BOOTHUSH_LINUX_WINDOWS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef uint32_t DWORD; typedef int BOOL; typedef unsigned char BYTE; typedef uint16_t WORD;
typedef int64_t LONGLONG; typedef uint64_t ULONGLONG; typedef uint32_t UINT32; typedef int32_t LONG; typedef int32_t HRESULT;
typedef void *HMODULE; typedef void *HANDLE; typedef const wchar_t *LPCWSTR; typedef wchar_t *LPWSTR; typedef void *LPVOID;
typedef const void *LPCVOID; typedef DWORD *LPDWORD; typedef unsigned long ULONG_PTR;
typedef union { struct { DWORD LowPart; int32_t HighPart; } u; int64_t QuadPart; } LARGE_INTEGER;
#define TRUE 1
#define FALSE 0
#define WINAPI
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1u
#define FILE_SHARE_WRITE 2u
#define OPEN_EXISTING 3u
#define CREATE_NEW 1u
#define CREATE_ALWAYS 2u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#define FILE_TYPE_DISK 1u
#define ERROR_FILE_EXISTS 80u
#define ERROR_ALREADY_EXISTS 183u
#define ERROR_FILE_NOT_FOUND 2u
#define ERROR_ACCESS_DENIED 5u
#define SYNCHRONIZE 0x100000u
#define WAIT_TIMEOUT 258u
#define WAIT_OBJECT_0 0u
#define SEM_FAILCRITICALERRORS 1u
#define SEM_NOGPFAULTERRORBOX 2u
#define SEM_NOOPENFILEERRORBOX 0x8000u
#define CTRL_C_EVENT 0u
#define CTRL_BREAK_EVENT 1u
#define CTRL_CLOSE_EVENT 2u
#define MAX_PATH 4096
#define FILE_SHARE_DELETE 4u
#define DELETE 0x10000u
#define ERROR_PATH_NOT_FOUND 3u
#define ERROR_PROC_NOT_FOUND 127u
#define WAIT_FAILED 0xffffffffu
#define MAXDWORD 0xffffffffu
#define QS_ALLINPUT 0x4ffu
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x800u
#define HRESULT_FROM_WIN32(x) ((HRESULT)(x) <= 0 ? (HRESULT)(x) : (HRESULT)(((x) & 0xffffu) | 0x80070000u))
typedef enum { FileDispositionInfo = 4 } FILE_INFO_BY_HANDLE_CLASS;
typedef struct { BOOL DeleteFile; } FILE_DISPOSITION_INFO;
HANDLE CreateFileW(LPCWSTR, DWORD access, DWORD share, void *security, DWORD disposition, DWORD flags, HANDLE tmpl);
BOOL ReadFile(HANDLE, LPVOID, DWORD, LPDWORD, void *overlapped);
BOOL WriteFile(HANDLE, LPCVOID, DWORD, LPDWORD, void *overlapped);
BOOL CloseHandle(HANDLE);
BOOL FlushFileBuffers(HANDLE);
BOOL GetFileSizeEx(HANDLE, LARGE_INTEGER *);
DWORD GetFileType(HANDLE);
DWORD GetFileAttributesW(LPCWSTR);
DWORD GetLastError(void);
void SetLastError(DWORD);
BOOL DeleteFileW(LPCWSTR);
BOOL MoveFileExW(LPCWSTR, LPCWSTR, DWORD);
DWORD GetFullPathNameW(LPCWSTR, DWORD, LPWSTR, LPWSTR *);
DWORD GetModuleFileNameW(void *, LPWSTR, DWORD);
DWORD GetCurrentProcessId(void);
HANDLE OpenEventW(DWORD, BOOL, LPCWSTR);
DWORD WaitForSingleObject(HANDLE, DWORD);
unsigned SetErrorMode(unsigned);
BOOL SetFileInformationByHandle(HANDLE, FILE_INFO_BY_HANDLE_CLASS, LPVOID, DWORD);
DWORD MsgWaitForMultipleObjectsEx(DWORD, const HANDLE *, DWORD, DWORD, DWORD);
HMODULE LoadLibraryExW(LPCWSTR, HANDLE, DWORD);
void *GetProcAddress(HMODULE, const char *);
BOOL FreeLibrary(HMODULE);
typedef BOOL (WINAPI *PHANDLER_ROUTINE)(DWORD);
BOOL SetConsoleCtrlHandler(PHANDLER_ROUTINE, BOOL);
uint64_t GetTickCount64(void);
BOOL QueryPerformanceCounter(LARGE_INTEGER *);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *);
#define FAILED(hr) ((HRESULT)(hr) < 0)
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
static inline LONG InterlockedExchange(volatile LONG *target, LONG value) { return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedCompareExchange(volatile LONG *target, LONG exchange, LONG comparand)
{ __atomic_compare_exchange_n(target, &comparand, exchange, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return comparand; }
#ifdef __cplusplus
}
#endif
#endif
