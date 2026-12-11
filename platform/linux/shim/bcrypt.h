/* SPDX-License-Identifier: GPL-3.0-or-later
 * SHA-256 subset of Windows CNG for the Linux build. */
#ifndef BOOTHUSH_LINUX_BCRYPT_H
#define BOOTHUSH_LINUX_BCRYPT_H
#include <windows.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int32_t NTSTATUS; typedef unsigned char *PUCHAR; typedef unsigned long ULONG; typedef void *BCRYPT_ALG_HANDLE;
typedef void *BCRYPT_HASH_HANDLE;
#define BCRYPT_SHA256_ALGORITHM L"SHA256"
NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *, LPCWSTR, LPCWSTR, ULONG);
NTSTATUS BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE, ULONG);
NTSTATUS BCryptHash(BCRYPT_ALG_HANDLE, PUCHAR secret, ULONG secret_size, PUCHAR input, ULONG input_size, PUCHAR output, ULONG output_size);
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE, BCRYPT_HASH_HANDLE *, PUCHAR object, ULONG object_size, PUCHAR secret, ULONG secret_size, ULONG flags);
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE, PUCHAR, ULONG, ULONG);
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE, PUCHAR, ULONG, ULONG);
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE);
#ifdef __cplusplus
}
#endif
#endif
