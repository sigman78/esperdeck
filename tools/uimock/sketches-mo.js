// sketches-mo.js — round 2: modern tiles. No frames. A part is a plain
// slab with half-cell top and bottom edges on a slate screen. Tone
// shows depth. Colour is an accent, not a wall.
//
// Rules the helpers enforce:
//   - A label sits on the centre row of its part. An off-centre label
//     is a draw error.
//   - A helper reports a part that does not fit. It never drops one in silence.
//   - Chosen and focused are different looks.
//   - An edged part sits on the screen background, never on a panel.

import {
  S, C, G, BOLD, LEFT, CENTER, RIGHT, WIDE, COMPACT, ID_BACK,
  rect, cutTop, cutBottom, cutLeft, cutRight, inset, center,
  grid, gridCell, gridCapacity, pageCount, pageClamp, spinnerGlyph, profAccent,
  statusBar, toast, SB, NOTE,
  entryFirst, codePlan, qrW, qrH, qrRows, qrGlyph, QR_ZONE, fakeQr, wrapLines, stepLines,
} from './kit.js';
import { PROFILES, PROFILES32, TERM_LINES, WIFI_UP, WIFI_DOWN, WIFI_FULL,
  KBD_UP, KBD_NONE, KBD_FULL } from './fixtures.js';

const MO_ID = {
  HOST: 2000, PILL: 2100, PREV: 2200, NEXT: 2201, HUB: 2300, OPT: 2400,
  BTN: 2600, KEY: 2700, FIELD: 2800, ROW: 2900, MORE: 3000, NOTE: 3100,
};
const MO_TERM_FG = 0x57EA;
const moLen = (s) => Array.from(String(s)).length;
// Key focus is one colour on every part. No other state uses it.
const MO_FOCUS = C.AMBER;
// The hue of a label beside its value.
const MO_LABEL = C.CYAN;

// Text with its units dimmed: a word right after a number is a unit.
// A number is digits with at most one `.` or `:` part, so an address is not one.
// `value` and `unit` are styles. On a one-colour surface pass the same.
function moUnits(ui, r, text, value, unit, align = LEFT) {
  ui.text(r, text, value, align);
  if (value === unit) return;
  const cs = Array.from(String(text)), n = Math.min(cs.length, r.w);
  const x0 = r.x + (align === CENTER ? (r.w - n) >> 1 : align === RIGHT ? r.w - n : 0);
  const last = cs.length > r.w ? n - 1 : n;
  let i = 0, afterNumber = false;
  while (i < cs.length) {
    if (cs[i] === ' ') { i++; continue; }
    let j = i;
    while (j < cs.length && cs[j] !== ' ') j++;
    const word = cs.slice(i, j).join(''), number = /^[-+]?\d+(?:[.:]\d+)?$/.test(word);
    if (!number && afterNumber)
      for (let c = i; c < j && c < last; c++) ui.putch(x0 + c, r.y, cs[c], unit);
    afterNumber = number;
    i = j;
  }
}

// Paint the whole screen in the theme background.
function moScreen(ui) {
  ui.pen(C.DEFAULT);
  ui.fill(rect(0, 0, ui.cols, ui.rows), ' ', S.TEXT);
}

// Styles of one part in its present state. o:
//   - tone: 'card' neutral panel, 'tint' dark accent, 'solid' bright accent.
//   - accent, off (disabled), lit (held in the pressed look).
//   - pose: 'focus' | 'down', for a states sheet.
function moLook(ui, id, o) {
  const pose = o.pose || '';
  const focus = pose === 'focus' || (!pose && !!id && ui.focused(id));
  const down = pose === 'down' || o.lit || (!pose && !!id && ui.pressed(id));
  const a = o.accent | 0;
  if (o.off)
    return { pen: C.DEFAULT, fill: S.PANEL, edge: S.PANEL_EDGE, title: S.PANEL_MUTED,
             detail: S.PANEL_MUTED, card: true, off: true };
  if (focus || down)
    return { pen: focus ? MO_FOCUS : a, fill: S.FOCUS, edge: S.FOCUS_EDGE, title: S.FOCUS | BOLD,
             detail: S.FOCUS, hot: true, focus };
  if (o.tone === 'solid')
    return { pen: a, fill: S.BAR, edge: S.BAR_EDGE, title: S.BAR | BOLD, detail: S.BAR };
  if (o.tone === 'tint')
    return { pen: a, fill: S.WELL, edge: S.WELL_EDGE, title: S.WELL | BOLD, detail: S.WELL };
  return { pen: C.DEFAULT, fill: S.PANEL, edge: S.PANEL_EDGE,
           title: S.PANEL | (o.plain ? 0 : BOLD), detail: S.PANEL_MUTED, card: true };
}

// A slab: half-cell top and bottom edges, square corners. Needs 3 rows.
function moSlab(ui, r, k) {
  const x1 = r.x + r.w - 1, y1 = r.y + r.h - 1;
  ui.pen(k.pen);
  for (let x = r.x; x <= x1; x++) {
    ui.putch(x, r.y, G.HALF_DN, k.edge);
    ui.putch(x, y1, G.HALF_UP, k.edge);
  }
  ui.fill(rect(r.x, r.y + 1, r.w, r.h - 2), ' ', k.fill);
}

// A colour stripe: the first column of a slab, at the slab's full height.
function moStripe(ui, r, accent) {
  ui.pen(accent);
  ui.putch(r.x, r.y, G.HALF_DN, S.BAR_EDGE);
  for (let y = r.y + 1; y < r.y + r.h - 1; y++) ui.putch(r.x, y, ' ', S.BAR);
  ui.putch(r.x, r.y + r.h - 1, G.HALF_UP, S.BAR_EDGE);
  ui.pen(C.DEFAULT);
}

// Key-focus bars: a half-cell sand bar and a dark slit at each end.
// A striped part keeps its stripe as the left bar; the slit moves in one.
function moBarCol(ui, x, r, top, mid, bot, k, ms = k.fill) {
  ui.putch(x, r.y, top, k.edge);
  for (let y = r.y + 1; y < r.y + r.h - 1; y++) ui.putch(x, y, mid, ms);
  ui.putch(x, r.y + r.h - 1, bot, k.edge);
}
function moFocusBars(ui, r, k, striped) {
  if (!k.focus) return;
  ui.pen(k.pen);
  if (striped) moBarCol(ui, r.x + 1, r, G.QUAD_LR, G.LHALF, G.QUAD_UR, k);
  else moBarCol(ui, r.x, r, G.QUAD_LL, G.RHALF, G.QUAD_UL, k);
  moBarCol(ui, r.x + r.w - 1, r, G.QUAD_LR, G.LHALF, G.QUAD_UR, k);
}

// Top row of `lines` text rows centred in `h` rows.
function moCentre(y, h, lines, what) {
  if ((h - lines) & 1) throw new Error(`${what}: ${lines} line(s) cannot centre in ${h} rows`);
  return y + ((h - lines) >> 1);
}

// The one tappable part. o adds to moLook's fields:
//   - title, detail (second line), align.
//   - right: text at the right end of the title row; rightBold.
//   - units: the right-hand text is a number with a unit; dim the unit.
//   - reserve: cells kept free at the right end for a control.
//   - pad: side padding in cells, else 2 for a wide part and 1 for a narrow one.
//   - stripe: accent of a colour stripe at the left edge (card tone).
//   - detailPen: colour of a state mark in the detail, bold, on a plain card only.
// Returns { k, y, inn } for a caller that draws a control, or null.
function moPart(ui, r, id, o, act) {
  if (r.w < 4 || r.h < 3) { ui.issues.push({ kind: 'drop', text: o.title || `#${id}` }); return null; }
  if (!o.off) ui.hot(r, id, act);
  const k = moLook(ui, id, o);
  moSlab(ui, r, k);
  if (!k.off && o.stripe) moStripe(ui, r, o.stripe);
  moFocusBars(ui, r, k, !k.off && !!o.stripe);
  ui.pen(k.pen);
  const pad = o.pad || (r.w >= 10 ? 2 : 1);
  const inn = rect(r.x + pad, r.y + 1, r.w - 2 * pad, r.h - 2);
  const y = moCentre(inn.y, inn.h, o.detail ? 2 : 1, o.title);
  let w = inn.w - (o.reserve | 0);
  if (o.right) {
    const n = moLen(o.right);
    if (o.units) moUnits(ui, rect(inn.x + w - n, y, n, 1), o.right, k.title & ~BOLD, k.detail, RIGHT);
    else ui.text(rect(inn.x + w - n, y, n, 1), o.right, o.rightBold ? k.title : k.detail, RIGHT);
    w -= n + 1;
  }
  ui.text(rect(inn.x, y, w, 1), o.title, k.title, o.align || LEFT);
  if (o.detail) {
    const mark = o.detailPen && k.card && !k.off;
    if (mark) ui.pen(o.detailPen);
    ui.text(rect(inn.x, y + 1, inn.w - (o.reserve | 0), 1), o.detail, mark ? k.title : k.detail, o.align || LEFT);
  }
  ui.pen(C.DEFAULT);
  return { k, y, inn };
}

// A button: one centred label. `tone` and `accent` pick its weight.
function moBtn(ui, r, id, label, o, act) {
  return moPart(ui, r, id, { ...o, title: label, align: CENTER }, act);
}

// Own widths. A button is as wide as its label needs, never as wide as
// its row. Ten cells is the narrowest part a finger hits at the small font.
const moBtnW = (label) => Math.max(10, moLen(label) + 6);
const moActW = (title, right) => Math.max(10, moLen(title) + (right ? moLen(right) + 2 : 0) + 6);

// A flow packs parts from the left in rows of `h`, `gap` cells apart.
// A part with no room left starts the next row.
function moFlow(area, gap, h) {
  return { x0: area.x, w: area.w, gap, h, x: area.x, y: area.y };
}
function moFlowNext(f, w) {
  if (f.x > f.x0 && f.x + w > f.x0 + f.w) moFlowBreak(f);
  const r = rect(f.x, f.y, Math.min(w, f.w), f.h);
  f.x += w + f.gap;
  return r;
}
function moFlowBreak(f) {
  if (f.x > f.x0) { f.x = f.x0; f.y += f.h; }
}

// Key focus on a value control: the bars alone, over its own colours.
// The focus never hides the value.
const MO_FOCUS_LOOK = { focus: true, pen: MO_FOCUS, fill: S.FOCUS, edge: S.FOCUS_EDGE };

// The pose of a value control. Focus beats a finger.
function moValPose(ui, id, pose) {
  const focus = pose === 'focus' || (!pose && ui.focused(id));
  return { focus, down: !focus && (pose === 'down' || (!pose && ui.pressed(id))) };
}

// A caption on the page: the first column of a form row, two cells each side.
const moCapW = (caption) => moLen(caption) + 4;
function moCaption(ui, r, text) {
  ui.pen(C.DEFAULT);
  ui.text(rect(r.x + 2, moCentre(r.y, r.h, 1, text), r.w - 4, 1), text, S.TEXT, LEFT);
}

// A form on two columns: caption, control, caption, control. The second
// control column (b) is a quarter of the body, 16 to 24 cells, at its right
// edge. The first (a) takes the rest. ui_form_cols in C.
function moFormCols(body, capW, cap2W) {
  const b = Math.max(16, Math.min(24, body.w >> 2)), x1 = body.x + capW, x2 = body.x + body.w - b;
  return { capW, cap2W, x1, a: x2 - cap2W - x1, x2, b };
}
// Row `i` of a form: its captions. Returns the row's top.
function moFormRow(ui, body, g, i, cap, cap2) {
  const y = body.y + i * 3;
  moCaption(ui, rect(body.x, y, g.capW, 3), cap);
  if (cap2) moCaption(ui, rect(g.x2 - g.cap2W, y, g.cap2W, 3), cap2);
  return y;
}

// A switch: a pill of MO_SWITCH_W cells. A 4-cell knob sits at one end and
// the word in the free track. On: knob right, green. Off: knob left, grey.
// A finger washes the track. Its caption is the caller's.
const MO_SWITCH_W = 10;
function moToggle(ui, r, id, on, o, act) {
  if (r.w < MO_SWITCH_W || r.h < 3) { ui.issues.push({ kind: 'drop', text: `switch #${id}` }); return; }
  const sr = rect(r.x, r.y, MO_SWITCH_W, r.h), y = moCentre(r.y, r.h, 1, 'switch');
  const { focus, down } = o.off ? {} : moValPose(ui, id, o.pose);
  if (!o.off) ui.hot(sr, id, act);
  const kn = 4, tn = MO_SWITCH_W - kn, acc = on ? C.GREEN : C.DEFAULT;
  const tk = o.off || !on && !down ? [C.DEFAULT, S.PANEL, S.PANEL_EDGE, S.PANEL_MUTED]
    : down ? [acc, S.FOCUS, S.FOCUS_EDGE, S.FOCUS | BOLD]
    : [C.GREEN, S.WELL, S.WELL_EDGE, S.WELL | BOLD];
  moSlab(ui, rect(sr.x + (on ? 0 : kn), sr.y, tn, sr.h), { pen: tk[0], fill: tk[1], edge: tk[2] });
  moSlab(ui, rect(sr.x + (on ? tn : 0), sr.y, kn, sr.h),
    o.off ? { pen: C.DEFAULT, fill: S.WELL, edge: S.WELL_EDGE } : { pen: acc, fill: S.BAR, edge: S.BAR_EDGE });
  ui.pen(tk[0]);
  ui.text(rect(sr.x + (on ? 1 : kn), y, tn - 1, 1), on ? 'On' : 'Off', tk[3], CENTER);
  if (focus) moFocusBars(ui, sr, MO_FOCUS_LOOK, false);
  ui.pen(C.DEFAULT);
}

// One choice of several: a tab bar, a segment per option, no gaps. The
// chosen one has a bold label over an accent underline. A thin tick parts
// two quiet neighbours. A finger washes a segment. Its caption is the caller's.
const moChipW = (l) => Math.max(7, moLen(l) + 4);
const moChipsW = (labels) => labels.reduce((n, l) => n + moChipW(l), 0);
function moChips(ui, r, idBase, labels, value, pick, o = {}) {
  if (moChipsW(labels) > r.w || r.h < 3) { ui.issues.push({ kind: 'drop', text: `chips #${idBase}` }); return; }
  const acc = o.accent || C.BLUE, y = moCentre(r.y, r.h, 1, 'chips'), y1 = r.y + r.h - 1;
  const sts = labels.map((l, i) => moValPose(ui, idBase + i, o.poses ? o.poses[i] : ''));
  const quiet = (s) => !s.focus && !s.down;
  let x = r.x;
  labels.forEach((l, i) => {
    const w = moChipW(l), sr = rect(x, r.y, w, r.h), chosen = i === value, s = sts[i];
    ui.hot(sr, idBase + i, { tap: () => pick(i) });
    const k = s.down ? { pen: chosen ? acc : C.DEFAULT, fill: S.FOCUS, edge: S.FOCUS_EDGE, text: S.FOCUS }
      : { pen: C.DEFAULT, fill: S.PANEL, edge: S.PANEL_EDGE, text: S.PANEL };
    moSlab(ui, sr, k);
    if (chosen) {
      ui.pen(acc);
      for (let c = 0; c < w; c++) ui.putch(x + c, y1, G.HALF_UP, S.BAR_EDGE);
    }
    if (i > 0 && quiet(s) && quiet(sts[i - 1])) {
      ui.pen(C.DEFAULT);
      ui.putch(x, y, G.LEFT_1, S.PANEL_MUTED);
    }
    ui.pen(k.pen);
    ui.text(rect(x, y, w, 1), l, k.text | (chosen ? BOLD : 0), CENTER);
    if (s.focus) moFocusBars(ui, sr, MO_FOCUS_LOOK, false);
    ui.pen(C.DEFAULT);
    x += w;
  });
}

// `< 2/3 >` cut from the right end of a header rect. Returns the rest.
function moPager(ui, header, page, pages, acts, o = {}) {
  if (pages <= 1) return header;
  const r = cutRight(header, 19), y = moCentre(r.y, r.h, 1, 'pager');
  const prev = cutLeft(r, 6), next = cutRight(r, 6);
  moBtn(ui, prev, MO_ID.PREV, '◄', { off: page <= 0, pose: o.posePrev }, acts.prev);
  moBtn(ui, next, MO_ID.NEXT, '►', { off: page >= pages - 1, pose: o.poseNext }, acts.next);
  ui.pen(C.DEFAULT);
  ui.text(rect(r.x, y, r.w, 1), `${page + 1}/${pages}`, S.TEXT | BOLD, CENTER);
  cutRight(header, 1);
  return header;
}

// Position rail at the side of a paged list: a thumb on a faint track.
function moRail(ui, r, page, pages) {
  if (pages <= 1 || r.h < 2) return;
  const thumb = Math.max(1, Math.round(r.h / pages));
  const at = Math.round((r.h - thumb) * page / (pages - 1));
  ui.pen(C.DEFAULT);
  for (let i = 0; i < r.h; i++)
    ui.putch(r.x, r.y + i, G.RHALF, i >= at && i < at + thumb ? S.MUTED : S.PANEL_EDGE);
}


// The chips of the real bar, as app_statusbar.c polls them. One cell
// each; a lit lock sits inside a plain chip.
const SB_STAIR = [0x2582, 0x2584, 0x2586, 0x2588];
const sbCell = (state, cp, accent, keep) => ({ state, cp, accent, keep });
const sbText = (s, st) => [...Array.from(s), ' '].map((ch) => sbCell(st, ch.codePointAt(0), 0, true));

function sbNet(st, level) {
  const cells = [];
  for (let i = 0; i < 4; i++) cells.push(sbCell(st, i < level ? SB_STAIR[i] : G.LOW_1, 0, i > 0));
  if (st === SB.OFF) cells[0].cp = G.CROSS;
  return { accent: C.GREEN, cells };
}

// The name, then (keyboard up) every lock word: lit amber, unlit dim.
function sbKbd(st, locks) {
  const word = (s, stt, accent) => Array.from(s).map((ch) => sbCell(stt, ch.codePointAt(0), accent, true));
  let cells = word('KBD', st, 0);
  if (st === SB.ON) {
    ['CAPS', 'NUM'].forEach((w, i) => {
      const lit = !!locks[i];
      cells = cells.concat(word(' ', st, 0), word(w, lit ? SB.ON : SB.DIM, lit ? C.AMBER : 0));
    });
  }
  return { accent: C.CYAN, cells };
}

function sbSync(n) {
  const cells = sbText('SYNC', SB.ALERT);
  cells.push(sbCell(SB.ALERT, 0x30 + n, 0, true));
  return { accent: C.AMBER, cells };
}

// The bar of a screen: the fixed chips and clock, plus its hints. `v`
// names a variant of the data for the mo-status-* gate frames.
function moBarData(touch, keys, v) {
  const s = { chips: [sbNet(SB.ON, 3), sbKbd(SB.ON, [true, false])], clock: '14:07',
              hintTouch: touch, hintKeys: keys, frame: 3 };
  switch (v) {
    case 'busy': s.chips = [sbNet(SB.BUSY, 0), sbKbd(SB.OFF, [])]; break;
    case 'busy-blink': s.chips = [sbNet(SB.BUSY, 0), sbKbd(SB.OFF, [])]; s.frame = 11; break;
    case 'alert': s.chips = [sbNet(SB.ALERT, 0), sbKbd(SB.ON, [true, false]), sbSync(2)]; break;
    case 'off': s.chips = [sbNet(SB.OFF, 0), sbKbd(SB.OFF, [])]; break;
    case 'locks-none': s.chips = [sbNet(SB.ON, 1), sbKbd(SB.ON, [false, false])]; break;
    case 'locks-both': s.chips = [sbNet(SB.ON, 4), sbKbd(SB.ON, [true, true])]; break;
    case 'note': Object.assign(s, { note: 'Host saved', tone: NOTE.PLAIN }); break;
    case 'note-good': Object.assign(s, { note: 'Connected to homelab', tone: NOTE.GOOD }); break;
    case 'note-alert': Object.assign(s, { note: 'Could not save.', tone: NOTE.ALERT }); break;
    case 'hint': s.hintTouch = 'Tap a host to connect. Hold a host for its options and more.'; break;
    case 'net-up': Object.assign(s, { xchip: 0, xtext: 'HomeAP 192.168.1.7', xw: 19 }); break;
    case 'kbd-up': Object.assign(s, { xchip: 1, xtext: 'Logitech K380', xw: 14 }); break;
    case 'net-lost':
      s.chips = [sbNet(SB.BUSY, 0), sbKbd(SB.ON, [true, false])];
      Object.assign(s, { xchip: 0, xtext: 'link lost', xw: 10 });
      break;
    case 'collapse': Object.assign(s, { xchip: 0, xtext: 'HomeAP 192.168.1.7', xw: 9 }); break;
    case 'up-note':
      Object.assign(s, { note: 'Host saved', tone: NOTE.PLAIN, xchip: 0,
                         xtext: 'Homelab-5GHz 192.168.100.200', xw: 29 });
      break;
    default: break;
  }
  return s;
}

const moBarRow = (ui, r, touch, keys, v) => statusBar(ui, r, moBarData(touch, keys, v));

// Page header. With `back` the whole slab is the back target.
// o: { path, title, note, back }. Cut pills and the pager off first.
function moHeader(ui, r, o) {
  const y = moCentre(r.y, r.h, 1, 'header');
  if (!o.back) {
    const tl = moLen(o.title);
    ui.pen(C.DEFAULT);
    ui.text(rect(r.x + 1, y, tl, 1), o.title, S.TEXT | BOLD, LEFT);
    if (o.note && r.w - tl - 3 >= moLen(o.note))
      ui.text(rect(r.x + tl + 3, y, r.w - tl - 3, 1), o.note, S.MUTED, LEFT);
    return;
  }
  const slab = r;
  ui.hot(slab, ID_BACK, o.back);
  const k = moLook(ui, ID_BACK, { tone: 'tint', accent: C.BLUE });
  moSlab(ui, slab, k);
  moFocusBars(ui, slab, k, false);
  let x = slab.x + 2;
  ui.putch(x, y, G.POINT_L, k.title);
  x += 3;
  if (o.path) {
    ui.puts(x, y, `${o.path} /`, k.detail);
    x += moLen(o.path) + 3;
  }
  const room = slab.x + slab.w - 2 - x;
  const nl = o.note ? moLen(o.note) : 0;
  ui.text(rect(x, y, room - (nl ? nl + 2 : 0), 1), o.title, k.title, LEFT);
  if (nl) ui.text(rect(slab.x + slab.w - 2 - nl, y, nl, 1), o.note, k.detail, RIGHT);
  ui.pen(C.DEFAULT);
}

// HOME's title: a bold white word over a six-colour underline, the version
// dim beside it up to its first '-'. A tight header drops the version, then
// the whole mark. Returns the cells used. ui_wordmark in C.
const MO_SPECTRUM = [C.RED, C.AMBER, C.GREEN, C.CYAN, C.BLUE, C.MAGENTA];
function moWordmark(ui, r, word, version) {
  const n = moLen(word), ver = (version || '').split('-')[0], vn = moLen(ver);
  if (r.w < 1 + n) return 0;
  const x = r.x + 1, y = moCentre(r.y, r.h, 1, 'wordmark');
  ui.pen(C.WHITE);
  ui.text(rect(x, y, n, 1), word, S.TEXT | BOLD, LEFT);
  for (let i = 0; i < n; i++) {
    ui.pen(MO_SPECTRUM[Math.trunc(i * MO_SPECTRUM.length / n)]);
    ui.putch(x + i, y + 1, G.HALF_UP, S.BAR_EDGE);
  }
  ui.pen(C.DEFAULT);
  if (!vn || r.w < 2 + n + vn) return 1 + n;
  ui.text(rect(x + n + 1, y, vn, 1), ver, S.MUTED, LEFT);
  return 2 + n + vn;
}

// Every part in its states: normal, finger down, key focus, off.
function moParts(ui) {
  moScreen(ui);
  const POSES = ['', 'down', 'focus', ''];
  const cw = Math.trunc((ui.cols - 2 - 3) / 4);
  const col = (i, y, h) => rect(1 + i * (cw + 1), y, cw, h);
  ui.pen(C.DEFAULT);
  ['normal', 'finger down', 'key focus', 'off'].forEach((t, i) =>
    ui.text(rect(1 + i * (cw + 1) + 1, 0, cw - 1, 1), t, S.MUTED, LEFT));
  let y = 1;
  POSES.forEach((pose, i) => moPart(ui, col(i, y, 4), 1 + i, {
    title: 'nas', detail: 'pi@nas.lan', stripe: C.GREEN, pose, off: i === 3 }));
  y += 4;
  POSES.forEach((pose, i) => moBtn(ui, col(i, y, 3), 11 + i, 'Connect',
    { tone: 'solid', accent: C.GREEN, pose, off: i === 3 }));
  y += 3;
  POSES.forEach((pose, i) => moToggle(ui, col(i, y, 3), 21 + i, i !== 0,
    { pose, off: i === 3 }));
  y += 3;
  if (ui.rows - y >= 6) {
    const half = Math.trunc((ui.cols - 3) / 2), cw = moCapW('Tint');
    const choice = (x, id, poses) => {
      moCaption(ui, rect(x, y, cw, 3), 'Tint');
      moChips(ui, rect(x + cw, y, half - cw, 3), id, ['color', 'green'], 0, () => {}, { poses });
    };
    choice(1, 31, ['', 'focus']);
    choice(2 + half, 35, ['focus', 'down']);
    y += 3;
  }
  if (ui.rows - y >= 3) {
    const row = rect(1, y, ui.cols - 2, 3);
    const rest = moPager(ui, row, 1, 3, {}, {});
    const h = Math.trunc((rest.w - 1) / 2);
    moPart(ui, rect(rest.x, y, h, 3), 41, { title: 'HomeAP', right: '-55 dBm', units: true });
    moBtn(ui, rect(rest.x + h + 1, y, rest.w - h - 1, 3), 42, 'Delete', { tone: 'tint', accent: C.RED });
    y += 3;
  }
  if (ui.rows - y >= 1) moBarRow(ui, rect(0, ui.rows - 1, ui.cols, 1), 'Hold a host for options', '');
}

// Slate screen, then header, body and status rects. Header and body
// share the side margin.
function moPage(ui) {
  moScreen(ui);
  const m = ui.metrics(), r = rect(0, 0, ui.cols, ui.rows);
  const status = cutBottom(r, 1), body = inset(r, m.margin, 0), header = cutTop(body, 3);
  return { header, body, status, m };
}

// Columns of a tile grid: as many tiles of `min` cells as fit, two at least.
const moCols = (w, min, gap) => Math.max(2, Math.trunc((w + gap) / (min + gap)));

// The first key focus of a screen: its main part, not a header button.
function moFirst(ui, id) {
  if (!ui.inter.focus) ui.inter.focus = id;
}

// Buttons cut from the right end of a header rect. Returns the rest.
function moPills(ui, header, pills) {
  for (const p of [...pills].reverse()) {
    moBtn(ui, cutRight(header, moLen(p.label) + 4), p.id, p.label, p.o || {}, p.act);
    cutRight(header, 1);
  }
  return header;
}

// A text panel: label and value lines. Not a touch target.
// A row is [label, value, valuePen, labelPen, tail, tailPen]. A pen
// makes its text bold: colour marks a state, never decoration.
// A plain label takes the label hue. A plain value dims its units.
function moInfo(ui, r, rows, stripe) {
  if (r.h !== rows.length + 2) throw new Error(`info: ${rows.length} lines need ${rows.length + 2} rows`);
  moSlab(ui, r, moLook(ui, 0, {}));
  if (stripe) moStripe(ui, r, stripe);
  const lw = rows.reduce((n, [l]) => Math.max(n, moLen(l)), 0) + 2;
  rows.forEach(([label, value, pen, labelPen, tail, tailPen], i) => {
    const y = r.y + 1 + i, vx = r.x + 2 + lw, vw = r.w - 4 - lw;
    ui.pen(labelPen || MO_LABEL);
    ui.text(rect(r.x + 2, y, lw, 1), label, labelPen ? S.PANEL | BOLD : S.PANEL_MUTED, LEFT);
    ui.pen(pen | 0);
    if (pen) ui.text(rect(vx, y, vw, 1), value, S.PANEL | BOLD, LEFT);
    else moUnits(ui, rect(vx, y, vw, 1), value, S.PANEL, S.PANEL_MUTED);
    if (tail) {
      ui.pen(tailPen | 0);
      ui.text(rect(vx + moLen(value) + 2, y, vw - moLen(value) - 2, 1), tail, S.PANEL | BOLD, LEFT);
    }
  });
  ui.pen(C.DEFAULT);
}

// A form field: an optional label, then the value. Editing lights it and
// puts a caret on character o.caret (default: after the last). A long value
// scrolls to keep the caret in view, as ui_entry_at does.
// o.bad marks an invalid value: red stripe, red text, a mark at the end.
function moField(ui, r, id, label, value, o, act) {
  const p = moPart(ui, r, id, { title: '', accent: C.CYAN, lit: o.edit, stripe: o.bad ? C.RED : 0 }, act);
  if (!p) return;
  const k = p.k, lw = label ? o.lw || 10 : 0, vx = p.inn.x + lw, vw = p.inn.w - lw;
  const cs = Array.from(value), n = cs.length, room = vw - (o.bad ? 2 : 0);
  const caret = Math.max(0, Math.min(o.caret === undefined ? n : o.caret, n));
  const first = o.edit && n > room - 1 ? entryFirst(n, caret, room) : 0;
  const shown = o.mask ? '•'.repeat(n - first) : cs.slice(first).join('');
  if (label) {
    ui.pen(k.card ? MO_LABEL : k.pen);
    ui.text(rect(p.inn.x, p.y, lw - 1, 1), label, k.detail, LEFT);
  }
  ui.pen(o.bad && k.card ? C.RED : k.pen);
  ui.text(rect(vx, p.y, room, 1), shown, k.title, LEFT);
  if (o.bad) ui.putch(p.inn.x + p.inn.w - 1, p.y, '!', k.title);
  ui.pen(k.pen);
  if (o.edit) {
    const under = caret < n ? (o.mask ? '•' : cs[caret]) : ' ';
    ui.pen(C.WHITE);
    ui.putch(Math.min(vx + caret - first, vx + vw - 1), p.y, under, S.BAR);
  }
  ui.pen(C.DEFAULT);
}

// "user@host:port  key" in parts.
function moParse(where) {
  const m = /^([^@]+)@([^:]+):(\d+)(\s+key)?/.exec(where);
  return m ? { user: m[1], host: m[2], port: m[3], key: !!m[4] }
           : { user: '', host: where, port: '22', key: false };
}
const moHostOf = (st) => (st.hosts || PROFILES)[st.host | 0] || PROFILES[0];

// HOME: a host per tile. A tap connects. A hold opens the host page.
// New, Setup and Lock sit in the header, so no host count hides them.
// The wordmark is the title; the pager alone tells the page.
const MO_VERSION = 'v0.9-120-g336c20d-dirty';
function moHome(ui, app) {
  const st = app.state, pg = moPage(ui), hosts = st.hosts || PROFILES;
  const g = grid(pg.body, moCols(pg.body.w, 30, pg.m.gutter), 4, pg.m.gutter, 0);
  const per = gridCapacity(g), pages = pageCount(hosts.length, per);
  st.page = pageClamp(st.page | 0, hosts.length, per);
  moFirst(ui, MO_ID.HOST + st.page * per);
  const head = moPills(ui, pg.header, [
    ...(st.pair ? [{ id: MO_ID.PILL + 3, label: 'Pair', o: { tone: 'tint', accent: C.CYAN } }] : []),
    { id: MO_ID.PILL, label: '+ New', act: { tap: () => { st.host = -1; app.go('mo-edit'); } } },
    { id: MO_ID.PILL + 1, label: 'Setup', act: { tap: () => app.go('mo-setup') } },
    { id: MO_ID.PILL + 2, label: 'Lock', act: { tap: () => app.go('mo-unlock') } },
  ]);
  const rest = moPager(ui, head, st.page, pages,
    { prev: { tap: () => st.page-- }, next: { tap: () => st.page++ } });
  moWordmark(ui, rest, 'CYBERDECK', st.version || MO_VERSION);
  const first = st.page * per, shown = Math.min(per, hosts.length - first);
  // Arrow keys turn the page at its edges (pageStep); the viewer reads this.
  ui.paged = { base: MO_ID.HOST, count: hosts.length, cols: g.ncols, per,
               go: (to) => { st.page = Math.trunc(to / per); } };
  for (let i = 0; i < shown; i++) {
    const n = first + i, p = hosts[n], w = moParse(p.where);
    const act = { tap: () => { st.host = n; app.go('mo-connect'); },
                  hold: () => { st.host = n; app.go('mo-host'); } };
    const last = st.lastRow && i === Math.trunc((shown - 1) / g.ncols) * g.ncols;
    moPart(ui, gridCell(g, i), MO_ID.HOST + n, {
      title: p.name, detail: `${w.user}@${w.host}${w.port === '22' ? '' : `:${w.port}`}`,
      stripe: profAccent(p.name), right: i < 9 ? String(i + 1) : '',
      pose: last ? 'focus' : '' }, act);
    if (i < 9) ui.key(String(i + 1), act.tap);
  }
  moBarRow(ui, pg.status, 'Tap to connect. Hold for options.', '↵ connect  Space options  1-9',
    st.bar);
}

// The host page: what a hold on a tile opens.
function moHost(ui, app) {
  const st = app.state, pg = moPage(ui), p = moHostOf(st), w = moParse(p.where);
  moHeader(ui, pg.header, { path: 'Hosts', title: p.name, back: { tap: () => app.back() } });
  const body = pg.body;
  moInfo(ui, cutTop(body, 6), [
    ['Address', `${w.host}  port ${w.port}`], ['User', w.user],
    ['Sign-in', w.key ? 'key deck-ed25519' : 'password, stored'],
    ['Host key', 'SHA256:9fK2..Qm4c', 0, 0, '✓ pinned', C.GREEN],
  ], profAccent(p.name));
  // One row for what you do with the host, one for its place in the list.
  const f = moFlow(body, pg.m.gutter, 3);
  const btn = (n, label, o, tap) => moBtn(ui, moFlowNext(f, moBtnW(label)), MO_ID.BTN + n, label, o, { tap });
  btn(0, 'Connect', { tone: 'solid', accent: C.GREEN }, () => app.go('mo-connect'));
  btn(1, 'Edit', {}, () => app.go('mo-edit'));
  btn(2, 'Delete', { tone: 'tint', accent: C.RED }, () => { st.ask = null; app.go('mo-confirm'); });
  moFlowBreak(f);
  btn(3, '↑ Move earlier', {}, () => { app.note = 'moved'; });
  btn(4, '↓ Move later', {}, () => { app.note = 'moved'; });
  moBarRow(ui, pg.status,app.note || 'The bar at the top goes back.', '↵ choose  Esc back');
}

// A question as its own page: a text panel, then the two answers.
// The safe answer comes first, so it holds the first key focus.
// st.ask: { title, lines, verb, accent, yes() }. Without it: delete a host.
function moConfirm(ui, app) {
  const st = app.state, pg = moPage(ui), p = moHostOf(st);
  const ask = st.ask || { title: `Delete ${p.name}?`, verb: 'Delete',
    lines: ['The entry and its stored password go.', 'Its pinned host key goes too.'] };
  const accent = ask.accent || C.RED, yes = ask.yes || (() => app.home());
  const area = rect(pg.body.x, pg.header.y, pg.body.w, pg.header.h + pg.body.h);
  const box = center(area, Math.min(area.w, 46), 9), card = cutTop(box, 6);
  moSlab(ui, card, moLook(ui, 0, {}));
  moStripe(ui, card, accent);
  ui.text(rect(card.x + 2, card.y + 1, card.w - 4, 1), ask.title, S.PANEL | BOLD, LEFT);
  ask.lines.forEach((l, i) =>
    ui.text(rect(card.x + 2, card.y + 3 + i, card.w - 4, 1), l, S.PANEL_MUTED, LEFT));
  const f = moFlow(box, pg.m.gutter, 3);
  moBtn(ui, moFlowNext(f, moBtnW('Cancel')), MO_ID.BTN, 'Cancel', {}, { tap: () => app.back() });
  moBtn(ui, moFlowNext(f, moBtnW(ask.verb)), MO_ID.BTN + 1, ask.verb, { tone: 'solid', accent }, { tap: yes });
  moBarRow(ui, pg.status,'', '←→ move  ↵ choose  Esc cancel');
}

const MO_FIELDS = [
  { key: 'name' }, { key: 'user' }, { key: 'host' }, { key: 'port' },
  { key: 'pass', mask: true }, { key: 'cmd' },
];

// Keys stored on the deck, as the host form lists them.
const MO_KEYS = [{ id: 'deck-ed25519', type: 'ssh-ed25519' }, { id: 'work-rsa', type: 'ssh-rsa' }];

// Title and dim right text of the Sign-in part, `cap` cells inside. The
// list is password, then the stored keys; the right text is the place in
// it, after the key type where that fits. pf_signin_text in app_profile.c.
function moSigninText(f, keys, cap) {
  const n = 1 + keys.length;
  if (f.auth !== 1) return { title: 'password', right: n > 1 ? `1/${n}` : '' };
  const at = keys.findIndex((k) => k.id === f.key);
  if (at < 0) return { title: f.key ? `key ${f.key} (missing)` : 'key, none stored', right: '' };
  const title = `key ${keys[at].id}`, type = keys[at].type, pos = `${at + 2}/${n}`;
  const both = type && moLen(title) + moLen(type) + moLen(pos) + 4 <= cap;
  return { title, right: both ? `${type}  ${pos}` : pos };
}

// Sign-in steps password -> each stored key -> password. pf_signin_step.
function moSigninStep(f, keys) {
  const at = keys.findIndex((k) => k.id === f.key);
  if (f.auth !== 1) { f.auth = 1; f.key = keys.length ? keys[0].id : f.key; }
  else if (keys.length && at >= 0 && at + 1 < keys.length) f.key = keys[at + 1].id;
  else if (keys.length && at < 0) f.key = keys[0].id;
  else f.auth = 0;
}

// The host form. Save sits in the header. The header bar is Cancel.
// st.edit: the entry in typing, else -1. st.caret: its caret. st.keys: the stored keys.
function moEdit(ui, app) {
  const st = app.state, pg = moPage(ui), isNew = st.host === -1;
  if (!st.form || st.formFor !== st.host) {
    const p = moHostOf(st), w = moParse(p.where);
    st.form = isNew ? { name: '', user: '', host: '', port: '22', pass: '', auth: 0, key: '',
      show: false, via: 0, echo: 0, cmd: '' }
      : { name: p.name, user: w.user, host: w.host, port: w.port, pass: 'hunter22',
          auth: w.key ? 1 : 0, key: w.key ? MO_KEYS[0].id : '', show: false, via: 0, echo: 0,
          cmd: '' };
    st.formFor = st.host;
    st.formWas = JSON.stringify(st.form);
    st.orig = isNew ? '' : p.name;
    st.edit = -1;
  }
  const f = st.form, body = pg.body, keys = st.keys || MO_KEYS;
  moFirst(ui, MO_ID.FIELD);
  const changed = JSON.stringify(f) !== st.formWas;
  const port = /^\d+$/.test(f.port) && +f.port >= 1 && +f.port <= 65535;
  // An untouched new form shows no red yet. Save stays off until it is valid.
  const bad = { port: !port, name: !f.name, host: !f.host, user: !f.user, key: f.auth === 1 && !f.key };
  const wrong = Object.values(bad).some(Boolean);
  const alert = bad.port ? 'Port: a number from 1 to 65535.'
    : bad.name && changed ? 'A host needs a name.'
    : bad.host && changed ? 'A host needs an address.'
    : bad.user && changed ? 'A host needs a user.'
    : bad.key ? 'No stored key. Setup, Hosts imports one.' : '';
  const leave = () => { st.form = null; app.back(); };
  // A changed form asks first. An unchanged form leaves at once.
  const cancel = () => {
    st.edit = -1;
    if (!changed) { leave(); return; }
    st.ask = { title: 'Discard the changes?', verb: 'Discard', accent: C.AMBER,
      lines: [isNew ? 'The new host is not stored.' : 'This host keeps its old values.', ''],
      yes: () => { app.back(); leave(); } };
    app.go('mo-confirm');
  };
  const head = moPills(ui, pg.header, [{ id: MO_ID.PILL, label: 'Save',
    o: { tone: 'solid', accent: C.GREEN, off: wrong }, act: { tap: leave } }]);
  moHeader(ui, head, { path: 'Hosts', title: isNew ? 'New host' : `Edit ${st.orig}`,
    back: { tap: cancel } });
  ui.key('Escape', cancel);
  const key = f.auth === 1;
  const g = moFormCols(body, moCapW('Passphrase'), moCapW('User'));
  const field = (i, r) => {
    const d = MO_FIELDS[i], edit = st.edit === i;
    moField(ui, r, MO_ID.FIELD + i, '', f[d.key],
      { edit, caret: st.caret, mask: d.mask && !f.show,
        bad: d.key !== 'pass' && bad[d.key] && (changed || d.key === 'port') },
      { tap: () => { st.edit = edit ? -1 : i; st.caret = Array.from(f[d.key]).length; } });
  };
  let y = moFormRow(ui, body, g, 0, 'Name', 'User');
  field(0, rect(g.x1, y, g.a, 3));
  field(1, rect(g.x2, y, g.b, 3));
  y = moFormRow(ui, body, g, 1, 'Host', 'Port');
  field(2, rect(g.x1, y, g.a, 3));
  field(3, rect(g.x2, y, 9, 3));
  // Five rows on every font: the 66x20 grid holds five.
  y = moFormRow(ui, body, g, 2, 'Sign-in', 'Via');
  moPart(ui, rect(g.x1, y, g.a, 3), MO_ID.OPT, moSigninText(f, keys, g.a - 4),
    { tap: () => { moSigninStep(f, keys); st.edit = -1; } });
  moChips(ui, rect(g.x2, y, g.b, 3), MO_ID.OPT + 2, ['ssh', 'mosh'], f.via,
    (i) => { f.via = i; st.edit = -1; });
  y = moFormRow(ui, body, g, 3, key ? 'Passphrase' : 'Password', 'Show');
  field(4, rect(g.x1, y, g.a, 3));
  moToggle(ui, rect(g.x2, y, MO_SWITCH_W, 3), MO_ID.OPT + 4, f.show, {},
    { tap: () => { f.show = !f.show; } });
  // Command takes the whole row unless the Echo control sits beside it.
  const mosh = f.via === 1, ECHO = ['off', 'adaptive', 'always'];
  y = moFormRow(ui, body, g, 4, 'Command', mosh ? 'Echo' : undefined);
  field(5, rect(g.x1, y, mosh ? g.a : g.x2 + g.b - g.x1, 3));
  if (mosh) {
    moPart(ui, rect(g.x2, y, moActW('adaptive'), 3), MO_ID.OPT + 5,
      { title: ECHO[f.echo], pad: 3 }, { tap: () => { f.echo = (f.echo + 1) % 3; st.edit = -1; } });
  }
  y += 3;
  if (alert && y < body.y + body.h) {
    ui.pen(C.RED);
    ui.text(rect(body.x + 2, y, body.w - 4, 1), alert, S.TEXT | BOLD, LEFT);
    ui.pen(C.DEFAULT);
  }
  if (st.edit >= 0) {
    const d = MO_FIELDS[st.edit], cs = Array.from(f[d.key]);
    const caret = Math.min(st.caret === undefined ? cs.length : st.caret, cs.length);
    ui.key('text', (ch) => {
      if (d.key === 'port' && !/^\d$/.test(ch)) return;
      if (d.key === 'name' && /[[\]]/.test(ch)) return;
      f[d.key] = [...cs.slice(0, caret), ch, ...cs.slice(caret)].join('');
      st.caret = caret + 1;
    });
    ui.key('Backspace', () => {
      if (caret === 0) return;
      f[d.key] = [...cs.slice(0, caret - 1), ...cs.slice(caret)].join('');
      st.caret = caret - 1;
    });
    const done = () => { st.edit = -1; };
    ui.key('Enter', done);
    ui.key('Escape', done);
    // Up and down leave the field. Left and right move the caret.
    ui.key('ArrowUp', done);
    ui.key('ArrowDown', done);
    ui.key('ArrowLeft', () => { st.caret = Math.max(0, caret - 1); });
    ui.key('ArrowRight', () => { st.caret = Math.min(cs.length, caret + 1); });
  }
  moBarRow(ui, pg.status,st.edit >= 0 ? 'Type on the keyboard.' : 'Tap a field to change it.',
    st.edit >= 0 ? 'type  ↵ done  ↑↓ leave' : '↵ change  Esc cancel');
}

// The by-hand network form: SSID, password, a show switch. Save sits in the
// header. It stays off without an SSID, or with a password of 1 to 7 characters.
// st.wa holds the draft. st.edit is the entry in typing (0 SSID, 1 password).
function moWifiAdd(ui, app) {
  const st = app.state, pg = moPage(ui), body = pg.body;
  if (!st.wa) { st.wa = { ssid: '', pass: '', show: false }; st.edit = -1; }
  const f = st.wa;
  moFirst(ui, MO_ID.FIELD);
  const passBad = f.pass.length > 0 && f.pass.length < 8;
  const wrong = !f.ssid || passBad;
  const leave = () => { st.wa = null; app.back(); };
  const cancel = () => {
    st.edit = -1;
    if (!f.ssid && !f.pass) { leave(); return; }
    st.ask = { title: 'Discard the network?', verb: 'Discard', accent: C.AMBER,
      lines: ['It is not saved.', ''], yes: () => { app.back(); leave(); } };
    app.go('mo-confirm');
  };
  const head = moPills(ui, pg.header, [{ id: MO_ID.PILL, label: 'Save',
    o: { tone: 'solid', accent: C.GREEN, off: wrong }, act: { tap: leave } }]);
  moHeader(ui, head, { path: 'Wi-Fi', title: 'Add network', back: { tap: cancel } });
  ui.key('Escape', cancel);
  const keys = ['ssid', 'pass'];
  const field = (i, r, o) => {
    const edit = st.edit === i;
    moField(ui, r, MO_ID.FIELD + i, '', f[keys[i]], { edit, caret: st.caret, ...o },
      { tap: () => { st.edit = edit ? -1 : i; st.caret = Array.from(f[keys[i]]).length; } });
  };
  // The host form's captions; the entry stops at 40 cells, Show follows it.
  const g = moFormCols(body, moCapW('Password'), moCapW('Show'));
  g.a = Math.min(40, body.w - g.capW - g.cap2W - MO_SWITCH_W);
  g.x2 = g.x1 + g.a + g.cap2W;
  let y = moFormRow(ui, body, g, 0, 'Network');
  field(0, rect(g.x1, y, g.a, 3), {});
  y = moFormRow(ui, body, g, 1, 'Password', 'Show');
  field(1, rect(g.x1, y, g.a, 3), { mask: !f.show, bad: passBad });
  moToggle(ui, rect(g.x2, y, MO_SWITCH_W, 3), MO_ID.OPT + 4, f.show, {},
    { tap: () => { f.show = !f.show; } });
  if (passBad && body.h > 6) {
    ui.pen(C.RED);
    ui.text(rect(body.x + 2, body.y + 6, body.w - 4, 1), 'Password needs 8 to 63 characters',
      S.TEXT | BOLD, LEFT);
    ui.pen(C.DEFAULT);
  }
  if (st.edit >= 0) {
    const k = keys[st.edit], max = st.edit ? 63 : 32, cs = Array.from(f[k]);
    const caret = Math.min(st.caret === undefined ? cs.length : st.caret, cs.length);
    ui.key('text', (ch) => {
      if (cs.length >= max) return;
      f[k] = [...cs.slice(0, caret), ch, ...cs.slice(caret)].join('');
      st.caret = caret + 1;
    });
    ui.key('Backspace', () => {
      if (caret === 0) return;
      f[k] = [...cs.slice(0, caret - 1), ...cs.slice(caret)].join('');
      st.caret = caret - 1;
    });
    const done = () => { st.edit = -1; };
    ui.key('Enter', done);
    ui.key('Escape', done);
    ui.key('ArrowUp', done);
    ui.key('ArrowDown', done);
    ui.key('ArrowLeft', () => { st.caret = Math.max(0, caret - 1); });
    ui.key('ArrowRight', () => { st.caret = Math.min(cs.length, caret + 1); });
  }
  moBarRow(ui, pg.status, st.edit >= 0 ? 'Type on the keyboard.' : 'Tap a field to change it.',
    st.edit >= 0 ? 'type  ↵ done  ↑↓ leave' : '↵ change  Esc cancel');
}

// The Wi-Fi manager and the saved networks a frame shows (st.wifi).
const moNets = (st) => st.wifi || WIFI_UP;
const moJoined = (w, n) => w.state === 'up' && n.ssid === w.ssid;

// Signal word: the same cuts as the status chip (SB_RSSI_FAIR, SB_RSSI_WEAK).
const moSignal = (rssi) => (rssi > -67 ? ['good', C.GREEN] : rssi > -78 ? ['fair', C.AMBER] : ['weak', C.RED]);

// The info panel of the Wi-Fi section: lines and the stripe accent.
function moWifiPanel(st) {
  const w = moNets(st), up = w.state === 'up', [word, pen] = moSignal(w.rssi);
  return { stripe: up ? C.GREEN : 0, rows: [
    ['Network', up ? w.ssid : w.state],
    ['Address', up ? w.ip : '-'],
    ['Gateway', up ? w.gw : '-'],
    up && w.rssi ? ['Signal', `${w.rssi} dBm`, 0, 0, word, pen] : ['Signal', '-'],
  ] };
}

// One tile per saved network, in preference order.
const moWifiRows = (st) => moNets(st).nets.map((n, i) => {
  const joined = moJoined(moNets(st), n);
  return { title: n.ssid, right: String(i + 1), stripe: joined ? C.GREEN : 0,
           detail: joined ? '✓ joined' : n.pw === 'locked' ? 'locked' : 'saved',
           detailPen: joined ? C.GREEN : 0 };
});

// The BLE keyboard service and its bonds a frame shows (st.kbd).
const moKbds = (st) => st.kbd || KBD_UP;
const moKbdLabel = (b) => b.name || b.addr;

// The info panel of the Keyboard section: the connected keyboard, or the state word.
function moKbdPanel(st) {
  const k = moKbds(st), up = k.bonds.find((b) => b.up);
  return { stripe: up ? C.GREEN : k.state === 'idle' ? 0 : C.AMBER, rows: [
    ['Keyboard', up ? up.name || 'connected' : k.state],
    ['Address', up ? up.addr : '-'],
  ] };
}

// One tile per bonded keyboard.
const moKbdRows = (st) => moKbds(st).bonds.map((b) => ({
  title: moKbdLabel(b), stripe: b.up ? C.GREEN : 0,
  detail: b.up ? '✓ connected' : 'paired', detailPen: b.up ? C.GREEN : 0,
}));

const moHostRows = (st) => (st.hosts || PROFILES).map((p) => {
  const w = moParse(p.where);
  return { title: p.name, detail: `${w.user}@${w.host}${w.port === '22' ? '' : `:${w.port}`}`,
           stripe: profAccent(p.name) };
});

// The savers and which of them a frame shows ticked (st.savers).
const MO_SAVERS = [['rain', 'paints the clock'], ['fire', 'burns the clock'], ['life', 'eats the clock'],
  ['sparks', 'lights the clock'], ['snow', 'caps the clock']];
const moSaversOn = (st) => st.savers || [true, true, false, false, true];

// One tile per saver. A ticked saver takes its turn on the idle screen.
const moSaverRows = (st) => MO_SAVERS.map(([title, detail], i) => {
  const on = moSaversOn(st)[i];
  return { title, detail, right: on ? '✓ on' : 'off', stripe: on ? C.GREEN : 0, plain: !on };
});

// A tap ticks a saver or unticks it. The last ticked saver stays.
function moSaverTap(st, n, app) {
  const on = moSaversOn(st).slice();
  if (on[n] && on.filter(Boolean).length === 1) { app.note = 'one saver stays on'; return; }
  on[n] = !on[n];
  st.savers = on;
}

const MO_SETUP = [
  // `panel`: a text panel above the items. `list`: rows as tiles under the
  // items, on every page of tiles; `rows` makes the tile parts, `open` runs
  // on a tap. The hosts list is shut while a session is live (st.live).
  // The store holds st.max hosts (8 on the deck); a full store shuts "+ New".
  { name: 'Hosts', note: '8 stored', list: { minW: 30, empty: 'No hosts yet.', rows: moHostRows,
      off: (st) => !!st.live, open: (st, n, app) => { st.host = n; app.go('mo-host'); } }, items: [
    { t: 'act', label: '+ New', off: (st, n) => st.live || n >= (st.max || 8), go: 'mo-edit', host: -1 },
    { t: 'act', label: 'From phone', nav: true },
    { t: 'act', label: 'From PC', nav: true }] },
  { name: 'Wi-Fi', note: 'HomeAP', panel: moWifiPanel,
    list: { minW: 24, empty: 'No saved networks.', rows: moWifiRows,
      open: (st, n, app) => { st.net = n; app.go('mo-net'); } }, items: [
    { t: 'act', label: 'Reconnect' }, { t: 'act', label: 'Add from phone', nav: true },
    { t: 'act', label: 'Add by hand', nav: true, go: 'mo-wifiadd' }] },
  { name: 'Keyboard', note: 'K380 connected', panel: moKbdPanel,
    list: { minW: 24, empty: 'No paired keyboards.', rows: moKbdRows,
      open: (st, n, app) => { st.kbdi = n; app.go('mo-kbd'); } }, items: [
    { t: 'act', label: 'Pair keyboard', nav: true },
    { t: 'act', label: 'Forget all', accent: C.RED, danger: true, ask: 'Forget every paired keyboard?' }] },
  { name: 'CRT FX', note: 'on', items: [
    { t: 'toggle', key: 'scan', label: 'Scanlines', init: true },
    { t: 'toggle', key: 'pop', label: 'Bold pop', init: true },
    { t: 'pick', key: 'phos', label: 'Phosphor', set: ['color', 'green', 'amber'], init: 0 }] },
  { name: 'Motion FX', note: 'on', items: [
    { t: 'pick', key: 'wob', label: 'Wobble', set: ['off', 'subtle', 'medium', 'deep'], init: 2 },
    { t: 'pick', key: 'wipe', label: 'Wipe in', set: ['off', '0.3 s', '0.6 s'], init: 1 },
    { t: 'pick', key: 'coll', label: 'Collapse', set: ['off', '0.2 s', '0.5 s'], init: 1 },
    { t: 'pick', key: 'stat', label: 'Static', set: ['off', 'light', 'heavy'], init: 1 }] },
  { name: 'System', note: 'font, reset', items: [
    { t: 'pick', key: 'font', label: 'Font size', set: ['8x16', '10x20', '12x24'], init: 2,
      ask: (v) => ({ title: `Restart with the ${v} font?`, verb: 'Restart', accent: C.AMBER,
        lines: ['The deck restarts to change the font.', 'An open session ends.'] }) },
    { t: 'toggle', key: 'edge', label: 'Edge scroll', init: false },
    { t: 'pick', key: 'ntf', label: 'Notifications', set: ['off', 'quiet', 'popup'], init: 2 },
    { t: 'pick', key: 'ntft', label: 'Popup time', set: ['4 s', '8 s', '15 s', 'stay'], init: 1 },
    { t: 'link', label: 'Status', text: 'bar, top line, peek', go: 'mo-section', cat: 8 },
    { t: 'act', label: 'Clear host keys', accent: C.RED, danger: true, ask: 'Clear every pinned host key?' },
    { t: 'act', label: 'Factory reset', accent: C.RED, danger: true, ask: 'Erase every host and setting?' }] },
  { name: 'Keystore', note: 'unlocked', stack: true, items: [
    { t: 'act', label: 'Lock deck', go: 'mo-unlock' }, { t: 'act', label: 'Change code', nav: true },
    { t: 'act', label: 'Remove code', accent: C.RED, danger: true, nav: true, go: 'mo-unlock' }] },
  // The timeout also sets the idle lock, so it stays live with the saver off.
  { name: 'Saver', note: 'on', items: [
    { t: 'toggle', key: 'sv', label: 'Saver', init: true },
    { t: 'pick', key: 'saver', label: 'Saver + lock', unit: 'min', set: ['1', '3', '5', '10', '30'], init: 2 }],
    list: { minW: 24, empty: '', rows: moSaverRows, open: moSaverTap,
      off: (st) => !!st.opt && st.opt.sv === false } },
  // Not on the hub: System's Status item opens it, and so does Settings on
  // the status page. `up` is the section Back returns to.
  { name: 'Status', sub: true, up: 5, items: [
    { t: 'toggle', key: 'pbar', label: 'Progress bar', init: true },
    { t: 'pick', key: 'line', label: 'Top line', set: ['off', 'working', 'always'], init: 1 },
    { t: 'toggle', key: 'peek', label: 'Tree peek', init: true },
    { t: 'pick', key: 'wait', label: 'Needs you', set: ['stay', 'brief', 'silent'], init: 0 },
    { t: 'pick', key: 'result', label: 'Result', set: ['stay', 'brief', 'silent'], init: 1 }] },
];

// Setup hub: a section per tile, with its present state as the detail.
function moSetup(ui, app) {
  const st = app.state, pg = moPage(ui);
  moHeader(ui, pg.header, { title: 'Setup', back: { tap: () => app.back() } });
  const g = grid(pg.body, moCols(pg.body.w, 24, pg.m.gutter), 4, pg.m.gutter, 0);
  MO_SETUP.forEach((c, i) => !c.sub && moPart(ui, gridCell(g, i), MO_ID.HUB + i,
    { title: c.name, detail: c.note, right: '›' },
    { tap: () => { st.cat = i; st.spage = 0; app.go('mo-section'); } }));
  moBarRow(ui, pg.status,'The bar at the top goes back.', '↵ open  Esc back');
}

// The tiles of a section list in `area`, as HOME draws a host; or the empty
// text. list.off shuts the rows. st.tileFocus lights the first tile of the
// page. Arrows at a page edge turn it (ui.paged).
function moSectionList(ui, app, list, rows, area, gx, L) {
  const st = app.state;
  if (!rows.length) {
    ui.pen(C.DEFAULT);
    ui.text(rect(area.x + 1, area.y, area.w - 2, 1), list.empty, S.MUTED, LEFT);
    return;
  }
  const g = grid(area, L.tcols, 4, gx, 0), first = st.spage * L.tper;
  ui.paged = { base: MO_ID.HOST, count: rows.length, cols: L.tcols, per: L.tper,
               go: (to) => { st.spage = Math.trunc(to / L.tper); } };
  for (let i = 0; i < L.tper && first + i < rows.length; i++) {
    const n = first + i;
    moPart(ui, gridCell(g, i), MO_ID.HOST + n, {
      ...rows[n], off: !!(list.off && list.off(st)), pose: st.tileFocus && i === 0 ? 'focus' : '' },
    { tap: () => list.open(st, n, app) });
  }
}

// One section. A switch, a choice or a link takes a row: its caption in
// the page's caption column, then the control. A link is a part that
// opens another section. A choice shows every option, so no value
// hides behind a cycle. Actions keep their own width and pack from the left.
function moSection(ui, app) {
  const st = app.state, pg = moPage(ui), c = MO_SETUP[st.cat | 0], body = pg.body;
  const gx = pg.m.gutter;
  st.opt = st.opt || {};
  // The panel takes the top of the body; the rows and tiles lay out below.
  const panel = c.panel ? c.panel(st) : null;
  const pan = panel ? cutTop(body, panel.rows.length + 2) : null;
  // A switch or a choice takes a row; actions keep their own width. A
  // stacked page gives every action its own row at one width (MENU_STACK_MIN_W).
  const actW = (it) => moActW(it.label, it.nav ? '›' : '');
  const stackW = c.stack ? c.items.reduce((w, it) => (it.t === 'act' ? Math.max(w, actW(it)) : w), 24) : 0;
  const own = (it) => stackW || actW(it);
  const pack = (room, danger) => {
    const out = [];
    let open = null, used = 0;
    c.items.forEach((it, n) => {
      if (!!it.danger !== danger) return;
      const row = it.t !== 'act' || !!c.stack;
      const cell = { it, id: MO_ID.OPT + n * 8, w: it.t !== 'act' ? room : Math.min(own(it), room) };
      if (row) { out.push([cell]); open = null; }
      else if (open && used + gx + cell.w <= room) { open.push(cell); used += gx + cell.w; }
      else { open = [cell]; out.push(open); used = cell.w; }
    });
    return out;
  };
  // Plain rows fill pages top down. Danger rows take the last page, with
  // one empty row above. A full last page gives them a page of their own.
  const per = Math.max(1, Math.trunc(body.h / 3));
  const lay = (room) => {
    const plain = pack(room, false), danger = pack(room, true);
    const pp = Math.ceil(plain.length / per);
    const tail = plain.length - (pp ? (pp - 1) * per : 0);
    const own = pp && danger.length && tail + 1 + danger.length > per ? 1 : 0;
    const n = Math.max(1, pp + own);
    return { plain, danger, pages: n };
  };
  // A section with a list. Plain rows sit above the tiles on every page.
  // Danger rows hang below them on the last. Tiles take the rest of the
  // body, 4 rows each. The pages are pages of tiles.
  const hosts = c.list ? c.list.rows(st) : [];
  const listOff = !!(c.list && c.list.off && c.list.off(st));
  const layList = (room) => {
    const plain = pack(room, false), danger = pack(room, true);
    const listY = plain.length ? plain.length * 3 + 1 : 0;
    const listH = Math.max(0, body.h - listY - (danger.length ? danger.length * 3 + 1 : 0));
    const g = grid(rect(0, 0, room, listH), moCols(room, c.list.minW, gx), 4, gx, 0);
    const tper = gridCapacity(g);
    return { plain, danger, listY, listH, tcols: g.ncols, tper, pages: pageCount(hosts.length, tper) };
  };
  // A paged section gives two columns to the rail, so it packs again.
  const layout = c.list ? layList : lay;
  let L = layout(body.w);
  if (L.pages > 1) L = layout(body.w - 2);
  const pages = L.pages;
  // pg -1: a row of every page.
  const rows = L.plain.map((r, i) => (c.list ? { r, pg: -1, y: i * 3 }
      : { r, pg: Math.trunc(i / per), y: (i % per) * 3 }))
    .concat(L.danger.map((r, i) => ({ r, pg: pages - 1,
      y: c.stack ? (L.plain.length % per + i) * 3 + 1
                 : Math.max(0, body.h - (L.danger.length - i) * 3) })));
  const itOff = (it) => !!(it.off && it.off(st, hosts.length));
  const onPage = (row) => row.pg < 0 || row.pg === st.spage;
  const capW = c.items.reduce((n, it) => (it.t !== 'act' ? Math.max(n, moCapW(it.label)) : n), 0);
  st.spage = Math.min(Math.max(st.spage | 0, 0), pages - 1);
  // The first key focus: the first live item of the page, else its first tile.
  const firstCell = rows.filter(onPage).flatMap((row) => row.r).find((cell) => !itOff(cell.it));
  moFirst(ui, firstCell ? firstCell.id
    : c.list && hosts.length && !listOff ? MO_ID.HOST + st.spage * L.tper : MO_ID.OPT);
  const flip = { prev: { tap: () => st.spage-- }, next: { tap: () => st.spage++ } };
  const head = moPager(ui, pg.header, st.spage, pages, flip);
  moHeader(ui, head, { path: 'Setup', title: c.name, back: { tap: () => {
    if (c.up !== undefined) { st.cat = c.up; st.spage = 0; }
    app.back();
  } } });
  if (pages > 1) {
    moRail(ui, cutRight(body, 1), st.spage, pages);
    cutRight(body, 1);
    ui.key('PageUp', () => { if (st.spage > 0) st.spage--; });
    ui.key('PageDown', () => { if (st.spage < pages - 1) st.spage++; });
  }
  if (pan) moInfo(ui, rect(pan.x, pan.y, pan.w - (pages > 1 ? 2 : 0), pan.h), panel.rows, panel.stripe);
  if (c.list) moSectionList(ui, app, c.list, hosts, rect(body.x, body.y + L.listY, body.w, L.listH), gx, L);
  rows.filter(onPage).forEach(({ r: row, y: dy }) => {
    const y = body.y + dy;
    let x = body.x;
    row.forEach(({ it, id, w }) => {
      const r = rect(x, y, w, 3);
      x += w + gx;
      const v = it.key in st.opt ? st.opt[it.key] : it.init;
      if (it.t !== 'act') {
        // Caption column, control, then a unit in dim text.
        moCaption(ui, rect(r.x, y, capW, 3), it.label);
        const cr = rect(r.x + capW, y, r.w - capW, 3);
        if (it.t === 'link') moPart(ui, rect(cr.x, y, moActW(it.text, '›'), 3), id,
          { title: it.text, right: '›', tone: 'card', pad: 3 },
          { tap: () => { st.cat = it.cat; st.spage = 0; app.go(it.go); } });
        else if (it.t === 'pick') moChips(ui, cr, id, it.set, v, (i) => {
          if (!it.ask || i === v) { st.opt[it.key] = i; return; }
          st.ask = { ...it.ask(it.set[i]), yes: () => { st.opt[it.key] = i; app.back(); } };
          app.go('mo-confirm');
        });
        else moToggle(ui, cr, id, v, {}, { tap: () => { st.opt[it.key] = !v; } });
        if (it.unit) {
          const ux = cr.x + (it.t === 'pick' ? moChipsW(it.set) : MO_SWITCH_W) + 1;
          ui.pen(C.DEFAULT);
          ui.text(rect(ux, y + 1, moLen(it.unit), 1), it.unit, S.MUTED, LEFT);
        }
      } else moPart(ui, r, id, {
        title: it.label, right: it.nav ? '›' : '', tone: it.accent ? 'tint' : 'card', accent: it.accent,
        pad: 3, off: itOff(it),
      }, { tap: () => {
        if (it.host !== undefined) st.host = it.host;
        if (it.cat !== undefined) { st.cat = it.cat; st.spage = 0; }
        if (it.go) app.go(it.go);
        else if (it.ask) {
          st.ask = { title: it.ask, verb: it.label, lines: ['This cannot be undone.', ''],
            yes: () => { app.back(); app.note = `${it.label}: done`; } };
          app.go('mo-confirm');
        } else app.note = it.label;
      } });
    });
  });
  moBarRow(ui, pg.status,app.note || 'A change applies at once.', '↵ change  Esc back');
}

// A saved network's page. st.net is its place in the list. It shows facts,
// Join now, the two moves, and Forget apart at the bottom. Join now is off
// for the joined network and for a network with a locked password.
function moNet(ui, app) {
  const st = app.state, pg = moPage(ui), w = moNets(st), body = pg.body;
  const at = Math.min(st.net | 0, w.nets.length - 1), n = w.nets[at];
  const joined = moJoined(w, n), locked = n.pw === 'locked';
  moHeader(ui, pg.header, { path: 'Wi-Fi', title: n.ssid, back: { tap: () => app.back() } });
  moInfo(ui, cutTop(body, 5), [
    ['Network', n.ssid, 0, 0, joined ? '✓ joined' : '', C.GREEN],
    ['Position', `${at + 1} of ${w.nets.length}`],
    ['Password', n.pw],
  ], joined ? C.GREEN : 0);
  const offJoin = joined || locked, offUp = at <= 0, offDown = at >= w.nets.length - 1;
  moFirst(ui, MO_ID.BTN + (!offJoin ? 0 : !offUp ? 1 : !offDown ? 2 : 3));
  const f = moFlow(body, pg.m.gutter, 3);
  const btn = (i, label, o, tap) => moBtn(ui, moFlowNext(f, moBtnW(label)), MO_ID.BTN + i, label, o, { tap });
  btn(0, 'Join now', { tone: 'solid', accent: C.GREEN, off: offJoin }, () => { app.note = 'joining'; });
  moFlowBreak(f);
  btn(1, '↑ Move earlier', { off: offUp }, () => { app.note = 'moved'; });
  btn(2, '↓ Move later', { off: offDown }, () => { app.note = 'moved'; });
  moBtn(ui, rect(body.x, body.y + body.h - 3, moBtnW('Forget'), 3), MO_ID.BTN + 3, 'Forget',
    { tone: 'tint', accent: C.RED }, { tap: () => {
      st.ask = { title: `Forget ${n.ssid}?`, verb: 'Forget', accent: C.RED,
        lines: [joined ? 'The deck leaves this network.' : 'The network and its password go.', ''],
        yes: () => { app.back(); app.back(); } };
      app.go('mo-confirm');
    } });
  moBarRow(ui, pg.status, app.note || 'The bar at the top goes back.', '↵ choose  Esc back');
}

// A paired keyboard's page. st.kbdi is its place in the bond list. It shows
// facts and Forget apart at the bottom, which asks first.
function moKbd(ui, app) {
  const st = app.state, pg = moPage(ui), k = moKbds(st), body = pg.body;
  const b = k.bonds[Math.min(st.kbdi | 0, k.bonds.length - 1)], label = moKbdLabel(b);
  moHeader(ui, pg.header, { path: 'Keyboard', title: label, back: { tap: () => app.back() } });
  moInfo(ui, cutTop(body, 5), [
    ['Name', b.name || '-'],
    ['Address', b.addr],
    ['State', b.up ? 'connected' : 'paired', 0, 0, b.up ? '✓' : '', C.GREEN],
  ], b.up ? C.GREEN : 0);
  moFirst(ui, MO_ID.BTN);
  moBtn(ui, rect(body.x, body.y + body.h - 3, moBtnW('Forget'), 3), MO_ID.BTN, 'Forget',
    { tone: 'tint', accent: C.RED }, { tap: () => {
      st.ask = { title: `Forget ${label}?`, verb: 'Forget', accent: C.RED,
        lines: ['Pair it again to use it.', b.up ? 'It disconnects now.' : ''],
        yes: () => { app.back(); app.back(); } };
      app.go('mo-confirm');
    } });
  moBarRow(ui, pg.status, app.note || 'The bar at the top goes back.', '↵ choose  Esc back');
}

const MO_NETS = [
  ['HomeAP', 3, 'saved'], ['HomeAP-5G', 3, 'saved'], ['garage', 2, ''], ['Workshop', 2, 'saved'],
  ['printer-setup', 2, 'open'], ['Neighbour 2.4', 1, ''], ['cafe-guest', 1, 'open'], ['IoT', 3, ''],
  ['vodafone-4F2A', 1, ''], ['Lab', 2, ''], ['phone-hotspot', 3, 'saved'], ['TP-Link_9C10', 1, ''],
  ['backup-link', 2, ''],
];

// A long list in pages. The header carries the page and its controls.
// The rail at the side shows where the page sits in the list.
function moList(ui, app) {
  const st = app.state, pg = moPage(ui), body = pg.body;
  moFirst(ui, MO_ID.ROW);
  const rail = cutRight(body, 1);
  cutRight(body, 1);
  const g = grid(body, pg.m.cls === WIDE ? 3 : 2, 3, pg.m.gutter, 0);
  const per = gridCapacity(g), pages = pageCount(MO_NETS.length, per);
  st.lpage = pageClamp(st.lpage | 0, MO_NETS.length, per);
  const head = moPager(ui, pg.header, st.lpage, pages,
    { prev: { tap: () => st.lpage-- }, next: { tap: () => st.lpage++ } });
  moHeader(ui, head, { path: 'Wi-Fi', title: 'Networks', note: `${MO_NETS.length} found`,
    back: { tap: () => app.back() } });
  moRail(ui, rail, st.lpage, pages);
  const joined = st.net | 0;
  for (let i = 0; i < per && st.lpage * per + i < MO_NETS.length; i++) {
    const n = st.lpage * per + i, [ssid, bars, tag] = MO_NETS[n], on = n === joined;
    const ladder = [0x2582, 0x2584, 0x2586].map((cp, b) => String.fromCodePoint(b < bars ? cp : 0x2581)).join('');
    moPart(ui, gridCell(g, i), MO_ID.ROW + n, {
      title: ssid, right: `${on ? '✓ joined' : tag} ${ladder}`.trim(), rightBold: on,
      tone: on ? 'tint' : 'card', accent: on ? C.GREEN : 0,
    }, { tap: () => { st.net = n; } });
  }
  ui.key('PageUp', () => { if (st.lpage > 0) st.lpage--; });
  ui.key('PageDown', () => { if (st.lpage < pages - 1) st.lpage++; });
  moBarRow(ui, pg.status,'Tap a network to join it.', '↵ join  PgUp PgDn page  Esc back');
}

// Title and note of the pad for its phase; phase_head in app_unlock.c.
// st.phase: unlock, old, new, confirm or remove. A flow (st.flow) has a
// back target; the device gate has none.
function moUnlockHead(st) {
  const phase = st.phase || 'unlock';
  if (phase === 'old') return ['Change code', 'Enter the current code'];
  if (phase === 'new' || phase === 'confirm')
    return [st.creating ? 'Create keystore' : 'Change code',
            phase === 'new' ? 'Choose a new code, 4 or more' : 'Enter the new code again'];
  if (phase === 'remove') return ['Remove code', 'Enter the code to remove it'];
  return [st.flow ? 'Keystore locked' : 'Deck locked',
          st.resume ? 'Enter the access code to connect' : 'Enter the access code'];
}

// Marks of the typed code: bullets for the taken characters, muted dots
// for those still to come. st.reveal echoes the newest one.
function moCodeRow(ui, line, st, len) {
  const c = codePlan(len, st.expected | 0, line.w), step = c.spaced ? 2 : 1;
  let x = line.x + ((line.w - c.width) >> 1);
  ui.pen(C.DEFAULT);
  for (let i = 0; i < c.bullets + c.dots; i++, x += step) {
    if (i >= c.bullets) ui.putch(x, line.y, 0xB7, S.PANEL_MUTED);
    else if (i === c.bullets - 1 && st.reveal) ui.putch(x, line.y, st.reveal, S.PANEL | BOLD);
    else ui.putch(x, line.y, 0x2022, S.PANEL | BOLD);
  }
}

// The entry panel. st.note is a red line, st.wait the seconds left of a
// backoff, st.deriving the check that runs after a submit.
function moEntryPanel(ui, entry, st, len) {
  const line = rect(entry.x + 2, entry.y + 1, entry.w - 4, 1), wait = st.wait | 0;
  moSlab(ui, entry, moLook(ui, 0, {}));
  if (st.note && !st.deriving) moStripe(ui, entry, C.RED);
  ui.pen(C.DEFAULT);
  if (st.deriving) {
    const glyph = String.fromCodePoint(spinnerGlyph(ui.frameNo));
    ui.text(line, `${glyph} Checking`, S.PANEL | BOLD, CENTER);
  } else if (st.note) {
    ui.pen(C.RED);
    ui.text(line, wait > 0 && !len ? `${st.note}, wait ${wait} s` : st.note, S.PANEL | BOLD, CENTER);
  } else if (wait > 0 && !len) {
    ui.pen(C.AMBER);
    ui.text(line, `Wait ${wait} s`, S.PANEL | BOLD, CENTER);
  } else if (!len) {
    const defining = st.phase === 'new' || st.phase === 'confirm';
    ui.text(line, defining ? 'new code' : 'access code', S.PANEL_MUTED, CENTER);
  } else moCodeRow(ui, line, st, len);
  ui.pen(C.DEFAULT);
}

// Access code pad. Keys are five rows high where they fit, else three:
// an odd height keeps the digit centred.
function moUnlock(ui, app) {
  const st = app.state, pg = moPage(ui), code = st.code || '', len = moLen(code);
  const [title, note] = moUnlockHead(st);
  moHeader(ui, pg.header, { title, note, back: st.flow ? { tap: () => app.back() } : undefined });
  if (st.flow) ui.key('Escape', () => app.back());
  const kh = pg.body.h >= 3 + 4 * 5 ? 5 : 3;
  const kw = 9, w = 3 * kw + 2, pad = center(pg.body, w, 3 + 4 * kh);
  if (pg.body.h < 15) { ui.issues.push({ kind: 'drop', text: 'code pad' }); return; }
  moEntryPanel(ui, cutTop(pad, 3), st, len);
  const submit = (c) => {
    if (!c) return;
    st.code = '';
    // The mock treats 0000 as the wrong code.
    st.note = c === '0000' ? '✘ wrong code' : '';
    st.wait = st.note ? 12 : 0;
    if (!st.note) app.home();
  };
  const enter = () => submit(code);
  const add = (d) => () => {
    if (len >= 13) return;
    st.code = code + d;
    st.note = '';
    if (st.expected && len + 1 === st.expected) submit(st.code);
  };
  const erase = () => { st.code = code.slice(0, -1); st.note = ''; };
  const KEYS = ['1', '2', '3', '4', '5', '6', '7', '8', '9', '←', '0', 'OK'];
  KEYS.forEach((label, i) => {
    const r = rect(pad.x + (i % 3) * (kw + 1), pad.y + Math.trunc(i / 3) * kh, kw, kh);
    if (label === '←') moBtn(ui, r, MO_ID.KEY + i, label, { off: !code }, { tap: erase });
    else if (label === 'OK')
      moBtn(ui, r, MO_ID.KEY + i, label, { tone: 'solid', accent: C.GREEN, off: !code }, { tap: enter });
    else { moBtn(ui, r, MO_ID.KEY + i, label, {}, { tap: add(label) }); ui.key(label, add(label)); }
  });
  ui.key('Backspace', erase);
  if (code) ui.key('Enter', enter);
  moBarRow(ui, pg.status,'Tap digits, or type the code.', '0-9 type  ↵ unlock');
}

// Wrap text into at most two lines of `w` cells. The first line breaks at
// the last space that fits. The rest goes on the second line whole.
function moWrap(text, w) {
  if (moLen(text) <= w) return [text];
  let cut = text.lastIndexOf(' ', w);
  if (cut <= 0) cut = w;
  return [text.slice(0, cut), text.slice(cut).replace(/^ +/, '')];
}

// Connecting: what the shell knows, and a way out. st.retry shows the
// wait before the next try. `fail` shows a refused sign-in on a red panel;
// st.long gives it a reason that wraps.
function moConnect(ui, app, fail) {
  const st = app.state, pg = moPage(ui), p = moHostOf(st), w = moParse(p.where);
  const area = rect(pg.body.x, pg.header.y, pg.body.w, pg.header.h + pg.body.h);
  const addr = `${w.user}@${w.host} port ${w.port}`;
  if (fail) {
    const reason = st.long ? 'the server offered no method the deck supports' : 'wrong password';
    // The value column is the panel less 4, less the one-cell label column and its gap.
    const lines = moWrap(`Sign in refused: ${reason}`, Math.min(area.w, 46) - 4 - 3);
    const rows = [
      ['✘', `No session on ${p.name}`, C.WHITE, C.RED],
      ['', ''],
      ...lines.map((l) => ['', l]),
      ['', addr],
    ];
    const box = center(area, Math.min(area.w, 46), rows.length + 5), card = cutTop(box, rows.length + 2);
    moInfo(ui, card, rows, C.RED);
    const f = moFlow(box, pg.m.gutter, 3);
    moFirst(ui, MO_ID.BTN + 1);
    moBtn(ui, moFlowNext(f, moBtnW('Back')), MO_ID.BTN, 'Back', {}, { tap: () => app.back() });
    moBtn(ui, moFlowNext(f, moBtnW('Try again')), MO_ID.BTN + 1, 'Try again', {},
      { tap: () => app.go('mo-connect') });
    moBtn(ui, moFlowNext(f, moBtnW('Edit host')), MO_ID.BTN + 2, 'Edit host',
      { tone: 'solid', accent: C.BLUE }, { tap: () => app.go('mo-edit') });
    moBarRow(ui, pg.status,'', '←→ move  ↵ choose');
    return;
  }
  const box = center(area, Math.min(area.w, 46), 10), card = cutTop(box, 7);
  moInfo(ui, card, [
    [String.fromCodePoint(spinnerGlyph(ui.frameNo + 2)),
      `${st.retry ? 'Retrying' : 'Connecting to'} ${p.name}`, C.WHITE, C.AMBER],
    ['', ''],
    ['✓', 'Wi-Fi  HomeAP', 0, C.GREEN],
    ['', addr],
    ['', st.retry ? 'Next try in 3 s' : 'Try 2, 14 s'],
  ], profAccent(p.name));
  moBtn(ui, rect(box.x, box.y, moBtnW('Cancel'), 3), MO_ID.BTN, 'Cancel', {}, { tap: () => app.back() });
  ui.hot(card, MO_ID.ROW, { tap: () => app.go('mo-menu') });
  moBarRow(ui, pg.status,'Mock: tap the panel to finish.', '↵ cancel');
}

const MO_FP = '3f9a1c7e5b02d84a6c19e7f30b5d28a41e6c7f902ab3d5c8e1f4067a9b2d3c58';

// The host-key pages. Both stack a text panel, the fingerprint panel and
// one row of buttons under a back header. `changed` is the pinned key
// that now differs: a red stripe, and Cancel holds the first focus.
function moHostKey(ui, app, changed) {
  const st = app.state, pg = moPage(ui), p = moHostOf(st), w = moParse(p.where), body = pg.body;
  moHeader(ui, pg.header, { title: changed ? 'Host key changed' : 'New host key',
    back: { tap: () => app.back() } });
  const lines = changed
    ? [`The key of ${w.host} differs from the pinned one.`,
       'Replace it only if you know the server got a new key.']
    : [`First connection to ${p.name},`, `${w.host} port ${w.port}.`,
       'Compare the fingerprint before you trust it.'];
  const card = cutTop(body, lines.length + 2);
  moSlab(ui, card, moLook(ui, 0, {}));
  if (changed) moStripe(ui, card, C.RED);
  lines.forEach((l, i) => ui.text(rect(card.x + 2, card.y + 1 + i, card.w - 4, 1), l,
    i === lines.length - 1 ? S.PANEL_MUTED : S.PANEL, LEFT));
  const fp = cutTop(body, 5);
  moSlab(ui, fp, moLook(ui, 0, {}));
  ui.pen(MO_LABEL);
  ui.text(rect(fp.x + 2, fp.y + 1, fp.w - 4, 1), 'SHA256  ssh-ed25519', S.PANEL_MUTED, LEFT);
  ui.pen(C.WHITE);
  for (let i = 0; i < 2; i++) {
    const groups = [];
    for (let g = 0; g < 8; g++) groups.push(MO_FP.slice(i * 32 + g * 4, i * 32 + g * 4 + 4));
    ui.text(rect(fp.x + 2, fp.y + 2 + i, fp.w - 4, 1), groups.join(' '), S.PANEL | BOLD, LEFT);
  }
  ui.pen(C.DEFAULT);
  const f = moFlow(body, pg.m.gutter, 3);
  const cancel = () => moBtn(ui, moFlowNext(f, moBtnW('Cancel')), MO_ID.BTN, 'Cancel', {},
    { tap: () => app.back() });
  if (changed) {
    cancel();
    moBtn(ui, moFlowNext(f, moBtnW('Replace key')), MO_ID.BTN + 1, 'Replace key',
      { tone: 'tint', accent: C.RED }, { tap: () => {
        st.ask = { title: 'Replace the pinned key?', verb: 'Replace', accent: C.RED,
          lines: ['A changed key can mean an attack.', 'The old pin is lost.'],
          yes: () => app.go('mo-connect') };
        app.go('mo-confirm');
      } });
  } else {
    moBtn(ui, moFlowNext(f, moBtnW('Trust and connect')), MO_ID.BTN, 'Trust and connect',
      { tone: 'solid', accent: C.GREEN }, { tap: () => app.go('mo-connect') });
    moBtn(ui, moFlowNext(f, moBtnW('Cancel')), MO_ID.BTN + 1, 'Cancel', {}, { tap: () => app.back() });
  }
  moBarRow(ui, pg.status,'The bar at the top goes back.', '←→ move  ↵ choose  Esc cancel');
}

// A QR code on a white panel, as half blocks. `r` is qrW by qrH cells.
function moQr(ui, r, size, mod, caption) {
  const span = qrW(size), crows = qrH(size) - 1;
  ui.pen(C.WHITE);
  ui.fill(r, ' ', S.BAR);
  for (let cr = 0; cr < crows; cr++)
    for (let cc = 0; cc < span; cc++) {
      const my = 2 * cr - QR_ZONE;
      const g = qrGlyph(mod(cc - QR_ZONE, my), mod(cc - QR_ZONE, my + 1));
      if (g !== 0x20) ui.putch(r.x + cc, r.y + cr, g, S.BAR);
    }
  if (r.h > crows) ui.text(rect(r.x, r.y + crows, r.w, 1), caption, S.BAR, CENTER);
  ui.pen(C.DEFAULT);
}

// One state line on the slate: a mark and a text in one pen, wrapped to
// two lines. Returns the rows it took.
function moState(ui, r, mark, pen, text) {
  const lines = wrapLines(text, r.w - 4, 2).slice(0, Math.max(0, r.h));
  ui.pen(pen);
  if (lines.length) ui.text(rect(r.x + 2, r.y, 1, 1), mark, S.TEXT | BOLD, LEFT);
  lines.forEach((t, i) => ui.text(rect(r.x + 4, r.y + i, r.w - 4, 1), t, S.TEXT, LEFT));
  ui.pen(C.DEFAULT);
  return lines.length;
}

// The onboarding page: steps on a text panel, then a state. A QR code
// sits at the right if it fits. A state2 makes the state a striped panel.
// With no steps it is a result card. o: { steps, qr, mark, pen, state, state2 }.
function moOnboard(ui, body, o) {
  let left = rect(body.x, body.y, body.w, body.h);
  const qr = o.qr, qw = qr ? qrW(qr.size) : 0;
  const qh = qr ? qrRows(qr.size, body.w, body.h) : 0;
  if (qh) {
    moQr(ui, rect(body.x + body.w - qw, body.y, qw, qh), qr.size, qr.mod, qr.caption);
    left = rect(body.x, body.y, body.w - qw - 2, body.h);
  }
  if (!o.steps.length) {
    const w = Math.min(left.w, 46);
    const rows = [...wrapLines(o.state, w - 4 - 3, 2).map((t, i) => [i ? '' : o.mark, t, C.WHITE, i ? 0 : o.pen]),
      ['', ''], ['', o.state2]];
    moInfo(ui, center(left, w, rows.length + 2), rows, o.pen);
    return;
  }
  const lines = stepLines(o.steps, left.w - 4 - 3);
  moInfo(ui, cutTop(left, lines.length + 2),
    lines.map((l) => [l.label, l.text, l.pen, l.labelPen]), 0);
  cutTop(left, 1);
  if (!o.state2) {
    moState(ui, left, o.mark, o.pen, o.state);
    return;
  }
  const vw = left.w - 4 - 3;
  const rows = [...wrapLines(o.state, vw, 2).map((t, i) => [i ? '' : o.mark, t, C.WHITE, i ? 0 : o.pen]),
    ...wrapLines(o.state2, vw, 2).map((t) => ['', t])];
  moInfo(ui, cutTop(left, rows.length + 2), rows, o.pen);
}

const MO_KBDS = [['Keychron K2', 0], ['Logitech K380', 1], ['MX Keys Mini', 1],
  ['Apple Magic Keyboard', 0], ['Kinesis Adv360', 1], ['ZSA Moonlander', 0],
  ['HHKB Hybrid', 1], ['Ducky One 3', 0]];

// Pair a keyboard. st.n keyboards found, st.left seconds before the scan
// closes (shown in the last ten). Forget bonds sits at the bottom, so
// it stays put while the list changes.
function moPair(ui, app) {
  const st = app.state, pg = moPage(ui), body = pg.body, n = Math.min(st.n | 0, MO_KBDS.length);
  const g = grid(rect(body.x, body.y + 1, body.w, body.h - 5), moCols(body.w, 30, pg.m.gutter), 4, pg.m.gutter, 0);
  const per = gridCapacity(g), pages = pageCount(n, per);
  st.page = pageClamp(st.page | 0, n, per);
  const head = moPager(ui, pg.header, st.page, pages,
    { prev: { tap: () => st.page-- }, next: { tap: () => st.page++ } });
  moHeader(ui, head, { path: 'Keyboard', title: 'Pair keyboard', back: { tap: () => app.back() } });
  const first = st.page * per, shown = Math.max(0, Math.min(per, n - first));
  moFirst(ui, shown ? MO_ID.HOST + first : MO_ID.BTN);
  moState(ui, rect(body.x, body.y, body.w, 1),
    n ? String.fromCodePoint(G.CHECK) : String.fromCodePoint(spinnerGlyph(ui.frameNo + 2)),
    n ? C.GREEN : C.AMBER, n ? `${n} found. Tap yours.` : 'Scanning for keyboards');
  if (st.left) {
    ui.pen(C.AMBER);
    ui.text(rect(body.x, body.y, body.w - 2, 1), `closes in ${st.left} s`, S.TEXT, RIGHT);
    ui.pen(C.DEFAULT);
  }
  for (let i = 0; i < shown; i++) {
    const k = first + i;
    moPart(ui, gridCell(g, i), MO_ID.HOST + k, {
      title: MO_KBDS[k][0], detail: MO_KBDS[k][1] ? 'random address' : 'public address',
      stripe: C.GREEN }, { tap: () => app.back() });
  }
  ui.key('PageUp', () => { if (st.page > 0) st.page--; });
  ui.key('PageDown', () => { if (st.page < pages - 1) st.page++; });
  ui.text(rect(body.x + 2, body.y + body.h - 4, body.w - 2, 1), 'Put the keyboard in pairing mode.',
    S.MUTED, LEFT);
  moBtn(ui, rect(body.x, body.y + body.h - 3, moBtnW('Forget bonds'), 3), MO_ID.BTN, 'Forget bonds',
    { tone: 'tint', accent: C.RED }, { tap: () => {
      st.ask = { title: 'Forget every paired keyboard?', verb: 'Forget', accent: C.RED,
        lines: ['Every bond is deleted from the deck.', 'Pair again from this page.'] };
      app.go('mo-confirm');
    } });
  moBarRow(ui, pg.status,'', '');
}

const MO_QR_WIFI = fakeQr(33, 0x5EED0001), MO_QR_HOST = fakeQr(25, 0x5EED0002);

// Add a network from the phone. st.phase: 'wait', 'test', 'ok' or 'fail'.
function moWifi(ui, app) {
  const st = app.state, pg = moPage(ui), phase = st.phase || 'wait';
  moHeader(ui, pg.header, { path: 'Wi-Fi', title: 'Add network (phone)', back: { tap: () => app.back() } });
  const spin = String.fromCodePoint(spinnerGlyph(ui.frameNo + 2));
  const o = { steps: [
    { mark: '1', text: 'Get the "ESP SoftAP Provisioning" app' },
    { mark: '2', text: 'Join this Wi-Fi:', value: 'CYBERDECK-SIM', pen: C.GREEN },
    { mark: '3', text: 'Proof code:', value: '1A2B3C4D', pen: C.AMBER },
    { mark: '4', text: 'Pick your Wi-Fi and password in the app.' },
  ], qr: { size: 33, mod: MO_QR_WIFI, caption: 'scan with the app' } };
  if (phase === 'wait') Object.assign(o, { mark: spin, pen: C.GREEN, state: 'Waiting for the phone' });
  if (phase === 'test') Object.assign(o, { mark: spin, pen: C.AMBER, state: 'Testing the network' });
  if (phase === 'fail')
    Object.assign(o, { mark: String.fromCodePoint(G.CROSS), pen: C.RED, state: 'Wrong password, or the network was not found.',
      state2: 'Try again from the app. Back cancels.' });
  if (phase === 'ok')
    Object.assign(o, { steps: [], qr: null, mark: String.fromCodePoint(G.CHECK), pen: C.GREEN,
      state: 'Joined HomeAP. Saved.', state2: 'Back to HOME in 2 s' });
  moOnboard(ui, pg.body, o);
  moBarRow(ui, pg.status,'', '');
}

// Import hosts. st.mode 'phone' (the deck's own Wi-Fi) or 'pc' (the
// network). st.pop false: the proof code is off. st.saved, st.removed:
// the counts. st.err: the last rejection.
function moImport(ui, app) {
  const st = app.state, pg = moPage(ui), pc = st.mode === 'pc';
  moHeader(ui, pg.header, { path: 'Hosts', title: pc ? 'Import from PC' : 'Import from phone',
    back: { tap: () => app.back() } });
  const steps = pc ? [
    { mark: '1', text: 'Open on your PC:', value: 'http://192.168.1.158', pen: C.WHITE },
    st.pop === false
      ? { mark: '2', text: 'Proof code is off in this build. The page is open.', pen: C.AMBER }
      : { mark: '2', text: 'Proof code:', value: '1A2B3C4D', pen: C.AMBER },
    { mark: '3', text: 'Fill the form and save.' },
    { mark: '!', text: 'Plain HTTP. Use it on a network you trust.', pen: C.AMBER },
  ] : [
    { mark: '1', text: 'Join this Wi-Fi:', value: 'DECK-SETUP-SIM', pen: C.GREEN },
    { mark: '2', text: 'Wi-Fi password:', value: '1A2B3C4D', pen: C.AMBER },
    { mark: '3', text: 'Open in a browser:', value: 'http://192.168.4.1', pen: C.WHITE },
    { mark: '4', text: 'Fill the form and save. Repeat for more.' },
  ];
  const o = { steps, qr: { size: 25, mod: MO_QR_HOST, caption: pc ? 'scan to open' : 'scan to join' } };
  const saved = st.saved | 0, removed = st.removed | 0, name = st.name || 'nas';
  const tick = String.fromCodePoint(G.CHECK);
  if (st.err) Object.assign(o, { mark: String.fromCodePoint(G.CROSS), pen: C.RED, state: `Rejected: ${st.err}` });
  else if (saved && removed)
    Object.assign(o, { mark: tick, pen: C.GREEN, state: `Last: ${name} (${saved} saved, ${removed} removed)` });
  else if (removed) Object.assign(o, { mark: tick, pen: C.GREEN, state: `Removed ${name} (${removed} removed)` });
  else if (saved) Object.assign(o, { mark: tick, pen: C.GREEN, state: `Imported ${name} (${saved} saved)` });
  else Object.assign(o, { mark: String.fromCodePoint(spinnerGlyph(ui.frameNo + 2)), pen: C.GREEN,
    state: 'Waiting for a browser' });
  moOnboard(ui, pg.body, o);
  moBarRow(ui, pg.status,'', '');
}

// In-session toast: a panel-tone box at the top right of the terminal.
function moSession(ui, app) {
  const t = app.state.toast || { text: 'session dropped - reconnecting', tone: NOTE.PLAIN };
  ui.term(TERM_LINES, MO_TERM_FG, 0);
  toast(ui, rect(0, 0, ui.cols - 1, 1), t.text, t.tone);
}

// ---- Host messages: the terminal title and notifications from the remote.
// Design: docs/host-messages.md.

const MO_HOST_TITLE = 'deck@homelab: ~/src/cyberdeck';
const MO_LONG_TITLE = 'deck@edge-gateway-03.eu-west-2.compute.internal: '
  + '/srv/releases/api-gateway/2.14.1/config';
const MO_LONG_BODY = 'rollout of api-gateway 2.14.1 reached 12 of 12 pods; canary error rate '
  + '0.02 % over 15 min; the previous release stays for rollback until 09:00 UTC tomorrow';
// The history, newest first. age is in seconds. reps counts merged repeats.
const MO_NOTE_LIST = [
  { title: 'Build', body: 'finished, 3 warnings', age: 20, unread: true },
  { title: '', body: 'backup done: 14.2 GB to nas in 6 min', age: 140, unread: true },
  { title: 'cargo', body: 'test result: ok. 214 passed; 0 failed; 3 ignored; finished in 41.07 s',
    age: 300, reps: 3 },
  { title: 'Сборка', body: 'завершена, 3 предупреждения', age: 900 },
  { title: 'Deploy to staging', body: MO_LONG_BODY, age: 1900 },
  { title: '', body: 'make: *** [Makefile:212: flash] Error 2', age: 3700 },
  { title: 'rsync', body: 'photos: 1204 files, 3.1 GB, no errors', age: 4100 },
  { title: '', body: 'long-running job 4411 ended with status 0', age: 5000 },
  { title: 'apt', body: '12 packages can be upgraded', age: 6000 },
  { title: 'CI', body: 'pipeline 8841 passed on main', age: 7000 },
  { title: '', body: 'disk /dev/sda1 is at 91 %', age: 7300 },
  { title: 'pytest', body: '3 failed, 211 passed in 58.20 s', age: 8000 },
  { title: 'Download', body: 'ubuntu-26.04-live-server-arm64.iso is complete', age: 9000 },
  { title: '', body: 'timer: tea is ready', age: 9500 },
  { title: 'docker', body: 'image cyberdeck-ci:latest built', age: 9900 },
  { title: '', body: 'agent: waiting for your input', age: 10000 },
];

// "42 s", "14 min" or "2 h 14 min"; fmt_span in app_menu.c.
function moSpan(s) {
  if (s < 60) return `${s} s`;
  if (s < 3600) return `${Math.trunc(s / 60)} min`;
  return `${Math.trunc(s / 3600)} h ${Math.trunc(s / 60) % 60} min`;
}

// Text in at most `max` lines of `w` cells; the first line may have its own
// width `w1`. A last line that does not fit ends in an ellipsis.
function moWrapCut(text, w, max, w1 = w) {
  let lines;
  if (w1 !== w && max > 1) {
    const [first, rest] = wrapLines(text, w1, 2);
    lines = rest === undefined ? [first] : [first, ...wrapLines(rest, w, max - 1)];
  } else lines = wrapLines(text, w, max);
  const li = lines.length - 1, lw = li === 0 ? w1 : w, cs = Array.from(lines[li]);
  if (cs.length > lw) lines[li] = `${cs.slice(0, lw - 1).join('')}…`;
  return lines;
}

// A notification card: flat rows at the right end of `area`, over the live
// terminal. The first row is the deck's: the host name on a blue wash, the
// count of arrivals the card stands in for, a close mark. The stripe is the
// host's colour. Text from the remote starts on the second row, so it
// cannot pass for the deck's. n: { host, title, body, extra }.
// The card is as wide as its text needs. Returns the rows it took.
const MO_CARD_MAX = 40, MO_CARD_MIN = 24;
function moCard(ui, area, n, act) {
  const maxW = Math.min(MO_CARD_MAX, area.w);
  if (maxW < MO_CARD_MIN) { ui.issues.push({ kind: 'drop', text: 'card' }); return 0; }
  const extra = n.extra ? `+${n.extra}` : '';
  const headW = moLen(n.host) + (extra ? moLen(extra) + 2 : 0) + 3;
  const floor = Math.max(Math.min(headW, maxW - 3), MO_CARD_MIN - 3);
  let tw = Math.min(Math.max(moLen(n.title), moLen(n.body), floor), maxW - 3);
  const title = n.title ? moWrapCut(n.title, tw, 1)[0] : '';
  const lines = n.body ? moWrapCut(n.body, tw, 2) : [];
  tw = Math.max(moLen(title), ...lines.map(moLen), floor);
  const w = tw + 3, h = 1 + (title ? 1 : 0) + lines.length;
  const r = rect(area.x + area.w - w, area.y, w, h), x = r.x + 2;
  // The finger's target is three rows at least, also under a two-row card.
  ui.hot(rect(r.x, r.y, w, Math.max(h, 3)), MO_ID.NOTE, act);
  ui.pen(C.BLUE);
  ui.fill(rect(r.x, r.y, w, 1), ' ', S.WELL);
  ui.putch(r.x + w - 2, r.y, G.CROSS, S.WELL);
  const ew = extra ? moLen(extra) + 2 : 0;
  if (extra) ui.text(rect(r.x + w - 3 - ew, r.y, ew - 1, 1), extra, S.WELL | BOLD, RIGHT);
  ui.text(rect(x, r.y, tw - 2 - ew, 1), n.host, S.WELL | BOLD, LEFT);
  ui.pen(C.DEFAULT);
  ui.fill(rect(r.x, r.y + 1, w, h - 1), ' ', S.PANEL);
  let y = r.y + 1;
  if (title) ui.text(rect(x, y++, tw, 1), title, S.PANEL | BOLD, LEFT);
  for (const l of lines) ui.text(rect(x, y++, tw, 1), l, S.PANEL, LEFT);
  ui.pen(profAccent(n.host));
  for (let i = 0; i < h; i++) ui.putch(r.x, r.y + i, ' ', S.BAR);
  ui.pen(C.DEFAULT);
  return h;
}

// The scrollback column of a live session; draw_scrollbar in C.
function moScrollbar(ui, offset, total) {
  const col = ui.cols - 1, f = Math.min(8 * ui.rows, Math.trunc(offset * 8 * ui.rows / total));
  ui.pen(C.DEFAULT);
  for (let y = 0; y < ui.rows; y++) {
    const up = ui.rows - 1 - y, full = f >> 3, rem = f & 7;
    ui.putch(col, y, up < full ? G.BLOCK : up === full && rem ? 0x2580 + rem : ' ', S.TRACK);
  }
  const label = ` ${offset} `;
  ui.puts(col - 1 - label.length, 0, label, S.BAR);
}

const MO_CARDS = {
  build: { host: 'homelab', title: 'Build', body: 'finished, 3 warnings' },
  plain: { host: 'homelab', title: '', body: 'backup done: 14.2 GB to nas in 6 min' },
  two: { host: 'build-box', title: 'cargo',
         body: 'test result: ok. 214 passed; 0 failed; 3 ignored; finished in 41.07 s' },
  long: { host: 'vps-fra', title: 'Deploy to staging: api-gateway 2.14.1 and friends',
          body: MO_LONG_BODY },
  more: { host: 'homelab', title: 'Build', body: 'finished, 3 warnings', extra: 12 },
  cyr: { host: 'pi-garage', title: 'Сборка', body: 'завершена, 3 предупреждения' },
  host: { host: 'edge-gateway-03.eu-west-2.internal', title: '', body: 'done', extra: 3 },
};

// A live session with a card. st.card is a name in MO_CARDS or a card;
// null takes it down. st.toast adds the deck's toast: it keeps the top
// row and the card starts under it. st.scroll shows the scrollback
// column, at that many lines back.
function moCardScreen(ui, app) {
  const st = app.state;
  const n = st.card === undefined ? MO_CARDS.build : typeof st.card === 'string' ? MO_CARDS[st.card] : st.card;
  ui.term(TERM_LINES, MO_TERM_FG, 0);
  if (st.scroll) moScrollbar(ui, st.scroll, 400);
  const top = st.toast ? 1 : 0;
  if (st.toast) toast(ui, rect(0, 0, ui.cols - 1, 1), st.toast.text, st.toast.tone || NOTE.PLAIN);
  if (n) moCard(ui, rect(0, top, ui.cols - 1, ui.rows - top), n, { tap: () => { st.card = null; } });
}

// The Notifications part of the sheet: the unread count, else how many
// the history holds.
function moNotesRight(st) {
  const unread = st.unread === undefined ? 2 : st.unread, count = st.count === undefined ? 5 : st.count;
  if (st.mode === 'off') return { right: 'off ›' };
  if (unread) return { right: `${unread} new ›`, rightBold: true };
  return { right: `${count || 'none'} ›` };
}

// The right end of a history row: the repeat count, then the age.
function moNoteRight(e) {
  return `${e.reps > 1 ? `×${e.reps}  ` : ''}${moSpan(e.age)}`;
}

// One row of the history. An unread entry has a blue mark. The title is
// bold and the body follows it. The repeat count and the age are at the
// right. Text that does not fit ends in an ellipsis. The row is text, not
// a touch target.
// rw is the width of the right column, the same for every row of the page.
function moNoteRow(ui, r, e, rw) {
  ui.pen(C.BLUE);
  if (e.unread) ui.putch(r.x, r.y, ' ', S.BAR);
  ui.pen(C.DEFAULT);
  moUnits(ui, rect(r.x + r.w - 1 - rw, r.y, rw, 1), moNoteRight(e), S.TEXT, S.MUTED, RIGHT);
  let x = r.x + 2, room = r.w - 2 - rw - 3;
  if (e.title) {
    const tl = Math.min(moLen(e.title), room);
    ui.text(rect(x, r.y, tl, 1), e.title, S.TEXT | BOLD, LEFT);
    x += tl + 2;
    room -= tl + 2;
  }
  if (room > 0) ui.text(rect(x, r.y, room, 1), e.body, S.TEXT, LEFT);
}

// The history page: newest first, one row for each. The history holds 16
// and the shortest grid has 16 rows of body, so the page has no pager.
// st.notes is a count of entries, default all. st.missed is the flood
// count.
function moNotes(ui, app) {
  const st = app.state, pg = moPage(ui), body = pg.body;
  const list = MO_NOTE_LIST.slice(0, st.notes === undefined ? MO_NOTE_LIST.length : st.notes)
    .slice(0, body.h);
  let head = pg.header;
  if (list.length) head = moPills(ui, head, [{ id: MO_ID.BTN, label: 'Clear',
    act: { tap: () => { st.notes = 0; st.missed = 0; app.note = 'Cleared'; } } }]);
  moHeader(ui, head, { path: 'Session', title: 'Notifications', back: { tap: () => app.back() } });
  if (!list.length) {
    ui.pen(C.DEFAULT);
    ui.text(rect(body.x + 1, body.y, body.w - 2, 1), 'No notifications in this session.', S.MUTED, LEFT);
  }
  const rw = Math.max(0, ...list.map((e) => moLen(moNoteRight(e))));
  list.forEach((e, i) => moNoteRow(ui, rect(body.x, body.y + i, body.w, 1), e, rw));
  // The flood count is the deck's own text, so it goes on the status row.
  const hint = st.mode === 'off' ? 'Notifications are off: Setup, System.'
    : st.missed ? `${st.missed} more came too fast to keep.` : 'The bar at the top goes back.';
  moBarRow(ui, pg.status, app.note || hint, 'Esc back');
}

// ---- Program status page (docs/program-status.md) ----

// Records as the store keeps them, in tree order (by id). progress -1 is
// none. age is seconds since the record arrived.
const MO_STATUS_LIST = [
  { id: '', state: 'blocked', kind: 'permission', app: 'claude-code', msg: 'Run `make flash`?', age: 40 },
  { id: 'deploy', state: 'working', progress: 40, app: 'deploy', title: 'Deploy prod', age: 95 },
  { id: 'deploy/web', state: 'done', app: 'deploy', title: 'web', age: 12 },
  { id: 'deploy/web/assets', state: 'working', progress: 80, app: 'deploy', title: 'assets', age: 30 },
  { id: 'deploy/db', state: 'blocked', kind: 'question', app: 'psql', title: 'migrate',
    msg: 'Drop column `legacy`?', age: 8 },
  { id: 'rsync', state: 'working', progress: -1, app: 'rsync', msg: 'photos/2026 → nas', age: 300 },
  { id: 'build', state: 'error', app: 'make', msg: 'link failed: 3 undefined symbols', age: 3 },
  { id: 'fetch', state: 'working', progress: 65, paused: true, app: 'curl', msg: 'image.iso', age: 600 },
];

// A long tree for the pager: a build with a step per package.
const MO_STATUS_LONG = [
  { id: '', state: 'working', progress: 30, app: 'ci', title: 'Pipeline 8841', age: 400 },
  ...['core', 'display', 'font', 'input', 'pstatus', 'storage', 'ssh', 'tsm', 'ui', 'vterm',
    'wifi', 'esp_hid', 'libssh2', 'monocypher', 'app', 'sim', 'tests', 'docs', 'tools']
    .map((n, i) => ({ id: `build/${n}`, state: i < 6 ? 'done' : i === 6 ? 'error' : 'working',
      progress: i < 7 ? -1 : (i * 13) % 100, app: 'cmake', title: n,
      msg: i === 6 ? 'undefined reference to `mbedtls_pk_free`' : '', age: 300 - i * 10 })),
];

// The records a frame shows. st.list: 'long' or 'none'; st.cleared drops
// the results, as Clear finished does.
const moResult = (e) => e.state === 'done' || e.state === 'error';
function moStatusRecs(st) {
  const all = st.list === 'long' ? MO_STATUS_LONG : st.list === 'none' ? [] : MO_STATUS_LIST;
  return st.cleared ? all.filter((e) => !moResult(e)) : all;
}

// The deck's own prefix: a mark and a label from a fixed vocabulary.
function moStatusMark(r, frame) {
  if (r.state === 'working') {
    if (r.paused) return { cp: G.VBAR, label: 'HOLD', pen: C.CYAN };
    return { cp: r.progress < 0 ? spinnerGlyph(frame) : G.PLAY, label: 'RUN', pen: C.CYAN };
  }
  if (r.state === 'blocked') {
    const label = { permission: 'ALLOW', question: 'ASK', auth: 'AUTH' }[r.kind] || 'WAIT';
    return { cp: G.DIAMOND, label, pen: C.AMBER };
  }
  if (r.state === 'done') return { cp: G.CHECK, label: 'DONE', pen: C.GREEN };
  if (r.state === 'error') return { cp: G.CROSS, label: 'FAIL', pen: C.RED };
  return { cp: G.LED_OFF, label: 'IDLE', pen: C.DEFAULT };
}

// The right end of a row: the percent while it runs, else the age. rw
// is the right column's width, the same for every row.
const MO_STATUS_RW = 6;
function moStatusRight(ui, r, e, look) {
  const x = r.x + r.w - 1 - MO_STATUS_RW;
  const runs = e.state === 'working' && e.progress >= 0;
  const s = runs ? `${e.progress} %` : look.age ? moSpan(e.age) : '';
  ui.pen(C.DEFAULT);
  moUnits(ui, rect(x, r.y, MO_STATUS_RW, 1), s, look.text, look.muted, RIGHT);
}

// A row's styles: on the page, or on the panel under the island. The
// panel's rows leave out the age.
const MO_ROW_PAGE = { text: S.TEXT, muted: S.MUTED, age: true };
const MO_ROW_PEEK = { text: S.PANEL, muted: S.PANEL_MUTED, age: false };

const moDepth = (e) => (e.id ? Math.min(e.id.split('/').length, 6) : 0);

// One record, indented by depth. The deck's prefix comes first. Then the
// remote's text: app in the label hue, title, msg. Text that does not
// fit ends in an ellipsis. Rows are text, not touch targets.
function moStatusRow(ui, r, e, frame, look = MO_ROW_PAGE) {
  const m = moStatusMark(e, frame);
  let x = r.x + 1 + moDepth(e) * 2;
  ui.pen(m.pen);
  ui.putch(x, r.y, m.cp, look.text | BOLD);
  ui.text(rect(x + 2, r.y, 5, 1), m.label, look.text | BOLD, LEFT);
  x += 8;
  let room = r.x + r.w - 2 - MO_STATUS_RW - x;
  const put = (text, pen, style) => {
    if (!text || room <= 0) return;
    const n = Math.min(moLen(text), room);
    ui.pen(pen);
    ui.text(rect(x, r.y, n, 1), text, style, LEFT);
    x += n + 2;
    room -= n + 2;
  };
  put(e.app, MO_LABEL, look.text);
  put(e.title, C.DEFAULT, look.text | BOLD);
  put(e.msg, C.DEFAULT, look.text);
  moStatusRight(ui, r, e, look);
  moStatusFill(ui, r, e);
  ui.pen(C.DEFAULT);
}

// Cells a row needs to show all of record e.
function moStatusW(e) {
  const parts = [e.app, e.title, e.msg].filter((t) => t);
  const text = parts.reduce((n, t) => n + moLen(t), 0) + 2 * Math.max(parts.length - 1, 0);
  return 11 + moDepth(e) * 2 + MO_STATUS_RW + text;
}

// Progress is the row's own background: from the left edge, the done
// share of the row in the cyan well; a paused record in the neutral well.
// Text over it takes the fill's ink.
function moStatusFill(ui, r, e) {
  if (e.state !== 'working' || !(e.progress >= 0)) return;
  const n = Math.round(e.progress * r.w / 100);
  if (n <= 0) return;
  ui.pen(e.paused ? C.DEFAULT : C.CYAN);
  ui.tint(rect(r.x, r.y, n, 1), S.WELL);
}

// The controls under the tree fit one row at every font. The bar and the
// tree peek are switches. Settings, at the right end, opens Setup's
// Status page for the rest.
function moStatusControls(ui, st, ctl, app) {
  const opt = st.sopt || (st.sopt = { bar: true, peek: true });
  let x = ctl.x;
  [['Bar', 'bar', MO_ID.OPT], ['Peek', 'peek', MO_ID.OPT + 1]].forEach(([cap, key, id]) => {
    const w = moCapW(cap);
    moCaption(ui, rect(x, ctl.y, w, 3), cap);
    moToggle(ui, rect(x + w, ctl.y, MO_SWITCH_W, 3), id, opt[key], {},
      { tap: () => { opt[key] = !opt[key]; } });
    x += w + MO_SWITCH_W;
  });
  const w = moActW('Settings', '›');
  moPart(ui, rect(ctl.x + ctl.w - w, ctl.y, w, 3), MO_ID.BTN + 1,
    { title: 'Settings', right: '›', tone: 'card', pad: 3 },
    { tap: () => { st.cat = 8; st.spage = 0; app.go('mo-section'); } });
}

// The status page: the record tree, paged, with the controls below it.
// It has no status row; the body takes that row too. The header counts
// the records unless the pager takes the room. st.spage is the page.
function moStatus(ui, app) {
  const st = app.state, pg = moPage(ui), body = pg.body;
  body.h += 1;
  const all = moStatusRecs(st);
  const ctl = cutBottom(body, 3);
  cutBottom(body, 1);
  const rail = cutRight(body, 1);
  cutRight(body, 1);
  const per = Math.max(1, body.h), pages = Math.max(1, Math.ceil(all.length / per));
  st.spage = Math.min(Math.max(st.spage | 0, 0), pages - 1);
  const finished = all.some(moResult);
  let head = moPager(ui, pg.header, st.spage, pages,
    { prev: { tap: () => st.spage-- }, next: { tap: () => st.spage++ } });
  if (finished) head = moPills(ui, head, [{ id: MO_ID.BTN, label: 'Clear finished',
    act: { tap: () => { st.cleared = true; app.note = 'Cleared'; } } }]);
  moFirst(ui, MO_ID.OPT);
  moHeader(ui, head, { path: 'Session', title: 'Status',
    note: all.length && pages === 1 ? `${all.length} record${all.length > 1 ? 's' : ''}` : '',
    back: { tap: () => app.back() } });
  moRail(ui, rail, st.spage, pages);
  if (!all.length) {
    ui.pen(C.DEFAULT);
    ui.text(rect(body.x + 1, body.y, body.w - 2, 1), 'No program has reported a status.', S.MUTED, LEFT);
  }
  all.slice(st.spage * per, st.spage * per + per)
    .forEach((e, i) => moStatusRow(ui, rect(body.x, body.y + i, body.w, 1), e, ui.frameNo));
  moStatusControls(ui, st, ctl, app);
  ui.key('PageUp', () => { if (st.spage > 0) st.spage--; });
  ui.key('PageDown', () => { if (st.spage < pages - 1) st.spage++; });
}

// The Status part of the sheet: what needs you, else how many records.
function moStatusPart(st) {
  const all = moStatusRecs(st), wait = all.filter((e) => e.state === 'blocked').length;
  if (wait) return { right: `${wait} need you ›`, rightBold: true };
  return { right: `${all.length || 'none'} ›` };
}

// Session sheet: a slate sheet centred over the dimmed terminal, above the
// status row. The title the remote set is the first line under the header.
// The actions are in two columns, Disconnect alone on the last row, and
// the clocks share a line. st.title is the title; '' is a remote that set
// none.
const MO_SHEET_COL = 27;
function moSheet(ui, app) {
  const st = app.state, p = moHostOf(st), m = ui.metrics();
  ui.term(TERM_LINES, MO_TERM_FG, 0);
  ui.dim();
  const area = rect(0, 0, ui.cols, ui.rows > 1 ? ui.rows - 1 : ui.rows);
  const title = st.title === undefined ? MO_HOST_TITLE : st.title;
  const cw = MO_SHEET_COL, g = m.gutter, lw = 9;
  const sheet = center(area, 2 * cw + g + 2, 18);
  ui.fill(sheet, ' ', S.TEXT);
  const inn = inset(sheet, 1, 1), x2 = inn.x + cw + g;
  const label = (x, y, text) => { ui.pen(MO_LABEL); ui.text(rect(x, y, lw, 1), text, S.TEXT, LEFT); };
  moFirst(ui, MO_ID.BTN);
  moHeader(ui, cutTop(inn, 3), { path: 'Session', title: p.name, back: { tap: () => app.back() } });
  let y = cutTop(inn, 2).y;
  label(inn.x + 1, y, 'Title');
  ui.pen(C.DEFAULT);
  ui.text(rect(inn.x + 1 + lw, y, inn.w - 2 - lw, 1), title || 'not set', title ? S.TEXT : S.MUTED, LEFT);
  y = cutTop(inn, 3).y;
  moPart(ui, rect(inn.x, y, cw, 3), MO_ID.BTN, { title: 'Status', ...moStatusPart(st) },
    { tap: () => app.go('mo-status') });
  moPart(ui, rect(x2, y, cw, 3), MO_ID.BTN + 1, { title: 'Notifications', ...moNotesRight(st) },
    { tap: () => app.go('mo-notes') });
  y = cutTop(inn, 3).y;
  moPart(ui, rect(inn.x, y, cw, 3), MO_ID.BTN + 2, { title: 'Setup', right: '›' }, { tap: () => app.go('mo-setup') });
  moPart(ui, rect(x2, y, cw, 3), MO_ID.BTN + 3, { title: 'Reset terminal' }, { tap: () => app.back() });
  y = cutTop(inn, 3).y;
  moPart(ui, rect(inn.x, y, cw, 3), MO_ID.BTN + 4, { title: 'Disconnect', tone: 'tint', accent: C.RED },
    { tap: () => app.home() });
  y = cutTop(inn, 1).y + 1;
  [['Uptime', '2 h 14 min'], ['Session', '14 min']].forEach(([l, v], i) => {
    const x = (i ? x2 : inn.x) + 1;
    label(x, y, l);
    ui.pen(C.DEFAULT);
    moUnits(ui, rect(x + lw, y, cw - 2 - lw, 1), v, S.TEXT, S.MUTED);
  });
}

// ---- The island: the status line at the top (docs/program-status.md) ----

// The island's text: the app, then the title, else the message.
const moIslandText = (e) => {
  const rest = e.title || e.msg || '';
  return e.app && rest ? `${e.app}: ${rest}` : e.app || rest;
};
const moIslandPct = (e) => (e.state === 'working' && e.progress >= 0 ? `${e.progress}%` : '');

// Cells the island needs to show all of record e, with `more` others.
function moIslandW(e, more) {
  const m = moStatusMark(e, 0), pct = moIslandPct(e), text = moIslandText(e);
  const prefix = 3 + moLen(m.label) + (pct ? 1 + moLen(pct) : 0);
  const tail = (more ? 2 + moLen(`+${more}`) : 0) + 1;
  return prefix + (text ? 3 + moLen(text) : 0) + tail;
}

// The island at x, y, w cells wide: a one-row panel. The deck's prefix in
// the state colour, a thin rule, then the remote's text, cut to fit. A
// count of the other records ends it. While the shape still moves
// (content false) only the mark and the label draw, each when it fits.
function moIsland(ui, x, y, w, e, more, frame, content = true) {
  const m = moStatusMark(e, frame), pct = moIslandPct(e), text = moIslandText(e);
  const end = x + w - 1;
  ui.pen(C.DEFAULT);
  ui.fill(rect(x, y, w, 1), ' ', S.PANEL);
  let cx = x + 1;
  const put = (s, pen, style) => {
    const n = Math.min(moLen(s), end - cx);
    if (n <= 0) return;
    ui.pen(pen);
    ui.text(rect(cx, y, n, 1), s, style, LEFT);
    cx += n;
  };
  ui.pen(m.pen);
  if (cx < end) ui.putch(cx, y, m.cp, S.PANEL | BOLD);
  cx += 2;
  if (!content) {
    if (cx + moLen(m.label) <= end) put(m.label, m.pen, S.PANEL | BOLD);
    ui.pen(C.DEFAULT);
    return;
  }
  put(m.label, m.pen, S.PANEL | BOLD);
  if (pct) { cx++; put(pct, m.pen, S.PANEL | BOLD); }
  const tail = more ? `+${more}` : '';
  const room = end - cx - 3 - (tail ? 2 + moLen(tail) : 0);
  if (text && room > 0) {
    cx++;
    put(String.fromCodePoint(G.BOX_V), C.DEFAULT, S.PANEL_MUTED);
    cx++;
    const n = Math.min(moLen(text), room);
    const app = e.app && text.startsWith(e.app) ? e.app : '';
    if (app && n > moLen(app)) {
      put(app, MO_LABEL, S.PANEL);
      const rest = Array.from(text).slice(moLen(app)).join('');
      ui.pen(C.DEFAULT);
      ui.text(rect(cx, y, n - moLen(app), 1), rest, S.PANEL, LEFT);
      cx += n - moLen(app);
    } else {
      ui.pen(app ? MO_LABEL : C.DEFAULT);
      ui.text(rect(cx, y, n, 1), text, S.PANEL, LEFT);
      cx += n;
    }
  }
  if (tail && end - cx >= 2 + moLen(tail)) {
    cx = end - moLen(tail);
    put(tail, C.DEFAULT, S.PANEL_MUTED);
  }
  ui.pen(C.DEFAULT);
  return rect(x, y, w, 1);
}

// The island over a span in eighths of a cell, x8 to x8 + w8, as the
// spring draws it. Whole cells take the panel. The left edge cell is a
// right half block when it is mostly covered; the right edge cell is a
// left block in eighths. Both are panel ink on the screen.
const MO_LEFT_EIGHTHS = [0x258F, 0x258E, 0x258D, 0x258C, 0x258B, 0x258A, 0x2589];
function moSpan8(x8, w8) {
  const lx = Math.floor(x8 / 8), fl = (8 - (x8 % 8)) % 8;
  const rx = Math.floor((x8 + w8) / 8), fr = (x8 + w8) % 8;
  return { lx, fl, bx: fl === 0 || fl >= 6 ? lx : lx + 1, rx, fr };
}
function moSpan8Edges(ui, sp, y) {
  ui.pen(C.DEFAULT);
  if (sp.fl >= 2 && sp.fl < 6) ui.putch(sp.lx, y, G.RHALF, S.PANEL_EDGE);
  if (sp.fr > 0) ui.putch(sp.rx, y, MO_LEFT_EIGHTHS[sp.fr - 1], S.PANEL_EDGE);
}
function moIslandAt(ui, x8, y, w8, e, more, frame, content) {
  const sp = moSpan8(x8, w8);
  moSpan8Edges(ui, sp, y);
  if (sp.rx > sp.bx) moIsland(ui, sp.bx, y, sp.rx - sp.bx, e, more, frame, content);
}

// The tree peek under the island: the same span in eighths, from row y
// down h2 half rows. Whole rows take the panel, with the island's edges.
// An odd half row ends it in upper half blocks. With content the rows
// draw as status rows on the panel, without the age.
function moPeekAt(ui, x8, y, w8, h2, rows, frame, content) {
  const sp = moSpan8(x8, w8);
  if (sp.rx <= sp.bx) return;
  const w = sp.rx - sp.bx;
  for (let i = 0; i < h2 >> 1; i++) {
    moSpan8Edges(ui, sp, y + i);
    ui.fill(rect(sp.bx, y + i, w, 1), ' ', S.PANEL);
    if (content && i < rows.length)
      moStatusRow(ui, rect(sp.bx, y + i, w, 1), rows[i], frame, MO_ROW_PEEK);
  }
  if (h2 & 1)
    for (let x = sp.bx; x < sp.rx; x++) ui.putch(x, y + (h2 >> 1), G.HALF_UP, S.PANEL_EDGE);
}

// Where the island sits: top centre, or aside, right or left.
function moIslandX(slot, w, cols) {
  if (slot === 'right') return cols - 1 - w;
  if (slot === 'left') return 0;
  return (cols - w) >> 1;
}

const MO_ISLANDS = {
  run: { rec: { state: 'working', progress: 40, app: 'rsync', msg: 'photos/2026 → nas' }, more: 0 },
  allow: { rec: { state: 'blocked', kind: 'permission', app: 'claude-code', msg: 'Run `make flash`?' }, more: 2 },
  done: { rec: { state: 'done', app: 'terraform' }, more: 0 },
  spin: { rec: { state: 'working', progress: -1, app: 'cargo',
    title: 'build --release --target xtensa-esp32s3-espidf --features full' }, more: 1 },
  fail: { rec: { state: 'error', app: 'make', msg: 'link failed: 3 undefined symbols' }, more: 0 },
};

// The session with the island. st.island names a record above. News
// unfolds it to the full line; st.compact shows it folded, the state and
// the app only, up to half the screen. st.slot is centre, right or left.
// st.w8 is a width in eighths while the spring runs, about the resting
// centre: opening holds the text back. st.fold draws that width folding
// to compact, its text up, in whole cells. st.card puts a notification
// card under it.
function moIslandScreen(ui, app) {
  const st = app.state, d = MO_ISLANDS[st.island || 'run'];
  ui.term(TERM_LINES, MO_TERM_FG, 0);
  const compact = st.compact || st.fold;
  const rec = compact ? { ...d.rec, title: '', msg: '' } : d.rec;
  const w = Math.min(moIslandW(rec, d.more), compact ? ui.cols >> 1 : ui.cols - 2);
  const x = moIslandX(st.slot, w, ui.cols);
  if (st.w8) {
    const c8 = x * 8 + w * 4;
    const x8 = st.fold ? (c8 - (st.w8 >> 1) + 4) & ~7 : c8 - (st.w8 >> 1);
    moIslandAt(ui, x8, 0, st.w8, rec, d.more, ui.frameNo, !!st.fold);
  } else {
    moIsland(ui, x, 0, w, rec, d.more, ui.frameNo);
  }
  if (st.card) moCard(ui, rect(0, 1, ui.cols - 1, ui.rows - 1), MO_CARDS.build, {});
}

// The session with the tree peek under the island. The island takes the
// first row's record and the rows' width. st.peek 'run' lists the last
// three records, else the first five. st.h2 is a height in half rows
// while it springs open: the rows wait for the shape.
function moPeekScreen(ui, app) {
  const st = app.state;
  const rows = st.peek === 'run' ? MO_STATUS_LIST.slice(5) : MO_STATUS_LIST.slice(0, 5);
  const rec = rows[0], more = MO_STATUS_LIST.length - 1;
  ui.term(TERM_LINES, MO_TERM_FG, 0);
  const need = Math.max(moIslandW(rec, more), ...rows.map(moStatusW));
  const w = Math.min(need, ui.cols - 2), x = (ui.cols - w) >> 1;
  moIsland(ui, x, 0, w, rec, more, ui.frameNo);
  moPeekAt(ui, x * 8, 1, w * 8, st.h2 || rows.length * 2, rows, ui.frameNo, !st.h2);
}

// Block, box and mark glyphs the look draws with, at this font. Each
// shows on the slate and on a panel. It checks the font, not a screen.
function moGlyphs(ui) {
  const RANGES = [[0x2580, 0x259F], [0x2500, 0x251F], [0x25A0, 0x25CF],
    [0x2190, 0x2195], [0x2713, 0x2718], [0x2039, 0x203A], [0x2026, 0x2026]];
  let x = 1, y = 0;
  ui.pen(C.DEFAULT);
  ui.fill(rect(0, 0, ui.cols, ui.rows), ' ', S.TEXT);
  ui.pen(C.CYAN);
  for (const [from, to] of RANGES) {
    for (let cp = from; cp <= to && y < ui.rows; cp++) {
      ui.putch(x, y, cp, S.TEXT);
      ui.putch(x + 1, y, cp, S.PANEL);
      x += 3;
      if (x + 3 > ui.cols) { x = 1; y++; }
    }
    if (x !== 1) { x = 1; y++; }
  }
  ui.pen(C.DEFAULT);
}

// A host form in a known state, for a gate frame. `more` adds state: the
// caret, or the stored keys.
const moFormState = (over, edit = -1, more = {}) => () => {
  const base = { name: 'homelab', user: 'root', host: '192.168.1.10', port: '22',
                 pass: 'hunter22', auth: 0, key: '', show: false, via: 0, echo: 0, cmd: '' };
  return { host: 0, formFor: 0, form: { ...base, ...over }, formWas: JSON.stringify(base),
           orig: 'homelab', edit, ...more };
};

const MO_LONG_HOST = 'edge-gateway-03.eu-west-2.compute.internal.example-corp.co.uk';

// The frames the C kit must match cell for cell. kitcheck.mjs draws each
// frame and compares it with the lab screen of the same name.
// `state` makes the sketch state. `pose` is the key focus or the held finger.
export const MO_GATE = [
  { name: 'mo-parts', sketch: 'mo-parts' },
  { name: 'mo-home', sketch: 'mo-home' },
  { name: 'mo-home-keys', sketch: 'mo-home', pose: { focus: MO_ID.HOST + 1 } },
  { name: 'mo-home-down', sketch: 'mo-home', pose: { down: MO_ID.HOST + 2 } },
  { name: 'mo-home-pair', sketch: 'mo-home', state: () => ({ pair: true }) },
  { name: 'mo-home-32', sketch: 'mo-home', state: () => ({ hosts: PROFILES32, page: 1 }) },
  { name: 'mo-home-32-last', sketch: 'mo-home',
    state: () => ({ hosts: PROFILES32, page: 1, lastRow: true }) },
  { name: 'mo-home-32-pair', sketch: 'mo-home',
    state: () => ({ hosts: PROFILES32, page: 0, pair: true }) },
  // An untagged build: a hash too long beside the pager at 12x24.
  { name: 'mo-home-32-hash', sketch: 'mo-home',
    state: () => ({ hosts: PROFILES32, page: 1, version: '4930f23-dirty' }) },
  { name: 'mo-host', sketch: 'mo-host' },
  { name: 'mo-host-key', sketch: 'mo-host', state: () => ({ host: 3 }), pose: { focus: MO_ID.BTN + 2 } },
  { name: 'mo-confirm', sketch: 'mo-confirm' },
  { name: 'mo-confirm-ask', sketch: 'mo-confirm', pose: { focus: MO_ID.BTN + 1 },
    state: () => ({ ask: { title: 'Discard the changes?', verb: 'Discard', accent: C.AMBER,
                           lines: ['This host keeps its old values.', ''] } }) },
  { name: 'mo-edit', sketch: 'mo-edit' },
  { name: 'mo-edit-new', sketch: 'mo-edit', state: () => ({ host: -1 }) },
  { name: 'mo-edit-typing', sketch: 'mo-edit', state: moFormState({ host: '192.168.1.1', show: true }, 2) },
  { name: 'mo-edit-bad', sketch: 'mo-edit', state: moFormState({ name: '', port: '70000' }) },
  { name: 'mo-edit-key', sketch: 'mo-edit', state: moFormState({ auth: 1, key: MO_KEYS[0].id }),
    pose: { focus: MO_ID.OPT } },
  { name: 'mo-edit-nokey', sketch: 'mo-edit', state: moFormState({ auth: 1 }, -1, { keys: [] }) },
  { name: 'mo-edit-caret', sketch: 'mo-edit', state: moFormState({ host: MO_LONG_HOST }, 2, { caret: 24 }) },
  { name: 'mo-edit-secret', sketch: 'mo-edit', state: moFormState({}, 4, { caret: 3 }) },
  { name: 'mo-edit-worst', sketch: 'mo-edit',
    state: moFormState({ name: '', host: MO_LONG_HOST, auth: 1, key: MO_KEYS[0].id }, 2, { caret: 24 }) },
  { name: 'mo-edit-mosh', sketch: 'mo-edit', pose: { focus: MO_ID.OPT + 5 },
    state: moFormState({ auth: 1, key: MO_KEYS[1].id, via: 1, echo: 1, cmd: 'tmux new -A -s deck' }) },
  { name: 'mo-status-busy', sketch: 'mo-home', state: () => ({ bar: 'busy' }) },
  { name: 'mo-status-busy-blink', sketch: 'mo-home', state: () => ({ bar: 'busy-blink' }) },
  { name: 'mo-status-alert', sketch: 'mo-home', state: () => ({ bar: 'alert' }) },
  { name: 'mo-status-off', sketch: 'mo-home', state: () => ({ bar: 'off' }) },
  { name: 'mo-status-locks-none', sketch: 'mo-home', state: () => ({ bar: 'locks-none' }) },
  { name: 'mo-status-locks-both', sketch: 'mo-home', state: () => ({ bar: 'locks-both' }) },
  { name: 'mo-status-note', sketch: 'mo-home', state: () => ({ bar: 'note' }) },
  { name: 'mo-status-note-good', sketch: 'mo-home', state: () => ({ bar: 'note-good' }) },
  { name: 'mo-status-note-alert', sketch: 'mo-home', state: () => ({ bar: 'note-alert' }) },
  { name: 'mo-status-hint', sketch: 'mo-home', state: () => ({ bar: 'hint' }) },
  { name: 'mo-status-net-up', sketch: 'mo-home', state: () => ({ bar: 'net-up' }) },
  { name: 'mo-status-kbd-up', sketch: 'mo-home', state: () => ({ bar: 'kbd-up' }) },
  { name: 'mo-status-net-lost', sketch: 'mo-home', state: () => ({ bar: 'net-lost' }) },
  { name: 'mo-status-collapse', sketch: 'mo-home', state: () => ({ bar: 'collapse' }) },
  { name: 'mo-status-up-note', sketch: 'mo-home', state: () => ({ bar: 'up-note' }) },
  { name: 'mo-session-toast', sketch: 'mo-session' },
  { name: 'mo-card', sketch: 'mo-card' },
  { name: 'mo-card-plain', sketch: 'mo-card', state: () => ({ card: 'plain' }) },
  { name: 'mo-card-long', sketch: 'mo-card', state: () => ({ card: 'long' }) },
  { name: 'mo-card-more', sketch: 'mo-card', state: () => ({ card: 'more' }) },
  { name: 'mo-card-cyr', sketch: 'mo-card', state: () => ({ card: 'cyr' }) },
  { name: 'mo-card-host', sketch: 'mo-card', state: () => ({ card: 'host' }) },
  { name: 'mo-card-toast', sketch: 'mo-card',
    state: () => ({ toast: { text: 'session dropped - reconnecting' } }) },
  { name: 'mo-session-toast-ok', sketch: 'mo-session',
    state: () => ({ toast: { text: 'homelab - F12 or long-press for menu', tone: NOTE.GOOD } }) },
  { name: 'mo-glyphs', sketch: 'mo-glyphs' },
  { name: 'mo-setup', sketch: 'mo-setup', pose: { focus: MO_ID.HUB + 3 } },
  { name: 'mo-section-status', sketch: 'mo-section', state: () => ({ cat: 8 }) },
  { name: 'mo-section-wifi', sketch: 'mo-section', state: () => ({ cat: 1 }) },
  { name: 'mo-section-wifi-down', sketch: 'mo-section', state: () => ({ cat: 1, wifi: WIFI_DOWN }) },
  { name: 'mo-section-wifi-full', sketch: 'mo-section',
    state: () => ({ cat: 1, wifi: WIFI_FULL, spage: 1, tileFocus: true }) },
  { name: 'mo-net', sketch: 'mo-net', state: () => ({ net: 0 }) },
  { name: 'mo-net-locked', sketch: 'mo-net', state: () => ({ net: 1 }), pose: { focus: MO_ID.BTN + 2 } },
  { name: 'mo-net-last', sketch: 'mo-net', state: () => ({ net: 2 }), pose: { focus: MO_ID.BTN } },
  { name: 'mo-confirm-forget-net', sketch: 'mo-confirm', pose: { focus: MO_ID.BTN },
    state: () => ({ ask: { title: 'Forget HomeAP?', verb: 'Forget', accent: C.RED,
                           lines: ['The deck leaves this network.', ''] } }) },
  { name: 'mo-section-kbd', sketch: 'mo-section', state: () => ({ cat: 2 }) },
  { name: 'mo-section-kbd-none', sketch: 'mo-section', state: () => ({ cat: 2, kbd: KBD_NONE }) },
  { name: 'mo-section-kbd-full', sketch: 'mo-section',
    state: () => ({ cat: 2, kbd: KBD_FULL, spage: 1, tileFocus: true }) },
  { name: 'mo-kbd', sketch: 'mo-kbd', state: () => ({ kbdi: 0 }) },
  { name: 'mo-kbd-paired', sketch: 'mo-kbd', state: () => ({ kbdi: 1 }) },
  { name: 'mo-confirm-forget-kbd', sketch: 'mo-confirm', pose: { focus: MO_ID.BTN },
    state: () => ({ ask: { title: 'Forget Keychron K2?', verb: 'Forget', accent: C.RED,
                           lines: ['Pair it again to use it.', 'It disconnects now.'] } }) },
  { name: 'mo-section-fx', sketch: 'mo-section', state: () => ({ cat: 3 }), pose: { focus: MO_ID.OPT + 16 } },
  { name: 'mo-section-motion', sketch: 'mo-section', state: () => ({ cat: 4 }), pose: { down: MO_ID.OPT + 9 } },
  { name: 'mo-section-system', sketch: 'mo-section', state: () => ({ cat: 5 }), pose: { focus: MO_ID.OPT + 16 } },
  { name: 'mo-section-danger', sketch: 'mo-section', state: () => ({ cat: 5, spage: 9 }),
    pose: { focus: MO_ID.OPT + 48 } },
  { name: 'mo-section-keystore', sketch: 'mo-section', state: () => ({ cat: 6 }), pose: { focus: MO_ID.OPT + 16 } },
  { name: 'mo-section-saver', sketch: 'mo-section', state: () => ({ cat: 7, tileFocus: true }) },
  { name: 'mo-section-saver-off', sketch: 'mo-section', state: () => ({ cat: 7, opt: { sv: false } }) },
  { name: 'mo-section-hosts', sketch: 'mo-section', state: () => ({ cat: 0 }) },
  { name: 'mo-section-hosts-few', sketch: 'mo-section',
    state: () => ({ cat: 0, hosts: PROFILES.slice(0, 5) }) },
  { name: 'mo-section-hosts-32', sketch: 'mo-section',
    state: () => ({ cat: 0, hosts: PROFILES32, max: 40, spage: 1, tileFocus: true }) },
  { name: 'mo-section-hosts-live', sketch: 'mo-section', state: () => ({ cat: 0, live: true }) },
  { name: 'mo-section-hosts-empty', sketch: 'mo-section', state: () => ({ cat: 0, hosts: [] }) },
  { name: 'mo-list', sketch: 'mo-list' },
  { name: 'mo-list-2', sketch: 'mo-list', state: () => ({ lpage: 1, net: 12 }), pose: { focus: MO_ID.ROW + 12 } },
  { name: 'mo-unlock', sketch: 'mo-unlock' },
  { name: 'mo-unlock-code', sketch: 'mo-unlock', state: () => ({ code: '12' }), pose: { down: MO_ID.KEY + 4 } },
  { name: 'mo-unlock-known', sketch: 'mo-unlock', state: () => ({ code: '12', expected: 6 }) },
  { name: 'mo-unlock-wrong', sketch: 'mo-unlock', state: () => ({ note: '✘ wrong code', wait: 12 }) },
  { name: 'mo-unlock-wait', sketch: 'mo-unlock', state: () => ({ wait: 12 }) },
  { name: 'mo-unlock-check', sketch: 'mo-unlock', state: () => ({ deriving: true }) },
  { name: 'mo-unlock-new', sketch: 'mo-unlock',
    state: () => ({ flow: true, phase: 'new', creating: true, code: 'ab7', reveal: '7' }) },
  { name: 'mo-unlock-mismatch', sketch: 'mo-unlock',
    state: () => ({ flow: true, phase: 'new', note: 'The codes do not match' }) },
  { name: 'mo-unlock-resume', sketch: 'mo-unlock',
    state: () => ({ flow: true, resume: true, code: '1', expected: 4 }) },
  { name: 'mo-connect', sketch: 'mo-connect' },
  { name: 'mo-connect-retry', sketch: 'mo-connect', state: () => ({ retry: true }) },
  { name: 'mo-fail', sketch: 'mo-fail', pose: { focus: MO_ID.BTN + 1 } },
  { name: 'mo-fail-long', sketch: 'mo-fail', state: () => ({ long: true }), pose: { focus: MO_ID.BTN + 1 } },
  { name: 'mo-hostkey', sketch: 'mo-hostkey', pose: { focus: MO_ID.BTN } },
  { name: 'mo-hostkey-changed', sketch: 'mo-hostkey-changed', pose: { focus: MO_ID.BTN } },
  { name: 'mo-confirm-replace', sketch: 'mo-confirm', pose: { focus: MO_ID.BTN },
    state: () => ({ ask: { title: 'Replace the pinned key?', verb: 'Replace', accent: C.RED,
                           lines: ['A changed key can mean an attack.', 'The old pin is lost.'] } }) },
  { name: 'mo-menu', sketch: 'mo-menu', pose: { focus: MO_ID.BTN } },
  { name: 'mo-menu-empty', sketch: 'mo-menu', state: () => ({ title: '', unread: 0, count: 0, list: 'none' }) },
  { name: 'mo-menu-long', sketch: 'mo-menu', state: () => ({ title: MO_LONG_TITLE }) },
  { name: 'mo-island', sketch: 'mo-island' },
  { name: 'mo-island-allow', sketch: 'mo-island', state: () => ({ island: 'allow' }) },
  { name: 'mo-island-done', sketch: 'mo-island', state: () => ({ island: 'done' }) },
  { name: 'mo-island-spin', sketch: 'mo-island', state: () => ({ island: 'spin' }) },
  { name: 'mo-island-fail', sketch: 'mo-island', state: () => ({ island: 'fail' }) },
  { name: 'mo-island-compact', sketch: 'mo-island', state: () => ({ compact: true }) },
  { name: 'mo-island-fold', sketch: 'mo-island', state: () => ({ fold: true, w8: 230 }) },
  { name: 'mo-island-right', sketch: 'mo-island', state: () => ({ island: 'allow', slot: 'right', compact: true }) },
  { name: 'mo-island-left', sketch: 'mo-island', state: () => ({ island: 'allow', slot: 'left', compact: true }) },
  { name: 'mo-island-grow', sketch: 'mo-island', state: () => ({ w8: 75 }) },
  { name: 'mo-island-seed', sketch: 'mo-island', state: () => ({ island: 'allow', w8: 21 }) },
  { name: 'mo-island-card', sketch: 'mo-island', state: () => ({ island: 'allow', card: true }) },
  { name: 'mo-peek', sketch: 'mo-peek' },
  { name: 'mo-peek-run', sketch: 'mo-peek', state: () => ({ peek: 'run' }) },
  { name: 'mo-peek-open', sketch: 'mo-peek', state: () => ({ h2: 5 }) },
  { name: 'mo-status', sketch: 'mo-status' },
  { name: 'mo-status-calm', sketch: 'mo-status', state: () => ({ cleared: true }) },
  { name: 'mo-status-long', sketch: 'mo-status', state: () => ({ list: 'long' }) },
  { name: 'mo-status-empty', sketch: 'mo-status', state: () => ({ list: 'none' }) },
  { name: 'mo-notes', sketch: 'mo-notes' },
  { name: 'mo-notes-empty', sketch: 'mo-notes', state: () => ({ notes: 0 }) },
  { name: 'mo-notes-few', sketch: 'mo-notes', state: () => ({ notes: 5, missed: 184 }) },
  { name: 'mo-pair-scan', sketch: 'mo-pair' },
  { name: 'mo-pair', sketch: 'mo-pair', state: () => ({ n: 2 }), pose: { focus: MO_ID.HOST } },
  { name: 'mo-pair-closing', sketch: 'mo-pair', state: () => ({ n: 1, left: 9 }), pose: { focus: MO_ID.BTN } },
  { name: 'mo-pair-many', sketch: 'mo-pair', state: () => ({ n: 8 }), pose: { down: MO_ID.HOST + 1 } },
  { name: 'mo-pair-many-2', sketch: 'mo-pair', state: () => ({ n: 8, page: 1 }), pose: { focus: MO_ID.HOST + 6 } },
  { name: 'mo-confirm-forget', sketch: 'mo-confirm', pose: { focus: MO_ID.BTN },
    state: () => ({ ask: { title: 'Forget every paired keyboard?', verb: 'Forget', accent: C.RED,
                           lines: ['Every bond is deleted from the deck.', 'Pair again from this page.'] } }) },
  { name: 'mo-wifiprov', sketch: 'mo-wifi' },
  { name: 'mo-wifiprov-test', sketch: 'mo-wifi', state: () => ({ phase: 'test' }) },
  { name: 'mo-wifiprov-fail', sketch: 'mo-wifi', state: () => ({ phase: 'fail' }) },
  { name: 'mo-wifiprov-ok', sketch: 'mo-wifi', state: () => ({ phase: 'ok' }) },
  { name: 'mo-wifiadd', sketch: 'mo-wifiadd' },
  { name: 'mo-wifiadd-typing', sketch: 'mo-wifiadd',
    state: () => ({ wa: { ssid: 'Workshop', pass: '', show: false }, edit: 0, caret: 4 }) },
  { name: 'mo-wifiadd-bad', sketch: 'mo-wifiadd',
    state: () => ({ wa: { ssid: 'Workshop', pass: 'short', show: false }, edit: -1 }) },
  { name: 'mo-import-phone', sketch: 'mo-import' },
  { name: 'mo-import-pc', sketch: 'mo-import', state: () => ({ mode: 'pc' }) },
  { name: 'mo-import-pc-off', sketch: 'mo-import', state: () => ({ mode: 'pc', pop: false }) },
  { name: 'mo-import-saved', sketch: 'mo-import', state: () => ({ mode: 'pc', saved: 2, name: 'nas' }) },
  { name: 'mo-import-both', sketch: 'mo-import', state: () => ({ saved: 2, removed: 1, name: 'homelab' }) },
  { name: 'mo-import-removed', sketch: 'mo-import', state: () => ({ removed: 1, name: 'old-box' }) },
  { name: 'mo-import-rejected', sketch: 'mo-import',
    state: () => ({ mode: 'pc', err: 'a host needs an address' }) },
];

export const MO_SKETCHES = [
  { name: 'mo-home', title: 'Hosts: tap connects, hold for options', theme: 'slate', draw: moHome },
  { name: 'mo-host', title: 'Host page (hold on a tile)', theme: 'slate', draw: moHost },
  { name: 'mo-confirm', title: 'Question page', theme: 'slate', draw: moConfirm },
  { name: 'mo-edit', title: 'Host form', theme: 'slate', draw: moEdit },
  { name: 'mo-setup', title: 'Setup hub', theme: 'slate', draw: moSetup },
  { name: 'mo-section', title: 'Setup section: switches and choices', theme: 'slate', draw: moSection },
  { name: 'mo-net', title: 'Saved network page', theme: 'slate', draw: moNet },
  { name: 'mo-kbd', title: 'Paired keyboard page', theme: 'slate', draw: moKbd },
  { name: 'mo-list', title: 'Paged list with pager and rail', theme: 'slate', draw: moList },
  { name: 'mo-unlock', title: 'Access code pad', theme: 'slate', draw: moUnlock },
  { name: 'mo-connect', title: 'Connecting', theme: 'slate', draw: (u, a) => moConnect(u, a, false) },
  { name: 'mo-fail', title: 'Connect failed', theme: 'slate', draw: (u, a) => moConnect(u, a, true) },
  { name: 'mo-hostkey', title: 'Host key, first contact', theme: 'slate', draw: (u, a) => moHostKey(u, a, false) },
  { name: 'mo-hostkey-changed', title: 'Host key changed', theme: 'slate', draw: (u, a) => moHostKey(u, a, true) },
  { name: 'mo-pair', title: 'Pair a keyboard', theme: 'slate', draw: moPair },
  { name: 'mo-wifi', title: 'Add a network from the phone', theme: 'slate', draw: moWifi },
  { name: 'mo-wifiadd', title: 'Add a network by hand', theme: 'slate', draw: moWifiAdd },
  { name: 'mo-import', title: 'Import hosts', theme: 'slate', draw: moImport },
  { name: 'mo-menu', title: 'Session sheet', theme: 'slate', draw: moSheet },
  { name: 'mo-session', title: 'Session toast', theme: 'slate', draw: moSession },
  { name: 'mo-card', title: 'Notification card', theme: 'slate', draw: moCardScreen },
  { name: 'mo-notes', title: 'Notification history', theme: 'slate', draw: moNotes },
  { name: 'mo-status', title: 'Program status page', theme: 'slate', draw: moStatus },
  { name: 'mo-island', title: 'Status island over the session', theme: 'slate', draw: moIslandScreen },
  { name: 'mo-peek', title: 'Tree peek under the island', theme: 'slate', draw: moPeekScreen },
  { name: 'mo-glyphs', title: 'Block, box and mark glyphs', theme: 'slate', draw: moGlyphs },
  { name: 'mo-parts', title: 'Parts in every state', theme: 'slate', draw: moParts },
];
