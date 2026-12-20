#include "arkm/kernel.h"
#include "arkm/docker.h"

/* =========================================================================
 * Small freestanding string/number helpers
 * ========================================================================= */

uint32_t dk_strlen(const char *s) {
    uint32_t n = 0U;
    if (!s) return 0U;
    while (s[n]) n++;
    return n;
}

int dk_streq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return *a == *b;
}

int dk_streq_n(const char *a, const char *b, uint32_t n) {
    if (!a || !b) return 0;
    for (uint32_t i = 0U; i < n; ++i) {
        if (a[i] != b[i]) return 0;
        if (a[i] == '\0') return 1;
    }
    return 1;
}

const char *strchr_dk(const char *s, char c) {
    if (!s) return NULL;
    while (*s) {
        if (*s == c) return s;
        s++;
    }
    return c == '\0' ? s : NULL;
}

int dk_starts_with(const char *s, const char *prefix) {
    if (!s || !prefix) return 0;
    while (*prefix) {
        if (*s != *prefix) return 0;
        s++; prefix++;
    }
    return 1;
}

static char dk_lower_char(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
    return c;
}

int dk_ieq_n(const char *a, const char *b, uint32_t n) {
    if (!a || !b) return 0;
    for (uint32_t i = 0U; i < n; ++i) {
        if (dk_lower_char(a[i]) != dk_lower_char(b[i])) return 0;
        if (a[i] == '\0') return 1;
    }
    return 1;
}

int dk_ieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (dk_lower_char(*a) != dk_lower_char(*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

int dk_strlcpy(char *dst, const char *src, uint32_t cap) {
    if (!dst || cap == 0U) return -1;
    uint32_t i = 0U;
    if (src) {
        while (src[i] && i + 1U < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
    return src && src[i] != '\0' ? -1 : 0;
}

int dk_strlcat(char *dst, const char *src, uint32_t cap) {
    if (!dst || !src || cap == 0U) return -1;
    uint32_t n = dk_strlen(dst);
    if (n + 1U >= cap) return -1;
    return dk_strlcpy(dst + n, src, cap - n);
}

void dk_seterr(char *err, uint32_t errsz, const char *msg) {
    if (!err || errsz == 0U) return;
    if (!msg) msg = "unknown error";
    uint32_t i = 0U;
    while (msg[i] && i + 1U < errsz) {
        err[i] = msg[i];
        i++;
    }
    err[i] = '\0';
}

int dk_parse_u32(const char *s, uint32_t *out) {
    if (!s || !out) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s < '0' || *s > '9') return 0;
    uint32_t v = 0U;
    while (*s >= '0' && *s <= '9') {
        uint32_t d = (uint32_t)(*s - '0');
        if (v > (UINT32_MAX - d) / 10U) return 0;
        v = v * 10U + d;
        s++;
    }
    if (*s != '\0' && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') return 0;
    *out = v;
    return 1;
}

const char *dk_skip_ws(const char *p) {
    if (!p) return p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

/* =========================================================================
 * PMM-backed byte buffers
 * ========================================================================= */

int docker_buf_init(docker_buf_t *b, uint32_t pages) {
    if (!b) return -1;
    b->base = NULL;
    b->pages = 0U;
    b->len = 0U;
    b->cap = 0U;
    b->oom = 0;
    if (pages == 0U) return 0;
    uint8_t *mem = (uint8_t *)pmm_alloc_contiguous_pages(pages);
    if (!mem) return -1;
    memset(mem, 0, (size_t)pages * PAGE_SIZE);
    b->base = mem;
    b->pages = pages;
    b->cap = pages * (uint32_t)PAGE_SIZE;
    return 0;
}

void docker_buf_free(docker_buf_t *b) {
    if (!b) return;
    if (b->base && b->pages) pmm_free_contiguous_pages(b->base, b->pages);
    b->base = NULL;
    b->pages = 0U;
    b->len = 0U;
    b->cap = 0U;
    b->oom = 0;
}

int docker_buf_append(docker_buf_t *b, const void *src, uint32_t len) {
    if (!b || (!src && len)) return -1;
    if (len == 0U) return 0;
    if (b->len > b->cap || len > b->cap - b->len) {
        b->oom = 1;
        return -1;
    }
    memcpy(b->base + b->len, src, len);
    b->len += len;
    return 0;
}

int docker_buf_append_zero(docker_buf_t *b, uint32_t len) {
    if (!b) return -1;
    if (len == 0U) return 0;
    if (b->len > b->cap || len > b->cap - b->len) {
        b->oom = 1;
        return -1;
    }
    memset(b->base + b->len, 0, len);
    b->len += len;
    return 0;
}

int docker_buf_append_str(docker_buf_t *b, const char *s) {
    if (!s) return 0;
    return docker_buf_append(b, s, dk_strlen(s));
}

int docker_buf_append_u32(docker_buf_t *b, uint32_t v) {
    char tmp[12];
    int i = 0;
    if (v == 0U) {
        tmp[i++] = '0';
    } else {
        char rev[12];
        int r = 0;
        while (v > 0U && r < 10) {
            rev[r++] = (char)('0' + (v % 10U));
            v /= 10U;
        }
        while (r > 0) tmp[i++] = rev[--r];
    }
    return docker_buf_append(b, tmp, (uint32_t)i);
}

int docker_buf_append_json_string(docker_buf_t *b, const char *s) {
    if (!b) return -1;
    if (docker_buf_append(b, "\"", 1U) != 0) return -1;
    if (s) {
        for (const char *p = s; *p; ++p) {
            unsigned char c = (unsigned char)*p;
            if (c == '"' || c == '\\') {
                char esc[2] = { '\\', (char)c };
                if (docker_buf_append(b, esc, 2U) != 0) return -1;
            } else if (c == '\n') {
                if (docker_buf_append(b, "\\n", 2U) != 0) return -1;
            } else if (c == '\r') {
                if (docker_buf_append(b, "\\r", 2U) != 0) return -1;
            } else if (c == '\t') {
                if (docker_buf_append(b, "\\t", 2U) != 0) return -1;
            } else if (c < 0x20U) {
                char esc[2] = { ' ', ' ' };
                if (docker_buf_append(b, esc, 1U) != 0) return -1;
            } else {
                if (docker_buf_append(b, &c, 1U) != 0) return -1;
            }
        }
    }
    return docker_buf_append(b, "\"", 1U);
}

/* =========================================================================
 * SHA-256 (FIPS 180-4)
 * ========================================================================= */

static const uint32_t dk_sha256_k[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static uint32_t dk_rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32U - n));
}

static void dk_sha256_block(uint32_t h[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (uint32_t i = 0U; i < 16U; ++i) {
        w[i] = ((uint32_t)block[i * 4U] << 24) |
               ((uint32_t)block[i * 4U + 1U] << 16) |
               ((uint32_t)block[i * 4U + 2U] << 8) |
               (uint32_t)block[i * 4U + 3U];
    }
    for (uint32_t i = 16U; i < 64U; ++i) {
        uint32_t s0 = dk_rotr32(w[i - 15U], 7U) ^ dk_rotr32(w[i - 15U], 18U) ^ (w[i - 15U] >> 3);
        uint32_t s1 = dk_rotr32(w[i - 2U], 17U) ^ dk_rotr32(w[i - 2U], 19U) ^ (w[i - 2U] >> 10);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (uint32_t i = 0U; i < 64U; ++i) {
        uint32_t S1 = dk_rotr32(e, 6U) ^ dk_rotr32(e, 11U) ^ dk_rotr32(e, 25U);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t temp1 = hh + S1 + ch + dk_sha256_k[i] + w[i];
        uint32_t S0 = dk_rotr32(a, 2U) ^ dk_rotr32(a, 13U) ^ dk_rotr32(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        hh = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void docker_sha256(const void *data, uint32_t len, uint8_t out[32]) {
    uint32_t h[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    const uint8_t *p = (const uint8_t *)data;
    uint32_t remaining = len;
    while (remaining >= 64U) {
        dk_sha256_block(h, p);
        p += 64U;
        remaining -= 64U;
    }
    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    if (remaining) memcpy(tail, p, remaining);
    tail[remaining] = 0x80U;
    uint32_t total_blocks = (remaining + 1U + 8U <= 64U) ? 1U : 2U;
    uint64_t bits = (uint64_t)len * 8ULL;
    uint32_t off = total_blocks * 64U - 8U;
    for (uint32_t i = 0U; i < 8U; ++i)
        tail[off + i] = (uint8_t)(bits >> (56U - i * 8U));
    for (uint32_t i = 0U; i < total_blocks; ++i)
        dk_sha256_block(h, tail + i * 64U);
    for (uint32_t i = 0U; i < 8U; ++i) {
        out[i * 4U] = (uint8_t)(h[i] >> 24);
        out[i * 4U + 1U] = (uint8_t)(h[i] >> 16);
        out[i * 4U + 2U] = (uint8_t)(h[i] >> 8);
        out[i * 4U + 3U] = (uint8_t)h[i];
    }
}

void docker_sha256_hex(const void *data, uint32_t len, char out[65]) {
    static const char hex[] = "0123456789abcdef";
    uint8_t digest[32];
    docker_sha256(data, len, digest);
    for (uint32_t i = 0U; i < 32U; ++i) {
        out[i * 2U] = hex[digest[i] >> 4];
        out[i * 2U + 1U] = hex[digest[i] & 0x0FU];
    }
    out[64] = '\0';
}

/* =========================================================================
 * Tar reader / writer (ustar, pax x/g, GNU long name)
 * ========================================================================= */

static int dk_hex_or_octal_checksum(const uint8_t *field, uint32_t *out) {
    uint32_t v = 0U;
    int digits = 0;
    for (uint32_t i = 0U; i < 8U; ++i) {
        uint8_t c = field[i];
        if (c == ' ' || c == '\0') break;
        if (c < '0' || c > '7') return 0;
        v = (v << 3) | (uint32_t)(c - '0');
        digits++;
    }
    if (!digits) return 0;
    *out = v;
    return 1;
}

static int dk_tar_header_ok(const uint8_t *h) {
    uint32_t stored = 0U;
    if (!dk_hex_or_octal_checksum(h + 148, &stored)) return 0;
    uint32_t usum = 0U;
    int32_t ssum = 0;
    for (uint32_t i = 0U; i < 512U; ++i) {
        uint8_t c = (i >= 148U && i < 156U) ? (uint8_t)' ' : h[i];
        usum += c;
        ssum += (int32_t)(int8_t)c;
    }
    return stored == usum || (int32_t)stored == ssum;
}

static int dk_tar_parse_num(const uint8_t *f, uint32_t width, uint32_t *out) {
    if (width == 0U || !out) return 0;
    if (f[0] & 0x80U) {
        /* GNU base-256 (positive values only). */
        uint64_t v = 0ULL;
        for (uint32_t i = 1U; i < width; ++i) v = (v << 8) | f[i];
        if (v > UINT32_MAX) return 0;
        *out = (uint32_t)v;
        return 1;
    }
    uint32_t v = 0U;
    int seen = 0;
    for (uint32_t i = 0U; i < width; ++i) {
        uint8_t c = f[i];
        if (c == ' ' || c == '\0') {
            if (seen) break;
            continue;
        }
        if (c < '0' || c > '7') return 0;
        seen = 1;
        v = (v << 3) | (uint32_t)(c - '0');
    }
    *out = v;
    return 1;
}

static int dk_tar_norm_name(const char *in, char *out, uint32_t cap) {
    if (!in || !out || cap < 2U) return -1;
    const char *p = in;
    uint32_t o = 0U;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *q = p;
        while (*q && *q != '/') q++;
        uint32_t n = (uint32_t)(q - p);
        if (n == 1U && p[0] == '.') {
            /* skip */
        } else if (n == 2U && p[0] == '.' && p[1] == '.') {
            return -1;
        } else {
            if (o && o + 1U < cap) out[o++] = '/';
            if (o + n + 1U > cap) return -1;
            memcpy(out + o, p, n);
            o += n;
        }
        p = q;
    }
    out[o] = '\0';
    return 0;
}

static void dk_tar_trim_field(const uint8_t *src, uint32_t width, char *dst, uint32_t cap) {
    if (!dst || cap == 0U) return;
    uint32_t n = 0U;
    while (n < width && n + 1U < cap && src[n] != '\0') {
        dst[n] = (char)src[n];
        n++;
    }
    dst[n] = '\0';
}

static void dk_pax_parse(const uint8_t *data, uint32_t size, char *path, uint32_t path_cap,
                         uint32_t *out_size, int *has_size) {
    uint32_t pos = 0U;
    while (pos + 4U <= size) {
        uint32_t rec_len = 0U;
        uint32_t p = pos;
        int digits = 0;
        while (p < size && data[p] >= '0' && data[p] <= '9' && digits < 8) {
            rec_len = rec_len * 10U + (uint32_t)(data[p] - '0');
            p++;
            digits++;
        }
        if (!digits || p >= size || data[p] != ' ' || rec_len < 5U || pos + rec_len > size)
            break;
        uint32_t rec_start = p + 1U;
        uint32_t rec_end = pos + rec_len;
        if (rec_end > rec_start && data[rec_end - 1U] == '\n') rec_end--;
        uint32_t eq = rec_start;
        while (eq < rec_end && data[eq] != '=') eq++;
        if (eq < rec_end) {
            uint32_t key_len = eq - rec_start;
            uint32_t val_start = eq + 1U;
            uint32_t val_len = rec_end - val_start;
            if (key_len == 4U && data[rec_start] == 'p' && data[rec_start + 1U] == 'a' &&
                data[rec_start + 2U] == 't' && data[rec_start + 3U] == 'h' &&
                path && path_cap > 1U) {
                uint32_t n = val_len < path_cap - 1U ? val_len : path_cap - 1U;
                memcpy(path, data + val_start, n);
                path[n] = '\0';
            } else if (key_len == 4U && data[rec_start] == 's' &&
                       data[rec_start + 1U] == 'i' && data[rec_start + 2U] == 'z' &&
                       data[rec_start + 3U] == 'e') {
                uint32_t v = 0U;
                int ok = val_len > 0U;
                for (uint32_t i = 0U; i < val_len && ok; ++i) {
                    if (data[val_start + i] < '0' || data[val_start + i] > '9') ok = 0;
                    else v = v * 10U + (uint32_t)(data[val_start + i] - '0');
                }
                if (ok) {
                    *out_size = v;
                    *has_size = 1;
                }
            }
        }
        pos += rec_len;
    }
}

void dk_tar_iter_init(docker_tar_iter_t *it, const uint8_t *tar, uint32_t len) {
    if (!it) return;
    memset(it, 0, sizeof(*it));
    it->data = tar;
    it->len = len;
    it->cursor = 0U;
}

int dk_tar_iter_next(docker_tar_iter_t *it, docker_tar_entry_t *out) {
    if (!it || !out) return -1;
    if (it->done || !it->data) return 0;
    for (uint32_t guard = 0U; guard < 1024U; ++guard) {
        if (it->cursor + 512U > it->len) {
            it->done = 1;
            return 0;
        }
        const uint8_t *h = it->data + it->cursor;
        int all_zero = 1;
        for (uint32_t i = 0U; i < 512U; ++i) {
            if (h[i] != 0U) { all_zero = 0; break; }
        }
        if (all_zero) {
            it->done = 1;
            return 0;
        }
        if (!dk_tar_header_ok(h)) return -1;
        uint32_t size = 0U;
        if (!dk_tar_parse_num(h + 124, 12U, &size)) return -1;
        if (it->has_pending_size) {
            size = it->pending_size;
            it->has_pending_size = 0;
        }
        uint64_t data_off64 = (uint64_t)it->cursor + 512ULL;
        if (data_off64 + size > (uint64_t)it->len) return -1;
        uint32_t data_off = (uint32_t)data_off64;
        uint32_t data_blocks = (size + 511U) / 512U;
        uint64_t next64 = data_off64 + (uint64_t)data_blocks * 512ULL;
        if (next64 > (uint64_t)it->len) return -1;
        it->cursor = (uint32_t)next64;

        char raw_name[256];
        char name_part[101];
        char prefix_part[156];
        dk_tar_trim_field(h, 100U, name_part, sizeof(name_part));
        dk_tar_trim_field(h + 345, 155U, prefix_part, sizeof(prefix_part));
        raw_name[0] = '\0';
        if (prefix_part[0]) {
            dk_strlcpy(raw_name, prefix_part, sizeof(raw_name));
            dk_strlcat(raw_name, "/", sizeof(raw_name));
            dk_strlcat(raw_name, name_part, sizeof(raw_name));
        } else {
            dk_strlcpy(raw_name, name_part, sizeof(raw_name));
        }
        if (it->pending_name[0]) {
            dk_strlcpy(raw_name, it->pending_name, sizeof(raw_name));
            it->pending_name[0] = '\0';
        }
        char typeflag = (char)h[156];
        if (typeflag == '\0') typeflag = '0';
        const uint8_t *payload = it->data + data_off;

        if (typeflag == 'x' || typeflag == 'g') {
            if (typeflag == 'x') {
                dk_pax_parse(payload, size, it->pending_name, sizeof(it->pending_name),
                             &it->pending_size, &it->has_pending_size);
            }
            continue;
        }
        if (typeflag == 'L') {
            uint32_t n = size < sizeof(it->pending_name) - 1U ? size : (uint32_t)sizeof(it->pending_name) - 1U;
            memcpy(it->pending_name, payload, n);
            while (n > 0U && it->pending_name[n - 1U] == '\0') n--;
            it->pending_name[n] = '\0';
            continue;
        }
        if (typeflag == 'K') {
            continue; /* GNU long link target: not needed for regular files. */
        }

        memset(out, 0, sizeof(*out));
        char normalized[128];
        if (dk_tar_norm_name(raw_name, normalized, sizeof(normalized)) != 0)
            normalized[0] = '\0';
        dk_strlcpy(out->name, normalized, sizeof(out->name));
        out->typeflag = typeflag;
        out->data = payload;
        out->size = size;
        return 1;
    }
    return -1;
}

int dk_tar_find(const uint8_t *tar, uint32_t len, const char *name,
                const uint8_t **out_data, uint32_t *out_size) {
    if (!tar || !name || !out_data || !out_size) return 0;
    char want[128];
    if (dk_tar_norm_name(name, want, sizeof(want)) != 0) return 0;
    docker_tar_iter_t it;
    dk_tar_iter_init(&it, tar, len);
    docker_tar_entry_t e;
    int rc;
    while ((rc = dk_tar_iter_next(&it, &e)) == 1) {
        if (e.typeflag == '5') continue;
        if (dk_streq(e.name, want)) {
            *out_data = e.data;
            *out_size = e.size;
            return 1;
        }
    }
    return 0;
}

static void dk_tar_octal_field(uint8_t *dst, uint32_t value, uint32_t width) {
    /* width includes the trailing NUL, digits are zero padded. */
    if (width == 0U) return;
    dst[width - 1U] = '\0';
    for (uint32_t i = 0U; i + 1U < width; ++i) dst[i] = '0';
    uint32_t pos = width - 1U;
    uint32_t v = value;
    while (pos > 0U) {
        pos--;
        dst[pos] = (uint8_t)('0' + (v & 7U));
        v >>= 3;
        if (v == 0U) break;
    }
}

int dk_tar_build_entry(docker_buf_t *out, const char *name, const uint8_t *data,
                       uint32_t size, char typeflag, uint32_t mode) {
    if (!out || !name) return -1;
    char norm[128];
    if (dk_tar_norm_name(name, norm, sizeof(norm)) != 0 || norm[0] == '\0') return -1;
    uint32_t name_len = dk_strlen(norm);
    if (name_len >= 100U) return -1;
    uint8_t hdr[512];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, norm, name_len);
    dk_tar_octal_field(hdr + 100, mode ? mode : 0644U, 8U);
    dk_tar_octal_field(hdr + 108, 0U, 8U);
    dk_tar_octal_field(hdr + 116, 0U, 8U);
    dk_tar_octal_field(hdr + 124, typeflag == '5' ? 0U : size, 12U);
    dk_tar_octal_field(hdr + 136, 0U, 12U); /* mtime */
    for (uint32_t i = 0U; i < 8U; ++i) hdr[148U + i] = (uint8_t)' ';
    hdr[156] = (uint8_t)typeflag;
    memcpy(hdr + 257, "ustar", 6U);
    memcpy(hdr + 263, "00", 2U);
    memcpy(hdr + 265, "root", 4U);
    memcpy(hdr + 297, "root", 4U);
    dk_tar_octal_field(hdr + 329, 0U, 8U);
    dk_tar_octal_field(hdr + 337, 0U, 8U);
    uint32_t sum = 0U;
    for (uint32_t i = 0U; i < 512U; ++i) sum += hdr[i];
    dk_tar_octal_field(hdr + 148, sum, 7U);
    hdr[154] = ' ';
    hdr[155] = '\0';
    if (docker_buf_append(out, hdr, 512U) != 0) return -1;
    uint32_t payload = typeflag == '5' ? 0U : size;
    if (payload) {
        if (docker_buf_append(out, data, payload) != 0) return -1;
        uint32_t pad = (512U - (payload % 512U)) % 512U;
        if (pad && docker_buf_append_zero(out, pad) != 0) return -1;
    }
    return 0;
}

int dk_tar_finish(docker_buf_t *out) {
    return docker_buf_append_zero(out, 1024U);
}

/* =========================================================================
 * Root filesystem in RAM
 * ========================================================================= */

int dk_path_norm(const char *in, char *out, uint32_t cap) {
    return dk_tar_norm_name(in, out, cap);
}

static int dk_path_parent(const char *path, char *out, uint32_t cap) {
    uint32_t len = dk_strlen(path);
    if (len == 0U) return -1;
    int slash = -1;
    for (uint32_t i = 0U; i < len; ++i)
        if (path[i] == '/') slash = (int)i;
    if (slash < 0) {
        out[0] = '\0';
        return 0;
    }
    uint32_t n = (uint32_t)slash;
    if (n + 1U > cap) return -1;
    memcpy(out, path, n);
    out[n] = '\0';
    return 0;
}

static const char *dk_path_basename(const char *path) {
    const char *base = path;
    for (const char *p = path; *p; ++p)
        if (*p == '/') base = p + 1;
    return base;
}

docker_rootfs_entry_t *dk_rootfs_find(docker_rootfs_entry_t *entries, uint32_t max,
                                      const char *path) {
    if (!entries || !path) return NULL;
    char norm[DOCKER_PATH_MAX];
    if (dk_path_norm(path, norm, sizeof(norm)) != 0 || norm[0] == '\0') return NULL;
    for (uint32_t i = 0U; i < max; ++i) {
        if (entries[i].used && dk_streq(entries[i].path, norm)) return &entries[i];
    }
    return NULL;
}

void dk_rootfs_clear(docker_rootfs_entry_t *entries, uint32_t max) {
    if (!entries) return;
    for (uint32_t i = 0U; i < max; ++i) {
        if (entries[i].used && !entries[i].is_dir && entries[i].data && entries[i].pages)
            pmm_free_contiguous_pages(entries[i].data, entries[i].pages);
    }
    memset(entries, 0, sizeof(docker_rootfs_entry_t) * max);
}

static docker_rootfs_entry_t *dk_rootfs_alloc(docker_rootfs_entry_t *entries, uint32_t max) {
    for (uint32_t i = 0U; i < max; ++i)
        if (!entries[i].used) return &entries[i];
    return NULL;
}

int dk_rootfs_mkdir_p(docker_rootfs_entry_t *entries, uint32_t max, const char *path) {
    if (!entries) return -1;
    char norm[DOCKER_PATH_MAX];
    if (dk_path_norm(path, norm, sizeof(norm)) != 0) return -1;
    if (norm[0] == '\0') return 0;
    uint32_t len = dk_strlen(norm);
    char prefix[DOCKER_PATH_MAX];
    uint32_t pos = 0U;
    while (pos < len) {
        while (pos < len && norm[pos] == '/') pos++;
        if (pos >= len) break;
        while (pos < len && norm[pos] != '/') pos++;
        if (pos > sizeof(prefix) - 1U) return -1;
        memcpy(prefix, norm, pos);
        prefix[pos] = '\0';
        docker_rootfs_entry_t *e = dk_rootfs_find(entries, max, prefix);
        if (e) {
            if (!e->is_dir) return -1;
        } else {
            docker_rootfs_entry_t *slot = dk_rootfs_alloc(entries, max);
            if (!slot) return -1;
            memset(slot, 0, sizeof(*slot));
            slot->used = 1U;
            slot->is_dir = 1U;
            slot->mode = 0755U;
            dk_strlcpy(slot->path, prefix, sizeof(slot->path));
        }
    }
    return 0;
}

int dk_rootfs_remove(docker_rootfs_entry_t *entries, uint32_t max, const char *path) {
    if (!entries) return -1;
    char norm[DOCKER_PATH_MAX];
    if (dk_path_norm(path, norm, sizeof(norm)) != 0) return -1;
    if (norm[0] == '\0') return -1;
    uint32_t len = dk_strlen(norm);
    int removed = 0;
    for (uint32_t i = 0U; i < max; ++i) {
        docker_rootfs_entry_t *e = &entries[i];
        if (!e->used) continue;
        if (dk_streq(e->path, norm) || (dk_starts_with(e->path, norm) && e->path[len] == '/')) {
            if (!e->is_dir && e->data && e->pages)
                pmm_free_contiguous_pages(e->data, e->pages);
            memset(e, 0, sizeof(*e));
            removed = 1;
        }
    }
    return removed ? 0 : -1;
}

int dk_rootfs_write(docker_rootfs_entry_t *entries, uint32_t max, const char *path,
                    const uint8_t *data, uint32_t size, uint16_t mode) {
    if (!entries || !path) return -1;
    char norm[DOCKER_PATH_MAX];
    if (dk_path_norm(path, norm, sizeof(norm)) != 0 || norm[0] == '\0') return -1;
    char parent[DOCKER_PATH_MAX];
    if (dk_path_parent(norm, parent, sizeof(parent)) != 0) return -1;
    if (parent[0] && dk_rootfs_mkdir_p(entries, max, parent) != 0) return -1;

    docker_rootfs_entry_t *existing = dk_rootfs_find(entries, max, norm);
    if (existing) {
        if (existing->is_dir) {
            if (dk_rootfs_remove(entries, max, norm) != 0) return -1;
            existing = dk_rootfs_find(entries, max, norm);
        } else {
            if (existing->data && existing->pages)
                pmm_free_contiguous_pages(existing->data, existing->pages);
            existing->data = NULL;
            existing->pages = 0U;
            existing->size = 0U;
        }
    }
    docker_rootfs_entry_t *slot = existing ? existing : dk_rootfs_alloc(entries, max);
    if (!slot) return -1;
    uint8_t *buf = NULL;
    uint32_t pages = 0U;
    if (size > 0U) {
        pages = (size + (uint32_t)PAGE_SIZE - 1U) / (uint32_t)PAGE_SIZE;
        buf = (uint8_t *)pmm_alloc_contiguous_pages(pages);
        if (!buf) return -1;
        if (data) memcpy(buf, data, size);
        else memset(buf, 0, size);
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = 1U;
    slot->is_dir = 0U;
    slot->mode = mode ? mode : 0644U;
    slot->size = size;
    slot->pages = pages;
    slot->data = buf;
    dk_strlcpy(slot->path, norm, sizeof(slot->path));
    return 0;
}

int dk_rootfs_whiteout(docker_rootfs_entry_t *entries, uint32_t max, const char *path) {
    if (!entries) return -1;
    char norm[DOCKER_PATH_MAX];
    if (dk_path_norm(path, norm, sizeof(norm)) != 0 || norm[0] == '\0') return -1;
    const char *base = dk_path_basename(norm);
    char parent[DOCKER_PATH_MAX];
    if (dk_path_parent(norm, parent, sizeof(parent)) != 0) return -1;
    uint32_t base_len = dk_strlen(base);
    if (base_len == 12U && dk_streq(base, ".wh..wh..opq")) {
        uint32_t parent_len = dk_strlen(parent);
        for (uint32_t i = 0U; i < max; ++i) {
            docker_rootfs_entry_t *e = &entries[i];
            if (!e->used) continue;
            int match = 0;
            if (parent_len == 0U) match = 1;
            else if (dk_starts_with(e->path, parent) && e->path[parent_len] == '/') match = 1;
            if (!match) continue;
            if (!e->is_dir && e->data && e->pages)
                pmm_free_contiguous_pages(e->data, e->pages);
            memset(e, 0, sizeof(*e));
        }
        return 0;
    }
    if (base_len > 4U && dk_starts_with(base, ".wh.")) {
        char target[DOCKER_PATH_MAX];
        target[0] = '\0';
        if (parent[0]) {
            dk_strlcpy(target, parent, sizeof(target));
            dk_strlcat(target, "/", sizeof(target));
        }
        dk_strlcat(target, base + 4, sizeof(target));
        (void)dk_rootfs_remove(entries, max, target);
        return 0;
    }
    return -1;
}

int dk_rootfs_extract_tar(docker_rootfs_entry_t *entries, uint32_t max,
                          const uint8_t *tar, uint32_t len) {
    if (!entries || !tar) return -1;
    docker_tar_iter_t it;
    dk_tar_iter_init(&it, tar, len);
    docker_tar_entry_t e;
    int rc;
    while ((rc = dk_tar_iter_next(&it, &e)) == 1) {
        if (e.name[0] == '\0') continue;
        const char *base = dk_path_basename(e.name);
        if (dk_starts_with(base, ".wh.")) {
            if (dk_rootfs_whiteout(entries, max, e.name) != 0) return -1;
            continue;
        }
        if (e.typeflag == '5') {
            if (dk_rootfs_mkdir_p(entries, max, e.name) != 0) return -1;
        } else if (e.typeflag == '0' || e.typeflag == '7') {
            /* Directory recursion and executable policy are owned by the
             * engine; the iterator currently exposes regular file payloads. */
            uint32_t mode = 0644U;
            if (dk_rootfs_write(entries, max, e.name, e.data, e.size, (uint16_t)mode) != 0)
                return -1;
        } else {
            /* Directories, links, devices and FIFOs are skipped; ARKM
             * containers execute self-contained Ring-3 ELF binaries. */
        }
    }
    return rc == 0 ? 0 : -1;
}

int dk_rootfs_build_tar(docker_rootfs_entry_t *entries, uint32_t max, docker_buf_t *out) {
    if (!entries || !out) return -1;
    for (uint32_t i = 0U; i < max; ++i) {
        docker_rootfs_entry_t *e = &entries[i];
        if (!e->used || e->path[0] == '\0') continue;
        if (e->is_dir) {
            if (dk_tar_build_entry(out, e->path, NULL, 0U, '5',
                                   e->mode ? e->mode : 0755U) != 0) return -1;
        } else {
            if (e->size > DOCKER_MAX_TAR_BYTES) return -1;
            if (dk_tar_build_entry(out, e->path, e->data, e->size, '0',
                                   e->mode ? e->mode : 0644U) != 0) return -1;
        }
    }
    return dk_tar_finish(out);
}

void dk_rootfs_stats(docker_rootfs_entry_t *entries, uint32_t max,
                     uint32_t *out_files, uint32_t *out_bytes) {
    uint32_t files = 0U;
    uint32_t bytes = 0U;
    if (entries) {
        for (uint32_t i = 0U; i < max; ++i) {
            docker_rootfs_entry_t *e = &entries[i];
            if (!e->used || e->is_dir) continue;
            files++;
            if (bytes <= UINT32_MAX - e->size) bytes += e->size;
        }
    }
    if (out_files) *out_files = files;
    if (out_bytes) *out_bytes = bytes;
}

/* =========================================================================
 * LunaFS image bundle persistence
 *
 * Bundle layout (512-byte header followed by the docker-save tar):
 *   0   magic[8]   "ARKMDKR1"
 *   8   u32        version (1)
 *   12  u32        header_bytes (512)
 *   16  u32        tar_len
 *   20  u32        flags (0)
 *   24  id[24]     short image id
 *   48  name[48]   primary repository tag
 * ========================================================================= */

#define DK_BUNDLE_HEADER_BYTES 512U
#define DK_BUNDLE_VERSION      1U

static void dk_put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t dk_get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

const char *dk_image_path_for_id(const char *id, char *out, uint32_t cap) {
    if (!out || cap == 0U) return NULL;
    out[0] = '\0';
    if (!id || !id[0]) return NULL;
    dk_strlcpy(out, DOCKER_IMAGE_DIR "/", cap);
    dk_strlcat(out, id, cap);
    dk_strlcat(out, ".dkr", cap);
    return out;
}

int dk_write_bundle(const char *id, const char *name, const uint8_t *tar,
                    uint32_t tar_len, char *err, uint32_t errsz) {
    if (!luna_fs_ready) { dk_seterr(err, errsz, "LUNAFS offline"); return -1; }
    if (!id || !id[0] || !tar || tar_len == 0U || tar_len > DOCKER_MAX_TAR_BYTES) {
        dk_seterr(err, errsz, "invalid bundle input");
        return -1;
    }
    uint32_t total = DK_BUNDLE_HEADER_BYTES + tar_len;
    uint32_t pages = (total + (uint32_t)PAGE_SIZE - 1U) / (uint32_t)PAGE_SIZE;
    uint8_t *bundle = (uint8_t *)pmm_alloc_contiguous_pages(pages);
    if (!bundle) { dk_seterr(err, errsz, "no contiguous memory for bundle"); return -1; }
    memset(bundle, 0, (size_t)pages * PAGE_SIZE);
    memcpy(bundle, "ARKMDKR1", 8U);
    dk_put_u32(bundle + 8, DK_BUNDLE_VERSION);
    dk_put_u32(bundle + 12, DK_BUNDLE_HEADER_BYTES);
    dk_put_u32(bundle + 16, tar_len);
    dk_put_u32(bundle + 20, 0U);
    dk_strlcpy((char *)(bundle + 24), id, 24U);
    dk_strlcpy((char *)(bundle + 48), name ? name : "", 48U);
    memcpy(bundle + DK_BUNDLE_HEADER_BYTES, tar, tar_len);

    char path[64];
    dk_image_path_for_id(id, path, sizeof(path));
    int h = luna_open_path(path, LUNA_O_CREATE | LUNA_O_WRITE | LUNA_O_TRUNC);
    if (h < 0) {
        pmm_free_contiguous_pages(bundle, pages);
        dk_seterr(err, errsz, "cannot open bundle in LunaFS");
        return -1;
    }
    uint32_t written = 0U;
    int rc = luna_write_handle((uint32_t)h, bundle, total, &written);
    luna_close_handle((uint32_t)h);
    pmm_free_contiguous_pages(bundle, pages);
    if (rc != 0 || written != total) {
        dk_seterr(err, errsz, "LunaFS bundle write failed");
        return -1;
    }
    return 0;
}

int dk_read_bundle(const char *path, docker_buf_t *out, uint32_t *out_tar_len,
                   char *out_id, uint32_t id_cap, char *out_name, uint32_t name_cap,
                   char *err, uint32_t errsz) {
    if (!luna_fs_ready) { dk_seterr(err, errsz, "LUNAFS offline"); return -1; }
    if (!path || !out) { dk_seterr(err, errsz, "invalid bundle path"); return -1; }
    luna_stat_t st;
    if (luna_stat_path(path, &st) != 0 || st.kind != LUNA_INODE_FILE) {
        dk_seterr(err, errsz, "bundle not found in LunaFS");
        return -1;
    }
    uint64_t total = st.size;
    if (total < DK_BUNDLE_HEADER_BYTES ||
        total > (uint64_t)DK_BUNDLE_HEADER_BYTES + DOCKER_MAX_TAR_BYTES) {
        dk_seterr(err, errsz, "bundle size out of range");
        return -1;
    }
    uint32_t pages = (uint32_t)((total + (uint64_t)PAGE_SIZE - 1ULL) / (uint64_t)PAGE_SIZE);
    if (docker_buf_init(out, pages) != 0) {
        dk_seterr(err, errsz, "no contiguous memory for bundle read");
        return -1;
    }
    int h = luna_open_path(path, LUNA_O_READ);
    if (h < 0) {
        docker_buf_free(out);
        dk_seterr(err, errsz, "cannot open bundle for reading");
        return -1;
    }
    uint32_t done = 0U;
    while (done < (uint32_t)total) {
        uint32_t got = 0U;
        int rc = luna_read_handle((uint32_t)h, out->base + done,
                                  (uint32_t)total - done, &got);
        if (rc != 0 || got == 0U) break;
        done += got;
    }
    luna_close_handle((uint32_t)h);
    if (done != (uint32_t)total) {
        docker_buf_free(out);
        dk_seterr(err, errsz, "LunaFS bundle read truncated");
        return -1;
    }
    out->len = done;
    const uint8_t *hdr = out->base;
    if (memcmp(hdr, "ARKMDKR1", 8U) != 0 ||
        dk_get_u32(hdr + 8) != DK_BUNDLE_VERSION ||
        dk_get_u32(hdr + 12) != DK_BUNDLE_HEADER_BYTES ||
        dk_get_u32(hdr + 16) != done - DK_BUNDLE_HEADER_BYTES) {
        docker_buf_free(out);
        dk_seterr(err, errsz, "bundle header invalid");
        return -1;
    }
    if (out_tar_len) *out_tar_len = done - DK_BUNDLE_HEADER_BYTES;
    if (out_id && id_cap) dk_strlcpy(out_id, (const char *)(hdr + 24), id_cap);
    if (out_name && name_cap) dk_strlcpy(out_name, (const char *)(hdr + 48), name_cap);
    return 0;
}

int dk_luna_read_file(const char *path, docker_buf_t *out, uint32_t max_bytes,
                      char *err, uint32_t errsz) {
    if (!luna_fs_ready) { dk_seterr(err, errsz, "LUNAFS offline"); return -1; }
    if (!path || !out) { dk_seterr(err, errsz, "invalid read request"); return -1; }
    luna_stat_t st;
    if (luna_stat_path(path, &st) != 0 || st.kind != LUNA_INODE_FILE) {
        dk_seterr(err, errsz, "file not found");
        return -1;
    }
    if (st.size > max_bytes) {
        dk_seterr(err, errsz, "file too large");
        return -1;
    }
    uint32_t size = (uint32_t)st.size;
    uint32_t pages = size ? (size + (uint32_t)PAGE_SIZE - 1U) / (uint32_t)PAGE_SIZE : 1U;
    if (docker_buf_init(out, pages) != 0) {
        dk_seterr(err, errsz, "no contiguous memory for file");
        return -1;
    }
    int h = luna_open_path(path, LUNA_O_READ);
    if (h < 0) {
        docker_buf_free(out);
        dk_seterr(err, errsz, "cannot open file");
        return -1;
    }
    uint32_t done = 0U;
    while (done < size) {
        uint32_t got = 0U;
        int rc = luna_read_handle((uint32_t)h, out->base + done, size - done, &got);
        if (rc != 0 || got == 0U) break;
        done += got;
    }
    luna_close_handle((uint32_t)h);
    if (done != size) {
        docker_buf_free(out);
        dk_seterr(err, errsz, "file read truncated");
        return -1;
    }
    out->len = size;
    return 0;
}

int dk_luna_write_file(const char *path, const uint8_t *data, uint32_t len,
                       char *err, uint32_t errsz) {
    if (!luna_fs_ready) { dk_seterr(err, errsz, "LUNAFS offline"); return -1; }
    if (!path || (!data && len)) { dk_seterr(err, errsz, "invalid write request"); return -1; }
    int h = luna_open_path(path, LUNA_O_CREATE | LUNA_O_WRITE | LUNA_O_TRUNC);
    if (h < 0) { dk_seterr(err, errsz, "cannot create file in LunaFS"); return -1; }
    int rc = 0;
    uint32_t written = 0U;
    if (len > 0U) {
        rc = luna_write_handle((uint32_t)h, data, len, &written);
        if (rc != 0 || written != len) rc = -1;
    }
    luna_close_handle((uint32_t)h);
    if (rc != 0) dk_seterr(err, errsz, "LunaFS write failed");
    return rc;
}
