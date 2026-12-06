# CAN interface

This page describes the classical CAN interface used by this project to talk to
a Zehnder ComfoAir Q ventilation unit. It consolidates the bus settings that are
already implicit in the shipped YAML and component code, and explains the
frame-level PDO and RMI protocol those settings depend on.

The normal telemetry and control path is the scope here. Firmware update and
flashing are separate and are not covered by an operating procedure.

## Scope and compatibility

- The bus is classical CAN with 0 to 8 data bytes per frame. This project does
  not use CAN FD.
- The documented normal traffic uses 50 kbit/s nominal.
- The reference validation for this page is one ESP32-C3 with Ethernet against a
  ComfoAir Q running ventilation application R1.10.0. Other boards, transceivers,
  unit variants and firmware versions may behave differently.
- This page does not list PDO numbers, data types or engineering meanings. Those
  are separate endpoint contracts; see [References](#references).
- No bootloader-entry, firmware-transfer or flash-write sequence is provided
  here.

Some of the settings below are already present in the project. The guide is not
claiming that 50 kbit/s or extended-ID handling were previously missing; it
brings the implicit configuration together with the protocol explanation.

## Physical connection and power

A CAN controller alone is not a bus interface. The ESP32 side is 3.3 V logic and
needs a CAN transceiver to drive the differential CAN_H and CAN_L pair. The
transceiver translates the controller's logic levels to the differential bus.
An ordinary transceiver module is not necessarily galvanically isolated.

The ventilation unit's service connection provides CAN_H, CAN_L, a 12 V pair and
ground. The 12 V pair powers an external module; it is not logic supply. Do not
connect 12 V to a 3.3 V pin. Use a common ground reference between the module and
the unit, and follow the board guide for your hardware:

- [Olimex ESP32-EVB](esp32-evb.md)
- [M5Stack AtomS3 Lite with Mini CAN Unit](m5stack-atoms3.md)

The exact connector, wire colours and board pins belong in those board guides,
not in this bus-level page.

## Bit rate and bit timing

Use 50 kbit/s nominal for this project. Do not copy a bit rate from a different
guide, a different ventilation product or an older build. A rate mismatch
usually shows up as bus errors or as no usable frames rather than as clean but
wrong data.

Every node on the segment must use the same nominal bit rate. The project does
not demand identical bit-timing details such as sample point or SJW across
controllers. Controllers from different vendors can interoperate within
tolerance while their internal timing registers differ. The project does not
publish a universal timing-register or sample-point value. If you change timing
settings, verify them on your own hardware.

## Frame format, identifiers and filtering

Classical CAN has two identifier formats:

- Standard 11-bit identifiers, `0x000` to `0x7FF`.
- Extended 29-bit identifiers, `0x00000000` to `0x1FFFFFFF`.

Standard and extended identifiers are different address spaces. Standard `0x123`
and extended `0x123` are not the same frame. In ESPHome, `use_extended_id`
selects the frame format; it is not a bit inside the numeric identifier.

The remote transmission request (RTR) flag is separate from the identifier. An
RTR frame uses the same ID format but carries no data payload. In ESPHome it is
the separate `remote_transmission_request` field. Do not encode RTR as an
identifier bit and do not treat an RTR frame as a normal data frame.

The normal receive path in this project accepts the extended traffic and applies
matching in `on_frame` software callbacks. The shipped package uses a broad
first trigger (`can_id_mask: 0`) to log every extended frame, and a second
trigger to match the PDO class. The project's normal matching is done in these
software callbacks; the broad first trigger is not a narrow per-PDO hardware
filter. If you add your own triggers, check the node bits and the identifier
shape in the callback as well as the configured ID and mask.

Standard frames are not matched by the project's extended-only normal triggers.
A standard-ID feature, if you add one, needs its own trigger with
`use_extended_id: false`.

### Illustrative receive configuration

The following is a generic receive-only example, not a copy of a specific board
configuration. It shows 50 kbit/s, extended normal traffic and a separate
standard-ID trigger. Replace the pin substitutions with the values from your
board guide. This snippet is illustrative. It passed an ESPHome
schema/code-generation check, but that is not a full firmware build or a physical
test; compile it in your own configuration before use.

This example has no application transmit action, but normal CAN mode still
acknowledges valid bus frames. It is not a silent/listen-only sniffer.

```yaml
canbus:
  - platform: esp32_can
    id: comfoair_can
    tx_pin: ${can_tx_pin}
    rx_pin: ${can_rx_pin}
    bit_rate: 50kbps
    use_extended_id: true
    can_id: 0 # required by the platform; receive matching is below
    on_frame:
      # Illustrative extended control/RMI class. Use the project's own
      # matching when you need node- and PDO-specific handling.
      - can_id: 0x1F000000
        can_id_mask: 0x1FF80000
        use_extended_id: true
        then:
          - logger.log: "extended control frame"

      # Separate standard-ID example; extended triggers do not match this.
      - can_id: 0x7E0
        use_extended_id: false
        then:
          - logger.log: "standard firmware-transfer frame"
```

No `!secret` values are needed for the CAN bus itself. Wi-Fi, API and OTA
secrets belong in the main device configuration, not in this bus example.

### Normal configuration already sets the bus

The component's code generation sets the parent CAN bus to extended identifiers
and 50 kbit/s, and the shipped `packages/canbus.yml` declares the same settings.
If normal telemetry and control already work on your unit, no transmit-side
change is needed for this project. If you add custom `on_frame` triggers, set
`use_extended_id: true` to match the normal extended traffic.

## PDO frames

Normal process data objects (PDOs) are broadcast frames with a logical wire
identifier of the form:

```text
wire_id = (pdo << 14) | 0x40 | node
```

- `node` is the 6-bit node address in the low bits.
- `0x40` is a fixed marker bit.
- The PDO number occupies the upper bits; `wire_id >> 14` gives the PDO number.

PDO identifiers are logical protocol identifiers, not endpoint types. The
payload layout, signedness and byte order are per endpoint contract. Do not
assume that one payload is little-endian because another endpoint is, and do not
guess an endpoint's type or meaning from its payload length. This page does not
add an endpoint inventory or a type mapping.

## RMI frames

Remote method invocation (RMI) traffic uses the extended base `0x1F000000` plus
the fields below:

| Bits | Field | Meaning |
|---|---|---|
| 0-5 | source | source node address |
| 6-11 | destination | destination node address |
| 12-13 | counter | 2-bit transport field; this project's request encoder uses zero |
| 14 | multi | message is fragmented over multiple CAN frames |
| 15 | error | response reports an error |
| 16 | request | frame is a request rather than a response |
| 17-18 | sequence | 2-bit sequence number, repeated across a fragmented message |

The exact RMI command bodies and error codes are endpoint-specific. Use the
public RMI reference in [References](#references) for those, and do not treat the
fields above as a complete command grammar.

### Unfragmented and fragmented messages

A message of 8 bytes or less is sent in one frame: the CAN data field is the RMI
data and `multi` is 0.

A message longer than 8 bytes is split into 7-byte chunks. Each CAN data field
starts with an index byte followed by up to seven message bytes. The index starts
at 0 and increments for each fragment; the last fragment has `0x80` added to its
index byte.

```text
frame data = [index | (0x80 if final)] [up to 7 message bytes]
```

When receiving, require contiguous indexes starting at 0 and the final bit on
the last fragment. Keep the `error` bit and the counter and sequence fields; a
message is not a successful response merely because its length or reassembled
size looks plausible. Match response fields against the request that is being
answered.

## Checksums and error reporting

Classical CAN frames carry a hardware CRC generated and checked by the CAN
controllers. This is not a software checksum field that an application adds to
the payload. The normal PDO and RMI framing documented here does not add another
CRC on top of the frame CRC.

Do not generalize that into a claim that every command body or every
firmware-transfer payload has no additional integrity field. Command-specific
formats and firmware-transfer layers can carry their own checks. Use the CAN
controller's error counters and the interface statistics as diagnostics, and do
not discard the RMI error indicator when reassembling a message.

## Standard-ID firmware-transfer traffic

Standard 11-bit IDs `0x7E0` and `0x7E1` carry firmware-transfer traffic and are
handled separately from normal PDO and RMI communication. They are not part of
normal telemetry or ventilation control.

The use of these IDs for firmware transfer does not prove that no other standard
ID is used by a later device or firmware version. Treat standard-ID support as a
separate receive/filter question.

Firmware transfer and flashing are out of scope here and no write sequence is
provided. A metadata query is not a flashing procedure. Keep the normal CAN
interface and the firmware-update path separate when designing a receiver. No
ventilation firmware flash, erase, write, protection or descriptor action
occurred in the validation below.

## What has been validated

On the reference setup used for this documentation (ESP32-C3 with Ethernet,
ComfoAir Q running ventilation application R1.10.0, ESPHome 2026.11.1, host
`aioesphomeapi` 46.25.1), the CAN interface supported a complete application-block
read:

- A normal version GET succeeded at 50 kbit/s.
- A firmware-update (FUP) metadata query returned a reply.
- The complete application block 0 was captured: 533236 bytes, reported
  allocation 647168, version word `0xc0102800`, stored CRC `4b3b932a`.
- The read completed 521 RAM windows (520 full 1024-byte windows plus a final
  756-byte window), 66655 CAN data frames (last frame 4 bytes), and a ReadEnd
  acknowledgement. The host verified the exact length and CRC; an independent
  byte-table CRC implementation also produced `4b3b932a`.
- SHA-256:
  `6a1d1ed1ad26778ec6db6ca6a814c5762ee60e540e0defd6b00c63025ba99ad7`.
- Start and end CAN counters were zero: bus-off, TX/RX error, TX failed, RX
  missed, RX overrun and bus error.
- The complete read used explicit existing-service mode: no additional entry or
  reset was sent during the full read. A prior normal version GET and one entry
  request were used earlier; the optional armed entry path was not separately
  rerun end to end. The frame contract supports it, but this capture did not use
  that flag.
- After the CRC was independently confirmed, the previous normal ESP32 image was
  restored. The owner manually power-cycled the ventilation unit and reported
  normal operation.

This is a complete **application block 0** capture. It is not a full-chip,
bootloader, TEXT/resources, configuration, factory or SPI image, and it is not a
recovery backup. Manual return/recovery worked in this trial, not as a universal
harmlessness or recovery guarantee.

The generic CAN receive snippet above passed an ESPHome schema/code-generation
check; it was not a full firmware build or physical test. The reference physical
validation used Ethernet; Wi-Fi was not part of that validation. This is one
tested board, transceiver and firmware combination; it is not a guarantee for
every setup.

## Troubleshooting

| Symptom | Check |
|---|---|
| No frames at all | 50 kbit/s on both ends, transceiver power, CAN_H/CAN_L wiring, common ground, and the board's TX/RX pins. |
| Frames look like the wrong address | Standard `0x123` and extended `0x123` are different; check `use_extended_id` and the `can_id_mask`. |
| Only some expected frames arrive | The project's normal triggers are extended-only; add a separate standard-ID trigger if you need `0x7E0`/`0x7E1`. |
| Only RTR frames appear | RTR is a separate flag and carries no payload; check `remote_transmission_request` in your trigger. |
| Bus errors or drop counters | Recheck bit rate, wiring, termination and common ground before changing protocol handling. |
| Home Assistant update does not change the ventilation firmware | ESPHome OTA updates the ESP32 running this project only. It does not flash the ventilation controller. |
| A ventilation firmware update does not work | That path is out of scope here and was not tested; no write procedure is provided. |

## References

- [ComfoControl Protocol](https://github.com/michaelarnauts/aiocomfoconnect/blob/master/docs/PROTOCOL.md)
- [RMI Protocol](https://github.com/michaelarnauts/aiocomfoconnect/blob/master/docs/PROTOCOL-RMI.md)
- [PDO Protocol](https://github.com/michaelarnauts/aiocomfoconnect/blob/master/docs/PROTOCOL-PDO.md)
- [ESPHome CAN bus](https://esphome.io/components/canbus.html)
- [ESPHome ESP32 CAN platform](https://esphome.io/components/canbus/esp32_can.html)
- [Olimex ESP32-EVB board guide](esp32-evb.md)
- [M5Stack AtomS3 Lite board guide](m5stack-atoms3.md)
- [Project README](../README.md)

The public protocol notes are community documentation and can be
version-dependent. Where they differ from this project's settings, use the
50 kbit/s configuration and the frame handling described here for this project.
