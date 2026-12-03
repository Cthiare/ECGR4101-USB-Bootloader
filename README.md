# Lab 3 — USB Bootloader (NUCLEO-L496ZG-P)

**Demo video:** _TODO: [YouTube (unlisted) link_](https://youtu.be/vfivcHcZRow)]

**Team:** Cheikh Thiare (setup, button + jump) · Mike Mallare (USB receive) · Eric Volotao (flash driver) · Grecia Villarreal(Python sender)

## Repository layout

```
Lab3_Bootloader/           CubeMX project, linked at 0x08000000 (64 KB)
Lab3_Application/          CubeMX blink app, linked at 0x08010000 (960 KB)
tools/firmware_sender.py   Python host that sends the .bin over USB CDC
tools/test_firmware_sender.py   Tests for the sender against a fake bootloader
```

## How it works

### Update-mode trigger
The bootloader enumerates as a USB CDC virtual COM port and waits. An update
starts when the PC sends the `"BOOT"` magic followed by the image length, the
image CRC32 and a 12-byte nonce. Until then the bootloader just sits idle, and the
User button launches the installed app (Requirement 4).

### Receiving and writing firmware
**USB side (`bootloader.c`, `CDC_Receive_FS()`):** the USB receive callback only
copies incoming bytes into a 2 KB ring buffer. All the real work happens in
`Bootloader_Process()` in the main loop, as a state machine:
IDLE → GOT_MAGIC → GOT_LENGTH → ERASING → RECEIVING → DONE. After the header it
erases the app region, replies `R`, then receives the image in chunk frames
(see Protocol), replying `A` after each one. A 5 s silence or any error replies
`E` and resets the state machine.

**Flash driver (`flash_if.c`):**
- **Erase:** the app region is pages 32–511 out of 512 (2 KB pages), but the L496
  has two banks of 256 pages, and the HAL numbers pages per bank. So the erase is
  bank 1 pages 32–255 (224 pages) and bank 2 pages 0–255 (256 pages), 480 in total.
  Pages 0–31 hold the bootloader and are never touched.
- **Write:** flash can only be programmed 8 bytes at a time, but USB delivers bytes in
  any amount. `FlashIF_Write()` collects bytes in an 8-byte buffer and programs
  each double word as soon as it's full, starting at `0x08010000`.
- **Finish:** if the image size isn't a multiple of 8, the last double word is
  padded with `0xFF` (same as erased flash) and written. Then the flash is locked.
- On any error the flash is locked and the bootloader replies `E`.

### Jumping to the application
On a User-button press (ignored mid-transfer) the bootloader checks the app's
vector table, de-initializes USB/clocks/peripherals, disables and clears all
interrupts, sets `SCB->VTOR = 0x08010000`, loads the app's MSP and branches to its
`Reset_Handler`. If there is no valid app, the red LED (LD3) blinks 3 times instead.

### Python sender
`tools/firmware_sender.py` opens the bootloader's COM port with pyserial, reads the
`.bin`, encrypts it, sends the header, waits for `R` (the erase takes ~10 s),
then sends the image in 256-byte frames, waiting for `A` after each one and
resending on `N`. It finishes when the board replies `D`.

## Protocol

| Step | Direction | Bytes |
|---|---|---|
| 1 | PC → board | `"BOOT"` + length (`uint32`) + CRC32 of the plain image (`uint32`) + 12-byte nonce, little-endian |
| 2 | board → PC | `'R'` after erase (~10 s) |
| 3 | PC → board | chunk frame: seq (1) · len (2) · encrypted data (≤256) · CRC32 of the data (4) |
| 4 | board → PC | `'A'` chunk written, `'N'` bad or incomplete frame (PC resends, up to 3 tries) |
| 5 | board → PC | `'D'` done and image CRC matches / `'E'` error |

## Bonus objectives

**A. Encryption (ChaCha20).** The sender encrypts the image with ChaCha20 and a new
random nonce for every update. The bootloader decrypts each byte in
`FlashIF_Write()` before it is programmed, so the chunk/ACK flow didn't change.
*Limitation:* the key is compiled into both the bootloader and the script, so
anyone with this repo or the bootloader binary has it. Fine for a lab; a real
product would use per-device keys or signed images.

**B. CRC check.** The header carries the CRC32 of the plain image. After writing,
the bootloader recomputes it over flash. On a mismatch it replies `E` and erases the
app's first page, so the button press blinks red instead of launching a bad image.

**C. Reliable transfer.** Every chunk has a sequence number and its own CRC32. A
corrupted or incomplete frame gets `N` and the PC resends it. If an `A` is lost
and the PC resends a chunk that was already written, the sequence number lets the
bootloader ACK it again without writing it twice.

Test options in the sender: `--corrupt-chunk N` (breaks one chunk once to show the
retry) and `--bad-image-crc` (the board must refuse the image).

## Build & flash

1. Build **Lab3_Bootloader** and flash it with the STM32Cube debugger
   (Run and Debug → STM32Cube: STM32 Launch STLink GDB Server), then stop the debugger.
2. Build **Lab3_Application** with `FAST_BLINK 0` and flash it the same way. The
   `.elf` is linked at `0x08010000`, so it lands in the right place.
3. Press RESET, then User: slow blink.
4. Set `FAST_BLINK 1` and rebuild. The build only makes an `.elf`, so create the
   `.bin` with objcopy (from the STM32Cube toolchain):
   ```
   arm-none-eabi-objcopy -O binary build/Debug/Lab3_Application.elf build/Debug/Lab3_Application.bin
   ```
5. Plug into the USB OTG FS port, press RESET, and run:
   ```
   pip install pyserial cryptography
   python tools/firmware_sender.py --port COM6 --bin Lab3_Application/build/Debug/Lab3_Application.bin
   ```
6. Press the User button → fast blink.
