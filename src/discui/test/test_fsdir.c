#include "check.h"
#include "fsdir.h"
#include "mpdc.h"

#include <disc/paths.h>
#include <disc/settings.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct fixture {
	const char *key;
	const char *const *v;
	int n;
};

#define FIX(k, ...) { k, (const char *const[]){ __VA_ARGS__ }, sizeof((const char *const[]){ __VA_ARGS__ }) / sizeof(char *) }
#define NF(a) ((int)(sizeof(a) / sizeof(a[0])))

static const struct fixture subdirs[] = {
	FIX("Cue", "Live.cue", "x.cue", "emb.flac.cue", "ghost.cue"),
	FIX("Col", "DB", "FS", "img.cue"),
};

static const struct fixture sheets[] = {
	FIX("Cue/x.cue", "Cue/x.flac", "Cue/y.flac", "Other/z.flac", "Cue/x.flac"),
	FIX("Col/img.cue", "Col/img.flac"),
};

static const struct fixture tracks[] = {
	FIX("Cue/x.cue", "track001=Intro", "track002=Song", "track003=Outro"),
	FIX("Cue/emb.flac.cue", "track001=Embedded"),
	FIX("Col/img.cue", "track001=One", "track002=Two"),
};

static const struct fixture trees[] = {
	FIX("Col/DB", "Col/DB/b10.flac", "Col/DB/b2.flac", "Col/DB/.x.flac", "Col/DB/cover.jpg", "Col/DB/Disc 10/", "Col/DB/Disc 10/a.flac", "Col/DB/Disc 2/", "Col/DB/Disc 2/a.flac", "Col/DB/img.cue/", "Col/DB/img.cue/track002", "Col/DB/img.cue/track001", "Col/DB/img.cue/trackX", "Col/DB/.hid/", "Col/DB/.hid/z.flac"),
};

static const char *const tree[] = {
	"A/", "A/Sub 10/", "A/sub 2/", "A/.git/", "A/LOST.DIR/", "A/$RECYCLE.BIN/", "A/System Volume Information/", "A/EQ/", "A/Track 10.FLAC", "A/track 9.mp3", "A/song.opus", "A/notes.txt", "A/cover.jpg", "A/.dot.flac",
	"EQ/", "EQ/eq.flac", ".hidden/", ".hidden/h.flac",
	"Cue/", "Cue/Live.cue/", "Cue/Live.cue/live.flac", "Cue/x.cue", "Cue/x.flac", "Cue/y.flac", "Cue/emb.flac", "Cue/extra.mp3",
	"Nav/", "Nav/P/", "Nav/P/Q/", "Nav/P/Q/q.flac", "Nav/R/", "Nav/R/r.txt", "Nav/S/", "Nav/S/s.mp3",
	"Col/", "Col/1.flac", "Col/02.flac", "Col/new 3.flac", "Col/img.cue", "Col/img.flac", "Col/DB/", "Col/DB/disk.flac", "Col/FS/", "Col/FS/f.flac", "Col/FS/Deep/", "Col/FS/Deep/d.flac",
	"Many/", "Few/",
};

static char root[64];
static int subdirs_calls;

static int lookup(const struct fixture *f, int nf, const char *key, char ***out)
{
	*out = NULL;
	for (int i = 0; i < nf; i++)
		if (!strcmp(f[i].key, key)) {
			*out = malloc(f[i].n * sizeof(char *));
			for (int j = 0; j < f[i].n; j++)
				(*out)[j] = strdup(f[i].v[j]);
			return f[i].n;
		}
	return -1;
}

char *mpdc_uri_for_path(const char *abs)
{
	const char *r = disc_music_root();
	size_t n = strlen(r);

	if (!strncmp(abs, r, n) && (abs[n] == '/' || !abs[n]))
		return strdup(abs[n] ? abs + n + 1 : "");
	return NULL;
}

int mpdc_subdirs(const char *rel, char ***names)
{
	subdirs_calls++;
	return lookup(subdirs, NF(subdirs), rel, names);
}

int mpdc_playlist_files(const char *uri, char ***uris)
{
	return lookup(sheets, NF(sheets), uri, uris);
}

int mpdc_dir_tracks(const char *rel, char ***names, char ***labels)
{
	int n = lookup(tracks, NF(tracks), rel, names);

	*labels = n > 0 ? malloc(n * sizeof(char *)) : NULL;
	for (int i = 0; i < n; i++) {
		char *eq = strchr((*names)[i], '=');
		(*labels)[i] = strdup(eq + 1);
		*eq = 0;
	}
	return n;
}

int mpdc_listall(const char *rel, char ***paths, bool **is_dir)
{
	int n = lookup(trees, NF(trees), rel, paths);

	*is_dir = n > 0 ? malloc(n * sizeof(bool)) : NULL;
	for (int i = 0; i < n; i++) {
		size_t len = strlen((*paths)[i]);
		(*is_dir)[i] = (*paths)[i][len - 1] == '/';
		if ((*is_dir)[i])
			(*paths)[i][len - 1] = 0;
	}
	return n;
}

int mpdc_resolve(const char *dir, char *const *names, int n, char ***uris_out)
{
	char *rel = mpdc_uri_for_path(dir);
	int missing = 0;

	*uris_out = calloc(n + 1, sizeof(char *));
	for (int i = 0; i < n; i++) {
		bool miss = !strncmp(names[i], "new", 3);
		missing += miss;
		if (asprintf(&(*uris_out)[i], miss ? "file://%s/%s" : "%s/%s", miss ? dir : rel, names[i]) < 0)
			abort();
	}
	free(rel);
	return missing;
}

static const char *at(const char *rel)
{
	static char bufs[4][512];
	static int k;
	char *b = bufs[k++ % 4];

	snprintf(b, sizeof(bufs[0]), "%s%s%s", root, rel[0] ? "/" : "", rel);
	return b;
}

static void mk(const char *rel)
{
	char p[512];
	size_t n;
	FILE *f;

	snprintf(p, sizeof(p), "%s", at(rel));
	n = strlen(p);
	if (p[n - 1] == '/') {
		p[n - 1] = 0;
		CHECK(!mkdir(p, 0755));
	} else {
		CHECK((f = fopen(p, "w")));
		if (f)
			fclose(f);
	}
}

static bool names_are(const struct dirlist *l, const char *const *want, int n)
{
	if (l->n != n)
		return false;
	for (int i = 0; i < n; i++)
		if (strcmp(l->v[i].name, want[i]))
			return false;
	return true;
}

static int rm(const char *p, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st, (void)flag, (void)ftw;
	return remove(p);
}

int main(void)
{
	static const char *const a_names[] = { "EQ", "linkdir", "sub 2", "Sub 10", "link.flac", "song.opus", "track 9.mp3", "Track 10.FLAC" };
	static const char *const root_names[] = { "A", "Col", "Cue", "Few", "Many", "Nav" };
	static const char *const cue_names[] = { "Live.cue", "emb.flac.cue/track001", "extra.mp3", "x.cue/track001", "x.cue/track002", "x.cue/track003" };
	static const char *const col_flat[] = { "Col/1.flac", "Col/02.flac", "Col/img.cue/track001", "Col/img.cue/track002", NULL };
	static const char *const col_deep[] = { "Col/DB/b2.flac", "Col/DB/b10.flac", "Col/DB/img.cue/track001", "Col/DB/img.cue/track002", "Col/DB/Disc 2/a.flac", "Col/DB/Disc 10/a.flac", "Col/FS/f.flac", "Col/FS/Deep/d.flac" };
	const struct dirlist *l;
	char out[2048], dir[512], missing_uri[600], **uris;
	const char *f;
	int n, missing, calls;

	snprintf(root, sizeof(root), "/tmp/discui-fsdir-XXXXXX");
	if (!mkdtemp(root))
		return 1;
	setenv("DISC_MUSIC_ROOT", root, 1);
	for (int i = 0; i < NF(tree); i++)
		mk(tree[i]);
	CHECK(!symlink("Sub 10", at("A/linkdir")) && !symlink("song.opus", at("A/link.flac")) && !symlink("nowhere", at("A/broken.flac")));
	for (int i = 0; i < 65; i++) {
		char name[32];
		snprintf(name, sizeof(name), "%s/%02d.flac", i < 33 ? "Many" : "Few", i);
		mk(name);
	}

	CHECK(fsdir_is_audio("a.FLAC") && fsdir_is_audio("b.m4b") && fsdir_is_audio("c.wv") && fsdir_is_audio(".opus"));
	CHECK(!fsdir_is_audio("a.flac.txt") && !fsdir_is_audio("flac") && !fsdir_is_audio("a.cue") && !fsdir_is_audio("a.dsf"));

	l = fsdir_get(at("A"));
	CHECK(l->ok && l->ndirs == 4 && names_are(l, a_names, NF(a_names)));
	CHECK(l->v[0].dir && !l->v[4].dir && !l->v[4].cue && !l->v[4].label && l->v[7].letter == 'T');
	CHECK(set_put("lib.hidden", "1") == 0);
	CHECK(fsdir_get(at("A"))->n == 8);
	fsdir_invalidate();
	l = fsdir_get(at("A"));
	CHECK(l->n == 13 && l->ndirs == 8 && !strcmp(l->v[0].name, "$RECYCLE.BIN") && !strcmp(l->v[8].name, ".dot.flac"));
	CHECK(fsdir_get(root)->n == 7);
	CHECK(set_put("lib.hidden", "0") == 0);
	fsdir_invalidate();
	l = fsdir_get(root);
	CHECK(l->ok && l->ndirs == 6 && names_are(l, root_names, NF(root_names)));
	l = fsdir_get(at("nope"));
	CHECK(!l->ok && l->n == 0 && !strcmp(l->path, at("nope")));

	l = fsdir_get(at("Cue"));
	CHECK(l->ndirs == 1 && names_are(l, cue_names, NF(cue_names)));
	CHECK(l->v[1].cue && !strcmp(l->v[1].label, "Embedded") && l->v[3].cue && !strcmp(l->v[3].label, "Intro") && l->v[3].letter == 'I');
	CHECK(!l->v[2].cue && !l->v[2].label && !strcmp(l->v[5].label, "Outro"));

	calls = subdirs_calls;
	fsdir_get(at("Many"));
	CHECK(subdirs_calls == calls);
	fsdir_get(at("Few"));
	CHECK(subdirs_calls == calls + 1);

	snprintf(missing_uri, sizeof(missing_uri), "file://%s/new 3.flac", at("Col"));
	n = fsdir_collect(at("Col"), false, &uris, &missing);
	CHECK(n == 5 && missing == 1);
	for (int i = 0; i < n && i < 5; i++)
		CHECK(!strcmp(uris[i], col_flat[i] ? col_flat[i] : missing_uri));
	fsdir_free_strv(uris, n);
	n = fsdir_collect(at("Col"), true, &uris, &missing);
	CHECK(n == 5 + NF(col_deep) && missing == 1);
	for (int i = 5; i < n && i < 5 + NF(col_deep); i++)
		CHECK(!strcmp(uris[i], col_deep[i - 5]));
	fsdir_free_strv(uris, n);

	CHECK(fsdir_next_music(at("Nav/P/Q"), false, out, sizeof(out)) && !strcmp(out, at("Nav/S")));
	CHECK(fsdir_next_music(at("Nav"), false, out, sizeof(out)) && !strcmp(out, at("Nav/P/Q")));
	CHECK(fsdir_next_music(at("A"), false, out, sizeof(out)) && !strcmp(out, at("Col")));
	CHECK(!fsdir_next_music(at("Nav/S"), false, out, sizeof(out)));
	CHECK(fsdir_next_music(at("Nav/S"), true, out, sizeof(out)) && !strcmp(out, at("A")));
	CHECK(!fsdir_next_music("/tmp", true, out, sizeof(out)));
	snprintf(dir, sizeof(dir), "%sx", root);
	CHECK(!fsdir_next_music(dir, true, out, sizeof(out)));
	setenv("DISC_MUSIC_ROOT", at("Nav/P"), 1);
	CHECK(!fsdir_next_music(at("Nav/P/Q"), true, out, sizeof(out)));
	setenv("DISC_MUSIC_ROOT", root, 1);

	f = fsdir_split(at("Cue/x.cue/track002"), dir, sizeof(dir));
	CHECK(f && !strcmp(f, "x.cue/track002") && !strcmp(dir, at("Cue")));
	f = fsdir_split(at("Cue/emb.flac.cue/track001"), dir, sizeof(dir));
	CHECK(f && !strcmp(f, "emb.flac.cue/track001") && !strcmp(dir, at("Cue")));
	f = fsdir_split(at("Cue/Live.cue/live.flac"), dir, sizeof(dir));
	CHECK(f && !strcmp(f, "live.flac") && !strcmp(dir, at("Cue/Live.cue")));
	f = fsdir_split(at("A/song.opus"), dir, sizeof(dir));
	CHECK(f && !strcmp(f, "song.opus") && !strcmp(dir, at("A")));
	CHECK(!fsdir_split("song.opus", dir, sizeof(dir)));

	fsdir_invalidate();
	l = fsdir_get(at("A"));
	CHECK(fsdir_get(at("A")) == l && l->n == 8);
	mk("A/zz.flac");
	CHECK(fsdir_get(at("A"))->n == 8);
	for (int i = 0; i < 16; i++) {
		char name[16];
		snprintf(name, sizeof(name), "none%d", i);
		if (i == 7) {
			fsdir_get(at("A"));
			fsdir_get(at(name));
			CHECK(fsdir_get(at("A"))->n == 8);
		} else {
			fsdir_get(at(name));
		}
	}
	CHECK(fsdir_get(at("A"))->n == 9);

	fsdir_invalidate();
	nftw(root, rm, 16, FTW_DEPTH | FTW_PHYS);
	CHECK_DONE();
}
