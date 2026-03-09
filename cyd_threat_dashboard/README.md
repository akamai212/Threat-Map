# CYD Threat Dashboard (ESP32 / Arduino)

A simple autoscrolling world-events threat dashboard for the **Cheap Yellow Display (CYD)**.

## What it does

- Uses Wi-Fi + HTTP to pull normalized JSON event feeds.
- Keeps **only events from the last 60 minutes**.
- Covers categories:
  - NOTAM
  - Terror
  - Maritime
  - GPS Spoofing
  - Infrastructure (e.g., blackouts)
  - Travel advisories
- Sorts newest first and autoscrolls rows on the TFT display.

## Hardware / software assumptions

- ESP32-based CYD (typically 320x240 ILI9341 with XPT2046 touch).
- Arduino IDE with board support for ESP32.
- Libraries:
  - `TFT_eSPI`
  - `ArduinoJson`

> Note: `TFT_eSPI` must be configured for your CYD pinout in `User_Setup.h` (or selected setup file).

## Feed format expected by the sketch

Each category URL should return:

```json
{
  "events": [
    {
      "title": "Brief headline",
      "summary": "Optional details",
      "source": "Feed/provider",
      "location": "Optional location",
      "published_utc": "2026-03-09T12:15:00Z",
      "url": "https://example.org/event"
    }
  ]
}
```

The sketch filters out any event older than 60 minutes based on `published_utc`.

## Setup

1. Open `cyd_threat_dashboard.ino` in Arduino IDE.
2. Set:
   - `WIFI_SSID`
   - `WIFI_PASSWORD`
   - `API_BEARER_TOKEN` (if needed)
3. Replace the placeholder feed URLs in `FEEDS[]` with your real endpoints.
4. Build/upload to the CYD.

## Notes

- Refresh interval is 3 minutes (`REFRESH_INTERVAL_MS`).
- Scroll behavior is controlled by `SCROLL_STEP_MS` and `SCROLL_PIXELS_PER_STEP`.
- If no fresh data is available, the screen shows "No events in last 60m".
