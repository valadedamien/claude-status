// "Claude Status" BLE GATT service.
//
// Protocol: the paired companion app (Python, acting as BLE central) writes
// one small JSON event per Claude Code hook firing, to the session_event
// characteristic:
//
//   {"account":"compte-perso","session":"Session 1","status":"working"}
//
// status is one of "working" | "waiting" | "done" | "idle" | "ended"
// ("ended" removes that session). The firmware keeps its own table of sessions
// (grouped by account, first two distinct accounts win) and re-renders the
// screen after every change — this stays a small, single-write payload no
// matter how many sessions exist, so there's no BLE MTU/fragmentation
// concern to design around.
//
// The link requires bonding + encryption (Just Works — no PIN on either
// side) before writes are accepted; see NIMBLE_PROPERTY::WRITE_ENC below.
// If the app disconnects (or a session isn't refreshed for a while — the
// app crashed without sending "ended"), the table is cleared and the
// screen falls back to idle.
//
// The other direction: tapping a session pill/block on the touchscreen
// (ui.c) notifies the session_tap characteristic with
// {"account":"compte-perso","session":"Session 1"} — the app's job is to
// bring the terminal/editor that owns that session to the front.
#include "ble_service.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <ArduinoJson.h>
#include <string.h>
#include <stdio.h>

#include "ui.h"
#include "lvgl_port.h"
#include "rtc_bsp.h"

#define SERVICE_UUID       "b37ea3bd-9787-472b-b645-f88b0c49c226"
#define SESSION_EVENT_UUID "561bd160-e6eb-48b2-b218-0abe70e817be"
#define TIME_SYNC_UUID     "ec6d9b00-f9ba-4e40-a792-1e7c1923dfd1"
#define SESSION_TAP_UUID   "718735ee-df82-4656-be34-61a4785b7a20"

#define SESSION_FIELD_LEN 32
#define SESSION_TABLE_SIZE (UI_MAX_ACCOUNTS * UI_MAX_SESSIONS_PER_ACCOUNT)
#define STALE_TIMEOUT_MS (15UL * 60UL * 1000UL) // 15 min without an update -> drop it
#define SWEEP_INTERVAL_MS 5000UL

typedef struct {
  bool used;
  char account[SESSION_FIELD_LEN];
  char label[SESSION_FIELD_LEN];
  ui_session_status_t status;
  uint32_t last_seen_ms;
} session_entry_t;

static session_entry_t s_sessions[SESSION_TABLE_SIZE];
static NimBLEServer *s_server = NULL;
static NimBLECharacteristic *s_sessionTapChar = NULL;

// Called from ui.c when the user taps a session's pill/block on the
// touchscreen — notifies the paired app so it can bring the owning
// terminal/editor to the front. No-ops if nothing's connected/subscribed
// yet (NimBLE's notify() itself is a no-op with no subscriber).
void ble_service_notify_tap(const char *account, const char *label)
{
  if (s_sessionTapChar == NULL) return;
  JsonDocument doc;
  doc["account"] = account;
  doc["session"] = label;
  char buf[96];
  size_t len = serializeJson(doc, buf, sizeof(buf));
  s_sessionTapChar->setValue((uint8_t *)buf, len);
  s_sessionTapChar->notify();
}

static int find_entry(const char *account, const char *label)
{
  for (int i = 0; i < SESSION_TABLE_SIZE; i++)
  {
    if (s_sessions[i].used && strcmp(s_sessions[i].account, account) == 0 && strcmp(s_sessions[i].label, label) == 0)
    {
      return i;
    }
  }
  return -1;
}

static int find_free_entry(void)
{
  for (int i = 0; i < SESSION_TABLE_SIZE; i++)
  {
    if (!s_sessions[i].used) return i;
  }
  return -1;
}

// Counts entries already claimed by this account, to enforce
// UI_MAX_SESSIONS_PER_ACCOUNT at *allocation* time — otherwise one account
// sending 4+ distinct session labels could occupy more than its share of
// the shared SESSION_TABLE_SIZE slots (apply_sessions_locked() already
// caps what actually renders per account, but that's too late to stop a
// single account from starving the other one out of table slots).
static int count_entries_for_account(const char *account)
{
  int n = 0;
  for (int i = 0; i < SESSION_TABLE_SIZE; i++)
  {
    if (s_sessions[i].used && strcmp(s_sessions[i].account, account) == 0) n++;
  }
  return n;
}

static void clear_all_sessions(void)
{
  memset(s_sessions, 0, sizeof(s_sessions));
}

// Rebuilds and pushes the screen from the current session table. Must be
// called with the LVGL port lock held.
static void apply_sessions_locked(void)
{
  ui_account_t accounts[UI_MAX_ACCOUNTS];
  ui_session_t sessions[UI_MAX_ACCOUNTS][UI_MAX_SESSIONS_PER_ACCOUNT];
  uint8_t session_counts[UI_MAX_ACCOUNTS] = {0};
  uint8_t account_count = 0;

  for (int i = 0; i < SESSION_TABLE_SIZE; i++)
  {
    if (!s_sessions[i].used) continue;

    int acc_idx = -1;
    for (uint8_t a = 0; a < account_count; a++)
    {
      if (strcmp(accounts[a].name, s_sessions[i].account) == 0) { acc_idx = (int)a; break; }
    }
    if (acc_idx < 0)
    {
      if (account_count >= UI_MAX_ACCOUNTS) continue; // more than 2 distinct accounts: drop the rest
      acc_idx = account_count++;
      accounts[acc_idx].name = s_sessions[i].account;
    }
    if (session_counts[acc_idx] >= UI_MAX_SESSIONS_PER_ACCOUNT) continue;
    ui_session_t *s = &sessions[acc_idx][session_counts[acc_idx]++];
    s->label = s_sessions[i].label;
    s->status = s_sessions[i].status;
  }

  for (uint8_t a = 0; a < account_count; a++)
  {
    accounts[a].sessions = sessions[a];
    accounts[a].session_count = session_counts[a];
  }

  if (account_count == 0)
  {
    ui_show_idle();
  }
  else
  {
    ui_show_accounts(accounts, account_count);
  }
}

static bool parse_status(const char *s, ui_session_status_t *out)
{
  if (strcmp(s, "working") == 0) { *out = UI_SESSION_WORKING; return true; }
  if (strcmp(s, "waiting") == 0) { *out = UI_SESSION_WAITING; return true; }
  if (strcmp(s, "done") == 0)    { *out = UI_SESSION_DONE; return true; }
  if (strcmp(s, "idle") == 0)    { *out = UI_SESSION_IDLE; return true; }
  return false;
}

class SessionEventCallbacks : public NimBLECharacteristicCallbacks
{
  void onWrite(NimBLECharacteristic *pCharacteristic, NimBLEConnInfo &connInfo) override
  {
    (void)connInfo;
    NimBLEAttValue value = pCharacteristic->getValue();

    JsonDocument doc;
    if (deserializeJson(doc, value.c_str(), value.length()))
    {
      return; // malformed JSON — ignore
    }

    const char *account = doc["account"] | "";
    const char *label = doc["session"] | "";
    const char *status_str = doc["status"] | "";
    if (account[0] == '\0' || label[0] == '\0' || status_str[0] == '\0') return;

    if (strcmp(status_str, "ended") == 0)
    {
      int idx = find_entry(account, label);
      if (idx < 0) return;
      s_sessions[idx].used = false;
      if (lvgl_port_lock(LVGL_LOCK_TIMEOUT_MS)) { apply_sessions_locked(); lvgl_port_unlock(); }
      else Serial.printf("BLE: couldn't acquire LVGL lock, screen may be briefly stale\n");
      return;
    }

    ui_session_status_t status;
    if (!parse_status(status_str, &status)) return;

    int idx = find_entry(account, label);
    if (idx < 0)
    {
      // New session for this account, not just an update to an existing
      // one — enforce the per-account cap before claiming a shared slot.
      if (count_entries_for_account(account) >= UI_MAX_SESSIONS_PER_ACCOUNT) return;
      idx = find_free_entry();
    }
    if (idx < 0) return; // table full — silently drop, existing sessions keep working

    snprintf(s_sessions[idx].account, SESSION_FIELD_LEN, "%s", account);
    snprintf(s_sessions[idx].label, SESSION_FIELD_LEN, "%s", label);
    s_sessions[idx].status = status;
    s_sessions[idx].last_seen_ms = millis();
    s_sessions[idx].used = true;

    if (lvgl_port_lock(LVGL_LOCK_TIMEOUT_MS)) { apply_sessions_locked(); lvgl_port_unlock(); }
    else Serial.printf("BLE: couldn't acquire LVGL lock, screen may be briefly stale\n");
  }
} sessionEventCallbacks;

class TimeSyncCallbacks : public NimBLECharacteristicCallbacks
{
  void onWrite(NimBLECharacteristic *pCharacteristic, NimBLEConnInfo &connInfo) override
  {
    (void)connInfo;
    NimBLEAttValue value = pCharacteristic->getValue();

    JsonDocument doc;
    if (deserializeJson(doc, value.c_str(), value.length())) return;

    int hour = doc["hour"] | -1;
    int minute = doc["minute"] | -1;
    int second = doc["second"] | 0;
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return;

    rtc_bsp_set_time((uint8_t)hour, (uint8_t)minute, (uint8_t)second);
    if (lvgl_port_lock(LVGL_LOCK_TIMEOUT_MS)) { ui_set_time((uint8_t)hour, (uint8_t)minute); lvgl_port_unlock(); }
  }
} timeSyncCallbacks;

class StatusServerCallbacks : public NimBLEServerCallbacks
{
  void onConnect(NimBLEServer *pServer, NimBLEConnInfo &connInfo) override
  {
    (void)pServer;
    Serial.printf("BLE: client connected: %s\n", connInfo.getAddress().toString().c_str());
  }

  void onDisconnect(NimBLEServer *pServer, NimBLEConnInfo &connInfo, int reason) override
  {
    (void)pServer;
    (void)connInfo;
    Serial.printf("BLE: client disconnected (reason %d) — back to idle\n", reason);
    clear_all_sessions();
    if (lvgl_port_lock(LVGL_LOCK_TIMEOUT_MS)) { ui_show_idle(); lvgl_port_unlock(); }
    NimBLEDevice::startAdvertising();
  }

  void onAuthenticationComplete(NimBLEConnInfo &connInfo) override
  {
    if (!connInfo.isEncrypted())
    {
      Serial.printf("BLE: pairing failed — disconnecting\n");
      NimBLEDevice::getServer()->disconnect(connInfo.getConnHandle());
      return;
    }
    Serial.printf("BLE: paired & encrypted with %s\n", connInfo.getAddress().toString().c_str());
  }
} statusServerCallbacks;

void ble_service_init(void)
{
  clear_all_sessions();

  uint64_t chipid = ESP.getEfuseMac();
  char device_name[32];
  snprintf(device_name, sizeof(device_name), "ClaudeStatus-%04X", (unsigned)(chipid & 0xFFFF));

  NimBLEDevice::init(device_name);
  NimBLEDevice::setMTU(247); // preferred; actual is negotiated with the central

  // Bonded + encrypted link, "Just Works" pairing (no PIN/passkey prompt on
  // either side — the IO-capability default is BLE_HS_IO_NO_INPUT_OUTPUT).
  NimBLEDevice::setSecurityAuth(/*bonding=*/true, /*mitm=*/false, /*secure connections=*/true);

  s_server = NimBLEDevice::createServer();
  s_server->setCallbacks(&statusServerCallbacks);

  NimBLEService *service = s_server->createService(SERVICE_UUID);
  NimBLECharacteristic *sessionEventChar = service->createCharacteristic(
      SESSION_EVENT_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC);
  sessionEventChar->setCallbacks(&sessionEventCallbacks);

  NimBLECharacteristic *timeSyncChar = service->createCharacteristic(
      TIME_SYNC_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC);
  timeSyncChar->setCallbacks(&timeSyncCallbacks);

  s_sessionTapChar = service->createCharacteristic(
      SESSION_TAP_UUID,
      NIMBLE_PROPERTY::NOTIFY);

  service->start();

  NimBLEAdvertising *advertising = NimBLEDevice::getAdvertising();
  advertising->setName(device_name);
  advertising->addServiceUUID(service->getUUID());
  advertising->enableScanResponse(true);
  advertising->start();

  Serial.printf("BLE: advertising as \"%s\"\n", device_name);
}

void ble_service_tick(void)
{
  static uint32_t s_last_sweep_ms = 0;
  uint32_t now = millis();
  if (now - s_last_sweep_ms < SWEEP_INTERVAL_MS) return;
  s_last_sweep_ms = now;

  bool changed = false;
  for (int i = 0; i < SESSION_TABLE_SIZE; i++)
  {
    if (s_sessions[i].used && (now - s_sessions[i].last_seen_ms > STALE_TIMEOUT_MS))
    {
      s_sessions[i].used = false;
      changed = true;
    }
  }
  if (changed && lvgl_port_lock(LVGL_LOCK_TIMEOUT_MS))
  {
    apply_sessions_locked();
    lvgl_port_unlock();
  }
}
