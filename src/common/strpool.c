#include <disc/strpool.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define CHUNK (256 << 10)

struct chunk {
	struct chunk *next;
	size_t size;
};

struct strpool {
	struct chunk *chunks;
	char *pos, *end;
	char **slots;
	size_t cap, used;
};

static void *map(size_t size)
{
	void *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	return m == MAP_FAILED ? NULL : m;
}

static uint32_t hash(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h;
}

struct strpool *strpool_new(void)
{
	return calloc(1, sizeof(struct strpool));
}

char *strpool_add(struct strpool *p, const char *s)
{
	size_t len;
	char *d;

	if (!s)
		s = "";
	len = strlen(s) + 1;
	if ((size_t)(p->end - p->pos) < len) {
		size_t size = len + sizeof(struct chunk) > CHUNK ? len + sizeof(struct chunk) : CHUNK;
		struct chunk *c = map(size);
		if (!c)
			return NULL;
		c->next = p->chunks;
		c->size = size;
		p->chunks = c;
		p->pos = (char *)(c + 1);
		p->end = (char *)c + size;
	}
	d = p->pos;
	p->pos += len;
	return memcpy(d, s, len);
}

static int grow(struct strpool *p)
{
	size_t cap = p->cap ? p->cap * 2 : 1024;
	char **slots = map(cap * sizeof(*slots));

	if (!slots)
		return -1;
	for (size_t i = 0; i < p->cap; i++) {
		if (!p->slots[i])
			continue;
		size_t j = hash(p->slots[i]) & (cap - 1);
		while (slots[j])
			j = (j + 1) & (cap - 1);
		slots[j] = p->slots[i];
	}
	if (p->slots)
		munmap(p->slots, p->cap * sizeof(*slots));
	p->slots = slots;
	p->cap = cap;
	return 0;
}

char *strpool_intern(struct strpool *p, const char *s)
{
	size_t i;
	char *d;

	if (!s)
		s = "";
	if ((p->used + 1) * 2 > p->cap && grow(p))
		return NULL;
	for (i = hash(s) & (p->cap - 1); p->slots[i]; i = (i + 1) & (p->cap - 1))
		if (!strcmp(p->slots[i], s))
			return p->slots[i];
	if ((d = strpool_add(p, s))) {
		p->slots[i] = d;
		p->used++;
	}
	return d;
}

void strpool_free(struct strpool *p)
{
	struct chunk *c, *next;

	if (!p)
		return;
	for (c = p->chunks; c; c = next) {
		next = c->next;
		munmap(c, c->size);
	}
	if (p->slots)
		munmap(p->slots, p->cap * sizeof(*p->slots));
	free(p);
}
