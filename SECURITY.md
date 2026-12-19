# Security Policy

## Supported versions

| Version | Supported |
|---|---|
| `0.1.x` | Yes |

## Security and privacy guarantees

Seaavey LIVE handles RTMP stream keys and local media capture with the following invariants:

- Stream keys are kept strictly in memory and are **never** written to `~/.config/seaavey-live/config.ini`.
- Stream keys are redacted from UI error banners and diagnostic log output.
- No telemetry or background network calls are made outside your configured RTMP/RTMPS endpoint (or explicit invocation of `scripts/tiktok-check.sh`).

## Reporting a vulnerability

Please **do not** open public issues for security vulnerabilities, credential leaks, or sanitizer-detected memory safety bugs with exploit potential.

Instead, report vulnerabilities privately through [GitHub Security Advisories](https://github.com/seaavey/seaavey-live/security/advisories/new).

Include steps to reproduce, affected version/commit, and any relevant build configuration (Wayland/X11, encoder, distro). You can expect an acknowledgment within 7 days.
