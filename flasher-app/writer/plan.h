/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The flash plan the host uploads to WR_PLAN (little-endian); mirrored by crates/core/src/maskrom/plan.rs. */
#ifndef PLAN_H
#define PLAN_H

#include "nand.h"
#include "proto.h"

struct base_part {
    u32 len;
    u8 sha[32];
};

struct plan {
    u32 magic, version, size, command;
    u32 nblocks, flags, blocks_per_step, mib_per_step;
    u8 image_sha[32];
    struct base_part base[3];
    u8 reserved[52];
    u8 self_sha[32];
};

_Static_assert(sizeof(struct plan) == PLAN_SIZE, "plan layout");

#endif
