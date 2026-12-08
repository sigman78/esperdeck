/*
 * test_ssh_hostkey.c -- Unity tests for the host-key method order and the
 * key-type parse behind the TOFU pin.
 *
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include "unity.h"
#include "ssh_hostkey.h"

/* libssh2's own order, certificates first (hostkey.c). */
static const char *const ALGS[] = {
    "ssh-ed25519-cert-v01@openssh.com",
    "ecdsa-sha2-nistp256-cert-v01@openssh.com",
    "rsa-sha2-512-cert-v01@openssh.com",
    "ssh-ed25519",
    "ecdsa-sha2-nistp256",
    "ecdsa-sha2-nistp384",
    "rsa-sha2-512",
    "rsa-sha2-256",
    "ssh-rsa",
};
#define NALGS ((int)(sizeof ALGS / sizeof ALGS[0]))

static char out[512];

void setUp(void) { memset(out, 0, sizeof out); }
void tearDown(void) {}

static void test_no_pin_drops_certs_keeps_order(void)
{
    TEST_ASSERT_TRUE(ssh_hostkey_pref(ALGS, NALGS, NULL, out, sizeof out));
    TEST_ASSERT_EQUAL_STRING("ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,"
                             "rsa-sha2-512,rsa-sha2-256,ssh-rsa", out);
    TEST_ASSERT_TRUE(ssh_hostkey_pref(ALGS, NALGS, "", out, sizeof out));
    TEST_ASSERT_EQUAL_STRING("ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,"
                             "rsa-sha2-512,rsa-sha2-256,ssh-rsa", out);
}

static void test_pinned_ecdsa_goes_first(void)
{
    TEST_ASSERT_TRUE(ssh_hostkey_pref(ALGS, NALGS, "ecdsa-sha2-nistp384",
                                      out, sizeof out));
    TEST_ASSERT_EQUAL_STRING("ecdsa-sha2-nistp384,ssh-ed25519,ecdsa-sha2-nistp256,"
                             "rsa-sha2-512,rsa-sha2-256,ssh-rsa", out);
}

static void test_pinned_rsa_pulls_every_rsa_method(void)
{
    TEST_ASSERT_TRUE(ssh_hostkey_pref(ALGS, NALGS, "ssh-rsa", out, sizeof out));
    TEST_ASSERT_EQUAL_STRING("rsa-sha2-512,rsa-sha2-256,ssh-rsa,"
                             "ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384", out);
}

static void test_unknown_pinned_type_changes_nothing(void)
{
    TEST_ASSERT_TRUE(ssh_hostkey_pref(ALGS, NALGS, "ssh-dss", out, sizeof out));
    TEST_ASSERT_EQUAL_STRING("ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,"
                             "rsa-sha2-512,rsa-sha2-256,ssh-rsa", out);
}

static void test_certs_only_is_an_error(void)
{
    TEST_ASSERT_FALSE(ssh_hostkey_pref(ALGS, 3, NULL, out, sizeof out));
}

static void test_short_buffer_is_an_error(void)
{
    TEST_ASSERT_FALSE(ssh_hostkey_pref(ALGS, NALGS, NULL, out, 20));
    /* Exactly "ssh-ed25519" plus its NUL fits. */
    TEST_ASSERT_TRUE(ssh_hostkey_pref(ALGS + 3, 1, NULL, out, 12));
    TEST_ASSERT_EQUAL_STRING("ssh-ed25519", out);
    TEST_ASSERT_FALSE(ssh_hostkey_pref(ALGS + 3, 1, NULL, out, 11));
}

static void test_alg_fits(void)
{
    TEST_ASSERT_TRUE(ssh_hostkey_alg_fits("ssh-ed25519", "ssh-ed25519"));
    TEST_ASSERT_TRUE(ssh_hostkey_alg_fits("rsa-sha2-256", "ssh-rsa"));
    TEST_ASSERT_FALSE(ssh_hostkey_alg_fits("rsa-sha2-256", "rsa-sha2-512"));
    TEST_ASSERT_FALSE(ssh_hostkey_alg_fits("ssh-ed25519", "ecdsa-sha2-nistp256"));
    TEST_ASSERT_FALSE(ssh_hostkey_alg_fits("ssh-ed25519", ""));
    TEST_ASSERT_FALSE(ssh_hostkey_alg_fits("ssh-ed25519", NULL));
}

static void test_blob_type(void)
{
    static const unsigned char ed[] = {
        0, 0, 0, 11, 's', 's', 'h', '-', 'e', 'd', '2', '5', '5', '1', '9',
        0, 0, 0, 32, 1, 2, 3,
    };
    char t[32];
    TEST_ASSERT_TRUE(ssh_hostkey_blob_type(ed, sizeof ed, t, sizeof t));
    TEST_ASSERT_EQUAL_STRING("ssh-ed25519", t);
    /* The name and its NUL need 12 bytes. */
    TEST_ASSERT_FALSE(ssh_hostkey_blob_type(ed, sizeof ed, t, 11));
    TEST_ASSERT_TRUE(ssh_hostkey_blob_type(ed, sizeof ed, t, 12));
}

static void test_blob_type_rejects_bad_input(void)
{
    char t[32];
    static const unsigned char trunc[] = { 0, 0, 0, 11, 's', 's', 'h' };
    static const unsigned char empty[] = { 0, 0, 0, 0 };
    static const unsigned char ctrl[]  = { 0, 0, 0, 3, 'a', '\n', 'b' };
    static const unsigned char huge[]  = { 0xff, 0xff, 0xff, 0xff, 'a' };
    TEST_ASSERT_FALSE(ssh_hostkey_blob_type(trunc, sizeof trunc, t, sizeof t));
    TEST_ASSERT_FALSE(ssh_hostkey_blob_type(empty, sizeof empty, t, sizeof t));
    TEST_ASSERT_FALSE(ssh_hostkey_blob_type(ctrl, sizeof ctrl, t, sizeof t));
    TEST_ASSERT_FALSE(ssh_hostkey_blob_type(huge, sizeof huge, t, sizeof t));
    TEST_ASSERT_FALSE(ssh_hostkey_blob_type(trunc, 3, t, sizeof t));
    TEST_ASSERT_FALSE(ssh_hostkey_blob_type(NULL, 0, t, sizeof t));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_no_pin_drops_certs_keeps_order);
    RUN_TEST(test_pinned_ecdsa_goes_first);
    RUN_TEST(test_pinned_rsa_pulls_every_rsa_method);
    RUN_TEST(test_unknown_pinned_type_changes_nothing);
    RUN_TEST(test_certs_only_is_an_error);
    RUN_TEST(test_short_buffer_is_an_error);
    RUN_TEST(test_alg_fits);
    RUN_TEST(test_blob_type);
    RUN_TEST(test_blob_type_rejects_bad_input);
    return UNITY_END();
}
