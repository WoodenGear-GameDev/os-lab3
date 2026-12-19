#include "platform.h"
#include "proclaunch.h"
#include "shared.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <csignal>
#include <pthread.h>
#endif

namespace {

constexpr const char *LOG_FILE = "lab3.log";
constexpr const char *SHM_NAME = "lab3";

std::atomic<bool> g_stop{false};
std::atomic<bool> g_cleanup_done{false};

FILE *g_log = nullptr;
char g_self_path[4096] = {};
pl_process g_child[2] = {};
bool g_running[2] = {false, false};

// Must be called ONLY while holding shared_lock().
void log_line(FILE *log, const char *fmt, ...) {
    if (!log) {
        return;
    }
    std::fseek(log, 0, SEEK_END);

    char ts[64];
    format_time_ms(ts, sizeof(ts));
    std::fprintf(log, "[%s] pid=%lld ", ts, static_cast<long long>(my_pid()));

    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(log, fmt, ap);
    va_end(ap);

    std::fputc('\n', log);
    std::fflush(log);
}

#ifdef _WIN32
BOOL WINAPI on_console_ctrl(DWORD ctrl_type) {
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
            g_stop = true;
            CloseHandle(GetStdHandle(STD_INPUT_HANDLE));
            for (int i = 0; i < 100 && !g_cleanup_done.load(); ++i) {
                sleep_ms(50);
            }
            return TRUE;
        default:
            return FALSE;
    }
}
#else
void on_sigint(int) {
    g_stop = true;
}
#endif

void reap_finished_children() {
    for (int i = 0; i < 2; ++i) {
        if (g_running[i]) {
            int code = 0;
            int r = pl_poll(&g_child[i], &code);
            if (r != 0) {
                g_running[i] = false;
            }
        }
    }
}

void timer_thread() {
    int64_t start = mono_ms();
    int64_t next_tick = start + 300;
    int64_t next_log = start + 1000;
    int64_t next_copy = start + 3000;

    while (!g_stop.load()) {
        int64_t next_event = std::min({next_tick, next_log, next_copy});
        int64_t now = mono_ms();
        int64_t left = next_event - now;
        if (left > 0) {
            sleep_ms(left > 100 ? 100 : left);
            continue;
        }

        if (now >= next_tick) {
            next_tick += 300;
            shared_lock();
            SharedData *d = shared_data();
            d->counter += 1;
            int64_t t = mono_ms();
            if (d->leader_pid == my_pid()) {
                d->leader_beat = t;
            } else if (d->leader_pid == 0 || t - d->leader_beat > 1000) {
                d->leader_pid = my_pid();
                d->leader_beat = t;
                log_line(g_log, "became the leader");
            }
            shared_unlock();

            reap_finished_children();
        }

        if (now >= next_log) {
            next_log += 1000;
            shared_lock();
            SharedData *d = shared_data();
            if (d->leader_pid == my_pid()) {
                log_line(g_log, "counter = %lld", static_cast<long long>(d->counter));
            }
            shared_unlock();
        }

        if (now >= next_copy) {
            next_copy += 3000;
            shared_lock();
            bool is_leader = (shared_data()->leader_pid == my_pid());
            shared_unlock();

            if (is_leader) {
                for (int i = 0; i < 2; ++i) {
                    if (g_running[i]) {
                        int code = 0;
                        int r = pl_poll(&g_child[i], &code);
                        if (r == 0) {
                            shared_lock();
                            log_line(
                                g_log,
                                "copy %d (pid %ld) is still running, not started",
                                i + 1,
                                g_child[i].pid
                            );
                            shared_unlock();
                            continue;
                        }
                        g_running[i] = false;
                    }
                    const char *args[] = {
                        g_self_path,
                        i == 0 ? "--copy1" : "--copy2",
                        nullptr
                    };
                    if (pl_start(args, &g_child[i]) == 0) {
                        g_running[i] = true;
                    } else {
                        shared_lock();
                        log_line(g_log, "failed to start copy %d", i + 1);
                        shared_unlock();
                    }
                }
            }
        }
    }
}

int run_copy1() {
    shared_lock();
    log_line(g_log, "start (copy 1)");
    shared_data()->counter += 10;
    log_line(g_log, "exit (copy 1)");
    shared_unlock();
    return 0;
}

int run_copy2() {
    shared_lock();
    log_line(g_log, "start (copy 2)");
    shared_data()->counter *= 2;
    shared_unlock();

    sleep_ms(2000);

    shared_lock();
    shared_data()->counter /= 2;
    log_line(g_log, "exit (copy 2)");
    shared_unlock();
    return 0;
}

} // namespace

int main(int argc, char *argv[]) {
    bool is_copy1 = (argc > 1 && std::strcmp(argv[1], "--copy1") == 0);
    bool is_copy2 = (argc > 1 && std::strcmp(argv[1], "--copy2") == 0);

    g_log = std::fopen(LOG_FILE, "a");
    if (!g_log) {
        std::fprintf(stderr, "Failed to open log file %s\n", LOG_FILE);
        return 1;
    }

    if (!shared_open(SHM_NAME)) {
        std::fprintf(stderr, "Failed to open shared memory\n");
        std::fclose(g_log);
        return 1;
    }

    if (is_copy1 || is_copy2) {
        int rc = is_copy1 ? run_copy1() : run_copy2();
        shared_close();
        std::fclose(g_log);
        return rc;
    }

    if (!self_path(g_self_path, sizeof(g_self_path))) {
        std::fprintf(stderr, "Failed to determine executable path\n");
        shared_close();
        std::fclose(g_log);
        return 1;
    }

    shared_lock();
    log_line(g_log, "start");
    shared_unlock();

#ifdef _WIN32
    SetConsoleCtrlHandler(on_console_ctrl, TRUE);
    std::thread timer(timer_thread);
#else
    sigset_t set, old;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &set, &old);
    std::thread timer(timer_thread);
    pthread_sigmask(SIG_SETMASK, &old, nullptr);

    struct sigaction sa = {};
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
#endif

    std::printf("lab3 started (pid=%lld). Enter a number to set counter, 'q' to exit.\n",
                static_cast<long long>(my_pid()));
    std::fflush(stdout);

    char line[256];
    while (!g_stop.load() && std::fgets(line, sizeof(line), stdin) != nullptr) {
        char *p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            ++p;
        }
        if (*p == '\0') {
            continue;
        }
        if ((*p == 'q' || *p == 'Q') && (p[1] == '\0' || p[1] == '\r' || p[1] == '\n' || p[1] == ' ' || p[1] == '\t')) {
            break;
        }

        char *end = nullptr;
        errno = 0;
        long long val = std::strtoll(p, &end, 10);
        if (end != p && errno == 0) {
            while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') {
                ++end;
            }
            if (*end == '\0') {
                shared_lock();
                shared_data()->counter = static_cast<int64_t>(val);
                log_line(g_log, "counter set to %lld", val);
                shared_unlock();
            }
        }
    }

    g_stop = true;
    timer.join();

    shared_lock();
    if (shared_data()->leader_pid == my_pid()) {
        shared_data()->leader_pid = 0;
    }
    shared_unlock();

    for (int i = 0; i < 2; ++i) {
        if (g_running[i]) {
            int code = 0;
            pl_wait(&g_child[i], &code);
            g_running[i] = false;
        }
    }

    shared_lock();
    log_line(g_log, "exit");
    shared_unlock();

    shared_close();
    std::fclose(g_log);
    g_log = nullptr;
    g_cleanup_done = true;

    return 0;
}
