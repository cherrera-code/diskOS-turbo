#pragma once
#include <stddef.h>

char *doc_text(const void *buf, size_t n, const char *name, int force, int prior, int *used);
char *rtf_text(const char *buf, size_t n, int force, int prior, int *used);
char *html_text(const char *buf, size_t n, int force, int prior, int *used);
char *doc_section(const char *text, const char *title, int track, const char *const *others, int n_others);
