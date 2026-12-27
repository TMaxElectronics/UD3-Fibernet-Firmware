# FTP: XCRC, the checksum of a file on the card

`XCRC <file>` on the FTP control connection calculates the CRC-32 of a file on the SD card. A client that has uploaded
a file compares the value with the CRC-32 of what it sent, instead of downloading the file again.

There is no data connection. The path is handled as for `RETR`: it may contain spaces and is relative to the working
directory.

```
XCRC image.cyacd
250 3A1F00C7 307334
```

## Replies

| reply | meaning |
|-------|---------|
| `250 <CRC> <size>` | `<CRC>`: 8 hexadecimal digits, upper case, leading zeros kept. `<size>`: bytes read, decimal. An empty file gives `250 00000000 0`. |
| `504 Missing file name` | `XCRC` without an argument. A client can use this to find out whether the firmware knows the command (an older firmware answers `502 Command not implemented`). The text is fixed. |
| `550 File not found` | no such file, or the name is a directory |
| `550 Can't open the file: <reason> (<n>)` | the file is there but can't be opened |
| `451 Read error: <reason> (<n>)` | the card failed while the file was opened or read (`<n>` is the FatFs result code, 1 = the card does not respond) |
| `451 Out of memory` | less than 5000 bytes of heap free |

## The checksum

CRC-32 as used by zlib, PNG and Ethernet: polynomial 0xEDB88320 (reflected), start value 0xFFFFFFFF, final XOR
0xFFFFFFFF. The nine characters `123456789` give `CBF43926`.

The firmware calculates it four bits at a time with a table of 16 entries (64 bytes of flash), over blocks of 1024
bytes read from the card.

## Time

Not measured on a board. By calculation the card is read at 250 to 400 KB/s (24 MHz SPI, one sector at a time with a
wait of up to 1 ms for each), and the CRC adds about 0.3 ms per KB, so a 630 KB file takes 2 to 5 seconds, longer when
other tasks are busy. The reply comes when the whole file is through; there are no progress lines. A client should
wait at least 30 s for a file of that size.

## What it does not check

The CRC is calculated from what the card returns when the file is read, so it covers the upload and the write to the
card. It does not replace the check of the image itself that the bootloaders do.
