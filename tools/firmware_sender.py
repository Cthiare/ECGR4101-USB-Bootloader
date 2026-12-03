"""
firmware_sender.py - Host-side firmware sender (Requirement 3)

Sends a compiled application .bin to the Lab 3 bootloader over the USB CDC
virtual COM port, using the team protocol (see Lab3_Bootloader/Core/Inc/bootloader.h):

    PC    -> "BOOT" + uint32 length + uint32 CRC32 of the image (little-endian)
    board -> 'R'   after it has erased the application region (~10 s)
    PC    -> 256-byte chunks, each sent as a frame:
             seq (1) | len (2) | data (len) | CRC32 of data (4)
    board -> 'A' chunk written, 'N' chunk corrupted (PC resends it, up to 3 tries)
    board -> 'D'   when the whole image is written and its CRC matches, or 'E' on any error

The last chunk is whatever is left over (it can be shorter than 256 bytes).
Padding the final double word for flash programming is the bootloader's job.

Usage:
    python firmware_sender.py --port COM5 --bin ../Lab3_Application/build/Debug/Lab3_Application.bin

Requires: pip install pyserial
"""
import argparse
import struct
import zlib
import sys
import time
from pathlib import Path

# ---- Protocol constants (must match bootloader.h) ----
START_MARKER = b"BOOT"
READY = b"R"
ACK = b"A"
DONE = b"D"
ERROR = b"E"
NAK = b"N"
CHUNK_SIZE = 256
MAX_TRIES = 3

APP_REGION_SIZE = 960 * 1024  # 0x08010000 - 0x080FFFFF

# ---- Timeouts in seconds ----
READY_TIMEOUT = 30.0  # erasing 480 pages takes ~10 s, leave margin
ACK_TIMEOUT = 5.0     # programming one 256-byte chunk is fast
DONE_TIMEOUT = 5.0


class BootloaderError(Exception):
    """The board reported an error, or stopped answering."""


def wait_for(ser, expected, timeout, what):
    """Read single bytes until `expected` arrives.

    Raises BootloaderError if the board sends 'E' or nothing arrives in time.
    Any other byte is ignored (for example, leftover bytes from an earlier run).
    """
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        b = ser.read(1)
        if not b:
            continue
        if b == expected:
            return
        if b == ERROR:
            raise BootloaderError(f"board replied 'E' (error) while waiting for {what}")
    raise BootloaderError(f"no reply after {timeout:.0f} s while waiting for {what}")


def wait_ack(ser, timeout, what):
    """True on 'A'. False on 'N' or silence (resend). Raises on 'E'."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        b = ser.read(1)
        if b == ACK:
            return True
        if b == NAK:
            return False
        if b == ERROR:
            raise BootloaderError(f"board replied 'E' (error) on {what}")
    return False


def send_firmware(ser, data, chunk_size=CHUNK_SIZE, ready_timeout=READY_TIMEOUT,
                  ack_timeout=ACK_TIMEOUT, done_timeout=DONE_TIMEOUT, show_progress=True,
                  corrupt_chunk=None):
    """Run the whole transfer on an already-open serial port."""
    if len(data) == 0:
        raise ValueError("the .bin file is empty")
    if len(data) > APP_REGION_SIZE:
        raise ValueError(f"image is {len(data)} bytes; the application region only holds {APP_REGION_SIZE}")

    # Throw away anything the board sent before we started.
    if hasattr(ser, "reset_input_buffer"):
        ser.reset_input_buffer()

    # 1. Start marker + length + CRC32 of the whole image (little-endian)
    ser.write(START_MARKER + struct.pack("<II", len(data), zlib.crc32(data)))
    ser.flush()
    if show_progress:
        print(f"Sent BOOT + length ({len(data)} bytes). Waiting for the board to erase flash...")

    # 2. Wait for 'R' (erase finished)
    wait_for(ser, READY, ready_timeout, "'R' (erase finished)")
    if show_progress:
        print("Board is ready. Sending firmware...")

    # 3. Send each chunk as a frame and wait for 'A'. On 'N' (bad CRC) or no
    #    reply, resend it. The sequence number lets the board spot a resend of
    #    a chunk it already wrote, so nothing gets written twice.
    total_chunks = (len(data) + chunk_size - 1) // chunk_size
    for index, offset in enumerate(range(0, len(data), chunk_size), start=1):
        chunk = data[offset:offset + chunk_size]
        frame = struct.pack("<BH", (index - 1) & 0xFF, len(chunk)) + chunk \
            + struct.pack("<I", zlib.crc32(chunk))
        for attempt in range(1, MAX_TRIES + 1):
            out = frame
            if corrupt_chunk == index and attempt == 1:
                out = frame[:-1] + bytes([frame[-1] ^ 0xFF])  # testing: break the CRC once
            ser.write(out)
            ser.flush()
            if wait_ack(ser, ack_timeout, f"chunk {index}/{total_chunks}"):
                break
            if show_progress:
                print(f"\n  chunk {index} rejected, resending (try {attempt + 1}/{MAX_TRIES})")
        else:
            raise BootloaderError(f"chunk {index}/{total_chunks} failed after {MAX_TRIES} tries")
        if show_progress:
            sent = offset + len(chunk)
            percent = 100 * sent // len(data)
            print(f"\r  {sent}/{len(data)} bytes ({percent}%)", end="", flush=True)
    if show_progress:
        print()

    # 4. Wait for 'D' (image fully written)
    wait_for(ser, DONE, done_timeout, "'D' (done)")
    if show_progress:
        print("Done: the board wrote the new firmware. Press the User button to launch it.")


def main():
    parser = argparse.ArgumentParser(description="Send firmware to the Lab 3 bootloader")
    parser.add_argument("--port", required=True, help="e.g. COM5 or /dev/ttyACM0")
    parser.add_argument("--bin", required=True, help="path to Lab3_Application.bin")
    parser.add_argument("--corrupt-chunk", type=int, default=None,
                        help="testing: send this chunk with a bad CRC once to show the retry")
    args = parser.parse_args()

    bin_path = Path(args.bin)
    if not bin_path.is_file():
        sys.exit(f"Error: file not found: {bin_path}")
    if bin_path.suffix.lower() != ".bin":
        sys.exit(f"Error: {bin_path.name} is not a .bin file (send the .bin, not the .elf or .hex)")
    data = bin_path.read_bytes()
    print(f"Loaded {bin_path.name}: {len(data)} bytes")

    try:
        import serial  # pyserial
    except ImportError:
        sys.exit("Error: pyserial is not installed. Run: pip install pyserial")

    try:
        # The baud rate doesn't matter for USB CDC, but pyserial needs one.
        with serial.Serial(port=args.port, baudrate=115200, timeout=0.1) as ser:
            print(f"Connected to {ser.name}")
            send_firmware(ser, data, corrupt_chunk=args.corrupt_chunk)
    except serial.SerialException as e:
        sys.exit(f"Error: could not open {args.port}: {e}\n"
                 "Check the board is running the bootloader and plugged into the USB OTG FS port "
                 "(not the ST-LINK port), and that no other program has the port open.")
    except (BootloaderError, ValueError) as e:
        sys.exit(f"Update failed: {e}")
    except KeyboardInterrupt:
        sys.exit("\nCancelled. The application region may be partly written; run the update again.")


if __name__ == "__main__":
    main()