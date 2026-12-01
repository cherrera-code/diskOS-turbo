#pragma once
#include <stddef.h>

enum { CS_NONE = -1, CS_UTF8, CS_UTF16LE, CS_UTF16BE, CS_UTF32LE, CS_UTF32BE };
enum { FAM_NONE, FAM_CYR, FAM_WEST, FAM_CE, FAM_GREEK, FAM_TR, FAM_BALTIC, FAM_JA, FAM_ZH, FAM_KO, FAM_OTHER };

int cs_by_name(const char *name);
const char *cs_name(int cs);
int cs_family(int cs);
int cs_prior(const char *utf8);
int cs_bom(const void *buf, size_t n, size_t *skip);
int cs_detect(const void *buf, size_t n, int prior);
char *cs_convert(const void *buf, size_t n, int cs);
char *cs_decode(const void *buf, size_t n, int force, int prior, int *used);
