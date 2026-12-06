# Firmware readout (application block only)

> **Status: diagnostic read-only tool. Application block 0 only.**
>
> A complete application-block capture has been performed and independently
> verified on the reference setup. This is not a full-chip image and not a
> recovery backup. Manual return/recovery worked in this trial, not as a
> universal guarantee.

This page describes the temporary ESP32 readout image and the host collector in
`tools/firmware_readout.py`. The tool reads the ventilation application block
through the existing ESPHome CAN bridge. It is not a full-chip backup, a
firmware-update tool or a flashing procedure.

## Scope

- Read **application block 0 only**.
- Application size must be at least 12 bytes, 4-byte aligned, and no larger than
  the block allocation, with the allocation capped at 1 MiB.
- The reader does not read the SPI flash, TEXT/resources, configuration blocks,
  factory data, the bootloader or unused tails. It is **not** a full recovery
  backup.
- The reader does not erase, program, verify with the unit's verify opcode,
  send a FUP reset, or write descriptors/protection. Optional armed application
  boot entry does reset the ventilation controller, as described below.
- The API exposes only the fixed actions listed below. There is no arbitrary CAN
  transmit, arbitrary block selection or arbitrary register-read API.
- The host collector never uploads files.

The normal climate, fan, sensor-polling and control packages are not part of this
temporary image. The normal ESP32 image and its configuration must be kept
separately so they can be restored after the readout.

## What a successful read means

A completed read produces a private application-block file plus a manifest. The
collector:

1. Reads the application metadata and checks the size/allocation bounds and
   4-byte alignment.
2. Checks that the first metadata window agrees with the metadata for size,
   version and stored CRC.
3. Receives 1024-byte RAM windows from the device.
4. Exports every 128-byte part of each window twice and compares the copies.
5. Writes and `fsync`s the private file before advancing to the next window.
6. Requires the exact total length and a complete ReadEnd acknowledgement.
7. Computes the word-oriented block CRC-32 (polynomial `0x04C11DB7`, initial
   `0xFFFFFFFF`, no final XOR, with the stored block-CRC word at byte offset 8
   treated as zero) and compares it with the stored CRC from metadata.
8. Computes SHA-256 and records the version, size, CRC and SHA-256 in
   `manifest.json`.

The resulting file is the application block, not a full flash image. It cannot
restore a damaged bootloader, configuration, factory data or SPI flash.

## Safety model and preconditions

This is an operator-supervised diagnostic, not a hands-off service.

- The ESPHome native API is protected by its encryption key. The collector needs
  `ESPHOME_API_KEY`; `ESPHOME_API_PASSWORD` is optional if your API uses a
  password.
- Arming is a **software gate**, not a physical interlock. It does not prevent
  another controller from transmitting. The real safeguards are operator
  presence, an idle bus and explicit node choices.
- Keep other CAN controllers and test tools idle for the whole readout.
- Do not run the LAN C firmware updater or another firmware-transfer tool at the
  same time.
- Use only an operator-confirmed bridge name and MAC, and explicit target and
  source nodes. Do not accept a discovered name or guessed node for a CAN action.
- The target node is the ventilation controller. The source node must be a node
  ID that is unused/reserved on your bus; do not reuse another controller's
  address.
- The readout image replaces the ESP32 firmware temporarily. It does not flash
  the ventilation controller.
- There is no automatic rollback or restoration. Restore the previous ESP32
  image only after a complete application capture has been verified.

## Read modes

There are two ways to reach the read service. They are intentionally separate.

### Existing service

Use this only when the ventilation unit is already in the read service through a
separately approved procedure. In this mode the collector sends **no entry and no
reset command**. It waits, then requests metadata and starts the read.

Do not assume the service is present because the ESP32 is connected. If the unit
is running the normal ventilation application, existing-service mode will not
create a read service by itself.

The successful reference full read used this mode. No entry or reset was sent
during the full read.

### Armed remote entry

This mode is optional and is an explicit operator action.

The collector first performs a normal application version GET (an RMI property
GET). If that succeeds, the operator must type the confirmation phrase. The
collector then arms a short software window and sends the application boot-entry
command: object 1, command `0x80`, subindex 1.

The boot-entry command is a **reset into the bootloader**, so it interrupts
normal ventilation control. It is separate from the FUP read opcodes 7, 8 and 9.
The version GET and the boot-entry command are application/RMI operations; the
read itself uses FUP opcodes 7, 8 and 9.

`ENTRY_SENT` means only that the entry request was queued. It is **not**
confirmation that the firmware-update/read service is responding. An earlier
2.5-second probe was too early. The current collector waits 12.5 seconds after
`ENTRY_SENT` before the first metadata request.

The tool uses the explicit target node. It does not scan for a fixed runtime
FUP node, does not try alternate nodes, and does not retry automatically.

The completed full read did not use this mode. A prior normal version GET and one
entry request were used earlier in the session; the new client's optional
`--enter-bootloader` flow was not separately rerun end to end. The frame contract
supports entry, but do not describe the full read as having used that flag.

## Transfer protocol used by the reader

The reader is a consumer of the existing read service. It uses:

- Standard 11-bit data frames on `0x7E0`, and `0x7E1` for the last frame of the
  application. Data frames carry eight bytes except the final frame, which
  carries the remaining one to eight bytes; the image length is not encoded
  in the CAN ID. A zero-length extended control acknowledgement is separate.
- 1024-byte RAM windows on the ESP32. A normal window is 128 frames of up to
  8 bytes; the final window may be shorter. The host exports each window in
  128-byte parts. The last part can be short.
- A pause after the current 128-frame window is complete. The host exports all
  parts of the window twice, compares them, writes and `fsync`s the private
  file, and only then resumes with opcode 8 and the correct window index.
- The final window can be shorter than 1024 bytes, and the final CAN frame can be
  shorter than 8 bytes (including a 4-byte final frame) on `0x7E1`.
- A complete ReadEnd acknowledgement (opcode 9, zero-length reply) before the
  collector marks the read complete.
- The exact total length, the application header check, the block CRC check and
  the SHA-256 record described above.

The reader does not send erase, program, verify-with-opcode-6 or reset opcodes.
It does not write descriptors or protection settings. There is no generic
`canbus.send` action exposed by the readout component.

## Current ESPHome API actions

The example exposes these fixed actions. They are the only readout controls; the
encrypted native API protects access to them.

| Action | Purpose |
|---|---|
| `firmware_readout_status` | Print the current state and counters. |
| `firmware_readout_preflight` | Send the normal application version GET. No entry, no read. |
| `firmware_readout_arm` | Open the short software arming window after a fresh version reply. |
| `firmware_readout_enter` | Send the application boot-entry command once, only while armed. Requires operator confirmation in the collector. |
| `firmware_readout_prepare` | Read metadata. After `ENTRY_SENT`, it enforces a minimum elapsed time; the host collector performs the wait. Existing-service mode sends no entry. |
| `firmware_readout_start` | Begin the application-block read (opcode 7, block 0). |
| `firmware_readout_export` | Export one 128-byte part of the current window. The collector calls every part twice. |
| `firmware_readout_advance` | After all parts are exported and match, resume the next window (opcode 8) or send ReadEnd (opcode 9) on the final window. |
| `firmware_readout_cancel` | Send ReadEnd if a read was attempted, then stop. No reset or restore. |

`arm` is not a physical interlock. `enter` only works in the armed state and only
once. `cancel` ends the read attempt; it does not return the ventilation
application or roll anything back.

## Host collector

The collector is [`tools/firmware_readout.py`](../tools/firmware_readout.py).
Its requirements file pins `aioesphomeapi==46.25.1`:
[`tools/firmware-readout-requirements.txt`](../tools/firmware-readout-requirements.txt).

```sh
python -m pip install -r tools/firmware-readout-requirements.txt
```

The collector has an offline default. It does nothing without `--execute`:

```sh
python tools/firmware_readout.py
```

The operator supplies the bridge endpoint and nodes explicitly. Use your own
values; the placeholders below are not real credentials or addresses:

```sh
export ESPHOME_API_KEY='<your existing api encryption key>'
# Optional, only if your API also uses a password:
# export ESPHOME_API_PASSWORD='<your api password>'

python tools/firmware_readout.py --execute \
  --device '<bridge-host-or-ip>' \
  --expected-name '<exact esphome device name>' \
  --expected-mac '<exact bridge mac>' \
  --target-node '<ventilation node>' \
  --source-node '<unused/reserved node>' \
  --output '<new private directory outside git>' \
  --preflight-only
```

After the identity/version preflight, choose one mode:

- Existing service: omit `--enter-bootloader`. The collector sends no entry or
  reset.
- Armed remote entry: add `--enter-bootloader`. The collector asks you to type
  `ENTER BOOTLOADER` before arming and sending the entry command.

The collector checks that the bridge name and MAC match the explicit values
before any CAN action. It also checks that the fixed readout services are
present and unambiguous, and that the reader's target/source nodes match the
selected nodes.

## Capture output and privacy

The output directory must be new and **outside any Git worktree**. The tool
rejects an existing directory and refuses a path whose ancestors contain `.git`.
This is deliberate: firmware images and capture manifests must not end up in a
public repository.

During a read the collector writes `application.unverified.bin`. Only after the
length and CRC checks pass does it rename the file to
`application-<revision>-<version-word>.bin`. It also writes `manifest.json`.
The manifest contains the bridge name and MAC, protocol events, version, size,
stored and calculated CRC, SHA-256 and the outcome. Treat the whole output
directory as private.

- Never publish the application image, manifest, raw captures or credentials.
- Version, size, SHA-256 and redacted protocol observations may be useful in an
  issue report. Do not include the bridge identity, local paths or secrets.
- Share an application image only privately and only where you have the
  permission and rights to do so.
- The tool never uploads anything.

## Prerequisites

- The repository's current root pin is ESPHome `2026.10.1` in `requirements.txt`.
  The actual reference capture used ESPHome `2026.11.1` with ESP-IDF `5.5.6`;
  record the version you actually build.
- The normal ESP32 board, network, API-encryption and OTA settings for your
  device. Keep your real secrets; do not copy the example's literal values.
- A working CAN connection to the ventilation unit, using your board's wiring and
  a CAN transceiver as described in the board guides:
  [Olimex ESP32-EVB](esp32-evb.md) or
  [M5Stack AtomS3 Lite](m5stack-atoms3.md).
- The optional boot-entry mode additionally needs the operator confirmation
  described above. If you are not prepared for a ventilation interruption, use
  preflight only or existing service.

The readout component uses the standard existing ESPHome CAN callback and
`send_data` API. It does not install a new CAN driver and does not replace the
board package.

## End-to-end procedure

### 1. Back up the normal ESP32 image and configuration

Keep the exact normal ESP32 firmware image, the YAML that produced it, and the
secrets needed to rebuild it. Keep them separately from the temporary readout
image. This is the image you will restore after the readout.

This backup is for the ESP32. It is not a backup of the ventilation controller's
firmware.

### 2. Adapt and build the temporary readout image

Start from [`examples/firmware-readout.yaml`](../examples/firmware-readout.yaml).
It is a temporary diagnostic image, not a replacement for the normal package.

- Keep your real board, framework, network, API-encryption and OTA settings.
- Keep your real `!secret` references; do not put credentials in tracked files.
- Remove the normal climate, fan, sensor-polling and control packages. The
  readout image should contain only what is needed for the board, network, API,
  OTA, CAN and the readout component.
- Confirm the CAN pins for your board.
- Confirm the ventilation target node on your bus.
- Confirm that the source node is unused/reserved. The example uses target `1`
  and source `60`; these are **example values**, not universal assignments.
- Use the repository's current root pin or a version you have validated; the
  reference build used ESPHome `2026.11.1` with ESP-IDF `5.5.6`. Use the existing
  local `components/` directory.

The temporary example also uses settings that matter during a long read:

- `logger.baud_rate: 0` and `tx_buffer_size: 1024` avoid blocking UART output
  while exporting through the API.
- `canbus.rx_queue_len: 256` and `max_frames_per_loop: 128` give the receive path
  room to drain bursts.
- `safe_mode.boot_is_good_after: 10s` gives startup/boot confirmation time before
  streaming.
- `preferences.flash_write_interval: never` avoids periodic ESP32 preference
  flash writes in the temporary image.

These are ESP32-side bridge settings, not ventilation firmware writes. A first
full trial lost 20 frames near the ESP32 one-minute housekeeping boundary (80896
bytes saved), and the collector aborted cleanly, keeping the incomplete file
private. Starting the read after startup confirmation and disabling periodic
preference flash writes was followed by the complete zero-error CRC-verified
capture. Treat the flash-write interference as a strong operational suspect, not
a definitively measured interrupt root cause. Keep the normal image's normal
preference settings when restoring; do not copy `flash_write_interval: never`
into the permanent normal configuration unless you have a separate reason.

The example uses a generic ESP32-C3 Wi-Fi configuration and CAN pins `GPIO0` and
`GPIO1`. The complete example cross-compiled successfully with ESPHome `2026.11.1`
/ ESP-IDF `5.5.6`. Its Wi-Fi runtime was not physically tested. The reference
physical capture used an Ethernet configuration adapted from the same
component/actions while preserving the owner's real network/API/OTA settings; do
not describe the generic YAML as physically tested exactly as it stands.

Build and flash the **ESP32** with the temporary image. This step updates the
ESP32 only. It does **not** flash the ventilation controller.

USB is used for flashing and local serial access. The collector talks to the
ESPHome native API over the network. Ethernet and Wi-Fi are different network
transports for that API; they do not change the CAN protocol. Preserve whichever
network setup your device actually uses.

### 3. Run the identity and version preflight

Run the collector with `--preflight-only`, explicit name/MAC and explicit nodes.
This sends the normal application version GET and stops. It does not enter the
bootloader, read firmware or reset anything.

If the unit is already in the read service, skip this normal-application GET;
existing-service mode performs its own bridge-identity and metadata checks.
The normal version GET requires the ventilation application to be running.

If the bridge identity or the normal application version does not match your
expectation, stop. Do not continue with a guessed node or a discovered name.

### 4. Choose the read mode

Only one mode applies per attempt.

- **Existing service:** use the collector without `--enter-bootloader`, and only
  if the unit is already in the read service by a separately approved method.
  The collector sends no entry or reset.
- **Armed remote entry:** use the collector with `--enter-bootloader`. The
  collector performs the version GET, asks for the operator confirmation, arms,
  sends the boot-entry command once, and waits 12.5 seconds before metadata.

Do not run both modes, do not add a second controller, and do not run a LAN C
firmware updater at the same time.

### 5. Read the application block and verify it

The collector reads metadata, checks the bounds and the first-window header,
then reads the application in 1024-byte windows. It exports every 128-byte part
twice, compares the copies, writes and `fsync`s the private file, and only then
advances.

At the end it requires the exact length, the complete ReadEnd acknowledgement,
the block CRC match and a SHA-256 digest. A manifest is written even on failure.
A failed attempt that started writing retains `application.unverified.bin`; do
not treat it as a complete image.

### 6. Preserve the private artifact

Keep the completed application file and manifest outside Git, in a private
location. Record the version, size, CRC and SHA-256. Do not publish the image,
the manifest or the bridge identity.

### 7. Restore the previous ESP32 image

Only after the application capture has been verified, restore the saved normal
ESP32 image and configuration. Use ESPHome's normal install/upload path or the
board's USB flashing method. This restores the ESP32 only; it is not a
ventilation-controller update.

Wait for this ESP32 upload to finish before interrupting its power. Never install
the captured ventilation application file on the ESP32: restore the ESP32 image
you backed up in step 1. The `firmware_readout_*` actions should be absent after
restoration; the collector is no longer the tool for checking the normal image.

Keep the normal image's normal preference behavior. Do not carry
`preferences.flash_write_interval: never` into the permanent normal configuration
unless you have a separate reason.

### 8. Return the ventilation unit and verify normal operation

ReadEnd ends the read; it does not jump back to the ventilation application.
A manual power cycle or other operator action may be needed. In the completed
reference trial, the normal ESP32 image was restored after independent CRC
confirmation, then the owner power-cycled the ventilation unit. Normal operation
returned. Do not perform that reset/restore automatically, and do not treat this
trial as a universal recovery guarantee.

The reference native API reported 109 normal entities with readout actions absent,
normal PDO traffic on node 1, and Auto/Medium/Normal without setting commands by
the verification. No ventilation firmware flash/erase/write/protection/descriptor
operation occurred.

After restoration, verify physical normal operation: the unit display, fan
levels, sensors, Home Assistant entities and normal control. If normal operation
does not return, stop and investigate rather than repeating a readout.

## Conceptual flash cycle (unproven)

This section exists only to keep the vocabulary separate from the reader. It is
not implemented here and was not tested.

A future, separately designed write path would need a conceptual cycle of:

1. Erase the target application area.
2. Program the new application data.
3. Finalize the transfer.
4. Verify the result.
5. Reset and return to the application.

This reader implements none of those write steps. It does not expose erase,
program, finalize, verify or reset opcodes, descriptors, protection writes or a
raw CAN transmit API. Do not derive a write sequence from this document, and do
not run a guessed erase/program cycle against a ventilation unit.

There is no automatic rollback or restoration. Restore the previous normal
configuration only after the full application-block capture has been verified.

## Validation status

Completed on the reference setup (ESP32-C3 with Ethernet, ComfoAir Q running
ventilation application R1.10.0, ESPHome 2026.11.1, host `aioesphomeapi`
46.25.1):

- Complete application block 0: 533236 bytes, reported allocation 647168,
  version word `0xc0102800`, stored CRC `4b3b932a`.
- 521 RAM windows: 520 full 1024-byte windows plus a final 756-byte window.
- 66655 CAN data frames; the last frame was 4 bytes.
- ReadEnd acknowledgement; host exact length and CRC verified.
- An independent byte-table CRC implementation also produced `4b3b932a`.
- SHA-256:
  `6a1d1ed1ad26778ec6db6ca6a814c5762ee60e540e0defd6b00c63025ba99ad7`.
- Start and end CAN counters zero: bus-off, TX/RX error, TX failed, RX missed,
  RX overrun and bus error.
- The successful full read used explicit existing-service mode: no additional
  entry or reset was sent during the full read. A prior normal version GET and one
  entry request were used earlier; the new client's optional
  `--enter-bootloader` path was not separately rerun end to end. The frame
  contract supports entry, but this capture did not use that flag.
- After CRC success was independently confirmed, the previous full normal ESP32
  image was restored. The owner manually power-cycled the ventilation unit and
  reported normal operation. Native API confirmed 109 normal entities, readout
  actions absent, normal PDO traffic on node 1, and Auto/Medium/Normal observed
  without any setting commands by the verification. No ventilation firmware
  flash/erase/write/protection/descriptor action occurred.

This is a complete **application block 0** capture. It is not a full-chip,
bootloader, TEXT/resources, configuration, factory or SPI image, and it is not a
recovery backup. Manual return/recovery worked in this trial, not as a universal
harmlessness or recovery guarantee.

A first full trial lost 20 frames near the ESP32 one-minute housekeeping boundary
(80896 bytes saved) and the collector aborted cleanly, keeping the incomplete
file private. Starting the read after startup confirmation and disabling periodic
ESP32 preference flash writes was followed by the complete zero-error
CRC-verified capture. Treat the flash-write interference as a strong operational
suspect, not a definitively measured interrupt root cause. These are ESP32-side
preferences, not ventilation firmware writes.

The generic ESP32-C3/Wi-Fi example cross-compiled successfully with ESPHome
2026.11.1 / ESP-IDF 5.5.6, but its Wi-Fi runtime was not physically tested. The
reference physical setup used an Ethernet configuration adapted from the same
component/actions while preserving the owner's real network/API/OTA settings. The
generic YAML was not run exactly as written.

## Troubleshooting

| Collector symptom | What to check |
|---|---|
| Device identity mismatch | The bridge name or MAC does not match the explicit values. Stop; no CAN action is permitted. |
| Fixed readout actions missing or ambiguous | The temporary image does not expose exactly one of each `firmware_readout_*` action. Rebuild the intended image. |
| Invalid application bounds/alignment | The metadata size is not 4-byte aligned, is below 12 bytes, exceeds the allocation, or the allocation exceeds 1 MiB. Stop. |
| Header does not match metadata | The first window's size/version/CRC do not agree with metadata. Stop; the capture cannot be trusted. |
| Repeated RAM exports differ | Two reads of the same 128-byte part disagreed. The read is not trustworthy; stop and cancel. |
| Window length/offset mismatch | The window size or running offset is wrong. Stop; do not advance. |
| Final-window marker mismatch | The last transfer frame did not use the expected `0x7E1` marker. Stop. |
| Complete application CRC/length mismatch | The total length or block CRC does not match. Keep the unverified file for diagnosis only; do not treat it as complete. |
| Read aborts near the ESP32 one-minute housekeeping boundary or loses frames | The temporary image disables periodic ESP32 preference flash writes and waits for startup confirmation before streaming. A first trial lost 20 frames near that boundary; treat flash-write interference as a strong operational suspect, not a definitively measured interrupt root cause. |
| Event queue overflow | Log events were lost. The capture cannot be trusted; stop and retry only after investigating. |
| `source_node_claimed` | The chosen source node is already active on the bus. Choose an unused/reserved node. |
| `other_fup_controller` | Another controller is using the firmware-update path. Isolate it and stop. |
| `stream_did_not_pause` | Data kept arriving when the host expected the read pause. The capture cannot be trusted. |
| `ENTRY_SENT` but no service reply | Entry was queued, not confirmed. Do not probe immediately; the collector waits 12.5 seconds. If it still fails, stop and follow the unit's return procedure. |
| Entry rejected | The normal application did not accept the armed entry command. Stop; do not retry blindly or scan nodes. |
| Timeout | Do not add automatic retries. Check the mode, target/source nodes, bus idleness and whether the read service is actually present. |

USB, Ethernet and Wi-Fi affect how the ESP32 is powered, flashed and reached by
the collector. They do not change the CAN protocol. A USB connection alone does
not create a read service on the ventilation unit.

ESPHome OTA updates the ESP32 running the readout or normal image. It does not
update the ventilation controller's firmware.

## References

- [Project README](../README.md)
- [ESPHome CAN bus](https://esphome.io/components/canbus.html)
- [ESPHome native API](https://esphome.io/components/api.html)
- [ESPHome installation](https://esphome.io/guides/getting_started_command_line.html)
- [ComfoControl Protocol](https://github.com/michaelarnauts/aiocomfoconnect/blob/master/docs/PROTOCOL.md)
- [RMI Protocol](https://github.com/michaelarnauts/aiocomfoconnect/blob/master/docs/PROTOCOL-RMI.md)
- [PDO Protocol](https://github.com/michaelarnauts/aiocomfoconnect/blob/master/docs/PROTOCOL-PDO.md)
- [Olimex ESP32-EVB guide](esp32-evb.md)
- [M5Stack AtomS3 Lite guide](m5stack-atoms3.md)
- [`examples/firmware-readout.yaml`](../examples/firmware-readout.yaml)
- [`tools/firmware_readout.py`](../tools/firmware_readout.py)
- [`tools/firmware-readout-requirements.txt`](../tools/firmware-readout-requirements.txt)
