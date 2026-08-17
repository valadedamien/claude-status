// Claude Status — ESP32-S3-Touch-LCD-3.49 (Waveshare)
//
// Renders the "Suivi Claude" status screen from the design mockup
// (Claude Status ESP32.dc.html) on real hardware: an idle clock screen,
// and an active screen showing 1-2 Claude accounts with their sessions'
// status (working / waiting for a reply / done / idle).
//
// Live data arrives over BLE (see ble_service.cpp) from a paired app that
// forwards Claude Code hook events. The BOOT button doubles as a UI
// control: a short press toggles the active screen's visual style (bold
// pills vs. sous-blocs), a long press cycles the same demo data as the
// design mockup, for bench testing without the app.
#include "user_config.h"
#include "lvgl_port.h"
#include "i2c_bsp.h"
#include "rtc_bsp.h"
#include "ui.h"
#include "ble_service.h"
#include "src/lcd_bl_bsp/lcd_bl_pwm_bsp.h"

#define BTN_DEBOUNCE_MS 200
#define BTN_LONG_PRESS_MS 600
#define CLOCK_REFRESH_MS 30000

static uint32_t s_last_clock_ms = 0;
static bool s_btn_prev_pressed = false;
static uint32_t s_btn_last_change_ms = 0;
static uint32_t s_btn_press_start_ms = 0;

static void refresh_clock()
{
  uint8_t hour, minute;
  if (rtc_bsp_get_time(&hour, &minute))
  {
    if (lvgl_port_lock(LVGL_LOCK_TIMEOUT_MS))
    {
      ui_set_time(hour, minute);
      lvgl_port_unlock();
    }
  }
}

void setup()
{
  Serial.begin(115200);
  pinMode(USER_BOOT_BTN_NUM, INPUT_PULLUP);

  i2c_master_Init();
  rtc_bsp_init();
  lvgl_port_init(); // also builds the UI (ui_init) and shows the idle screen
  lcd_bl_pwm_bsp_init(LCD_PWM_MODE_255);
  ble_service_init();

  refresh_clock();
  s_last_clock_ms = millis();
}

void loop()
{
  uint32_t now = millis();

  ble_service_tick();

  if (now - s_last_clock_ms >= CLOCK_REFRESH_MS)
  {
    refresh_clock();
    s_last_clock_ms = now;
  }

  bool raw_pressed = (digitalRead(USER_BOOT_BTN_NUM) == LOW);
  if (raw_pressed != s_btn_prev_pressed && (now - s_btn_last_change_ms) > BTN_DEBOUNCE_MS)
  {
    s_btn_last_change_ms = now;
    s_btn_prev_pressed = raw_pressed;
    if (raw_pressed) // press edge
    {
      s_btn_press_start_ms = now;
    }
    else // release edge — act now that we know how long it was held
    {
      bool long_press = (now - s_btn_press_start_ms) >= BTN_LONG_PRESS_MS;
      if (lvgl_port_lock(LVGL_LOCK_TIMEOUT_MS))
      {
        if (long_press) ui_cycle_demo_scene();
        else ui_toggle_style();
        lvgl_port_unlock();
      }
    }
  }

  delay(10);
}
