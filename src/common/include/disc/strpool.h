#ifndef DISC_STRPOOL_H
#define DISC_STRPOOL_H

struct strpool;

struct strpool *strpool_new(void);
char *strpool_add(struct strpool *p, const char *s);
char *strpool_intern(struct strpool *p, const char *s);
void strpool_free(struct strpool *p);

#endif
