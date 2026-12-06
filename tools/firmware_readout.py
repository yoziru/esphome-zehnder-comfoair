"""Read an application block through an explicitly configured ESPHome CAN bridge.

No device connection occurs without --execute. This tool cannot erase/program
or change descriptors/protection. Optional armed boot entry resets the controller;
there is no automatic reset or restoration after the read.
"""

import argparse
import asyncio
import base64
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re

STATUS = re.compile(r"FWREAD event=(\w+) state=(\w+) version=([0-9a-f]{8}) size=(\d+) alloc=(\d+) crc=([0-9a-f]{8}) total=(\d+) window=(\d+) bytes=(\d+) final=([01]) target=(\d+) source=(\d+)")
CHUNK = re.compile(r"FWCHUNK window=(\d+) part=(\d+) bytes=(\d+) hex=([0-9a-f]+)(?![0-9a-f])")
SERVICES = ("status", "preflight", "arm", "enter", "prepare", "start", "export", "advance", "cancel")


def parse_log(text):
    if m := STATUS.search(text):
        event, state, version, size, allocation, crc, total, window, count, final, target, source = m.groups()
        return {"kind": "status", "event": event, "state": state, "version_word": version,
                "size": int(size), "allocation": int(allocation), "stored_crc": crc,
                "total": int(total), "window": int(window), "bytes": int(count), "final": final == "1",
                "target": int(target), "source": int(source)}
    if m := CHUNK.search(text):
        window, part, length, payload = m.groups()
        if not 1 <= int(length) <= 128 or len(payload) != int(length) * 2:
            return None
        return {"kind": "chunk", "window": int(window), "part": int(part), "bytes": int(length), "hex": payload}
    return None


def revision_name(word):
    if type(word) is not int or not 0 <= word <= 0xffffffff:
        raise ValueError("Version must be an explicit uint32")
    return f"{'UDPR'[(word >> 30) & 3]}{(word >> 20) & 1023}.{(word >> 10) & 1023}.{word & 1023}"


class BlockCRC:
    """Word-oriented CRC-32, zeroing header word at byte offset 8."""

    def __init__(self):
        self.value = 0xffffffff
        self.offset = 0

    def update(self, payload):
        if len(payload) % 4:
            raise ValueError("CRC requires complete little-endian words")
        for at in range(0, len(payload), 4):
            word = 0 if self.offset == 8 else int.from_bytes(payload[at:at + 4], "little")
            self.value ^= word
            for _ in range(32):
                self.value = ((self.value << 1) ^ (0x04c11db7 if self.value & 0x80000000 else 0)) & 0xffffffff
            self.offset += 4


def private_output(path):
    path = path.resolve()
    for ancestor in (path, *path.parents):
        if (ancestor / ".git").exists():
            raise ValueError("Keep captures outside Git worktrees")
    if path.exists():
        raise ValueError("Choose a new private capture directory")
    return path


async def execute(args):
    from aioesphomeapi import APIClient, LogLevel

    if not all((args.device, args.expected_name, args.expected_mac, args.target_node, args.source_node, args.output)):
        raise ValueError("Explicit device/name/MAC/nodes/output required")
    if args.target_node == args.source_node:
        raise ValueError("Target and source nodes must differ")
    key = os.environ.get("ESPHOME_API_KEY", "")
    if len(base64.b64decode(key, validate=True)) != 32:
        raise ValueError("Set ESPHOME_API_KEY to the existing encryption key")
    output = private_output(args.output)
    output.mkdir(parents=True, exist_ok=False)
    manifest = {"tool": "zehnder application readout", "started_utc": datetime.now(timezone.utc).isoformat(),
                "scope": "application block 0", "complete": False, "full_chip_backup": False,
                "mode": "preflight" if args.preflight_only else "enter" if args.enter_bootloader else "existing-service",
                "events": [], "diagnostics": []}
    client = APIClient(args.device, 6053, password=os.environ.get("ESPHOME_API_PASSWORD"), noise_psk=key,
                       expected_name=args.expected_name, client_info="Zehnder application readout", provide_time=False)
    queue = asyncio.Queue(maxsize=256)
    overflow = False
    active = False
    selected = {}

    def on_log(message):
        nonlocal overflow
        text = message.message.decode("utf-8", errors="replace") if isinstance(message.message, bytes) else message.message
        record = parse_log(text)
        if record is None:
            if len(manifest["diagnostics"]) < 256:
                manifest["diagnostics"].append(text)
            return
        if record["kind"] == "status" and len(manifest["events"]) < 4096:
            manifest["events"].append(record)
        try:
            queue.put_nowait(record)
        except asyncio.QueueFull:
            overflow = True

    async def receive(predicate, timeout=6):
        until = asyncio.get_running_loop().time() + timeout
        while True:
            if overflow:
                raise ValueError("Event queue overflow; capture cannot be trusted")
            record = await asyncio.wait_for(queue.get(), max(0.001, until - asyncio.get_running_loop().time()))
            if record.get("state") == "FAILED":
                raise ValueError("Reader failed: " + record["event"])
            if predicate(record):
                return record

    async def action(name, data=None):
        await client.execute_service(selected[name], data or {})

    try:
        await asyncio.wait_for(client.connect(login=True), 20)
        info = await client.device_info()
        if info.name != args.expected_name or info.mac_address.lower() != args.expected_mac.lower():
            raise ValueError("Device identity mismatch; no CAN action permitted")
        manifest["bridge"] = {"name": info.name, "mac": info.mac_address, "esphome": info.esphome_version}
        _, services = await client.list_entities_services()
        for name in SERVICES:
            matches = [s for s in services if s.name == "firmware_readout_" + name]
            if len(matches) != 1:
                raise ValueError("Fixed readout actions missing or ambiguous")
            selected[name] = matches[0]
        client.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_INFO, dump_config=False)
        await action("status")
        initial = await receive(lambda x: x.get("state") in ("IDLE", "APP_READY", "COMPLETE"))
        if initial["target"] != args.target_node or initial["source"] != args.source_node:
            raise ValueError("Firmware nodes differ from the selected nodes")
        if args.enter_bootloader or args.preflight_only:
            await action("preflight")
            app = await receive(lambda x: x.get("state") == "APP_READY")
            print("Normal application replied: " + revision_name(int(app["version_word"], 16)), flush=True)
            manifest["normal_application_version"] = app["version_word"]
            if args.preflight_only:
                manifest["outcome"] = "normal-application-responding"
                return
            confirmation = await asyncio.to_thread(input, "Entry interrupts ventilation control. Type ENTER BOOTLOADER: ")
            if confirmation != "ENTER BOOTLOADER":
                raise ValueError("Operator did not confirm entry")
            await action("arm")
            await receive(lambda x: x.get("state") == "ARMED")
            active = True
            await action("enter")
            await receive(lambda x: x.get("state") == "ENTRY_SENT")
            print("Entry queued, not confirmed; waiting before the read-only readiness probe.", flush=True)
            await asyncio.sleep(12.5)
        else:
            print("Existing-service mode: no entry or reset command will be sent.", flush=True)
            await asyncio.sleep(20)
        active = True
        await action("prepare")
        metadata = await receive(lambda x: x.get("state") == "READ_READY", timeout=25)
        size = metadata["size"]
        if not 12 <= size <= metadata["allocation"] <= 1024 * 1024 or size % 4:
            raise ValueError("Invalid application bounds/alignment")
        manifest["metadata"] = metadata
        name = revision_name(int(metadata["version_word"], 16))
        print(f"Reading application {name}: {size} bytes, CRC 0x{metadata['stored_crc']}", flush=True)
        candidate = output / "application.unverified.bin"
        crc = BlockCRC()
        digest = hashlib.sha256()
        received = 0
        expected_window = 0
        await action("start")
        with candidate.open("xb") as stream:
            while True:
                window = await receive(lambda x: x.get("state") == "WINDOW_READY" and x["window"] == expected_window, timeout=8)
                expected_length = min(1024, size - received)
                if window["bytes"] != expected_length or window["total"] != received + expected_length:
                    raise ValueError("Window length/offset mismatch")
                pieces = []
                for part in range((expected_length + 127) // 128):
                    copies = []
                    for _ in range(2):
                        await action("export", {"window": expected_window, "part": part})
                        value = await receive(lambda x: x.get("kind") == "chunk" and x["window"] == expected_window and x["part"] == part)
                        payload = bytes.fromhex(value["hex"])
                        if len(payload) != min(128, expected_length - part * 128):
                            raise ValueError("Export part width mismatch")
                        copies.append(payload)
                    if copies[0] != copies[1]:
                        raise ValueError("Repeated RAM exports differ")
                    pieces.append(copies[0])
                payload = b"".join(pieces)
                if expected_window == 0:
                    if [int.from_bytes(payload[n:n + 4], "little") for n in (0, 4, 8)] != [size, int(metadata["version_word"], 16), int(metadata["stored_crc"], 16)]:
                        raise ValueError("Header does not match metadata")
                stream.write(payload)
                stream.flush()
                os.fsync(stream.fileno())
                crc.update(payload)
                digest.update(payload)
                received += len(payload)
                manifest["received_bytes"] = received
                if window["final"] != (received == size):
                    raise ValueError("Final-window marker mismatch")
                await action("advance", {"window": expected_window})
                if received == size:
                    await receive(lambda x: x.get("state") == "COMPLETE", timeout=5)
                    break
                expected_window += 1
                if expected_window % 32 == 0:
                    print(f"Received {received}/{size} bytes", flush=True)
        manifest.update(received_bytes=received, calculated_crc=f"{crc.value:08x}", sha256=digest.hexdigest())
        if received != size or crc.value != int(metadata["stored_crc"], 16):
            raise ValueError("Complete application CRC/length mismatch; unverified file retained")
        final = output / f"application-{name}-{metadata['version_word']}.bin"
        candidate.rename(final)
        manifest.update(complete=True, outcome="application-read-and-crc-verified", application_revision=name,
                        filename=final.name, full_block_crc_verified=True)
        print(f"COMPLETE: {received} bytes, CRC verified, SHA-256 {digest.hexdigest()}", flush=True)
        print("Reader remains installed; no automatic reset or restoration.", flush=True)
    except Exception as error:
        manifest["failure_type"] = type(error).__name__
        if isinstance(error, ValueError):
            manifest["failure_reason"] = str(error)
        raise
    finally:
        if active and not manifest.get("complete"):
            try:
                await action("cancel")
            except Exception:
                pass
        try:
            if client.is_connected and selected.get("status"):
                await action("status")
                await asyncio.sleep(0.2)
        except Exception:
            pass
        try:
            await client.disconnect()
        except Exception as error:
            manifest["disconnect_error_type"] = type(error).__name__
        finally:
            with (output / "manifest.json").open("x", encoding="utf-8") as target:
                json.dump(manifest, target, indent=2)
                target.write("\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--execute", action="store_true")
    parser.add_argument("--device")
    parser.add_argument("--expected-name")
    parser.add_argument("--expected-mac")
    parser.add_argument("--target-node", type=int, choices=range(1, 64))
    parser.add_argument("--source-node", type=int, choices=range(1, 64))
    parser.add_argument("--output", type=Path)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--enter-bootloader", action="store_true")
    modes.add_argument("--preflight-only", action="store_true")
    args = parser.parse_args()
    if not args.execute:
        print("OFFLINE: no connection, CAN traffic or credential access. Use --execute only for an operator-supervised session.")
        return
    try:
        asyncio.run(execute(args))
    except (Exception, KeyboardInterrupt) as error:
        raise SystemExit("Readout stopped: " + type(error).__name__ + "; inspect the private capture manifest if created; no automatic reset/retry") from None


if __name__ == "__main__":
    main()
