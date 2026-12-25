#pragma once
#include <stddef.h>
#include "esp_err.h"
// Just enough of esp_http_server to run api/ir_http.c, implemented in test_ir.c
typedef void *httpd_handle_t;
typedef enum { HTTP_GET, HTTP_POST } httpd_method_t;
typedef struct { const char *uri; size_t content_len; } httpd_req_t;
typedef struct { const char *uri; httpd_method_t method; esp_err_t (*handler)(httpd_req_t *); void *user_ctx; } httpd_uri_t;
#define HTTPD_SOCK_ERR_TIMEOUT -3
esp_err_t httpd_register_uri_handler(httpd_handle_t s, const httpd_uri_t *u);
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t);
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *k, const char *v);
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s);
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s);
esp_err_t httpd_resp_sendstr_chunk(httpd_req_t *r, const char *s);
int httpd_req_recv(httpd_req_t *r, char *b, size_t n);
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *b, size_t n);
esp_err_t httpd_query_key_value(const char *q, const char *k, char *v, size_t n);
