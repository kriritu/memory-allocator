/* Records every malloc/calloc/realloc/free a program makes (glibc, one thread).
 *   TRACE_OUT=raw.txt LD_PRELOAD=./build/trace_record.so program args...
 * Lines: "a <ptr> <size>", "r <old> <new> <size>", "f <ptr>".
 * tools/normalize_trace.py turns pointers into small ids. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t, size_t);
extern void *__libc_realloc(void *, size_t);
extern void __libc_free(void *);

static char buffer[1 << 16];
static size_t used;
static int fd = -1;
static pid_t owner;

static void flush(void) {
    size_t done = 0;
    while (done < used) {
        ssize_t n = write(fd, buffer + done, used - done);
        if (n <= 0) break;
        done += (size_t)n;
    }
    used = 0;
}

static void put_number(uint64_t value) {
    char digits[20];
    int n = 0;
    do digits[n++] = (char)('0' + value % 10); while ((value /= 10) != 0);
    buffer[used++] = ' ';
    while (n > 0) buffer[used++] = digits[--n];
}

static void record(char op, int count, uint64_t x, uint64_t y, uint64_t z) {
    if (fd < 0 || getpid() != owner) return; /* ignore forked children */
    if (used + 80 > sizeof buffer) flush();
    buffer[used++] = op;
    put_number(x);
    if (count > 1) put_number(y);
    if (count > 2) put_number(z);
    buffer[used++] = '\n';
}

__attribute__((constructor)) static void start(void) {
    const char *path = getenv("TRACE_OUT");
    owner = getpid();
    if (path != NULL) fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
}

__attribute__((destructor)) static void stop(void) {
    if (fd >= 0 && getpid() == owner) flush();
    fd = -1;
}

void *malloc(size_t size) {
    void *p = __libc_malloc(size);
    if (p) record('a', 2, (uintptr_t)p, size, 0);
    return p;
}
void *calloc(size_t n, size_t size) {
    void *p = __libc_calloc(n, size);
    if (p) record('a', 2, (uintptr_t)p, n * size, 0);
    return p;
}
void *realloc(void *old, size_t size) {
    uintptr_t before = (uintptr_t)old;
    void *p = __libc_realloc(old, size);
    if (p) record('r', 3, before, (uintptr_t)p, size);
    else if (size == 0 && before) record('f', 1, before, 0, 0);
    return p;
}
void free(void *p) {
    if (p) record('f', 1, (uintptr_t)p, 0, 0);
    __libc_free(p);
}
