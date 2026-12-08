/*
 * storage.h — Persistent profile and key storage for the Cyberdeck.
 *
 * Provides:
 *   - INI-based SSH connection profiles (load/save)
 *   - PEM key blob storage (get/set)
 *
 * Does NOT depend on the ssh component. Callers translate conn_profile_t
 * to ssh_config_t themselves.
 *
 * Platform backends:
 *   - Device: LittleFS mounted at /littlefs  (storage_dev.c)
 *   - Sim:    selected local directory, default sim_storage/ (storage_sim.c)
 */

#ifndef STORAGE_H
#define STORAGE_H

#include "esp_err.h"
#include "storage_path.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    STORAGE_AUTH_PASSWORD = 0,
    STORAGE_AUTH_KEY,
} storage_auth_t;

/* What carries the session (docs/mosh.md, "Profiles"). The mosh options
 * stay in the profile's profiles.ini section; the connect reads them. */
typedef enum {
    STORAGE_TRANSPORT_SSH = 0,
    STORAGE_TRANSPORT_MOSH,
} storage_transport_t;

/* Local echo over mosh, key mosh_predict (docs/mosh.md, "Local echo"). */
typedef enum {
    STORAGE_ECHO_OFF = 0,
    STORAGE_ECHO_ADAPTIVE,
    STORAGE_ECHO_ALWAYS,
} storage_echo_t;

/* The mosh_predict text of @p echo, and back; unknown text is off. */
const char *storage_echo_name(uint8_t echo);
uint8_t     storage_echo_parse(const char *s);

/* Single source of truth for the stored-profile cap. The on-flash formats
 * carry no count, so changing it needs no migration. docs/storage_auth.md
 * "Profile cap" gives its RAM cost. */
#define STORAGE_MAX_PROFILES 20

/* Key files one scan pass handles (picker, import list, adopt, remove).
 * Above the profile cap: orphaned keys and keys not yet bound to a host
 * count too. Adopt and remove rescan, so more files are still handled. */
#define STORAGE_MAX_KEYS 32

typedef struct {
    char            name[32];       /* Profile name, e.g. "default"  */
    char            host[64];       /* Hostname or IP                 */
    uint16_t        port;           /* TCP port, typically 22         */
    char            user[32];       /* Username                       */
    uint8_t         transport;      /* storage_transport_t; padding   */
    uint8_t         mosh_echo;      /* storage_echo_t; padding        */
    storage_auth_t  auth;           /* Authentication method          */
    char            password[64];
    char            key_id[32];     /* Key identifier (auth == KEY)   */
} conn_profile_t;

/* Marker written into an ini password= field whose real value diverted
 * into the secrets bundle — distinguishes "diverted, unlock to read" from
 * a genuinely empty password (open WiFi network / no passphrase). Loads
 * replace it with the bundle value when the store is open. Consumers that
 * see it raw (locked-boot WiFi kick, connect resolve) must treat it as
 * "not usable yet". They must never read it as a literal credential. */
#define STORAGE_PW_BUNDLED "@bundle"

#define STORAGE_WIFI_MAX 8

typedef struct {
    char ssid[33];                  /* 802.11 SSID (32 bytes + NUL)   */
    char password[65];              /* WPA passphrase, "" = open net  */
} wifi_profile_t;

/* The shared credential scratch lives in storage_cred.h (opt-in). */

/**
 * Initialize the storage subsystem.
 *
 * On device: mounts LittleFS, ensures keys/ directory exists.
 * On sim:    ensures sim_storage/ and sim_storage/keys/ exist.
 *
 * Call this before any other storage_* function.
 *
 * @return ESP_OK on success, ESP_FAIL on mount/mkdir failure.
 */
esp_err_t storage_init(void);

/**
 * Load all profiles from <mount_point>/profiles.ini.
 *
 * Parses the INI file into @p out. This writes at most @p max profiles.
 * If the file does not exist, sets *count = 0 and returns ESP_OK.
 *
 * @param out   Output array of conn_profile_t, caller-allocated.
 * @param count Set to the number of profiles parsed.
 * @param max   Maximum number of profiles to write into @p out.
 * @return ESP_OK, ESP_ERR_INVALID_ARG, or ESP_FAIL.
 */
esp_err_t storage_load_profiles(conn_profile_t *out, int *count, int max);

/**
 * Save profiles to <mount_point>/profiles.ini, overwriting any prior file.
 * Keys this struct does not hold (the command, the mosh options) stay
 * in their section, matched by profile name.
 *
 * @param profiles  Array of profiles to write.
 * @param count     Number of profiles in the array.
 * @return ESP_OK or ESP_FAIL.
 */
esp_err_t storage_save_profiles(const conn_profile_t *profiles, int count);

/**
 * storage_save_profiles() for an edit that renamed row @p slot. That row
 * keeps the other keys of its old section @p prev_name. A @p slot of -1
 * or a NULL @p prev_name gives a plain save.
 */
esp_err_t storage_save_profiles_renamed(const conn_profile_t *profiles, int count,
                                        int slot, const char *prev_name);

/* The remote command of a profile (key command=): what the host runs in
 * place of a login shell, e.g. "tmux new -A -s deck". It stays in the
 * profile's profiles.ini section, not in conn_profile_t. So RAM holds
 * only the copy of the profile in use. Size incl. the NUL. */
#define STORAGE_COMMAND_MAX 128

/* True if @p s fits: shorter than STORAGE_COMMAND_MAX, no control chars. */
bool storage_command_valid(const char *s);

/**
 * The command of profile @p name into @p out; "" when it has none.
 * ESP_ERR_NOT_FOUND (out = "") when the file or section is absent.
 */
esp_err_t storage_profile_command(const char *name, char *out, size_t cap);

/**
 * storage_save_profiles_renamed() that also sets row @p slot's command
 * to @p command ("" removes it). A NULL @p command keeps the stored one.
 */
esp_err_t storage_save_profile_edit(const conn_profile_t *profiles, int count,
                                    int slot, const char *prev_name,
                                    const char *command);

/**
 * Find a profile by name within an already-loaded array.
 *
 * Linear scan, case-sensitive.
 *
 * @return Pointer to the matching profile, or NULL if not found.
 */
const conn_profile_t *storage_find_profile(const conn_profile_t *profiles,
                                           int count,
                                           const char *name);

/**
 * Load WiFi profiles from <mount_point>/wifi.ini, in file order.
 * Order is the connect-preference order. Missing file: *count = 0, ESP_OK.
 */
esp_err_t storage_wifi_load(wifi_profile_t *out, int *count, int max);

/**
 * Save WiFi profiles to <mount_point>/wifi.ini (atomic replace).
 */
esp_err_t storage_wifi_save(const wifi_profile_t *profiles, int count);

/* Settings go through the generic kv API in storage_kv.h. */

/* Known SSH host keys (TOFU pinning). One pin per host:port; a profile
 * save drops the pins no saved profile targets. */

typedef struct {
    char fp[65];        /* lowercase hex SHA256 of the host-key blob */
    char type[40];      /* key type ("ssh-ed25519"); "" = pinned before types */
} storage_host_pin_t;

/**
 * Look up the pin for host:port.
 * @return ESP_OK if found, ESP_ERR_NOT_FOUND if the host is unknown.
 */
esp_err_t storage_known_host_get(const char *host, uint16_t port,
                                 storage_host_pin_t *pin);

/**
 * Pin (add or replace) host:port. @p type may be NULL or "".
 */
esp_err_t storage_known_host_set(const char *host, uint16_t port,
                                 const char *fp_hex, const char *type);

/**
 * Remove the pinned fingerprint for host:port.
 * @return ESP_OK if removed, ESP_ERR_NOT_FOUND if the host was not pinned.
 */
esp_err_t storage_known_host_delete(const char *host, uint16_t port);

/**
 * Read a PEM key from <mount_point>/keys/<key_id>.pem.
 *
 * @param key_id    Key identifier (filename stem, no path, no extension).
 * @param buf       Caller-supplied buffer.
 * @param buf_len   Size of @p buf in bytes.
 * @param written   Set to the number of bytes written (excluding NUL).
 * @return ESP_OK, ESP_ERR_INVALID_ARG, or ESP_FAIL.
 */
esp_err_t storage_get_key(const char *key_id,
                           char       *buf,
                           size_t      buf_len,
                           size_t     *written);

/**
 * Write a PEM key to <mount_point>/keys/<key_id>.pem, overwriting prior.
 *
 * @param key_id    Key identifier (filename stem, no path, no extension).
 * @param pem       PEM data (need not be NUL-terminated).
 * @param len       Length of @p pem in bytes.
 * @return ESP_OK, ESP_ERR_INVALID_ARG, or ESP_FAIL.
 */
esp_err_t storage_set_key(const char *key_id, const char *pem, size_t len);

/**
 * Delete <mount_point>/keys/<key_id>.pem (and its .pub, if any). Absent files
 * are not an error.
 */
esp_err_t storage_delete_key(const char *key_id);

#define STORAGE_KEY_ID_LEN 32   /* matches conn_profile_t.key_id */

/**
 * List stored key ids (the <key_id> stems of keys/<key_id>.pem), sorted
 * alphabetically. It skips stems that don't fit STORAGE_KEY_ID_LEN.
 *
 * @param out   Caller-allocated array of at least @p max entries.
 * @param max   Capacity of @p out.
 * @param count Set to the number of ids written.
 * @return ESP_OK (an absent or empty keys/ dir yields *count = 0).
 */
esp_err_t storage_list_keys(char (*out)[STORAGE_KEY_ID_LEN], int max,
                            int *count);

/**
 * Best-effort key metadata from keys/<key_id>.pub, whose first line is
 * "<type> <base64> [comment]". Either output may be NULL; parsing sets
 * both to "" first.
 *
 * @return ESP_OK if it parsed a .pub line, ESP_ERR_NOT_FOUND otherwise.
 */
esp_err_t storage_key_info(const char *key_id,
                           char *type, size_t type_len,
                           char *comment, size_t comment_len);

/**
 * Delete known_hosts.ini (drops all TOFU host-key pins).
 * @return ESP_OK if removed, ESP_ERR_NOT_FOUND if there was nothing to clear.
 */
esp_err_t storage_known_hosts_clear(void);

/**
 * Factory reset: delete profiles.ini, wifi.ini, known_hosts.ini,
 * ble_devices.ini and every file under keys/. A reboot is advisable after,
 * since this leaves in-RAM caches (BLE registry, wifi_manager) untouched.
 */
esp_err_t storage_factory_reset(void);

/* Platform seam — implemented in storage_dev.c / storage_sim.c. */

/** Platform-specific initialisation. Called only by storage_init(). */
esp_err_t   storage_platform_init(void);

/** Mount-point string, e.g. "/littlefs" or "sim_storage". Valid forever. */
const char *storage_platform_mount_point(void);

#define STORAGE_BLE_MAX  8    /* maximum paired BLE devices stored */

typedef struct {
    uint8_t  addr[6];         /* BLE device address (little-endian) */
    uint8_t  addr_type;       /* public address when 0, random when 1 */
    char     name[64];        /* advertised device name, or "Unknown" */
    uint32_t last_seen;       /* unix timestamp or 0 if unavailable */
} ble_device_info_t;

/**
 * Add or update a paired BLE device record (matched by addr).
 * Writes entire list back to <mount>/ble_devices.ini.
 */
esp_err_t storage_ble_save(const ble_device_info_t *dev);

/**
 * Load all paired BLE device records.
 *
 * @param out    Caller-allocated array of at least @p max entries.
 * @param max    Maximum entries to write into @p out.
 * @param count  Set to number of entries written.
 * @return ESP_OK (missing file → count=0, not an error).
 */
esp_err_t storage_ble_list(ble_device_info_t *out, int max, int *count);

/**
 * Remove a paired device by address. No-op if address not found.
 */
esp_err_t storage_ble_remove(const uint8_t addr[6]);

/**
 * Delete ble_devices.ini entirely (factory reset BLE pairing list).
 */
esp_err_t storage_ble_clear(void);

#endif /* STORAGE_H */
