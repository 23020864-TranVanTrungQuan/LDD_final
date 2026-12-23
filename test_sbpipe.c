/*
 * test_sbpipe.c
 * Test suite for sbpipe Linux character device driver.
 *
 * Build:
 *   gcc -Wall -Wextra -O2 -pthread -o test_sbpipe test_sbpipe.c
 *
 * Run:
 *   sudo ./test_sbpipe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/wait.h>

#define DEVICE0 "/dev/sbpipe0"
#define DEVICE1 "/dev/sbpipe1"

#define TEST_CAPACITY 128
#define ATOMIC_SIZE 64

static int total_tests;
static int passed_tests;
static int failed_tests;

#define CHECK(condition, description) do {                 \
    total_tests++;                                          \
    if (condition) {                                        \
        passed_tests++;                                     \
        printf("[PASS] %s\n", description);                \
    } else {                                                \
        failed_tests++;                                     \
        printf("[FAIL] %s (errno=%d: %s)\n",                \
               description, errno, strerror(errno));       \
    }                                                       \
} while (0)

static ssize_t checked_write(int fd, const void *buffer, size_t length)
{
    return write(fd, buffer, length);
}

static ssize_t checked_read(int fd, void *buffer, size_t length)
{
    return read(fd, buffer, length);
}

static void clear_device(void)
{
    int fd;
    char buffer[TEST_CAPACITY];

    fd = open(DEVICE0, O_RDWR | O_NONBLOCK);
    if (fd < 0)
        return;

    while (read(fd, buffer, sizeof(buffer)) > 0)
        ;

    close(fd);
}

/* TC01 - Open device 0 */
static void test_open_device0(void)
{
    int fd = open(DEVICE0, O_RDWR);

    CHECK(fd >= 0, "TC01: Open /dev/sbpipe0");

    if (fd >= 0)
        close(fd);
}

/* TC02 - Open device 1 */
static void test_open_device1(void)
{
    int fd = open(DEVICE1, O_RDWR);

    CHECK(fd >= 0, "TC02: Open /dev/sbpipe1");

    if (fd >= 0)
        close(fd);
}

/* TC03 - Write data */
static void test_write(void)
{
    int fd;
    ssize_t result;

    clear_device();

    fd = open(DEVICE0, O_RDWR);
    if (fd < 0) {
        CHECK(0, "TC03: Write data");
        return;
    }

    result = write(fd, "Hello", 5);

    CHECK(result == 5, "TC03: Write 5 bytes");

    close(fd);
}

/* TC04 - Read data */
static void test_read(void)
{
    int fd;
    char buffer[16] = {0};
    ssize_t result;

    clear_device();

    fd = open(DEVICE0, O_RDWR);
    if (fd < 0) {
        CHECK(0, "TC04: Read data");
        return;
    }

    checked_write(fd, "Linux", 5);
    result = read(fd, buffer, 5);

    CHECK(result == 5 && memcmp(buffer, "Linux", 5) == 0,
          "TC04: Read back written data");

    close(fd);
}

/* TC05 - FIFO order */
static void test_fifo_order(void)
{
    int fd;
    char buffer[16] = {0};
    ssize_t result;

    clear_device();

    fd = open(DEVICE0, O_RDWR);
    if (fd < 0) {
        CHECK(0, "TC05: FIFO order");
        return;
    }

    checked_write(fd, "ABCDE", 5);
    checked_write(fd, "FGHIJ", 5);

    result = read(fd, buffer, 10);

    CHECK(result == 10 && memcmp(buffer, "ABCDEFGHIJ", 10) == 0,
          "TC05: FIFO byte ordering");

    close(fd);
}

/* TC06 - Ring buffer wraparound */
static void test_wraparound(void)
{
    int fd;
    char first[100];
    char second[80];
    char output[100];
    char expected[90];
    ssize_t result;
    int i;

    clear_device();

    fd = open(DEVICE0, O_RDWR);
    if (fd < 0) {
        CHECK(0, "TC06: Ring buffer wraparound");
        return;
    }

    for (i = 0; i < 100; i++)
        first[i] = (char)('A' + (i % 26));

    for (i = 0; i < 80; i++)
        second[i] = (char)('a' + (i % 26));

    if (write(fd, first, 100) != 100) {
        CHECK(0, "TC06: Initial write");
        close(fd);
        return;
    }

    if (read(fd, output, 90) != 90) {
        CHECK(0, "TC06: Initial read");
        close(fd);
        return;
    }

    if (write(fd, second, 80) != 80) {
        CHECK(0, "TC06: Write across ring boundary");
        close(fd);
        return;
    }

    memcpy(expected, first + 90, 10);
    memcpy(expected + 10, second, 80);

    result = read(fd, output, 90);

    CHECK(result == 90 && memcmp(output, expected, 90) == 0,
          "TC06: Ring buffer wraparound preserves byte order");

    close(fd);
}

/* TC07 - lseek must fail with ESPIPE */
static void test_lseek(void)
{
    int fd;
    off_t result;

    fd = open(DEVICE0, O_RDWR);
    if (fd < 0) {
        CHECK(0, "TC07: lseek returns ESPIPE");
        return;
    }

    errno = 0;
    result = lseek(fd, 0, SEEK_SET);

    CHECK(result == (off_t)-1 && errno == ESPIPE,
          "TC07: lseek returns ESPIPE");

    close(fd);
}

/* TC08 - Read from empty buffer with O_NONBLOCK */
static void test_nonblocking_read_empty(void)
{
    int fd;
    char buffer[8];
    ssize_t result;

    fd = open(DEVICE0, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        CHECK(0, "TC08: Open device for nonblocking read");
        return;
    }

    /* Drain any old data from the buffer */
    while (checked_read(fd, buffer, sizeof(buffer)) > 0) {
    }

    errno = 0;
    result = read(fd, buffer, sizeof(buffer));

    CHECK(result == -1 && errno == EAGAIN,
          "TC08: Empty nonblocking read returns EAGAIN");

    close(fd);
}

/* TC09 - Write to a full buffer with O_NONBLOCK */
static void test_nonblocking_write_full(void)
{
    int fd;
    char data[TEST_CAPACITY];
    ssize_t first;
    ssize_t second;

    clear_device();
    memset(data, 'X', sizeof(data));

    fd = open(DEVICE0, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        CHECK(0, "TC09: Nonblocking write on full buffer");
        return;
    }

    first = write(fd, data, sizeof(data));

    errno = 0;
    second = write(fd, "Z", 1);

    CHECK(first == TEST_CAPACITY,
          "TC09: Fill buffer using nonblocking write");

    CHECK(second == -1 && errno == EAGAIN,
          "TC09: Full nonblocking write returns EAGAIN");

    close(fd);
    clear_device();
}

/* TC10 - Poll reports readable data */
static void test_poll_readable(void)
{
    int fd;
    struct pollfd pfd;
    int result;

    clear_device();

    fd = open(DEVICE0, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        CHECK(0, "TC10: Poll readable");
        return;
    }

    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    result = poll(&pfd, 1, 0);
    CHECK(result == 0, "TC10: Empty buffer is not readable");

    checked_write(fd, "A", 1);

    pfd.revents = 0;
    result = poll(&pfd, 1, 100);

    CHECK(result > 0 && (pfd.revents & POLLIN),
          "TC10: Buffer with data is readable");

    close(fd);
    clear_device();
}

/* TC11 - Poll reports writable space */
static void test_poll_writable(void)
{
    int fd;
    struct pollfd pfd;
    int result;

    clear_device();

    fd = open(DEVICE0, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        CHECK(0, "TC11: Poll writable");
        return;
    }

    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;

    result = poll(&pfd, 1, 100);

    CHECK(result > 0 && (pfd.revents & POLLOUT),
          "TC11: Buffer with free space is writable");

    close(fd);
}

/* TC12 - Device 0 and device 1 have independent buffers */
static void test_independent_devices(void)
{
    int fd0;
    int fd1;
    char buffer[16] = {0};
    ssize_t result;

    clear_device();

    fd0 = open(DEVICE0, O_RDWR | O_NONBLOCK);
    fd1 = open(DEVICE1, O_RDWR | O_NONBLOCK);

    if (fd0 < 0 || fd1 < 0) {
        CHECK(0, "TC12: Independent device buffers");
        if (fd0 >= 0)
            close(fd0);
        if (fd1 >= 0)
            close(fd1);
        return;
    }

    checked_write(fd0, "DEVICE0", 7);

    errno = 0;
    result = read(fd1, buffer, sizeof(buffer));

    CHECK(result == -1 && errno == EAGAIN,
          "TC12: Data written to device0 is absent from device1");

    memset(buffer, 0, sizeof(buffer));
    result = read(fd0, buffer, sizeof(buffer));

    CHECK(result == 7 && memcmp(buffer, "DEVICE0", 7) == 0,
          "TC12: Device0 retains its own data");

    close(fd0);
    close(fd1);
}

/* TC13 - Zero-length read and write */
static void test_zero_length_io(void)
{
    int fd;
    char byte = 'A';
    ssize_t r;
    ssize_t w;

    fd = open(DEVICE0, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        CHECK(0, "TC13: Zero-length read and write");
        return;
    }

    r = read(fd, &byte, 0);
    w = write(fd, &byte, 0);

    CHECK(r == 0 && w == 0,
          "TC13: Zero-length read and write return zero");

    close(fd);
}

/* Shared data for blocking tests */
struct io_thread_data {
    int fd;
    volatile int started;
    volatile int finished;
    ssize_t result;
    char buffer[16];
};

static void *blocking_reader(void *arg)
{
    struct io_thread_data *data = arg;

    data->started = 1;
    data->result = read(data->fd, data->buffer, 5);
    data->finished = 1;

    return NULL;
}

static void *blocking_writer(void *arg)
{
    struct io_thread_data *data = arg;

    data->started = 1;
    data->result = write(data->fd, "Z", 1);
    data->finished = 1;

    return NULL;
}

/* TC14 - Empty blocking read waits for data */
static void test_blocking_read(void)
{
    int reader_fd;
    int writer_fd;
    pthread_t thread;
    struct io_thread_data data = {0};
    int created;

    clear_device();

    reader_fd = open(DEVICE0, O_RDONLY);
    writer_fd = open(DEVICE0, O_WRONLY);

    if (reader_fd < 0 || writer_fd < 0) {
        CHECK(0, "TC14: Blocking read waits for data");
        if (reader_fd >= 0)
            close(reader_fd);
        if (writer_fd >= 0)
            close(writer_fd);
        return;
    }

    data.fd = reader_fd;
    created = pthread_create(&thread, NULL, blocking_reader, &data);

    if (created != 0) {
        CHECK(0, "TC14: Create blocking reader thread");
        close(reader_fd);
        close(writer_fd);
        return;
    }

    usleep(200000);

    CHECK(data.finished == 0,
          "TC14: Reader remains blocked while buffer is empty");

    checked_write(writer_fd, "HELLO", 5);

    pthread_join(thread, NULL);

    CHECK(data.result == 5 &&
          memcmp(data.buffer, "HELLO", 5) == 0,
          "TC14: Reader wakes and receives data");

    close(reader_fd);
    close(writer_fd);
}

/* TC15 - Full blocking write waits for free space */
static void test_blocking_write(void)
{
    int filler_fd;
    int reader_fd;
    int writer_fd;
    pthread_t thread;
    struct io_thread_data data = {0};
    char fill[TEST_CAPACITY];
    char byte;
    int created;

    clear_device();
    memset(fill, 'F', sizeof(fill));

    filler_fd = open(DEVICE0, O_WRONLY);
    reader_fd = open(DEVICE0, O_RDONLY);
    writer_fd = open(DEVICE0, O_WRONLY);

    if (filler_fd < 0 || reader_fd < 0 || writer_fd < 0) {
        CHECK(0, "TC15: Blocking write waits for space");
        if (filler_fd >= 0)
            close(filler_fd);
        if (reader_fd >= 0)
            close(reader_fd);
        if (writer_fd >= 0)
            close(writer_fd);
        return;
    }

    if (write(filler_fd, fill, sizeof(fill)) != sizeof(fill)) {
        CHECK(0, "TC15: Fill buffer before blocking write");
        close(filler_fd);
        close(reader_fd);
        close(writer_fd);
        return;
    }

    data.fd = writer_fd;
    created = pthread_create(&thread, NULL, blocking_writer, &data);

    if (created != 0) {
        CHECK(0, "TC15: Create blocking writer thread");
        close(filler_fd);
        close(reader_fd);
        close(writer_fd);
        return;
    }

    usleep(200000);

    CHECK(data.finished == 0,
          "TC15: Writer remains blocked while buffer is full");

    if (read(reader_fd, &byte, 1) != 1) {
        CHECK(0, "TC15: Reader frees one byte");
    } else {
        CHECK(1, "TC15: Reader frees one byte");
    }

    pthread_join(thread, NULL);

    CHECK(data.result == 1,
          "TC15: Writer wakes and writes one byte");

    close(filler_fd);
    close(reader_fd);
    close(writer_fd);
    clear_device();
}

/* TC16 - Invalid write pointer returns EFAULT */
static void test_invalid_write_pointer(void)
{
    long page_size;
    char *memory;
    char *bad_pointer;
    int fd;
    ssize_t result;

    page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        CHECK(0, "TC16: Invalid write pointer returns EFAULT");
        return;
    }

    memory = mmap(NULL, (size_t)page_size * 2,
                  PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    if (memory == MAP_FAILED) {
        CHECK(0, "TC16: Allocate memory for invalid pointer test");
        return;
    }

    if (mprotect(memory + page_size, (size_t)page_size, PROT_NONE) < 0) {
        CHECK(0, "TC16: Protect second memory page");
        munmap(memory, (size_t)page_size * 2);
        return;
    }

    bad_pointer = memory + page_size - 4;
    memcpy(bad_pointer, "ABCD", 4);

    fd = open(DEVICE0, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        CHECK(0, "TC16: Invalid write pointer returns EFAULT");
        munmap(memory, (size_t)page_size * 2);
        return;
    }

    errno = 0;
    result = write(fd, bad_pointer, 8);

    CHECK(result == -1 && errno == EFAULT,
          "TC16: Invalid write pointer returns EFAULT");

    close(fd);
    munmap(memory, (size_t)page_size * 2);
    clear_device();
}

/* TC17 - Invalid read pointer returns EFAULT */
static void test_invalid_read_pointer(void)
{
    long page_size;
    char *memory;
    char *bad_pointer;
    int fd;
    ssize_t result;
    char output[8] = {0};

    page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        CHECK(0, "TC17: Invalid read pointer returns EFAULT");
        return;
    }

    memory = mmap(NULL, (size_t)page_size * 2,
                  PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    if (memory == MAP_FAILED) {
        CHECK(0, "TC17: Allocate memory for invalid read test");
        return;
    }

    if (mprotect(memory + page_size, (size_t)page_size, PROT_NONE) < 0) {
        CHECK(0, "TC17: Protect second memory page");
        munmap(memory, (size_t)page_size * 2);
        return;
    }

    bad_pointer = memory + page_size - 4;

    clear_device();

    fd = open(DEVICE0, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        CHECK(0, "TC17: Invalid read pointer returns EFAULT");
        munmap(memory, (size_t)page_size * 2);
        return;
    }

    checked_write(fd, "DATADATA", 8);

    errno = 0;
    result = read(fd, bad_pointer, 8);

    CHECK(result == -1 && errno == EFAULT,
          "TC17: Invalid read pointer returns EFAULT");

    result = read(fd, output, sizeof(output));

    CHECK(result == 8 && memcmp(output, "DATADATA", 8) == 0,
          "TC17: Failed read does not consume buffered data");

    close(fd);
    munmap(memory, (size_t)page_size * 2);
    clear_device();
}

/* TC18 - Atomic writes from concurrent writers */
struct atomic_data {
    int fd;
    char value;
    pthread_barrier_t *barrier;
    ssize_t result;
};

static void *atomic_writer(void *arg)
{
    struct atomic_data *data = arg;
    char buffer[ATOMIC_SIZE];

    memset(buffer, data->value, sizeof(buffer));
    pthread_barrier_wait(data->barrier);

    data->result = write(data->fd, buffer, sizeof(buffer));
    return NULL;
}

static void test_atomic_write(void)
{
    int fd1;
    int fd2;
    int reader_fd;
    pthread_t t1;
    pthread_t t2;
    pthread_barrier_t barrier;
    struct atomic_data a;
    struct atomic_data b;
    char output[ATOMIC_SIZE * 2];
    int valid;

    clear_device();

    fd1 = open(DEVICE0, O_WRONLY);
    fd2 = open(DEVICE0, O_WRONLY);
    reader_fd = open(DEVICE0, O_RDONLY);

    if (fd1 < 0 || fd2 < 0 || reader_fd < 0) {
        CHECK(0, "TC18: Atomic write setup");
        if (fd1 >= 0) close(fd1);
        if (fd2 >= 0) close(fd2);
        if (reader_fd >= 0) close(reader_fd);
        return;
    }

    pthread_barrier_init(&barrier, NULL, 2);

    a.fd = fd1;
    a.value = 'A';
    a.barrier = &barrier;
    a.result = -1;

    b.fd = fd2;
    b.value = 'B';
    b.barrier = &barrier;
    b.result = -1;

    pthread_create(&t1, NULL, atomic_writer, &a);
    pthread_create(&t2, NULL, atomic_writer, &b);

    pthread_join(t1, NULL);
    pthread_join(t2, NULL);

    pthread_barrier_destroy(&barrier);

    if (read(reader_fd, output, sizeof(output)) != sizeof(output)) {
        valid = 0;
    } else {
        valid = 1;

        if (a.result != ATOMIC_SIZE || b.result != ATOMIC_SIZE)
            valid = 0;

        if (!((output[0] == 'A' &&
               output[ATOMIC_SIZE] == 'B') ||
              (output[0] == 'B' &&
               output[ATOMIC_SIZE] == 'A')))
            valid = 0;

        for (int i = 0; i < ATOMIC_SIZE; i++) {
            if (output[i] != output[0])
                valid = 0;

            if (output[ATOMIC_SIZE + i] != output[ATOMIC_SIZE])
                valid = 0;
        }
    }

    CHECK(valid, "TC18: Concurrent writes of 64 bytes are not interleaved");

    close(fd1);
    close(fd2);
    close(reader_fd);
}

/* TC19 - Open file prevents module removal */
static void test_module_busy(void)
{
    int ready_pipe[2];
    int release_pipe[2];
    pid_t child;
    char signal_byte = 'R';
    char received;
    int status;
    int result;
    int valid = 0;

    if (pipe(ready_pipe) < 0 || pipe(release_pipe) < 0) {
        CHECK(0, "TC19: Module cannot be removed while device is open");
        return;
    }

    child = fork();

    if (child < 0) {
        CHECK(0, "TC19: Create child process");
        close(ready_pipe[0]);
        close(ready_pipe[1]);
        close(release_pipe[0]);
        close(release_pipe[1]);
        return;
    }

    if (child == 0) {
        int fd = open(DEVICE0, O_RDONLY);

        close(ready_pipe[0]);
        close(release_pipe[1]);

        if (fd < 0)
            _exit(2);

        checked_write(ready_pipe[1], &signal_byte, 1);
        checked_read(release_pipe[0], &received, 1);

        close(fd);
        _exit(0);
    }

    close(ready_pipe[1]);
    close(release_pipe[0]);

    if (read(ready_pipe[0], &received, 1) == 1) {
        result = system("rmmod sbpipe >/dev/null 2>&1");

        if (result != 0)
            valid = 1;
    }

    checked_write(release_pipe[1], &signal_byte, 1);
    close(ready_pipe[0]);
    close(release_pipe[1]);

    waitpid(child, &status, 0);

    CHECK(valid, "TC19: rmmod is refused while a device file is open");
}

/* TC20 - Basic concurrent writers/readers correctness */
#define STRESS_WRITERS 4
#define STRESS_READERS 4
#define STRESS_SECONDS 60
#define RECORD_MAGIC 0x53425050U
#define RECORD_DATA 1U
#define RECORD_END 2U
#define MAX_RECORDS 500000U

struct stress_record {
    uint32_t magic;
    uint32_t writer;
    uint32_t sequence;
    uint32_t checksum;
    uint32_t type;
    uint32_t reserved[3];
};

struct stress_context {
    pthread_mutex_t read_lock;
    pthread_mutex_t state_lock;
    unsigned char *seen;
    unsigned int end_count;
    unsigned int records_seen[STRESS_WRITERS];
    unsigned int end_sequence[STRESS_WRITERS];
    int failed;
    struct timespec deadline;
};

static struct stress_context stress;

static uint32_t record_checksum(const struct stress_record *record)
{
    return record->magic ^ record->writer ^
           record->sequence ^ record->type ^ 0xA5A55A5AU;
}

static int time_before_deadline(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);

    if (now.tv_sec < stress.deadline.tv_sec)
        return 1;

    if (now.tv_sec > stress.deadline.tv_sec)
        return 0;

    return now.tv_nsec < stress.deadline.tv_nsec;
}

static void *stress_writer(void *arg)
{
    unsigned int id = *(unsigned int *)arg;
    unsigned int sequence = 0;
    int fd;

    fd = open(DEVICE0, O_WRONLY);
    if (fd < 0) {
        pthread_mutex_lock(&stress.state_lock);
        stress.failed = 1;
        pthread_mutex_unlock(&stress.state_lock);
        return NULL;
    }

    while (time_before_deadline() && sequence < MAX_RECORDS) {
        struct stress_record record;

        memset(&record, 0, sizeof(record));
        record.magic = RECORD_MAGIC;
        record.writer = id;
        record.sequence = sequence;
        record.type = RECORD_DATA;
        record.checksum = record_checksum(&record);

        if (write(fd, &record, sizeof(record)) != sizeof(record)) {
            pthread_mutex_lock(&stress.state_lock);
            stress.failed = 1;
            pthread_mutex_unlock(&stress.state_lock);
            break;
        }

        sequence++;
    }

    {
        struct stress_record end_record;

        memset(&end_record, 0, sizeof(end_record));
        end_record.magic = RECORD_MAGIC;
        end_record.writer = id;
        end_record.sequence = sequence;
        end_record.type = RECORD_END;
        end_record.checksum = record_checksum(&end_record);

        if (write(fd, &end_record, sizeof(end_record)) != sizeof(end_record)) {
            pthread_mutex_lock(&stress.state_lock);
            stress.failed = 1;
            pthread_mutex_unlock(&stress.state_lock);
        }
    }

    close(fd);
    return NULL;
}

static void *stress_reader(void *arg)
{
    (void)arg;

    int fd = open(DEVICE0, O_RDONLY | O_NONBLOCK);

    if (fd < 0) {
        pthread_mutex_lock(&stress.state_lock);
        stress.failed = 1;
        pthread_mutex_unlock(&stress.state_lock);
        return NULL;
    }

    for (;;) {
        struct stress_record record;
        struct pollfd pfd;
        ssize_t result;
        int should_exit;

        pthread_mutex_lock(&stress.state_lock);
        should_exit = stress.end_count >= STRESS_WRITERS ||
                      stress.failed;
        pthread_mutex_unlock(&stress.state_lock);

        if (should_exit)
            break;

        pthread_mutex_lock(&stress.read_lock);

        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;

        result = poll(&pfd, 1, 100);

        if (result <= 0 || !(pfd.revents & POLLIN)) {
            pthread_mutex_unlock(&stress.read_lock);
            continue;
        }

        result = read(fd, &record, sizeof(record));

        pthread_mutex_unlock(&stress.read_lock);

        if (result != sizeof(record)) {
            if (result < 0 && (errno == EAGAIN || errno == EINTR))
                continue;

            pthread_mutex_lock(&stress.state_lock);
            stress.failed = 1;
            pthread_mutex_unlock(&stress.state_lock);
            break;
        }

        pthread_mutex_lock(&stress.state_lock);

        if (record.magic != RECORD_MAGIC ||
            record.writer >= STRESS_WRITERS ||
            record.checksum != record_checksum(&record)) {
            stress.failed = 1;
        } else if (record.type == RECORD_DATA) {
            size_t index;

            if (record.sequence >= MAX_RECORDS) {
                stress.failed = 1;
            } else {
                index = (size_t)record.writer * MAX_RECORDS +
                        record.sequence;

                if (stress.seen[index]) {
                    stress.failed = 1;
                } else {
                    stress.seen[index] = 1;
                    stress.records_seen[record.writer]++;
                }
            }
        } else if (record.type == RECORD_END) {
            if (stress.end_sequence[record.writer] != 0) {
                stress.failed = 1;
            } else {
                stress.end_sequence[record.writer] =
                    record.sequence + 1;
                stress.end_count++;
            }
        } else {
            stress.failed = 1;
        }

        pthread_mutex_unlock(&stress.state_lock);
    }

    close(fd);
    return NULL;
}

static void test_stress(void)
{
    pthread_t writers[STRESS_WRITERS];
    pthread_t readers[STRESS_READERS];
    unsigned int writer_ids[STRESS_WRITERS];
    unsigned int i;
    int valid;
    int rc;

    clear_device();
    memset(&stress, 0, sizeof(stress));

    stress.seen = calloc(STRESS_WRITERS * (size_t)MAX_RECORDS, 1);

    if (!stress.seen) {
        CHECK(0, "TC20: Allocate stress verification memory");
        return;
    }

    rc = pthread_mutex_init(&stress.read_lock, NULL);
    if (rc != 0) {
        fprintf(stderr, "Cannot initialize read mutex: %s\n",
                strerror(rc));
        free(stress.seen);
        exit(EXIT_FAILURE);
    }

    rc = pthread_mutex_init(&stress.state_lock, NULL);
    if (rc != 0) {
        fprintf(stderr, "Cannot initialize state mutex: %s\n",
                strerror(rc));
        pthread_mutex_destroy(&stress.read_lock);
        free(stress.seen);
        exit(EXIT_FAILURE);
    }

    clock_gettime(CLOCK_MONOTONIC, &stress.deadline);
    stress.deadline.tv_sec += STRESS_SECONDS;

    /* Create all reader threads */
    for (i = 0; i < STRESS_READERS; i++) {
        rc = pthread_create(&readers[i], NULL, stress_reader, NULL);

        if (rc != 0) {
            fprintf(stderr, "Cannot create reader thread: %s\n",
                    strerror(rc));
            exit(EXIT_FAILURE);
        }
    }

    /* Create all writer threads */
    for (i = 0; i < STRESS_WRITERS; i++) {
        writer_ids[i] = i;

        rc = pthread_create(&writers[i], NULL,
                            stress_writer, &writer_ids[i]);

        if (rc != 0) {
            fprintf(stderr, "Cannot create writer thread: %s\n",
                    strerror(rc));
            exit(EXIT_FAILURE);
        }
    }

    /* Wait for all writers */
    for (i = 0; i < STRESS_WRITERS; i++)
        pthread_join(writers[i], NULL);

    /* Wait for all readers */
    for (i = 0; i < STRESS_READERS; i++)
        pthread_join(readers[i], NULL);

    pthread_mutex_lock(&stress.state_lock);

    valid = !stress.failed &&
            stress.end_count == STRESS_WRITERS;

    for (i = 0; i < STRESS_WRITERS; i++) {
        if (stress.end_sequence[i] == 0 ||
            stress.records_seen[i] != stress.end_sequence[i] - 1)
            valid = 0;
    }

    pthread_mutex_unlock(&stress.state_lock);

    CHECK(valid,
          "TC20: 4 writers + 4 readers, 60-second integrity stress test");

    pthread_mutex_destroy(&stress.read_lock);
    pthread_mutex_destroy(&stress.state_lock);

    free(stress.seen);
    stress.seen = NULL;

    clear_device();
}

/* Main */
int main(void)
{
    printf("\n====================================\n");
    printf("       SBPIPE DRIVER TEST SUITE     \n");
    printf("====================================\n\n");

    test_open_device0();
    test_open_device1();
    test_write();
    test_read();
    test_fifo_order();
    test_wraparound();
    test_lseek();
    test_nonblocking_read_empty();
    test_nonblocking_write_full();
    test_poll_readable();
    test_poll_writable();
    test_independent_devices();
    test_zero_length_io();
    test_blocking_read();
    test_blocking_write();
    test_invalid_write_pointer();
    test_invalid_read_pointer();
    test_atomic_write();
    test_module_busy();
    test_stress();

    printf("\n====================================\n");
    printf("Total : %d\n", total_tests);
    printf("Passed: %d\n", passed_tests);
    printf("Failed: %d\n", failed_tests);
    printf("====================================\n");

    return failed_tests == 0 ? 0 : 1;
}
