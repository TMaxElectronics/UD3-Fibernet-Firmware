# FTP: progress of FLASH, and transfer speed

## FLASH and its progress lines

`FLASH <file>` on the FTP control connection writes a `.cyacd` image from the SD card to the UD3. It answers
`211 Finished` when the flash has run, whether it worked or not. The result is in `/UD3_flash.log`.

While it runs, the firmware sends progress as the lines of a multi-line reply (RFC 959): every line starts with `211-`,
and the reply ends with the line `211 Finished`.

```
211-PROGRESS enter 0 0
211-PROGRESS write 598 307334
211-PROGRESS write 21870 307334
...
211-PROGRESS write 307334 307334
211 Finished
```

Format of a line: `211-PROGRESS <phase> <done> <total>`, fields separated by one space, numbers in decimal.

| phase   | meaning                                                                                   | done, total |
|---------|-------------------------------------------------------------------------------------------|-------------|
| `enter` | The UD3 is restarted into its bootloader (3 s) and asked for its type. Sent once.         | 0, 0 |
| `write` | Rows are written and checked one by one (there is no separate erase or verify step).      | bytes of the image file that are through, size of the image file |

- `write` is sent once before the first row, then at most every 500 ms (`BOOT_PROGRESS_INTERVAL_MS`), and once with
  `done == total` after the last row of a flash without errors. A flash that fails stops sending and never reports
  `done == total`.
- Progress is counted in bytes of the file, not in rows: the rows are of about the same length, and the firmware would
  have to read the file twice to count them.
- A UD3 that is already in its bootloader skips the 3 s wait; `enter` is sent anyway.
- No line is sent if the flash does not start (`550 File not found`, `450 Another flash is running`, ...), or if the
  file does not begin with the header of a `.cyacd` image.

Clients that don't know the lines: a client that reads multi-line replies as RFC 959 describes skips them. Teslaterm
before this format skips every line that starts with three digits and `-`. Firmware before this format sends only
`211 Finished`; a client can't tell in advance, so it should show an estimate until the first `PROGRESS` line arrives.

New phases may be added later. A client should ignore lines with a phase it doesn't know.

The terminal command `boot <file>` runs the same flash without progress output.

## Transfer speed (RETR, LIST)

The IP stack runs with a TCP send window (`ipconfigUSE_TCP_WIN 1`), and the data connection gets a send buffer and a
send window of two segments (`FTP_openTranferSocket`). Before, the stack sent one segment and waited for its
acknowledgement before the next. A PC acknowledges every second segment at once and a single one only after a delay
(Windows: 40 to 200 ms), so a download ran at about one segment (1160 bytes) per delay: about 10 KB/s. With two
segments on their way the PC acknowledges at once.

Cost: 16 window segment descriptors on the heap (`ipconfigTCP_WIN_SEG_COUNT`), and 1160 bytes more send buffer
while a data connection is open.
