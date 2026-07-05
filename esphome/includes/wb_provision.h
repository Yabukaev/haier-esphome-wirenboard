// =============================================================================
// wb_provision.h — provisioning storage + web form for haier-ac-wb.yaml v6.1
//
// Stores WiFi (primary+backup), MQTT, OTA and web-admin credentials in the
// ESP-IDF NVS flash partition under a private namespace ("wbcfg"), so they can
// be entered through an open setup Wi-Fi access point instead of being baked
// into the firmware at compile time.
//
// Design notes (why it's built this way):
//   - ESPHome's `wifi:`, `mqtt:`, `ota:` and `web_server:` components all take
//     their credentials as compile-time YAML values. To make them runtime-
//     configurable, this header only provides NVS storage + a web form; the
//     actual "apply to the live component" calls (id(wifi_comp).add_sta(...),
//     id(mqtt_client).set_broker_address(...), etc.) live in the YAML's
//     on_boot lambda, using each component's own public setter methods. This
//     keeps this header free of ESPHome id() dependencies and easy to reason
//     about/reuse.
//   - Every YAML config that needs a runtime-overridable secret still needs a
//     compile-time PLACEHOLDER value to satisfy ESPHome's config validation
//     (e.g. web_server auth requires a non-empty string). Those placeholders
//     are overwritten by the on_boot lambda before anything can use them.
// =============================================================================
#pragma once

#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "esphome/components/esp32/hal.h"  // esphome::delay() — portable, no Arduino.h under esp-idf
#include "esphome/components/web_server_base/web_server_base.h"

#include <string>

namespace wbprov {

static const char *const NVS_NS = "wbcfg";

inline void ensure_nvs() {
  static bool done = false;
  if (done)
    return;
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    err = nvs_flash_init();
  }
  done = true;
}

inline std::string get_str(const char *key, const std::string &def = "") {
  ensure_nvs();
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
    return def;
  size_t len = 0;
  if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len == 0) {
    nvs_close(h);
    return def;
  }
  std::string val;
  val.resize(len);
  nvs_get_str(h, key, &val[0], &len);
  nvs_close(h);
  while (!val.empty() && val.back() == '\0')
    val.pop_back();
  return val;
}

inline void set_str(const char *key, const std::string &val) {
  ensure_nvs();
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
    return;
  nvs_set_str(h, key, val.c_str());
  nvs_commit(h);
  nvs_close(h);
}

inline bool get_bool(const char *key, bool def) {
  ensure_nvs();
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
    return def;
  uint8_t v = def ? 1 : 0;
  esp_err_t err = nvs_get_u8(h, key, &v);
  nvs_close(h);
  if (err != ESP_OK)
    return def;
  return v != 0;
}

inline void set_bool(const char *key, bool val) {
  ensure_nvs();
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
    return;
  nvs_set_u8(h, key, val ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}

inline bool is_provisioned() { return get_bool("provisioned", false); }

// Wipes only OUR namespace — leaves ESPHome's own NVS entries (OTA slot info,
// esphome preferences, etc.) untouched.
inline void factory_reset() {
  ensure_nvs();
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
  }
}

inline std::string html_escape(const std::string &s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '"':
        out += "&quot;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      default:
        out += c;
    }
  }
  return out;
}

inline std::string build_form_page() {
  std::string wifi1_ssid = get_str("wifi1_ssid");
  std::string wifi2_ssid = get_str("wifi2_ssid");
  bool wifi2_enabled = get_bool("wifi2_enabled", false);
  std::string mqtt_host = get_str("mqtt_host");
  std::string mqtt_user = get_str("mqtt_user");
  std::string web_user = get_str("web_user", "admin");

  std::string page;
  page +=
      "<!DOCTYPE html><html lang='ru'><head><meta charset='utf-8'>"
      "<meta name='viewport' content='width=device-width, initial-scale=1'>"
      "<title>Настройка Haier AC</title><style>"
      "body{font-family:sans-serif;max-width:480px;margin:20px auto;padding:0 12px}"
      "fieldset{margin-bottom:16px}label{display:block;margin-top:8px;font-size:14px}"
      "input[type=text],input[type=password]{width:100%;padding:6px;box-sizing:border-box}"
      "button{padding:10px 20px;font-size:16px;margin-top:16px;width:100%}"
      "small{color:#666}"
      "</style></head><body>"
      "<h2>Настройка Haier AC ↔ Wiren Board</h2>"
      "<p><small>Поля с плейсхолдером «оставьте пустым» можно не трогать, если "
      "значение уже задано (перезаписывать не будет).</small></p>"
      "<form method='POST' action='/wbprovision/save'>"
      "<fieldset><legend>WiFi — основная сеть</legend>"
      "<label>SSID</label><input type='text' name='wifi1_ssid' value='" +
      html_escape(wifi1_ssid) +
      "' required>"
      "<label>Пароль</label><input type='password' name='wifi1_pass' "
      "placeholder='(оставьте пустым, чтобы не менять)'>"
      "</fieldset>"
      "<fieldset><legend>WiFi — резервная сеть (опционально)</legend>"
      "<label><input type='checkbox' name='wifi2_enabled' value='1'" +
      std::string(wifi2_enabled ? " checked" : "") +
      "> Использовать резервную сеть</label>"
      "<label>SSID</label><input type='text' name='wifi2_ssid' value='" +
      html_escape(wifi2_ssid) +
      "'>"
      "<label>Пароль</label><input type='password' name='wifi2_pass' "
      "placeholder='(оставьте пустым, чтобы не менять)'>"
      "</fieldset>"
      "<fieldset><legend>MQTT — брокер Wiren Board</legend>"
      "<label>Адрес брокера (IP)</label><input type='text' name='mqtt_host' value='" +
      html_escape(mqtt_host) +
      "' required>"
      "<label>Логин (можно оставить пустым — анонимный доступ)</label>"
      "<input type='text' name='mqtt_user' value='" +
      html_escape(mqtt_user) +
      "'>"
      "<label>Пароль</label><input type='password' name='mqtt_pass' "
      "placeholder='(оставьте пустым, чтобы не менять)'>"
      "</fieldset>"
      "<fieldset><legend>Прошивка / веб-морда устройства</legend>"
      "<label>Пароль OTA-прошивки</label><input type='password' name='ota_pass' "
      "placeholder='(оставьте пустым, чтобы не менять)'>"
      "<label>Логин веб-морды</label><input type='text' name='web_user' value='" +
      html_escape(web_user) +
      "' required>"
      "<label>Пароль веб-морды</label><input type='password' name='web_pass' "
      "placeholder='(оставьте пустым, чтобы не менять)'>"
      "</fieldset>"
      "<button type='submit'>Сохранить и перезагрузить</button>"
      "</form>"
      "<p><small>Сброс к заводским настройкам: удержите кнопку BOOT на плате "
      "5 секунд — устройство снова поднимет эту открытую точку доступа.</small></p>"
      "</body></html>";
  return page;
}

inline std::string get_param(esphome::web_server_idf::AsyncWebServerRequest *request, const char *name) {
  auto *p = request->getParam(name);
  if (p == nullptr)
    return "";
  return p->value();
}

inline void handle_save(esphome::web_server_idf::AsyncWebServerRequest *request) {
  std::string wifi1_ssid = get_param(request, "wifi1_ssid");
  std::string wifi1_pass = get_param(request, "wifi1_pass");
  bool wifi2_enabled = request->hasParam("wifi2_enabled");
  std::string wifi2_ssid = get_param(request, "wifi2_ssid");
  std::string wifi2_pass = get_param(request, "wifi2_pass");
  std::string mqtt_host = get_param(request, "mqtt_host");
  std::string mqtt_user = get_param(request, "mqtt_user");
  std::string mqtt_pass = get_param(request, "mqtt_pass");
  std::string ota_pass = get_param(request, "ota_pass");
  std::string web_user = get_param(request, "web_user");
  std::string web_pass = get_param(request, "web_pass");

  if (wifi1_ssid.empty() || mqtt_host.empty() || web_user.empty()) {
    request->send(400, "text/plain; charset=utf-8", "Обязательные поля не заполнены");
    return;
  }

  set_str("wifi1_ssid", wifi1_ssid);
  if (!wifi1_pass.empty())
    set_str("wifi1_pass", wifi1_pass);
  set_bool("wifi2_enabled", wifi2_enabled);
  set_str("wifi2_ssid", wifi2_ssid);
  if (!wifi2_pass.empty())
    set_str("wifi2_pass", wifi2_pass);
  set_str("mqtt_host", mqtt_host);
  set_str("mqtt_user", mqtt_user);
  if (!mqtt_pass.empty())
    set_str("mqtt_pass", mqtt_pass);
  if (!ota_pass.empty())
    set_str("ota_pass", ota_pass);
  set_str("web_user", web_user);
  if (!web_pass.empty())
    set_str("web_pass", web_pass);
  set_bool("provisioned", true);

  request->send(200, "text/html; charset=utf-8",
                "<html><body><h3>Сохранено. Перезагрузка...</h3></body></html>");

  // Give the response a moment to actually leave the TCP stack before reboot.
  esphome::delay(1500);
  esp_restart();
}

// ESPHome's ESP-IDF web server backend (esphome::web_server_idf, used whenever
// framework: esp-idf) does NOT expose the Arduino-style AsyncWebServer::on(path,
// method, lambda) API — routes are registered as small AsyncWebHandler subclasses
// instead. See esphome/components/web_server_idf/web_server_idf.h for the real API.
class ProvisionFormHandler : public esphome::web_server_idf::AsyncWebHandler {
 public:
  bool canHandle(esphome::web_server_idf::AsyncWebServerRequest *request) const override {
    char buf[esphome::web_server_idf::AsyncWebServerRequest::URL_BUF_SIZE];
    return request->method() == HTTP_GET && request->url_to(buf) == "/wbprovision";
  }
  void handleRequest(esphome::web_server_idf::AsyncWebServerRequest *request) override {
    request->send(200, "text/html; charset=utf-8", build_form_page().c_str());
  }
};

class ProvisionSaveHandler : public esphome::web_server_idf::AsyncWebHandler {
 public:
  bool canHandle(esphome::web_server_idf::AsyncWebServerRequest *request) const override {
    char buf[esphome::web_server_idf::AsyncWebServerRequest::URL_BUF_SIZE];
    return request->method() == HTTP_POST && request->url_to(buf) == "/wbprovision/save";
  }
  void handleRequest(esphome::web_server_idf::AsyncWebServerRequest *request) override { handle_save(request); }
};

// Registers the provisioning routes ("/wbprovision" GET form, "/wbprovision/save"
// POST handler) on an already-initialized WebServerBase, bypassing web_server's
// own auth (the whole point of this form is to be reachable from a factory-fresh
// device with no credentials set yet — see WebServerBase::add_handler_without_auth).
// Call once from a lambda, e.g.: wbprov::register_routes(id(ws_base));
inline void register_routes(esphome::web_server_base::WebServerBase *base) {
  static ProvisionFormHandler form_handler;
  static ProvisionSaveHandler save_handler;
  base->add_handler_without_auth(&form_handler);
  base->add_handler_without_auth(&save_handler);
}

}  // namespace wbprov
