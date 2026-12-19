#include "shared.h"

#include <cstdio>
#include <cstring>

namespace {

constexpr uint32_t SHARED_MAGIC = 0x4C414233u; // "LAB3"
SharedData *g_data = nullptr;

} // namespace

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {
HANDLE g_mutex = NULL;
HANDLE g_mapping = NULL;
} // namespace

bool shared_open(const char *name) {
    if (!name || name[0] == '\0' || g_data != nullptr) {
        return false;
    }

    char mutex_name[128];
    char shm_name[128];
    std::snprintf(mutex_name, sizeof(mutex_name), "Local\\%s_mutex", name);
    std::snprintf(shm_name, sizeof(shm_name), "Local\\%s_shm", name);

    g_mutex = CreateMutexA(NULL, FALSE, mutex_name);
    if (!g_mutex) {
        return false;
    }

    DWORD wait_res = WaitForSingleObject(g_mutex, INFINITE);
    if (wait_res != WAIT_OBJECT_0 && wait_res != WAIT_ABANDONED) {
        CloseHandle(g_mutex);
        g_mutex = NULL;
        return false;
    }

    g_mapping = CreateFileMappingA(
        INVALID_HANDLE_VALUE,
        NULL,
        PAGE_READWRITE,
        0,
        static_cast<DWORD>(sizeof(SharedData)),
        shm_name
    );
    if (!g_mapping) {
        ReleaseMutex(g_mutex);
        CloseHandle(g_mutex);
        g_mutex = NULL;
        return false;
    }

    g_data = static_cast<SharedData *>(
        MapViewOfFile(g_mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedData))
    );
    if (!g_data) {
        CloseHandle(g_mapping);
        g_mapping = NULL;
        ReleaseMutex(g_mutex);
        CloseHandle(g_mutex);
        g_mutex = NULL;
        return false;
    }

    if (g_data->magic != SHARED_MAGIC) {
        std::memset(g_data, 0, sizeof(*g_data));
        g_data->magic = SHARED_MAGIC;
    }
    g_data->attached++;

    ReleaseMutex(g_mutex);
    return true;
}

void shared_lock() {
    if (g_mutex) {
        WaitForSingleObject(g_mutex, INFINITE);
    }
}

void shared_unlock() {
    if (g_mutex) {
        ReleaseMutex(g_mutex);
    }
}

void shared_close() {
    if (!g_data) {
        return;
    }

    shared_lock();
    g_data->attached--;
    shared_unlock();

    UnmapViewOfFile(g_data);
    g_data = nullptr;

    if (g_mapping) {
        CloseHandle(g_mapping);
        g_mapping = NULL;
    }
    if (g_mutex) {
        CloseHandle(g_mutex);
        g_mutex = NULL;
    }
}

#else /* POSIX */

#include <cerrno>
#include <fcntl.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
sem_t *g_sem = SEM_FAILED;
char g_shm_name[128] = {};
} // namespace

bool shared_open(const char *name) {
    if (!name || name[0] == '\0' || g_data != nullptr) {
        return false;
    }

    char sem_name[128];
    std::snprintf(sem_name, sizeof(sem_name), "/%s_sem", name);
    std::snprintf(g_shm_name, sizeof(g_shm_name), "/%s_shm", name);

    g_sem = sem_open(sem_name, O_CREAT, 0600, 1);
    if (g_sem == SEM_FAILED) {
        return false;
    }

    while (sem_wait(g_sem) == -1 && errno == EINTR) {
    }

    int fd = shm_open(g_shm_name, O_CREAT | O_RDWR, 0600);
    if (fd < 0) {
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    if (ftruncate(fd, sizeof(SharedData)) != 0) {
        close(fd);
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    void *ptr = mmap(nullptr, sizeof(SharedData), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (ptr == MAP_FAILED) {
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    g_data = static_cast<SharedData *>(ptr);
    if (g_data->magic != SHARED_MAGIC) {
        std::memset(g_data, 0, sizeof(*g_data));
        g_data->magic = SHARED_MAGIC;
    }
    g_data->attached++;

    sem_post(g_sem);
    return true;
}

void shared_lock() {
    if (g_sem != SEM_FAILED) {
        while (sem_wait(g_sem) == -1 && errno == EINTR) {
        }
    }
}

void shared_unlock() {
    if (g_sem != SEM_FAILED) {
        sem_post(g_sem);
    }
}

void shared_close() {
    if (!g_data) {
        return;
    }

    shared_lock();
    g_data->attached--;
    if (g_data->attached <= 0) {
        shm_unlink(g_shm_name);
    }
    shared_unlock();

    munmap(g_data, sizeof(SharedData));
    g_data = nullptr;

    if (g_sem != SEM_FAILED) {
        sem_close(g_sem);
        g_sem = SEM_FAILED;
    }
}

#endif

SharedData *shared_data() {
    return g_data;
}
