#ifndef BLOOD_GCP_NATIVE_H
#define BLOOD_GCP_NATIVE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOOD_GCP_OK 0
#define BLOOD_GCP_ERR_INVALID -1
#define BLOOD_GCP_ERR_TIMEOUT -2
#define BLOOD_GCP_ERR_CONNECT -3
#define BLOOD_GCP_ERR_TLS -4
#define BLOOD_GCP_ERR_TOO_LARGE -5
#define BLOOD_GCP_ERR_IO -6
#define BLOOD_GCP_ERR_OOM -7
#define BLOOD_GCP_ERR_CRYPTO -8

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
    uint32_t verify_tls);

int32_t blood_gcp_response_err_code(uint64_t handle);
uint16_t blood_gcp_response_status(uint64_t handle);
size_t blood_gcp_response_err_msg_len(uint64_t handle);
size_t blood_gcp_response_copy_err_msg(uint64_t handle, uint8_t *dst, size_t dst_len);
size_t blood_gcp_response_headers_len(uint64_t handle);
size_t blood_gcp_response_copy_headers(uint64_t handle, uint8_t *dst, size_t dst_len);
size_t blood_gcp_response_body_len(uint64_t handle);
size_t blood_gcp_response_copy_body(uint64_t handle, uint8_t *dst, size_t dst_len);
void blood_gcp_response_free(uint64_t handle);

int32_t blood_gcp_rs256_sign(
    const uint8_t *pem,
    size_t pem_len,
    const uint8_t *msg,
    size_t msg_len,
    uint8_t *out_sig,
    size_t out_cap,
    size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
