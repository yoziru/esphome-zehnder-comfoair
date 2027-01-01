# Connecting Zehnder Comfoair Q with M5Stack Unit PoESP32 + Mini CAN Unit

This setup uses wired Ethernet with Power over Ethernet instead of Wi-Fi. The PoESP32 has no Wi-Fi antenna fitted, so the configuration for this board uses Ethernet only.

## Components

- [M5Stack Unit PoESP32 (U138)](https://docs.m5stack.com/en/unit/poesp32): ESP32-WROOM-32U, 4MB flash, IP101G Ethernet PHY (RMII), PoE IEEE 802.3af
- [M5Stack Mini CAN Unit (TJA1051T/3)](https://docs.m5stack.com/en/unit/Unit-Mini%20CAN)
- 4-pin Grove cable to connect Mini CAN with the PoESP32 (included with both units)
- 3x male-male Dupont jumper cables (for example the [24AWG 4-CORE Shielded Cable](https://docs.m5stack.com/en/accessory/cable/24awg_cable))
- A PoE switch or injector (802.3af)
- A USB-UART adapter (for example the [M5Stack ESP32 Downloader](https://docs.m5stack.com/en/accessory/esp32_downloader_kit)) for the first flash

## Power

The PoESP32 is powered by PoE and supplies 5V to the Mini CAN unit over the Grove cable. **Do not connect the 12V wire of the ventilation unit** to the Mini CAN unit's HV input in this setup: the Mini CAN unit would then also feed 5V onto the Grove port, putting two supplies in parallel. Connect only GND, CAN_L and CAN_H.

## Flashing

The PoESP32 has no USB port. For the first flash, open the case and connect the USB-UART adapter to the 6-pin download header (3V3, TXD, RXD, EN, G0, GND; TX/RX crossed). With a generic adapter, hold G0 to GND while powering up to enter the bootloader. After the first flash, updates go over the network (OTA).

Use `zehnder-comfoair-q-m5stack-poesp32.dashboard.yml` in ESPHome Device Builder, or `BOARD=m5stack-poesp32` with the CLI. In Device Builder, do not add a `wifi:` section to the device YAML.

This board is not part of the prebuilt firmware on the project website: it shares the ESP32 chip family with the M5Stack Atom Lite, and the combined installer manifest cannot tell the two apart. Build it yourself in Device Builder (Install → Manual download → Factory format) or with the CLI.

## How

1. Connect the Dupont jumper cables to the Zehnder ventilation unit (see the [AtomS3 guide](m5stack-atoms3.md) for photos), leaving the 12V (red) wire unconnected.
2. Connect the other side to the Mini CAN unit: GND, CAN_L, CAN_H.
3. Connect the Mini CAN unit with the PoESP32 using the 4-pin Grove cable.
4. Plug the PoESP32 into a PoE port.

### Connection diagram

```

|-----------------+                                    +-------------------+
|                 |     +----------------------+       |                   |
|   [ComfoAir]    |     |       [MiniCan]      |       |  [PoESP32]        |
|                 |     |     [TJA1051T/3]     | Grove |                   |
| (red)       12V x     x HV          T (TXD) o=======o GPIO16 (yellow)   |
| (black)     GND o-----o GND         R (RXD) o=======o GPIO17 (white)    |
| (white)   CAN_L o-----o CAN_L             5V o=======o 5V (from PoE)     |
| (yellow)  CAN_H o-----o CAN_H            GND o=======o GND               |
|                 |     |                      |       |                   |
|-----------------+     +----------------------+       +-------------------+
```

Tested on a ComfoAir Q450 (2025): CAN TX on GPIO16 (Grove yellow, Mini CAN `T`), RX on GPIO17 (Grove white, Mini CAN `R`).

If no values arrive, first check that the Grove plug is fully seated on both units: a loose RX wire (white) means no frames are received and every request fails with `send ... failed with error 2`.
