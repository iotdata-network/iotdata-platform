# boards

Documents, design files and vendor example code for the hardware iotdata runs on or is about to.
Vendor code is vendored without upstream git history; each vendor directory has its own `README.md`
with provenance, pins, local changes and what has actually been run.

| dir | hardware | radio | host | iotdata role | state |
|---|---|---|---|---|---|
| `ae-lora_i2c_esp32-pcb/` | our own carrier PCB (`GEN-LORA-I2C`, R01 and R02) | E22-900T22D (plugs in) | ESP32-C3 SuperMini (plugs in) | sensor | in service; described below |
| `ebyte-e22900t22-sx1262/` | Ebyte E22-900T22D / T22U | SX1262 behind Ebyte UART firmware | any UART | gateway, sensor, relay | in service; the only radio with an iotdata driver |
| `waveshare-rp2040-sx1262/` | Waveshare RP2040-LoRa | SX1262 | RP2040 on board | sensor | vendor ping-pong built, flashed, run |
| `waveshare-esp32s3-lr1121/` | Waveshare ESP32-S3-LR1121 | LR1121 | ESP32-S3 on board | sensor | vendor ping-pong built, flashed, run |

## Layout of each vendor directory

- `README.md` — links, provenance (URL, commit or sha256), pins, local changes, status.
- `assets/` — datasheets, schematics, saved vendor pages.
- everything else — the vendor code, pruned as each README states.

## Driver source: where to start for each radio

| radio | C driver in this tree | notes |
|---|---|---|
| E22 | `../include/device/d_interface_e22900t22.h`, and `iotdata-depend/e22900t22` | UART module: the SX1262 is not reachable directly. |
| SX1262 | `waveshare-rp2040-sx1262/TestCode/lib/LoRaMac-node/src/radio/sx126x/` | The LoRaMac-node driver, with Waveshare edits. Semtech's newer HAL-separated `sx126x_driver` is not in this tree. |
| LR1121 | `waveshare-esp32s3-lr1121/esp-idf/components/lr1121/lr11xx_driver/` | Semtech's driver; `lr11xx_hal.c` beside it is a working ESP-IDF HAL. |

## ae-lora_i2c_esp32-pcb (our own carrier board)

`GEN-LORA-I2C`: a small through-hole carrier that joins an **ESP32-C3 SuperMini** to an **Ebyte
E22-xxxTxxD** DIP LoRa module (SMA antenna), adds the decoupling the E22 wants, and brings I2C out on
a 4-pin header with pull-ups. It is the board the E22 sensors and the simulator transmitter are built
on: fit a real I2C sensor to the header and it is a sensor node. The pin map the firmware uses for it
is the `IOTDATA_NODE_CONFIG_CARRIER` block in `iotdata-example/include/iotdata_hardware.h`.

<table>
  <tr>
    <td width="50%"><img src="ae-lora_i2c_esp32-pcb/gen_lora_i2c-revision-2--pcb-3d.png" alt="GEN-LORA-I2C R02 render" /></td>
    <td width="50%"><img src="ae-lora_i2c_esp32-pcb/gen_lora_i2c-revision-1--assembled.jpg" alt="Assembled R01 board: ESP32-C3 + E22-900T22D" /></td>
  </tr>
  <tr>
    <td align="center"><em>R02 render</em></td>
    <td align="center"><em>Assembled R01 board</em></td>
  </tr>
</table>

Each board is marked with its revision on the silkscreen. The two revisions are different lengths.

| marking | what it has | files |
|---|---|---|
| `GEN-LORA-I2C R01-20260617` | MCU socket, E22 header, I2C header with pull-ups | `*-revision-1--design.epro`, `--assembled.jpg`, and the enclosure files below |
| `GEN-LORA-I2C R02-20261025` | the same, plus a battery connector, a 3V3 regulator and a switched battery-voltage monitor, so a 3.7 V Li-ion or LiPo cell wires straight in and its charge can be tracked; plus a 6-way expansion terminal | `*-revision-2--design.eprj2`, `--schematic.png`, `--pcb-2d.pdf`, `--pcb-3d.png`, `--pcb-gerber.zip` |

The design files are EasyEDA Pro projects. The pin assignments below are the same on both revisions.

<p align="center">
  <img src="ae-lora_i2c_esp32-pcb/gen_lora_i2c-revision-2--schematic.png" alt="GEN-LORA-I2C R02 schematic" width="90%" /><br />
  <em>R02 schematic</em>
</p>

### Connections (both revisions)

Header positions are counted **left to right with the board viewed from the top**. The revision 2
schematic numbers the same headers from the other end, so go by position or signal name.

E22 header (7-way):

| position | signal | ESP32-C3 |
|---|---|---|
| 1 | M0 | GPIO4 |
| 2 | M1 | GPIO21 |
| 3 | RXD (E22's receive) | GPIO20, the ESP32's UART TX |
| 4 | TXD (E22's transmit) | GPIO10, the ESP32's UART RX |
| 5 | AUX | GPIO7 |
| 6 | VCC | 3V3 rail |
| 7 | GND | GND |

I2C header (4-way), with 4.7 k pull-ups to 3V3 on both lines:

| position | signal | ESP32-C3 |
|---|---|---|
| 1 | SDA | GPIO5 |
| 2 | SCL | GPIO6 |
| 3 | VCC | 3V3 rail |
| 4 | GND | GND |

GPIO8 and GPIO9 (strapping pins) and the SuperMini's 5V pin are not connected on this board.

### Revision 2 additions

- **Battery connector:** 2-pin (VBAT, GND), marked `vbatt`.
- **Regulation:** a DD0403MA 3.3 V module footprint (Vi, G, Vo) takes the battery down to the 3V3 rail
  that feeds the MCU, the E22 and the I2C header. There is no charger on the board; the cell is
  charged elsewhere.
- **Battery sense:** a 330 k / 330 k divider (10 nF across the lower leg) presents half the battery
  voltage to GPIO0 (`BATT_IN`, ADC1_CH0). The divider is transistor-switched from GPIO1 (`BATT_EN`,
  active high), so it draws nothing between readings. `BATTERY_OFFSET_MV` in `iotdata_hardware.h`
  corrects for the switch's drop on a given board.
- **Expansion terminal (6-way, for pins, a connector or wires):** VCC, GND, GPIO0 (`BATT_IN`),
  GPIO1 (`BATT_EN`), GPIO2 and GPIO3. GPIO2 and GPIO3 are unused and there purely for expansion.
  If the battery-sense parts are left unpopulated, GPIO0 and GPIO1 are free on the terminal as well.
- **USB and battery together:** the SuperMini's own regulator and the DD0403MA then both drive the
  3V3 rail. This has been run on the bench without trouble; it has not been assessed as a permanent
  arrangement.

### Enclosure (R01 only)

**The enclosure was designed for the R01 board. R02 is a different length, so it may not fit, and no
R02 enclosure has been made.**

A 3D-printed vertical case (`gen_lora_i2c-revision-1--case.scad`) that stands on its short end with
the antenna pointing up. It prints in two parts: a `top` cup (closed roof carrying the SMA
pass-through, with a USB-C slot in one side wall) and a `base` foot. The board drops into the cup,
the SMA bulkhead nut clamps it to the roof, and the cup press-fits onto the base while the board's
bottom edge locates in a slot so the USB-C cable can't waggle it. The foot is an aperiodic "hat"
einstein-monotile silhouette that widens the footprint so the tall, narrow case won't topple, and a
side face carries an embossed "AE" logo. `--base-europlug.scad` is a second base: a sleeve that slips
over a Europlug-style USB charger and carries the case on top, powered by a short USB-A to USB-C lead.

<table>
  <tr>
    <td width="50%"><img src="ae-lora_i2c_esp32-pcb/gen_lora_i2c-revision-1--case-assembly.png" alt="Enclosure assembly render" /></td>
    <td width="50%"><img src="ae-lora_i2c_esp32-pcb/gen_lora_i2c-revision-1--case-section.png" alt="Enclosure section showing the board pocket" /></td>
  </tr>
  <tr>
    <td align="center"><em>Base and press-fit cup, antenna up</em></td>
    <td align="center"><em>Section: internal board pocket</em></td>
  </tr>
</table>

<p align="center">
  <img src="ae-lora_i2c_esp32-pcb/gen_lora_i2c-revision-1--case-assembled.jpg" alt="Built transmitter in its printed enclosure" width="60%" /><br />
  <em>The finished R01 transmitter, USB-C powered from a mains adapter</em>
</p>

Internal cavity 26 x 16 x 77.5 mm, outer 31 x 21 mm, 2.5 mm walls and roof, about 85 mm assembled
height; SMA pass-through 6.5 mm, USB-C slot 9.5 x 3.5 mm. Every fit dimension is a tunable at the top
of the `.scad`; expect to nudge them after a first test print. Ready-to-slice STLs are provided
(`--case-top.stl`, `--case-base.stl`); to regenerate a part:

    cd ae-lora_i2c_esp32-pcb
    openscad -o gen_lora_i2c-revision-1--case-top.stl  -D 'part="top"'  gen_lora_i2c-revision-1--case.scad
    openscad -o gen_lora_i2c-revision-1--case-base.stl -D 'part="base"' gen_lora_i2c-revision-1--case.scad
