// REST API: every request becomes one command of the command layer
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_http.h"
#include "xzg_ir.h"

#define PREFIX "/api/ir/"

static const char *status_of(const char *reason)
{
    static const struct { const char *r, *s; } t[] = {
        {"notFound", "404 Not Found"}, {"noLast", "404 Not Found"}, {"unknownCmd", "404 Not Found"}, {"notLearned", "404 Not Found"},
        {"busy", "409 Conflict"}, {"blocked", "409 Conflict"}, {"nameUsed", "409 Conflict"}, {"noTx", "409 Conflict"}, {"noRx", "409 Conflict"},
        {"tooLong", "413 Payload Too Large"}, {"noSpace", "507 Insufficient Storage"}, {"noStorage", "507 Insufficient Storage"},
        {"noMem", "500 Internal Server Error"}, {"sendFailed", "500 Internal Server Error"},
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (!strcmp(t[i].r, reason)) return t[i].s;
    return "400 Bad Request";
}

static void head(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
}

static esp_err_t fail(httpd_req_t *r, const char *reason) // failed before the command layer
{
    head(r);
    httpd_resp_set_status(r, status_of(reason));
    httpd_resp_sendstr_chunk(r, "{\"event\":\"error\",\"cmd\":\"http\",\"reason\":\"");
    httpd_resp_sendstr_chunk(r, reason);
    httpd_resp_sendstr_chunk(r, "\"}");
    return httpd_resp_sendstr_chunk(r, NULL);
}

static esp_err_t run(httpd_req_t *r, const char *name, const char *js, int len)
{
    ir_reply_t rep;
    const esp_err_t e = xzg_ir_command(name, js, len, &rep);
    if (e || !rep.json)
    {
        xzg_ir_reply_free(&rep);
        return fail(r, e ? "busy" : "noMem");
    }
    head(r);
    if (rep.reason) httpd_resp_set_status(r, status_of(rep.reason));
    const esp_err_t ret = httpd_resp_sendstr(r, rep.json);
    xzg_ir_reply_free(&rep);
    return ret;
}

static esp_err_t export_all(httpd_req_t *r)
{
    char id[12] = "0";
    bool first = true;
    head(r);
    httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=\"ir-presets.json\"");
    esp_err_t e = httpd_resp_sendstr_chunk(r, "{\"presets\":[");
    while (!e)
    {
        ir_reply_t rep;
        if (xzg_ir_command("_next", id, strlen(id), &rep) || !rep.json) return ESP_FAIL; // closes the connection: visibly incomplete
        const bool end = rep.reason != NULL;
        if (!end)
        {
            snprintf(id, sizeof(id), "%d", atoi(rep.json + strlen("{\"id\":")));
            if (!first) e = httpd_resp_sendstr_chunk(r, ",\n");
            if (!e) e = httpd_resp_sendstr_chunk(r, rep.json);
            first = false;
        }
        xzg_ir_reply_free(&rep);
        if (end) break;
    }
    if (!e) e = httpd_resp_sendstr_chunk(r, "]}");
    if (!e) e = httpd_resp_sendstr_chunk(r, NULL);
    return e;
}

static void cmd_of(const httpd_req_t *r, char name[16]) // the last part of the path, without the query
{
    const char *p = r->uri + strlen(PREFIX);
    const size_t n = strcspn(p, "?");
    name[0] = 0;
    if (n >= 16 || p[0] == '_') return;
    memcpy(name, p, n);
    name[n] = 0;
}

static esp_err_t on_get(httpd_req_t *r)
{
    char name[16], q[48], v[12];
    cmd_of(r, name);
    if (!strcmp(name, "status") || !strcmp(name, "presets") || !strcmp(name, "settings") || !strcmp(name, "devices") || !strcmp(name, "ac_models"))
        return run(r, name, NULL, 0);
    if (!strcmp(name, "export")) return export_all(r);
    const bool dev = !strcmp(name, "device");
    if (!dev && strcmp(name, "preset")) return fail(r, "unknownCmd");
    if (httpd_req_get_url_query_str(r, q, sizeof(q))) return fail(r, "notFound");
    if (!dev && !httpd_query_key_value(q, "last", v, sizeof(v)) && !strcmp(v, "1")) return run(r, "get", "{\"last\":true}", 13);
    if (httpd_query_key_value(q, "id", v, sizeof(v)) || !v[0] || strspn(v, "0123456789") != strlen(v)) return fail(r, "notFound");
    return run(r, dev ? name : "get", v, strlen(v));
}

static esp_err_t on_post(httpd_req_t *r)
{
    char name[16];
    cmd_of(r, name);
    if (r->content_len > IR_JSON_MAX) return fail(r, "tooLong");
    char *b = malloc(r->content_len + 1);
    if (!b) return fail(r, "noMem");
    size_t n = 0;
    int slow = 0;
    while (n < r->content_len)
    {
        const int k = httpd_req_recv(r, b + n, r->content_len - n);
        if (k == HTTPD_SOCK_ERR_TIMEOUT && ++slow < 3) continue;
        if (k <= 0) { free(b); return ESP_FAIL; }
        n += k;
    }
    b[n] = 0;
    const esp_err_t e = run(r, name, b, n);
    free(b);
    return e;
}

esp_err_t ir_http_register(httpd_handle_t server, const ir_http_hooks_t *hooks)
{
    static const httpd_uri_t get = {.uri = PREFIX "*", .method = HTTP_GET, .handler = on_get},
                             post = {.uri = PREFIX "*", .method = HTTP_POST, .handler = on_post};
    esp_err_t (*reg)(httpd_handle_t, const httpd_uri_t *) = hooks && hooks->register_uri ? hooks->register_uri : httpd_register_uri_handler;
    const esp_err_t e = reg(server, &get);
    return e ? e : reg(server, &post);
}
