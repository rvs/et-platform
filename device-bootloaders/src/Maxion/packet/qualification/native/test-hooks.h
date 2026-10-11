/* TEST_ONLY: device syscalls are modeled, never forwarded. Local mmap is real. */
#ifndef TEST_ONLY
#error test hooks forbidden in production
#endif
static int model_open(const char *, int, ...);
static int model_close(int);
static int model_lstat(const char *, struct stat *);
static int model_fstat(int, struct stat *);
static int model_ioctl(int, unsigned long, ...);
static int model_poll(struct pollfd *, nfds_t, int);
static ssize_t model_read(int, void *, size_t);
static ssize_t model_write(int, const void *, size_t);
static int model_clock(clockid_t, struct timespec *);
#define open model_open
#define close model_close
#define lstat model_lstat
#define fstat model_fstat
#define ioctl model_ioctl
#define poll model_poll
#define read model_read
#define write model_write
#define clock_gettime model_clock
