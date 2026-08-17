#ifndef UI_H
#define UI_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Layout limits, shared with callers that build ui_account_t/ui_session_t
// arrays (e.g. the BLE service's session table).
#define UI_MAX_ACCOUNTS 2
#define UI_MAX_SESSIONS_PER_ACCOUNT 3

typedef enum {
  UI_SESSION_WORKING, // spinning ring — Claude is running a tool
  UI_SESSION_WAITING,  // blinking dot — needs a response / permission
  UI_SESSION_DONE,      // static ring — this turn just finished
  UI_SESSION_IDLE,       // static ring, neutral grey — session has been sitting idle a while
} ui_session_status_t;

typedef struct {
  const char *label;
  ui_session_status_t status;
} ui_session_t;

typedef struct {
  const char *name;
  const ui_session_t *sessions;
  uint8_t session_count;
} ui_account_t;

// Two visual styles for the active screen, both from the design mockup:
// BOLD ("style voyant") is solid-color session pills with an icon
// (spinner/dot/ring). BLOCKS ("style sous-blocs") is borderless colored
// blocks side by side, status communicated by block color + text only.
typedef enum {
  UI_STYLE_BOLD,
  UI_STYLE_BLOCKS,
} ui_style_t;

// Builds the two screens (idle / active) once. Must be called from within
// an LVGL-locked context (see lvgl_port_lock/unlock).
void ui_init(void);

// Idle screen: big clock + "no conversation" caption.
void ui_show_idle(void);

// Active screen: 1 or 2 account columns (clamped) with their sessions.
void ui_show_accounts(const ui_account_t *accounts, uint8_t account_count);

// Flips BOLD <-> BLOCKS and, if the active (non-idle) screen is currently
// shown, immediately re-renders it in the new style from the last data
// passed to ui_show_accounts. Wired to a short BOOT button press.
void ui_toggle_style(void);

// Feeds the idle clock. hour is 0-23.
void ui_set_time(uint8_t hour, uint8_t minute);

// Bench/demo helper: cycles idle -> 1 compte -> 2 comptes -> idle ...
// using the same canned data as the design mockup. Wired to the BOOT
// button so the three states can be checked without any data source.
void ui_cycle_demo_scene(void);

#ifdef __cplusplus
}
#endif

#endif
