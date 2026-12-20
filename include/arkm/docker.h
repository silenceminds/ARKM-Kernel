#ifndef ARKM_DOCKER_H
#define ARKM_DOCKER_H

#include "arkm/types.h"

/* -------------------------------------------------------------------------
 * ARKM native Docker-compatible container engine.
 *
 * Images are stored as self-contained bundles in LunaFS
 * (/system/docker/<id>.dkr): a 512-byte ARKMDKR1 header followed by the
 * complete docker-save tar stream. Containers materialize their merged
 * root filesystem from the persisted bundle and execute ARKM Ring-3 ELF
 * binaries inside a real ARKM-X namespace and process.
 * ------------------------------------------------------------------------- */

#define DOCKER_ENGINE_VERSION "1.0.0"
#define DOCKER_API_VERSION    "1.41"

#define DOCKER_MAX_IMAGES          8
#define DOCKER_MAX_CONTAINERS      8
#define DOCKER_ROOTFS_MAX_FILES    48
#define DOCKER_LOG_BYTES           1024
#define DOCKER_MAX_ENV             8
#define DOCKER_MAX_LABELS          8
#define DOCKER_MAX_PORTS           8
#define DOCKER_PATH_MAX            96
#define DOCKER_MAX_LAYERS          8
#define DOCKER_MAX_TAR_BYTES       (512U * 1024U)
#define DOCKER_IMAGE_DIR           "/system/docker"
#define DOCKER_DEFAULT_MEM_PAGES   2048U

#define DOCKER_STATE_CREATED 0U
#define DOCKER_STATE_RUNNING 1U
#define DOCKER_STATE_EXITED  2U
#define DOCKER_STATE_STOPPED 3U

typedef struct {
    char env[DOCKER_MAX_ENV][96];
    uint8_t env_count;
    char labels[DOCKER_MAX_LABELS][80];
    uint8_t label_count;
    char ports[DOCKER_MAX_PORTS][16];
    uint8_t port_count;
    char entrypoint[96];
    char cmd[96];
    char exe[64];
    char workdir[48];
    char arch[16];
    char os[16];
    char layer_ids[DOCKER_MAX_LAYERS][80];
    uint8_t layer_count;
} docker_config_t;

typedef struct {
    uint8_t used;
    char id[24];
    char name[48];
    char alias[48];
    char path[64];
    uint32_t bundle_size;
    uint64_t created_tick;
    docker_config_t cfg;
} docker_image_t;

typedef struct {
    uint8_t used;
    uint8_t is_dir;
    uint16_t mode;
    uint32_t pages;
    uint32_t size;
    uint8_t *data;
    char path[DOCKER_PATH_MAX];
} docker_rootfs_entry_t;

typedef struct {
    uint8_t used;
    uint8_t state;
    char id[16];
    char name[32];
    char image_id[24];
    uint32_t image_index;
    docker_config_t cfg;
    uint32_t ns_id;
    uint32_t pid;
    uint64_t cr3;
    int svc_id;
    int win_id;
    int32_t exit_code;
    uint32_t exit_code_valid;
    uint32_t mem_limit_pages;
    uint64_t created_tick;
    uint64_t started_tick;
    uint64_t finished_tick;
    uint32_t rootfs_file_count;
    uint32_t rootfs_bytes;
    docker_rootfs_entry_t rootfs[DOCKER_ROOTFS_MAX_FILES];
    char log[DOCKER_LOG_BYTES];
    uint32_t log_len;
} docker_container_t;

typedef struct {
    uint8_t *base;
    uint32_t pages;
    uint32_t len;
    uint32_t cap;
    int oom;
} docker_buf_t;

typedef struct {
    const uint8_t *data;
    uint32_t len;
    uint32_t cursor;
    char pending_name[128];
    uint32_t pending_size;
    int has_pending_size;
    int done;
} docker_tar_iter_t;

typedef struct {
    char name[128];
    char typeflag;
    const uint8_t *data;
    uint32_t size;
} docker_tar_entry_t;

typedef struct {
    char config_path[96];
    char repotag[48];
    char layer_paths[DOCKER_MAX_LAYERS][96];
    uint8_t layer_count;
} docker_manifest_t;

/* Engine tables (defined in docker/docker.c). */
extern docker_image_t docker_images[DOCKER_MAX_IMAGES];
extern docker_container_t docker_containers[DOCKER_MAX_CONTAINERS];
extern uint32_t docker_image_count;
extern uint32_t docker_container_count;

/* Public entry points. */
void docker_init(void);
void docker_tick(void);
int docker_self_test(void);
int docker_shell_command(const char *args);

/* Small freestanding helpers (docker/docker_core.c). */
uint32_t dk_strlen(const char *s);
int dk_streq(const char *a, const char *b);
int dk_streq_n(const char *a, const char *b, uint32_t n);
const char *strchr_dk(const char *s, char c);
int dk_starts_with(const char *s, const char *prefix);
int dk_ieq_n(const char *a, const char *b, uint32_t n);
int dk_strlcpy(char *dst, const char *src, uint32_t cap);
int dk_strlcat(char *dst, const char *src, uint32_t cap);
void dk_seterr(char *err, uint32_t errsz, const char *msg);
int dk_parse_u32(const char *s, uint32_t *out);
int dk_ieq(const char *a, const char *b);
const char *dk_skip_ws(const char *p);

/* PMM-backed byte buffers. */
int docker_buf_init(docker_buf_t *b, uint32_t pages);
void docker_buf_free(docker_buf_t *b);
int docker_buf_append(docker_buf_t *b, const void *src, uint32_t len);
int docker_buf_append_zero(docker_buf_t *b, uint32_t len);
int docker_buf_append_str(docker_buf_t *b, const char *s);
int docker_buf_append_u32(docker_buf_t *b, uint32_t v);
int docker_buf_append_json_string(docker_buf_t *b, const char *s);

/* SHA-256. */
void docker_sha256(const void *data, uint32_t len, uint8_t out[32]);
void docker_sha256_hex(const void *data, uint32_t len, char out[65]);

/* Tar reader/writer. */
void dk_tar_iter_init(docker_tar_iter_t *it, const uint8_t *tar, uint32_t len);
int dk_tar_iter_next(docker_tar_iter_t *it, docker_tar_entry_t *out);
int dk_tar_find(const uint8_t *tar, uint32_t len, const char *name,
                const uint8_t **out_data, uint32_t *out_size);
int dk_tar_build_entry(docker_buf_t *out, const char *name, const uint8_t *data,
                       uint32_t size, char typeflag, uint32_t mode);
int dk_tar_finish(docker_buf_t *out);

/* Root filesystem helpers. */
int dk_path_norm(const char *in, char *out, uint32_t cap);
docker_rootfs_entry_t *dk_rootfs_find(docker_rootfs_entry_t *entries, uint32_t max,
                                      const char *path);
void dk_rootfs_clear(docker_rootfs_entry_t *entries, uint32_t max);
int dk_rootfs_mkdir_p(docker_rootfs_entry_t *entries, uint32_t max, const char *path);
int dk_rootfs_write(docker_rootfs_entry_t *entries, uint32_t max, const char *path,
                    const uint8_t *data, uint32_t size, uint16_t mode);
int dk_rootfs_remove(docker_rootfs_entry_t *entries, uint32_t max, const char *path);
int dk_rootfs_whiteout(docker_rootfs_entry_t *entries, uint32_t max, const char *path);
int dk_rootfs_extract_tar(docker_rootfs_entry_t *entries, uint32_t max,
                          const uint8_t *tar, uint32_t len);
int dk_rootfs_build_tar(docker_rootfs_entry_t *entries, uint32_t max,
                        docker_buf_t *out);
void dk_rootfs_stats(docker_rootfs_entry_t *entries, uint32_t max,
                     uint32_t *out_files, uint32_t *out_bytes);

/* Image metadata (docker/docker_image.c). */
int dk_parse_manifest(const uint8_t *tar, uint32_t len, docker_manifest_t *out,
                      char *err, uint32_t errsz);
int dk_parse_config(const uint8_t *tar, uint32_t len, const char *config_path,
                    docker_config_t *out, char *err, uint32_t errsz);
void dk_config_finalize(docker_config_t *cfg);
int dk_config_to_json(const docker_config_t *cfg, docker_buf_t *out);
int dk_manifest_to_config(const uint8_t *tar, uint32_t len, docker_manifest_t *man,
                          docker_config_t *cfg, char *err, uint32_t errsz);
int dk_extract_image_rootfs(int imgidx, docker_rootfs_entry_t *entries, uint32_t max,
                            char *err, uint32_t errsz);
int dk_extract_image_layers(docker_rootfs_entry_t *entries, uint32_t max,
                            const uint8_t *tar, uint32_t len,
                            const docker_manifest_t *man, char *err, uint32_t errsz);

/* PMM-backed rootfs tables and FAT32/VFS file reads (docker/docker_image.c). */
docker_rootfs_entry_t *docker_rootfs_alloc(uint32_t *out_pages);
void docker_rootfs_free(docker_rootfs_entry_t *entries, uint32_t pages);
int dk_vfs_read_file(const char *path, docker_buf_t *out, uint32_t max_bytes,
                     char *err, uint32_t errsz);

/* LunaFS bundle persistence (docker/docker_core.c). */
const char *dk_image_path_for_id(const char *id, char *out, uint32_t cap);
int dk_write_bundle(const char *id, const char *name, const uint8_t *tar,
                    uint32_t tar_len, char *err, uint32_t errsz);
int dk_read_bundle(const char *path, docker_buf_t *out, uint32_t *out_tar_len,
                   char *out_id, uint32_t id_cap, char *out_name, uint32_t name_cap,
                   char *err, uint32_t errsz);
int dk_luna_read_file(const char *path, docker_buf_t *out, uint32_t max_bytes,
                      char *err, uint32_t errsz);
int dk_luna_write_file(const char *path, const uint8_t *data, uint32_t len,
                       char *err, uint32_t errsz);

/* Image operations (docker/docker_image.c). */
int docker_image_import_tar(const uint8_t *tar, uint32_t tar_len,
                            const char *override_tag, char *err, uint32_t errsz);
int docker_image_load_luna(const char *path, char *err, uint32_t errsz);
int docker_image_load_vfs(const char *path, char *err, uint32_t errsz);
int docker_image_build(const char *tag, const char *dockerfile_path,
                       const char *ctx_dir, char *err, uint32_t errsz);
int docker_image_commit(docker_container_t *c, const char *tag,
                        char *err, uint32_t errsz);
int docker_image_remove(int idx, const char *tag_ref, char *err, uint32_t errsz);
int docker_image_config_from_bundle(int imgidx, docker_config_t *out,
                                    char *err, uint32_t errsz);
int docker_container_extract_image(int imgidx, docker_rootfs_entry_t *entries,
                                   uint32_t max, docker_config_t *out_cfg,
                                   char *err, uint32_t errsz);

/* Engine helpers (docker/docker.c). */
int docker_find_image(const char *ref);
int docker_find_container(const char *ref);
void docker_container_log(docker_container_t *c, const char *text);
void docker_container_log_value(docker_container_t *c, const char *label, uint32_t value);
int docker_create_container(const char *image_ref, const char *name,
                            const char *cmd_override, char *err, uint32_t errsz);
int docker_start_container(docker_container_t *c, char *err, uint32_t errsz);
int docker_stop_container(docker_container_t *c, int kill, char *err, uint32_t errsz);
void docker_sync_container(docker_container_t *c);

#endif /* ARKM_DOCKER_H */
