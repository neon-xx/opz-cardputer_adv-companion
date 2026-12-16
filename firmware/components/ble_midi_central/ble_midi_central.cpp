// SPDX-License-Identifier: MIT
// BLE MIDI central for the OP-Z on NimBLE. All NimBLE callbacks run on the host task and never block.
#include "ble_midi_central.h"

#include <atomic>
#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_npl.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "opz/ble_midi.h"

extern "C" void ble_store_config_init(void);

#if !CONFIG_BT_NIMBLE_GATT_SERVER
#error "OP-Z initiates ATT MTU requests. Enable BT_NIMBLE_ROLE_PERIPHERAL and BT_NIMBLE_GATT_SERVER in the active sdkconfig."
#endif

namespace blemidi {
namespace {

const char* TAG = "blemidi";

// 03B80E5A-EDE8-4B33-A751-6CE34EC4C700 and 7772E5DB-3868-4112-A1A9-F2669D106BF3, little-endian.
const ble_uuid128_t kSvcUuid = BLE_UUID128_INIT(0x00, 0xC7, 0xC4, 0x4E, 0xE3, 0x6C, 0x51, 0xA7, 0x33, 0x4B, 0xE8,
                                                0xED, 0x5A, 0x0E, 0xB8, 0x03);
const ble_uuid128_t kChrUuid = BLE_UUID128_INIT(0xF3, 0x6B, 0x10, 0x9D, 0x66, 0xF2, 0xA9, 0xA1, 0x12, 0x41, 0x68,
                                                0x38, 0xDB, 0xE5, 0x72, 0x77);
const ble_uuid16_t kCccdUuid = BLE_UUID16_INIT(0x2902);

constexpr uint16_t kNoConn = 0xFFFF;
constexpr uint16_t kMtuWanted = 247;
constexpr int32_t kBackoffMinMs = 250, kBackoffMaxMs = 5000;
constexpr int32_t kWatchdogMs = 20000;     // connected but not subscribed by then => drop and retry
constexpr int32_t kBondedGraceMs = 3000;   // wait this long for the bonded peer before accepting a stranger
constexpr size_t kMaxRx = kMtuWanted - 3;

struct Counters {
  std::atomic<uint32_t> packetsIn{0}, bytesIn{0}, packetsOut{0}, writeErrors{0};
  std::atomic<uint32_t> connects{0}, disconnects{0}, scans{0};
  std::atomic<int> lastDisconnectReason{0};
};

struct Ctx {
  Config cfg;
  Counters stats;
  uint16_t conn = kNoConn;  // host task only
  std::atomic<uint16_t> mtu{23};
  // Publish the connection and MIDI characteristic handle together, after CCCD subscription.
  std::atomic<uint32_t> endpoint{0};
  std::atomic<bool> started{false};
  uint8_t ownAddrType = 0;
  // host-task-only connection state
  bool connecting = false;  // a connect attempt or connection is in flight
  bool mtuDone = false, secWait = false, discStarted = false;
  uint16_t svcStart = 0, svcEnd = 0, valHandle = 0, chrEnd = 0, cccdHandle = 0;
  uint32_t scanStartMs = 0;
  int32_t backoffMs = kBackoffMinMs;
  ble_npl_callout rescan, watchdog;
} g;

uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

void setLink(opz::LinkState s) {
  if (g.cfg.onLink) g.cfg.onLink(g.cfg.ctx, s);
}

void startScan();
int gapEvent(struct ble_gap_event* ev, void* arg);

void scheduleRescan() {
  ble_npl_callout_reset(&g.rescan, ble_npl_time_ms_to_ticks32(g.backoffMs));
  g.backoffMs = g.backoffMs * 2 > kBackoffMaxMs ? kBackoffMaxMs : g.backoffMs * 2;
}

void onRescan(ble_npl_event*) { startScan(); }

void onWatchdog(ble_npl_event*) {
  uint16_t h = g.conn;
  if (h != kNoConn && !g.endpoint.load()) {
    ESP_LOGW(TAG, "link setup timed out, dropping connection");
    ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
  }
}

// Read the bond list once per advertisement. No address asks whether any bond exists.
bool hasPeer(const ble_addr_t* addr = nullptr, bool* any = nullptr) {
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int n = 0;
  if (ble_store_util_bonded_peers(peers, &n, MYNEWT_VAL(BLE_STORE_MAX_BONDS)) != 0) return false;
  if (any) *any = n > 0;
  if (!addr) return n > 0;
  for (int i = 0; i < n; ++i)
    if (peers[i].type == addr->type && memcmp(peers[i].val, addr->val, 6) == 0) return true;
  return false;
}

bool advMatches(const ble_hs_adv_fields& f, bool bonded) {
  const size_t pl = g.cfg.namePrefix ? strlen(g.cfg.namePrefix) : 0;
  if (pl > 0) {
    // BLE-MIDI on its own identifies many other instruments.
    return bonded || (f.name && f.name_len >= pl && memcmp(f.name, g.cfg.namePrefix, pl) == 0);
  }
  for (int i = 0; i < f.num_uuids128; ++i)
    if (ble_uuid_cmp(&f.uuids128[i].u, &kSvcUuid.u) == 0) return true;
  return bonded;
}

void startScan() {
  if (g.connecting) return;
  ble_gap_disc_params p = {};
  p.itvl = 96;    // 60 ms
  p.window = 48;  // 30 ms
  p.passive = 0;  // active: the name may live in the scan response
  p.filter_duplicates = 0;
  g.scanStartMs = nowMs();
  int rc = ble_gap_disc(g.ownAddrType, BLE_HS_FOREVER, &p, gapEvent, nullptr);
  if (rc != 0 && rc != BLE_HS_EALREADY) {
    ESP_LOGW(TAG, "scan start failed rc=%d", rc);
    scheduleRescan();
    return;
  }
  g.stats.scans++;
  ESP_LOGI(TAG, "scanning");
  setLink(opz::LinkState::Searching);
}

void connectTo(const ble_addr_t& addr) {
  ble_gap_disc_cancel();
  ble_gap_conn_params cp = {};
  cp.scan_itvl = 96;
  cp.scan_window = 48;
  cp.itvl_min = 6;   // 7.5 ms
  cp.itvl_max = 12;  // 15 ms
  cp.latency = 0;
  cp.supervision_timeout = 200;  // 2 s
  int rc = ble_gap_connect(g.ownAddrType, &addr, 10000, &cp, gapEvent, nullptr);
  if (rc != 0) {
    ESP_LOGW(TAG, "connect failed rc=%d", rc);
    scheduleRescan();
    return;
  }
  g.connecting = true;
  setLink(opz::LinkState::Connecting);
}

void dropConn(uint16_t h) { ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM); }

bool needsSecurity(const ble_gatt_error* e) {
  if (e == nullptr) return false;
  const uint16_t s = e->status;
  return s == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHEN) || s == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_ENC) ||
         s == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHOR) ||
         s == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_KEY_SZ);
}

// A GATT step failed. If the peer wants encryption, pair/encrypt then retry discovery from ENC_CHANGE.
void stepFailed(uint16_t h, const ble_gatt_error* e, const char* what) {
  ESP_LOGW(TAG, "%s failed status=%d", what, e ? e->status : -1);
  ble_gap_conn_desc d;
  if (needsSecurity(e) && ble_gap_conn_find(h, &d) == 0 && !d.sec_state.encrypted && !g.secWait) {
    g.secWait = true;
    g.discStarted = false;
    int rc = ble_gap_security_initiate(h);
    if (rc == 0) return;
    ESP_LOGW(TAG, "security initiate rc=%d", rc);
  }
  dropConn(h);
}

int onCccdWrite(uint16_t h, const ble_gatt_error* e, ble_gatt_attr*, void*) {
  if (e->status != 0) {
    stepFailed(h, e, "subscribe");
    return 0;
  }
  ble_npl_callout_stop(&g.watchdog);
  g.backoffMs = kBackoffMinMs;
  g.endpoint.store((static_cast<uint32_t>(h) << 16) | g.valHandle);
  g.stats.connects++;
  ESP_LOGI(TAG, "linked, mtu=%u", g.mtu.load());
  ble_gap_conn_desc d;
  if (ble_gap_conn_find(h, &d) == 0 && d.conn_itvl > 12) {  // peer chose a slow interval: ask for 7.5-15 ms
    ble_gap_upd_params up = {};
    up.itvl_min = 6;
    up.itvl_max = 12;
    up.latency = 0;
    up.supervision_timeout = 200;
    int rc = ble_gap_update_params(h, &up);
    if (rc != 0) ESP_LOGW(TAG, "conn param update rc=%d", rc);
  }
  setLink(opz::LinkState::Linked);
  return 0;
}

// Only advance on EDONE and a usable handle. Other errors may require re-pairing.
bool discovered(uint16_t h, const ble_gatt_error* e, bool found, const char* what) {
  if (e->status != BLE_HS_EDONE) stepFailed(h, e, what);
  else if (!found) {
    ESP_LOGW(TAG, "%s not found", what);
    dropConn(h);
  } else return true;
  return false;
}

void checkStart(uint16_t h, int rc, const char* what) {
  if (rc == 0) return;
  ESP_LOGW(TAG, "%s rc=%d", what, rc);
  dropConn(h);
}

int onDsc(uint16_t h, const ble_gatt_error* e, uint16_t, const ble_gatt_dsc* dsc, void*) {
  if (e->status == 0) {
    if (!g.cccdHandle && ble_uuid_cmp(&dsc->uuid.u, &kCccdUuid.u) == 0) g.cccdHandle = dsc->handle;
  } else if (discovered(h, e, g.cccdHandle, "CCCD")) {
    const uint8_t on[2] = {1, 0};
    checkStart(h, ble_gattc_write_flat(h, g.cccdHandle, on, sizeof on, onCccdWrite, nullptr), "CCCD write");
  }
  return 0;
}

int onChr(uint16_t h, const ble_gatt_error* e, const ble_gatt_chr* chr, void*) {
  if (e->status == 0) {
    constexpr uint8_t required = BLE_GATT_CHR_PROP_NOTIFY | BLE_GATT_CHR_PROP_WRITE_NO_RSP;
    if (g.valHandle && g.chrEnd == g.svcEnd) {
      g.chrEnd = chr->def_handle - 1;
    } else if (!g.valHandle && ble_uuid_cmp(&chr->uuid.u, &kChrUuid.u) == 0 &&
               (chr->properties & required) == required) {
      g.valHandle = chr->val_handle;
      g.chrEnd = g.svcEnd;
    }
  } else if (discovered(h, e, g.valHandle && g.valHandle < g.chrEnd, "MIDI characteristic with descriptors")) {
    // NimBLE sends Find Information starting at value_handle + 1 itself.
    checkStart(h, ble_gattc_disc_all_dscs(h, g.valHandle, g.chrEnd, onDsc, nullptr), "dsc discovery");
  }
  return 0;
}

int onSvc(uint16_t h, const ble_gatt_error* e, const ble_gatt_svc* svc, void*) {
  if (e->status == 0) {
    if (!g.svcStart) {
      g.svcStart = svc->start_handle;
      g.svcEnd = svc->end_handle;
    }
  } else if (discovered(h, e, g.svcStart, "BLE-MIDI service")) {
    checkStart(h, ble_gattc_disc_all_chrs(h, g.svcStart, g.svcEnd, onChr, nullptr), "chr discovery");
  }
  return 0;
}

void tryDiscovery(uint16_t h) {
  if (!g.mtuDone || g.secWait || g.discStarted) return;
  g.discStarted = true;
  g.svcStart = g.svcEnd = g.valHandle = g.chrEnd = g.cccdHandle = 0;  // zero is not a valid ATT handle
  checkStart(h, ble_gattc_disc_svc_by_uuid(h, &kSvcUuid.u, onSvc, nullptr), "svc discovery");
}

int onMtu(uint16_t h, const ble_gatt_error* e, uint16_t mtu, void*) {
  if (e->status == 0) g.mtu.store(mtu);
  g.mtuDone = true;  // best effort: a failed exchange keeps the default MTU
  tryDiscovery(h);
  return 0;
}

void onConnected(uint16_t h) {
  g.conn = h;
  g.mtu.store(23);
  g.mtuDone = g.discStarted = false;
  g.secWait = false;
  ble_npl_callout_reset(&g.watchdog, ble_npl_time_ms_to_ticks32(kWatchdogMs));
  ble_gap_conn_desc d;
  const bool bonded = ble_gap_conn_find(h, &d) == 0 && hasPeer(&d.peer_id_addr);
  ESP_LOGI(TAG, "connected, bonded=%d", bonded);
  ble_gap_set_data_len(h, 251, 2120);  // best effort
  if (bonded) {  // re-encrypt with the stored LTK before touching GATT
    g.secWait = true;
    if (ble_gap_security_initiate(h) != 0) g.secWait = false;
  }
  int rc = ble_gattc_exchange_mtu(h, onMtu, nullptr);
  if (rc != 0) {  // already exchanged by the peer, or busy
    g.mtuDone = true;
    tryDiscovery(h);
  }
}

void linkLost() {
  g.endpoint.store(0);
  g.conn = kNoConn;
  g.connecting = false;
  ble_npl_callout_stop(&g.watchdog);
  setLink(opz::LinkState::Lost);
}

int gapEvent(struct ble_gap_event* ev, void*) {
  switch (ev->type) {
    case BLE_GAP_EVENT_DISC: {
      if (g.connecting) return 0;
      ble_hs_adv_fields f;
      if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data) != 0) return 0;
      bool any = false;
      const bool bonded = hasPeer(&ev->disc.addr, &any);
      if (!advMatches(f, bonded)) return 0;
      // Prefer a bonded peer: accept a stranger only after a grace period.
      if (!bonded && nowMs() - g.scanStartMs < static_cast<uint32_t>(kBondedGraceMs) && any)
        return 0;
      ESP_LOGI(TAG, "OP-Z candidate rssi=%d, connecting", ev->disc.rssi);
      connectTo(ev->disc.addr);
      return 0;
    }
    case BLE_GAP_EVENT_CONNECT:
      if (ev->connect.status == 0) {
        onConnected(ev->connect.conn_handle);
      } else {
        ESP_LOGW(TAG, "connect failed status=%d", ev->connect.status);
        g.connecting = false;
        setLink(opz::LinkState::Lost);
        scheduleRescan();
      }
      return 0;
    case BLE_GAP_EVENT_DISCONNECT:
      ESP_LOGW(TAG, "disconnected reason=%d", ev->disconnect.reason);
      g.stats.lastDisconnectReason = ev->disconnect.reason;
      g.stats.disconnects++;
      linkLost();
      scheduleRescan();
      return 0;
    case BLE_GAP_EVENT_MTU:
      g.mtu.store(ev->mtu.value);
      ESP_LOGI(TAG, "mtu=%u", ev->mtu.value);
      return 0;
    case BLE_GAP_EVENT_ENC_CHANGE: {
      const uint16_t h = ev->enc_change.conn_handle;
      if (ev->enc_change.status == 0) {
        ESP_LOGI(TAG, "link encrypted");
        g.secWait = false;
        tryDiscovery(h);
      } else {
        // Typically the OP-Z lost our bond (factory reset): forget it so the next attempt re-pairs.
        ESP_LOGW(TAG, "encryption failed status=%d, deleting bond", ev->enc_change.status);
        ble_gap_conn_desc d;
        if (ble_gap_conn_find(h, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
        dropConn(h);
      }
      return 0;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
      ble_gap_conn_desc d;
      if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
      return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
      if (!g.endpoint.load() || ev->notify_rx.conn_handle != g.conn || ev->notify_rx.attr_handle != g.valHandle)
        return 0;
      uint8_t buf[kMaxRx];
      const uint16_t n = OS_MBUF_PKTLEN(ev->notify_rx.om);
      if (n == 0 || n > sizeof buf) return 0;
      if (os_mbuf_copydata(ev->notify_rx.om, 0, n, buf) != 0) return 0;
      g.stats.packetsIn++;
      g.stats.bytesIn += n;
      if (g.cfg.onPacket) g.cfg.onPacket(g.cfg.ctx, buf, n);
      return 0;
    }
    default:
      return 0;
  }
}

void onReset(int reason) {
  ESP_LOGW(TAG, "host reset reason=%d", reason);
  ble_npl_callout_stop(&g.rescan);
  linkLost();
}

void onSync() {
  if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &g.ownAddrType) != 0) {
    ESP_LOGE(TAG, "no usable own address");
    return;
  }
  startScan();
}

void hostTask(void*) {
  nimble_port_run();
  nimble_port_freertos_deinit();
}


bool emit(void* ctx, const uint8_t* p, size_t n) {
  const uint32_t endpoint = *static_cast<const uint32_t*>(ctx);
  const auto conn = static_cast<uint16_t>(endpoint >> 16);
  const auto handle = static_cast<uint16_t>(endpoint);
  for (int tries = 0; tries < 20; ++tries) {
    if (g.endpoint.load() != endpoint) return false;
    int rc = ble_gattc_write_no_rsp_flat(conn, handle, p, static_cast<uint16_t>(n));
    if (rc == 0) {
      g.stats.packetsOut++;
      return true;
    }
    if (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY) break;
    vTaskDelay(1);  // mbufs exhausted: let the controller drain
  }
  g.stats.writeErrors++;
  return false;
}

}  // namespace

esp_err_t start(const Config& cfg) {
  if (g.started.exchange(true)) return ESP_ERR_INVALID_STATE;
  g.cfg = cfg;
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    err = nvs_flash_init();
  }
  if (err != ESP_OK) return err;
  err = nimble_port_init();
  if (err != ESP_OK) return err;

  ble_hs_cfg.reset_cb = onReset;
  ble_hs_cfg.sync_cb = onSync;
  ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
  ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;  // Just Works
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_mitm = 0;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_att_set_preferred_mtu(kMtuWanted);
  ble_store_config_init();

  ble_npl_callout_init(&g.rescan, nimble_port_get_dflt_eventq(), onRescan, nullptr);
  ble_npl_callout_init(&g.watchdog, nimble_port_get_dflt_eventq(), onWatchdog, nullptr);
  nimble_port_freertos_init(hostTask);
  return ESP_OK;
}

bool send(const uint8_t* msg, size_t len) {
  // Callers may be on different tasks (engine SysEx, Cardputer keyboard notes). Serialize whole messages so a
  // note can never land between the packets of a split SysEx.
  static StaticSemaphore_t lockBuffer;
  static SemaphoreHandle_t lock = xSemaphoreCreateMutexStatic(&lockBuffer);
  uint32_t endpoint = g.endpoint.load();
  if (!endpoint) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  const size_t maxPacket = g.mtu.load() - 3u;
  const uint16_t ts = static_cast<uint16_t>(nowMs() & 0x1FFF);
  const bool ok = opz::bleMidiEncode(msg, len, maxPacket, ts, emit, &endpoint);
  xSemaphoreGive(lock);
  return ok;
}

bool linked() { return g.endpoint.load() != 0; }
Stats stats() {
  const auto& s = g.stats;
  return {s.packetsIn.load(), s.bytesIn.load(), s.packetsOut.load(), s.writeErrors.load(),
          s.connects.load(), s.disconnects.load(), s.scans.load(), g.mtu.load(), s.lastDisconnectReason.load()};
}
bool hasBond() { return hasPeer(); }
void clearBonds() { ble_store_clear(); }

}  // namespace blemidi
