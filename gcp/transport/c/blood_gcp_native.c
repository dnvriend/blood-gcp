#define _POSIX_C_SOURCE 200809L

#include "blood_gcp_native.h"

#include <curl/curl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#else
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

#define BLOOD_GCP_MAX_HEADER_BYTES (256u * 1024u)
#define BLOOD_GCP_ERR_BUF_CAP 256u

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    uint64_t limit;
    int exceeded;
    int oom;
} byte_buf_t;

typedef struct {
    int32_t err_code;
    uint16_t status;
    char err_msg[BLOOD_GCP_ERR_BUF_CAP];
    byte_buf_t headers;
    byte_buf_t body;
} gcp_response_t;

static pthread_once_t g_curl_once = PTHREAD_ONCE_INIT;
static CURLcode g_curl_init = CURLE_OK;

static void init_curl_global(void) {
    g_curl_init = curl_global_init(CURL_GLOBAL_DEFAULT);
}

static void buf_free(byte_buf_t *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static int buf_append(byte_buf_t *b, const uint8_t *src, size_t n) {
    if (n == 0) {
        return 1;
    }
    if (n > SIZE_MAX - b->len || (uint64_t)(b->len + n) > b->limit) {
        b->exceeded = 1;
        return 0;
    }
    size_t need = b->len + n;
    if (need > b->cap) {
        size_t cap = b->cap == 0 ? 1024u : b->cap;
        while (cap < need) {
            if (cap > SIZE_MAX / 2u) {
                cap = need;
                break;
            }
            cap *= 2u;
        }
        if ((uint64_t)cap > b->limit) {
            cap = (size_t)b->limit;
        }
        uint8_t *p = (uint8_t *)realloc(b->data, cap);
        if (!p) {
            b->oom = 1;
            return 0;
        }
        b->data = p;
        b->cap = cap;
    }
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return 1;
}

static int buf_append_u32_le(byte_buf_t *b, uint32_t v) {
    uint8_t le[4] = {
        (uint8_t)(v & 0xFFu),
        (uint8_t)((v >> 8) & 0xFFu),
        (uint8_t)((v >> 16) & 0xFFu),
        (uint8_t)((v >> 24) & 0xFFu)
    };
    return buf_append(b, le, 4u);
}

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

static size_t write_body_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    size_t total = size * nmemb;
    gcp_response_t *r = (gcp_response_t *)userdata;
    if (!buf_append(&r->body, (const uint8_t *)ptr, total)) {
        return 0;
    }
    return total;
}

static size_t write_header_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    size_t total = size * nmemb;
    gcp_response_t *r = (gcp_response_t *)userdata;
    const uint8_t *colon = (const uint8_t *)memchr(ptr, ':', total);
    if (!colon) {
        return total;
    }
    size_t name_len = (size_t)(colon - (const uint8_t *)ptr);
    const uint8_t *val = colon + 1;
    size_t val_len = total - name_len - 1u;
    while (val_len > 0 && (*val == ' ' || *val == '\t')) {
        val++;
        val_len--;
    }
    while (val_len > 0 && (val[val_len - 1u] == '\r' || val[val_len - 1u] == '\n')) {
        val_len--;
    }
    if (!buf_append_u32_le(&r->headers, (uint32_t)name_len) ||
        !buf_append(&r->headers, (const uint8_t *)ptr, name_len) ||
        !buf_append_u32_le(&r->headers, (uint32_t)val_len) ||
        !buf_append(&r->headers, val, val_len)) {
        return 0;
    }
    return total;
}

static int has_nul(const uint8_t *s, size_t n) {
    return n > 0 && memchr(s, 0, n) != NULL;
}

static int has_ctl(const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == 0 || s[i] == '\r' || s[i] == '\n') {
            return 1;
        }
    }
    return 0;
}

static int32_t map_curl_err(CURLcode rc, const gcp_response_t *r) {
    if (r->body.oom || r->headers.oom) {
        return BLOOD_GCP_ERR_OOM;
    }
    if (r->body.exceeded || r->headers.exceeded) {
        return BLOOD_GCP_ERR_TOO_LARGE;
    }
    switch (rc) {
        case CURLE_OPERATION_TIMEDOUT:
            return BLOOD_GCP_ERR_TIMEOUT;
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_RESOLVE_PROXY:
        case CURLE_COULDNT_CONNECT:
            return BLOOD_GCP_ERR_CONNECT;
        case CURLE_SSL_CONNECT_ERROR:
        case CURLE_PEER_FAILED_VERIFICATION:
        case CURLE_SSL_CACERT_BADFILE:
        case CURLE_SSL_CERTPROBLEM:
        case CURLE_SSL_CIPHER:
            return BLOOD_GCP_ERR_TLS;
        default:
            return BLOOD_GCP_ERR_IO;
    }
}

uint64_t blood_gcp_http_send(
    const uint8_t *method,
    size_t method_len,
    const uint8_t *url,
    size_t url_len,
    const uint8_t *headers,
    size_t headers_len,
    const uint8_t *body,
    size_t body_len,
    uint32_t connect_timeout_ms,
    uint32_t total_timeout_ms,
    uint64_t max_response_bytes,
    uint32_t verify_tls) {
    gcp_response_t *r = (gcp_response_t *)calloc(1u, sizeof(gcp_response_t));
    if (!r) {
        return 0u;
    }
    r->headers.limit = BLOOD_GCP_MAX_HEADER_BYTES;
    r->body.limit = max_response_bytes > 0 ? max_response_bytes : (16u * 1024u * 1024u);

    pthread_once(&g_curl_once, init_curl_global);
    if (g_curl_init != CURLE_OK) {
        r->err_code = BLOOD_GCP_ERR_IO;
        snprintf(r->err_msg, sizeof(r->err_msg), "curl_global_init failed");
        return (uint64_t)(uintptr_t)r;
    }
    if (method_len == 0 || url_len == 0 || has_nul(method, method_len) || has_nul(url, url_len)) {
        r->err_code = BLOOD_GCP_ERR_INVALID;
        snprintf(r->err_msg, sizeof(r->err_msg), "invalid method or URL");
        return (uint64_t)(uintptr_t)r;
    }

    char *method_c = (char *)malloc(method_len + 1u);
    char *url_c = (char *)malloc(url_len + 1u);
    if (!method_c || !url_c) {
        free(method_c);
        free(url_c);
        r->err_code = BLOOD_GCP_ERR_OOM;
        return (uint64_t)(uintptr_t)r;
    }
    memcpy(method_c, method, method_len);
    method_c[method_len] = '\0';
    memcpy(url_c, url, url_len);
    url_c[url_len] = '\0';

    struct curl_slist *hdr_list = NULL;
    size_t off = 0;
    while (off + 4u <= headers_len) {
        uint32_t nlen = read_u32_le(headers + off);
        off += 4u;
        if (off + nlen + 4u > headers_len) {
            r->err_code = BLOOD_GCP_ERR_INVALID;
            break;
        }
        const uint8_t *nb = headers + off;
        off += nlen;
        uint32_t vlen = read_u32_le(headers + off);
        off += 4u;
        if (off + vlen > headers_len) {
            r->err_code = BLOOD_GCP_ERR_INVALID;
            break;
        }
        const uint8_t *vb = headers + off;
        off += vlen;
        if (nlen == 0 || has_ctl(nb, nlen) || has_ctl(vb, vlen)) {
            r->err_code = BLOOD_GCP_ERR_INVALID;
            break;
        }
        char *line = (char *)malloc((size_t)nlen + (size_t)vlen + 3u);
        if (!line) {
            r->err_code = BLOOD_GCP_ERR_OOM;
            break;
        }
        memcpy(line, nb, nlen);
        line[nlen] = ':';
        line[nlen + 1u] = ' ';
        memcpy(line + nlen + 2u, vb, vlen);
        line[nlen + vlen + 2u] = '\0';
        hdr_list = curl_slist_append(hdr_list, line);
        free(line);
    }

    if (r->err_code != BLOOD_GCP_OK) {
        curl_slist_free_all(hdr_list);
        free(method_c);
        free(url_c);
        return (uint64_t)(uintptr_t)r;
    }

    CURL *curl = curl_easy_init();
    if (!curl) {
        curl_slist_free_all(hdr_list);
        free(method_c);
        free(url_c);
        r->err_code = BLOOD_GCP_ERR_OOM;
        return (uint64_t)(uintptr_t)r;
    }

    char curl_err[CURL_ERROR_SIZE];
    curl_err[0] = '\0';
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, curl_err);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_URL, url_c);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method_c);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2TLS);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, (long)(connect_timeout_ms > 0 ? connect_timeout_ms : 10000u));
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)(total_timeout_ms > 0 ? total_timeout_ms : 30000u));
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, verify_tls ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, verify_tls ? 2L : 0L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_body_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, r);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, write_header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, r);
    if (hdr_list) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdr_list);
    }
    if (strcmp(method_c, "HEAD") == 0) {
        curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    } else if (body_len > 0) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, (const char *)body);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body_len);
    } else if (strcmp(method_c, "POST") == 0 || strcmp(method_c, "PUT") == 0 || strcmp(method_c, "PATCH") == 0) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)0);
    }

    CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK) {
        r->err_code = map_curl_err(rc, r);
        if (curl_err[0] != '\0') {
            snprintf(r->err_msg, sizeof(r->err_msg), "%s", curl_err);
        } else {
            snprintf(r->err_msg, sizeof(r->err_msg), "%s", curl_easy_strerror(rc));
        }
    } else {
        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        r->status = (uint16_t)http_code;
    }

    curl_easy_cleanup(curl);
    curl_slist_free_all(hdr_list);
    free(method_c);
    free(url_c);
    return (uint64_t)(uintptr_t)r;
}

int32_t blood_gcp_response_err_code(uint64_t handle) {
    return handle ? ((gcp_response_t *)(uintptr_t)handle)->err_code : BLOOD_GCP_ERR_INVALID;
}

uint16_t blood_gcp_response_status(uint64_t handle) {
    return handle ? ((gcp_response_t *)(uintptr_t)handle)->status : 0u;
}

size_t blood_gcp_response_err_msg_len(uint64_t handle) {
    return handle ? strlen(((gcp_response_t *)(uintptr_t)handle)->err_msg) : 0u;
}

size_t blood_gcp_response_copy_err_msg(uint64_t handle, uint8_t *dst, size_t dst_len) {
    if (!handle || !dst) return 0u;
    const char *m = ((gcp_response_t *)(uintptr_t)handle)->err_msg;
    size_t n = strlen(m);
    if (n > dst_len) n = dst_len;
    memcpy(dst, m, n);
    return n;
}

size_t blood_gcp_response_headers_len(uint64_t handle) {
    return handle ? ((gcp_response_t *)(uintptr_t)handle)->headers.len : 0u;
}

size_t blood_gcp_response_copy_headers(uint64_t handle, uint8_t *dst, size_t dst_len) {
    if (!handle || !dst) return 0u;
    byte_buf_t *b = &((gcp_response_t *)(uintptr_t)handle)->headers;
    size_t n = b->len < dst_len ? b->len : dst_len;
    if (n > 0) memcpy(dst, b->data, n);
    return n;
}

size_t blood_gcp_response_body_len(uint64_t handle) {
    return handle ? ((gcp_response_t *)(uintptr_t)handle)->body.len : 0u;
}

size_t blood_gcp_response_copy_body(uint64_t handle, uint8_t *dst, size_t dst_len) {
    if (!handle || !dst) return 0u;
    byte_buf_t *b = &((gcp_response_t *)(uintptr_t)handle)->body;
    size_t n = b->len < dst_len ? b->len : dst_len;
    if (n > 0) memcpy(dst, b->data, n);
    return n;
}

void blood_gcp_response_free(uint64_t handle) {
    if (!handle) return;
    gcp_response_t *r = (gcp_response_t *)(uintptr_t)handle;
    buf_free(&r->headers);
    buf_free(&r->body);
    free(r);
}

#ifdef __APPLE__
static int b64_val(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t pem_to_der(const uint8_t *pem, size_t pem_len, uint8_t **out_der) {
    const char *begin = "-----BEGIN ";
    const char *end = "-----END ";
    size_t i = 0;
    while (i + 11u < pem_len && memcmp(pem + i, begin, 11u) != 0) i++;
    while (i < pem_len && pem[i] != '\n') i++;
    if (i >= pem_len) return 0u;
    i++;
    uint8_t *buf = (uint8_t *)malloc(pem_len);
    if (!buf) return 0u;
    size_t out_n = 0;
    uint32_t acc = 0;
    int bits = 0;
    while (i < pem_len) {
        if (i + 9u <= pem_len && memcmp(pem + i, end, 9u) == 0) break;
        int v = b64_val(pem[i]);
        if (v >= 0) {
            acc = (acc << 6) | (uint32_t)v;
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                buf[out_n++] = (uint8_t)((acc >> bits) & 0xFFu);
            }
        }
        i++;
    }
    *out_der = buf;
    return out_n;
}

static int asn1_read_tl(const uint8_t *p, size_t n, size_t *off, uint8_t *tag, size_t *len) {
    if (*off + 2u > n) return 0;
    *tag = p[(*off)++];
    uint8_t l0 = p[(*off)++];
    if ((l0 & 0x80u) == 0) {
        *len = l0;
        return (*off + *len <= n);
    }
    size_t nb = (size_t)(l0 & 0x7Fu);
    if (nb == 0 || nb > 4u || *off + nb > n) return 0;
    size_t val = 0;
    for (size_t k = 0; k < nb; k++) {
        val = (val << 8) | p[(*off)++];
    }
    *len = val;
    return (*off + *len <= n);
}

static void unwrap_pkcs8_rsa(const uint8_t *der, size_t der_len, const uint8_t **pkcs1, size_t *pkcs1_len) {
    *pkcs1 = der;
    *pkcs1_len = der_len;
    size_t off = 0, len = 0;
    uint8_t tag = 0;
    if (!asn1_read_tl(der, der_len, &off, &tag, &len) || tag != 0x30u) return;
    if (!asn1_read_tl(der, der_len, &off, &tag, &len) || tag != 0x02u) return;
    off += len;
    if (!asn1_read_tl(der, der_len, &off, &tag, &len) || tag != 0x30u) return;
    off += len;
    if (!asn1_read_tl(der, der_len, &off, &tag, &len) || tag != 0x04u) return;
    *pkcs1 = der + off;
    *pkcs1_len = len;
}

int32_t blood_gcp_rs256_sign(
    const uint8_t *pem,
    size_t pem_len,
    const uint8_t *msg,
    size_t msg_len,
    uint8_t *out_sig,
    size_t out_cap,
    size_t *out_len) {
    if (!pem || !msg || !out_sig || !out_len) return BLOOD_GCP_ERR_INVALID;
    *out_len = 0u;
    uint8_t *der = NULL;
    size_t der_len = pem_to_der(pem, pem_len, &der);
    if (!der || der_len == 0) {
        free(der);
        return BLOOD_GCP_ERR_CRYPTO;
    }
    const uint8_t *pkcs1 = NULL;
    size_t pkcs1_len = 0;
    unwrap_pkcs8_rsa(der, der_len, &pkcs1, &pkcs1_len);

    CFDataRef key_data = CFDataCreate(kCFAllocatorDefault, pkcs1, (CFIndex)pkcs1_len);
    const void *keys[2] = { kSecAttrKeyType, kSecAttrKeyClass };
    const void *vals[2] = { kSecAttrKeyTypeRSA, kSecAttrKeyClassPrivate };
    CFDictionaryRef attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFErrorRef err = NULL;
    SecKeyRef key = SecKeyCreateWithData(key_data, attrs, &err);
    CFRelease(attrs);
    CFRelease(key_data);
    free(der);
    if (!key) {
        if (err) CFRelease(err);
        return BLOOD_GCP_ERR_CRYPTO;
    }
    CFDataRef msg_data = CFDataCreate(kCFAllocatorDefault, msg, (CFIndex)msg_len);
    CFDataRef sig = SecKeyCreateSignature(key, kSecKeyAlgorithmRSASignatureMessagePKCS1v15SHA256, msg_data, &err);
    CFRelease(msg_data);
    CFRelease(key);
    if (!sig) {
        if (err) CFRelease(err);
        return BLOOD_GCP_ERR_CRYPTO;
    }
    CFIndex sig_len = CFDataGetLength(sig);
    if (sig_len <= 0 || (size_t)sig_len > out_cap) {
        CFRelease(sig);
        return BLOOD_GCP_ERR_TOO_LARGE;
    }
    memcpy(out_sig, CFDataGetBytePtr(sig), (size_t)sig_len);
    *out_len = (size_t)sig_len;
    CFRelease(sig);
    return BLOOD_GCP_OK;
}
#else
int32_t blood_gcp_rs256_sign(
    const uint8_t *pem,
    size_t pem_len,
    const uint8_t *msg,
    size_t msg_len,
    uint8_t *out_sig,
    size_t out_cap,
    size_t *out_len) {
    if (!pem || !msg || !out_sig || !out_len) return BLOOD_GCP_ERR_INVALID;
    *out_len = 0u;
    BIO *bio = BIO_new_mem_buf(pem, (int)pem_len);
    if (!bio) return BLOOD_GCP_ERR_OOM;
    EVP_PKEY *pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
    BIO_free(bio);
    if (!pkey) return BLOOD_GCP_ERR_CRYPTO;
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx) {
        EVP_PKEY_free(pkey);
        return BLOOD_GCP_ERR_OOM;
    }
    size_t sig_len = out_cap;
    int ok = EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL, pkey) == 1
          && EVP_DigestSign(ctx, out_sig, &sig_len, msg, msg_len) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    if (!ok) return BLOOD_GCP_ERR_CRYPTO;
    *out_len = sig_len;
    return BLOOD_GCP_OK;
}
#endif
