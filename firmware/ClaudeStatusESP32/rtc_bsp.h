#ifndef RTC_BSP_H
#define RTC_BSP_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Must be called after i2c_master_Init(). If the onboard PCF85063 lost its
// time reference (no battery, or first power-up), seeds it with the
// firmware's build time so the idle clock is meaningful without needing
// Wi-Fi/BLE/NTP.
void rtc_bsp_init(void);

// Reads the current time from the PCF85063. Returns false (and leaves
// hour/minute untouched) if the read failed.
bool rtc_bsp_get_time(uint8_t *hour, uint8_t *minute);

// Writes hour/minute/second directly to the PCF85063 (24h). Used for time
// sync pushed over BLE by the companion app, whose clock (NTP-synced) is a
// more reliable source of truth than this board's free-running RTC.
void rtc_bsp_set_time(uint8_t hour, uint8_t minute, uint8_t second);

#ifdef __cplusplus
}
#endif

#endif
