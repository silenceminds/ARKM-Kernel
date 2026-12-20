#include "arkm/kernel.h"
#include "arkm/docker.h"

/* =========================================================================
 * Minimal JSON reader (object/array/string helpers)
 * ========================================================================= */

static const char *dkj_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *dkj_skip_string(const char *p, const char *end) {
    if (p >= end || *p != '"') return NULL;
    p++;
    while (p < end) {
        char c = *p++;
        if (c == '\\') {
            if (p >= end) return NULL;
            p++;
        } else if (c == '"') {
            return p;
        }
    }
    return NULL;
}

static const char *dkj_skip_value_d(const char *p, const char *end, uint32_t depth) {
    if (depth > 16U) return NULL;
    p = dkj_ws(p, end);
    if (p >= end) return NULL;
    if (*p == '"') return dkj_skip_string(p, end);
    if (*p == '{') {
        p = dkj_ws(p + 1, end);
        if (p < end && *p == '}') return p + 1;
        for (;;) {
            p = dkj_skip_string(p, end);
            if (!p) return NULL;
            p = dkj_ws(p, end);
            if (p >= end || *p != ':') return NULL;
            p = dkj_skip_value_d(p + 1, end, depth + 1U);
            if (!p) return NULL;
            p = dkj_ws(p, end);
            if (p >= end) return NULL;
            if (*p == ',') {
                p = dkj_ws(p + 1, end);
                continue;
            }
            if (*p == '}') return p + 1;
            return NULL;
        }
    }
    if (*p == '[') {
        p = dkj_ws(p + 1, end);
        if (p < end && *p == ']') return p + 1;
        for (;;) {
            p = dkj_skip_value_d(p, end, depth + 1U);
            if (!p) return NULL;
            p = dkj_ws(p, end);
            if (p >= end) return NULL;
            if (*p == ',') {
                p = dkj_ws(p + 1, end);
                continue;
            }
            if (*p == ']') return p + 1;
            return NULL;
        }
    }
    if ((uint32_t)(end - p) >= 4U && memcmp(p, "true", 4U) == 0) return p + 4;
    if ((uint32_t)(end - p) >= 5U && memcmp(p, "false", 5U) == 0) return p + 5;
    if ((uint32_t)(end - p) >= 4U && memcmp(p, "null", 4U) == 0) return p + 4;
    const char *start = p;
    if (*p == '-') p++;
    while (p < end && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' ||
                       *p == 'E' || *p == '+' || *p == '-')) p++;
    return p > start ? p : NULL;
}

static int dkj_parse_string(const char *p, const char *end, char *out, uint32_t cap,
                            const char **next) {
    if (p >= end || *p != '"') return 0;
    p++;
    uint32_t o = 0U;
    while (p < end) {
        char c = *p++;
        if (c == '"') {
            if (out && cap) {
                uint32_t term = (o < cap) ? o : cap - 1U;
                out[term] = '\0';
            }
            if (next) *next = p;
            return 1;
        }
        if (c == '\\') {
            if (p >= end) return 0;
            char e = *p++;
            if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else if (e == 'u') {
                if ((uint32_t)(end - p) < 4U) return 0;
                uint32_t cp = 0U;
                int ok = 1;
                for (uint32_t i = 0U; i < 4U; ++i) {
                    char h = p[i];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (uint32_t)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (uint32_t)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (uint32_t)(h - 'A' + 10);
                    else { ok = 0; break; }
                }
                p += 4;
                c = (ok && cp < 0x80U) ? (char)cp : '?';
            } else {
                c = e;
            }
        }
        if (out && cap && o + 1U < cap) out[o++] = c;
    }
    return 0;
}

static int dkj_get_string(const char *obj, const char *obj_end, const char *key,
                          char *out, uint32_t cap) {
    const char *p = dkj_ws(obj, obj_end);
    if (p >= obj_end || *p != '{') return 0;
    p++;
    const char *cursor = p;
    for (;;) {
        const char *vs = NULL;
        const char *ve = NULL;
        char k[48];
        int rc = 0;
        {
            const char *q = dkj_ws(cursor, obj_end);
            if (q >= obj_end || *q == '}') return 0;
            const char *after = NULL;
            if (!dkj_parse_string(q, obj_end, k, sizeof(k), &after)) return 0;
            q = dkj_ws(after, obj_end);
            if (q >= obj_end || *q != ':') return 0;
            vs = dkj_ws(q + 1, obj_end);
            ve = dkj_skip_value_d(vs, obj_end, 1U);
            if (!ve) return 0;
            cursor = ve;
            rc = dk_streq(k, key);
        }
        if (rc) {
            if (vs < obj_end && *vs == '"')
                return dkj_parse_string(vs, obj_end, out, cap, NULL);
            return 0;
        }
        cursor = dkj_ws(cursor, obj_end);
        if (cursor < obj_end && *cursor == ',') { cursor++; continue; }
        return 0;
    }
}

static int dkj_get_bounds(const char *obj, const char *obj_end, const char *key,
                          char open_ch, const char **out_start, const char **out_end) {
    const char *p = dkj_ws(obj, obj_end);
    if (p >= obj_end || *p != '{') return 0;
    const char *cursor = p + 1;
    for (;;) {
        const char *q = dkj_ws(cursor, obj_end);
        if (q >= obj_end || *q == '}') return 0;
        char k[48];
        const char *after = NULL;
        if (!dkj_parse_string(q, obj_end, k, sizeof(k), &after)) return 0;
        q = dkj_ws(after, obj_end);
        if (q >= obj_end || *q != ':') return 0;
        const char *vs = dkj_ws(q + 1, obj_end);
        const char *ve = dkj_skip_value_d(vs, obj_end, 1U);
        if (!ve) return 0;
        if (dk_streq(k, key)) {
            if (vs >= obj_end || *vs != open_ch) return 0;
            *out_start = vs;
            *out_end = ve;
            return 1;
        }
        cursor = dkj_ws(ve, obj_end);
        if (cursor < obj_end && *cursor == ',') { cursor++; continue; }
        return 0;
    }
}

static int dkj_obj_next(const char *obj_start, const char *obj_end, const char **cursor,
                        char *key, uint32_t kcap, const char **vstart, const char **vend) {
    const char *p = dkj_ws(*cursor, obj_end);
    if (p >= obj_end) return 0;
    if (*p == '}') { *cursor = p + 1; return 0; }
    if (*p == '{' && p == obj_start) {
        p = dkj_ws(p + 1, obj_end);
        if (p < obj_end && *p == '}') { *cursor = p + 1; return 0; }
    } else if (*p == ',') {
        p = dkj_ws(p + 1, obj_end);
        if (p >= obj_end) return -1;
        if (*p == '}') { *cursor = p + 1; return 0; }
    }
    const char *after = NULL;
    if (!dkj_parse_string(p, obj_end, key, kcap, &after)) return -1;
    p = dkj_ws(after, obj_end);
    if (p >= obj_end || *p != ':') return -1;
    p = dkj_ws(p + 1, obj_end);
    const char *ve = dkj_skip_value_d(p, obj_end, 1U);
    if (!ve) return -1;
    if (vstart) *vstart = p;
    if (vend) *vend = ve;
    *cursor = ve;
    return 1;
}

static int dkj_arr_next(const char *arr_start, const char *arr_end, const char **cursor,
                        const char **vstart, const char **vend) {
    const char *p = dkj_ws(*cursor, arr_end);
    if (p >= arr_end) return 0;
    if (*p == ']') { *cursor = p + 1; return 0; }
    if (*p == '[' && p == arr_start) {
        p = dkj_ws(p + 1, arr_end);
        if (p < arr_end && *p == ']') { *cursor = p + 1; return 0; }
    } else if (*p == ',') {
        p = dkj_ws(p + 1, arr_end);
        if (p >= arr_end) return -1;
        if (*p == ']') { *cursor = p + 1; return 0; }
    }
    const char *ve = dkj_skip_value_d(p, arr_end, 1U);
    if (!ve) return -1;
    if (vstart) *vstart = p;
    if (vend) *vend = ve;
    *cursor = ve;
    return 1;
}

/* =========================================================================
 * docker save manifest and config parsing
 * ========================================================================= */

int dk_parse_manifest(const uint8_t *tar, uint32_t len, docker_manifest_t *out,
                      char *err, uint32_t errsz) {
    if (!tar || !out) { dk_seterr(err, errsz, "invalid manifest request"); return -1; }
    memset(out, 0, sizeof(*out));
    const uint8_t *data = NULL;
    uint32_t size = 0U;
    if (!dk_tar_find(tar, len, "manifest.json", &data, &size) || !data || size == 0U) {
        dk_seterr(err, errsz, "manifest.json not found in image");
        return -1;
    }
    const char *p = (const char *)data;
    const char *end = p + size;
    const char *q = dkj_ws(p, end);
    if (q >= end || *q != '[') {
        dk_seterr(err, errsz, "manifest.json is not a JSON array");
        return -1;
    }
    q = dkj_ws(q + 1, end);
    const char *obj = NULL;
    const char *obj_end = NULL;
    if (q < end && *q == '{') {
        obj = q;
        obj_end = dkj_skip_value_d(q, end, 1U);
    }
    if (!obj || !obj_end) {
        dk_seterr(err, errsz, "manifest.json has no image descriptor");
        return -1;
    }
    if (!dkj_get_string(obj, obj_end, "Config", out->config_path, sizeof(out->config_path)) ||
        out->config_path[0] == '\0') {
        dk_seterr(err, errsz, "manifest Config path missing");
        return -1;
    }
    const char *astart = NULL, *aend = NULL;
    if (dkj_get_bounds(obj, obj_end, "RepoTags", '[', &astart, &aend)) {
        const char *cur = astart;
        for (;;) {
            const char *vs = NULL, *ve = NULL;
            int rc = dkj_arr_next(astart, aend, &cur, &vs, &ve);
            if (rc <= 0) break;
            if (vs < aend && *vs == '"') {
                (void)dkj_parse_string(vs, aend, out->repotag, sizeof(out->repotag), NULL);
                break;
            }
        }
    }
    if (dkj_get_bounds(obj, obj_end, "Layers", '[', &astart, &aend)) {
        const char *cur = astart;
        for (;;) {
            const char *vs = NULL, *ve = NULL;
            int rc = dkj_arr_next(astart, aend, &cur, &vs, &ve);
            if (rc < 0) { dk_seterr(err, errsz, "manifest Layers array malformed"); return -1; }
            if (rc == 0) break;
            if (out->layer_count >= DOCKER_MAX_LAYERS) {
                dk_seterr(err, errsz, "image has too many layers");
                return -1;
            }
            if (vs >= aend || *vs != '"') {
                dk_seterr(err, errsz, "manifest layer path is not a string");
                return -1;
            }
            if (!dkj_parse_string(vs, aend, out->layer_paths[out->layer_count],
                                  sizeof(out->layer_paths[0]), NULL)) {
                dk_seterr(err, errsz, "manifest layer path malformed");
                return -1;
            }
            out->layer_count++;
        }
    }
    return 0;
}

static int dkj_join_strings(const char *astart, const char *aend, char *out, uint32_t cap) {
    if (!out || cap == 0U) return -1;
    out[0] = '\0';
    uint32_t used = 0U;
    const char *cur = astart;
    for (;;) {
        const char *vs = NULL, *ve = NULL;
        int rc = dkj_arr_next(astart, aend, &cur, &vs, &ve);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (vs >= aend || *vs != '"') return -1;
        char item[96];
        if (!dkj_parse_string(vs, aend, item, sizeof(item), NULL)) return -1;
        uint32_t ilen = dk_strlen(item);
        if (used > 0U) {
            if (used + 1U >= cap) return -1;
            out[used++] = ' ';
        }
        if (used + ilen + 1U > cap) return -1;
        memcpy(out + used, item, ilen);
        used += ilen;
        out[used] = '\0';
    }
    return 0;
}

static int dkj_parse_cmd_field(const char *cfg, const char *cfg_end, const char *key,
                               char *out, uint32_t cap) {
    const char *astart = NULL, *aend = NULL;
    if (dkj_get_bounds(cfg, cfg_end, key, '[', &astart, &aend))
        return dkj_join_strings(astart, aend, out, cap);
    char tmp[96];
    if (dkj_get_string(cfg, cfg_end, key, tmp, sizeof(tmp))) {
        return dk_strlcpy(out, tmp, cap) == 0 ? 0 : -1;
    }
    return 0; /* absent, null or unsupported */
}

int dk_parse_config(const uint8_t *tar, uint32_t len, const char *config_path,
                    docker_config_t *out, char *err, uint32_t errsz) {
    if (!tar || !config_path || !out) {
        dk_seterr(err, errsz, "invalid config request");
        return -1;
    }
    memset(out, 0, sizeof(*out));
    const uint8_t *data = NULL;
    uint32_t size = 0U;
    if (!dk_tar_find(tar, len, config_path, &data, &size) || !data || size == 0U) {
        dk_seterr(err, errsz, "image config json not found");
        return -1;
    }
    const char *root = (const char *)data;
    const char *end = root + size;
    const char *r = dkj_ws(root, end);
    if (r >= end || *r != '{') {
        dk_seterr(err, errsz, "image config is not a JSON object");
        return -1;
    }
    const char *root_end = dkj_skip_value_d(r, end, 0U);
    if (!root_end) {
        dk_seterr(err, errsz, "image config JSON truncated");
        return -1;
    }
    if (!dkj_get_string(r, root_end, "architecture", out->arch, sizeof(out->arch)))
        dk_strlcpy(out->arch, "amd64", sizeof(out->arch));
    if (!dkj_get_string(r, root_end, "os", out->os, sizeof(out->os)))
        dk_strlcpy(out->os, "linux", sizeof(out->os));

    const char *cfg = r;
    const char *cfg_end = root_end;
    const char *cstart = NULL, *cend = NULL;
    if (dkj_get_bounds(r, root_end, "config", '{', &cstart, &cend)) {
        cfg = cstart;
        cfg_end = cend;
    }

    if (dkj_parse_cmd_field(cfg, cfg_end, "Cmd", out->cmd, sizeof(out->cmd)) != 0) {
        dk_seterr(err, errsz, "image config Cmd malformed");
        return -1;
    }
    if (dkj_parse_cmd_field(cfg, cfg_end, "Entrypoint", out->entrypoint,
                            sizeof(out->entrypoint)) != 0) {
        dk_seterr(err, errsz, "image config Entrypoint malformed");
        return -1;
    }
    (void)dkj_get_string(cfg, cfg_end, "WorkingDir", out->workdir, sizeof(out->workdir));
    if (out->workdir[0] == '\0') dk_strlcpy(out->workdir, "/", sizeof(out->workdir));

    const char *astart = NULL, *aend = NULL;
    if (dkj_get_bounds(cfg, cfg_end, "Env", '[', &astart, &aend)) {
        const char *cur = astart;
        for (;;) {
            const char *vs = NULL, *ve = NULL;
            int rc = dkj_arr_next(astart, aend, &cur, &vs, &ve);
            if (rc <= 0) break;
            if (vs >= aend || *vs != '"') {
                dk_seterr(err, errsz, "image config Env entry is not a string");
                return -1;
            }
            if (out->env_count >= DOCKER_MAX_ENV) {
                dk_seterr(err, errsz, "image config has too many Env entries");
                return -1;
            }
            if (!dkj_parse_string(vs, aend, out->env[out->env_count],
                                  sizeof(out->env[0]), NULL)) {
                dk_seterr(err, errsz, "image config Env entry malformed");
                return -1;
            }
            out->env_count++;
        }
    }

    const char *ostart = NULL, *oend = NULL;
    if (dkj_get_bounds(cfg, cfg_end, "ExposedPorts", '{', &ostart, &oend)) {
        const char *cur = ostart;
        for (;;) {
            char key[16];
            const char *vs = NULL, *ve = NULL;
            int rc = dkj_obj_next(ostart, oend, &cur, key, sizeof(key), &vs, &ve);
            if (rc < 0) break;
            if (rc == 0) break;
            if (out->port_count < DOCKER_MAX_PORTS)
                dk_strlcpy(out->ports[out->port_count++], key, sizeof(out->ports[0]));
        }
    }
    if (dkj_get_bounds(cfg, cfg_end, "Labels", '{', &ostart, &oend)) {
        const char *cur = ostart;
        for (;;) {
            char key[40];
            const char *vs = NULL, *ve = NULL;
            int rc = dkj_obj_next(ostart, oend, &cur, key, sizeof(key), &vs, &ve);
            if (rc <= 0) break;
            char val[40];
            val[0] = '\0';
            if (vs < ve && *vs == '"') (void)dkj_parse_string(vs, ve, val, sizeof(val), NULL);
            if (out->label_count < DOCKER_MAX_LABELS) {
                char *dst = out->labels[out->label_count];
                uint32_t klen = dk_strlen(key);
                uint32_t vlen = dk_strlen(val);
                if (klen + vlen + 2U <= sizeof(out->labels[0])) {
                    memcpy(dst, key, klen);
                    dst[klen] = '=';
                    memcpy(dst + klen + 1U, val, vlen + 1U);
                    out->label_count++;
                }
            }
        }
    }
    return 0;
}

void dk_config_finalize(docker_config_t *cfg) {
    if (!cfg) return;
    if (cfg->arch[0] == '\0') dk_strlcpy(cfg->arch, "amd64", sizeof(cfg->arch));
    if (cfg->os[0] == '\0') dk_strlcpy(cfg->os, "linux", sizeof(cfg->os));
    if (cfg->workdir[0] == '\0') dk_strlcpy(cfg->workdir, "/", sizeof(cfg->workdir));
    cfg->exe[0] = '\0';
    const char *src = cfg->entrypoint[0] ? cfg->entrypoint : cfg->cmd;
    const char *p = dk_skip_ws(src);
    uint32_t n = 0U;
    while (*p && *p != ' ' && *p != '\t' && n + 1U < sizeof(cfg->exe)) {
        cfg->exe[n++] = *p++;
    }
    cfg->exe[n] = '\0';
    if (n >= 2U && ((cfg->exe[0] == '"' && cfg->exe[n - 1U] == '"') ||
                    (cfg->exe[0] == '\'' && cfg->exe[n - 1U] == '\''))) {
        for (uint32_t i = 1U; i + 1U < n; ++i) cfg->exe[i - 1U] = cfg->exe[i];
        cfg->exe[n - 2U] = '\0';
    }
}

int dk_manifest_to_config(const uint8_t *tar, uint32_t len, docker_manifest_t *man,
                          docker_config_t *cfg, char *err, uint32_t errsz) {
    docker_manifest_t local;
    if (!man) {
        if (dk_parse_manifest(tar, len, &local, err, errsz) != 0) return -1;
        man = &local;
    }
    if (dk_parse_config(tar, len, man->config_path, cfg, err, errsz) != 0) return -1;
    dk_config_finalize(cfg);
    return 0;
}

int dk_extract_image_layers(docker_rootfs_entry_t *entries, uint32_t max,
                            const uint8_t *tar, uint32_t len,
                            const docker_manifest_t *man, char *err, uint32_t errsz) {
    if (!entries || !tar || !man) {
        dk_seterr(err, errsz, "invalid layer extraction request");
        return -1;
    }
    for (uint32_t i = 0U; i < man->layer_count; ++i) {
        const uint8_t *ldata = NULL;
        uint32_t lsize = 0U;
        if (!dk_tar_find(tar, len, man->layer_paths[i], &ldata, &lsize)) {
            dk_seterr(err, errsz, "image layer tar missing from bundle");
            return -1;
        }
        if (dk_rootfs_extract_tar(entries, max, ldata, lsize) != 0) {
            dk_seterr(err, errsz, "image layer extraction failed");
            return -1;
        }
    }
    return 0;
}

/* =========================================================================
 * Bundle persistence helpers and rootfs array allocation
 * ========================================================================= */

docker_rootfs_entry_t *docker_rootfs_alloc(uint32_t *out_pages) {
    uint32_t bytes = (uint32_t)sizeof(docker_rootfs_entry_t) * DOCKER_ROOTFS_MAX_FILES;
    uint32_t pages = (bytes + (uint32_t)PAGE_SIZE - 1U) / (uint32_t)PAGE_SIZE;
    if (pages == 0U) pages = 1U;
    docker_rootfs_entry_t *e = (docker_rootfs_entry_t *)pmm_alloc_contiguous_pages(pages);
    if (!e) return NULL;
    memset(e, 0, (size_t)pages * PAGE_SIZE);
    if (out_pages) *out_pages = pages;
    return e;
}

void docker_rootfs_free(docker_rootfs_entry_t *entries, uint32_t pages) {
    if (!entries) return;
    dk_rootfs_clear(entries, DOCKER_ROOTFS_MAX_FILES);
    if (pages) pmm_free_contiguous_pages(entries, pages);
}

/* =========================================================================
 * FAT32 VFS raw file reader (fixtures on hdd.img)
 * ========================================================================= */

static const char *dk_basename_ptr(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; ++p)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

int dk_vfs_read_file(const char *path, docker_buf_t *out, uint32_t max_bytes,
                     char *err, uint32_t errsz) {
    if (!path || !out) { dk_seterr(err, errsz, "invalid VFS read request"); return -1; }
    const char *name = dk_basename_ptr(path);
    uint32_t lba = 0U, size = 0U;
    if (!vfs_get_file_info(name, &lba, &size) || size == 0U) {
        dk_seterr(err, errsz, "VFS file not found");
        return -1;
    }
    if (size > max_bytes) {
        dk_seterr(err, errsz, "VFS file too large");
        return -1;
    }
    uint32_t pages = (size + (uint32_t)PAGE_SIZE - 1U) / (uint32_t)PAGE_SIZE;
    if (pages == 0U) pages = 1U;
    if (docker_buf_init(out, pages) != 0) {
        dk_seterr(err, errsz, "no contiguous memory for VFS file");
        return -1;
    }
    uint32_t sectors = (size + 511U) / 512U;
    for (uint32_t s = 0U; s < sectors; ++s) {
        if (!ata_read_sector(lba + s, out->base + (size_t)s * 512U)) {
            docker_buf_free(out);
            dk_seterr(err, errsz, "ATA sector read failed");
            return -1;
        }
    }
    out->len = size;
    return 0;
}

/* =========================================================================
 * Raw tar import and image table management
 * ========================================================================= */

static void dk_image_alias_from_name(const char *name, char *alias, uint32_t cap) {
    if (!alias || cap == 0U) return;
    alias[0] = '\0';
    if (!name) return;
    const char *last_slash = NULL;
    const char *colon = NULL;
    for (const char *p = name; *p; ++p) {
        if (*p == '/') { last_slash = p; colon = NULL; }
        else if (*p == ':' && (!last_slash || p > last_slash)) colon = p;
    }
    if (colon) {
        uint32_t n = (uint32_t)(colon - name);
        if (n >= cap) n = cap - 1U;
        memcpy(alias, name, n);
        alias[n] = '\0';
    } else {
        dk_strlcpy(alias, name, cap);
    }
}

static void dk_recount_images(void) {
    uint32_t n = 0U;
    for (uint32_t i = 0U; i < DOCKER_MAX_IMAGES; ++i)
        if (docker_images[i].used) n++;
    docker_image_count = n;
}

int docker_image_import_tar(const uint8_t *tar, uint32_t tar_len,
                            const char *override_tag, char *err, uint32_t errsz) {
    if (!tar || tar_len < 1024U || tar_len > DOCKER_MAX_TAR_BYTES) {
        dk_seterr(err, errsz, "image tar size out of range");
        return -1;
    }
    docker_manifest_t man;
    if (dk_parse_manifest(tar, tar_len, &man, err, errsz) != 0) return -1;
    docker_config_t cfg;
    if (dk_parse_config(tar, tar_len, man.config_path, &cfg, err, errsz) != 0) return -1;
    dk_config_finalize(&cfg);

    /* Validate that every declared layer is present and extractable. */
    uint32_t val_pages = 0U;
    docker_rootfs_entry_t *val = docker_rootfs_alloc(&val_pages);
    if (!val) {
        dk_seterr(err, errsz, "no memory to validate image");
        return -1;
    }
    int vrc = dk_extract_image_layers(val, DOCKER_ROOTFS_MAX_FILES, tar, tar_len, &man,
                                      err, errsz);
    if (vrc == 0) {
        uint32_t files = 0U, bytes = 0U;
        dk_rootfs_stats(val, DOCKER_ROOTFS_MAX_FILES, &files, &bytes);
        if (files == 0U) {
            dk_seterr(err, errsz, "image has no regular files in its rootfs");
            vrc = -1;
        }
    }
    docker_rootfs_free(val, val_pages);
    if (vrc != 0) return -1;

    char hex[65];
    docker_sha256_hex(tar, tar_len, hex);
    char id[24];
    memcpy(id, hex, 12U);
    id[12] = '\0';

    char name[48];
    if (override_tag && override_tag[0]) {
        dk_strlcpy(name, override_tag, sizeof(name));
    } else if (man.repotag[0]) {
        dk_strlcpy(name, man.repotag, sizeof(name));
    } else {
        dk_strlcpy(name, "arkm/image:latest", sizeof(name));
    }
    if (!strchr_dk(name, ':')) {
        if (dk_strlcat(name, ":latest", sizeof(name)) != 0)
            dk_strlcpy(name, "arkm/image:latest", sizeof(name));
    }

    int existing = -1;
    for (uint32_t i = 0U; i < DOCKER_MAX_IMAGES; ++i) {
        if (docker_images[i].used && dk_streq(docker_images[i].id, id)) {
            existing = (int)i;
            break;
        }
    }
    int slot = existing;
    if (slot < 0) {
        for (uint32_t i = 0U; i < DOCKER_MAX_IMAGES; ++i) {
            if (!docker_images[i].used) { slot = (int)i; break; }
        }
    }
    if (slot < 0) {
        dk_seterr(err, errsz, "image table full");
        return -1;
    }
    if (dk_write_bundle(id, name, tar, tar_len, err, errsz) != 0) return -1;

    docker_image_t *img = &docker_images[slot];
    memset(img, 0, sizeof(*img));
    img->used = 1U;
    dk_strlcpy(img->id, id, sizeof(img->id));
    dk_strlcpy(img->name, name, sizeof(img->name));
    dk_image_alias_from_name(name, img->alias, sizeof(img->alias));
    dk_image_path_for_id(id, img->path, sizeof(img->path));
    img->bundle_size = tar_len + 512U;
    img->created_tick = timer_ticks;
    img->cfg = cfg;
    for (uint32_t i = 0U; i < man.layer_count && i < DOCKER_MAX_LAYERS; ++i)
        dk_strlcpy(img->cfg.layer_ids[i], man.layer_paths[i], sizeof(img->cfg.layer_ids[0]));
    img->cfg.layer_count = man.layer_count;
    dk_recount_images();
    return slot;
}

int docker_image_load_luna(const char *path, char *err, uint32_t errsz) {
    if (!path || !path[0]) { dk_seterr(err, errsz, "empty LUNAFS image path"); return -1; }
    char abs[DOCKER_PATH_MAX];
    if (path[0] == '/') {
        dk_strlcpy(abs, path, sizeof(abs));
    } else {
        abs[0] = '/';
        dk_strlcpy(abs + 1, path, sizeof(abs) - 1U);
    }
    docker_buf_t buf;
    if (dk_luna_read_file(abs, &buf, DOCKER_MAX_TAR_BYTES + 512U, err, errsz) != 0) return -1;
    const uint8_t *tar = buf.base;
    uint32_t tar_len = buf.len;
    if (buf.len >= 512U && memcmp(buf.base, "ARKMDKR1", 8U) == 0) {
        uint32_t hdr_tar_len = (uint32_t)buf.base[16] | ((uint32_t)buf.base[17] << 8) |
                               ((uint32_t)buf.base[18] << 16) | ((uint32_t)buf.base[19] << 24);
        if (hdr_tar_len == 0U || hdr_tar_len > buf.len - 512U) {
            docker_buf_free(&buf);
            dk_seterr(err, errsz, "LUNAFS bundle header invalid");
            return -1;
        }
        tar = buf.base + 512U;
        tar_len = hdr_tar_len;
    }
    int rc = docker_image_import_tar(tar, tar_len, NULL, err, errsz);
    docker_buf_free(&buf);
    return rc;
}

int docker_image_load_vfs(const char *path, char *err, uint32_t errsz) {
    if (!path || !path[0]) { dk_seterr(err, errsz, "empty VFS image path"); return -1; }
    docker_buf_t buf;
    if (dk_vfs_read_file(path, &buf, DOCKER_MAX_TAR_BYTES + 512U, err, errsz) != 0) return -1;
    const uint8_t *tar = buf.base;
    uint32_t tar_len = buf.len;
    if (buf.len >= 512U && memcmp(buf.base, "ARKMDKR1", 8U) == 0) {
        uint32_t hdr_tar_len = (uint32_t)buf.base[16] | ((uint32_t)buf.base[17] << 8) |
                               ((uint32_t)buf.base[18] << 16) | ((uint32_t)buf.base[19] << 24);
        if (hdr_tar_len == 0U || hdr_tar_len > buf.len - 512U) {
            docker_buf_free(&buf);
            dk_seterr(err, errsz, "VFS bundle header invalid");
            return -1;
        }
        tar = buf.base + 512U;
        tar_len = hdr_tar_len;
    }
    int rc = docker_image_import_tar(tar, tar_len, NULL, err, errsz);
    docker_buf_free(&buf);
    return rc;
}

int docker_image_config_from_bundle(int imgidx, docker_config_t *out,
                                    char *err, uint32_t errsz) {
    if (!out || imgidx < 0 || imgidx >= (int)DOCKER_MAX_IMAGES ||
        !docker_images[imgidx].used) {
        dk_seterr(err, errsz, "image not found");
        return -1;
    }
    *out = docker_images[imgidx].cfg;
    return 0;
}

int dk_extract_image_rootfs(int imgidx, docker_rootfs_entry_t *entries, uint32_t max,
                            char *err, uint32_t errsz) {
    if (!entries || imgidx < 0 || imgidx >= (int)DOCKER_MAX_IMAGES ||
        !docker_images[imgidx].used) {
        dk_seterr(err, errsz, "image not found");
        return -1;
    }
    docker_buf_t bundle;
    uint32_t tar_len = 0U;
    if (dk_read_bundle(docker_images[imgidx].path, &bundle, &tar_len,
                       NULL, 0U, NULL, 0U, err, errsz) != 0) return -1;
    const uint8_t *tar = bundle.base + 512U;
    docker_manifest_t man;
    int rc = dk_parse_manifest(tar, tar_len, &man, err, errsz);
    if (rc == 0) {
        rc = dk_extract_image_layers(entries, max, tar, tar_len, &man, err, errsz);
        if (rc != 0) dk_rootfs_clear(entries, max);
    }
    docker_buf_free(&bundle);
    return rc;
}

int docker_container_extract_image(int imgidx, docker_rootfs_entry_t *entries,
                                   uint32_t max, docker_config_t *out_cfg,
                                   char *err, uint32_t errsz) {
    if (!entries || !out_cfg) { dk_seterr(err, errsz, "invalid extraction request"); return -1; }
    if (imgidx < 0 || imgidx >= (int)DOCKER_MAX_IMAGES || !docker_images[imgidx].used) {
        dk_seterr(err, errsz, "image not found");
        return -1;
    }
    dk_rootfs_clear(entries, max);
    if (dk_extract_image_rootfs(imgidx, entries, max, err, errsz) != 0) return -1;
    *out_cfg = docker_images[imgidx].cfg;
    dk_config_finalize(out_cfg);
    return 0;
}

/* =========================================================================
 * docker-save bundle construction (config JSON + layer tar + manifest)
 * ========================================================================= */

static int dk_append_json_token_array(docker_buf_t *out, const char *text) {
    if (docker_buf_append(out, "[", 1U) != 0) return -1;
    const char *p = text ? text : "";
    int first = 1;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        uint32_t n = (uint32_t)(p - s);
        char tok[96];
        if (n >= sizeof(tok)) n = sizeof(tok) - 1U;
        memcpy(tok, s, n);
        tok[n] = '\0';
        if (!first && docker_buf_append(out, ",", 1U) != 0) return -1;
        first = 0;
        if (docker_buf_append_json_string(out, tok) != 0) return -1;
    }
    return docker_buf_append(out, "]", 1U);
}

int dk_config_to_json(const docker_config_t *cfg, docker_buf_t *out) {
    if (docker_buf_append_str(out, "{\"architecture\":") != 0) return -1;
    if (docker_buf_append_json_string(out, cfg->arch[0] ? cfg->arch : "amd64") != 0) return -1;
    if (docker_buf_append_str(out, ",\"os\":") != 0) return -1;
    if (docker_buf_append_json_string(out, cfg->os[0] ? cfg->os : "linux") != 0) return -1;
    if (docker_buf_append_str(out, ",\"config\":{\"Env\":[") != 0) return -1;
    for (uint32_t i = 0U; i < cfg->env_count && i < DOCKER_MAX_ENV; ++i) {
        if (i && docker_buf_append(out, ",", 1U) != 0) return -1;
        if (docker_buf_append_json_string(out, cfg->env[i]) != 0) return -1;
    }
    if (docker_buf_append_str(out, "],\"Entrypoint\":") != 0) return -1;
    if (dk_append_json_token_array(out, cfg->entrypoint) != 0) return -1;
    if (docker_buf_append_str(out, ",\"Cmd\":") != 0) return -1;
    if (dk_append_json_token_array(out, cfg->cmd) != 0) return -1;
    if (docker_buf_append_str(out, ",\"WorkingDir\":") != 0) return -1;
    if (docker_buf_append_json_string(out, cfg->workdir[0] ? cfg->workdir : "/") != 0) return -1;
    if (docker_buf_append_str(out, ",\"ExposedPorts\":{") != 0) return -1;
    for (uint32_t i = 0U; i < cfg->port_count && i < DOCKER_MAX_PORTS; ++i) {
        if (i && docker_buf_append(out, ",", 1U) != 0) return -1;
        if (docker_buf_append_json_string(out, cfg->ports[i]) != 0) return -1;
        if (docker_buf_append_str(out, ":{}") != 0) return -1;
    }
    if (docker_buf_append_str(out, "},\"Labels\":{") != 0) return -1;
    for (uint32_t i = 0U; i < cfg->label_count && i < DOCKER_MAX_LABELS; ++i) {
        if (i && docker_buf_append(out, ",", 1U) != 0) return -1;
        const char *lab = cfg->labels[i];
        char key[64];
        uint32_t k = 0U;
        while (lab[k] && lab[k] != '=' && k + 1U < sizeof(key)) {
            key[k] = lab[k];
            k++;
        }
        key[k] = '\0';
        const char *val = (lab[k] == '=') ? lab + k + 1U : "";
        if (docker_buf_append_json_string(out, key) != 0) return -1;
        if (docker_buf_append(out, ":", 1U) != 0) return -1;
        if (docker_buf_append_json_string(out, val) != 0) return -1;
    }
    if (docker_buf_append_str(out, "}}}") != 0) return -1;
    return 0;
}

static int dk_append_outer_bundle(const docker_config_t *cfg,
                                  docker_rootfs_entry_t *entries, uint32_t max,
                                  const char *tag, docker_buf_t *out,
                                  char *err, uint32_t errsz) {
    uint64_t layer_bound = 1024ULL;
    for (uint32_t i = 0U; i < max; ++i) {
        const docker_rootfs_entry_t *e = &entries[i];
        if (!e->used || e->path[0] == '\0') continue;
        if (e->is_dir) {
            layer_bound += 512ULL;
        } else {
            if (e->size > DOCKER_MAX_TAR_BYTES) {
                dk_seterr(err, errsz, "rootfs file too large for bundle");
                return -1;
            }
            layer_bound += 512ULL + (((uint64_t)e->size + 511ULL) / 512ULL) * 512ULL;
        }
    }
    if (layer_bound > DOCKER_MAX_TAR_BYTES) {
        dk_seterr(err, errsz, "rootfs layer exceeds bundle limit");
        return -1;
    }
    docker_buf_t layer;
    uint32_t layer_pages = (uint32_t)((layer_bound + (uint64_t)PAGE_SIZE - 1ULL) /
                                      (uint64_t)PAGE_SIZE);
    if (layer_pages == 0U) layer_pages = 1U;
    if (docker_buf_init(&layer, layer_pages) != 0) {
        dk_seterr(err, errsz, "no contiguous memory for layer tar");
        return -1;
    }
    if (dk_rootfs_build_tar(entries, max, &layer) != 0) {
        docker_buf_free(&layer);
        dk_seterr(err, errsz, "failed to build layer tar");
        return -1;
    }

    char hex[65];
    docker_sha256_hex(layer.base, layer.len, hex);
    char id[24];
    memcpy(id, hex, 12U);
    id[12] = '\0';

    uint32_t cfg_pages = 4U;
    docker_buf_t cfgjson;
    if (docker_buf_init(&cfgjson, cfg_pages) != 0) {
        docker_buf_free(&layer);
        dk_seterr(err, errsz, "no contiguous memory for config json");
        return -1;
    }
    if (dk_config_to_json(cfg, &cfgjson) != 0) {
        docker_buf_free(&cfgjson);
        docker_buf_free(&layer);
        dk_seterr(err, errsz, "config json exceeded buffer");
        return -1;
    }

    char config_path[64];
    char layer_path[64];
    char mstart[64];
    dk_strlcpy(config_path, id, sizeof(config_path));
    dk_strlcat(config_path, "/config.json", sizeof(config_path));
    dk_strlcpy(layer_path, id, sizeof(layer_path));
    dk_strlcat(layer_path, "/layer.tar", sizeof(layer_path));

    docker_buf_t man;
    if (docker_buf_init(&man, 1U) != 0) {
        docker_buf_free(&cfgjson);
        docker_buf_free(&layer);
        dk_seterr(err, errsz, "no contiguous memory for manifest");
        return -1;
    }
    {
        int jrc = 0;
        if (docker_buf_append(&man, "[{\"Config\":", 11U) != 0) jrc = -1;
        if (jrc == 0 && docker_buf_append_json_string(&man, config_path) != 0) jrc = -1;
        if (jrc == 0 && docker_buf_append_str(&man, ",\"RepoTags\":[") != 0) jrc = -1;
        if (jrc == 0 && docker_buf_append_json_string(&man, tag) != 0) jrc = -1;
        if (jrc == 0 && docker_buf_append_str(&man, "],\"Layers\":[") != 0) jrc = -1;
        if (jrc == 0 && docker_buf_append_json_string(&man, layer_path) != 0) jrc = -1;
        if (jrc == 0 && docker_buf_append_str(&man, "]}]") != 0) jrc = -1;
        if (jrc != 0) {
            docker_buf_free(&man);
            docker_buf_free(&cfgjson);
            docker_buf_free(&layer);
            dk_seterr(err, errsz, "manifest json exceeded buffer");
            return -1;
        }
    }
    (void)mstart;

    uint64_t total = 0ULL;
    total += 512ULL + (((uint64_t)cfgjson.len + 511ULL) / 512ULL) * 512ULL;
    total += 512ULL + (((uint64_t)layer.len + 511ULL) / 512ULL) * 512ULL;
    total += 512ULL + (((uint64_t)man.len + 511ULL) / 512ULL) * 512ULL;
    total += 1024ULL;
    if (total > DOCKER_MAX_TAR_BYTES) {
        docker_buf_free(&man);
        docker_buf_free(&cfgjson);
        docker_buf_free(&layer);
        dk_seterr(err, errsz, "image bundle exceeds limit");
        return -1;
    }
    uint32_t pages = (uint32_t)((total + (uint64_t)PAGE_SIZE - 1ULL) / (uint64_t)PAGE_SIZE);
    if (docker_buf_init(out, pages) != 0) {
        docker_buf_free(&man);
        docker_buf_free(&cfgjson);
        docker_buf_free(&layer);
        dk_seterr(err, errsz, "no contiguous memory for image bundle");
        return -1;
    }
    int rc = 0;
    if (rc == 0 && dk_tar_build_entry(out, config_path, cfgjson.base, cfgjson.len, '0', 0644U) != 0)
        rc = -1;
    if (rc == 0 && dk_tar_build_entry(out, layer_path, layer.base, layer.len, '0', 0644U) != 0)
        rc = -1;
    if (rc == 0 && dk_tar_build_entry(out, "manifest.json", man.base, man.len, '0', 0644U) != 0)
        rc = -1;
    if (rc == 0 && dk_tar_finish(out) != 0) rc = -1;
    docker_buf_free(&man);
    docker_buf_free(&cfgjson);
    docker_buf_free(&layer);
    if (rc != 0) {
        docker_buf_free(out);
        dk_seterr(err, errsz, "failed to assemble image bundle");
        return -1;
    }
    return 0;
}

int docker_image_commit(docker_container_t *c, const char *tag,
                        char *err, uint32_t errsz) {
    if (!c || !c->used) { dk_seterr(err, errsz, "container not found"); return -1; }
    if (!tag || !tag[0]) { dk_seterr(err, errsz, "commit requires a tag"); return -1; }
    uint32_t files = 0U, bytes = 0U;
    dk_rootfs_stats(c->rootfs, DOCKER_ROOTFS_MAX_FILES, &files, &bytes);
    if (files == 0U) { dk_seterr(err, errsz, "container has no filesystem"); return -1; }

    docker_config_t cfg = c->cfg;
    dk_config_finalize(&cfg);
    docker_buf_t outer;
    if (dk_append_outer_bundle(&cfg, c->rootfs, DOCKER_ROOTFS_MAX_FILES, tag, &outer,
                               err, errsz) != 0) return -1;
    int idx = docker_image_import_tar(outer.base, outer.len, tag, err, errsz);
    docker_buf_free(&outer);
    return idx;
}

int docker_image_remove(int idx, const char *tag_ref, char *err, uint32_t errsz) {
    (void)tag_ref;
    if (idx < 0 || idx >= (int)DOCKER_MAX_IMAGES || !docker_images[idx].used) {
        dk_seterr(err, errsz, "image not found");
        return -1;
    }
    for (uint32_t i = 0U; i < DOCKER_MAX_CONTAINERS; ++i) {
        if (docker_containers[i].used &&
            (docker_containers[i].image_index == (uint32_t)idx ||
             dk_streq(docker_containers[i].image_id, docker_images[idx].id))) {
            dk_seterr(err, errsz, "image is in use by a container");
            return -1;
        }
    }
    const char *path = docker_images[idx].path;
    luna_stat_t st;
    if (luna_fs_ready && luna_stat_path(path, &st) == 0) {
        if (luna_unlink_path(path) != 0) {
            dk_seterr(err, errsz, "cannot remove image bundle from LUNAFS");
            return -1;
        }
    }
    memset(&docker_images[idx], 0, sizeof(docker_images[idx]));
    dk_recount_images();
    return 0;
}

/* =========================================================================
 * Dockerfile builder (FROM scratch + rootfs instructions)
 * ========================================================================= */

typedef struct {
    docker_rootfs_entry_t *entries;
    uint32_t max;
    docker_config_t cfg;
    char ctx_dir[DOCKER_PATH_MAX];
    int saw_from;
} dk_build_state_t;

static int dk_build_tokens(char *s, char **cursor, char *out, uint32_t cap) {
    (void)s;
    char *p = *cursor;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) { *cursor = p; return 0; }
    uint32_t o = 0U;
    char quote = 0;
    if (*p == '"' || *p == '\'') { quote = *p++; }
    if (quote) {
        while (*p && *p != quote) {
            if (*p == '\\' && p[1] && quote == '"') p++;
            if (o + 1U < cap) out[o++] = *p;
            p++;
        }
        if (*p == quote) p++;
    } else {
        while (*p && *p != ' ' && *p != '\t') {
            if (*p == '\\' && p[1] && p[1] != ' ') p++;
            if (o + 1U < cap) out[o++] = *p;
            p++;
        }
    }
    out[o] = '\0';
    *cursor = p;
    return 1;
}

static char *dk_trim_inplace(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    uint32_t n = dk_strlen(s);
    while (n > 0U && (s[n - 1U] == ' ' || s[n - 1U] == '\t' || s[n - 1U] == '\r'))
        s[--n] = '\0';
    return s;
}

static int dk_octal_parse(const char *s, uint32_t *out) {
    if (!s || !*s) return 0;
    uint32_t v = 0U;
    while (*s) {
        if (*s < '0' || *s > '7') return 0;
        v = (v << 3) | (uint32_t)(*s - '0');
        s++;
    }
    *out = v;
    return 1;
}

static int dk_build_resolve_rootfs(const dk_build_state_t *st, const char *path,
                                   char *out, uint32_t cap) {
    char tmp[192];
    if (path[0] == '/') {
        dk_strlcpy(tmp, path, sizeof(tmp));
    } else {
        const char *wd = st->cfg.workdir[0] ? st->cfg.workdir : "/";
        dk_strlcpy(tmp, wd, sizeof(tmp));
        if (tmp[0] && tmp[dk_strlen(tmp) - 1U] != '/') dk_strlcat(tmp, "/", sizeof(tmp));
        dk_strlcat(tmp, path, sizeof(tmp));
    }
    return dk_path_norm(tmp, out, cap);
}

static int dk_build_read_file(const dk_build_state_t *st, const char *src,
                              docker_buf_t *out, char *err, uint32_t errsz) {
    char lpath[DOCKER_PATH_MAX * 2U];
    if (src[0] == '/') {
        dk_strlcpy(lpath, src, sizeof(lpath));
    } else {
        dk_strlcpy(lpath, st->ctx_dir, sizeof(lpath));
        if (lpath[0] && lpath[dk_strlen(lpath) - 1U] != '/') dk_strlcat(lpath, "/", sizeof(lpath));
        dk_strlcat(lpath, src, sizeof(lpath));
    }
    char lerr[64];
    lerr[0] = '\0';
    if (dk_luna_read_file(lpath, out, DOCKER_MAX_TAR_BYTES, lerr, sizeof(lerr)) == 0) return 0;
    char verr[64];
    verr[0] = '\0';
    if (dk_vfs_read_file(src, out, DOCKER_MAX_TAR_BYTES, verr, sizeof(verr)) == 0) return 0;
    dk_seterr(err, errsz, lerr[0] ? lerr : "context file not found");
    return -1;
}

static int dk_build_copy_file(dk_build_state_t *st, const char *src, const char *dst,
                              char *err, uint32_t errsz) {
    docker_buf_t buf;
    if (dk_build_read_file(st, src, &buf, err, errsz) != 0) return -1;
    char dst_norm[DOCKER_PATH_MAX];
    char dst_tmp[192];
    const char *base = dk_basename_ptr(src);
    uint32_t dst_len = dk_strlen(dst);
    int dir_target = (dst_len > 0U && dst[dst_len - 1U] == '/');
    if (!dir_target) {
        if (dk_build_resolve_rootfs(st, dst, dst_norm, sizeof(dst_norm)) != 0) {
            docker_buf_free(&buf);
            dk_seterr(err, errsz, "invalid COPY destination");
            return -1;
        }
        if (dst_norm[0]) {
            docker_rootfs_entry_t *ex = dk_rootfs_find(st->entries, st->max, dst_norm);
            if (ex && ex->is_dir) dir_target = 1;
        }
    }
    if (dir_target) {
        dk_strlcpy(dst_tmp, dst, sizeof(dst_tmp));
        if (dst_tmp[0] && dst_tmp[dk_strlen(dst_tmp) - 1U] != '/')
            dk_strlcat(dst_tmp, "/", sizeof(dst_tmp));
        dk_strlcat(dst_tmp, base, sizeof(dst_tmp));
        if (dk_build_resolve_rootfs(st, dst_tmp, dst_norm, sizeof(dst_norm)) != 0) {
            docker_buf_free(&buf);
            dk_seterr(err, errsz, "invalid COPY destination");
            return -1;
        }
    }
    if (dst_norm[0] == '\0') {
        dk_strlcpy(dst_norm, base, sizeof(dst_norm));
        if (dk_path_norm(base, dst_norm, sizeof(dst_norm)) != 0) {
            docker_buf_free(&buf);
            dk_seterr(err, errsz, "invalid COPY destination");
            return -1;
        }
    }
    int rc = dk_rootfs_write(st->entries, st->max, dst_norm, buf.base, buf.len, 0755U);
    docker_buf_free(&buf);
    if (rc != 0) dk_seterr(err, errsz, "COPY failed: rootfs is full");
    return rc;
}

static int dk_build_add(dk_build_state_t *st, const char *src, const char *dst,
                        char *err, uint32_t errsz) {
    uint32_t slen = dk_strlen(src);
    if (slen > 4U && dk_streq(src + slen - 4U, ".tar")) {
        docker_buf_t buf;
        if (dk_build_read_file(st, src, &buf, err, errsz) != 0) return -1;
        docker_tar_iter_t it;
        dk_tar_iter_init(&it, buf.base, buf.len);
        docker_tar_entry_t e;
        char dnorm[DOCKER_PATH_MAX];
        if (dk_build_resolve_rootfs(st, dst, dnorm, sizeof(dnorm)) != 0) {
            docker_buf_free(&buf);
            dk_seterr(err, errsz, "invalid ADD destination");
            return -1;
        }
        int extracted = 0;
        int rc = 0;
        while ((rc = dk_tar_iter_next(&it, &e)) == 1) {
            if (e.name[0] == '\0') continue;
            char target[192];
            if (dnorm[0]) {
                dk_strlcpy(target, dnorm, sizeof(target));
                dk_strlcat(target, "/", sizeof(target));
                dk_strlcat(target, e.name, sizeof(target));
            } else {
                dk_strlcpy(target, e.name, sizeof(target));
            }
            if (e.typeflag == '5') {
                if (dk_rootfs_mkdir_p(st->entries, st->max, target) != 0) { rc = -1; break; }
            } else if (e.typeflag == '0' || e.typeflag == '7' || e.typeflag == '\0') {
                if (dk_rootfs_write(st->entries, st->max, target, e.data, e.size, 0644U) != 0) {
                    rc = -1;
                    break;
                }
            }
            extracted = 1;
        }
        docker_buf_free(&buf);
        if (rc == -1) {
            dk_seterr(err, errsz, "ADD tar extraction failed");
            return -1;
        }
        if (extracted) return 0;
        /* Not a tar: fall through and copy as a regular file. */
    }
    return dk_build_copy_file(st, src, dst, err, errsz);
}

static int dk_set_env_entry(docker_config_t *cfg, const char *key, const char *val,
                            char *err, uint32_t errsz) {
    uint32_t klen = dk_strlen(key);
    if (klen == 0U || klen >= sizeof(cfg->env[0])) {
        dk_seterr(err, errsz, "invalid ENV key");
        return -1;
    }
    for (uint32_t i = 0U; i < cfg->env_count && i < DOCKER_MAX_ENV; ++i) {
        if (cfg->env[i][klen] == '=' && dk_streq_n(cfg->env[i], key, klen)) {
            if (dk_strlcpy(cfg->env[i], key, sizeof(cfg->env[i])) != 0) return -1;
            if (dk_strlcat(cfg->env[i], "=", sizeof(cfg->env[i])) != 0) return -1;
            if (dk_strlcat(cfg->env[i], val, sizeof(cfg->env[i])) != 0) {
                dk_seterr(err, errsz, "ENV value too long");
                return -1;
            }
            return 0;
        }
    }
    if (cfg->env_count >= DOCKER_MAX_ENV) {
        dk_seterr(err, errsz, "too many ENV entries");
        return -1;
    }
    char *dst = cfg->env[cfg->env_count];
    dk_strlcpy(dst, key, sizeof(cfg->env[0]));
    if (dk_strlcat(dst, "=", sizeof(cfg->env[0])) != 0 ||
        dk_strlcat(dst, val, sizeof(cfg->env[0])) != 0) {
        dst[0] = '\0';
        dk_seterr(err, errsz, "ENV entry too long");
        return -1;
    }
    cfg->env_count++;
    return 0;
}

static int dk_set_label_entry(docker_config_t *cfg, const char *key, const char *val,
                              char *err, uint32_t errsz) {
    uint32_t klen = dk_strlen(key);
    if (klen == 0U) { dk_seterr(err, errsz, "invalid LABEL key"); return -1; }
    char joined[80];
    dk_strlcpy(joined, key, sizeof(joined));
    if (dk_strlcat(joined, "=", sizeof(joined)) != 0 ||
        dk_strlcat(joined, val, sizeof(joined)) != 0) {
        dk_seterr(err, errsz, "LABEL entry too long");
        return -1;
    }
    if (cfg->label_count >= DOCKER_MAX_LABELS) {
        dk_seterr(err, errsz, "too many LABEL entries");
        return -1;
    }
    dk_strlcpy(cfg->labels[cfg->label_count++], joined, sizeof(cfg->labels[0]));
    return 0;
}

static int dk_build_kv_line(docker_config_t *cfg, char *rest, int is_env,
                            char *err, uint32_t errsz) {
    char *p = rest;
    char tok[160];
    char *save = p;
    if (!dk_build_tokens(p, &save, tok, sizeof(tok))) {
        dk_seterr(err, errsz, "missing key/value");
        return -1;
    }
    int handled = 0;
    while (tok[0]) {
        char *eq = NULL;
        for (char *q = tok; *q; ++q) if (*q == '=') { eq = q; break; }
        if (eq) {
            *eq = '\0';
            const char *val = eq + 1;
            char valbuf[120];
            if (*val == '"' || *val == '\'') {
                char qch = *val++;
                char *vp = valbuf;
                while (*val && *val != qch && (uint32_t)(vp - valbuf) + 1U < sizeof(valbuf))
                    *vp++ = *val++;
                *vp = '\0';
                val = valbuf;
            }
            int rc = is_env ? dk_set_env_entry(cfg, tok, val, err, errsz)
                            : dk_set_label_entry(cfg, tok, val, err, errsz);
            if (rc != 0) return -1;
            handled++;
        } else if (handled == 0) {
            /* Legacy form: ENV KEY VALUE / LABEL KEY VALUE (rest of line). */
            char *rem = dk_trim_inplace(save);
            uint32_t rn = dk_strlen(rem);
            if (rn >= 2U && ((rem[0] == '"' && rem[rn - 1U] == '"') ||
                             (rem[0] == '\'' && rem[rn - 1U] == '\''))) {
                rem[rn - 1U] = '\0';
                rem++;
            }
            int rc = is_env ? dk_set_env_entry(cfg, tok, rem, err, errsz)
                            : dk_set_label_entry(cfg, tok, rem, err, errsz);
            if (rc != 0) return -1;
            return 0;
        } else {
            if (is_env) dk_set_env_entry(cfg, tok, "", err, errsz);
            else dk_set_label_entry(cfg, tok, "", err, errsz);
        }
        if (!dk_build_tokens(save, &save, tok, sizeof(tok))) break;
    }
    if (!handled) {
        dk_seterr(err, errsz, "malformed key/value instruction");
        return -1;
    }
    return 0;
}

static int dk_build_cmd_value(const char *rest, char *out, uint32_t cap) {
    if (rest[0] == '[') {
        const char *end = rest + dk_strlen(rest);
        const char *vend = dkj_skip_value_d(rest, end, 0U);
        if (!vend) return -1;
        return dkj_join_strings(rest, vend, out, cap);
    }
    return dk_strlcpy(out, rest, cap) == 0 ? 0 : -1;
}

static int dk_build_run(dk_build_state_t *st, char *p, char *err, uint32_t errsz) {
    char verb[24];
    char *cur = p;
    if (!dk_build_tokens(cur, &cur, verb, sizeof(verb))) {
        dk_seterr(err, errsz, "RUN requires a command");
        return -1;
    }
    if (dk_ieq(verb, "MKDIR")) {
        char tok[160];
        int any = 0;
        while (dk_build_tokens(cur, &cur, tok, sizeof(tok))) {
            char rpath[DOCKER_PATH_MAX];
            if (dk_build_resolve_rootfs(st, tok, rpath, sizeof(rpath)) != 0) {
                dk_seterr(err, errsz, "RUN MKDIR invalid path");
                return -1;
            }
            if (rpath[0] && dk_rootfs_mkdir_p(st->entries, st->max, rpath) != 0) {
                dk_seterr(err, errsz, "RUN MKDIR failed: rootfs full");
                return -1;
            }
            any = 1;
        }
        if (!any) { dk_seterr(err, errsz, "RUN MKDIR requires a path"); return -1; }
        return 0;
    }
    if (dk_ieq(verb, "COPY")) {
        char src[160], dst[160];
        if (!dk_build_tokens(cur, &cur, src, sizeof(src)) ||
            !dk_build_tokens(cur, &cur, dst, sizeof(dst))) {
            dk_seterr(err, errsz, "RUN COPY requires source and destination");
            return -1;
        }
        return dk_build_copy_file(st, src, dst, err, errsz);
    }
    if (dk_ieq(verb, "RM")) {
        char tok[160];
        int any = 0;
        while (dk_build_tokens(cur, &cur, tok, sizeof(tok))) {
            char rpath[DOCKER_PATH_MAX];
            if (dk_build_resolve_rootfs(st, tok, rpath, sizeof(rpath)) != 0) {
                dk_seterr(err, errsz, "RUN RM invalid path");
                return -1;
            }
            if (rpath[0]) (void)dk_rootfs_remove(st->entries, st->max, rpath);
            any = 1;
        }
        if (!any) { dk_seterr(err, errsz, "RUN RM requires a path"); return -1; }
        return 0;
    }
    if (dk_ieq(verb, "WRITE")) {
        char path[160];
        if (!dk_build_tokens(cur, &cur, path, sizeof(path))) {
            dk_seterr(err, errsz, "RUN WRITE requires a path");
            return -1;
        }
        char rpath[DOCKER_PATH_MAX];
        if (dk_build_resolve_rootfs(st, path, rpath, sizeof(rpath)) != 0 || rpath[0] == '\0') {
            dk_seterr(err, errsz, "RUN WRITE invalid path");
            return -1;
        }
        char *text = dk_trim_inplace(cur);
        char decoded[240];
        uint32_t o = 0U;
        for (const char *t = text; *t && o + 1U < sizeof(decoded); ++t) {
            if (*t == '\\' && t[1]) {
                t++;
                if (*t == 'n') decoded[o++] = '\n';
                else if (*t == 't') decoded[o++] = '\t';
                else if (*t == 'r') decoded[o++] = '\r';
                else if (*t == '\\') decoded[o++] = '\\';
                else decoded[o++] = *t;
            } else {
                decoded[o++] = *t;
            }
        }
        decoded[o] = '\0';
        if (dk_rootfs_write(st->entries, st->max, rpath, (const uint8_t *)decoded, o, 0644U) != 0) {
            dk_seterr(err, errsz, "RUN WRITE failed: rootfs full");
            return -1;
        }
        return 0;
    }
    if (dk_ieq(verb, "CHMOD")) {
        char modetok[16], path[160];
        if (!dk_build_tokens(cur, &cur, modetok, sizeof(modetok)) ||
            !dk_build_tokens(cur, &cur, path, sizeof(path))) {
            dk_seterr(err, errsz, "RUN CHMOD requires mode and path");
            return -1;
        }
        uint32_t mode = 0U;
        if (!dk_octal_parse(modetok, &mode)) {
            dk_seterr(err, errsz, "RUN CHMOD mode is not octal");
            return -1;
        }
        char rpath[DOCKER_PATH_MAX];
        if (dk_build_resolve_rootfs(st, path, rpath, sizeof(rpath)) != 0 || rpath[0] == '\0') {
            dk_seterr(err, errsz, "RUN CHMOD invalid path");
            return -1;
        }
        docker_rootfs_entry_t *e = dk_rootfs_find(st->entries, st->max, rpath);
        if (!e) {
            dk_seterr(err, errsz, "RUN CHMOD target not found");
            return -1;
        }
        e->mode = (uint16_t)(mode & 0777U);
        return 0;
    }
    dk_seterr(err, errsz, "unsupported RUN command (use MKDIR, COPY, RM, WRITE, CHMOD)");
    return -1;
}

static int dk_build_process_line(dk_build_state_t *st, char *line,
                                 char *err, uint32_t errsz) {
    char *p = dk_trim_inplace(line);
    if (!*p || *p == '#') return 0;
    char inst[24];
    uint32_t i = 0U;
    while (*p && *p != ' ' && *p != '\t' && i + 1U < sizeof(inst)) inst[i++] = *p++;
    inst[i] = '\0';
    p = dk_trim_inplace(p);

    if (dk_ieq(inst, "FROM")) {
        if (st->saw_from) {
            dk_seterr(err, errsz, "multi-stage FROM is not supported");
            return -1;
        }
        char tok[64];
        char *cur = p;
        if (!dk_build_tokens(cur, &cur, tok, sizeof(tok))) {
            dk_seterr(err, errsz, "FROM requires an image");
            return -1;
        }
        if (!dk_ieq(tok, "scratch")) {
            dk_seterr(err, errsz, "only FROM scratch is supported");
            return -1;
        }
        st->saw_from = 1;
        return 0;
    }
    if (!st->saw_from) {
        dk_seterr(err, errsz, "Dockerfile must begin with FROM scratch");
        return -1;
    }
    if (dk_ieq(inst, "COPY") || dk_ieq(inst, "ADD")) {
        int is_add = dk_ieq(inst, "ADD");
        char *cur = p;
        char src[160], dst[160], extra[8];
        for (;;) {
            char probe[16];
            char *peek = cur;
            if (!dk_build_tokens(peek, &peek, probe, sizeof(probe))) break;
            if (probe[0] == '-' && probe[1] == '-') { cur = peek; continue; }
            break;
        }
        if (!dk_build_tokens(cur, &cur, src, sizeof(src)) ||
            !dk_build_tokens(cur, &cur, dst, sizeof(dst))) {
            dk_seterr(err, errsz, "COPY/ADD requires source and destination");
            return -1;
        }
        if (dk_build_tokens(cur, &cur, extra, sizeof(extra))) {
            dk_seterr(err, errsz, "COPY/ADD supports exactly one source");
            return -1;
        }
        if (is_add) return dk_build_add(st, src, dst, err, errsz);
        return dk_build_copy_file(st, src, dst, err, errsz);
    }
    if (dk_ieq(inst, "ENV")) {
        return dk_build_kv_line(&st->cfg, p, 1, err, errsz);
    }
    if (dk_ieq(inst, "LABEL")) {
        return dk_build_kv_line(&st->cfg, p, 0, err, errsz);
    }
    if (dk_ieq(inst, "WORKDIR")) {
        char tok[160];
        char *cur = p;
        if (!dk_build_tokens(cur, &cur, tok, sizeof(tok))) {
            dk_seterr(err, errsz, "WORKDIR requires a path");
            return -1;
        }
        char combined[192];
        if (tok[0] == '/') {
            dk_strlcpy(combined, tok, sizeof(combined));
        } else {
            dk_strlcpy(combined, st->cfg.workdir[0] ? st->cfg.workdir : "/", sizeof(combined));
            if (combined[dk_strlen(combined) - 1U] != '/')
                dk_strlcat(combined, "/", sizeof(combined));
            dk_strlcat(combined, tok, sizeof(combined));
        }
        char norm[DOCKER_PATH_MAX];
        if (dk_path_norm(combined, norm, sizeof(norm)) != 0) {
            dk_seterr(err, errsz, "WORKDIR path invalid");
            return -1;
        }
        char wd[48];
        wd[0] = '/';
        if (dk_strlcpy(wd + 1, norm, sizeof(wd) - 1U) != 0) {
            dk_seterr(err, errsz, "WORKDIR path too long");
            return -1;
        }
        dk_strlcpy(st->cfg.workdir, wd, sizeof(st->cfg.workdir));
        if (norm[0] && dk_rootfs_mkdir_p(st->entries, st->max, norm) != 0) {
            dk_seterr(err, errsz, "WORKDIR failed: rootfs full");
            return -1;
        }
        return 0;
    }
    if (dk_ieq(inst, "CMD") || dk_ieq(inst, "ENTRYPOINT")) {
        char value[96];
        if (dk_build_cmd_value(p, value, sizeof(value)) != 0) {
            dk_seterr(err, errsz, "CMD/ENTRYPOINT value malformed or too long");
            return -1;
        }
        if (dk_ieq(inst, "CMD")) dk_strlcpy(st->cfg.cmd, value, sizeof(st->cfg.cmd));
        else dk_strlcpy(st->cfg.entrypoint, value, sizeof(st->cfg.entrypoint));
        return 0;
    }
    if (dk_ieq(inst, "EXPOSE")) {
        char tok[24];
        char *cur = p;
        int any = 0;
        while (dk_build_tokens(cur, &cur, tok, sizeof(tok))) {
            char port[16];
            dk_strlcpy(port, tok, sizeof(port));
            if (!strchr_dk(port, '/')) {
                if (dk_strlcat(port, "/tcp", sizeof(port)) != 0) {
                    dk_seterr(err, errsz, "EXPOSE port too long");
                    return -1;
                }
            }
            if (st->cfg.port_count >= DOCKER_MAX_PORTS) {
                dk_seterr(err, errsz, "too many EXPOSE entries");
                return -1;
            }
            dk_strlcpy(st->cfg.ports[st->cfg.port_count++], port, sizeof(st->cfg.ports[0]));
            any = 1;
        }
        if (!any) { dk_seterr(err, errsz, "EXPOSE requires a port"); return -1; }
        return 0;
    }
    if (dk_ieq(inst, "RUN")) {
        return dk_build_run(st, p, err, errsz);
    }
    dk_seterr(err, errsz, "unsupported Dockerfile instruction");
    return -1;
}

int docker_image_build(const char *tag, const char *dockerfile_path,
                       const char *ctx_dir, char *err, uint32_t errsz) {
    char tagbuf[48];
    if (tag && tag[0]) {
        if (dk_strlcpy(tagbuf, tag, sizeof(tagbuf)) != 0) {
            dk_seterr(err, errsz, "image tag too long");
            return -1;
        }
        if (!strchr_dk(tagbuf, ':')) {
            if (dk_strlcat(tagbuf, ":latest", sizeof(tagbuf)) != 0) {
                dk_seterr(err, errsz, "image tag too long");
                return -1;
            }
        }
    } else {
        dk_strlcpy(tagbuf, "arkm/built:latest", sizeof(tagbuf));
    }

    char dfpath[DOCKER_PATH_MAX];
    if (dockerfile_path && dockerfile_path[0]) {
        if (dockerfile_path[0] == '/') dk_strlcpy(dfpath, dockerfile_path, sizeof(dfpath));
        else { dfpath[0] = '/'; dk_strlcpy(dfpath + 1, dockerfile_path, sizeof(dfpath) - 1U); }
    } else {
        dk_strlcpy(dfpath, "/Dockerfile", sizeof(dfpath));
    }

    char ctx_abs[DOCKER_PATH_MAX];
    if (ctx_dir && ctx_dir[0]) {
        if (ctx_dir[0] == '/') dk_strlcpy(ctx_abs, ctx_dir, sizeof(ctx_abs));
        else { ctx_abs[0] = '/'; dk_strlcpy(ctx_abs + 1, ctx_dir, sizeof(ctx_abs) - 1U); }
    } else {
        dk_strlcpy(ctx_abs, "/", sizeof(ctx_abs));
    }

    docker_buf_t df;
    if (dk_luna_read_file(dfpath, &df, 65536U, err, errsz) != 0) return -1;

    uint32_t ent_pages = 0U;
    docker_rootfs_entry_t *entries = docker_rootfs_alloc(&ent_pages);
    if (!entries) {
        docker_buf_free(&df);
        dk_seterr(err, errsz, "no memory for Dockerfile rootfs");
        return -1;
    }

    dk_build_state_t st;
    memset(&st, 0, sizeof(st));
    st.entries = entries;
    st.max = DOCKER_ROOTFS_MAX_FILES;
    dk_strlcpy(st.ctx_dir, ctx_abs, sizeof(st.ctx_dir));
    dk_strlcpy(st.cfg.arch, "amd64", sizeof(st.cfg.arch));
    dk_strlcpy(st.cfg.os, "linux", sizeof(st.cfg.os));
    dk_strlcpy(st.cfg.workdir, "/", sizeof(st.cfg.workdir));

    int rc = 0;
    uint32_t pos = 0U;
    char logical[256];
    uint32_t llen = 0U;
    int ok = 1;
    while (pos < df.len && ok) {
        char line[220];
        uint32_t len = 0U;
        while (pos < df.len && df.base[pos] != '\n') {
            char c = (char)df.base[pos++];
            if (c == '\r') continue;
            if (len + 1U < sizeof(line)) line[len++] = c;
            else { ok = 0; break; }
        }
        if (pos < df.len && df.base[pos] == '\n') pos++;
        if (!ok) { dk_seterr(err, errsz, "Dockerfile line too long"); break; }
        line[len] = '\0';
        char *trimmed = dk_trim_inplace(line);
        uint32_t tlen = dk_strlen(trimmed);
        if (llen + tlen + 2U >= sizeof(logical)) {
            dk_seterr(err, errsz, "Dockerfile logical line too long");
            ok = 0;
            break;
        }
        memcpy(logical + llen, trimmed, tlen);
        llen += tlen;
        logical[llen] = '\0';
        if (tlen > 0U && trimmed[tlen - 1U] == '\\') {
            logical[--llen] = ' ';
            logical[llen] = '\0';
            continue;
        }
        if (dk_build_process_line(&st, logical, err, errsz) != 0) { ok = 0; break; }
        llen = 0U;
        logical[0] = '\0';
    }
    if (ok && llen > 0U) {
        if (dk_build_process_line(&st, logical, err, errsz) != 0) ok = 0;
    }
    if (ok && !st.saw_from) {
        dk_seterr(err, errsz, "Dockerfile missing FROM scratch");
        ok = 0;
    }
    docker_buf_free(&df);

    if (ok) {
        dk_config_finalize(&st.cfg);
        if (st.cfg.exe[0] == '\0') {
            dk_seterr(err, errsz, "Dockerfile has no CMD or ENTRYPOINT");
            ok = 0;
        } else {
            char exenorm[DOCKER_PATH_MAX];
            if (dk_path_norm(st.cfg.exe, exenorm, sizeof(exenorm)) != 0 || exenorm[0] == '\0') {
                dk_seterr(err, errsz, "entrypoint path invalid");
                ok = 0;
            } else {
                docker_rootfs_entry_t *exe = dk_rootfs_find(entries, DOCKER_ROOTFS_MAX_FILES, exenorm);
                if (!exe || exe->is_dir) {
                    dk_seterr(err, errsz, "entrypoint binary not present in rootfs");
                    ok = 0;
                }
            }
        }
    }

    rc = -1;
    if (ok) {
        docker_buf_t outer;
        if (dk_append_outer_bundle(&st.cfg, entries, DOCKER_ROOTFS_MAX_FILES, tagbuf,
                                   &outer, err, errsz) == 0) {
            rc = docker_image_import_tar(outer.base, outer.len, tagbuf, err, errsz);
            docker_buf_free(&outer);
        }
    }
    docker_rootfs_free(entries, ent_pages);
    return rc;
}
