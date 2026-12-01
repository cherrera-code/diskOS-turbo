#include "check.h"

#include <disc/strpool.h>
#include <string.h>

int main(void)
{
	struct strpool *p = strpool_new();
	char name[32], *first[5000], *big;
	static char huge[300 << 10];

	CHECK(!strcmp(strpool_add(p, NULL), ""));
	CHECK(strpool_intern(p, NULL) == strpool_intern(p, ""));

	char *a = strpool_add(p, "Therion");
	char *b = strpool_add(p, "Therion");
	CHECK(a != b && !strcmp(a, b));
	CHECK(strpool_intern(p, "Therion") == strpool_intern(p, "Therion"));
	CHECK(strpool_intern(p, "Therion") != strpool_intern(p, "Therion "));

	for (int i = 0; i < 5000; i++) {
		snprintf(name, sizeof(name), "Artist %d", i);
		first[i] = strpool_intern(p, name);
	}
	for (int i = 0; i < 5000; i++) {
		snprintf(name, sizeof(name), "Artist %d", i);
		CHECK(strpool_intern(p, name) == first[i]);
		CHECK(!strcmp(first[i], name));
	}

	memset(huge, 'x', sizeof(huge) - 1);
	big = strpool_add(p, huge);
	CHECK(big && strlen(big) == sizeof(huge) - 1);
	CHECK(!strcmp(strpool_add(p, "after"), "after"));
	CHECK(!strcmp(first[4999], "Artist 4999"));

	strpool_free(p);
	strpool_free(NULL);
	CHECK_DONE();
}
