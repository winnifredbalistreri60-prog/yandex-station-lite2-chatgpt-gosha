#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define DHCP_MIN_LEN 240
#define MAX_LEASES 32

static volatile sig_atomic_t running = 1;

static void on_sig(int sig) {
    (void)sig;
    running = 0;
}

struct lease_entry {
    uint8_t used;
    uint8_t mac[6];
    uint8_t host;
};

static struct lease_entry leases[MAX_LEASES];

/* Deterministic collision-free host octet in 10..49 on the /24 subnet. */
static uint8_t alloc_host(const uint8_t mac[6]) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) {
        h ^= mac[i];
        h *= 16777619u;
    }
    int free_idx = -1;
    for (int i = 0; i < MAX_LEASES; i++) {
        if (leases[i].used) {
            if (memcmp(leases[i].mac, mac, 6) == 0)
                return leases[i].host;
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }
    for (uint8_t off = 0; off < 40; off++) {
        uint8_t cand = (uint8_t)(10 + ((h + off) % 40));
        int clash = 0;
        for (int i = 0; i < MAX_LEASES; i++) {
            if (leases[i].used && leases[i].host == cand) {
                clash = 1;
                break;
            }
        }
        if (!clash) {
            int slot = (free_idx >= 0) ? free_idx : (int)(h % MAX_LEASES);
            leases[slot].used = 1;
            memcpy(leases[slot].mac, mac, 6);
            leases[slot].host = cand;
            return cand;
        }
    }
    return 49;
}

static int parse_msg_type(const uint8_t *opt, int len) {
    int i = 0;
    while (i < len) {
        uint8_t code = opt[i++];
        if (code == 0)
            continue;
        if (code == 255)
            break;
        if (i >= len)
            break;
        uint8_t olen = opt[i++];
        if (i + olen > len)
            break;
        if (code == 53 && olen >= 1)
            return opt[i];
        i += olen;
    }
    return -1;
}

int main(int argc, char **argv) {
    const char *iface = (argc > 1 && argv[1][0]) ? argv[1] : "p2p0";
    const char *srv_str = (argc > 2 && argv[2][0]) ? argv[2] : "10.10.10.1";

    struct in_addr srv_ip;
    if (inet_aton(srv_str, &srv_ip) == 0) {
        fprintf(stderr, "invalid server ip\n");
        return 1;
    }
    uint32_t net_prefix = ntohl(srv_ip.s_addr) & 0xFFFFFF00u;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }

    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, iface, (socklen_t)strlen(iface) + 1) < 0) {
        perror("SO_BINDTODEVICE");
        close(fd);
        return 1;
    }

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(67);
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        perror("bind");
        close(fd);
        return 1;
    }

    printf("rescue-dhcpd ready iface=%s\n", iface);
    fflush(stdout);

    uint8_t rx[1024], tx[548];
    while (running) {
        ssize_t n = recv(fd, rx, sizeof(rx), 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n < DHCP_MIN_LEN)
            continue;
        if (rx[0] != 1 || rx[1] != 1 || rx[2] != 6)
            continue;
        if (rx[236] != 99 || rx[237] != 130 || rx[238] != 83 || rx[239] != 99)
            continue;

        int mtype = parse_msg_type(rx + 240, (int)n - 240);
        if (mtype != 1 && mtype != 3)
            continue;

        uint8_t reply_type = (mtype == 1) ? 2 : 5;
        uint8_t host = alloc_host(rx + 28);
        uint32_t yi = htonl(net_prefix | host);

        memset(tx, 0, sizeof(tx));
        tx[0] = 2; /* BOOTREPLY */
        tx[1] = 1;
        tx[2] = 6;
        memcpy(tx + 4, rx + 4, 4);   /* xid */
        tx[10] = 0x80;                /* broadcast flag so 0.0.0.0 clients receive reply */
        memcpy(tx + 16, &yi, 4);      /* yiaddr */
        memcpy(tx + 20, &srv_ip.s_addr, 4); /* siaddr */
        memcpy(tx + 28, rx + 28, 16); /* chaddr */
        tx[236] = 99; tx[237] = 130; tx[238] = 83; tx[239] = 99;

        int p = 240;
        tx[p++] = 53; tx[p++] = 1; tx[p++] = reply_type;
        tx[p++] = 54; tx[p++] = 4; memcpy(tx + p, &srv_ip.s_addr, 4); p += 4;
        uint32_t lease_s = htonl(3600);
        tx[p++] = 51; tx[p++] = 4; memcpy(tx + p, &lease_s, 4); p += 4;
        uint32_t mask = htonl(0xFFFFFF00u);
        tx[p++] = 1;  tx[p++] = 4; memcpy(tx + p, &mask, 4); p += 4;
        tx[p++] = 3;  tx[p++] = 4; memcpy(tx + p, &srv_ip.s_addr, 4); p += 4;
        tx[p++] = 255;

        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(68);
        dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        sendto(fd, tx, (size_t)p, 0, (struct sockaddr *)&dst, sizeof(dst));
    }

    close(fd);
    return 0;
}
