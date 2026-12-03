# discfw-flasher

One program for Linux, macOS and Windows. It installs discfw on the FiiO Snowsky Disc, updates it, or puts the stock
firmware back. Start it without arguments to get a window. Give it a command to use it in a terminal.

## What it does

| Task | Player | Time |
|---|---|---|
| Install discfw | in mask-ROM mode | 1–2 minutes |
| Update discfw | runs discfw in Player mode | 1–2 minutes |
| Restore stock | in mask-ROM mode | about 3 minutes (estimate) |

Mask-ROM mode: turn the player off, hold Volume Down, plug in USB, release after 3 seconds. The screen stays black.
After a full write, unplug USB and hold Power for about 6 seconds.

All tasks write only the system partition (`mtd2`). The boot loader, the kernels and the recovery system are never
written. If a write fails, write again in mask-ROM mode.

Ready-made binaries and the discfw image `discfw-DATE-COMMIT.squashfs`: the [nightly release](https://github.com/olegantonyan/discfw/releases/tag/nightly) (built on every push to `master`).

## Commands

```
discfw-flasher install IMAGE      full write in mask-ROM mode
discfw-flasher update IMAGE       update a player that runs discfw
discfw-flasher restore-stock      full write of FiiO's V2.57 system (--zip FILE: use a downloaded FiiO update)
discfw-flasher probe              mask-ROM mode, read only: check the player, write nothing
discfw-flasher check IMAGE        check an image file
discfw-flasher udev --install     Linux: allow USB access without root
discfw-flasher gui IMAGE          open the window with an image already chosen
```

`IMAGE` is a discfw image (`*.squashfs`): `discfw-DATE-COMMIT.squashfs` from the nightly release, or `output/images/rootfs.squashfs` from your own build. Instead of `IMAGE`, `--latest` downloads the newest image from GitHub. Add `--yes` to skip the question before a write.

## How a full write works

1. The boot ROM loads a RAM loader (from diskOS) and our writer (`writer/`).
2. The writer checks that the kernel and the recovery system are FiiO V2.57. If not, it stops before it writes
   anything.
3. The image is uploaded. Only the used part is sent (about 22 MB for discfw). The writer checks its SHA-256.
4. The writer finds bad blocks the same way the Linux kernel does. It skips blocks that already hold the same data and
   writes the rest. It reads back every written block.
5. At the end it reads the whole image back and checks its SHA-256.

The writer works in short steps, so the program shows real progress and knows when it is done.

## Update

The same as `scripts/disc-update`. The image is copied to the player, the player starts it once from `/usr/data`, and
then `discflash` writes only the blocks that changed. The player must be in Player mode (USB DAC mode has no console).
On Windows the player needs a discfw image built on 2026-12-02 or later (USB class `0xef 02 01`).

## USB access

- Linux: the window offers to install `udev/70-discfw.rules`. Or run `discfw-flasher udev --install`.
- macOS: nothing to install.
- Windows: the window offers to install Microsoft's WinUSB driver for mask-ROM mode (needs administrator rights).

## Build

```
cargo build --release                         # target/release/discfw-flasher
cargo build --release --no-default-features   # command line only, no window
cargo test                                    # tests
make -C writer test                           # the writer on a simulated NAND
make -C writer install                        # rebuild the writer (Buildroot cross compiler)
scripts/build-linux                           # Linux binary that needs only glibc (container)
```

## License

GPL-3.0-or-later. Payloads: `crates/core/payload/README.md`. The flasher uses the same lock file as diskOS and
`disc-flash`, so only one program uses the player at a time.
