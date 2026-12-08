/*
 * storage.c — INI parser, CRUD, and key I/O.
 *
 * Compiled on BOTH device and simulator.
 * All I/O uses standard C stdio (fopen/fgets/fclose/fprintf/fread/fwrite).
 * After storage_platform_init() the VFS (LittleFS or host FS) presents the
 * mount point as a normal directory to the C runtime.
 */

#include "storage.h"
#include "storage_cred.h"
#include "storage_kv.h"
#include "storage_priv.h"
#include "keystore.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#ifdef _WIN32
#include <io.h>              /* _findfirst/_findnext for the host sim */
#else
#include <dirent.h>          /* device (newlib) + POSIX sim; not msvcrt */
#endif

static const char *TAG = "storage";

static void profiles_path(char *buf, size_t bufsz)
{
    snprintf(buf, bufsz, "%s/profiles.ini", storage_platform_mount_point());
}

static void key_path(const char *key_id, char *buf, size_t bufsz)
{
    snprintf(buf, bufsz, "%s/keys/%s.pem",
             storage_platform_mount_point(), key_id);
}

/* Path-safety gate for every key id that reaches a filename — see the
 * rationale in storage_priv.h. Lives here rather than in keystore.c because
 * the vault is strippable (keystore_stub.c) and these checks are not. */
bool storage_key_id_ok(const char *key_id)
{
    if (!key_id || !key_id[0]) return false;
    if (strlen(key_id) >= STORAGE_KEY_ID_LEN) return false;
    return strpbrk(key_id, "/\\:") == NULL;
}

/* Remove trailing \r, \n, space in place */
static void rtrim(char *s)
{
    size_t len = strlen(s);
    while (len > 0 &&
           (s[len-1] == '\r' || s[len-1] == '\n' || s[len-1] == ' '))
        s[--len] = '\0';
}

/* Extract section name from "[section]" into dst[dstsz].
 * Returns 1 on success, 0 if not a section header. */
static int parse_section(const char *line, char *dst, size_t dstsz)
{
    if (line[0] != '[') return 0;
    const char *end = strchr(line + 1, ']');
    if (!end) return 0;
    size_t len = (size_t)(end - (line + 1));
    if (len == 0 || len >= dstsz) return 0;
    memcpy(dst, line + 1, len);
    dst[len] = '\0';
    return 1;
}

/* Bounded string copy: truncates silently, always NUL-terminates. */
static void copy_str(char *dst, size_t dstsz, const char *src)
{
    size_t n = strnlen(src, dstsz - 1);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static const char *const ECHO_NAMES[] = { "off", "adaptive", "always" };

const char *storage_echo_name(uint8_t echo)
{
    return echo <= STORAGE_ECHO_ALWAYS ? ECHO_NAMES[echo] : ECHO_NAMES[0];
}

uint8_t storage_echo_parse(const char *s)
{
    for (int i = 0; i <= STORAGE_ECHO_ALWAYS; i++)
        if (strcmp(s, ECHO_NAMES[i]) == 0) return (uint8_t)i;
    return STORAGE_ECHO_OFF;
}

/* Split "key=value" line into key and val strings, truncating each to its
 * buffer size. Returns 1 on success, 0 if no '=' found. */
static int parse_kv(const char *line, char *key, size_t keysz,
                    char *val, size_t valsz)
{
    const char *eq = strchr(line, '=');
    if (!eq) return 0;
    size_t klen = (size_t)(eq - line);
    if (klen >= keysz) klen = keysz - 1;
    memcpy(key, line, klen);
    key[klen] = '\0';
    snprintf(val, valsz, "%s", eq + 1);
    return 1;
}

/* Atomic file replace; declared for other modules in storage_kv.h. */
FILE *storage_atomic_open(storage_atomic_file_t *af, const char *path)
{
    af->f = NULL;
    /* A truncated path would make tmp and dst name different files and
     * the close rename onto the wrong one — refuse instead. */
    if (snprintf(af->dst, sizeof(af->dst), "%s", path)
            >= (int)sizeof(af->dst) ||
        snprintf(af->tmp, sizeof(af->tmp), "%s.tmp", path)
            >= (int)sizeof(af->tmp)) {
        ESP_LOGE(TAG, "Path too long: '%s'", path);
        return NULL;
    }
    af->f = fopen(af->tmp, "w");
    if (!af->f)
        ESP_LOGE(TAG, "Cannot open '%s' for write: errno=%d", af->tmp, errno);
    return af->f;
}

esp_err_t storage_atomic_close(storage_atomic_file_t *af)
{
    if (!af->f) return ESP_FAIL;       /* tolerate a failed open */
    if (fclose(af->f) != 0) {
        remove(af->tmp);
        return ESP_FAIL;
    }
    /* Try an atomic replace first. On LittleFS, rename() clobbers the
     * destination in one step. The old file is never absent, so there is
     * no power-loss window that could lose known_hosts.ini. Only if
     * rename() refuses to overwrite (Windows/sim) do we remove-then-rename. */
    if (rename(af->tmp, af->dst) == 0)
        return ESP_OK;
    remove(af->dst);
    if (rename(af->tmp, af->dst) != 0) {
        ESP_LOGE(TAG, "rename '%s' -> '%s' failed: errno=%d",
                 af->tmp, af->dst, errno);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t storage_init(void)
{
    esp_err_t ret = storage_platform_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Platform init failed: %d", ret);
        return ret;
    }
    ESP_LOGI(TAG, "Storage ready at '%s'", storage_platform_mount_point());
    return ESP_OK;
}

esp_err_t storage_load_profiles(conn_profile_t *out, int *count, int max)
{
    if (!out || !count || max <= 0) return ESP_ERR_INVALID_ARG;
    *count = 0;

    char path[STORAGE_PATH_CAPACITY(128)];
    profiles_path(path, sizeof(path));

    FILE *f = fopen(path, "r");
    if (!f) {
        ESP_LOGW(TAG, "profiles.ini not found at '%s' (first boot?)", path);
        return ESP_OK;   /* absent file is not an error */
    }

    char line[256];
    int  cur_idx = -1;

    while (fgets(line, sizeof(line), f)) {
        rtrim(line);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';')
            continue;

        char section[32];
        if (parse_section(line, section, sizeof(section))) {
            if (*count >= max) {
                ESP_LOGW(TAG, "Max profiles (%d) reached, skipping [%s]",
                         max, section);
                cur_idx = -1;
                continue;
            }
            cur_idx = *count;
            memset(&out[cur_idx], 0, sizeof(conn_profile_t));
            snprintf(out[cur_idx].name, sizeof(out[cur_idx].name), "%s", section);
            out[cur_idx].port = 22;
            (*count)++;
            continue;
        }

        if (cur_idx < 0) continue;

        char key[32], val[224];
        if (!parse_kv(line, key, sizeof(key), val, sizeof(val))) continue;

        conn_profile_t *p = &out[cur_idx];

        if (strcmp(key, "host") == 0) {
            copy_str(p->host, sizeof(p->host), val);
        } else if (strcmp(key, "port") == 0) {
            int v = atoi(val);
            p->port = (v > 0 && v <= 65535) ? (uint16_t)v : 22;
        } else if (strcmp(key, "user") == 0) {
            copy_str(p->user, sizeof(p->user), val);
        } else if (strcmp(key, "auth") == 0) {
            p->auth = (strcmp(val, "key") == 0)
                      ? STORAGE_AUTH_KEY : STORAGE_AUTH_PASSWORD;
        } else if (strcmp(key, "password") == 0) {
            copy_str(p->password, sizeof(p->password), val);
        } else if (strcmp(key, "key_id") == 0) {
            copy_str(p->key_id, sizeof(p->key_id), val);
        } else if (strcmp(key, "transport") == 0) {
            p->transport = strcmp(val, "mosh") == 0 ? STORAGE_TRANSPORT_MOSH
                                                    : STORAGE_TRANSPORT_SSH;
        } else if (strcmp(key, "mosh_predict") == 0) {
            p->mosh_echo = storage_echo_parse(val);
        }
        /* Unknown keys silently ignored for forward compatibility */
    }

    fclose(f);

    /* Secrets-under-MK: rows carrying the @bundle marker come back
     * hydrated whenever the store is open — callers never notice the
     * split. Plaintext-era rows keep their ini value untouched; a marker
     * with no bundle entry (edited by hand) degrades to empty. */
    if (keystore_state() == KEYSTORE_UNLOCKED) {
        char skey[48], val[sizeof(out->password)];
        for (int i = 0; i < *count; i++) {
            if (strcmp(out[i].password, STORAGE_PW_BUNDLED) != 0) continue;
            snprintf(skey, sizeof(skey), "profile:%s", out[i].name);
            if (keystore_secret_get(skey, val, sizeof(val)) == ESP_OK)
                snprintf(out[i].password, sizeof(out[i].password), "%s", val);
            else
                out[i].password[0] = '\0';
        }
        keystore_wipe(val, sizeof(val));
    }

    ESP_LOGI(TAG, "Loaded %d profile(s) from '%s'", *count, path);
    return ESP_OK;
}

static const char *const OWNED_KEYS[] = {
    "host", "port", "user", "auth", "key_id", "password", "transport",
    "mosh_predict",
};

#define COMMAND_KEY "command"

bool storage_command_valid(const char *s)
{
    if (!s) return false;
    size_t n = 0;
    for (; s[n]; n++)
        if ((unsigned char)s[n] < 0x20 || s[n] == 0x7f) return false;
    return n < STORAGE_COMMAND_MAX;
}

esp_err_t storage_profile_command(const char *name, char *out, size_t cap)
{
    if (!name || !out || !cap) return ESP_ERR_INVALID_ARG;
    out[0] = '\0';
    char path[STORAGE_PATH_CAPACITY(128)];
    profiles_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return ESP_ERR_NOT_FOUND;

    char line[256], section[32], key[32], val[224];
    bool in = false, seen = false;
    while (fgets(line, sizeof(line), f)) {
        rtrim(line);
        if (line[0] == '#' || line[0] == ';') continue;
        if (parse_section(line, section, sizeof(section))) {
            in = strcmp(section, name) == 0;
            seen |= in;
        } else if (in && parse_kv(line, key, sizeof(key), val, sizeof(val)) &&
                   strcmp(key, COMMAND_KEY) == 0 && storage_command_valid(val)) {
            copy_str(out, cap, val);
        }
    }
    fclose(f);
    return seen ? ESP_OK : ESP_ERR_NOT_FOUND;
}

/* Copy the keys of section @p name in @p old that the struct does not
 * hold, except @p skip (NULL = none). A renamed profile passes its old
 * name. */
static void copy_foreign_keys(FILE *old, const char *name, const char *skip,
                              FILE *out)
{
    if (!old) return;
    rewind(old);
    char line[256], section[32], key[32], val[224];
    bool in = false;
    while (fgets(line, sizeof(line), old)) {
        const bool whole = strchr(line, '\n') || feof(old);
        rtrim(line);
        if (line[0] == '#' || line[0] == ';') {
            /* a comment: the load skips it, so the save drops it */
        } else if (parse_section(line, section, sizeof(section))) {
            in = strcmp(section, name) == 0;
        } else if (in && whole &&
                   parse_kv(line, key, sizeof(key), val, sizeof(val))) {
            bool owned = false;
            for (size_t k = 0; k < sizeof(OWNED_KEYS) / sizeof(OWNED_KEYS[0]); k++)
                if (strcmp(key, OWNED_KEYS[k]) == 0) owned = true;
            if (skip && strcmp(key, skip) == 0) owned = true;
            if (!owned) fprintf(out, "%s=%s\n", key, val);
        }
        if (!whole) {                   /* drop the rest of an overlong line */
            int c;
            while ((c = fgetc(old)) != EOF && c != '\n') {}
        }
    }
    keystore_wipe(line, sizeof(line));
    keystore_wipe(val, sizeof(val));
}

/* A row with its bit in @p bundled gets the @bundle marker instead of its
 * password. The diverting save writes straight from the caller's array,
 * with no staging copy. Row @p slot takes its other keys from section
 * @p prev_name, and its command from @p command; NULL skips each. */
static esp_err_t profiles_write(const conn_profile_t *profiles, int count,
                                uint32_t bundled, int slot,
                                const char *prev_name, const char *command)
{
    if (!profiles && count > 0) return ESP_ERR_INVALID_ARG;

    char path[STORAGE_PATH_CAPACITY(128)];
    profiles_path(path, sizeof(path));

    storage_atomic_file_t af;
    FILE *f = storage_atomic_open(&af, path);
    if (!f) return ESP_FAIL;
    FILE *old = fopen(path, "r");

    for (int i = 0; i < count; i++) {
        const conn_profile_t *p = &profiles[i];
        const char *pw = (bundled >> i) & 1u ? STORAGE_PW_BUNDLED
                                             : p->password;
        fprintf(f, "[%s]\n", p->name);
        fprintf(f, "host=%s\n", p->host);
        fprintf(f, "port=%u\n", (unsigned)p->port);
        fprintf(f, "user=%s\n", p->user);
        fprintf(f, "auth=%s\n",
                p->auth == STORAGE_AUTH_KEY ? "key" : "password");
        if (p->auth == STORAGE_AUTH_KEY) {
            fprintf(f, "key_id=%s\n", p->key_id);
            /* password doubles as the key passphrase — dropping it here
             * silently breaks auth with encrypted keys on next boot. */
            if (pw[0])
                fprintf(f, "password=%s\n", pw);
        } else {
            fprintf(f, "password=%s\n", pw);
        }
        if (p->transport == STORAGE_TRANSPORT_MOSH)
            fprintf(f, "transport=mosh\n");
        if (p->mosh_echo != STORAGE_ECHO_OFF)
            fprintf(f, "mosh_predict=%s\n", storage_echo_name(p->mosh_echo));
        const bool edit = i == slot;
        if (edit && command && command[0])
            fprintf(f, COMMAND_KEY "=%s\n", command);
        copy_foreign_keys(old, edit && prev_name ? prev_name : p->name,
                          edit && command ? COMMAND_KEY : NULL, f);
        fprintf(f, "\n");
    }
    if (old) fclose(old);

    if (storage_atomic_close(&af) != ESP_OK) return ESP_FAIL;
    ESP_LOGI(TAG, "Saved %d profile(s) to '%s'", count, path);
    return ESP_OK;
}

esp_err_t storage_profiles_write_raw(const conn_profile_t *profiles, int count)
{
    return profiles_write(profiles, count, 0, -1, NULL, NULL);
}

storage_cred_scratch_t *storage_cred_scratch(void)
{
    static storage_cred_scratch_t s;    /* .bss, internal SRAM */
    return &s;
}

conn_profile_t *storage_profile_set_alloc(void)
{
    return heap_caps_calloc(STORAGE_MAX_PROFILES, sizeof(conn_profile_t),
                            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void storage_profile_set_free(conn_profile_t *set)
{
    if (!set) return;
    keystore_wipe(set, STORAGE_MAX_PROFILES * sizeof(*set));
    heap_caps_free(set);
}

_Static_assert(STORAGE_MAX_PROFILES <= 32 && STORAGE_WIFI_MAX <= 32,
               "the save layer's diverted-row mask is a uint32_t");

esp_err_t storage_save_profiles(const conn_profile_t *profiles, int count)
{
    return storage_save_profiles_renamed(profiles, count, -1, NULL);
}

esp_err_t storage_save_profiles_renamed(const conn_profile_t *profiles, int count,
                                        int slot, const char *prev_name)
{
    return storage_save_profile_edit(profiles, count, slot, prev_name, NULL);
}

static void known_hosts_prune(const conn_profile_t *profiles, int count);
static esp_err_t profiles_save(const conn_profile_t *profiles, int count,
                               int slot, const char *prev_name,
                               const char *command);

/* Every profile save ends here. A deleted profile, or an edited host or
 * port, leaves a pin no profile targets. The prune drops it. */
esp_err_t storage_save_profile_edit(const conn_profile_t *profiles, int count,
                                    int slot, const char *prev_name,
                                    const char *command)
{
    const esp_err_t e = profiles_save(profiles, count, slot, prev_name, command);
    if (e == ESP_OK)
        known_hosts_prune(profiles, count > STORAGE_MAX_PROFILES
                                        ? STORAGE_MAX_PROFILES : count);
    return e;
}

static esp_err_t profiles_save(const conn_profile_t *profiles, int count,
                               int slot, const char *prev_name,
                               const char *command)
{
    if (command && !storage_command_valid(command)) return ESP_ERR_INVALID_ARG;
    /* Secrets-under-MK: with an UNLOCKED store, passwords divert into the
     * wrapped bundle, and the ini keeps metadata only. keystore_secrets_prune()
     * then drops any stale bundle entry (a deleted or renamed profile) not
     * in the saved list. With the store locked or absent, storage writes
     * plaintext as before, and the next unlock adopts it (ks_adopt_secrets). */
    if (keystore_state() != KEYSTORE_UNLOCKED)
        return profiles_write(profiles, count, 0, slot, prev_name, command);

    const char *names[STORAGE_MAX_PROFILES];
    int n = count > STORAGE_MAX_PROFILES ? STORAGE_MAX_PROFILES : count;
    uint32_t bundled = 0;

    char skey[48];
    for (int i = 0; i < n; i++) {
        names[i] = profiles[i].name;
        if (!profiles[i].password[0] ||
            strcmp(profiles[i].password, STORAGE_PW_BUNDLED) == 0)
            continue;
        snprintf(skey, sizeof(skey), "profile:%s", profiles[i].name);
        if (keystore_secret_set(skey, profiles[i].password) == ESP_OK)
            bundled |= 1u << i;             /* diverted ≠ genuinely empty */
        /* set failure: leave the password in the ini — never drop it */
    }
    keystore_secrets_prune("profile:", names, n);
    return profiles_write(profiles, n, bundled, slot, prev_name, command);
}

/* WiFi profiles — wifi.ini:
 *
 *   [net0]
 *   ssid=HomeAP
 *   password=secret
 *
 * Section names are labels only; file order = connect-preference order. */

static void wifi_path(char *buf, size_t bufsz)
{
    snprintf(buf, bufsz, "%s/wifi.ini", storage_platform_mount_point());
}

esp_err_t storage_wifi_load(wifi_profile_t *out, int *count, int max)
{
    if (!out || !count || max <= 0) return ESP_ERR_INVALID_ARG;
    *count = 0;

    char path[STORAGE_PATH_CAPACITY(128)];
    wifi_path(path, sizeof(path));

    FILE *f = fopen(path, "r");
    if (!f) {
        ESP_LOGW(TAG, "wifi.ini not found at '%s'", path);
        return ESP_OK;
    }

    char line[256];
    int  cur = -1;

    while (fgets(line, sizeof(line), f)) {
        rtrim(line);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';')
            continue;

        char section[32];
        if (parse_section(line, section, sizeof(section))) {
            if (*count >= max) { cur = -1; continue; }
            cur = *count;
            memset(&out[cur], 0, sizeof(wifi_profile_t));
            (*count)++;
            continue;
        }
        if (cur < 0) continue;

        char key[32], val[224];
        if (!parse_kv(line, key, sizeof(key), val, sizeof(val))) continue;

        if (strcmp(key, "ssid") == 0)
            copy_str(out[cur].ssid, sizeof(out[cur].ssid), val);
        else if (strcmp(key, "password") == 0)
            copy_str(out[cur].password, sizeof(out[cur].password), val);
    }

    fclose(f);

    /* Drop entries that never got an ssid */
    int w = 0;
    for (int i = 0; i < *count; i++) {
        if (out[i].ssid[0] != '\0') {
            if (w != i) out[w] = out[i];
            w++;
        }
    }
    *count = w;

    /* Hydrate diverted PSKs from the bundle (see storage_load_profiles). */
    if (keystore_state() == KEYSTORE_UNLOCKED) {
        char skey[48], val[sizeof(out->password)];
        for (int i = 0; i < *count; i++) {
            if (strcmp(out[i].password, STORAGE_PW_BUNDLED) != 0) continue;
            snprintf(skey, sizeof(skey), "wifi:%s", out[i].ssid);
            if (keystore_secret_get(skey, val, sizeof(val)) == ESP_OK)
                snprintf(out[i].password, sizeof(out[i].password), "%s", val);
            else
                out[i].password[0] = '\0';
        }
        keystore_wipe(val, sizeof(val));
    }

    ESP_LOGI(TAG, "Loaded %d WiFi profile(s)", *count);
    return ESP_OK;
}

static esp_err_t wifi_write(const wifi_profile_t *profiles, int count,
                            uint32_t bundled)
{
    if (!profiles && count > 0) return ESP_ERR_INVALID_ARG;

    char path[STORAGE_PATH_CAPACITY(128)];
    wifi_path(path, sizeof(path));

    storage_atomic_file_t af;
    FILE *f = storage_atomic_open(&af, path);
    if (!f) return ESP_FAIL;

    for (int i = 0; i < count; i++) {
        fprintf(f, "[net%d]\n", i);
        fprintf(f, "ssid=%s\n", profiles[i].ssid);
        fprintf(f, "password=%s\n", (bundled >> i) & 1u
                                        ? STORAGE_PW_BUNDLED
                                        : profiles[i].password);
        fprintf(f, "\n");
    }

    if (storage_atomic_close(&af) != ESP_OK) return ESP_FAIL;
    ESP_LOGI(TAG, "Saved %d WiFi profile(s)", count);
    return ESP_OK;
}

esp_err_t storage_wifi_write_raw(const wifi_profile_t *profiles, int count)
{
    return wifi_write(profiles, count, 0);
}

esp_err_t storage_wifi_save(const wifi_profile_t *profiles, int count)
{
    /* Same diversion as storage_save_profiles: PSKs (pre-shared keys) ride
     * the bundle under "wifi:<ssid>" while the store is open. */
    if (keystore_state() != KEYSTORE_UNLOCKED)
        return storage_wifi_write_raw(profiles, count);

    const char *names[STORAGE_WIFI_MAX];
    int n = count > STORAGE_WIFI_MAX ? STORAGE_WIFI_MAX : count;
    uint32_t bundled = 0;

    char skey[48];
    for (int i = 0; i < n; i++) {
        names[i] = profiles[i].ssid;
        if (!profiles[i].password[0] ||
            strcmp(profiles[i].password, STORAGE_PW_BUNDLED) == 0)
            continue;
        snprintf(skey, sizeof(skey), "wifi:%s", profiles[i].ssid);
        if (keystore_secret_set(skey, profiles[i].password) == ESP_OK)
            bundled |= 1u << i;
    }
    keystore_secrets_prune("wifi:", names, n);
    return wifi_write(profiles, n, bundled);
}

/* Any non-empty plaintext password= left in either ini? (Raw scan — the
 * bundle-adoption trigger; see ks_adopt_secrets in keystore.c.) */
static bool ini_has_plaintext_password(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[256];
    bool found = false;
    while (!found && fgets(line, sizeof(line), f)) {
        rtrim(line);
        char key[32], val[224];
        if (!parse_kv(line, key, sizeof(key), val, sizeof(val))) continue;
        if (strcmp(key, "password") == 0 && val[0] &&
            strcmp(val, STORAGE_PW_BUNDLED) != 0)   /* marker ≠ plaintext */
            found = true;
    }
    fclose(f);
    return found;
}

bool storage_secrets_pending(void)
{
    char path[STORAGE_PATH_CAPACITY(128)];
    profiles_path(path, sizeof(path));
    if (ini_has_plaintext_password(path)) return true;
    wifi_path(path, sizeof(path));
    return ini_has_plaintext_password(path);
}

/* Numeric accept-range: explicit min/max, or the type width. */
static void kv_range(const storage_kv_field_t *fd, uint32_t *lo, uint32_t *hi)
{
    *lo = fd->min;
    *hi = fd->max;
    if (fd->min == 0 && fd->max == 0) {
        switch (fd->type) {
        case STORAGE_KV_U8:  *hi = UINT8_MAX;  break;
        case STORAGE_KV_U16: *hi = UINT16_MAX; break;
        default:             *hi = UINT32_MAX; break;
        }
    }
}

esp_err_t storage_kv_load(const char *filename, const char *section,
                          const storage_kv_field_t *fields, void *obj)
{
    if (!filename || !fields || !obj) return ESP_ERR_INVALID_ARG;
    if (section && strlen(section) >= STORAGE_KV_KEY_MAX)
        return ESP_ERR_INVALID_ARG;

    char path[STORAGE_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s",
             storage_platform_mount_point(), filename);

    FILE *f = fopen(path, "r");
    if (!f) return ESP_ERR_NOT_FOUND;   /* first boot — caller's defaults */

    bool in_section = (section == NULL);   /* flat mode: the whole file */
    bool seen       = (section == NULL);
    bool in_long    = false;               /* discarding an overlong line */

    char line[STORAGE_KV_LINE_MAX];
    while (fgets(line, sizeof(line), f)) {
        bool split = (strchr(line, '\n') == NULL && !feof(f));
        bool tail  = in_long;
        in_long = split;
        if (tail || split) continue;       /* overlong lines are invalid */
        rtrim(line);
        if (line[0] == '[') {
            if (!section) continue;        /* flat mode ignores headers */
            char name[STORAGE_KV_KEY_MAX];
            in_section = parse_section(line, name, sizeof(name)) &&
                         strcmp(name, section) == 0;
            if (in_section) seen = true;
            continue;
        }
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';')
            continue;
        if (!in_section) continue;
        char key[STORAGE_KV_KEY_MAX], val[STORAGE_KV_LINE_MAX];
        if (!parse_kv(line, key, sizeof(key), val, sizeof(val))) continue;

        for (const storage_kv_field_t *fd = fields; fd->key; fd++) {
            if (strcmp(key, fd->key) != 0) continue;
            uint8_t *p = (uint8_t *)obj + fd->off;

            if (fd->type == STORAGE_KV_STR) {
                snprintf((char *)p, fd->len, "%s", val);
            } else if (fd->type == STORAGE_KV_BOOL) {
                bool b = (strtoul(val, NULL, 10) != 0);
                memcpy(p, &b, sizeof(b));
            } else {
                const char *s = val;
                while (*s == ' ' || *s == '\t') s++;
                if (*s == '-') break;            /* negative: default wins */
                errno = 0;
                uint32_t v = (uint32_t)strtoul(s, NULL, 10);
                if (errno == ERANGE) break;      /* overflow: default wins */
                uint32_t lo, hi;
                kv_range(fd, &lo, &hi);
                if (v < lo || v > hi) break;     /* default wins */
                if (fd->type == STORAGE_KV_U8) {
                    uint8_t u = (uint8_t)v;   memcpy(p, &u, sizeof(u));
                } else if (fd->type == STORAGE_KV_U16) {
                    uint16_t u = (uint16_t)v; memcpy(p, &u, sizeof(u));
                } else {
                    memcpy(p, &v, sizeof(v));
                }
            }
            break;
        }
    }
    fclose(f);
    if (!seen) return ESP_ERR_NOT_FOUND;   /* file there, section not */
    ESP_LOGI(TAG, "Loaded settings '%s'", filename);
    return ESP_OK;
}

static void kv_write_fields(FILE *f, const storage_kv_field_t *fields,
                            const void *obj)
{
    for (const storage_kv_field_t *fd = fields; fd->key; fd++) {
        const uint8_t *p = (const uint8_t *)obj + fd->off;
        if (fd->type == STORAGE_KV_STR) {
            fprintf(f, "%s=%s\n", fd->key, (const char *)p);
        } else if (fd->type == STORAGE_KV_BOOL) {
            bool b; memcpy(&b, p, sizeof(b));
            fprintf(f, "%s=%d\n", fd->key, b ? 1 : 0);
        } else if (fd->type == STORAGE_KV_U8) {
            fprintf(f, "%s=%u\n", fd->key, (unsigned)*p);
        } else if (fd->type == STORAGE_KV_U16) {
            uint16_t u; memcpy(&u, p, sizeof(u));
            fprintf(f, "%s=%u\n", fd->key, (unsigned)u);
        } else {
            uint32_t u; memcpy(&u, p, sizeof(u));
            fprintf(f, "%s=%u\n", fd->key, (unsigned)u);
        }
    }
}

esp_err_t storage_kv_save(const char *filename, const char *section,
                          const storage_kv_field_t *fields, const void *obj)
{
    if (!filename || !fields || !obj) return ESP_ERR_INVALID_ARG;
    if (section && strlen(section) >= STORAGE_KV_KEY_MAX)
        return ESP_ERR_INVALID_ARG;
    for (const storage_kv_field_t *fd = fields; fd->key; fd++)
        if (strlen(fd->key) >= STORAGE_KV_KEY_MAX)
            return ESP_ERR_INVALID_ARG;   /* would save but never load */

    char path[STORAGE_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s",
             storage_platform_mount_point(), filename);

    storage_atomic_file_t af;
    FILE *f = storage_atomic_open(&af, path);
    if (!f) return ESP_FAIL;

    if (!section) {
        kv_write_fields(f, fields, obj);       /* flat: whole file is ours */
    } else {
        /* Streamed RMW: foreign sections pass through verbatim; the writer
         * rebuilds our section in place (duplicates absorbed).
         * Single-writer. Overlong lines pass through opaquely — only a
         * whole line can be a header. */
        bool written = false, in_ours = false, in_long = false;
        FILE *src = fopen(path, "r");
        if (src) {
            char line[STORAGE_KV_LINE_MAX];
            while (fgets(line, sizeof(line), src)) {
                bool split = (strchr(line, '\n') == NULL && !feof(src));
                bool tail  = in_long;
                in_long = split;
                if (!tail && !split) {
                    char probe[STORAGE_KV_LINE_MAX];
                    snprintf(probe, sizeof(probe), "%s", line);
                    rtrim(probe);
                    if (probe[0] == '[') {
                        char name[STORAGE_KV_KEY_MAX];
                        if (parse_section(probe, name, sizeof(name)) &&
                            strcmp(name, section) == 0) {
                            in_ours = true;
                            if (!written) {
                                fprintf(f, "[%s]\n", section);
                                kv_write_fields(f, fields, obj);
                                fputs("\n", f);
                                written = true;
                            }
                            continue;
                        }
                        in_ours = false;
                    }
                }
                if (in_ours) continue;         /* old body of our section */
                fputs(line, f);
            }
            fclose(src);
        }
        if (!written) {
            if (ftell(f) > 0) fputs("\n", f);  /* separate from prior text */
            fprintf(f, "[%s]\n", section);
            kv_write_fields(f, fields, obj);
        }
    }

    if (storage_atomic_close(&af) != ESP_OK) return ESP_FAIL;
    if (section)
        ESP_LOGI(TAG, "Saved settings '%s' [%s]", filename, section);
    else
        ESP_LOGI(TAG, "Saved settings '%s'", filename);
    return ESP_OK;
}

/* ---- factory-reset registry (see storage_reset_register in storage_kv.h) */

#define RESET_REG_MAX 16   /* settings.ini today; headroom for plugins */

static const char *s_reset_files[RESET_REG_MAX];
static int         s_reset_count;

esp_err_t storage_reset_register(const char *filename)
{
    if (!filename || !filename[0]) return ESP_ERR_INVALID_ARG;
    for (int i = 0; i < s_reset_count; i++)
        if (strcmp(s_reset_files[i], filename) == 0) return ESP_OK;
    if (s_reset_count >= RESET_REG_MAX) return ESP_ERR_NO_MEM;
    s_reset_files[s_reset_count++] = filename;   /* pointer retained */
    return ESP_OK;
}

/* Known SSH host keys: known_hosts.ini, "host:port=<hex fp>[ <key type>]".
 * The hex leads so older firmware, which reads the value into 65 bytes,
 * still matches a typed line. */

/* Room for every profile plus orphans left by older firmware, until the
 * next profile save prunes them. */
#define KNOWN_HOSTS_MAX (2 * STORAGE_MAX_PROFILES)

/* ~9 KB, PSRAM heap: set/delete/prune run on the 6 KB httpd worker too. */
typedef struct {
    int  n;
    char keys[KNOWN_HOSTS_MAX][96];
    char vals[KNOWN_HOSTS_MAX][128];
} known_hosts_t;

static void known_hosts_path(char *buf, size_t bufsz)
{
    snprintf(buf, bufsz, "%s/known_hosts.ini", storage_platform_mount_point());
}

static void known_host_key(char *buf, size_t bufsz, const char *host,
                           uint16_t port)
{
    snprintf(buf, bufsz, "%s:%u", host, (unsigned)port);
}

static void pin_parse(const char *val, storage_host_pin_t *pin)
{
    const size_t n = strcspn(val, " ");
    snprintf(pin->fp, sizeof(pin->fp), "%.*s", (int)n, val);
    const char *t = val + n;
    while (*t == ' ') t++;
    snprintf(pin->type, sizeof(pin->type), "%s", t);
}

/* NULL only when out of memory; a missing file loads as empty. */
static known_hosts_t *known_hosts_load(void)
{
    known_hosts_t *kh = heap_caps_malloc(sizeof(known_hosts_t),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!kh) return NULL;
    kh->n = 0;
    char path[STORAGE_PATH_CAPACITY(128)];
    known_hosts_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return kh;
    char line[256];
    while (kh->n < KNOWN_HOSTS_MAX && fgets(line, sizeof(line), f)) {
        rtrim(line);
        if (parse_kv(line, kh->keys[kh->n], sizeof(kh->keys[0]),
                     kh->vals[kh->n], sizeof(kh->vals[0])))
            kh->n++;
    }
    fclose(f);
    return kh;
}

/* Writes and frees @p kh. */
static esp_err_t known_hosts_save(known_hosts_t *kh)
{
    char path[STORAGE_PATH_CAPACITY(128)];
    known_hosts_path(path, sizeof(path));
    storage_atomic_file_t af;
    FILE *f = storage_atomic_open(&af, path);
    if (!f) { free(kh); return ESP_FAIL; }
    for (int i = 0; i < kh->n; i++)
        fprintf(f, "%s=%s\n", kh->keys[i], kh->vals[i]);
    free(kh);
    return storage_atomic_close(&af) == ESP_OK ? ESP_OK : ESP_FAIL;
}

/* Drops row @p i, keeping the order. */
static void known_hosts_drop(known_hosts_t *kh, int i)
{
    const size_t tail = (size_t)(kh->n - i - 1);
    memmove(kh->keys[i], kh->keys[i + 1], tail * sizeof(kh->keys[0]));
    memmove(kh->vals[i], kh->vals[i + 1], tail * sizeof(kh->vals[0]));
    kh->n--;
}

esp_err_t storage_known_host_get(const char *host, uint16_t port,
                                 storage_host_pin_t *pin)
{
    if (!host || !pin) return ESP_ERR_INVALID_ARG;
    pin->fp[0] = pin->type[0] = '\0';

    char path[STORAGE_PATH_CAPACITY(128)];
    known_hosts_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return ESP_ERR_NOT_FOUND;

    char want[96];
    known_host_key(want, sizeof(want), host, port);
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        rtrim(line);
        char key[96], val[128];
        if (!parse_kv(line, key, sizeof(key), val, sizeof(val))) continue;
        if (strcmp(key, want) == 0) {
            fclose(f);
            pin_parse(val, pin);
            return ESP_OK;
        }
    }
    fclose(f);
    return ESP_ERR_NOT_FOUND;
}

esp_err_t storage_known_host_set(const char *host, uint16_t port,
                                 const char *fp_hex, const char *type)
{
    if (!host || !fp_hex || !fp_hex[0] || strchr(fp_hex, ' ') ||
        (type && strchr(type, ' ')))
        return ESP_ERR_INVALID_ARG;

    known_hosts_t *kh = known_hosts_load();
    if (!kh) return ESP_ERR_NO_MEM;

    char want[96];
    known_host_key(want, sizeof(want), host, port);
    int idx = -1;
    for (int i = 0; i < kh->n; i++)
        if (strcmp(kh->keys[i], want) == 0) { idx = i; break; }
    if (idx < 0) {
        if (kh->n >= KNOWN_HOSTS_MAX) known_hosts_drop(kh, 0);   /* oldest */
        idx = kh->n++;
    }
    snprintf(kh->keys[idx], sizeof(kh->keys[0]), "%s", want);
    snprintf(kh->vals[idx], sizeof(kh->vals[0]), "%s%s%s", fp_hex,
             type && type[0] ? " " : "", type ? type : "");

    if (known_hosts_save(kh) != ESP_OK) return ESP_FAIL;
    ESP_LOGI(TAG, "Pinned host key for %s", want);
    return ESP_OK;
}

esp_err_t storage_known_host_delete(const char *host, uint16_t port)
{
    if (!host) return ESP_ERR_INVALID_ARG;

    known_hosts_t *kh = known_hosts_load();
    if (!kh) return ESP_ERR_NO_MEM;

    char want[96];
    known_host_key(want, sizeof(want), host, port);
    const int before = kh->n;
    for (int i = kh->n - 1; i >= 0; i--)
        if (strcmp(kh->keys[i], want) == 0) known_hosts_drop(kh, i);
    if (kh->n == before) { free(kh); return ESP_ERR_NOT_FOUND; }

    if (known_hosts_save(kh) != ESP_OK) return ESP_FAIL;
    ESP_LOGI(TAG, "Unpinned host key for %s", want);
    return ESP_OK;
}

/* Drops every pin no profile in the saved set targets. It skips an empty
 * set: the Kconfig "(default)" host lives only while profiles.ini is
 * empty, and its pin must survive. */
static void known_hosts_prune(const conn_profile_t *profiles, int count)
{
    if (!profiles || count <= 0) return;
    known_hosts_t *kh = known_hosts_load();
    if (!kh) return;

    const int before = kh->n;
    char key[96];
    for (int i = kh->n - 1; i >= 0; i--) {
        bool used = false;
        for (int j = 0; j < count && !used; j++) {
            known_host_key(key, sizeof(key), profiles[j].host, profiles[j].port);
            used = strcmp(kh->keys[i], key) == 0;
        }
        if (!used) known_hosts_drop(kh, i);
    }
    if (kh->n == before) { free(kh); return; }

    const int dropped = before - kh->n;
    if (known_hosts_save(kh) == ESP_OK)
        ESP_LOGI(TAG, "Pruned %d orphan host key(s)", dropped);
}

const conn_profile_t *storage_find_profile(const conn_profile_t *profiles,
                                            int count,
                                            const char *name)
{
    if (!profiles || !name) return NULL;
    for (int i = 0; i < count; i++) {
        if (strcmp(profiles[i].name, name) == 0)
            return &profiles[i];
    }
    return NULL;
}

esp_err_t storage_get_key(const char *key_id,
                           char       *buf,
                           size_t      buf_len,
                           size_t     *written)
{
    if (!storage_key_id_ok(key_id) || !buf || buf_len == 0 || !written)
        return ESP_ERR_INVALID_ARG;

    /* Wrapped key takes precedence: keys/<id>.kw1 (see keystore.h). While
     * locked, the store reports ESP_ERR_INVALID_STATE so the caller can
     * bounce to an unlock prompt instead of "key unreadable". */
    if (keystore_is_wrapped(key_id)) {
        size_t n = 0;
        uint8_t ctype = 0;
        esp_err_t e = keystore_unwrap(key_id, buf, buf_len - 1, &n, &ctype);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "Wrapped key '%s': %s", key_id,
                     e == ESP_ERR_INVALID_STATE ? "store locked" : "unwrap failed");
            return e;
        }
        if (ctype != KEYSTORE_CONTENT_PEM) return ESP_ERR_INVALID_CRC;
        buf[n] = '\0';
        *written = n;
        ESP_LOGI(TAG, "Unwrapped key '%s' (%zu bytes)", key_id, n);
        return ESP_OK;
    }

    char path[STORAGE_PATH_CAPACITY(160)];
    key_path(key_id, path, sizeof(path));

    FILE *f = fopen(path, "r");
    if (!f) {
        ESP_LOGE(TAG, "Key '%s' not found at '%s'", key_id, path);
        return ESP_FAIL;
    }

    size_t n = fread(buf, 1, buf_len - 1, f);
    fclose(f);

    if (n == 0) {
        ESP_LOGE(TAG, "Key file '%s' is empty", path);
        return ESP_FAIL;
    }
    if (n == buf_len - 1)
        ESP_LOGW(TAG, "Key '%s' may be truncated (buf_len=%zu)", key_id, buf_len);

    buf[n] = '\0';
    *written = n;
    ESP_LOGI(TAG, "Read key '%s' (%zu bytes)", key_id, n);
    return ESP_OK;
}

esp_err_t storage_set_key(const char *key_id, const char *pem, size_t len)
{
    if (!storage_key_id_ok(key_id) || !pem || len == 0)
        return ESP_ERR_INVALID_ARG;

    char path[STORAGE_PATH_CAPACITY(160)];
    key_path(key_id, path, sizeof(path));

    /* Unlocked store: wrap immediately — plaintext only ever exists in RAM
     * (provisioning door 2, docs/storage_auth.md). A locked-but-present
     * store still writes plaintext; adopt-on-unlock migrates it later. */
    if (keystore_state() == KEYSTORE_UNLOCKED) {
        esp_err_t e = keystore_wrap(key_id, KEYSTORE_CONTENT_PEM, pem, len);
        if (e != ESP_OK) return e;
        remove(path);                    /* drop any stale plaintext copy */
        return ESP_OK;
    }

    /* tmp+rename like the INI writers: a power cut mid-write must never turn
     * an existing, working key into a truncated one. */
    storage_atomic_file_t af;
    FILE *f = storage_atomic_open(&af, path);
    if (!f) return ESP_FAIL;

    size_t n = fwrite(pem, 1, len, f);
    if (n != len) {
        ESP_LOGE(TAG, "Short write: %zu of %zu bytes for key '%s'",
                 n, len, key_id);
        fclose(f);
        remove(af.tmp);
        return ESP_FAIL;
    }
    if (storage_atomic_close(&af) != ESP_OK) return ESP_FAIL;

    ESP_LOGI(TAG, "Wrote key '%s' (%zu bytes)", key_id, len);
    return ESP_OK;
}

esp_err_t storage_shred_file(const char *path)
{
    FILE *f = fopen(path, "r+b");
    if (!f) return ESP_ERR_NOT_FOUND;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz > 0) {
        static const uint8_t zeros[256];
        fseek(f, 0, SEEK_SET);
        for (long off = 0; off < sz; off += (long)sizeof(zeros)) {
            size_t n = (size_t)(sz - off) < sizeof(zeros)
                     ? (size_t)(sz - off) : sizeof(zeros);
            if (fwrite(zeros, 1, n, f) != n) break;
        }
        fflush(f);
    }
    fclose(f);
    remove(path);
    return ESP_OK;
}

esp_err_t storage_delete_key(const char *key_id)
{
    if (!storage_key_id_ok(key_id)) return ESP_ERR_INVALID_ARG;
    char path[STORAGE_PATH_CAPACITY(160)];
    key_path(key_id, path, sizeof(path));                     /* .pem */
    storage_shred_file(path);              /* plaintext key material */
    snprintf(path, sizeof(path), "%s/keys/%s.kw1",
             storage_platform_mount_point(), key_id);         /* wrapped     */
    remove(path);
    snprintf(path, sizeof(path), "%s/keys/%s.pub",
             storage_platform_mount_point(), key_id);         /* .pub, if any */
    remove(path);
    ESP_LOGI(TAG, "Deleted key '%s'", key_id);
    return ESP_OK;
}

static int cmp_key_id(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* Append the stem of @name (known to end in @ext) to @out unless it's
 * already there or doesn't fit. */
static void scan_add(const char *name, size_t ext_len,
                     char (*out)[STORAGE_KEY_ID_LEN], int max, int *count)
{
    size_t nl = strlen(name);
    if (nl <= ext_len || nl - ext_len >= STORAGE_KEY_ID_LEN) return;
    if (*count >= max) return;
    char stem[STORAGE_KEY_ID_LEN];
    snprintf(stem, sizeof(stem), "%.*s", (int)(nl - ext_len), name);
    for (int i = 0; i < *count; i++)
        if (strcmp(out[i], stem) == 0) return;
    memcpy(out[*count], stem, sizeof(stem));
    (*count)++;
}

esp_err_t storage_scan_key_ext(const char *ext,
                               char (*out)[STORAGE_KEY_ID_LEN], int max,
                               int *count)
{
    if (!ext || !out || !count || max <= 0) return ESP_ERR_INVALID_ARG;
    size_t ext_len = strlen(ext);

    char dir[STORAGE_PATH_CAPACITY(128)];
    snprintf(dir, sizeof(dir), "%s/keys", storage_platform_mount_point());

#ifdef _WIN32
    char pat[STORAGE_PATH_CAPACITY(160)];
    snprintf(pat, sizeof(pat), "%s/*%s", dir, ext);
    struct _finddata_t fd;
    intptr_t h = _findfirst(pat, &fd);
    if (h != -1) {
        do {
            /* _findfirst matches 8.3 short names too — recheck the suffix */
            size_t nl = strlen(fd.name);
            if (nl <= ext_len || _stricmp(fd.name + nl - ext_len, ext) != 0)
                continue;
            scan_add(fd.name, ext_len, out, max, count);
        } while (_findnext(h, &fd) == 0);
        _findclose(h);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            size_t nl = strlen(e->d_name);
            if (nl <= ext_len || strcmp(e->d_name + nl - ext_len, ext) != 0)
                continue;
            scan_add(e->d_name, ext_len, out, max, count);
        }
        closedir(d);
    }
#endif
    return ESP_OK;
}

esp_err_t storage_list_keys(char (*out)[STORAGE_KEY_ID_LEN], int max,
                            int *count)
{
    if (!out || !count || max <= 0) return ESP_ERR_INVALID_ARG;
    *count = 0;
    storage_scan_key_ext(".pem", out, max, count);   /* legacy plaintext */
    storage_scan_key_ext(".kw1", out, max, count);   /* wrapped          */
    /* The secrets bundle rides the .kw1 machinery but is not a key —
     * "secrets" is a reserved id (KEYSTORE_SECRETS_ID). */
    for (int i = 0; i < *count; i++) {
        if (strcmp(out[i], KEYSTORE_SECRETS_ID) == 0) {
            memmove(&out[i], &out[i + 1],
                    (size_t)(*count - i - 1) * STORAGE_KEY_ID_LEN);
            (*count)--;
            i--;
        }
    }
    qsort(out, (size_t)*count, STORAGE_KEY_ID_LEN, cmp_key_id);
    return ESP_OK;
}

esp_err_t storage_key_info(const char *key_id,
                           char *type, size_t type_len,
                           char *comment, size_t comment_len)
{
    if (type && type_len)       type[0] = '\0';
    if (comment && comment_len) comment[0] = '\0';
    if (!storage_key_id_ok(key_id)) return ESP_ERR_INVALID_ARG;

    char path[STORAGE_PATH_CAPACITY(160)];
    snprintf(path, sizeof(path), "%s/keys/%s.pub",
             storage_platform_mount_point(), key_id);
    FILE *f = fopen(path, "r");
    if (!f) return ESP_ERR_NOT_FOUND;

    /* Heap, not stack: the httpd task calls this. The buffer is big enough
     * that a 4096-bit RSA base64 blob (~730 chars) can't swallow the
     * comment. */
    enum { PUB_LINE_MAX = 2048 };
    char *line = heap_caps_malloc(PUB_LINE_MAX,
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!line) { fclose(f); return ESP_ERR_NO_MEM; }
    char *got = fgets(line, PUB_LINE_MAX, f);
    fclose(f);
    if (!got) { free(line); return ESP_ERR_NOT_FOUND; }
    rtrim(line);

    /* "<type> <base64> [comment...]" — tolerate runs of spaces. */
    char *sp = strchr(line, ' ');
    if (sp) *sp = '\0';
    if (type && type_len) snprintf(type, type_len, "%s", line);
    if (sp && comment && comment_len) {
        char *b64 = sp + 1;
        while (*b64 == ' ') b64++;
        char *sp2 = strchr(b64, ' ');
        if (sp2) {
            while (*sp2 == ' ') sp2++;
            snprintf(comment, comment_len, "%s", sp2);
        }
    }
    free(line);
    return ESP_OK;
}

esp_err_t storage_known_hosts_clear(void)
{
    char path[STORAGE_PATH_CAPACITY(160)];
    snprintf(path, sizeof(path), "%s/known_hosts.ini",
             storage_platform_mount_point());
    int r = remove(path);
    ESP_LOGI(TAG, "Known hosts cleared (%s)", r == 0 ? "removed" : "was empty");
    return r == 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

/* Remove every regular file under keys/ (leaves the directory itself). */
static void wipe_keys_dir(void)
{
    char dir[STORAGE_PATH_CAPACITY(128)];
    snprintf(dir, sizeof(dir), "%s/keys", storage_platform_mount_point());
    char path[STORAGE_PATH_CAPACITY(192)];
#ifdef _WIN32
    char pat[STORAGE_PATH_CAPACITY(160)];
    snprintf(pat, sizeof(pat), "%s/*", dir);
    struct _finddata_t fd;
    intptr_t h = _findfirst(pat, &fd);
    if (h == -1) return;
    do {
        if (fd.name[0] == '.') continue;                      /* skip . / .. */
        snprintf(path, sizeof(path), "%s/%s", dir, fd.name);
        storage_shred_file(path);            /* may hold plaintext keys */
    } while (_findnext(h, &fd) == 0);
    _findclose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;                    /* skip . / .. */
        if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name)
            >= (int)sizeof(path)) continue;          /* never shred a cut path */
        storage_shred_file(path);            /* may hold plaintext keys */
    }
    closedir(d);
#endif
}

esp_err_t storage_factory_reset(void)
{
    const char *mp = storage_platform_mount_point();
    /* profiles.ini and wifi.ini hold plaintext credentials — shred them;
     * settings files come in via storage_reset_register. The last four
     * are pre-2026-08 tombstones (the lock.ini precedent): nothing
     * writes them anymore, but upgraded decks still carry them. */
    static const char *files[] = {
        "profiles.ini", "wifi.ini", "known_hosts.ini", "ble_devices.ini",
        "keystore.kv1", "lock.ini", "backoff.cnt",
        "fx.ini", "saver.ini", "touch.ini", "font.ini",
    };
    char path[STORAGE_PATH_CAPACITY(160)];
    for (int i = 0; i < (int)(sizeof(files) / sizeof(files[0])); i++) {
        snprintf(path, sizeof(path), "%s/%s", mp, files[i]);
        if (i < 2) storage_shred_file(path);
        else       remove(path);
    }
    for (int i = 0; i < s_reset_count; i++) {
        snprintf(path, sizeof(path), "%s/%s", mp, s_reset_files[i]);
        remove(path);
    }
    wipe_keys_dir();
    keystore_reset_cache();   /* wipe the in-RAM MK + stale header cache */
    ESP_LOGW(TAG, "Factory reset: all storage wiped");
    return ESP_OK;
}
