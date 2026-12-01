#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

uint32_t utf8_next(const char **s);
int utf8_put(char *dst, uint32_t cp);
uint32_t uc_lower(uint32_t cp);
uint32_t uc_upper(uint32_t cp);
bool uc_is_letter(uint32_t cp);
bool utf8_valid(const char *s, size_t n, bool allow_cut);
size_t fold_key(char *out, size_t len, const char *s);
const char *skip_track_no(const char *s);
int nat_cmp(const char *a, const char *b);
uint32_t index_letter(const char *s);
bool has_suffix_ci(const char *s, const char *suffix);
bool filter_quote(char *out, size_t len, const char *v);
int year_of(const char *date);
