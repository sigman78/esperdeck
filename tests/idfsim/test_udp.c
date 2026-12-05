/* idfsim contract: esp_timer_get_time() and the UDP calls a component
 * uses as on lwIP (mosh_net.c). */
#include "esp_timer.h"
#include <sys/socket.h>
#include <stdio.h>
#include <string.h>

static int fail(const char *what)
{
    fprintf(stderr, "FAIL: %s\n", what);
    return 1;
}

int main(void)
{
    const int64_t t0 = esp_timer_get_time();
    Sleep(50);
    const int64_t dt = esp_timer_get_time() - t0;
    if (t0 < 0 || dt < 40000 || dt > 1000000) return fail("esp_timer_get_time");

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return fail("WSAStartup");
    const int a = socket(AF_INET, SOCK_DGRAM, 0), b = socket(AF_INET, SOCK_DGRAM, 0);
    if (a < 0 || b < 0) return fail("socket");
    struct sockaddr_in addr = { .sin_family = AF_INET };
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(b, (struct sockaddr *)&addr, sizeof(addr)) != 0) return fail("bind");
    socklen_t al = sizeof(addr);
    getsockname(b, (struct sockaddr *)&addr, &al);
    int on = 1;
    ioctl(b, FIONBIO, &on);

    /* nothing queued: a non-blocking receive returns at once */
    uint8_t buf[64];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    if (recvfrom(b, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl) > 0)
        return fail("empty recvfrom");

    const uint8_t msg[] = "datagram";
    if (sendto(a, msg, sizeof(msg), 0, (struct sockaddr *)&addr, sizeof(addr)) != (int)sizeof(msg))
        return fail("sendto");
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(b, &rd);
    struct timeval tv = { .tv_sec = 2 };
    if (select(b + 1, &rd, NULL, NULL, &tv) != 1) return fail("select");
    fl = sizeof(from);
    const int r = recvfrom(b, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
    if (r != (int)sizeof(msg) || memcmp(buf, msg, sizeof(msg)) != 0) return fail("recvfrom");
    if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) return fail("source address");
    close(a);
    close(b);
    WSACleanup();
    puts("OK");
    return 0;
}
