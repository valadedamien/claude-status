#ifndef BLE_SERVICE_H
#define BLE_SERVICE_H

#ifdef __cplusplus
extern "C" {
#endif

// Starts advertising the "Claude Status" GATT service and wires incoming
// session events straight into ui.c. Call once from setup(), after
// lvgl_port_init().
void ble_service_init(void);

// Sweeps stale sessions (no update received in a while — e.g. the paired
// app crashed without sending "ended"). Call periodically from loop().
void ble_service_tick(void);

#ifdef __cplusplus
}
#endif

#endif
