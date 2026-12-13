#include "weather.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "style.h"

namespace weather {
namespace {

SemaphoreHandle_t lock = nullptr;
Data cur;
float LAT = 45.4642f, LON = 9.19f;
const char *CITY = "Milan";
volatile bool kick = true;
bool demoOn = false;

bool fetch() {
  char url[320];
  snprintf(url, sizeof url,
           "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,apparent_temperature,weather_code,is_day"
           "&daily=temperature_2m_max,temperature_2m_min,precipitation_probability_max"
           "&timezone=auto&forecast_days=1",
           LAT, LON);
  HTTPClient http;
  http.setTimeout(8000);
  http.useHTTP10(true);
  if (!http.begin(url)) return false;
  const int code = http.GET();
  if (code != 200) {
    Serial.printf("weather: http %d\n", code);
    http.end();
    return false;
  }
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, http.getStream());
  http.end();
  if (err) {
    Serial.printf("weather: json %s\n", err.c_str());
    return false;
  }
  Data d;
  d.ok = true;
  d.temp = doc["current"]["temperature_2m"] | 0.0f;
  d.feels = doc["current"]["apparent_temperature"] | d.temp;
  d.code = doc["current"]["weather_code"] | 0;
  d.day = (doc["current"]["is_day"] | 1) == 1;
  d.tmax = doc["daily"]["temperature_2m_max"][0] | d.temp;
  d.tmin = doc["daily"]["temperature_2m_min"][0] | d.temp;
  d.rainPct = doc["daily"]["precipitation_probability_max"][0] | 0;
  xSemaphoreTake(lock, portMAX_DELAY);
  d.version = cur.version + 1;
  if (demoOn) { d.code = cur.code; d.day = cur.day; }
  cur = d;
  xSemaphoreGive(lock);
  Serial.printf("weather: %.1f C, code %d, %s\n", d.temp, d.code, words(d.code));
  return true;
}

void task(void *) {
  uint32_t next = 0;
  for (;;) {
    if (WiFi.status() == WL_CONNECTED && (kick || millis() >= next)) {
      kick = false;
      next = millis() + (fetch() ? 15 * 60 * 1000UL : 60 * 1000UL);
    }
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

constexpr uint16_t SUN = style::rgb565(255, 200, 80), MOON = style::rgb565(245, 235, 210),
                   CLOUD = style::rgb565(225, 232, 245), CLOUD_DARK = style::rgb565(160, 172, 195),
                   DROP = style::IRIS, BOLT = style::rgb565(255, 214, 90);

constexpr float ORB_LIFT = 10;

void sun(LGFX_Sprite &s, float cx, float cy, float r, uint32_t t) {
  const float spin = t * 0.00012f;
  for (int i = 0; i < 8; i++) {
    const float a = spin + i * (float)M_PI / 4;
    s.drawWideLine(style::ri(cx + cosf(a) * r * 1.45f), style::ri(cy + sinf(a) * r * 1.45f),
                   style::ri(cx + cosf(a) * r * 1.85f), style::ri(cy + sinf(a) * r * 1.85f), r * 0.14f, SUN);
  }
  s.fillSmoothCircle(style::ri(cx), style::ri(cy), style::ri(r * 1.15f), SUN);
}

void moon(LGFX_Sprite &s, float cx, float cy, float r) {
  s.fillSmoothCircle(style::ri(cx), style::ri(cy), style::ri(r * 1.2f), MOON);
  s.fillSmoothCircle(style::ri(cx + r * 0.6f), style::ri(cy - r * 0.45f), style::ri(r), TFT_BLACK);
}

constexpr uint16_t CLOUD_TOP = style::rgb565(238, 242, 250), CLOUD_SHADE = style::rgb565(176, 190, 218);
void cloudShape(LGFX_Sprite &s, float cx, float cy, float u, float shrink, uint16_t c) {
  auto circ = [&](float x, float y, float r) {
    s.fillSmoothCircle(style::ri(cx + x * u), style::ri(cy + y * u), style::ri(r * u - shrink), c);
  };
  circ(-21, -1, 17);
  circ(3, -13, 24);
  circ(23, -1, 16);
  s.fillSmoothRoundRect(style::ri(cx - 40 * u + shrink), style::ri(cy - 4 * u + shrink), style::ri(80 * u - 2 * shrink),
                        style::ri(24 * u - 2 * shrink), style::ri(12 * u - shrink), c);
}
void cloud(LGFX_Sprite &s, float cx, float cy, float w, uint16_t) {
  const float u = w / 100;
  cloudShape(s, cx, cy, u, 0, CLOUD_SHADE);
  cloudShape(s, cx, cy - 3.5f * u, u, 1.5f * u, CLOUD_TOP);
}

}

void begin(float lat, float lon, const char *c) {
  LAT = lat;
  LON = lon;
  CITY = c;
  lock = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(task, "weather", 8192, nullptr, 1, nullptr, 0);
}

bool get(Data &d) {
  if (!lock) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  d = cur;
  xSemaphoreGive(lock);
  return d.ok;
}

void refreshNow() { kick = true; }

void demo(int code, bool day) {
  xSemaphoreTake(lock, portMAX_DELAY);
  demoOn = true;
  if (!cur.ok) { cur.ok = true; cur.temp = 18; cur.tmin = 12; cur.tmax = 21; }
  cur.code = code;
  cur.day = day;
  cur.version++;
  xSemaphoreGive(lock);
}

void demoOff() {
  demoOn = false;
  kick = true;
}

void eyeSpot(int c, bool day, float cx, float cy, float size, float &ex, float &ey, float &r, float &dx) {
  const float u = size / 100;
  r = 7.5f * u;
  dx = 10 * u;
  const bool falling = (c >= 51 && c <= 67) || (c >= 71 && c <= 86) || c >= 95;
  if (c <= 1) {
    ex = day ? cx : cx - 9 * u;
    ey = (day ? cy : cy + 4 * u) - ORB_LIFT * u;
    if (!day) { r = 6.5f * u; dx = 8.5f * u; }
  } else if (c == 2) {
    ex = cx - 4 * u;
    ey = cy + 14 * u;
  } else if (c == 45 || c == 48) {
    ex = cx;
    ey = cy - 10 * u;
  } else {
    ex = cx + 2 * u;
    ey = (falling ? cy - 14 * u : cy) + 4 * u;
  }
}
const char *city() { return CITY; }

const char *words(int c) {
  if (c == 0) return "Clear";
  if (c == 1) return "Mostly clear";
  if (c == 2) return "Partly cloudy";
  if (c == 3) return "Cloudy";
  if (c == 45 || c == 48) return "Foggy";
  if (c >= 51 && c <= 57) return "Drizzle";
  if (c >= 61 && c <= 67) return "Rain";
  if (c >= 71 && c <= 77) return "Snow";
  if (c >= 80 && c <= 82) return "Showers";
  if (c == 85 || c == 86) return "Snow showers";
  if (c >= 95) return "Thunderstorm";
  return "Weather";
}

bool animated(int c) { return c >= 51; }

void drawIcon(LGFX_Sprite &s, float cx, float cy, float size, int c, bool day, uint32_t t) {
  const float u = size / 100;
  const bool rain = (c >= 51 && c <= 67) || (c >= 80 && c <= 82), snow = (c >= 71 && c <= 77) || c == 85 || c == 86;
  const bool storm = c >= 95, fog = c == 45 || c == 48;
  if (c <= 1) {
    if (day) sun(s, cx, cy - ORB_LIFT * u, 24 * u, t);
    else moon(s, cx, cy - ORB_LIFT * u, 26 * u);
    return;
  }
  if (c == 2) {
    if (day) sun(s, cx + 18 * u, cy - 16 * u, 17 * u, t);
    else moon(s, cx + 18 * u, cy - 16 * u, 18 * u);
    cloud(s, cx - 6 * u, cy + 8 * u, 86 * u, CLOUD);
    return;
  }
  if (fog) {
    for (int i = 0; i < 3; i++) {
      const float drift = sinf(t * 0.0006f + i * 2.1f) * 6 * u;
      s.fillSmoothRoundRect(style::ri(cx - 40 * u + drift + (i == 1 ? 8 * u : 0)), style::ri(cy - 30 * u + i * 26 * u + (i ? 4 * u : 0)),
                            style::ri(72 * u), style::ri(10 * u), style::ri(5 * u), CLOUD_SHADE);
    }
    return;
  }
  const float top = rain || snow || storm ? cy - 14 * u : cy;
  if (rain || snow) {
    for (int i = 0; i < 5; i++) {
      const float x = cx - 32 * u + i * 16 * u;
      const float p = fmodf(t * (snow ? 0.0004f : 0.0011f) + i * 0.37f, 1.0f);
      const float y = top + 18 * u + p * 28 * u;
      const float fade = p < 0.8f ? 1 : (1 - p) / 0.2f;
      if (snow) s.fillSmoothCircle(style::ri(x + sinf(p * 6 + i) * 3 * u), style::ri(y), style::ri(3.6f * u * fade + 0.5f), style::WARM_WHITE);
      else s.drawWideLine(style::ri(x), style::ri(y), style::ri(x - 4 * u), style::ri(y + 10 * u * fade), 2.4f * u, DROP);
    }
  }
  if (storm) {
    const bool flash = (t / 90) % 40 < 2;
    const uint16_t bc = flash ? style::WARM_WHITE : BOLT;
    s.fillTriangle(style::ri(cx + 2 * u), style::ri(top + 14 * u), style::ri(cx - 14 * u), style::ri(top + 42 * u),
                   style::ri(cx), style::ri(top + 40 * u), bc);
    s.fillTriangle(style::ri(cx), style::ri(top + 36 * u), style::ri(cx + 12 * u), style::ri(top + 36 * u),
                   style::ri(cx - 6 * u), style::ri(top + 54 * u), bc);
  }
  cloud(s, cx, top, 100 * u, CLOUD);
}

}
