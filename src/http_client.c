#include <tools/http_client.h>

#include <tools/compat.h>
#include <tools/time.h>

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#ifdef NETPROBE_ENABLE_OPENSSL
#include <openssl/err.h>
#include <openssl/ssl.h>
#endif

static int lt_http_client_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u || src == NULL) {
        return -EINVAL;
    }
    if (strlen(src) >= dst_size) {
        return -ENOSPC;
    }
    strcpy(dst, src);
    return 0;
}

int lt_http_client_parse_url(const char *url, lt_http_url_t *out)
{
    const char *scheme_end;
    const char *host_start;
    const char *path_start;
    char hostport[320];

    if (url == NULL || out == NULL) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    scheme_end = strstr(url, "://");
    if (scheme_end == NULL || scheme_end == url) {
        return -EINVAL;
    }
    if ((size_t)(scheme_end - url) >= sizeof(out->scheme)) {
        return -ENOSPC;
    }
    memcpy(out->scheme, url, (size_t)(scheme_end - url));
    out->scheme[scheme_end - url] = '\0';
    if (strcasecmp(out->scheme, "http") != 0 && strcasecmp(out->scheme, "https") != 0) {
        return -EAFNOSUPPORT;
    }
    out->port = strcasecmp(out->scheme, "https") == 0 ? 443u : 80u;
    host_start = scheme_end + 3;
    path_start = strchr(host_start, '/');
    if (path_start == NULL) {
        path_start = url + strlen(url);
    }
    if ((size_t)(path_start - host_start) >= sizeof(hostport) || path_start == host_start) {
        return -EINVAL;
    }
    memcpy(hostport, host_start, (size_t)(path_start - host_start));
    hostport[path_start - host_start] = '\0';
    if (hostport[0] == '[') {
        char *end = strchr(hostport, ']');
        if (end == NULL) {
            return -EINVAL;
        }
        *end = '\0';
        if (lt_http_client_copy(out->host, sizeof(out->host), hostport + 1) != 0) {
            return -ENOSPC;
        }
        if (end[1] == ':') {
            char *tail = NULL;
            unsigned long port = strtoul(end + 2, &tail, 10);
            if (tail == end + 2 || *tail != '\0' || port == 0u || port > 65535u) {
                return -EINVAL;
            }
            out->port = (uint16_t)port;
        } else if (end[1] != '\0') {
            return -EINVAL;
        }
    } else {
        char *colon = strrchr(hostport, ':');
        if (colon != NULL && strchr(hostport, ':') == colon) {
            char *tail = NULL;
            unsigned long port;
            *colon = '\0';
            port = strtoul(colon + 1, &tail, 10);
            if (tail == colon + 1 || *tail != '\0' || port == 0u || port > 65535u) {
                return -EINVAL;
            }
            out->port = (uint16_t)port;
        }
        if (lt_http_client_copy(out->host, sizeof(out->host), hostport) != 0) {
            return -ENOSPC;
        }
    }
    if (*path_start == '\0') {
        strcpy(out->path, "/");
    } else if (lt_http_client_copy(out->path, sizeof(out->path), path_start) != 0) {
        return -ENOSPC;
    }
    return out->host[0] == '\0' ? -EINVAL : 0;
}

static int lt_http_client_wait(int fd, short events, int64_t deadline_ms)
{
    struct pollfd pfd;
    int64_t now = lt_time_monotonic_ms();
    int timeout;
    int rc;

    if (now >= deadline_ms) {
        return -ETIMEDOUT;
    }
    timeout = (int)(deadline_ms - now);
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    rc = poll(&pfd, 1u, timeout);
    if (rc == 0) {
        return -ETIMEDOUT;
    }
    if (rc < 0) {
        return -errno;
    }
    return 0;
}

static int lt_http_client_connect(const lt_http_url_t *url, uint32_t timeout_ms,
                                  lt_http_client_result_t *out, int *out_fd)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *it;
    char service[16];
    int64_t start = lt_time_monotonic_ms();
    int rc;

    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    (void)snprintf(service, sizeof(service), "%u", (unsigned)url->port);
    rc = getaddrinfo(url->host, service, &hints, &res);
    out->dns_ms = lt_time_monotonic_ms() - start;
    if (rc != 0) {
        out->error_code = EADDRNOTAVAIL;
        return -EADDRNOTAVAIL;
    }
    for (it = res; it != NULL; it = it->ai_next) {
        int fd = lt_socket_nonblock(it->ai_family, SOCK_STREAM, it->ai_protocol);
        int err = 0;
        socklen_t err_len = sizeof(err);
        int64_t conn_start;

        if (fd < 0) {
            continue;
        }
        conn_start = lt_time_monotonic_ms();
        if (connect(fd, it->ai_addr, it->ai_addrlen) != 0 && errno != EINPROGRESS) {
            out->error_code = errno;
            close(fd);
            continue;
        }
        rc = lt_http_client_wait(fd, POLLOUT, start + (int64_t)(timeout_ms == 0u ? 5000u : timeout_ms));
        if (rc != 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
            out->error_code = rc != 0 ? -rc : (err == 0 ? errno : err);
            close(fd);
            continue;
        }
        out->connect_ms = lt_time_monotonic_ms() - conn_start;
        *out_fd = fd;
        freeaddrinfo(res);
        return 0;
    }
    freeaddrinfo(res);
    return out->error_code == 0 ? -ECONNREFUSED : -out->error_code;
}

static int lt_http_client_send_all(int fd, const char *data, size_t len, int64_t deadline_ms)
{
    size_t off = 0u;

    while (off < len) {
        ssize_t n = send(fd, data + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                int rc = lt_http_client_wait(fd, POLLOUT, deadline_ms);
                if (rc != 0) {
                    return rc;
                }
                continue;
            }
            return -errno;
        }
        off += (size_t)n;
    }
    return 0;
}

static int lt_http_client_parse_status(const char *data, size_t len)
{
    int status = 0;

    if (len < 12u || sscanf(data, "HTTP/%*s %d", &status) != 1) {
        return 0;
    }
    return status;
}

static const char *lt_http_client_body_start(const char *data, size_t len, size_t *out_offset)
{
    size_t i;

    for (i = 0u; i + 3u < len; i++) {
        if (data[i] == '\r' && data[i + 1u] == '\n' && data[i + 2u] == '\r' && data[i + 3u] == '\n') {
            if (out_offset != NULL) {
                *out_offset = i + 4u;
            }
            return data + i + 4u;
        }
    }
    return NULL;
}

#ifdef NETPROBE_ENABLE_OPENSSL
static int lt_http_client_https_request(const char *method, const char *url,
                                        const lt_http_url_t *parsed,
                                        const void *body, size_t body_len,
                                        const char *content_type,
                                        uint32_t timeout_ms, size_t body_limit,
                                        lt_buf_t *out_body,
                                        lt_http_client_result_t *out)
{
    SSL_CTX *ctx = NULL;
    SSL *ssl = NULL;
    BIO *bio = NULL;
    char bio_name[320];
    char request[2048];
    size_t request_len;
    size_t request_off = 0u;
    size_t body_off = 0u;
    size_t total = 0u;
    size_t total_body = 0u;
    size_t max_read = body_limit == 0u ? 4096u : body_limit;
    int64_t start;
    int rc = -EIO;
    bool saw_first = false;
    bool saw_header = false;

    if (snprintf(bio_name, sizeof(bio_name), "%s:%u", parsed->host, (unsigned)parsed->port) >=
        (int)sizeof(bio_name)) {
        out->error_code = ENOSPC;
        return -ENOSPC;
    }
    if (content_type != NULL && body_len > 0u) {
        if (snprintf(request, sizeof(request),
                     "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: libtools/0.1\r\nConnection: close\r\nContent-Type: %s\r\nContent-Length: %zu\r\n\r\n",
                     method, parsed->path, parsed->host, content_type, body_len) >= (int)sizeof(request)) {
            out->error_code = ENOSPC;
            return -ENOSPC;
        }
    } else if (body_len > 0u) {
        if (snprintf(request, sizeof(request),
                     "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: libtools/0.1\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n",
                     method, parsed->path, parsed->host, body_len) >= (int)sizeof(request)) {
            out->error_code = ENOSPC;
            return -ENOSPC;
        }
    } else {
        if (snprintf(request, sizeof(request),
                     "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: libtools/0.1\r\nConnection: close\r\n\r\n",
                     method, parsed->path, parsed->host) >= (int)sizeof(request)) {
            out->error_code = ENOSPC;
            return -ENOSPC;
        }
    }
    request_len = strlen(request);
    if (out_body != NULL) {
        lt_buf_clear(out_body);
    }
    (void)timeout_ms;

    ctx = SSL_CTX_new(TLS_client_method());
    if (ctx == NULL) {
        out->error_code = EIO;
        return -EIO;
    }
    SSL_CTX_set_default_verify_paths(ctx);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    bio = BIO_new_ssl_connect(ctx);
    if (bio == NULL) {
        SSL_CTX_free(ctx);
        out->error_code = EIO;
        return -EIO;
    }
    BIO_get_ssl(bio, &ssl);
    if (ssl == NULL) {
        BIO_free_all(bio);
        SSL_CTX_free(ctx);
        out->error_code = EIO;
        return -EIO;
    }
    SSL_set_mode(ssl, SSL_MODE_AUTO_RETRY);
    (void)SSL_set_tlsext_host_name(ssl, parsed->host);
    (void)SSL_set1_host(ssl, parsed->host);
    BIO_set_conn_hostname(bio, bio_name);

    start = lt_time_monotonic_ms();
    if (BIO_do_connect(bio) <= 0) {
        out->error_code = ETIMEDOUT;
        rc = -ETIMEDOUT;
        goto done;
    }
    if (BIO_do_handshake(bio) <= 0) {
        out->error_code = EPROTO;
        rc = -EPROTO;
        goto done;
    }
    out->connect_ms = lt_time_monotonic_ms() - start;
    while (request_off < request_len) {
        int n = BIO_write(bio, request + request_off, (int)(request_len - request_off));
        if (n <= 0) {
            if (BIO_should_retry(bio)) {
                continue;
            }
            out->error_code = EPIPE;
            rc = -EPIPE;
            goto done;
        }
        request_off += (size_t)n;
    }
    while (body_off < body_len) {
        int n = BIO_write(bio, (const char *)body + body_off, (int)(body_len - body_off));
        if (n <= 0) {
            if (BIO_should_retry(bio)) {
                continue;
            }
            out->error_code = EPIPE;
            rc = -EPIPE;
            goto done;
        }
        body_off += (size_t)n;
    }
    for (;;) {
        char chunk[2048];
        int n = BIO_read(bio, chunk, sizeof(chunk));
        if (n <= 0) {
            if (BIO_should_retry(bio)) {
                continue;
            }
            break;
        }
        if (!saw_first) {
            saw_first = true;
            out->first_byte_ms = lt_time_monotonic_ms() - start;
            out->status = lt_http_client_parse_status(chunk, (size_t)n);
        }
        total += (size_t)n;
        if (out_body != NULL) {
            if (!saw_header) {
                size_t off = 0u;
                const char *bstart = lt_http_client_body_start(chunk, (size_t)n, &off);
                if (bstart != NULL) {
                    saw_header = true;
                    if (off < (size_t)n) {
                        size_t remain = (size_t)n - off;
                        if (lt_buf_append(out_body, bstart, remain) != 0) {
                            out->error_code = ENOMEM;
                            rc = -ENOMEM;
                            goto done;
                        }
                        total_body += remain;
                    }
                } else {
                    if (lt_buf_append(out_body, chunk, (size_t)n) != 0) {
                        out->error_code = ENOMEM;
                        rc = -ENOMEM;
                        goto done;
                    }
                    if (lt_http_client_body_start(lt_buf_data(out_body), lt_buf_size(out_body), &off) != NULL) {
                        (void)lt_buf_consume(out_body, off);
                        total_body = lt_buf_size(out_body);
                        saw_header = true;
                    }
                }
            } else {
                if (lt_buf_append(out_body, chunk, (size_t)n) != 0) {
                    out->error_code = ENOMEM;
                    rc = -ENOMEM;
                    goto done;
                }
                total_body += (size_t)n;
            }
            if (body_limit != 0u && total_body > body_limit) {
                out->error_code = EMSGSIZE;
                rc = -EMSGSIZE;
                goto done;
            }
        }
        if (total >= max_read) {
            break;
        }
    }
    out->bytes_read = total;
    out->total_ms = lt_time_monotonic_ms() - start;
    out->error_code = 0;
    (void)snprintf(out->final_url, sizeof(out->final_url), "%s", url);
    if (out_body != NULL) {
        (void)snprintf(out->summary, sizeof(out->summary), "HTTPS %d, %zu body bytes",
                       out->status, lt_buf_size(out_body));
    } else {
        (void)snprintf(out->summary, sizeof(out->summary), "HTTPS %d, %llu bytes",
                       out->status, (unsigned long long)out->bytes_read);
    }
    rc = 0;

done:
    BIO_free_all(bio);
    SSL_CTX_free(ctx);
    ERR_clear_error();
    return rc;
}
#endif

int lt_http_client_request(const char *method, const char *url, uint32_t timeout_ms,
                           size_t body_limit, lt_http_client_result_t *out)
{
    return lt_http_client_request_with_body(method, url, NULL, 0u, NULL,
                                            timeout_ms, body_limit, NULL, out);
}

int lt_http_client_request_with_body(const char *method, const char *url,
                                     const void *body, size_t body_len,
                                     const char *content_type,
                                     uint32_t timeout_ms, size_t body_limit,
                                     lt_buf_t *out_body,
                                     lt_http_client_result_t *out)
{
    lt_http_url_t parsed;
    char request[2048];
    int fd = -1;
    int64_t start;
    int64_t deadline;
    bool saw_first = false;
    bool saw_header = false;
    size_t total = 0u;
    size_t total_body = 0u;
    size_t max_read;
    int rc;

    if (method == NULL || url == NULL || out == NULL || (body == NULL && body_len > 0u)) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->available = true;
    rc = lt_http_client_parse_url(url, &parsed);
    if (rc != 0) {
        out->error_code = -rc;
        return rc;
    }
    if (strcasecmp(parsed.scheme, "https") == 0) {
#ifdef NETPROBE_ENABLE_OPENSSL
        return lt_http_client_https_request(method, url, &parsed, body, body_len,
                                            content_type, timeout_ms, body_limit,
                                            out_body, out);
#else
        out->available = false;
        out->error_code = ENOTSUP;
        (void)snprintf(out->summary, sizeof(out->summary), "https unavailable without OpenSSL build");
        return -ENOTSUP;
#endif
    }
    start = lt_time_monotonic_ms();
    deadline = start + (int64_t)(timeout_ms == 0u ? 5000u : timeout_ms);
    rc = lt_http_client_connect(&parsed, timeout_ms, out, &fd);
    if (rc != 0) {
        out->total_ms = lt_time_monotonic_ms() - start;
        return rc;
    }

    if (content_type != NULL && body_len > 0u) {
        rc = snprintf(request, sizeof(request),
                      "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: libtools/0.1\r\nConnection: close\r\nContent-Type: %s\r\nContent-Length: %zu\r\n\r\n",
                      method, parsed.path, parsed.host, content_type, body_len);
    } else if (body_len > 0u) {
        rc = snprintf(request, sizeof(request),
                      "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: libtools/0.1\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n",
                      method, parsed.path, parsed.host, body_len);
    } else {
        rc = snprintf(request, sizeof(request),
                      "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: libtools/0.1\r\nConnection: close\r\n\r\n",
                      method, parsed.path, parsed.host);
    }
    if (rc >= (int)sizeof(request)) {
        close(fd);
        out->error_code = ENOSPC;
        return -ENOSPC;
    }
    rc = lt_http_client_send_all(fd, request, strlen(request), deadline);
    if (rc != 0) {
        out->error_code = -rc;
        close(fd);
        return rc;
    }
    if (body_len > 0u) {
        rc = lt_http_client_send_all(fd, (const char *)body, body_len, deadline);
        if (rc != 0) {
            out->error_code = -rc;
            close(fd);
            return rc;
        }
    }

    if (out_body != NULL) {
        lt_buf_clear(out_body);
    }
    max_read = body_limit == 0u ? 4096u : body_limit;
    for (;;) {
        char chunk[2048];
        ssize_t n;

        rc = lt_http_client_wait(fd, POLLIN, deadline);
        if (rc != 0) {
            if (saw_first) {
                break;
            }
            out->error_code = -rc;
            close(fd);
            return rc;
        }
        n = recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            /* Connection: close servers (and macOS/BSD TCP) may deliver a
             * RST after the final bytes when they close immediately. If we
             * already saw the status line, treat it as a graceful EOF so
             * short Connection: close responses are not reported as errors. */
            if (saw_first && (errno == ECONNRESET || errno == ECONNABORTED)) {
                break;
            }
            out->error_code = errno;
            close(fd);
            return -errno;
        }
        if (n == 0) {
            break;
        }
        if (!saw_first) {
            saw_first = true;
            out->first_byte_ms = lt_time_monotonic_ms() - start;
            out->status = lt_http_client_parse_status(chunk, (size_t)n);
        }
        total += (size_t)n;

        if (out_body != NULL) {
            if (!saw_header) {
                size_t body_off = 0u;
                const char *body_start = lt_http_client_body_start(chunk, (size_t)n, &body_off);
                if (body_start != NULL) {
                    saw_header = true;
                    if (body_off < (size_t)n) {
                        size_t remain = (size_t)n - body_off;
                        if (lt_buf_append(out_body, body_start, remain) != 0) {
                            close(fd);
                            return -ENOMEM;
                        }
                        total_body += remain;
                    }
                } else {
                    /* header not complete in this chunk, stash and keep reading */
                    if (lt_buf_append(out_body, chunk, (size_t)n) != 0) {
                        close(fd);
                        return -ENOMEM;
                    }
                    if (lt_http_client_body_start(lt_buf_data(out_body), lt_buf_size(out_body), &body_off) != NULL) {
                        (void)lt_buf_consume(out_body, body_off);
                        total_body = lt_buf_size(out_body);
                        saw_header = true;
                    }
                }
            } else {
                if (lt_buf_append(out_body, chunk, (size_t)n) != 0) {
                    close(fd);
                    return -ENOMEM;
                }
                total_body += (size_t)n;
            }
            if (body_limit != 0u && total_body > body_limit) {
                close(fd);
                out->error_code = EMSGSIZE;
                return -EMSGSIZE;
            }
        }

        if (total >= max_read) {
            break;
        }
    }
    out->bytes_read = total;
    out->total_ms = lt_time_monotonic_ms() - start;
    out->error_code = 0;
    (void)snprintf(out->final_url, sizeof(out->final_url), "%s", url);
    if (out_body != NULL) {
        (void)snprintf(out->summary, sizeof(out->summary), "HTTP %d, %zu body bytes",
                       out->status, lt_buf_size(out_body));
    } else {
        (void)snprintf(out->summary, sizeof(out->summary), "HTTP %d, %llu bytes",
                       out->status, (unsigned long long)out->bytes_read);
    }
    close(fd);
    return 0;
}

int lt_http_client_post(const char *url, const void *body, size_t body_len,
                        const char *content_type, uint32_t timeout_ms,
                        lt_buf_t *out_body, lt_http_client_result_t *out_result)
{
    lt_http_client_result_t local;
    int rc;

    if (out_result == NULL) {
        out_result = &local;
    }
    rc = lt_http_client_request_with_body("POST", url, body, body_len, content_type,
                                          timeout_ms, 64u * 1024u, out_body, out_result);
    if (rc != 0) {
        return rc;
    }
    return out_result->status >= 200 && out_result->status < 400 ? 0 : -EIO;
}

int lt_http_client_fetch(const char *url, uint32_t timeout_ms, size_t body_limit,
                         lt_buf_t *out_body, lt_http_client_result_t *out_result)
{
    lt_http_url_t parsed;
    lt_http_client_result_t local_result;
    char request[2048];
    int fd = -1;
    int64_t start;
    int64_t deadline;
    size_t header_body_offset = 0u;
    size_t total_body = 0u;
    bool saw_header = false;
    int rc;

    if (url == NULL || out_body == NULL) {
        return -EINVAL;
    }
    if (out_result == NULL) {
        out_result = &local_result;
    }
    memset(out_result, 0, sizeof(*out_result));
    out_result->available = true;
    rc = lt_http_client_parse_url(url, &parsed);
    if (rc != 0) {
        out_result->error_code = -rc;
        return rc;
    }
    if (strcasecmp(parsed.scheme, "https") == 0) {
        out_result->available = false;
        out_result->error_code = ENOTSUP;
        (void)snprintf(out_result->summary, sizeof(out_result->summary),
                       "body fetch supports plain HTTP in zero-dependency build");
        return -ENOTSUP;
    }
    start = lt_time_monotonic_ms();
    deadline = start + (int64_t)(timeout_ms == 0u ? 5000u : timeout_ms);
    rc = lt_http_client_connect(&parsed, timeout_ms, out_result, &fd);
    if (rc != 0) {
        out_result->total_ms = lt_time_monotonic_ms() - start;
        return rc;
    }
    if (snprintf(request, sizeof(request),
                 "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: libtools-adfilter/0.1\r\nConnection: close\r\n\r\n",
                 parsed.path, parsed.host) >= (int)sizeof(request)) {
        close(fd);
        return -ENOSPC;
    }
    rc = lt_http_client_send_all(fd, request, strlen(request), deadline);
    if (rc != 0) {
        out_result->error_code = -rc;
        close(fd);
        return rc;
    }
    lt_buf_clear(out_body);
    for (;;) {
        char chunk[2048];
        ssize_t n;

        rc = lt_http_client_wait(fd, POLLIN, deadline);
        if (rc != 0) {
            if (saw_header) {
                break;
            }
            out_result->error_code = -rc;
            close(fd);
            return rc;
        }
        n = recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            out_result->error_code = errno;
            close(fd);
            return -errno;
        }
        if (n == 0) {
            break;
        }
        out_result->bytes_read += (uint64_t)n;
        if (!saw_header) {
            size_t body_off = 0u;
            const char *body = lt_http_client_body_start(chunk, (size_t)n, &body_off);
            out_result->first_byte_ms = lt_time_monotonic_ms() - start;
            out_result->status = lt_http_client_parse_status(chunk, (size_t)n);
            if (body == NULL) {
                if (lt_buf_append(out_body, chunk, (size_t)n) != 0) {
                    close(fd);
                    return -ENOMEM;
                }
                if (lt_http_client_body_start(lt_buf_data(out_body), lt_buf_size(out_body), &header_body_offset) != NULL) {
                    (void)lt_buf_consume(out_body, header_body_offset);
                    total_body = lt_buf_size(out_body);
                    saw_header = true;
                }
                continue;
            }
            saw_header = true;
            if (body_off < (size_t)n) {
                size_t body_len = (size_t)n - body_off;
                if (lt_buf_append(out_body, body, body_len) != 0) {
                    close(fd);
                    return -ENOMEM;
                }
                total_body += body_len;
            }
        } else {
            if (lt_buf_append(out_body, chunk, (size_t)n) != 0) {
                close(fd);
                return -ENOMEM;
            }
            total_body += (size_t)n;
        }
        if (body_limit != 0u && total_body > body_limit) {
            close(fd);
            out_result->error_code = EMSGSIZE;
            return -EMSGSIZE;
        }
    }
    close(fd);
    if (!saw_header) {
        return -EINVAL;
    }
    out_result->total_ms = lt_time_monotonic_ms() - start;
    out_result->error_code = 0;
    (void)snprintf(out_result->final_url, sizeof(out_result->final_url), "%s", url);
    (void)snprintf(out_result->summary, sizeof(out_result->summary), "HTTP %d, %zu body bytes",
                   out_result->status, lt_buf_size(out_body));
    return out_result->status >= 200 && out_result->status < 400 ? 0 : -EIO;
}
