# Waveshare RP2040-LoRa (RP2040 + SX1262)

- Product: https://www.waveshare.com/rp2040-lora.htm?sku=26542
- Wiki: https://www.waveshare.com/wiki/RP2040-LoRa
- Role: sensor. Vendor ping-pong built, flashed and run against the ESP32-S3-LR1121 (see `../README.md`).

Pins: SCK 14, MOSI 15, MISO 24, CS 13, RESET 23, BUSY 18, DIO1 16, ANT_SW 17 (low = transmit). 2 MB flash.

| dir | upstream | sha256 |
|---|---|---|
| `TestCode/` | https://files.waveshare.com/wiki/RP2040-LoRa/RP2040-LoRa-TestCode.zip | `560e63dc042150ffac4e5cb444bcf66f520ca03758b26986bf725f17acf282fb` |
| `rp2040-lora-code/` | https://files.waveshare.com/wiki/RP2040-LoRa/Rp2040-lora-code.zip (`otaa_temperature_led.zip` is byte-identical) | `0faa4a29069eab78d2259fc74ccd0862067993abf7a63a042442037e2660ba95` |
| `lora_basics_modem_ports/` | third-party port of Semtech LoRa Basics Modem (SWL2001) to Pico + Waveshare boards; see its `Readme.md` | not recorded |
| `assets/` | schematic, SX1261/2 datasheet, mechanical drawings, saved wiki page | |

- `TestCode/` — point-to-point ping-pong. The one to start with. Its `lib/LoRaMac-node` has Waveshare
  edits to `src/radio/sx126x/{radio.c,sx126x.c}` relative to upstream 4.5.1.
- `rp2040-lora-code/` — LoRaWAN OTAA (`otaa_temperature_led`) plus another ping-pong (hard-coded 433 MHz).
  `lib/LoRaMac-node` is stock 4.5.1. Suspect: `src/boards/rp2040/sx126x-board.c` redefines the antenna
  switch to GP22 (wiki and `board-config.h` say GP17) with inverted polarity vs `TestCode`; the pins in
  `examples/otaa_temperature_led/main.c` are for a different board; `config.h` holds placeholder keys.
- `lora_basics_modem_ports/` — not built or run here.

Local changes:
- `gpio-board.c` (both trees): cast the IRQ handler to `gpio_irq_callback_t` (GCC 14 rejects the mismatch).
- `TestCode/examples/pico-ping-pong/main.c`: `Radio.SetChannel` 865 MHz -> 868 MHz; `TX_OUTPUT_POWER` 22 -> 0 dBm.
- Pruned from both `lib/LoRaMac-node` copies (unused, ~50 MB each): every board/MCU directory under
  `src/boards` except `mcu/utilities.c`, and `src/peripherals/{atecc608a-tnglora-se,lr1110-se}`.
  Also removed the dangling `.git` gitfiles the zips ship.

Build, flash, monitor (Pico SDK 2.3.1 in `~/.pico-sdk`, Debian `gcc-arm-none-eabi`):

    make build      # -> TestCode/build/examples/pico-ping-pong/pico_ping_pong.uf2
    make flash      # 1200-baud touch -> BOOTSEL -> copy the UF2 (no picotool needed)
    make monitor    # USB CDC console

`PROJECT`, `EXAMPLE`, `NAME` and `PORT` select another example or board; see the `Makefile`.
