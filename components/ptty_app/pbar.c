/*
 * pbar.c — the progress bar policy. See pbar.h.
 */

#include "pbar.h"

/* Filled to the percent, or full width when the record has none. */
static uint16_t fill(const pstatus_record_t *r)
{
    return r->progress >= 0 ? (uint16_t)(r->progress * 10) : 1000;
}

/* The head: white-hot while work runs, warm while it waits or ended,
 * none while paused. Only running work short of 100 % glints. 100 %, waiting
 * and done run to full width and light up into a solid line; done then
 * fades out. A failure keeps its percent. */
#define HOT_RUN  220
#define HOT_REST 140

pbar_view_t pbar_view(const pstatus_record_t *r)
{
    pbar_view_t v = { 0 };
    if (!r) return v;
    switch (r->state) {
    case PSTATUS_WORKING:
        v.show = true;
        if (r->paused) {
            v.tone = PBAR_PAUSE;
            v.permille = fill(r);
        } else if (r->progress < 0) {
            v.tone = PBAR_RUN;
            v.moving = true;
            v.hot = HOT_RUN;
        } else {
            v.tone = PBAR_RUN;
            v.permille = fill(r);
            v.hot = HOT_RUN;
            v.solid = r->progress >= 100;
            v.glint = !v.solid;
        }
        break;
    case PSTATUS_BLOCKED:
        v.show = true;
        v.tone = PBAR_WAIT;
        v.permille = 1000;
        v.hot = HOT_REST;
        v.solid = true;
        break;
    case PSTATUS_ERROR:
        v.show = true;
        v.tone = PBAR_FAIL;
        v.permille = fill(r);
        v.hot = HOT_REST;
        break;
    case PSTATUS_DONE:
        v.show = true;
        v.tone = PBAR_DONE;
        v.permille = 1000;
        v.hot = HOT_RUN;
        v.solid = true;
        v.finish = true;
        break;
    default:
        break;
    }
    return v;
}

pbar_mark_t pbar_mark(const pstatus_record_t *r)
{
    if (!r) return PBAR_MARK_IDLE;
    switch (r->state) {
    case PSTATUS_WORKING:
        return r->paused ? PBAR_MARK_HOLD
             : r->progress < 0 ? PBAR_MARK_SPIN : PBAR_MARK_RUN;
    case PSTATUS_BLOCKED:
        return r->kind == PSTATUS_KIND_PERMISSION ? PBAR_MARK_ALLOW
             : r->kind == PSTATUS_KIND_QUESTION ? PBAR_MARK_ASK
             : r->kind == PSTATUS_KIND_AUTH ? PBAR_MARK_AUTH : PBAR_MARK_WAIT;
    case PSTATUS_DONE:  return PBAR_MARK_DONE;
    case PSTATUS_ERROR: return PBAR_MARK_FAIL;
    default:            return PBAR_MARK_IDLE;
    }
}

const char *pbar_tone_name(int tone)
{
    static const char *const NAME[] = { "run", "pause", "wait", "fail", "done" };
    return tone >= 0 && tone <= PBAR_DONE ? NAME[tone] : "?";
}
