#include "rtc_bsp.h"
#include "i2c_bsp.h"

// PCF85063 register map (NXP real-time clock/calendar).
#define PCF85063_REG_CTRL1   0x00
#define PCF85063_REG_SECONDS 0x04
#define PCF85063_REG_MINUTES 0x05
#define PCF85063_REG_HOURS   0x06

#define PCF85063_SECONDS_OS_BIT 0x80 // set = clock integrity/time is not guaranteed

static inline uint8_t bcd2dec(uint8_t bcd) { return (uint8_t)((bcd >> 4) * 10 + (bcd & 0x0F)); }
static inline uint8_t dec2bcd(uint8_t dec) { return (uint8_t)(((dec / 10) << 4) | (dec % 10)); }

void rtc_bsp_init(void)
{
  uint8_t clock[3] = {0};
  if (i2c_read_buff(rtc_dev_handle, PCF85063_REG_SECONDS, clock, 3) != 0)
  {
    return;
  }

  if ((clock[0] & PCF85063_SECONDS_OS_BIT) == 0)
  {
    return; // clock already has a valid time reference (e.g. battery-backed)
  }

  // Seed from the firmware's build time ("HH:MM:SS") — a rough placeholder
  // until the companion app pushes a real time sync over BLE (see
  // rtc_bsp_set_time), which also clears this OS flag itself.
  uint8_t hour = (uint8_t)((__TIME__[0] - '0') * 10 + (__TIME__[1] - '0'));
  uint8_t minute = (uint8_t)((__TIME__[3] - '0') * 10 + (__TIME__[4] - '0'));
  uint8_t second = (uint8_t)((__TIME__[6] - '0') * 10 + (__TIME__[7] - '0'));
  rtc_bsp_set_time(hour, minute, second);
}

void rtc_bsp_set_time(uint8_t hour, uint8_t minute, uint8_t second)
{
  uint8_t ctrl1 = 0x00; // 24h mode, oscillator running
  i2c_write_buff(rtc_dev_handle, PCF85063_REG_CTRL1, &ctrl1, 1);

  uint8_t time_bcd[3] = { dec2bcd(second), dec2bcd(minute), dec2bcd(hour) };
  i2c_write_buff(rtc_dev_handle, PCF85063_REG_SECONDS, time_bcd, 3); // also clears the OS flag
}

bool rtc_bsp_get_time(uint8_t *hour, uint8_t *minute)
{
  uint8_t clock[3] = {0};
  if (i2c_read_buff(rtc_dev_handle, PCF85063_REG_SECONDS, clock, 3) != 0)
  {
    return false;
  }
  *minute = bcd2dec(clock[1] & 0x7F);
  *hour = bcd2dec(clock[2] & 0x3F);
  return true;
}
