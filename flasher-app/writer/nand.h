/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SPI-NAND commands; sfc.c drives the X2000 SFC, sim/nandsim.c a simulated chip. All return 0 or a negative error. */
#ifndef NAND_H
#define NAND_H

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define FEAT_PROTECT 0xa0u
#define FEAT_CONFIG  0xb0u
#define FEAT_STATUS  0xc0u
#define ST_OIP       0x01u
#define ST_EFAIL     0x04u
#define ST_PFAIL     0x08u
#define CFG_ECC_EN   0x10u
#define NAND_PAGE    2048u

void nand_init(void);
int nand_reset(void);
int nand_read_id(u32 *id);
int nand_get_feature(u32 addr, u32 *val);
int nand_set_feature(u32 addr, u32 val);
/* page -> chip cache, waits until ready; *status = C0 afterwards */
int nand_page_read(u32 page, u32 *status);
/* len must be a multiple of 4 */
int nand_read_cache(u32 col, u32 *dst, u32 len);
/* WREN + PROGRAM LOAD (column 0, 2048 bytes) + PROGRAM EXECUTE + wait; *status = C0 */
int nand_program(u32 page, const u32 *src, u32 *status);
/* WREN + BLOCK ERASE + wait; *status = C0 */
int nand_erase(u32 block, u32 *status);
u32 cycles(void);

#endif
