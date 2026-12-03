"""
test_firmware_sender.py - Tests the sender against a fake bootloader (no board needed).

Run from the tools/ folder:
    python test_firmware_sender.py
"""
import os
import struct
import zlib

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms

from firmware_sender import KEY, BootloaderError, send_firmware


class FakeBoard:
    """Pretends to be the bootloader on the other end of the serial port.

    Follows the team protocol: expects "BOOT" + length + CRC + nonce, replies 'R',
    then for each chunk frame 'A' (or 'N' if its CRC is wrong), then 'D'.
    Decrypts like the real board, so `received` is the plain image.
    """

    def __init__(self, chunk_size=256, error_on_chunk=None, never_ready=False):
        self.chunk_size = chunk_size
        self.error_on_chunk = error_on_chunk  # reply 'E' instead of 'A' on this chunk number
        self.never_ready = never_ready        # never send 'R' (simulates a dead board)
        self.incoming = bytearray()
        self.outgoing = bytearray()
        self.received = bytearray()           # the firmware bytes the "board" got
        self.length = None
        self.chunks = 0
        self.naks = 0
        self.dead = False

    # --- the parts of pyserial's interface that the sender uses ---
    def write(self, data):
        self.incoming += data
        self._process()
        return len(data)

    def read(self, n=1):
        out = bytes(self.outgoing[:n])
        del self.outgoing[:n]
        return out

    def flush(self):
        pass

    def reset_input_buffer(self):
        self.outgoing.clear()

    # --- fake bootloader logic ---
    def _process(self):
        if self.dead:
            return
        if self.length is None:
            if len(self.incoming) < 24:
                return
            assert bytes(self.incoming[:4]) == b"BOOT", "header must start with BOOT"
            self.length, self.image_crc = struct.unpack("<II", self.incoming[4:12])
            nonce = bytes(self.incoming[12:24])
            self.decryptor = Cipher(algorithms.ChaCha20(KEY, bytes(4) + nonce), mode=None).decryptor()
            del self.incoming[:24]
            if self.never_ready:
                self.dead = True
                return
            self.outgoing += b"R"
        while True:
            if len(self.incoming) < 3:
                return
            _seq, n = struct.unpack("<BH", self.incoming[:3])
            if len(self.incoming) < 3 + n + 4:
                return
            payload = bytes(self.incoming[3:3 + n])
            crc = struct.unpack("<I", self.incoming[3 + n:7 + n])[0]
            del self.incoming[:7 + n]
            if zlib.crc32(payload) != crc:
                self.naks += 1
                self.outgoing += b"N"
                continue
            self.received += self.decryptor.update(payload)
            self.chunks += 1
            if self.chunks == self.error_on_chunk:
                self.outgoing += b"E"
                self.dead = True
                return
            self.outgoing += b"A"
            if len(self.received) == self.length:
                ok = zlib.crc32(bytes(self.received)) == self.image_crc
                self.outgoing += b"D" if ok else b"E"


FAST = dict(ready_timeout=0.3, ack_timeout=0.3, done_timeout=0.3, show_progress=False)


def test_odd_size_image():
    data = os.urandom(1000)  # not a multiple of 256 or of 8
    board = FakeBoard()
    send_firmware(board, data, **FAST)
    assert bytes(board.received) == data
    assert board.chunks == 4  # 256 + 256 + 256 + 232


def test_exact_multiple_of_chunk():
    data = os.urandom(512)
    board = FakeBoard()
    send_firmware(board, data, **FAST)
    assert bytes(board.received) == data
    assert board.chunks == 2


def test_realistic_size():
    data = os.urandom(5 * 1024 + 37)  # about the size of the blink app
    board = FakeBoard()
    send_firmware(board, data, **FAST)
    assert bytes(board.received) == data


def test_board_reports_error():
    board = FakeBoard(error_on_chunk=2)
    try:
        send_firmware(board, os.urandom(1000), **FAST)
    except BootloaderError as e:
        assert "'E'" in str(e) and "chunk 2" in str(e)
    else:
        raise AssertionError("expected BootloaderError")


def test_retry_after_bad_chunk():
    data = os.urandom(1000)
    board = FakeBoard()
    send_firmware(board, data, corrupt_chunk=2, **FAST)
    assert board.naks == 1
    assert bytes(board.received) == data


def test_image_is_encrypted_on_the_wire():
    data = bytes(1000)  # all zeros, easy to spot if it went out plain
    board = FakeBoard()
    sent = bytearray()
    real_write = board.write
    board.write = lambda d: (sent.extend(d), real_write(d))[1]
    send_firmware(board, data, **FAST)
    assert bytes(board.received) == data
    assert bytes(16) not in bytes(sent[24:])


def test_bad_image_crc_rejected():
    board = FakeBoard()
    try:
        send_firmware(board, os.urandom(1000), bad_image_crc=True, **FAST)
    except BootloaderError as e:
        assert "'E'" in str(e)
    else:
        raise AssertionError("expected BootloaderError")


def test_board_never_ready():
    board = FakeBoard(never_ready=True)
    try:
        send_firmware(board, os.urandom(100), **FAST)
    except BootloaderError as e:
        assert "'R'" in str(e)
    else:
        raise AssertionError("expected BootloaderError")


def test_empty_file_rejected():
    try:
        send_firmware(FakeBoard(), b"", **FAST)
    except ValueError:
        pass
    else:
        raise AssertionError("expected ValueError")


if __name__ == "__main__":
    tests = [f for name, f in sorted(globals().items()) if name.startswith("test_")]
    for t in tests:
        t()
        print(f"PASS  {t.__name__}")
    print(f"\nAll {len(tests)} tests passed.")