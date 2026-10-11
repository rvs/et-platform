#ifndef TEST_ONLY
#error production bypass forbidden
#endif
static int model_close(int);
static int model_ioctl(int, unsigned long, ...);
static int model_socket(int, int, int);
#define close model_close
#define ioctl model_ioctl
#define socket model_socket
