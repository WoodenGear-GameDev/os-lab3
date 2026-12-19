#include "platform.h"

#include <cstdio>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void format_time_ms(char *buf, std::size_t size) {
    if (!buf || size == 0) {
        return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::snprintf(
        buf,
        size,
        "%04u-%02u-%02u %02u:%02u:%02u.%03u",
        (unsigned)t.wYear,
        (unsigned)t.wMonth,
        (unsigned)t.wDay,
        (unsigned)t.wHour,
        (unsigned)t.wMinute,
        (unsigned)t.wSecond,
        (unsigned)t.wMilliseconds
    );
}

int64_t mono_ms() {
    return static_cast<int64_t>(GetTickCount64());
}

void sleep_ms(int64_t ms) {
    if (ms <= 0) {
        return;
    }
    Sleep(static_cast<DWORD>(ms));
}

int64_t my_pid() {
    return static_cast<int64_t>(GetCurrentProcessId());
}

bool self_path(char *buf, std::size_t size) {
    if (!buf || size == 0) {
        return false;
    }
    DWORD n = GetModuleFileNameA(NULL, buf, static_cast<DWORD>(size));
    return n > 0 && n < static_cast<DWORD>(size);
}

#else /* POSIX */

#include <cerrno>
#include <ctime>
#include <unistd.h>

void format_time_ms(char *buf, std::size_t size) {
    if (!buf || size == 0) {
        return;
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    char date[32];
    std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", &tm);
    std::snprintf(buf, size, "%s.%03ld", date, ts.tv_nsec / 1000000L);
}

int64_t mono_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + static_cast<int64_t>(ts.tv_nsec / 1000000L);
}

void sleep_ms(int64_t ms) {
    if (ms <= 0) {
        return;
    }
    struct timespec ts;
    ts.tv_sec = static_cast<time_t>(ms / 1000);
    ts.tv_nsec = static_cast<long>((ms % 1000) * 1000000L);
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

int64_t my_pid() {
    return static_cast<int64_t>(getpid());
}

bool self_path(char *buf, std::size_t size) {
    if (!buf || size < 2) {
        return false;
    }
    ssize_t n = readlink("/proc/self/exe", buf, size - 1);
    if (n <= 0 || static_cast<std::size_t>(n) >= size) {
        return false;
    }
    buf[n] = '\0';
    return true;
}

#endif
