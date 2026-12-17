// OP-Z Companion firmware entry: allocates every long-lived buffer once, wires BLE MIDI -> core -> UI
// -> panel. Board selection: components/board/include/board_config.h.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>

#include "ble_midi_central.h"
#include "board.h"
#include "board_config.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "opz/ble_midi.h"
#include "opz/companion.h"
#include "ui/ui.h"

#if CONFIG_OPZ_BOARD_CARDPUTER_ADV
#include "cardputer_keys.h"
#include "cardputer_midi_in.h"
#include "cardputer_usb_midi.h"
#endif
#if BOARD_FLASH_BANK
#include "driver/gpio.h"
#include "flash_bank.h"
#include "ui/model.h"
#endif

static const char* TAG = "opz";

namespace {

constexpr int kPktSlots = 64;
constexpr size_t kPktMax = 256;  // Max negotiated MTU 247, so at most 244 payload bytes.
constexpr double kFrameInterval = 1.0 / 30;

struct Packet {
  uint32_t link;
  uint16_t len;
  uint8_t data[kPktMax];
};

QueueHandle_t g_pktQ;   // NimBLE task -> app task
// Low byte is LinkState, upper bits distinguish successive BLE connections.
std::atomic<uint32_t> g_link{0};
std::atomic<uint32_t> g_drops{0};
[[maybe_unused]] uint32_t g_lastBytes = 0;

// NimBLE host task: copy only, never block.
void onPacket(void*, const uint8_t* p, size_t len) {
  if (len > kPktMax) {
    g_drops.fetch_add(1);
    return;
  }
  Packet pk{};
  pk.link = g_link.load();
  pk.len = (uint16_t)len;
  memcpy(pk.data, p, len);
  if (xQueueSend(g_pktQ, &pk, 0) != pdTRUE) g_drops.fetch_add(1);
}

void onLink(void*, opz::LinkState s) {
  // Both callbacks have the same producer. A packet is tagged after its Linked event.
  const uint32_t prev = g_link.load();
  g_link.store(((prev & ~0xFFu) + 0x100u) | static_cast<uint8_t>(s));
}

struct BleSink : opz::SysExSink {
  bool sendSysEx(const uint8_t* f, size_t n) override { return blemidi::send(f, n); }
};

double nowSec() { return (double)esp_timer_get_time() * 1e-6; }


#if BOARD_FLASH_BANK
#ifdef OPZ_C6_REPLAY
#include "replay.h"
#endif
static FlashBank bank;
static uint16_t pixels[BOARD_LCD_W * BOARD_LCD_H];
#endif

[[noreturn]] void fatal(const char* what, uint16_t* fb) {
  ESP_LOGE(TAG, "FATAL: %s", what);
  if (fb) {  // red screen = boot failure
    for (int i = 0; i < BOARD_LCD_W * BOARD_LCD_H; i++) fb[i] = 0xF800;
    display_flush_rows(0, BOARD_LCD_H, fb, BOARD_LCD_W);
    display_set_brightness((uint8_t)CONFIG_OPZ_BRIGHTNESS);
  }
  for (;;) vTaskDelay(portMAX_DELAY);
}

#if !BOARD_FLASH_BANK
void* psram(size_t n, uint16_t* fb) {
  void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) {
    ESP_LOGE(TAG, "PSRAM alloc of %u bytes failed", (unsigned)n);
    fatal("PSRAM allocation failed", fb);
  }
  return p;
}

#endif

struct App {
  uint16_t* fb = nullptr;     // UI render target, BOARD_UI_W x BOARD_UI_H
  uint16_t* panel = nullptr;  // what the panel shows, BOARD_LCD_W x BOARD_LCD_H (fb itself when the sizes match)
  opz::Companion* companion = nullptr;
  ui::Ui* ui = nullptr;
  opz::BleMidiDecoder* decoder = nullptr;
};
App g;

#if BOARD_FLASH_BANK
// Only the app task touches the live bank. A slow draw can skip an obsolete
// visual snapshot, never delay the next MIDI packet or touch changing flash.
struct Frame {
  ui::UiModel model;
  ui::Diagnostics diag;
  double now;
};
QueueHandle_t frameQueue;
TaskHandle_t renderer;
std::atomic<bool> animating{true};
std::atomic<uint32_t> draws{0}, drawUs{0}, flushUs{0};
std::atomic<uint32_t> lastPaintUs{0};

void renderTask(void*) {
  static Frame frame;
  for (;;) {
    xQueueReceive(frameQueue, &frame, portMAX_DELAY);
    g.ui->setDiagnostics(frame.diag);
    const auto start = esp_timer_get_time();
    const bool painted = g.ui->updateModel(frame.model, frame.now);
    const auto drawn = esp_timer_get_time();
    if (painted) {
      int count;
      const auto* rects = g.ui->dirtyRects(count);
      for (int i = 0; i < count; ++i) {
        const auto& d = rects[i];
        if (display_rect(d.x0, d.y0, d.x1, d.y1, g.fb) != ESP_OK) fatal("panel flush failed", nullptr);
      }
      const auto sent = esp_timer_get_time();
      lastPaintUs.store(sent - start);
      drawUs.fetch_add(drawn - start);
      flushUs.fetch_add(sent - drawn);
      draws.fetch_add(1);
    }
    animating.store(g.ui->animating());
    // Let the idle task run even when rendering continuously.
    vTaskDelay(1);
  }
}

#else
esp_err_t present(ui::Dirty d) {
#if BOARD_UI_W != BOARD_LCD_W
  d = ui::downscale2of3({g.fb, BOARD_UI_W, BOARD_UI_H}, {g.panel, BOARD_LCD_W, BOARD_LCD_H}, d);
#endif
  return d.empty() ? ESP_OK : display_flush_rows(d.y0, d.y1, g.panel, BOARD_LCD_W);
}

#endif

void appTask(void*) {
  opz::Companion& comp = *g.companion;
#if BOARD_FLASH_BANK
  static Frame frame;
#else
  ui::Ui& ui = *g.ui;
#endif
  opz::BleMidiDecoder& dec = *g.decoder;

  uint32_t lastRev = 0xFFFFFFFFu, lastDrops = 0;
#if CONFIG_OPZ_BOARD_CARDPUTER_ADV
  constexpr double kKeysToastSeconds = 1.5;
  uint32_t lastKeyChanges = cardkeys::shared.changes.load(), lastKeyView = 0;
  double keysUntil = 0, monitorUntil = 0;
  uint32_t lastRelativeSeen = 0, lastUsbChanges = 0, lastTrackRequest = 0, lastTouchSeen = 0;
  double usbUntil = 0;
  bool lastKeysShow = false;
#endif
  uint32_t appliedLink = 0;
  uint32_t frames = 0;
  double nextFrame = 0;
  double lastStat = nowSec(), frameMsAcc = 0, flushMsAcc = 0;
  Packet pk;

  for (;;) {
    double now = nowSec();
    auto applyLink = [&](uint32_t link) {
      if (link == appliedLink) return;
      dec.reset();
      const auto s = static_cast<opz::LinkState>(link & 0xFFu);
      if (s == opz::LinkState::Linked && (appliedLink & 0xFFu) == static_cast<uint8_t>(s)) {
        comp.setLinkState(opz::LinkState::Lost, now);
      }
      comp.setLinkState(s, now);
      appliedLink = link;
    };
    applyLink(g_link.load());

    // BLE-side overflow: packets were lost, so the SysEx stream is corrupt. Force a clean session
    // restart (Lost -> Linked): bank transfer is refetched from scratch.
    uint32_t drops = g_drops.load();
    if (drops != lastDrops) {
      lastDrops = drops;
      ESP_LOGW(TAG, "BLE packet queue overflow (%u total): restarting session", (unsigned)drops);
      xQueueReset(g_pktQ);
      dec.reset();
      if ((appliedLink & 0xFFu) == static_cast<uint8_t>(opz::LinkState::Linked)) {
        comp.setLinkState(opz::LinkState::Lost, now);
        comp.setLinkState(opz::LinkState::Linked, now);
      }
    }

    // tick first: it also sets the engine's clock used to timestamp the frames decoded below
    // (the decoder feeds the engine's MIDI parser directly).
    now = nowSec();
    comp.tick(now);  // loop period <= 40 ms: >= 20 Hz
    for (int i = 0; i < kPktSlots && xQueueReceive(g_pktQ, &pk, 0) == pdTRUE; ++i) {
      applyLink(g_link.load());
      if (pk.link == appliedLink) dec.onPacket(pk.data, pk.len);
    }

    applyLink(g_link.load());
#if CONFIG_OPZ_BOARD_CARDPUTER_ADV
    // Keyboard notes: tell the keyboard task where notes go, and show its octave/velocity/track toast.
    {
      // A track selected from here (1-8 keys, CC 102 from MIDI in) and the page of a parameter CC from MIDI in:
      // shown at once, before the OP-Z reports anything.
      const uint32_t request = cardkeys::shared.trackRequest.load();
      if (request != lastTrackRequest) {
        lastTrackRequest = request;
        comp.selectTrack(request & 0xFF);
      }
      const midiin::Touch touch = midiin::lastTouch();
      if (touch.seen != lastTouchSeen) {
        lastTouchSeen = touch.seen;
        comp.showControl(touch.channel, touch.cc);
      }
      const auto& st = comp.state();
      cardkeys::shared.selectedTrack.store(st.panel.track);
      cardkeys::shared.channelsKnown.store(st.midi.valid);
      cardkeys::shared.playing.store(st.panel.playing);
      for (int t = 0; t < 16; ++t) cardkeys::shared.channel[t].store(st.midi.trackChannel[t]);
    }
    const uint32_t keyChanges = cardkeys::shared.changes.load();
    if (keyChanges != lastKeyChanges) {
      lastKeyChanges = keyChanges;
      keysUntil = now + kKeysToastSeconds;
    }
    const midiin::Relative rel = midiin::lastRelative();
    if (rel.seen != lastRelativeSeen) {
      lastRelativeSeen = rel.seen;
      monitorUntil = now + kKeysToastSeconds;
      keysUntil = std::max(keysUntil, monitorUntil);
    }
    const bool monitorShow = now < monitorUntil;
    const uint32_t usbChanges = usbmidi::shared.statusChanges.load();
    if (usbChanges != lastUsbChanges) {
      lastUsbChanges = usbChanges;
      usbUntil = now + 2.0;
      keysUntil = std::max(keysUntil, usbUntil);
    }
    const bool usbShow = now < usbUntil && !monitorShow;
    const uint32_t rawView = cardkeys::shared.view.load();
    // keyView only tells when to redraw: monitor and USB changes are folded in.
    const uint32_t keyView = rawView ^ (monitorShow ? (rel.seen * 0x9E3779B1u) : 0) ^
                             (usbShow ? ((usbChanges & 0xF) << 28) : 0);
    const bool keysShow = now < keysUntil;
    const bool keysDirty = keysShow != lastKeysShow || (keysShow && keyView != lastKeyView);
#else
    [[maybe_unused]] const bool keysDirty = false;
#endif
#if BOARD_FLASH_BANK
    const bool pendingFrame = comp.state().revision != lastRev || animating.load() || keysDirty;
#else
    const bool pendingFrame = comp.state().revision != lastRev || ui.animating();
#endif
    if (pendingFrame && now >= nextFrame) {
      // Keep fractional ticks across consecutive frames. Never replay a backlog.
      nextFrame = (now - nextFrame < kFrameInterval ? nextFrame : now) + kFrameInterval;
      lastRev = comp.state().revision;
#if BOARD_FLASH_BANK
      frame.now = now;
      ui::buildModel(frame.model, comp.state(), now);
#if CONFIG_OPZ_BOARD_CARDPUTER_ADV
      frame.model.keys.show = keysShow;
      frame.model.keys.octave = static_cast<int8_t>(rawView & 0xFF);
      frame.model.keys.velocity = static_cast<uint8_t>(rawView >> 8);
      frame.model.keys.track = static_cast<int8_t>(rawView >> 16);
      frame.model.keys.convert = (rawView >> 24) & 1;
      frame.model.keys.convertToast = (rawView >> 25) & 1;
      frame.model.keys.routeCardputer = (rawView >> 26) & 1;
      frame.model.keys.routeToast = (rawView >> 27) & 1;
      frame.model.keys.monitor = monitorShow;
      frame.model.keys.monitorCc = rel.cc;
      frame.model.keys.monitorIn = rel.in;
      frame.model.keys.monitorOut = rel.out;
      frame.model.keys.monitorChannel = rel.channel;
      frame.model.keys.usb = usbShow ? static_cast<int8_t>(usbmidi::shared.status.load()) : -1;
      lastKeysShow = keysShow;
      lastKeyView = keyView;
#endif
      xQueueOverwrite(frameQueue, &frame);
#else
      int64_t t0 = esp_timer_get_time();
      bool changed = ui.update(comp.state(), now);
      int64_t t1 = esp_timer_get_time();
      if (changed) {
        ui::Dirty d = ui.dirty();
        if (present(d) != ESP_OK) {
          fatal("display flush failed", nullptr);
        }
      }
      int64_t t2 = esp_timer_get_time();
      frames++;
      frameMsAcc += (t1 - t0) * 1e-3;
      flushMsAcc += (t2 - t1) * 1e-3;
#endif
    }

#if CONFIG_OPZ_DIAGNOSTICS || BOARD_FLASH_BANK
    if (now - lastStat >= 2.0) {
      blemidi::Stats bs = blemidi::stats();
      ui::Diagnostics dg;
#ifdef CONFIG_OPZ_DIAGNOSTICS
      dg.enabled = true;
#endif
#if BOARD_FLASH_BANK
      frames = draws.exchange(0);
      frameMsAcc = drawUs.exchange(0) * 1e-3;
      flushMsAcc = flushUs.exchange(0) * 1e-3;
#endif
      dg.fps = frames / (float)(now - lastStat);
      dg.frameMs = frames ? (float)(frameMsAcc / frames) : 0;
      dg.flushMs = frames ? (float)(flushMsAcc / frames) : 0;
      dg.heapFree = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
      dg.psramFree = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
      dg.blePackets = bs.packetsIn;
      dg.bleMalformed = dec.stats().malformed;
      dg.bleBytesPerSec = (uint32_t)((bs.bytesIn - g_lastBytes) / (now - lastStat));
      g_lastBytes = bs.bytesIn;
#if BOARD_FLASH_BANK
      frame.diag = dg;
      ESP_LOGI(TAG, "render stack spare %u last paint %u us track %d page %d",
               unsigned(uxTaskGetStackHighWaterMark(renderer)), unsigned(lastPaintUs.load()),
               int(frame.model.track), int(frame.model.page));
      if (blemidi::linked()) {
        const auto& state = comp.state();
        ESP_LOGI(TAG, "sync %s live=%d parts=%d banks=%u requests=%u MIDI tx=%u errors=%u malformed=%u",
                 opz::phaseName(state.phase), state.sessionLive, state.partsIncoming,
                 unsigned(state.stats.banksReceived), unsigned(state.stats.bankRequests),
                 unsigned(bs.packetsOut), unsigned(bs.writeErrors), unsigned(dec.stats().malformed));
      }
#else
      ui.setDiagnostics(dg);
#endif
      ESP_LOGI(TAG, "fps %.1f frame %.2f ms flush %.2f ms heap %u psram %u ble pkts %u mtu %u drops %u bat %d mV bank %.2f s",
               dg.fps, dg.frameMs, dg.flushMs, (unsigned)dg.heapFree, (unsigned)dg.psramFree, (unsigned)bs.packetsIn,
               (unsigned)bs.mtu, (unsigned)drops, battery_millivolts(), comp.state().stats.lastBankSeconds);
#if CONFIG_OPZ_BOARD_CARDPUTER_ADV
      ESP_LOGI(TAG, "keys: %u events, view %08x", unsigned(cardkeys::shared.events.load()),
               unsigned(cardkeys::shared.view.load()));
      midiin::logStats();
      usbmidi::logStats();
#endif
      ESP_LOGI(TAG, "min heap %u largest %u stack spare %u scans %u",
               unsigned(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
               unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
               unsigned(uxTaskGetStackHighWaterMark(nullptr)), unsigned(bs.scans));
      frames = 0;
      frameMsAcc = flushMsAcc = 0;
      lastStat = now;
    }
#else
    (void)lastStat;
    (void)frameMsAcc;
    (void)flushMsAcc;
    (void)frames;
#endif

    // Sleep until a packet arrives, but wake for the next frame (animating) or tick (idle).
    const double remainingMs = (nextFrame - nowSec()) * 1000;
    const auto waitMs = pendingFrame ? (remainingMs > 1 ? static_cast<uint32_t>(remainingMs) : 1u) : 40u;
    xQueuePeek(g_pktQ, &pk, pdMS_TO_TICKS(waitMs));
  }
}

}  // namespace

extern "C" void app_main(void) {
  ESP_LOGI(TAG, "OP-Z Companion on %s; free heap %u, PSRAM %u", BOARD_NAME,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

  if (display_init() != ESP_OK) fatal("display init failed", nullptr);
#if BOARD_LCD_SELF_TEST
  // Colour test at full brightness, before anything else can go wrong: tells a dead backlight (nothing at all)
  // from a panel that ignores pixels (glow, no colours) from a later rendering fault (colours, then black).
  {
    static const uint16_t colours[] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    static const char* names[] = {"red", "green", "blue", "white"};
    display_set_brightness(255);
    for (int i = 0; i < 4; ++i) {
      for (auto& p : pixels) p = colours[i];
      const esp_err_t err = display_flush_rows(0, BOARD_LCD_H, pixels, BOARD_LCD_W);
      ESP_LOGI(TAG, "self-test %s: %s", names[i], esp_err_to_name(err));
      vTaskDelay(pdMS_TO_TICKS(750));
    }
    display_set_brightness(0);
    for (auto& p : pixels) p = 0;
  }
#endif
  battery_init();

  opz::SyncStorage st;
#if BOARD_FLASH_BANK
#if BOARD_XIAO_C6_ANTENNA
  // Seeed XIAO C6 onboard antenna: enable RF switch and select ceramic antenna.
  for (auto pin : {GPIO_NUM_3, GPIO_NUM_14}) {
    ESP_ERROR_CHECK(gpio_set_direction(pin, GPIO_MODE_OUTPUT));
    ESP_ERROR_CHECK(gpio_set_level(pin, 0));
  }
#endif
  g.fb = pixels;
  g.panel = pixels;
  if (!bank.init()) fatal("bank partition unavailable", g.fb);
  st.stream = &bank;
#else
  // One-time allocations. PSRAM: bank, scratch, compressed staging, framebuffers.
  g.fb = (uint16_t*)psram((size_t)BOARD_UI_W * BOARD_UI_H * 2, nullptr);  // >= the panel: fatal() can paint it
  g.panel = BOARD_UI_W == BOARD_LCD_W ? g.fb : (uint16_t*)psram((size_t)BOARD_LCD_W * BOARD_LCD_H * 2, g.fb);
  st.bank = (uint8_t*)psram(opz::kBankSize, g.fb);
  st.bankScratch = (uint8_t*)psram(opz::kBankSize, g.fb);
  st.compressed = (uint8_t*)psram(opz::kCompressedBankMax, g.fb);
  st.compressedCapacity = opz::kCompressedBankMax;
#endif
  st.sysex = (uint8_t*)heap_caps_calloc(1, opz::kSysexMax, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  st.sysexCapacity = opz::kSysexMax;
  if (!st.sysex) fatal("internal alloc failed (sysex)", g.fb);

  static BleSink sink;
  g.companion = new (std::nothrow) opz::Companion(st, sink);
  if (!g.companion || !g.companion->storageOk()) fatal("Companion storage rejected", g.fb);
  ui::Framebuffer target{g.fb, BOARD_UI_W, BOARD_UI_H};
  g.ui = new (std::nothrow) ui::Ui(target);
  g.decoder = new (std::nothrow) opz::BleMidiDecoder(g.companion->midiParser());
  if (!g.ui || !g.decoder) fatal("heap alloc failed (ui/decoder)", g.fb);

  g_pktQ = xQueueCreate(kPktSlots, sizeof(Packet));
  if (!g_pktQ) fatal("queue alloc failed", g.fb);

  // Black screen before the first frame, then light it.
  if (display_flush_rows(0, BOARD_LCD_H, g.panel, BOARD_LCD_W) != ESP_OK) fatal("initial display flush failed", nullptr);
  if (display_set_brightness((uint8_t)CONFIG_OPZ_BRIGHTNESS) != ESP_OK) fatal("display brightness failed", nullptr);

#ifdef OPZ_C6_REPLAY
  if (!replay(*g.companion)) fatal("fixture replay failed", g.fb);
  ESP_LOGI(TAG, "PASS: full bank, all 16 edits, corrupt snapshot rejected");
#endif

  // No button on this board: the central scans, pairs (Just Works) and reconnects by itself.
  blemidi::Config cfg;
  cfg.onPacket = onPacket;
  cfg.onLink = onLink;
  if (blemidi::start(cfg) != ESP_OK) fatal("BLE start failed", g.fb);
#if CONFIG_OPZ_BOARD_CARDPUTER_ADV
  // No PSRAM and ~22 KB left at run time: measured use is ~2.4 KB (render) and ~4.3 KB (app), so smaller stacks.
  [[maybe_unused]] constexpr uint32_t kRenderStack = 6144;
  constexpr uint32_t kAppStack = 8192;
#else
  [[maybe_unused]] constexpr uint32_t kRenderStack = 12288;  // only boards without PSRAM render in a task
  constexpr uint32_t kAppStack = 12288;
#endif
#if BOARD_FLASH_BANK
  frameQueue = xQueueCreate(1, sizeof(Frame));
  if (!frameQueue || xTaskCreate(renderTask, "opz_render", kRenderStack, nullptr, 3, &renderer) != pdPASS)
    fatal("render task allocation failed", g.fb);
#endif
  // Last core: core 1 on S3, core 0 on C6, priority 5: far below the NimBLE host and controller tasks.
  if (xTaskCreatePinnedToCore(appTask, "opz_app", kAppStack, nullptr, 5, nullptr, portNUM_PROCESSORS - 1) != pdPASS) {
    fatal("app task allocation failed", g.fb);
  }
#if CONFIG_OPZ_BOARD_CARDPUTER_ADV
  // After the big task stacks, so their contiguous blocks are taken before these smaller allocations fragment
  // the heap. Both are optional: the companion still works as a display without them.
  cardkeys::start();
  midiin::start();   // Unit MIDI on the Grove port: forwarded to the OP-Z
  usbmidi::start();  // USB MIDI keyboard on the USB-C port (hold ` while starting to keep the serial log)
#endif
  ESP_LOGI(TAG, "started; free heap %u, PSRAM %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
