/* Linux version of the Windows-only half of src/sensor_shared.c: the
 * shared-memory block between the sensor service and the app, as POSIX
 * shared memory (/dev/shm/ECMControllerSensorShared) instead of a named
 * file mapping. Publishing/reading is the shared code in sensor_shared.c.
 *
 * Like on Windows, closing doesn't delete the block: a restarted service
 * reopens the same one, so an app that's already reading keeps working. */
#include "sensor_shared.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define SHM_NAME "/ECMControllerSensorShared"

/* sh->mapping only marks "open" here (the fd isn't needed after mmap). */
#define MAPPED_MARK ((HANDLE)(intptr_t)1)

static bool map_block(SensorShared *sh, int fd, int prot) {
    void *view = mmap(NULL, sizeof(SensorSharedBlock), prot, MAP_SHARED, fd, 0);
    close(fd);
    if (view == MAP_FAILED) {
        SetLastError((DWORD)errno);
        return false;
    }
    sh->view = (SensorSharedBlock *)view;
    sh->mapping = MAPPED_MARK;
    return true;
}

bool sensor_shared_open_writer(SensorShared *sh) {
    int fd;
    struct stat st;
    ZeroMemory(sh, sizeof(*sh));
    /* readable by every user (the app may run as someone else than the service) */
    fd = shm_open(SHM_NAME, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) {
        SetLastError((DWORD)errno);
        return false;
    }
    fchmod(fd, 0644); /* umask may have taken the read bits away */
    if (fstat(fd, &st) != 0 ||
        ((size_t)st.st_size < sizeof(SensorSharedBlock) && ftruncate(fd, sizeof(SensorSharedBlock)) != 0)) {
        SetLastError((DWORD)errno);
        close(fd);
        return false;
    }
    return map_block(sh, fd, PROT_READ | PROT_WRITE);
}

bool sensor_shared_open_reader(SensorShared *sh) {
    int fd;
    struct stat st;
    ZeroMemory(sh, sizeof(*sh));
    fd = shm_open(SHM_NAME, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false; /* the ordinary "no service running" case */
    }
    if (fstat(fd, &st) != 0 || (size_t)st.st_size < sizeof(SensorSharedBlock)) {
        close(fd);
        return false;
    }
    return map_block(sh, fd, PROT_READ);
}

void sensor_shared_close(SensorShared *sh) {
    if (sh->view) {
        munmap(sh->view, sizeof(SensorSharedBlock));
        sh->view = NULL;
    }
    sh->mapping = NULL;
}
