# Security Policy

## Supported Versions

| Version | Supported |
| ------- | --------- |
| 3.x     | Yes       |

## Reporting a Vulnerability

If you discover a security vulnerability in this firmware, please do **not** open a public issue with sensitive exploit details or credentials. Report it privately via GitHub Security Advisories or contact the maintainer at `vow132@users.noreply.github.com`.

## Security Notes for Builders

- **Never commit real API keys or Wi-Fi passwords** to this repository (including exported `ai_calc_config_backup.json` files).
- **Rotate keys immediately** if accidentally exposed in screenshots, logs, or commits.
- **Admin Portal**: Set a custom AP password and optional Admin PIN in the built-in portal (`192.168.4.1`). Saved passwords and API keys are never returned in plaintext by `/api/config`.
- **TLS Mode**: The open-source firmware uses `tlsClient.setInsecure()` by default for compatibility with self-hosted OpenAI-compatible relays. For production or untrusted networks, replace it with `tlsClient.setCACert(ROOT_CA)` in `ai_calc_pro/net_ai.h`.
- **Flash Encryption / Secure Boot**: Not enabled by default because burning ESP32-S3 eFuses is irreversible and unsuitable during active DIY development.
