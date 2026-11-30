/*
 * vthost -- storage for host messages. See vthost.h.
 */

#include "vthost.h"
#include <string.h>

/* Copy at most @p cap - 1 bytes of valid UTF-8 and add the NUL. A cut
 * backs off to the start of the codepoint it would split. */
static size_t copy_text(char *dst, size_t cap, const char *src, size_t len)
{
    if (cap == 0) return 0;
    size_t n = len < cap - 1 ? len : cap - 1;
    if (n < len)
        while (n > 0 && ((uint8_t)src[n] & 0xC0u) == 0x80u) n--;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return n;
}

static void set_title(vthost_t *h, const char *s, size_t len)
{
    char next[VTERM_TITLE_MAX];
    copy_text(next, sizeof next, s, len);
    if (strcmp(next, h->title) == 0) return;
    memcpy(h->title, next, sizeof next);
    h->title_gen++;
}

static void push_note(vthost_t *h, const tsm_msg_t *m)
{
    h->seq++;
    if (h->count == VTHOST_PENDING) {
        h->head = (uint8_t)((h->head + 1) % VTHOST_PENDING);
        h->count--;
        h->lost++;
    }
    vterm_note_t *n = &h->ring[(h->head + h->count) % VTHOST_PENDING];
    copy_text(n->title, sizeof n->title, m->title, m->title_len);
    copy_text(n->body, sizeof n->body, m->body, m->body_len);
    h->count++;
}

void vthost_on_msg(vthost_t *h, const tsm_msg_t *m)
{
    if (m->kind == TSM_MSG_TITLE)
        set_title(h, m->title, m->title_len);
    else if (m->kind == TSM_MSG_NOTIFY)
        push_note(h, m);
}

size_t vthost_title(const vthost_t *h, char *buf, size_t size)
{
    return copy_text(buf, size, h->title, strlen(h->title));
}

bool vthost_take(vthost_t *h, vterm_note_t *out, uint32_t *lost)
{
    if (h->count == 0) return false;
    *out = h->ring[h->head];
    h->head = (uint8_t)((h->head + 1) % VTHOST_PENDING);
    h->count--;
    if (lost) *lost = h->lost;
    h->lost = 0;
    return true;
}

void vthost_clear(vthost_t *h)
{
    if (h->title[0]) {
        h->title[0] = '\0';
        h->title_gen++;
    }
    h->head = 0;
    h->count = 0;
    h->lost = 0;
}
