# Bluetooth probe (`CONFIG_SP1M_BT`)

Experimental, **non-destructive** UART probe and WICED HCI-Control interface
for the SP-1's onboard Infineon **CYBT-353027-02** (CYW20706A2) Bluetooth
module.

Disabled by default so standard firmware builds (`full`, `full-midi`, `m0`,
`m1`) remain unchanged and keep the module held in reset.

## Safety

- **Never writes or erases module flash.** The CYW20706's SPI flash Static
  Section (`0xFF000000`) holds the factory `BD_ADDR` and RF calibration data
  and cannot be recovered if erased.
- When releasing reset (`bt on`), `P1.01` (nRF RTS → module CTS) is held high
  with an internal pull-up so the module boots its flash application instead of
  ROM download mode.
- `bt raw` refuses all Broadcom/Cypress vendor HCI commands (`0x01` +
  `0xFC00..0xFFFF`, including `CHIP_ERASE`, `WRITE_RAM`, `LAUNCH_RAM`,
  `DOWNLOAD_MINIDRIVER`) and WICED NVRAM / `SET_LOCAL_BDA` commands.
- Powering off the SP-1 (`off` or FUNCTION hold) re-asserts `BT_RST`.

## Hardware connection

| Signal | nRF52840 pin | Direction | Notes |
| --- | --- | --- | --- |
| `BT_RST` | `P0.10` | nRF → module | Active low; held in reset until `bt on` |
| `UART_TX` | `P1.02` | nRF → module RXD | `uart0`, 8N1, no HW flow control |
| `UART_RX` | `P1.04` | nRF ← module TXD | Internal pull-up |
| `UART_CTS` | `P1.03` | nRF ← module RTS | Input pull-up (unused) |
| `UART_RTS` | `P1.01` | nRF → module CTS | Input pull-up (prevents download mode) |
| Shared I2S | `P0.12` / `P0.11` / `P1.09` | Shared bus | Existing 48 kHz 24-bit stereo mix output |

## Building

```sh
SP1M_BT=1 scripts/build.sh full
```

Output: `build-full-bt/zephyr/zephyr.bin` (flash via the Solderless updater or
`dfu` command as usual).

## Probing the module over the USB serial console

1. Flash `build-full-bt/zephyr/zephyr.bin` and open the SP-1 USB CDC serial
   console.
2. Release the module from reset and query it at the default 115200 baud:
   ```text
   bt on
   bt ver
   bt bda
   bt ping
   bt status
   ```
   If the stock WICED application is present at 115200 baud, you should see
   `[bt] DEVICE_STARTED`, `[bt] VERSION ... groups: ...`, and
   `[bt] LOCAL_BDA ...`.
3. If `bt status` shows `rx=0` or `junk > 0` (no valid frames), inspect raw
   bytes with `bt dump`, then try other common CYW20706 UART baud rates:
   ```text
   bt baud 1000000
   bt on
   bt ver
   bt bda
   ```
   (Also try `bt baud 3000000` if `1000000` still yields junk.)
4. If `VERSION` reports `AUDIO_SRC(0x05)` (or you want to test A2DP source
   directly), put a Bluetooth headphone/speaker into pairing mode and run:
   ```text
   bt scan
   ```
   Wait for `[bt] FOUND AA:BB:CC:DD:EE:FF ... name=...`, then stop scanning and
   connect using the shared I2S bus (or `sine` for a built-in test tone):
   ```text
   bt stopscan
   bt connect AA:BB:CC:DD:EE:FF i2s
   ```
   Once `[bt] AUDIO_CONNECTED handle=0x....` appears, start streaming 48 kHz
   stereo:
   ```text
   bt start 48
   ```
   To stop or disconnect:
   ```text
   bt stop
   bt disc
   bt off
   ```

## Everyday operation (standalone, no PC console needed)

- **Toggle Bluetooth / reconnect**: hold **`VOL+` and `VOL-`** together for
  **0.3 – 1.8 s** and release.
  - When off: powers on the module, pushes the saved Link Key (`NVRAM_DATA`)
    back to the module, reconnects the saved headset over I2S, and
    automatically starts 48 kHz stereo A2DP streaming. If no headset has been
    paired yet, it starts pairing scan automatically.
  - When on: disconnects and holds the module in reset to save power.
- **Pair a new headset**: hold **`VOL+` and `VOL-`** together for **≥ 1.8 s**.
  The module scans for nearby audio devices (filtering by BR/EDR Class of
  Device so laptops/monitors are ignored), connects the first headset found,
  saves its address and Link Key in NVS (only when USB audio is idle or on
  power-off), and starts streaming automatically.
- **Boot auto-reconnect**: if Bluetooth was left on, SP-Mix automatically
  reconnects the last paired headset on the next power-up (up to 3 attempts).
- **Output priority (Bluetooth > 3.5mm headphones > onboard speaker)**: while
  a Bluetooth headset is connected, both the 3.5mm headphone output (via
  CS42L42 mute, keeping I2S clocks running) and the onboard speaker (unless
  forced on with `spk on`) are muted automatically, and restored when Bluetooth
  disconnects.
- **LED feedback** (playback LEDs 5–8):
  - Fast chase: pairing scan in progress
  - Slow blink (right two LEDs): reconnecting / connecting
  - Brief flash (1.2 s): headset connected

## Console command reference

| Command | Description |
| --- | --- |
| `bt on` / `bt off` | Release / assert `BT_RST` (`P0.10`) |
| `bt toggle` | Same as short `VOL+`+`VOL-` (toggle / reconnect saved peer) |
| `bt auto` | Same as long `VOL+`+`VOL-` (auto-scan & pair audio device) |
| `bt forget` | Clear saved headset address and NVRAM Link Key |
| `bt status` | Show power/state, baud, counters, audio handle, saved peer |
| `bt baud <rate>` | Change `uart0` baud rate (`9600..1000000`, default `115200`) |
| `bt ver` | Send `HCI_CONTROL_MISC_COMMAND_GET_VERSION` (`0xFF02`) |
| `bt ping` | Send `HCI_CONTROL_MISC_COMMAND_PING` (`0xFF01`) |
| `bt bda` | Send `HCI_CONTROL_COMMAND_READ_LOCAL_BDA` (`0x000F`) |
| `bt scan` / `bt stopscan` | Start / stop BR/EDR inquiry (`0x0007`) |
| `bt vis <0\|1> [0\|1]` | Set discoverable / connectable (`0x0008`) |
| `bt pair <0\|1>` | Set pairing mode (`0x0009`) |
| `bt connect <bda> [i2s\|uart\|sine]` | A2DP source connect (`0x0501`, default `i2s`) |
| `bt start [48\|44\|32\|16]` | A2DP source start stereo (`0x0503`, default `48`) |
| `bt stop` | A2DP source stop (`0x0504`) |
| `bt disc` | A2DP source disconnect (`0x0502`) |
| `bt raw <hex>` | Send raw hex bytes (flash/download/NVRAM writes blocked) |
| `bt dump` | Hex dump of the last 128 raw UART bytes received |
