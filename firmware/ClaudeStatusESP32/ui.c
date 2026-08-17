#include "ui.h"
#include "lvgl.h"
#include "ble_service.h"
#include "src/fonts/fonts.h"
#include <stdio.h>
#include <string.h>

// Palette lifted straight from the "Organic" design tokens used by the
// mockup (_ds/organic-.../styles.css). The idle screen keeps the dark
// "screen" look; the account/session view is the mockup's "voyant" style
// — light per-account zones with solid, status-colored session pills,
// rather than a dark screen with subtle low-opacity pills.
#define COLOR_SCREEN_BG        0x161412 // idle screen bg; reused as the divider line between two account zones
#define COLOR_TEXT_CREAM       0xf5ead8 // idle clock
#define COLOR_TEXT_MUTED       0x7d766a // idle caption
#define COLOR_ZONE_BG          0xf9f4ed // neutral-100 — account zone background (BOLD style)
#define COLOR_ACCOUNT_NAME     0x5c574d // muted account name text (BOLD style, on light zone bg)
#define COLOR_BLOCKS_NAME      0xa89f8f // dimmer account name (BLOCKS style, on dark screen bg)
#define COLOR_INK              0x181613 // icons + status text (labels reuse it at reduced opacity)
#define COLOR_PILL_WORKING     0xccdbb2 // accent-2-300 — working session pill/block background
#define COLOR_PILL_WAITING     0xffc6a5 // accent-300 — waiting session pill/block background
#define COLOR_PILL_DONE        0xeee7db // neutral-200 — done session pill/block background
#define COLOR_PILL_IDLE        0xd9d1bf // neutral-300 (approx) — idle session pill/block background, a visibly darker/more saturated grey than "done"'s pale cream

#define MAX_ACCOUNTS UI_MAX_ACCOUNTS
#define MAX_SESSIONS_PER_ACCOUNT UI_MAX_SESSIONS_PER_ACCOUNT
#define MAX_BLINK_TARGETS (MAX_ACCOUNTS * MAX_SESSIONS_PER_ACCOUNT)
#define MAX_NAME_LEN 32
#define MAX_LABEL_LEN 32

static lv_obj_t *s_idle_cont;
static lv_obj_t *s_active_cont;
static lv_obj_t *s_time_label;
static lv_obj_t *s_caption_label;

// Objects that should blink while "waiting": the small dot in BOLD style,
// or the whole colored block in BLOCKS style. Toggling overall opa (not
// just bg_opa) is what makes it work for both — a childless dot and an
// object with label children both fade the same way, matching the
// mockup's CSS `opacity:1 <-> .25`.
static lv_obj_t *s_blink_targets[MAX_BLINK_TARGETS];
static uint8_t s_blink_target_count;
static bool s_blink_on = true;
static lv_timer_t *s_blink_timer;

static ui_style_t s_style = UI_STYLE_BOLD;

// Deep copy of the last data passed to ui_show_accounts, so ui_toggle_style
// can re-render in the new style without needing fresh data from the caller.
typedef struct {
  char label[MAX_LABEL_LEN];
  ui_session_status_t status;
} cached_session_t;

typedef struct {
  char name[MAX_NAME_LEN];
  cached_session_t sessions[MAX_SESSIONS_PER_ACCOUNT];
  uint8_t session_count;
} cached_account_t;

static cached_account_t s_cached_accounts[MAX_ACCOUNTS];
static uint8_t s_cached_account_count;
static bool s_active_shown; // true once ui_show_accounts has run and idle hasn't taken over since

// Tap targets: one per currently-rendered session pill/block, so its
// LV_EVENT_CLICKED handler knows which (account, label) to notify over
// BLE. Points into s_cached_accounts — safe because registration only
// happens from within rebuild_active_screen()'s builders, which run
// immediately after s_cached_accounts is populated, and both are cleared
// and rebuilt together on every subsequent call.
typedef struct {
  const char *account;
  const char *label;
} tap_ctx_t;

static tap_ctx_t s_tap_ctx[MAX_BLINK_TARGETS]; // same max as sessions on screen
static uint8_t s_tap_ctx_count;

static void session_tap_event_cb(lv_event_t *e)
{
  tap_ctx_t *ctx = (tap_ctx_t *)lv_event_get_user_data(e);
  if (ctx) ble_service_notify_tap(ctx->account, ctx->label);
}

// Makes a session pill/block tappable: brings the owning terminal/editor
// to the front on the paired Mac (see ble_service_notify_tap()).
static void make_tappable(lv_obj_t *obj, const char *account, const char *label)
{
  if (s_tap_ctx_count >= MAX_BLINK_TARGETS) return;
  tap_ctx_t *ctx = &s_tap_ctx[s_tap_ctx_count++];
  ctx->account = account;
  ctx->label = label;
  lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(obj, session_tap_event_cb, LV_EVENT_CLICKED, ctx);
  // Subtle press feedback since these objects don't use LVGL's default
  // theme (which would otherwise dim on LV_STATE_PRESSED automatically).
  lv_obj_set_style_bg_opa(obj, 200, LV_STATE_PRESSED);
}

static void add_blink_target(lv_obj_t *obj)
{
  if (s_blink_target_count >= MAX_BLINK_TARGETS) return;
  s_blink_targets[s_blink_target_count++] = obj;
}

static void blink_timer_cb(lv_timer_t *timer)
{
  (void)timer;
  s_blink_on = !s_blink_on;
  lv_opa_t opa = s_blink_on ? LV_OPA_COVER : 64;
  for (uint8_t i = 0; i < s_blink_target_count; i++)
  {
    lv_obj_set_style_opa(s_blink_targets[i], opa, 0);
  }
}

static void spinner_angle_anim_cb(void *var, int32_t v)
{
  lv_obj_set_style_transform_angle((lv_obj_t *)var, (int16_t)v, LV_PART_MAIN);
}

static void add_spinner(lv_obj_t *parent)
{
  lv_obj_t *arc = lv_arc_create(parent);
  lv_obj_set_size(arc, 14, 14);
  lv_obj_center(arc);
  lv_arc_set_bg_angles(arc, 0, 360);
  lv_arc_set_angles(arc, 0, 90); // solid quarter-ring "indicator", like a CSS border-top spinner
  lv_arc_set_rotation(arc, 270);
  // static base ring, translucent — the CSS spinner's gray border
  lv_obj_set_style_arc_width(arc, 3, LV_PART_MAIN);
  lv_obj_set_style_arc_color(arc, lv_color_hex(COLOR_INK), LV_PART_MAIN);
  lv_obj_set_style_arc_opa(arc, 89, LV_PART_MAIN); // ~35%
  lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
  // spinning solid segment — the CSS spinner's colored border-top
  lv_obj_set_style_arc_width(arc, 3, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(arc, lv_color_hex(COLOR_INK), LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
  lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_transform_pivot_x(arc, 7, LV_PART_MAIN);
  lv_obj_set_style_transform_pivot_y(arc, 7, LV_PART_MAIN);

  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, arc);
  lv_anim_set_exec_cb(&a, spinner_angle_anim_cb);
  lv_anim_set_values(&a, 0, 3600);
  lv_anim_set_time(&a, 800);
  lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
  lv_anim_set_path_cb(&a, lv_anim_path_linear);
  lv_anim_start(&a);
}

static void add_waiting_dot(lv_obj_t *parent)
{
  lv_obj_t *dot = lv_obj_create(parent);
  lv_obj_remove_style_all(dot);
  lv_obj_set_size(dot, 13, 13);
  lv_obj_center(dot);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(dot, lv_color_hex(COLOR_INK), 0);
  lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);
  add_blink_target(dot);
}

static void add_done_ring(lv_obj_t *parent)
{
  lv_obj_t *ring = lv_obj_create(parent);
  lv_obj_remove_style_all(ring);
  lv_obj_set_size(ring, 11, 11);
  lv_obj_center(ring);
  lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(ring, 2, 0);
  lv_obj_set_style_border_color(ring, lv_color_hex(COLOR_INK), 0);
  lv_obj_set_style_border_opa(ring, LV_OPA_COVER, 0);
  lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
}

static void status_text_and_color(ui_session_status_t status, const char **status_text, uint32_t *bg_color)
{
  switch (status)
  {
    case UI_SESSION_WORKING: *status_text = "TRAVAILLE"; *bg_color = COLOR_PILL_WORKING; break;
    case UI_SESSION_WAITING: *status_text = "ATTEND";    *bg_color = COLOR_PILL_WAITING; break;
    case UI_SESSION_IDLE:    *status_text = "INACTIF";   *bg_color = COLOR_PILL_IDLE;    break;
    case UI_SESSION_DONE:    *status_text = "TERMINÉ";   *bg_color = COLOR_PILL_DONE;    break;
    // No default: keeping every enumerator explicit here (and in the icon
    // switch below) means -Wswitch warns if a 5th status is ever added and
    // one of these switches isn't updated to match.
  }
}

// --- BOLD style ("voyant"): solid-color pill per session, with an icon ---

static lv_obj_t *make_pill(lv_obj_t *parent, uint32_t bg_color)
{
  lv_obj_t *pill = lv_obj_create(parent);
  lv_obj_remove_style_all(pill);
  lv_obj_set_width(pill, LV_PCT(100));
  lv_obj_set_height(pill, LV_SIZE_CONTENT);
  lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(pill, lv_color_hex(bg_color), 0);
  lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_hor(pill, 10, 0);
  lv_obj_set_style_pad_ver(pill, 5, 0);
  lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(pill, 9, 0);
  lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(pill, LV_OBJ_FLAG_CLICKABLE);
  return pill;
}

static void build_session_pill_bold(lv_obj_t *list, const char *account, const cached_session_t *s)
{
  const char *status_text;
  uint32_t pill_color;
  status_text_and_color(s->status, &status_text, &pill_color);

  lv_obj_t *pill = make_pill(list, pill_color);
  make_tappable(pill, account, s->label);

  lv_obj_t *icon_wrap = lv_obj_create(pill);
  lv_obj_remove_style_all(icon_wrap);
  lv_obj_set_size(icon_wrap, 16, 16);
  lv_obj_clear_flag(icon_wrap, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(icon_wrap, LV_OBJ_FLAG_CLICKABLE);

  switch (s->status)
  {
    case UI_SESSION_WORKING: add_spinner(icon_wrap); break;
    case UI_SESSION_WAITING: add_waiting_dot(icon_wrap); break;
    default:                 add_done_ring(icon_wrap); break; // DONE and IDLE share the static hollow ring
  }

  lv_obj_t *label = lv_label_create(pill);
  lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
  lv_label_set_text(label, s->label);
  lv_obj_set_style_text_color(label, lv_color_hex(COLOR_INK), 0);
  lv_obj_set_style_text_opa(label, 179, 0); // ~70% — same ink color as the status text, just muted
  lv_obj_set_style_text_font(label, &figtree_12, 0);
  lv_obj_set_flex_grow(label, 1);
  lv_obj_set_width(label, 1); // let flex-grow own the sizing, not the text

  lv_obj_t *status = lv_label_create(pill);
  lv_label_set_text(status, status_text);
  lv_obj_set_style_text_color(status, lv_color_hex(COLOR_INK), 0);
  lv_obj_set_style_text_font(status, &figtree_13_bold, 0);
  lv_obj_set_style_text_letter_space(status, 1, 0);
}

static void build_account_zone_bold(lv_obj_t *parent, const cached_account_t *acc, bool with_divider)
{
  lv_obj_t *zone = lv_obj_create(parent);
  lv_obj_remove_style_all(zone);
  lv_obj_set_height(zone, LV_PCT(100));
  lv_obj_set_flex_grow(zone, 1);
  lv_obj_set_width(zone, 1);
  lv_obj_set_flex_flow(zone, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_bg_color(zone, lv_color_hex(COLOR_ZONE_BG), 0);
  lv_obj_set_style_bg_opa(zone, LV_OPA_COVER, 0);
  lv_obj_clear_flag(zone, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(zone, LV_OBJ_FLAG_CLICKABLE);
  if (with_divider)
  {
    lv_obj_set_style_border_side(zone, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_width(zone, 2, 0);
    lv_obj_set_style_border_color(zone, lv_color_hex(COLOR_SCREEN_BG), 0);
    lv_obj_set_style_border_opa(zone, LV_OPA_COVER, 0);
  }

  lv_obj_t *header = lv_obj_create(zone);
  lv_obj_remove_style_all(header);
  lv_obj_set_width(header, LV_PCT(100));
  lv_obj_set_height(header, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_left(header, 16, 0);
  lv_obj_set_style_pad_right(header, 16, 0);
  lv_obj_set_style_pad_top(header, 10, 0);
  lv_obj_set_style_pad_bottom(header, 2, 0);
  lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(header, LV_OBJ_FLAG_CLICKABLE);

  lv_obj_t *name = lv_label_create(header);
  lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
  lv_label_set_text(name, acc->name);
  lv_obj_set_style_text_color(name, lv_color_hex(COLOR_ACCOUNT_NAME), 0);
  lv_obj_set_style_text_font(name, &caprasimo_13, 0);
  lv_obj_set_width(name, LV_PCT(100));

  lv_obj_t *list = lv_obj_create(zone);
  lv_obj_remove_style_all(list);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_left(list, 12, 0);
  lv_obj_set_style_pad_right(list, 12, 0);
  lv_obj_set_style_pad_top(list, 2, 0);
  lv_obj_set_style_pad_bottom(list, 10, 0);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(list, 6, 0);
  lv_obj_clear_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(list, LV_OBJ_FLAG_CLICKABLE);

  // acc->session_count is already clamped to MAX_SESSIONS_PER_ACCOUNT by
  // ui_show_accounts() when it populates s_cached_accounts — no need to
  // re-clamp here too.
  for (uint8_t i = 0; i < acc->session_count; i++)
  {
    build_session_pill_bold(list, acc->name, &acc->sessions[i]);
  }
}

// --- BLOCKS style ("sous-blocs"): colored block per session, no icon ---

static void build_session_block(lv_obj_t *row, const char *account, const cached_session_t *s)
{
  const char *status_text;
  uint32_t bg_color;
  status_text_and_color(s->status, &status_text, &bg_color);

  lv_obj_t *block = lv_obj_create(row);
  lv_obj_remove_style_all(block);
  make_tappable(block, account, s->label);
  lv_obj_set_flex_grow(block, 1);
  lv_obj_set_width(block, 1);
  lv_obj_set_height(block, LV_PCT(100));
  lv_obj_set_style_radius(block, 8, 0);
  lv_obj_set_style_bg_color(block, lv_color_hex(bg_color), 0);
  lv_obj_set_style_bg_opa(block, LV_OPA_COVER, 0);
  lv_obj_set_flex_flow(block, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(block, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(block, 4, 0);
  lv_obj_set_style_pad_ver(block, 6, 0);
  lv_obj_clear_flag(block, LV_OBJ_FLAG_SCROLLABLE);
  // (deliberately left clickable — make_tappable() above needs it)

  lv_obj_t *label = lv_label_create(block);
  lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
  lv_label_set_text(label, s->label);
  lv_obj_set_style_text_color(label, lv_color_hex(COLOR_INK), 0);
  lv_obj_set_style_text_opa(label, 191, 0); // ~75%
  lv_obj_set_style_text_font(label, &figtree_12, 0);
  lv_obj_set_width(label, LV_PCT(100));
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);

  lv_obj_t *status = lv_label_create(block);
  lv_label_set_text(status, status_text);
  lv_obj_set_style_text_color(status, lv_color_hex(COLOR_INK), 0);
  lv_obj_set_style_text_font(status, &figtree_13_bold, 0);
  lv_obj_set_style_text_letter_space(status, 1, 0);

  if (s->status == UI_SESSION_WAITING)
  {
    add_blink_target(block); // whole block fades, not just an icon — no icon in this style
  }
}

static void build_account_zone_blocks(lv_obj_t *parent, const cached_account_t *acc, bool with_divider)
{
  lv_obj_t *zone = lv_obj_create(parent);
  lv_obj_remove_style_all(zone);
  lv_obj_set_height(zone, LV_PCT(100));
  lv_obj_set_flex_grow(zone, 1);
  lv_obj_set_width(zone, 1);
  lv_obj_set_flex_flow(zone, LV_FLEX_FLOW_COLUMN);
  lv_obj_clear_flag(zone, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(zone, LV_OBJ_FLAG_CLICKABLE);
  if (with_divider)
  {
    // No visible line in the mockup (the divider color matches the dark
    // screen bg) — just extra spacing between the two account zones.
    lv_obj_set_style_pad_right(zone, 6, 0);
  }

  lv_obj_t *header = lv_obj_create(zone);
  lv_obj_remove_style_all(header);
  lv_obj_set_width(header, LV_PCT(100));
  lv_obj_set_height(header, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_left(header, 4, 0);
  lv_obj_set_style_pad_right(header, 4, 0);
  lv_obj_set_style_pad_top(header, 2, 0);
  lv_obj_set_style_pad_bottom(header, 4, 0);
  lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(header, LV_OBJ_FLAG_CLICKABLE);

  lv_obj_t *name = lv_label_create(header);
  lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
  lv_label_set_text(name, acc->name);
  lv_obj_set_style_text_color(name, lv_color_hex(COLOR_BLOCKS_NAME), 0);
  lv_obj_set_style_text_font(name, &caprasimo_13, 0);
  lv_obj_set_width(name, LV_PCT(100));

  lv_obj_t *row = lv_obj_create(zone);
  lv_obj_remove_style_all(row);
  lv_obj_set_width(row, LV_PCT(100));
  lv_obj_set_flex_grow(row, 1);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, 4, 0);
  lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);

  // acc->session_count is already clamped to MAX_SESSIONS_PER_ACCOUNT by
  // ui_show_accounts() when it populates s_cached_accounts — no need to
  // re-clamp here too.
  for (uint8_t i = 0; i < acc->session_count; i++)
  {
    build_session_block(row, acc->name, &acc->sessions[i]);
  }
}

static void rebuild_active_screen(void)
{
  lv_obj_clean(s_active_cont);
  s_blink_target_count = 0;
  s_tap_ctx_count = 0;

  if (s_style == UI_STYLE_BOLD)
  {
    lv_obj_set_style_pad_all(s_active_cont, 0, 0);
    lv_obj_set_style_pad_column(s_active_cont, 0, 0);
  }
  else
  {
    lv_obj_set_style_pad_all(s_active_cont, 6, 0);
    lv_obj_set_style_pad_column(s_active_cont, 6, 0);
  }

  for (uint8_t i = 0; i < s_cached_account_count; i++)
  {
    bool with_divider = (i == 0 && s_cached_account_count == 2);
    if (s_style == UI_STYLE_BOLD)
    {
      build_account_zone_bold(s_active_cont, &s_cached_accounts[i], with_divider);
    }
    else
    {
      build_account_zone_blocks(s_active_cont, &s_cached_accounts[i], with_divider);
    }
  }
  s_blink_on = true;

  lv_obj_add_flag(s_idle_cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(s_active_cont, LV_OBJ_FLAG_HIDDEN);
}

void ui_init(void)
{
  lv_obj_t *scr = lv_scr_act();
  lv_obj_remove_style_all(scr);
  lv_obj_set_style_bg_color(scr, lv_color_hex(COLOR_SCREEN_BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  // --- idle layer ---
  s_idle_cont = lv_obj_create(scr);
  lv_obj_remove_style_all(s_idle_cont);
  lv_obj_set_size(s_idle_cont, LV_PCT(100), LV_PCT(100));
  lv_obj_set_flex_flow(s_idle_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(s_idle_cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_clear_flag(s_idle_cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(s_idle_cont, LV_OBJ_FLAG_CLICKABLE);

  s_time_label = lv_label_create(s_idle_cont);
  lv_label_set_text(s_time_label, "--:--");
  lv_obj_set_style_text_color(s_time_label, lv_color_hex(COLOR_TEXT_CREAM), 0);
  lv_obj_set_style_text_font(s_time_label, &caprasimo_56, 0);

  s_caption_label = lv_label_create(s_idle_cont);
  lv_label_set_text(s_caption_label, "AUCUNE CONVERSATION EN COURS");
  lv_obj_set_style_text_color(s_caption_label, lv_color_hex(COLOR_TEXT_MUTED), 0);
  lv_obj_set_style_text_font(s_caption_label, &figtree_11, 0);
  lv_obj_set_style_text_letter_space(s_caption_label, 2, 0);
  lv_obj_set_style_pad_top(s_caption_label, 6, 0);

  // --- active layer ---
  s_active_cont = lv_obj_create(scr);
  lv_obj_remove_style_all(s_active_cont);
  lv_obj_set_size(s_active_cont, LV_PCT(100), LV_PCT(100));
  lv_obj_set_flex_flow(s_active_cont, LV_FLEX_FLOW_ROW);
  lv_obj_clear_flag(s_active_cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(s_active_cont, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(s_active_cont, LV_OBJ_FLAG_HIDDEN);

  s_blink_timer = lv_timer_create(blink_timer_cb, 400, NULL);

  ui_show_idle();
}

void ui_show_idle(void)
{
  s_active_shown = false;
  lv_obj_clear_flag(s_idle_cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(s_active_cont, LV_OBJ_FLAG_HIDDEN);
}

void ui_show_accounts(const ui_account_t *accounts, uint8_t account_count)
{
  if (account_count > MAX_ACCOUNTS) account_count = MAX_ACCOUNTS;

  s_cached_account_count = account_count;
  for (uint8_t i = 0; i < account_count; i++)
  {
    snprintf(s_cached_accounts[i].name, MAX_NAME_LEN, "%s", accounts[i].name);
    uint8_t count = accounts[i].session_count;
    if (count > MAX_SESSIONS_PER_ACCOUNT) count = MAX_SESSIONS_PER_ACCOUNT;
    s_cached_accounts[i].session_count = count;
    for (uint8_t j = 0; j < count; j++)
    {
      snprintf(s_cached_accounts[i].sessions[j].label, MAX_LABEL_LEN, "%s", accounts[i].sessions[j].label);
      s_cached_accounts[i].sessions[j].status = accounts[i].sessions[j].status;
    }
  }

  s_active_shown = true;
  rebuild_active_screen();
}

void ui_toggle_style(void)
{
  s_style = (s_style == UI_STYLE_BOLD) ? UI_STYLE_BLOCKS : UI_STYLE_BOLD;
  if (s_active_shown)
  {
    rebuild_active_screen();
  }
}

void ui_set_time(uint8_t hour, uint8_t minute)
{
  char buf[6];
  snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)hour, (unsigned)minute);
  lv_label_set_text(s_time_label, buf);
}

// --- demo data, mirrors the mockup's Component.renderVals() exactly ---

static const ui_session_t s_demo_one_sessions[] = {
  { "Session 1", UI_SESSION_WORKING },
  { "Session 2", UI_SESSION_WAITING },
};
static const ui_account_t s_demo_one[] = {
  { "compte-perso", s_demo_one_sessions, 2 },
};

static const ui_session_t s_demo_two_perso_sessions[] = {
  { "Session 1", UI_SESSION_WORKING },
  { "Session 2", UI_SESSION_DONE },
  { "Session 3", UI_SESSION_WORKING },
};
static const ui_session_t s_demo_two_travail_sessions[] = {
  { "Session 1", UI_SESSION_WAITING },
  { "Session 2", UI_SESSION_IDLE },
};
static const ui_account_t s_demo_two[] = {
  { "compte-perso", s_demo_two_perso_sessions, 3 },
  { "compte-travail", s_demo_two_travail_sessions, 2 },
};

typedef enum { DEMO_IDLE, DEMO_ONE, DEMO_TWO } demo_scene_t;
static demo_scene_t s_demo_scene = DEMO_IDLE; // ui_init() already shows idle; next press -> ONE

void ui_cycle_demo_scene(void)
{
  s_demo_scene = (demo_scene_t)((s_demo_scene + 1) % 3);
  switch (s_demo_scene)
  {
    case DEMO_IDLE:
      ui_show_idle();
      break;
    case DEMO_ONE:
      ui_show_accounts(s_demo_one, 1);
      break;
    case DEMO_TWO:
      ui_show_accounts(s_demo_two, 2);
      break;
  }
}
