"""Flash a firmware image to the JT-4000 Micro or JT-4000M without SynthTribe.

Speaks the bootloader's serial protocol (ST AN3155 style, read from the bootloader's
handler at 0x08003C40):

    7F                       -> 79                sync
    02 FD                    -> 79 01 04 21 79    get ID
    AA 55                    -> 79 0E <14 bytes> 79   bootloader info
    44 BB, then FF FF 00     -> 79, 79            erase the application area
    31 CE, addr+xor, N-1 data xor -> 79 79 79     write (bootloader decrypts, then programs)
    21 DE                    -> 79                start the application

The bootloader's CBC state is set once at start-up, so the image must be written once,
in order, from 0x08008000, in multiples of 8 bytes.

    uv run tools/flash.py info
    uv run tools/flash.py flash firmware/JT-4000_INTFLASH_CRY_V115.bin
    uv run tools/flash.py flash firmware/custom/some-plain.bin       # plain images are packed first
"""

from __future__ import annotations

import argparse
import re
import sys
import time

import cli
import mido
import serial
from fwcrypt import cbc_decrypt, cbc_encrypt
from fwpack import KEY, MARKER, SIZE, TRAILER, trailer
from serial.tools import list_ports
from sysex import HEADER, PORT_HINTS

ACK, NACK = 0x79, 0x1F
BASE = 0x08008000
CHUNK = 32
VID = 0x1397  # Behringer
# Bootloader USB product IDs. 127E: "JT-4000 MICRO BOOTLOADER" (verified). 12C8: the
# JT-4000M's (verified).
PIDS = (0x127E, 0x12C8)
CHIP_ID = bytes([0x01, 0x04, 0x21])
# Bootloader info string (AA 55). Verified on hardware:
#   JT-4000 Micro (127E): BE_P0EJW_BOOT9
#   JT-4000M      (12C8): 0722-ACI_BOOTA (0722-ACI is Music Tribe's board code)
INFO = re.compile(rb"(?:BE_P0[0-9A-Z]{3}|0722-[0-9A-Z]{3})_BOOT")


def find_serial() -> str | None:
    """The JT-4000 bootloader's serial port. Other Behringer devices are ignored."""
    found = [p.device for p in list_ports.comports() if p.vid == VID and p.pid in PIDS]
    if len(found) > 1:
        sys.exit(
            f"{len(found)} JT-4000 bootloaders are connected ({', '.join(found)}). "
            "Leave only the one to flash plugged in."
        )
    return found[0] if found else None


def stock_model(plain: bytes) -> int | None:
    """The bootloader product ID a factory image belongs to, from the name it shows at
    start-up; None for custom firmware, which finds out at run time which synth it is on."""
    if b"JT-4000M MICRO" in plain:
        return 0x12C8
    if b"JT-4000 MICRO" in plain:
        return 0x127E
    return None


def check_model(dev: str, want: int | None) -> None:
    """Refuse to put one synth's factory firmware on the other: the display and the MIDI
    socket are wired to different pins. Nothing has been erased when this refuses."""
    pid = next((p.pid for p in list_ports.comports() if p.device == dev), None)
    if want is not None and pid is not None and pid != want:
        name = {0x127E: "JT-4000 Micro", 0x12C8: "JT-4000M"}
        hint = (
            "\n       For the JT-4000M, run 'just stock-m' (or fetch with 'uv run tools/fwfetch.py --m')."
            if pid == 0x12C8
            else "\n       For the JT-4000 Micro, run 'just stock' (or fetch with 'uv run tools/fwfetch.py')."
        )
        sys.exit(
            f"refusing: this is factory firmware for the {name[want]}, and the synth on "
            f"{dev} is a {name.get(pid, hex(pid))}. Nothing was erased.{hint}"
        )


def midi_out_name() -> str | None:
    return next(
        (n for n in mido.get_output_names() if any(h in n for h in PORT_HINTS)), None
    )


def enter_update_mode(wait: float = 15.0) -> str:
    dev = find_serial()
    if dev:
        return dev
    name = midi_out_name()
    if not name:
        sys.exit(
            "error: synth not found. Connect it over USB and switch it on.\n"
            "       If the firmware on it has no USB (or has crashed), hold OSC + SETTINGS\n"
            "       while switching it on to enter update mode by hand."
        )
    print(f"sending 'reboot to update mode' to {name}")
    with mido.open_output(name) as out:
        out.send(mido.Message("sysex", data=[*HEADER, 0x02]))
    deadline = time.monotonic() + wait
    while time.monotonic() < deadline:
        dev = find_serial()
        if dev:
            time.sleep(0.5)
            return dev
        time.sleep(0.2)
    sys.exit(
        f"error: sent the command to {name}, but the bootloader's serial port did not\n"
        f"       appear within {wait:.0f} s. Hold OSC + SETTINGS while switching the synth on\n"
        "       to enter update mode by hand, then run this again."
    )


class Boot:
    def __init__(self, dev: str):
        try:
            self.s = serial.Serial(dev, 115200, timeout=3)
        except (serial.SerialException, OSError) as e:
            sys.exit(
                f"error: cannot open {dev}: {e}\n"
                "       Another program (SynthTribe, a serial monitor) may have it open."
            )

    def ack(self, what: str, timeout: float | None = None) -> None:
        if timeout:
            self.s.timeout = timeout
        b = self.s.read(1)
        self.s.timeout = 3
        if b != bytes([ACK]):
            raise RuntimeError(f"{what}: expected ACK, got {b.hex() or 'nothing'}")

    def cmd(self, c: int, what: str) -> None:
        self.s.write(bytes([c, c ^ 0xFF]))
        self.ack(what)

    def sync(self) -> None:
        self.s.reset_input_buffer()
        self.s.write(b"\x7f")
        self.ack("sync")

    def get_id(self) -> bytes:
        self.cmd(0x02, "get id")
        d = self.s.read(3)
        if len(d) != 3:
            raise RuntimeError(
                f"get id: expected 3 bytes, got {d.hex(' ') or 'nothing'}"
            )
        self.ack("get id end")
        return d

    def info(self) -> bytes:
        self.cmd(0xAA, "info")
        n = self.s.read(1)
        if not n:
            raise RuntimeError("info: no reply")
        d = self.s.read(n[0])
        if len(d) != n[0]:
            raise RuntimeError(f"info: expected {n[0]} bytes, got {len(d)}")
        self.ack("info end")
        return d

    def erase(self) -> None:
        self.cmd(0x44, "erase")
        self.s.write(b"\xff\xff\x00")
        self.ack("erase done", timeout=20)

    def write(self, addr: int, data: bytes) -> None:
        self.cmd(0x31, "write")
        a = addr.to_bytes(4, "big")
        self.s.write(a + bytes([a[0] ^ a[1] ^ a[2] ^ a[3]]))
        self.ack("write address")
        x = len(data) - 1
        for b in data:
            x ^= b
        self.s.write(bytes([len(data) - 1]) + data + bytes([x]))
        self.ack("write data")

    def identify(self) -> tuple[bytes, bytes]:
        """Sync and return (chip id, info), or stop if this is not a JT-4000 bootloader.
        Nothing on the device has been changed when this refuses."""
        try:
            self.sync()
            chip, info = self.get_id(), self.info()
        except (serial.SerialException, RuntimeError, OSError) as e:
            sys.exit(
                f"error: the bootloader on {self.s.port} does not answer ({e}).\n"
                "       Switch the synth off and on, then try again. Nothing was erased."
            )
        if chip != CHIP_ID or not INFO.match(info):
            sys.exit(
                f"error: {self.s.port} does not answer like a JT-4000 bootloader "
                f"(chip id {chip.hex(' ')}, info {info!r}). Nothing was erased."
            )
        return chip, info

    def go(self) -> None:
        """Start the application. The serial port usually vanishes before the ACK
        arrives, so silence or a dropped port is fine; any other reply is a refusal."""
        try:
            self.s.write(b"\x21\xde")
            self.s.timeout = 1
            reply = self.s.read(1)
        except (serial.SerialException, OSError):
            return
        if reply and reply != bytes([ACK]):
            what = "NACK" if reply == bytes([NACK]) else reply.hex()
            sys.exit(
                f"error: the bootloader refused to start the application ({what}).\n"
                "       The image is written. Switch the synth off and on to start it."
            )


def wait_for_application(boot: Boot, wait: float = 8.0) -> None:
    """Confirm the bootloader has gone, then look for the synth's MIDI port."""
    deadline = time.monotonic() + wait
    while find_serial():
        if time.monotonic() > deadline:
            # The stock firmware, started this way, leaves the bootloader's USB device
            # listed on the host. A bootloader that is really still there answers.
            try:
                boot.get_id()
            except (serial.SerialException, RuntimeError, OSError):
                print(
                    "started the application: the bootloader no longer answers. Its USB "
                    "port is still listed, so switch the synth off and on to get USB MIDI back."
                )
                return
            sys.exit(
                "error: the application did not start: the synth is still in update mode.\n"
                "       The image is written. Switch the synth off and on, or flash again."
            )
        time.sleep(0.2)
    while time.monotonic() < deadline:
        name = midi_out_name()
        if name:
            print(f"started the application: the synth is back as MIDI port '{name}'")
            return
        time.sleep(0.3)
    print(
        "started the application: the bootloader has gone. No MIDI port appeared, "
        "which is normal for firmware that does not call jt_usb_init()."
    )


def load(path: str) -> tuple[bytes, int | None]:
    """Return the encrypted image, packing a plain one if needed, and the synth a factory
    image is for (see stock_model). Refuse bad trailers."""
    with open(path, "rb") as f:
        raw = f.read()
    if len(raw) != SIZE:
        sys.exit(
            f"error: {path}: expected {SIZE} bytes, got {len(raw)}.\n"
            "       This takes a complete image: a factory *_CRY_*.bin, or the .cry.bin that\n"
            "       'make' writes. A raw linker output goes through 'fwpack.py build' first."
        )
    plain, enc = cbc_decrypt(KEY, raw), raw
    if trailer(plain)[2] != MARKER:
        plain, enc = raw, cbc_encrypt(KEY, raw)
    length, cksum, marker = trailer(plain)
    ok = (
        marker == MARKER
        and 0x10000 <= length <= TRAILER
        and cksum == sum(plain[: length + 1])
    )
    print(f"{path}: length {length:#x}, checksum {cksum:#010x}, marker {marker.hex()}")
    if not ok:
        sys.exit(
            "refusing: the bootloader would reject this image (marker, length or checksum)"
        )
    sp, reset = (
        int.from_bytes(plain[0:4], "little"),
        int.from_bytes(plain[4:8], "little"),
    )
    if not 0x20000008 <= sp <= 0x20007FF8:
        sys.exit(f"refusing: initial SP {sp:#x}; the bootloader pops 8 bytes from it before "
                 "jumping, so it must be at most 0x20007FF8")  # fmt: skip
    if not (0x08008000 <= reset < 0x08020000 and reset & 1):
        sys.exit(
            f"refusing: reset vector {reset:#x} is not a Thumb address in the application area"
        )
    if any(plain[length + 1 : TRAILER]):
        sys.exit(
            "refusing: non-zero bytes after 'length' are not covered by the checksum"
        )
    return enc, stock_model(plain)


def cmd_info(_a) -> None:
    b = Boot(enter_update_mode())
    chip, info = b.identify()
    print("chip id:", chip.hex(" "))
    print("bootloader info:", info.decode("ascii", "replace"))
    print("left in update mode; power-cycle to return to the application")


def cmd_flash(a) -> None:
    enc, want = load(a.file)
    dev = enter_update_mode()
    check_model(dev, want)
    b = Boot(dev)
    chip, info = b.identify()
    print(f"bootloader: {info.decode('ascii', 'replace')}, chip id {chip.hex(' ')}")
    stage = "erasing"
    try:
        print("erasing application area ...")
        b.erase()
        t0 = time.monotonic()
        for off in range(0, SIZE, CHUNK):
            stage = f"writing at {BASE + off:#010x}"
            b.write(BASE + off, enc[off : off + CHUNK])
            if off % 4096 == 0:
                print(f"\rwriting {off:#7x} / {SIZE:#x}", end="", flush=True)
    except (serial.SerialException, RuntimeError, OSError, KeyboardInterrupt) as e:
        why = "interrupted" if isinstance(e, KeyboardInterrupt) else str(e)
        sys.exit(
            f"\nerror: the flash stopped while {stage}: {why}\n"
            "       The synth has no complete firmware now. This is recoverable: the\n"
            "       bootloader is untouched and stays in update mode until a complete image\n"
            "       is written. Switch the synth off and on, then run the same command again."
        )
    print(f"\rwrote {SIZE:#x} bytes in {time.monotonic() - t0:.1f} s")
    b.go()
    wait_for_application(b)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser(
        "info", help="enter update mode and print bootloader details"
    ).set_defaults(fn=cmd_info)
    f = sub.add_parser("flash", help="erase, write and start an image")
    f.add_argument("file")
    f.set_defaults(fn=cmd_flash)
    a = p.parse_args()
    a.fn(a)


if __name__ == "__main__":
    cli.run(main)
