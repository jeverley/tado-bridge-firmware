# Security policy

## Supported versions

Only the latest release receives fixes. This is experimental firmware, verified on one bench bridge (see [`README.md`](README.md), "Status").

## Reporting a vulnerability

Report privately. Do not open a public issue. On the repository page, open the Security tab and choose "Report a vulnerability" (GitHub private vulnerability reporting).

## Scope

In scope:

- The firmware: the TLS and WebSocket session, the update path, radio pairing, and the storage records.
- The provisioning tools under `tools/`.

Out of scope:

- tanoclo itself: report to <https://github.com/tanoclo/tanoclo>.
- tado's cloud.
- The stock tado firmware.

## Never attach secrets

**Do not attach flash dumps, network keys or radio captures to a report or an issue.** A dump of a real bridge holds its network key and identity. Describe the problem, and redact keys from any log lines.

## Image trust

With a server, images are not signed. An update is trusted because it arrives over TLS from your server and matches its SHA-256 (see [`README.md`](README.md), "Status"). With no server, an update is trusted because it comes from the config page after a press of the bridge's button ([`docs/coordinator.md`](docs/coordinator.md), "Updating the bridge").

**Known risk with no server:** the config page is not encrypted. Someone who listens on the home network while it is unlocked can copy its key, and until it locks change the heating or install their own firmware. Lock the page when you are done, and use it only on a network you trust.
