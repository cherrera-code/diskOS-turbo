#include <disc/charset.h>
#include <disc/lyrics.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

struct stat_ent {
	char key[48];
	int n;
};

static struct stat_ent stats[256];
static int n_stats;

static void count(const char *k)
{
	for (int i = 0; i < n_stats; i++)
		if (!strcmp(stats[i].key, k)) {
			stats[i].n++;
			return;
		}
	if (n_stats < 256) {
		snprintf(stats[n_stats].key, sizeof(stats[n_stats].key), "%s", k);
		stats[n_stats++].n = 1;
	}
}

int main(int argc, char **argv)
{
	const char *root = NULL;
	int show = 0, total = 0, found = 0;
	bool quiet = false;
	double worst = 0, sum = 0;
	char line[8192], worst_path[1024] = "";
	struct lyr_ctx *cx = lyr_ctx_new();
	int argi = 1;
	bool files;

	for (; argi < argc && argv[argi][0] == '-'; argi++) {
		if (!strcmp(argv[argi], "--root") && argi + 1 < argc)
			root = argv[++argi];
		else if (!strcmp(argv[argi], "--show") && argi + 1 < argc)
			show = atoi(argv[++argi]);
		else if (!strcmp(argv[argi], "-q"))
			quiet = true;
	}
	files = argi < argc;
	for (;;) {
		char *f[6] = { 0 };
		if (files) {
			if (argi >= argc)
				break;
			f[0] = argv[argi++];
		} else if (fgets(line, sizeof(line), stdin)) {
			char *s = line, *t;
			line[strcspn(line, "\n")] = 0;
			for (int i = 0; i < 6 && s; i++) {
				f[i] = s;
				if ((t = strchr(s, '\t')))
					*t++ = 0;
				s = t;
			}
		} else {
			break;
		}
		struct lyr_query q = { .path = f[0], .title = f[1], .artist = f[2], .albumartist = f[3], .track = f[4], .album = f[5],
				       .root = root, .force = CS_NONE };
		char hint[1024];
		snprintf(hint, sizeof(hint), "%s %s", f[1] ? f[1] : "", f[2] ? f[2] : "");
		q.prior = cs_prior(hint);
		struct lyr_found r;
		double t0 = now_ms();
		bool ok = lyrics_find(cx, &q, &r);
		double dt = now_ms() - t0;
		total++;
		sum += dt;
		if (dt > worst) {
			worst = dt;
			snprintf(worst_path, sizeof(worst_path), "%s", f[0]);
		}
		if (ok) {
			char k[48];
			found++;
			snprintf(k, sizeof(k), "%s %s %s", r.src, r.cs, r.l.synced ? "synced" : "plain");
			count(k);
			if (!quiet)
				printf("OK\t%s\t%s\t%s\t%d\t%.1f\t%s\t%s\n", r.src, r.cs, r.l.synced ? "synced" : "plain", r.l.n, dt,
				       r.file, f[0]);
			for (int i = 0; i < show && i < r.l.n; i++)
				printf("  %u\t%s\n", r.l.v[i].ms, r.l.v[i].text);
			lyrics_found_free(&r);
		} else if (!quiet) {
			printf("--\t\t\t\t\t%.1f\t\t%s\n", dt, f[0]);
		}
	}
	fprintf(stderr, "files %d, lyrics %d, avg %.2f ms, worst %.1f ms (%s)\n", total, found, total ? sum / total : 0,
		worst, worst_path);
	for (int i = 0; i < n_stats; i++)
		fprintf(stderr, "%6d  %s\n", stats[i].n, stats[i].key);
	lyr_ctx_free(cx);
	return 0;
}
