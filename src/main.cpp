// Tank Pulse firmware for a Seeed XIAO ESP32-C3 + ADS1115 + 0.5-4.5 V pressure transducer.
// UNTESTED DESIGN: nobody has built this yet. Observe only: no relay, no connection
// to the pump circuit or the pressure switch. Not engineering advice.
//
// All decisions live in lib/tankpulse (host-tested). This file only does hardware
// access: I2C to the ADC, flash storage, the Wi-Fi access point and the web page.
#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>

#include "device_storage.h"
#include "monitor.h"
#include "record_log.h"
#include "report.h"

// ---------------------------------------------------------------- pins (docs/wiring.md)
static constexpr int kPinSda = 6;  // XIAO D4 = GPIO6 (default I2C SDA)
static constexpr int kPinScl = 7;  // XIAO D5 = GPIO7 (default I2C SCL)
static constexpr uint8_t kAdsAddr = 0x48;  // ADDR tied to GND (TI SBAS444E Table 7-2)
static constexpr uint8_t kMuxAin0 = 0b100;  // AIN0 vs GND: transducer signal via divider
static constexpr uint8_t kMuxAin1 = 0b101;  // AIN1 vs GND: 5 V rail via divider

// ---------------------------------------------------------------- storage
// Two record rings on the raw "spiffs" data partition of the default partition
// table (1.375 MB; no file system is mounted). The layout lives in
// lib/tankpulse/src/device_storage.h. Records are written in order, so each one
// costs at most one 4 KB sector erase (45 ms typical, 400 ms maximum for common
// SPI NOR flash) plus a ~48-byte program: far below the 5 s that would count as
// a data gap. tp::DeviceStorage::open() fails unless at least 8,192 cycles and
// 512 day summaries are kept (host tests: test_storage, test_boot_storage).
static constexpr size_t kSector = tp::kFlashSector;
static constexpr uint32_t kLogLayout = 2;    // stored in NVS; a different value means "format first"
static constexpr uint32_t kSettingsVersion = 1;

extern const uint8_t index_html_start[] asm("_binary_web_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_web_index_html_end");

class PartitionFlash : public tp::RawFlash {
 public:
  bool begin() {
    p_ = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
    return p_ != nullptr;
  }
  size_t size() const override { return p_ ? p_->size : 0; }
  size_t sector_size() const override { return kSector; }
  bool read(size_t off, void* buf, size_t len) const override {
    return p_ && esp_partition_read(p_, off, buf, len) == ESP_OK;
  }
  bool program(size_t off, const void* buf, size_t len) override {
    return p_ && esp_partition_write(p_, off, buf, len) == ESP_OK;
  }
  bool erase_sector(size_t i) override { return p_ && esp_partition_erase_range(p_, i * kSector, kSector) == ESP_OK; }

 private:
  const esp_partition_t* p_ = nullptr;
};

// File-scope objects are built before setup() runs, while g_flash.size() is still
// 0. That is safe: DeviceStorage checks nothing until open() is called from
// setup(), after g_flash.begin() has found the partition (test_boot_storage
// replays exactly this order on the host).
static PartitionFlash g_flash;
static tp::DeviceStorage g_storage(&g_flash);
static tp::Monitor g_mon(g_storage.cycles(), g_storage.days());
static Preferences g_prefs;
static WebServer g_server(80);
static String g_ap_pass;
static String g_ssid;
static bool g_storage_ok = false;

static double uptime_s() { return esp_timer_get_time() / 1e6; }  // 64-bit: no 49-day wrap

// ---------------------------------------------------------------- ADS1115 (TI SBAS444E section 8)
static bool ads_read(uint8_t mux, int16_t* out) {
  // OS=1 start, MUX, PGA=001 (+/-4.096 V), MODE=1 single-shot, DR=100 (128 SPS), comparator off.
  const uint16_t cfg = 0x8000 | (static_cast<uint16_t>(mux) << 12) | 0x0200 | 0x0100 | 0x0080 | 0x0003;
  Wire.beginTransmission(kAdsAddr);
  Wire.write(0x01);
  Wire.write(cfg >> 8);
  Wire.write(cfg & 0xFF);
  if (Wire.endTransmission() != 0) return false;
  const uint32_t t0 = millis();
  for (;;) {
    delay(2);
    Wire.beginTransmission(kAdsAddr);
    Wire.write(0x01);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom(kAdsAddr, static_cast<uint8_t>(2)) != 2) return false;
    const uint16_t c = (static_cast<uint16_t>(Wire.read()) << 8) | Wire.read();
    if (c & 0x8000) break;            // conversion finished
    if (millis() - t0 > 40) return false;  // 128 SPS needs about 8 ms
  }
  Wire.beginTransmission(kAdsAddr);
  Wire.write(0x00);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(kAdsAddr, static_cast<uint8_t>(2)) != 2) return false;
  *out = static_cast<int16_t>((static_cast<uint16_t>(Wire.read()) << 8) | Wire.read());
  return true;
}

static tp::RawSample read_sample() {
  tp::RawSample r;
  r.adc_ok = ads_read(kMuxAin0, &r.sig_counts) && ads_read(kMuxAin1, &r.sup_counts);
  return r;
}

// ---------------------------------------------------------------- persistence
static void load_state(tp::Settings* s, tp::Baseline* b, uint16_t* boot) {
  g_prefs.begin("tankpulse", false);
  *boot = static_cast<uint16_t>(g_prefs.getUShort("boot", 0) + 1);
  g_prefs.putUShort("boot", *boot);
  if (g_prefs.getUInt("setver", 0) == kSettingsVersion && g_prefs.getBytesLength("settings") == sizeof(tp::Settings))
    g_prefs.getBytes("settings", s, sizeof(tp::Settings));
  if (g_prefs.getBytesLength("baseline") == sizeof(tp::Baseline)) g_prefs.getBytes("baseline", b, sizeof(tp::Baseline));
  g_ap_pass = g_prefs.getString("appass", "");
}

// Call only after the Wi-Fi radio is running: ESP-IDF documents esp_random() as
// a true random source only while RF (or the bootloader entropy source) is on.
static void ensure_ap_password() {
  if (g_ap_pass.length() >= 10) return;
  static const char kAlphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
  g_ap_pass = "";
  for (int i = 0; i < 12; ++i) g_ap_pass += kAlphabet[esp_random() % (sizeof kAlphabet - 1)];
  g_prefs.putString("appass", g_ap_pass);
}

static void feed_watchdog() { esp_task_wdt_reset(); }

// Mount the record rings. On the first boot with this layout the region is
// erased (about 4.5 s typical) and the page reports that history was formatted.
static bool open_storage(bool* formatted) {
  *formatted = false;
  if (!g_flash.begin()) return false;
  const bool need_format = g_prefs.getUInt("logfmt", 0) != kLogLayout;
  const bool ok = g_storage.open(need_format, feed_watchdog, formatted);
  if (*formatted) g_prefs.putUInt("logfmt", kLogLayout);
  return ok;
}

static void save_dirty() {
  if (g_mon.settings_dirty()) {
    g_prefs.putBytes("settings", &g_mon.settings(), sizeof(tp::Settings));
    g_prefs.putUInt("setver", kSettingsVersion);
    g_mon.clear_settings_dirty();
  }
  if (g_mon.baseline_dirty()) {
    g_prefs.putBytes("baseline", &g_mon.baseline(), sizeof(tp::Baseline));
    g_mon.clear_baseline_dirty();
  }
}

// ---------------------------------------------------------------- web
static void send_json(int code, const std::string& body) {
  g_server.sendHeader("Cache-Control", "no-store");
  g_server.send(code, "application/json", body.c_str());
}

static void send_refused(const std::string& why) {
  send_json(409, "{\"done\":false,\"refused\":\"" + tp::json_escape(why) + "\"}");
}

// Every POST must carry the X-Tank-Pulse header that the page's own fetch() adds.
// A browser will not send a custom header to another origin without a CORS
// preflight, which this server never approves, so another web page open on the
// same phone cannot post a plain form here and change settings.
static bool from_own_page() {
  if (g_server.header("X-Tank-Pulse") == "1") return true;
  send_json(403, "{\"done\":false,\"refused\":\"missing X-Tank-Pulse header: use the Tank Pulse page\"}");
  return false;
}

// Take a 10 Hz sample if one is due. Called from loop() and while streaming CSVs, so a
// long download does not open a data gap (a gap would restart the 24 h clock).
static void service_sampling() {
  static uint32_t next_ms = millis();
  if (static_cast<int32_t>(millis() - next_ms) < 0) return;
  next_ms += 100;  // 10 Hz
  if (static_cast<int32_t>(millis() - next_ms) > 1000) next_ms = millis() + 100;  // fell behind: resync
  g_mon.on_sample(uptime_s(), read_sample());
  save_dirty();
}

static void stream_csv(const char* filename, bool cycles) {
  g_server.sendHeader("Content-Disposition", String("attachment; filename=") + filename);
  g_server.sendHeader("Cache-Control", "no-store");
  g_server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  g_server.send(200, "text/csv", "");
  std::string buf;
  auto sink = [&buf](const std::string& line) {
    buf += line;
    if (buf.size() > 1200) {
      g_server.sendContent(buf.c_str(), buf.size());
      buf.clear();
      esp_task_wdt_reset();
      service_sampling();
    }
  };
  if (cycles) {
    tp::cycles_csv(g_mon, sink);
  } else {
    tp::days_csv(g_mon, uptime_s(), sink);
  }
  if (!buf.empty()) g_server.sendContent(buf.c_str(), buf.size());
  g_server.sendContent("");
}

static bool arg_float(const char* name, double lo, double hi, double* out) {
  if (!g_server.hasArg(name)) return false;
  char* end = nullptr;
  const String v = g_server.arg(name);
  const double x = strtod(v.c_str(), &end);
  if (end == v.c_str() || !std::isfinite(x) || x < lo || x > hi) return false;
  *out = x;
  return true;
}

static void setup_routes() {
  g_server.on("/", HTTP_GET, []() {
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send_P(200, "text/html", reinterpret_cast<const char*>(index_html_start),
                    index_html_end - index_html_start - 1);
  });
  g_server.on("/api/status", HTTP_GET, []() {
    std::string s = tp::status_json(g_mon, uptime_s());
    if (!g_storage_ok) s.insert(s.size() - 1, ",\"storage_error\":true");
    send_json(200, s);
  });
  g_server.on("/api/days", HTTP_GET, []() { send_json(200, tp::days_json(g_mon, uptime_s(), 30)); });
  g_server.on("/cycles.csv", HTTP_GET, []() { stream_csv("tank-pulse-cycles.csv", true); });
  g_server.on("/days.csv", HTTP_GET, []() { stream_csv("tank-pulse-days.csv", false); });
  g_server.on("/api/clock", HTTP_POST, []() {
    if (!from_own_page()) return;
    double e;
    if (!arg_float("epoch", 1704067200.0, 4102444800.0, &e)) return send_refused("epoch missing or out of range");
    g_mon.set_clock(uptime_s(), static_cast<uint32_t>(e));
    send_json(200, "{\"done\":true}");
  });
  g_server.on("/api/settings", HTTP_POST, []() {
    if (!from_own_page()) return;
    tp::Settings s = g_mon.settings();
    if (g_server.hasArg("motor") && !tp::motor_class_from_code(g_server.arg("motor").c_str(), &s.motor))
      return send_refused("unknown motor class");
    double x;
    if (g_server.hasArg("custom_max_starts")) {
      if (!arg_float("custom_max_starts", 1, 1000, &x)) return send_refused("custom starts must be 1-1000");
      s.custom_max_starts = static_cast<int>(x);
    }
    if (g_server.hasArg("custom_min_run_s")) {
      if (!arg_float("custom_min_run_s", 1, 3600, &x)) return send_refused("custom minimum run must be 1-3600 s");
      s.custom_min_run_s = static_cast<int>(x);
    }
    if (g_server.hasArg("refill_decline_pct")) {
      if (!arg_float("refill_decline_pct", 5, 60, &x)) return send_refused("alert level must be 5-60 %");
      s.refill_decline_pct = static_cast<float>(x);
    }
    if (g_server.hasArg("full_scale_psi")) {
      if (!arg_float("full_scale_psi", 30, 1000, &x)) return send_refused("transducer range must be 30-1000 psi");
      s.cal.full_scale_psi = static_cast<float>(x);
    }
    if (g_server.hasArg("ratiometric")) s.cal.ratiometric = g_server.arg("ratiometric") == "1";
    g_mon.set_settings(uptime_s(), s);
    save_dirty();
    send_json(200, "{\"done\":true}");
  });
  g_server.on("/api/zero", HTTP_POST, []() {
    if (!from_own_page()) return;
    if (g_server.arg("confirm") != "drained") return send_refused("confirm that the pump breaker is off and the system is drained");
    const std::string why = g_mon.calibrate_zero(uptime_s());
    if (!why.empty()) return send_refused(why);
    save_dirty();
    send_json(200, "{\"done\":true}");
  });
  g_server.on("/api/span", HTTP_POST, []() {
    if (!from_own_page()) return;
    double ref;
    if (!arg_float("ref_psi", 10, 150, &ref)) return send_refused("reference reading must be 10-150 psi");
    const std::string why = g_mon.calibrate_span(uptime_s(), ref);
    if (!why.empty()) return send_refused(why);
    save_dirty();
    send_json(200, "{\"done\":true}");
  });
  g_server.on("/api/rebaseline", HTTP_POST, []() {
    if (!from_own_page()) return;
    if (g_server.arg("confirm") != "yes") return send_refused("confirm first");
    g_mon.rebaseline(uptime_s());
    save_dirty();
    send_json(200, "{\"done\":true}");
  });
  g_server.onNotFound([]() { g_server.send(404, "text/plain", "not found"); });
  static const char* kHeaders[] = {"X-Tank-Pulse"};
  g_server.collectHeaders(kHeaders, 1);
}

static void print_access() {
  Serial.printf("[tank-pulse] Wi-Fi network: %s  password: %s  page: http://%s/\n", g_ssid.c_str(), g_ap_pass.c_str(),
                WiFi.softAPIP().toString().c_str());
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("[tank-pulse] UNTESTED DESIGN. Observe only. Not engineering advice.");

  esp_task_wdt_init(15, true);
  esp_task_wdt_add(nullptr);

  Wire.begin(kPinSda, kPinScl);
  // Standard-mode 100 kHz: 2 conversions per 100 ms need far less. With the
  // Adafruit board's 10 kOhm pull-ups, the rise time (about 0.85 x R x C) stays
  // under the 1000 ns Standard-mode limit up to about 100 pF of bus capacitance,
  // but is marginal for Fast-mode's 300 ns (NXP UM10204 I2C-bus specification, t_r).
  Wire.setClock(100000);

  tp::Settings s;
  tp::Baseline b;
  uint16_t boot = 1;
  load_state(&s, &b, &boot);

  bool formatted = false;
  g_storage_ok = open_storage(&formatted);
  if (!g_storage_ok) Serial.println("[tank-pulse] storage error: history will not be kept (page shows storage_error)");
  g_mon.begin(boot, s, b);
  if (formatted) {
    // Empty history: a stored baseline would point at cycle records that no longer exist.
    g_mon.rebaseline(0);
    g_mon.set_log_formatted(true);
    Serial.println("[tank-pulse] history storage formatted (first start with this layout)");
  }
  save_dirty();

  WiFi.mode(WIFI_AP);  // starts the radio, which esp_random() needs for true randomness
  ensure_ap_password();
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char ssid[32];
  snprintf(ssid, sizeof ssid, "TankPulse-%02X%02X", mac[4], mac[5]);
  g_ssid = ssid;
  WiFi.softAP(g_ssid.c_str(), g_ap_pass.c_str());
  setup_routes();
  g_server.begin();
  print_access();
}

void loop() {
  static uint32_t next_print = millis() + 60000;
  static int prints = 0;
  service_sampling();
  g_server.handleClient();
  if (prints < 10 && static_cast<int32_t>(millis() - next_print) >= 0) {
    next_print += 60000;
    ++prints;
    print_access();
  }
  esp_task_wdt_reset();
  delay(1);
}
