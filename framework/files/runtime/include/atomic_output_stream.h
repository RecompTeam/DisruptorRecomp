#ifndef PSX_ATOMIC_OUTPUT_STREAM_H
#define PSX_ATOMIC_OUTPUT_STREAM_H

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

typedef struct {
    FILE* file;
    char* temporary;
} PsxAtomicOutput;

static inline int psx_atomic_output_open(PsxAtomicOutput* out, const char* path) {
    if (!path || !*path) return 0;
    const size_t length = strlen(path);
    if (length > SIZE_MAX - 48u) return 0;
    out->temporary = (char*)malloc(length + 48u);
    if (!out->temporary) return 0;
#ifdef _WIN32
    const unsigned long pid = (unsigned long)_getpid();
#else
    const unsigned long pid = (unsigned long)getpid();
#endif
    for (unsigned attempt = 0; attempt < 64u; ++attempt) {
        snprintf(out->temporary, length + 48u, "%s.tmp.%lu.%u", path, pid, attempt);
#ifdef _WIN32
        int fd = _open(out->temporary, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
        int fd = open(out->temporary, O_WRONLY | O_CREAT | O_EXCL, 0600);
#endif
        if (fd < 0) {
            if (errno == EEXIST) continue;
            break;
        }
#ifdef _WIN32
        out->file = _fdopen(fd, "wb");
        if (!out->file) _close(fd);
#else
        out->file = fdopen(fd, "wb");
        if (!out->file) close(fd);
#endif
        if (out->file) return 1;
        remove(out->temporary);
        break;
    }
    free(out->temporary);
    return 0;
}

static inline int psx_atomic_output_finish(PsxAtomicOutput* out, const char* path, int complete, int durable) {
    if (complete && fflush(out->file) != 0) complete = 0;
#ifdef _WIN32
    if (complete && durable && _commit(_fileno(out->file)) != 0) complete = 0;
#else
    if (complete && durable && fsync(fileno(out->file)) != 0) complete = 0;
#endif
    if (fclose(out->file) != 0) complete = 0;
#ifdef _WIN32
    if (complete) complete = MoveFileExA(out->temporary, path, MOVEFILE_REPLACE_EXISTING |
                                         (durable ? MOVEFILE_WRITE_THROUGH : 0)) != 0;
#else
    if (complete) complete = rename(out->temporary, path) == 0;
#endif
    if (!complete) remove(out->temporary);
    free(out->temporary);
    return complete;
}

#endif
