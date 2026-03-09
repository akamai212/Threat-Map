#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <SPI.h>
#include <vector>
#include <algorithm>
#include <time.h>

// ------------------------------
// User configuration
// ------------------------------
const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// Optional bearer token for protected endpoints.
const char* API_BEARER_TOKEN = "";

// NTP for UTC clock used in age filtering.
const char* NTP_SERVER = "pool.ntp.org";
const long GMT_OFFSET_SECONDS = 0;
const int DAYLIGHT_OFFSET_SECONDS = 0;

// Refresh and UI timing.
constexpr uint32_t REFRESH_INTERVAL_MS = 3UL * 60UL * 1000UL; // Pull feeds every 3 minutes
constexpr uint32_t SCROLL_STEP_MS = 45;                        // Smooth pixel scrolling speed
constexpr uint16_t SCROLL_PIXELS_PER_STEP = 1;
constexpr uint16_t HEADER_HEIGHT = 30;
constexpr uint16_t FOOTER_HEIGHT = 16;
constexpr uint16_t ROW_HEIGHT = 28;
constexpr uint16_t MAX_RENDER_ROWS = 20;
constexpr uint16_t MAX_EVENTS = 64;
constexpr uint32_t MAX_EVENT_AGE_SECONDS = 60UL * 60UL;

// ------------------------------
// Feed definitions
// ------------------------------
// Expected feed shape:
// {
//   "events": [
//     {
//       "title": "...",
//       "summary": "...",
//       "source": "...",
//       "location": "...",
//       "published_utc": "2026-03-09T12:15:00Z",
//       "url": "..."
//     }
//   ]
// }
//
// You can serve this format via your own lightweight aggregator API.
enum Category : uint8_t {
  CAT_NOTAM,
  CAT_TERROR,
  CAT_MARITIME,
  CAT_GPS_SPOOFING,
  CAT_INFRASTRUCTURE,
  CAT_TRAVEL,
  CAT_COUNT
};

struct FeedConfig {
  Category category;
  const char* label;
  const char* url;
};

FeedConfig FEEDS[] = {
  {CAT_NOTAM,          "NOTAM",         "https://example.com/api/notam"},
  {CAT_TERROR,         "TERROR",        "https://example.com/api/terror"},
  {CAT_MARITIME,       "MARITIME",      "https://example.com/api/maritime"},
  {CAT_GPS_SPOOFING,   "GPS SPOOF",     "https://example.com/api/gps-spoofing"},
  {CAT_INFRASTRUCTURE, "INFRA",         "https://example.com/api/infrastructure"},
  {CAT_TRAVEL,         "TRAVEL",        "https://example.com/api/travel-advisories"}
};

struct ThreatEvent {
  Category category;
  String title;
  String summary;
  String source;
  String location;
  String url;
  time_t publishedUtc;
};

TFT_eSPI tft = TFT_eSPI();
std::vector<ThreatEvent> events;

uint32_t lastRefreshMs = 0;
uint32_t lastScrollMs = 0;
int16_t scrollOffsetPx = 0;

// ------------------------------
// Utility helpers
// ------------------------------
String categoryLabel(Category cat) {
  for (const auto& feed : FEEDS) {
    if (feed.category == cat) return String(feed.label);
  }
  return "UNK";
}

uint16_t categoryColor(Category cat) {
  switch (cat) {
    case CAT_NOTAM:          return TFT_CYAN;
    case CAT_TERROR:         return TFT_RED;
    case CAT_MARITIME:       return TFT_BLUE;
    case CAT_GPS_SPOOFING:   return TFT_MAGENTA;
    case CAT_INFRASTRUCTURE: return TFT_ORANGE;
    case CAT_TRAVEL:         return TFT_YELLOW;
    default:                 return TFT_WHITE;
  }
}

String clipText(const String& text, size_t maxLen) {
  if (text.length() <= maxLen) return text;
  return text.substring(0, maxLen - 1) + "…";
}

bool parseIso8601Utc(const String& iso, time_t& outUtc) {
  if (iso.length() < 20) return false;
  struct tm tmv = {};
  // Expected: YYYY-MM-DDTHH:MM:SSZ
  tmv.tm_year = iso.substring(0, 4).toInt() - 1900;
  tmv.tm_mon  = iso.substring(5, 7).toInt() - 1;
  tmv.tm_mday = iso.substring(8, 10).toInt();
  tmv.tm_hour = iso.substring(11, 13).toInt();
  tmv.tm_min  = iso.substring(14, 16).toInt();
  tmv.tm_sec  = iso.substring(17, 19).toInt();

  // timegm is available on ESP32 newlib.
  outUtc = timegm(&tmv);
  return outUtc > 0;
}

bool isFresh(time_t publishedUtc, time_t nowUtc) {
  if (publishedUtc <= 0 || nowUtc <= 0) return false;
  if (publishedUtc > nowUtc) return false;
  return static_cast<uint32_t>(nowUtc - publishedUtc) <= MAX_EVENT_AGE_SECONDS;
}

String ageString(time_t publishedUtc, time_t nowUtc) {
  if (publishedUtc <= 0 || nowUtc <= 0 || publishedUtc > nowUtc) return "?m";
  uint32_t ageSec = static_cast<uint32_t>(nowUtc - publishedUtc);
  uint32_t mins = ageSec / 60;
  return String(mins) + "m";
}

void drawStatus(const String& msg, uint16_t color = TFT_WHITE) {
  tft.fillRect(0, tft.height() - FOOTER_HEIGHT, tft.width(), FOOTER_HEIGHT, TFT_BLACK);
  tft.setTextColor(color, TFT_BLACK);
  tft.setTextFont(1);
  tft.setCursor(2, tft.height() - FOOTER_HEIGHT + 4);
  tft.print(clipText(msg, 45));
}

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  drawStatus("Connecting WiFi...");
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(250);
  }

  if (WiFi.status() == WL_CONNECTED) {
    drawStatus("WiFi connected: " + WiFi.localIP().toString(), TFT_GREEN);
  } else {
    drawStatus("WiFi connect failed", TFT_RED);
  }
}

void syncTime() {
  drawStatus("Syncing UTC time...");
  configTime(GMT_OFFSET_SECONDS, DAYLIGHT_OFFSET_SECONDS, NTP_SERVER);

  struct tm info;
  uint32_t start = millis();
  while (!getLocalTime(&info) && millis() - start < 10000) {
    delay(250);
  }

  if (getLocalTime(&info)) {
    drawStatus("UTC synchronized", TFT_GREEN);
  } else {
    drawStatus("Time sync failed", TFT_ORANGE);
  }
}

bool fetchFeed(const FeedConfig& feed, std::vector<ThreatEvent>& out) {
  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(8000);

  if (!http.begin(feed.url)) {
    drawStatus("HTTP begin failed: " + String(feed.label), TFT_RED);
    return false;
  }

  http.addHeader("Accept", "application/json");
  if (strlen(API_BEARER_TOKEN) > 0) {
    http.addHeader("Authorization", "Bearer " + String(API_BEARER_TOKEN));
  }

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    drawStatus(String(feed.label) + " HTTP " + String(code), TFT_ORANGE);
    http.end();
    return false;
  }

  String body = http.getString();
  http.end();

  StaticJsonDocument<1024> filter;
  filter["events"][0]["title"] = true;
  filter["events"][0]["summary"] = true;
  filter["events"][0]["source"] = true;
  filter["events"][0]["location"] = true;
  filter["events"][0]["published_utc"] = true;
  filter["events"][0]["url"] = true;

  DynamicJsonDocument doc(32 * 1024);
  DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
  if (err) {
    drawStatus(String(feed.label) + " JSON parse err", TFT_RED);
    return false;
  }

  if (!doc.containsKey("events") || !doc["events"].is<JsonArray>()) {
    drawStatus(String(feed.label) + " malformed feed", TFT_ORANGE);
    return false;
  }

  time_t nowUtc = time(nullptr);
  JsonArray arr = doc["events"].as<JsonArray>();
  for (JsonObject item : arr) {
    time_t publishedUtc = 0;
    String published = item["published_utc"] | "";
    if (!parseIso8601Utc(published, publishedUtc)) continue;
    if (!isFresh(publishedUtc, nowUtc)) continue;

    ThreatEvent ev;
    ev.category = feed.category;
    ev.title = item["title"] | "(untitled)";
    ev.summary = item["summary"] | "";
    ev.source = item["source"] | "unknown";
    ev.location = item["location"] | "";
    ev.url = item["url"] | "";
    ev.publishedUtc = publishedUtc;
    out.push_back(ev);

    if (out.size() >= MAX_EVENTS) break;
  }

  return true;
}

void refreshEvents() {
  std::vector<ThreatEvent> next;
  next.reserve(MAX_EVENTS);

  uint8_t okCount = 0;
  for (const auto& feed : FEEDS) {
    if (fetchFeed(feed, next)) {
      okCount++;
    }
    if (next.size() >= MAX_EVENTS) break;
  }

  std::sort(next.begin(), next.end(), [](const ThreatEvent& a, const ThreatEvent& b) {
    return a.publishedUtc > b.publishedUtc;
  });

  if (next.size() > MAX_EVENTS) {
    next.resize(MAX_EVENTS);
  }

  events.swap(next);
  scrollOffsetPx = 0;

  drawStatus(
    "Feeds " + String(okCount) + "/" + String(static_cast<uint8_t>(CAT_COUNT)) +
    " | Events<60m: " + String(events.size()),
    okCount > 0 ? TFT_GREEN : TFT_RED
  );
}

void drawHeader() {
  tft.fillRect(0, 0, tft.width(), HEADER_HEIGHT, TFT_DARKGREY);
  tft.setTextColor(TFT_WHITE, TFT_DARKGREY);
  tft.setTextFont(2);
  tft.setCursor(5, 6);
  tft.print("Threat Dashboard (last 60m)");

  time_t nowUtc = time(nullptr);
  struct tm* tmUtc = gmtime(&nowUtc);
  if (tmUtc) {
    char buf[16];
    strftime(buf, sizeof(buf), "%H:%M:%SZ", tmUtc);
    tft.setTextFont(1);
    tft.setCursor(tft.width() - 52, 2);
    tft.print(buf);
  }
}

void drawRows() {
  const int16_t contentTop = HEADER_HEIGHT;
  const int16_t contentHeight = tft.height() - HEADER_HEIGHT - FOOTER_HEIGHT;
  tft.fillRect(0, contentTop, tft.width(), contentHeight, TFT_BLACK);

  if (events.empty()) {
    tft.setTextColor(TFT_ORANGE, TFT_BLACK);
    tft.setTextFont(2);
    tft.setCursor(12, contentTop + 50);
    tft.print("No events in last 60m");
    tft.setTextFont(1);
    tft.setCursor(18, contentTop + 72);
    tft.print("Check feed URLs and API token.");
    return;
  }

  time_t nowUtc = time(nullptr);
  int16_t yBase = contentTop - scrollOffsetPx;

  uint16_t rowsToRender = std::min<uint16_t>(events.size(), MAX_RENDER_ROWS);
  for (uint16_t i = 0; i < rowsToRender; i++) {
    const auto& ev = events[i];
    int16_t y = yBase + (i * ROW_HEIGHT);

    if (y + ROW_HEIGHT < contentTop || y > contentTop + contentHeight) {
      continue;
    }

    uint16_t color = categoryColor(ev.category);
    tft.drawFastHLine(0, y, tft.width(), TFT_DARKGREY);

    tft.setTextFont(1);
    tft.setTextColor(color, TFT_BLACK);
    tft.setCursor(2, y + 2);
    tft.print(categoryLabel(ev.category));

    tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    tft.setCursor(68, y + 2);
    tft.print(ageString(ev.publishedUtc, nowUtc));

    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setCursor(2, y + 13);
    String line = clipText(ev.title, 36);
    tft.print(line);
  }
}

void renderDashboard() {
  drawHeader();
  drawRows();
}

void setup() {
  Serial.begin(115200);
  delay(200);

  tft.init();
  tft.setRotation(1); // Landscape for CYD 320x240
  tft.fillScreen(TFT_BLACK);

  drawStatus("Booting...");

  connectWiFi();
  syncTime();

  refreshEvents();
  renderDashboard();

  lastRefreshMs = millis();
  lastScrollMs = millis();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
  }

  uint32_t nowMs = millis();

  if (nowMs - lastRefreshMs >= REFRESH_INTERVAL_MS) {
    refreshEvents();
    renderDashboard();
    lastRefreshMs = nowMs;
    lastScrollMs = nowMs;
    return;
  }

  if (!events.empty() && nowMs - lastScrollMs >= SCROLL_STEP_MS) {
    uint16_t contentHeight = tft.height() - HEADER_HEIGHT - FOOTER_HEIGHT;
    uint16_t totalHeight = std::min<uint16_t>(events.size(), MAX_RENDER_ROWS) * ROW_HEIGHT;

    if (totalHeight > contentHeight) {
      scrollOffsetPx += SCROLL_PIXELS_PER_STEP;
      uint16_t loopHeight = totalHeight + ROW_HEIGHT;
      if (scrollOffsetPx >= loopHeight) {
        scrollOffsetPx = 0;
      }
      renderDashboard();
    }

    lastScrollMs = nowMs;
  }
}
