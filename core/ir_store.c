// Presets on a filesystem: <root>/<id>.json (code format + id, name) and index.json (next id, configs to clear).
// Every file is replaced atomically (.tmp, fsync, rename). Plain POSIX, no IDF calls.
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_log.h"
#include "ir_int.h"

static const char *TAG = "ir_store";
#define RESERVE 32768 // free space left to others
#define PATH_MAX_ 96
#define FILE_MAX (IR_TIMINGS_MAX * 8 + 512)

static char s_root[64];
static ir_preset_t *s_p;
static int s_n, s_max, s_next;
static uint32_t s_max_bytes;
static size_t (*s_free)(void);
static uint16_t *s_clear;
static int s_nclear;
static unsigned s_disc;

uint32_t ir_store_cost(uint32_t size) { return !size ? 0 : size <= 512 ? 512 : (size + 4095) / 4096 * 4096; }

static char *read_file(const char *path, size_t head, size_t *len)
{
    struct stat st;
    if (stat(path, &st) || st.st_size <= 0 || st.st_size > FILE_MAX) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *b = malloc(head + st.st_size + 1);
    if (b)
    {
        *len = fread(b + head, 1, st.st_size, f);
        b[head + *len] = 0;
    }
    fclose(f);
    return b;
}

static const char *write_file(const char *path, const char *data, size_t len)
{
    char tmp[PATH_MAX_ + 4];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    errno = 0;
    FILE *f = fopen(tmp, "wb");
    if (!f) return errno == ENOSPC ? "noSpace" : "noStorage";
    bool ok = fwrite(data, 1, len, f) == len && !fflush(f) && !fsync(fileno(f));
    int e = errno;
    if (fclose(f)) { if (ok) e = errno; ok = false; }
    if (ok && rename(tmp, path)) { e = errno; ok = false; }
    if (ok) return NULL;
    unlink(tmp);
    ESP_LOGE(TAG, "write %s: errno %d", path, e);
    return e == ENOSPC ? "noSpace" : "noStorage";
}

static void path_of(int id, char out[PATH_MAX_]) { snprintf(out, PATH_MAX_, "%s/%d.json", s_root, id); }

static const char *index_save(void)
{
    char path[PATH_MAX_];
    ir_out_t o = {0};
    if (!s_root[0]) return "noStorage";
    mkdir(s_root, 0775);
    ir_out_fmt(&o, "{\"next\":%d,\"disc\":%u,\"clear\":[", s_next, s_disc);
    for (int i = 0; i < s_nclear; i++) ir_out_fmt(&o, i ? ",%u" : "%u", s_clear[i]);
    ir_out_raw(&o, "]}");
    snprintf(path, sizeof(path), "%s/index.json", s_root);
    const char *e = o.fail ? "noMem" : write_file(path, o.p, o.n);
    ir_out_free(&o);
    return e;
}

static bool clear_add(int id)
{
    uint16_t *c = realloc(s_clear, (s_nclear + 1) * sizeof(*c));
    if (!c) return false;
    s_clear = c;
    s_clear[s_nclear++] = id;
    return true;
}

static bool index_load(void)
{
    char path[PATH_MAX_];
    size_t len;
    int next, used = 0;
    unsigned disc;
    snprintf(path, sizeof(path), "%s/index.json", s_root);
    char *b = read_file(path, 0, &len);
    if (!b) return false;
    const bool ok = sscanf(b, "{\"next\":%d,\"disc\":%u,\"clear\":[%n", &next, &disc, &used) == 2 && used && next > 0 && next <= 65536 && b[len - 1] == '}';
    if (ok)
    {
        s_next = next;
        s_disc = disc & (IR_DISC_HA | IR_DISC_HOMED | IR_DISC_CLEAN);
        for (char *p = b + used, *e; *p && *p != ']'; p = *e == ',' ? e + 1 : e)
        {
            const long id = strtol(p, &e, 10);
            if (e == p) break;
            if (id > 0 && id < 65536) clear_add(id);
        }
    }
    free(b);
    return ok;
}

static ir_preset_t *insert(int id, const char *name) // keeps the ids ascending
{
    char *nm = strdup(name);
    ir_preset_t *p = nm ? realloc(s_p, (s_n + 1) * sizeof(*p)) : NULL;
    if (!p) { free(nm); return NULL; }
    s_p = p;
    int i = s_n++;
    for (; i > 0 && s_p[i - 1].id > id; i--) s_p[i] = s_p[i - 1];
    s_p[i] = (ir_preset_t){.id = id, .name = nm};
    return &s_p[i];
}

static void record(ir_preset_t *p, const ir_code_t *c, uint32_t size)
{
    ir_proto_t d; // a raw code of a known protocol is also found by its content
    p->n = c->n;
    p->modulation = c->modulation;
    p->times = c->times ? c->times : 1;
    p->size = size;
    p->proto = c->proto ? c->proto->id : 0;
    p->address = c->proto ? c->proto->address : 0;
    p->command = c->proto ? c->proto->command : 0;
    p->hash = c->proto ? ir_proto_hash(c->proto) : ir_proto_decode(c->timings, c->n, &d) ? ir_proto_hash(&d) : ir_frame_hash(c->timings, c->n);
}

static const char *read_preset(int id, ir_req_t *q, uint32_t *size)
{
    char path[PATH_MAX_];
    size_t len;
    path_of(id, path);
    char *b = read_file(path, 0, &len);
    memset(q, 0, sizeof(*q));
    if (!b) return "noStorage";
    const char *e = ir_json_req(b, len, q);
    if (!e) e = ir_code_check(&q->code);
    if (!ir_name_clean(q->name) && (!e || !strcmp(e, "noProtocols"))) e = "badName";
    free(b);
    *size = len;
    return e;
}

void ir_store_close(void)
{
    for (int i = 0; i < s_n; i++) free(s_p[i].name);
    free(s_p);
    free(s_clear);
    s_p = NULL;
    s_clear = NULL;
    s_n = s_nclear = 0;
    s_disc = 0;
    s_next = 1;
    s_root[0] = 0;
}

void ir_store_open(const char *root, int max, uint32_t max_bytes, size_t (*fs_free)(void))
{
    ir_store_close();
    s_max = max;
    s_max_bytes = max_bytes;
    s_free = fs_free;
    if (!root || !root[0] || strlen(root) >= sizeof(s_root)) return;
    strcpy(s_root, root);
    DIR *d = opendir(s_root);
    if (!d) return; // never used, or no filesystem: ir_store_ready()
    const bool idx = index_load();
    bool devs = false;
    struct dirent *e;
    while ((e = readdir(d)))
    {
        int id = 0, end = 0;
        char path[PATH_MAX_];
        const size_t l = strlen(e->d_name);
        if (l > 4 && l < 24 && !strcmp(e->d_name + l - 4, ".tmp")) // power cut during a save
        {
            snprintf(path, sizeof(path), "%s/%.24s", s_root, e->d_name);
            unlink(path);
            continue;
        }
        if (sscanf(e->d_name, "d%5d.json%n", &id, &end) == 1 && end == (int)l && id > 0 && id < 65536) // read by ir_dev_open()
        {
            if (id >= s_next) s_next = id + 1;
            devs = true;
            continue;
        }
        if (sscanf(e->d_name, "%5d.json%n", &id, &end) != 1 || end != (int)l || id < 1 || id > 65535) continue;
        if (id >= s_next) s_next = id + 1; // also of a damaged file: ids are never used again
        bool gone = false;
        for (int i = 0; i < s_nclear; i++) gone |= s_clear[i] == id;
        if (gone) // power cut between the two steps of a delete
        {
            path_of(id, path);
            unlink(path);
            continue;
        }
        ir_req_t q;
        uint32_t size = 0;
        const char *err = read_preset(id, &q, &size);
        ir_preset_t *p = NULL;
        const bool off = err && !strcmp(err, "noProtocols");
        if (off) err = NULL;
        if (!err && ir_store_name(q.name)) err = "nameUsed";
        if (!err && !(p = insert(id, q.name))) err = "noMem";
        if (p && off) { p->times = 1; p->size = size; p->proto = IR_PROTO_OFF; }
        else if (p) record(p, &q.code, size);
        else ESP_LOGW(TAG, "%s skipped: %s", e->d_name, err);
        ir_req_free(&q);
    }
    closedir(d);
    if (!idx && (s_n || devs))
    {
        ESP_LOGW(TAG, "index rebuilt, %d presets", s_n);
        s_disc = IR_DISC_HA | IR_DISC_HOMED; // unknown: assume announced
        index_save();
    }
}

bool ir_store_ready(void)
{
    if (!s_root[0]) return false;
    DIR *d = opendir(s_root);
    if (!d) // not created yet: is the filesystem there?
    {
        char up[sizeof(s_root)];
        strcpy(up, s_root);
        char *s = strrchr(up, '/');
        if (!s || s == up) return false;
        *s = 0;
        d = opendir(up);
    }
    if (d) closedir(d);
    return d != NULL;
}

int ir_store_count(void) { return s_n; }
ir_preset_t *ir_store_at(int i) { return i >= 0 && i < s_n ? &s_p[i] : NULL; }
ir_preset_t *ir_store_id(int id)
{
    for (int i = 0; i < s_n; i++)
        if (s_p[i].id == id) return &s_p[i];
    return NULL;
}
ir_preset_t *ir_store_name(const char *name)
{
    for (int i = 0; i < s_n; i++)
        if (!strcmp(s_p[i].name, name)) return &s_p[i];
    return NULL;
}
uint32_t ir_store_bytes(void)
{
    uint32_t b = ir_dev_bytes();
    for (int i = 0; i < s_n; i++) b += ir_store_cost(s_p[i].size);
    return b;
}
int ir_store_next_id(void) { return s_next; }
bool ir_store_room(uint32_t size, uint32_t was)
{
    return ir_store_bytes() - ir_store_cost(was) + ir_store_cost(size) <= s_max_bytes && (!s_free || s_free() >= RESERVE + ir_store_cost(size));
}
const char *ir_store_new_id(void)
{
    if (s_next > 65535) return "noSpace";
    s_next++; // on flash before the file: the id is used up even if the power goes now
    return index_save();
}

static void file_path(const char *file, char out[PATH_MAX_]) { snprintf(out, PATH_MAX_, "%s/%s", s_root, file); }
char *ir_store_read(const char *file, size_t head, size_t *len)
{
    char path[PATH_MAX_];
    file_path(file, path);
    return s_root[0] ? read_file(path, head, len) : NULL;
}
const char *ir_store_write(const char *file, const char *data, size_t len)
{
    char path[PATH_MAX_];
    file_path(file, path);
    return s_root[0] ? write_file(path, data, len) : "noStorage";
}
void ir_store_unlink(const char *file)
{
    char path[PATH_MAX_];
    file_path(file, path);
    unlink(path);
}

const char *ir_store_load(int id, ir_code_t *c)
{
    ir_req_t q;
    uint32_t size;
    if (!ir_store_id(id)) return "notFound";
    const char *e = read_preset(id, &q, &size);
    if (e)
    {
        ir_req_free(&q);
        return !strcmp(e, "noMem") || !strcmp(e, "noProtocols") ? e : "noStorage";
    }
    ir_code_free(c);
    *c = q.code; // moves the memory
    return NULL;
}

const char *ir_store_put(int *id, const char *name, const ir_code_t *c)
{
    const bool create = !*id;
    ir_preset_t *p = create ? NULL : ir_store_id(*id), *same = ir_store_name(name);
    if (!create && !p) return "notFound";
    if (same && same != p) return "nameUsed";
    const char *e = ir_code_check(c);
    if (e) return e;
    if (!ir_store_ready()) return "noStorage";
    if (create && (s_n >= s_max || s_next > 65535)) return "noSpace";
    const int nid = create ? s_next : *id;
    char path[PATH_MAX_];
    path_of(nid, path);
    ir_out_t o = {0};
    ir_out_fmt(&o, "{\"id\":%d,\"name\":", nid);
    ir_out_str(&o, name);
    ir_out_raw(&o, ",");
    ir_out_code(&o, c, false);
    ir_out_raw(&o, "}");
    if (o.fail) e = "noMem";
    if (!e && p)
    {
        size_t len = 0;
        char *old = read_file(path, 0, &len);
        const bool equal = old && len == o.n && !memcmp(old, o.p, len);
        free(old);
        if (equal) { ir_out_free(&o); return NULL; }
    }
    if (!e && !ir_store_room(o.n, p ? p->size : 0)) e = "noSpace";
    char *nm = e || create ? NULL : strdup(name);
    if (!e && !create && !nm) e = "noMem";
    if (!e && create)
    {
        e = ir_store_new_id();
        if (!e && !(p = insert(nid, name))) e = "noMem";
        if (!e && (e = write_file(path, o.p, o.n)))
        {
            free(p->name);
            memmove(p, p + 1, (&s_p[--s_n] - p) * sizeof(*p));
        }
    }
    else if (!e) e = write_file(path, o.p, o.n);
    if (!e)
    {
        if (nm) { free(p->name); p->name = nm; nm = NULL; }
        record(p, c, o.n);
        *id = nid;
    }
    free(nm);
    ir_out_free(&o);
    return e;
}

const char *ir_store_remove(int id)
{
    ir_preset_t *p = ir_store_id(id);
    char path[PATH_MAX_];
    if (!p) return "notFound";
    // The list entry makes the delete final; it stays until the HA config was cleared (or, not announced, until the file is gone)
    if (!clear_add(id)) return "noMem";
    const char *e = index_save();
    if (e) { s_nclear--; return e; }
    path_of(id, path);
    unlink(path);
    free(p->name);
    memmove(p, p + 1, (&s_p[--s_n] - p) * sizeof(*p));
    if (!(s_disc & IR_DISC_HA)) ir_store_cleared(id);
    return NULL;
}

int ir_store_clear_id(void) { return s_nclear ? s_clear[0] : 0; }
void ir_store_cleared(int id)
{
    int n = 0;
    for (int i = 0; i < s_nclear; i++)
        if (s_clear[i] != id) s_clear[n++] = s_clear[i];
    if (n == s_nclear) return;
    s_nclear = n;
    index_save();
}
unsigned ir_store_disc(void) { return s_disc; }
void ir_store_set_disc(unsigned bits)
{
    if (bits == s_disc) return;
    s_disc = bits;
    if (ir_store_ready()) index_save();
}
