# Ebyte E22-900T22D / E22-900T22U (SX1262 behind a UART)

- Product: https://www.cdebyte.com/products/E22-900T22D
- Manual: https://www.cdebyte.com/pdf-down.aspx?id=4217 -> `assets/E22-900T22D_UserManual.pdf` (50 pages)
- Role: gateway, sensor, relay. In service; this is the radio every current iotdata device uses.

The module is an SX1262 with Ebyte's own MCU firmware in front of it. The host sees a UART plus
M0/M1 (mode) and AUX (busy); the SX1262's SPI is not exposed, so the Semtech drivers do not apply and
the LoRa parameters behind an "air rate" setting are Ebyte's, not documented here.

No code is vendored here. The drivers live in:
- `iotdata-platform/include/device/d_interface_e22900t22.h` — the driver the node platform builds against.
- `iotdata-depend/e22900t22/` — the standalone Linux driver and MQTT bridge (`specs/` there holds the T22D v1.3, T30D and T22U manuals).

| file | fetched | sha256 |
|---|---|---|
| `assets/E22-900T22D_UserManual.pdf` | 2026-12-10 | `20c0a29c4bf3bc0ffb20ebcfb4202ecfa7db93b80be14aa6d6441f06d890336d` |
| `assets/E22-900T22D - product page.html` | 2026-12-10 | saved product page |
