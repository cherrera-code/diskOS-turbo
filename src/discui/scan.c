#include "mpdc.h"

#include <dirent.h>
#include <disc/paths.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char **tops;
static int ntops, pct = -1;
static unsigned job;
static char first[256];
static bool moved;
static int64_t checked;

static void reset(void)
{
	for (int i = 0; i < ntops; i++)
		free(tops[i]);
	free(tops);
	tops = NULL;
	ntops = 0;
	pct = -1;
	first[0] = 0;
	moved = false;
}

static void load_tops(void)
{
	DIR *d = opendir(disc_music_root());
	struct dirent *e;
	int cap = 0;

	while (d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (ntops == cap) {
			cap = cap ? cap * 2 : 256;
			tops = realloc(tops, cap * sizeof(char *));
		}
		tops[ntops++] = strdup(e->d_name);
	}
	if (d)
		closedir(d);
}

static bool reading(char *top, size_t len)
{
	const char *root = disc_music_root();
	char dir[64], link[2048];
	struct stat st;
	size_t rn = strlen(root);
	FILE *f = fopen(disc_run_path("mpd.pid"), "r");
	struct dirent *e;
	bool found = false;
	int pid = 0;
	DIR *d;

	if (f) {
		if (fscanf(f, "%d", &pid) != 1)
			pid = 0;
		fclose(f);
	}
	snprintf(dir, sizeof(dir), "/proc/%d/fd", pid);
	d = pid > 0 ? opendir(dir) : NULL;
	while (d && !found && (e = readdir(d))) {
		char path[320];
		ssize_t n;
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		n = readlink(path, link, sizeof(link) - 1);
		if (n <= 0)
			continue;
		link[n] = 0;
		if (strncmp(link, root, rn) || link[rn] != '/' || stat(link, &st) || !S_ISDIR(st.st_mode))
			continue;
		const char *name = link + rn + 1, *slash = strchr(name, '/');
		snprintf(top, len, "%.*s", (int)(slash ? (size_t)(slash - name) : strlen(name)), name);
		found = top[0] != 0;
	}
	if (d)
		closedir(d);
	return found;
}

/* MPD walks the top-level folders in directory order: the folder it has open (played songs are files) gives the share */
int scan_percent(void)
{
	char top[256];
	int64_t now = mono_ms();

	if (!app.mpd.updating || app.mpd.update_id != job) {
		if (tops || pct >= 0)
			reset();
		job = app.mpd.update_id;
		if (!app.mpd.updating)
			return -1;
	}
	if (now - checked < 1000)
		return moved ? pct : -1;
	checked = now;
	if (!tops)
		load_tops();
	if (!ntops || !reading(top, sizeof(top)))
		return moved ? pct : -1;
	if (!first[0])
		snprintf(first, sizeof(first), "%s", top);
	else if (strcmp(first, top))
		moved = true;
	for (int i = 0; i < ntops; i++)
		if (!strcmp(tops[i], top)) {
			int p = i * 100 / ntops;
			if (p > pct)
				pct = p > 99 ? 99 : p;
			break;
		}
	return moved ? pct : -1;
}

void scan_status(char *out, size_t len)
{
	int p = scan_percent();

	if (p >= 0)
		snprintf(out, len, "Scanning… %d%%", p);
	else
		snprintf(out, len, "Scanning…");
}
