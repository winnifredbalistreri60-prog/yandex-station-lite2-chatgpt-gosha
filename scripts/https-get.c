#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_st SSL;
typedef struct ssl_method_st SSL_METHOD;
typedef struct x509_verify_param_st X509_VERIFY_PARAM;

extern const SSL_METHOD *TLS_client_method(void);
extern SSL_CTX *SSL_CTX_new(const SSL_METHOD *method);
extern void SSL_CTX_free(SSL_CTX *ctx);
extern int SSL_CTX_load_verify_locations(SSL_CTX *ctx, const char *cafile, const char *capath);
extern void SSL_CTX_set_verify(SSL_CTX *ctx, int mode, void *cb);
extern SSL *SSL_new(SSL_CTX *ctx);
extern void SSL_free(SSL *ssl);
extern int SSL_set_fd(SSL *ssl, int fd);
extern long SSL_ctrl(SSL *ssl, int cmd, long larg, void *parg);
extern X509_VERIFY_PARAM *SSL_get0_param(SSL *ssl);
extern int X509_VERIFY_PARAM_set1_host(X509_VERIFY_PARAM *param, const char *name, size_t namelen);
extern int X509_VERIFY_PARAM_set_flags(X509_VERIFY_PARAM *param, unsigned long flags);
extern int SSL_connect(SSL *ssl);
extern int SSL_write(SSL *ssl, const void *buf, int num);
extern int SSL_read(SSL *ssl, void *buf, int num);
extern int SSL_shutdown(SSL *ssl);

#define SSL_VERIFY_PEER 1
#define SSL_CTRL_SET_TLSEXT_HOSTNAME 55
#define TLSEXT_NAMETYPE_host_name 0
#define X509_V_FLAG_TRUSTED_FIRST 0x8000
#define TIMEOUT_SEC 4
#define MAX_RESP (512 * 1024)

static int parse_url(const char *url, int *is_https, char *host, size_t hlen, char *port, size_t plen, const char **path) {
    const char *p = url;
    if (strncmp(p, "https://", 8) == 0) {
        *is_https = 1;
        p += 8;
        snprintf(port, plen, "443");
    } else if (strncmp(p, "http://", 7) == 0) {
        *is_https = 0;
        p += 7;
        snprintf(port, plen, "80");
    } else {
        return -1;
    }

    const char *slash = strchr(p, '/');
    size_t hplen = slash ? (size_t)(slash - p) : strlen(p);
    if (hplen == 0 || hplen >= hlen)
        return -1;

    char hp[256];
    if (hplen >= sizeof(hp))
        return -1;
    memcpy(hp, p, hplen);
    hp[hplen] = '\0';

    char *col = strrchr(hp, ':');
    if (col && strchr(col + 1, ']') == NULL) {
        *col = '\0';
        if (col[1] == '\0' || strlen(col + 1) >= plen)
            return -1;
        snprintf(port, plen, "%s", col + 1);
    }
    if (hp[0] == '[' && hp[strlen(hp) - 1] == ']') {
        hp[strlen(hp) - 1] = '\0';
        snprintf(host, hlen, "%s", hp + 1);
    } else {
        snprintf(host, hlen, "%s", hp);
    }
    *path = slash ? slash : "/";
    return 0;
}

static int ci_contains_chunked(const char *hdr, size_t hlen) {
    const char *needle = "transfer-encoding:";
    size_t nlen = strlen(needle);
    for (size_t i = 0; i + nlen <= hlen; i++) {
        size_t j = 0;
        while (j < nlen && tolower((unsigned char)hdr[i + j]) == needle[j])
            j++;
        if (j == nlen) {
            const char *line_end = memchr(hdr + i, '\n', hlen - i);
            size_t llen = line_end ? (size_t)(line_end - (hdr + i)) : (hlen - i);
            for (size_t k = nlen; k + 7 <= llen; k++) {
                const char *w = "chunked";
                size_t m = 0;
                while (m < 7 && tolower((unsigned char)hdr[i + k + m]) == w[m])
                    m++;
                if (m == 7)
                    return 1;
            }
        }
    }
    return 0;
}

static int decode_chunked(const char *src, size_t slen, FILE *out) {
    size_t pos = 0;
    while (pos < slen) {
        const char *crlf = NULL;
        for (size_t i = pos; i + 1 < slen; i++) {
            if (src[i] == '\r' && src[i + 1] == '\n') {
                crlf = src + i;
                break;
            }
        }
        if (!crlf)
            return -1;
        unsigned long chunk_sz = strtoul(src + pos, NULL, 16);
        pos = (size_t)(crlf - src) + 2;
        if (chunk_sz == 0)
            return 0;
        if (pos + chunk_sz > slen)
            return -1;
        if (fwrite(src + pos, 1, chunk_sz, out) != chunk_sz)
            return -1;
        pos += chunk_sz;
        if (pos + 2 <= slen && src[pos] == '\r' && src[pos + 1] == '\n')
            pos += 2;
    }
    return 0;
}

static int connect_timeout(const struct addrinfo *ai, int ms) {
    int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0)
        return -1;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd);
        return -1;
    }
    int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
    if (rc < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    if (rc != 0) {
        struct pollfd pfd = {.fd = fd, .events = POLLOUT};
        if (poll(&pfd, 1, ms) <= 0) {
            close(fd);
            return -1;
        }
        int err = 0;
        socklen_t elen = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) < 0 || err != 0) {
            close(fd);
            return -1;
        }
    }
    fcntl(fd, F_SETFL, flags);
    struct timeval tv = {.tv_sec = TIMEOUT_SEC, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
}

static int fetch_addr(const struct addrinfo *ai, int is_https, const char *host, const char *path) {
    int fd = connect_timeout(ai, TIMEOUT_SEC * 1000);
    if (fd < 0)
        return -1;

    SSL_CTX *ctx = NULL;
    SSL *ssl = NULL;
    if (is_https) {
        ctx = SSL_CTX_new(TLS_client_method());
        if (!ctx || SSL_CTX_load_verify_locations(ctx, "/etc/ssl/certs/ca-certificates.crt", NULL) != 1) {
            if (ctx) SSL_CTX_free(ctx);
            close(fd);
            return -1;
        }
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
        ssl = SSL_new(ctx);
        if (!ssl) {
            SSL_CTX_free(ctx);
            close(fd);
            return -1;
        }
        SSL_set_fd(ssl, fd);
        SSL_ctrl(ssl, SSL_CTRL_SET_TLSEXT_HOSTNAME, TLSEXT_NAMETYPE_host_name, (void *)host);
        X509_VERIFY_PARAM *vpm = SSL_get0_param(ssl);
        X509_VERIFY_PARAM_set_flags(vpm, X509_V_FLAG_TRUSTED_FIRST);
        if (X509_VERIFY_PARAM_set1_host(vpm, host, strlen(host)) != 1 || SSL_connect(ssl) != 1) {
            SSL_free(ssl);
            SSL_CTX_free(ctx);
            close(fd);
            return -1;
        }
    }

    char req[1024];
    int rlen = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Happ/1.0\r\nAccept: */*\r\nConnection: close\r\n\r\n",
                        path, host);
    if (rlen <= 0 || rlen >= (int)sizeof(req)) {
        if (ssl) { SSL_free(ssl); SSL_CTX_free(ctx); }
        close(fd);
        return -1;
    }

    int sent = 0;
    while (sent < rlen) {
        int w = ssl ? SSL_write(ssl, req + sent, rlen - sent) : (int)send(fd, req + sent, (size_t)(rlen - sent), 0);
        if (w <= 0) {
            if (ssl) { SSL_free(ssl); SSL_CTX_free(ctx); }
            close(fd);
            return -1;
        }
        sent += w;
    }

    char *buf = malloc(MAX_RESP + 1);
    if (!buf) {
        if (ssl) { SSL_free(ssl); SSL_CTX_free(ctx); }
        close(fd);
        return -1;
    }

    size_t total = 0;
    while (total < MAX_RESP) {
        int n = ssl ? SSL_read(ssl, buf + total, (int)(MAX_RESP - total))
                    : (int)recv(fd, buf + total, MAX_RESP - total, 0);
        if (n <= 0)
            break;
        total += (size_t)n;
    }
    buf[total] = '\0';

    if (ssl) {
        SSL_shutdown(ssl);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
    }
    close(fd);

    char *sep = NULL;
    for (size_t i = 0; i + 3 < total; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            sep = buf + i;
            break;
        }
    }
    if (!sep || strncmp(buf, "HTTP/1.", 7) != 0) {
        free(buf);
        return -1;
    }
    int status = atoi(buf + 9);
    if (status != 200) {
        free(buf);
        return -1;
    }

    size_t hlen = (size_t)(sep - buf);
    const char *body = sep + 4;
    size_t blen = total - (size_t)(body - buf);
    int rc = 0;
    if (ci_contains_chunked(buf, hlen)) {
        rc = decode_chunked(body, blen, stdout);
    } else if (fwrite(body, 1, blen, stdout) != blen) {
        rc = -1;
    }
    free(buf);
    return rc;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <http|https url>\n", argv[0]);
        return 2;
    }
    int is_https = 0;
    char host[256], port[16];
    const char *path = NULL;
    if (parse_url(argv[1], &is_https, host, sizeof(host), port, sizeof(port), &path) != 0) {
        fprintf(stderr, "invalid url\n");
        return 2;
    }

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) {
        fprintf(stderr, "dns failed\n");
        return 1;
    }

    int ok = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        if (fetch_addr(ai, is_https, host, path) == 0) {
            ok = 1;
            break;
        }
    }
    freeaddrinfo(res);
    return ok ? 0 : 1;
}
