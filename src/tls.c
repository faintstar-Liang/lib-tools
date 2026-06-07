#include <tools/tls.h>

#include <tools/time.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifdef NETPROBE_ENABLE_OPENSSL
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

int lt_tls_probe(const char *host, uint16_t port, const char *sni,
                 const char *alpn, uint32_t timeout_ms, lt_tls_result_t *out)
{
    if (out == NULL) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    if (host == NULL || host[0] == '\0' || port == 0u) {
        return -EINVAL;
    }
#ifndef NETPROBE_ENABLE_OPENSSL
    (void)host;
    (void)port;
    (void)sni;
    (void)alpn;
    (void)timeout_ms;
    out->available = false;
    out->error_code = ENOTSUP;
    return -ENOTSUP;
#else
    {
        SSL_CTX *ctx = NULL;
        SSL *ssl = NULL;
        BIO *bio = NULL;
        X509 *cert = NULL;
        int64_t start;
        int rc = -EIO;
        char bio_name[320];

        out->available = true;
        if (snprintf(bio_name, sizeof(bio_name), "%s:%u", host, (unsigned)port) >= (int)sizeof(bio_name)) {
            out->error_code = ENOSPC;
            return -ENOSPC;
        }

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
        if (sni != NULL && sni[0] != '\0') {
            (void)SSL_set_tlsext_host_name(ssl, sni);
            (void)SSL_set1_host(ssl, sni);
        } else {
            (void)SSL_set_tlsext_host_name(ssl, host);
            (void)SSL_set1_host(ssl, host);
        }
        if (alpn != NULL && alpn[0] != '\0') {
            unsigned char wire[256];
            size_t off = 0u;
            const char *p = alpn;

            while (*p != '\0' && off + 2u < sizeof(wire)) {
                const char *comma = strchr(p, ',');
                size_t len = comma == NULL ? strlen(p) : (size_t)(comma - p);
                if (len > 0u && len <= 255u && off + 1u + len <= sizeof(wire)) {
                    wire[off++] = (unsigned char)len;
                    memcpy(wire + off, p, len);
                    off += len;
                }
                if (comma == NULL) {
                    break;
                }
                p = comma + 1;
            }
            if (off > 0u) {
                (void)SSL_set_alpn_protos(ssl, wire, (unsigned)off);
            }
        }
        BIO_set_conn_hostname(bio, bio_name);
        (void)timeout_ms;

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
        out->handshake_ms = lt_time_monotonic_ms() - start;
        out->verified = SSL_get_verify_result(ssl) == X509_V_OK;
        (void)snprintf(out->protocol, sizeof(out->protocol), "%s", SSL_get_version(ssl));
        (void)snprintf(out->cipher, sizeof(out->cipher), "%s", SSL_get_cipher(ssl));
        {
            const unsigned char *selected = NULL;
            unsigned int selected_len = 0u;
            SSL_get0_alpn_selected(ssl, &selected, &selected_len);
            if (selected != NULL && selected_len > 0u) {
                size_t copy_len = selected_len >= sizeof(out->alpn) ? sizeof(out->alpn) - 1u : selected_len;
                memcpy(out->alpn, selected, copy_len);
                out->alpn[copy_len] = '\0';
            }
        }
        cert = SSL_get_peer_certificate(ssl);
        if (cert != NULL) {
            X509_NAME_oneline(X509_get_subject_name(cert), out->subject, (int)sizeof(out->subject));
            X509_NAME_oneline(X509_get_issuer_name(cert), out->issuer, (int)sizeof(out->issuer));
            {
                BIO *mem = BIO_new(BIO_s_mem());
                if (mem != NULL) {
                    int n;
                    (void)ASN1_TIME_print(mem, X509_get0_notBefore(cert));
                    n = BIO_read(mem, out->not_before, (int)sizeof(out->not_before) - 1);
                    if (n > 0) {
                        out->not_before[n] = '\0';
                    }
                    BIO_free(mem);
                }
                mem = BIO_new(BIO_s_mem());
                if (mem != NULL) {
                    int n;
                    (void)ASN1_TIME_print(mem, X509_get0_notAfter(cert));
                    n = BIO_read(mem, out->not_after, (int)sizeof(out->not_after) - 1);
                    if (n > 0) {
                        out->not_after[n] = '\0';
                    }
                    BIO_free(mem);
                }
            }
            X509_free(cert);
        }
        out->error_code = 0;
        rc = 0;

    done:
        BIO_free_all(bio);
        SSL_CTX_free(ctx);
        ERR_clear_error();
        return rc;
    }
#endif
}
