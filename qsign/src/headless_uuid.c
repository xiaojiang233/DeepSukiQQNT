#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

void uuid_generate(unsigned char out[16]) {
    int ok = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, out, 16);
        close(fd);
        if (n == 16) ok = 1;
    }
    if (!ok) {
        uint64_t s = (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 16);
        for (int i = 0; i < 16; ++i) {
            s = s * 6364136223846793005ULL + 1442695040888963407ULL;
            out[i] = (unsigned char)(s >> 56);
        }
    }
    out[6] = (unsigned char)((out[6] & 0x0f) | 0x40);
    out[8] = (unsigned char)((out[8] & 0x3f) | 0x80);
}

void uuid_unparse(const unsigned char uu[16], char* out) {
    snprintf(out, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             uu[0], uu[1], uu[2], uu[3], uu[4], uu[5], uu[6], uu[7],
             uu[8], uu[9], uu[10], uu[11], uu[12], uu[13], uu[14], uu[15]);
}
