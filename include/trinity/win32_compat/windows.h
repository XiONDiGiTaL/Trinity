// SPDX-License-Identifier: GPL-3.0-or-later
// Trinity POSIX Win32 compatibility shim: the subset of <windows.h> used by
// portable code mods. This header is only selected on Linux builds of a mod;
// Windows builds keep using the real Windows SDK.
#pragma once

#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <pthread.h>
#include <wchar.h>

#ifndef WINAPI
#define WINAPI
#endif
#ifndef __cdecl
#define __cdecl
#endif
#ifndef MAX_PATH
#define MAX_PATH 260
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

using DWORD = std::uint32_t;
using ULONG = std::uint32_t;
using UCHAR = std::uint8_t;
using PUCHAR = UCHAR*;
using BYTE = std::uint8_t;
using WORD = std::uint16_t;
using BOOL = int;
using LONG = std::int32_t;
using ULONGLONG = std::uint64_t;
using UINT = unsigned int;
using SIZE_T = std::size_t;
using HANDLE = void*;
using HMODULE = void*;
using HINSTANCE = void*;
using HWND = void*;
using LPVOID = void*;
using LPCVOID = const void*;
using LPSTR = char*;
using LPCSTR = const char*;
using LPWSTR = wchar_t*;
using LPCWSTR = const wchar_t*;
using FARPROC = std::intptr_t (WINAPI*)(void);

#define TRUE 1
#define FALSE 0
#define INVALID_HANDLE_VALUE (reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(-1)))
#define INVALID_FILE_ATTRIBUTES (static_cast<DWORD>(0xFFFFFFFFu))
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define FILE_ATTRIBUTE_ARCHIVE 0x20u
#define ERROR_DEVICE_NOT_CONNECTED 1167u
#define MEM_COMMIT 0x1000u
#define PAGE_NOACCESS 0x01u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define PAGE_EXECUTE_READ 0x20u
#define PAGE_EXECUTE_READWRITE 0x40u
#define PAGE_GUARD 0x100u

// Virtual key codes used by the mods.
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_PAUSE 0x13
#define VK_CAPITAL 0x14
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_LWIN 0x5B
#define VK_RWIN 0x5C
#define VK_NUMPAD0 0x60
#define VK_NUMPAD1 0x61
#define VK_NUMPAD2 0x62
#define VK_NUMPAD3 0x63
#define VK_NUMPAD4 0x64
#define VK_NUMPAD5 0x65
#define VK_NUMPAD6 0x66
#define VK_NUMPAD7 0x67
#define VK_NUMPAD8 0x68
#define VK_NUMPAD9 0x69
#define VK_F1 0x70
#define VK_F2 0x71
#define VK_F3 0x72
#define VK_F4 0x73
#define VK_F5 0x74
#define VK_F6 0x75
#define VK_F7 0x76
#define VK_F8 0x77
#define VK_F9 0x78
#define VK_F10 0x79
#define VK_F11 0x7A
#define VK_F12 0x7B
#define VK_F24 0x87
#define VK_NUMLOCK 0x90
#define VK_SCROLL 0x91
#define VK_LSHIFT 0xA0
#define VK_RSHIFT 0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU 0xA4
#define VK_RMENU 0xA5

struct FILETIME {
    DWORD dwLowDateTime;
    DWORD dwHighDateTime;
};

struct SYSTEMTIME {
    WORD wYear;
    WORD wMonth;
    WORD wDayOfWeek;
    WORD wDay;
    WORD wHour;
    WORD wMinute;
    WORD wSecond;
    WORD wMilliseconds;
};

struct SRWLOCK {
    pthread_rwlock_t lock;
};
#define SRWLOCK_INIT { PTHREAD_RWLOCK_INITIALIZER }

struct WIN32_FIND_DATAA {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime;
    FILETIME ftLastAccessTime;
    FILETIME ftLastWriteTime;
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
    DWORD dwReserved0;
    DWORD dwReserved1;
    char cFileName[MAX_PATH];
    char cAlternateFileName[14];
};

struct WIN32_FILE_ATTRIBUTE_DATA {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime;
    FILETIME ftLastAccessTime;
    FILETIME ftLastWriteTime;
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
};

#define GetFileExInfoStandard 0

struct MEMORY_BASIC_INFORMATION {
    void* BaseAddress;
    void* AllocationBase;
    DWORD AllocationProtect;
    SIZE_T RegionSize;
    DWORD State;
    DWORD Protect;
    DWORD Type;
};

#ifdef __cplusplus
extern "C" {
#endif

ULONGLONG WINAPI GetTickCount64(void);
void WINAPI GetLocalTime(SYSTEMTIME* out);
DWORD WINAPI GetCurrentProcessId(void);
HWND WINAPI GetForegroundWindow(void);
DWORD WINAPI GetWindowThreadProcessId(HWND hwnd, DWORD* pid);
DWORD WINAPI GetModuleFileNameW(HMODULE module, LPWSTR out, DWORD size);
DWORD WINAPI GetModuleFileNameA(HMODULE module, LPSTR out, DWORD size);
DWORD WINAPI GetFileAttributesA(LPCSTR path);
BOOL WINAPI GetFileAttributesExA(LPCSTR path, int info_level, WIN32_FILE_ATTRIBUTE_DATA* out);
HANDLE WINAPI FindFirstFileA(LPCSTR pattern, WIN32_FIND_DATAA* out);
BOOL WINAPI FindNextFileA(HANDLE find, WIN32_FIND_DATAA* out);
BOOL WINAPI FindClose(HANDLE find);
HMODULE WINAPI LoadLibraryA(LPCSTR name);
FARPROC WINAPI GetProcAddress(HMODULE module, LPCSTR name);
BOOL WINAPI FreeLibrary(HMODULE module);
short WINAPI GetAsyncKeyState(int vk);
void WINAPI AcquireSRWLockExclusive(SRWLOCK* lock);
void WINAPI AcquireSRWLockShared(SRWLOCK* lock);
void WINAPI ReleaseSRWLockExclusive(SRWLOCK* lock);
void WINAPI ReleaseSRWLockShared(SRWLOCK* lock);
LONG WINAPI InterlockedExchange(volatile LONG* target, LONG value);
LONG WINAPI InterlockedOr(volatile LONG* target, LONG value);
SIZE_T WINAPI VirtualQuery(LPCVOID address, MEMORY_BASIC_INFORMATION* out, SIZE_T length);
void WINAPI Sleep(DWORD ms);
DWORD WINAPI GetLastError(void);
void WINAPI SetLastError(DWORD error);
int __cdecl _stricmp(const char* a, const char* b);
int __cdecl _wcsicmp(const wchar_t* a, const wchar_t* b);

#ifdef __cplusplus
}
#endif
