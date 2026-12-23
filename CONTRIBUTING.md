# Contributing

Thank you for contributing to the AI Vision Scientific Calculator firmware!

## Project Structure

- `ai_calc_pro/ai_calc_pro.ino` — Main entry, mode state machine, watchdog, button events.
- `ai_calc_pro/config.h` — Hardware pinout, camera tuning, prompt presets, shared types.
- `ai_calc_pro/storage.h` — NVS persistence, runtime log ring buffer, history buffer.
- `ai_calc_pro/battery.h` — `GPIO3` ADC1 battery voltage monitoring & LiPo lookup table.
- `ai_calc_pro/camera_hal.h` — OV3660 camera initialization & anti-shake 2-frame capture.
- `ai_calc_pro/net_ai.h` — Multi-Wi-Fi failover, chunked HTTPS/HTTP client, `/v1/models` fetcher.
- `ai_calc_pro/admin_portal.h` — Captive Portal, mobile Web UI, REST endpoints, OTA upload.

## Guidelines

1. Keep the core `ai_calc_pro` sketch **zero external-library dependency** where practical so beginners can compile immediately in Arduino IDE.
2. **Never use the JS `function` keyword** inside `R"rawliteral(...)"` blocks in `.ino`/`.h` files — Arduino's `ctags` preprocessor may misinterpret them as C++ prototypes. Use arrow functions (`window.fn = () => {}`).
3. Ensure every pull request passes the GitHub Actions Arduino compile workflow (`.github/workflows/build.yml`).
4. Do not commit personal API keys, Wi-Fi credentials, or `config_backup.json`.
