#ifndef LVGL_PORT_H
#define LVGL_PORT_H

#ifdef __cplusplus
extern "C" {
#endif

// LVGL's flush is a full-screen redraw (the AXS15231B panel driver
// requires full_refresh=1), and while a "working" spinner is animating the
// LVGL task re-acquires its mutex very frequently for that redraw — a
// short timeout isn't always enough for another task to win the race.
// 300ms comfortably covers a worst-case redraw cycle; a status update is
// not latency-sensitive enough for this to matter in practice.
#define LVGL_LOCK_TIMEOUT_MS 300

void lvgl_port_init(void);
bool lvgl_port_lock(int timeout_ms);
void lvgl_port_unlock(void);

#ifdef __cplusplus
}
#endif

#endif
