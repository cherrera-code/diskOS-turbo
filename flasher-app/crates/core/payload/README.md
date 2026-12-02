# Payloads run on the Disc in mask-ROM mode

| File | What | Source | Licence |
|---|---|---|---|
| `spl.bin` | Stage 1: DRAM init, returns to the mask ROM. Loaded at `0xb2401000`, run at `0xb2401800`. sha256 `907f4c924d5d5a733e532cd07efec58f24baa566f104ab058f59686808579fb9` | diskOS `flash/disc_spl_lpddr3.bin` at commit `30d36f99`, built from U-Boot uboot-xburst `1060b516` plus diskOS's patches; source and recipe in diskOS `SPL_SOURCE.md` and `spl-src/` (https://github.com/b0hemia/diskOS) | GPL-2.0 (U-Boot). Its first 0x800 bytes hold a ~332-byte DDR parameter block captured from FiiO's factory configuration; diskOS lists its provenance as an open compliance item. |
| `writer.bin` | Stage 2: our NAND writer (`../../../writer/`), loaded and run at `0xa0c00000` | `make -C writer install` | GPL-3.0-or-later; SFC access adapted from diskOS `flash/my_write6.c` (GPL-3.0-or-later) |
