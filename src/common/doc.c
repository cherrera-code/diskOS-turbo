#include <disc/charset.h>
#include <disc/doc.h>
#include <disc/text.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct sbuf {
	char *s;
	size_t n, cap;
};

static void sb_add(struct sbuf *b, const char *s, size_t n)
{
	if (b->n + n + 1 > b->cap) {
		b->cap = (b->n + n + 1) * 2;
		b->s = realloc(b->s, b->cap);
	}
	memcpy(b->s + b->n, s, n);
	b->n += n;
	b->s[b->n] = 0;
}

static void sb_cp(struct sbuf *b, uint32_t cp)
{
	char t[4];
	if (cp)
		sb_add(b, t, utf8_put(t, cp));
}

static char *sb_done(struct sbuf *b)
{
	if (!b->s)
		return strdup("");
	return b->s;
}

static bool letter(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int rtf_cs(int fcharset, int ansi)
{
	static const struct {
		int fc;
		const char *cs;
	} map[] = { { 77, "MACINTOSH" }, { 128, "CP932" }, { 129, "CP949" }, { 134, "GB18030" }, { 136, "CP950" },
		    { 161, "CP1253" }, { 162, "CP1254" }, { 163, "CP1258" }, { 177, "CP1255" }, { 178, "CP1256" },
		    { 186, "CP1257" }, { 204, "CP1251" }, { 222, "CP874" }, { 238, "CP1250" }, { 254, "CP437" },
		    { 255, "CP850" } };
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (map[i].fc == fcharset)
			return cs_by_name(map[i].cs);
	return ansi;
}

static int ansicpg(long n)
{
	char name[16];

	if (n == 10000)
		return cs_by_name("MACINTOSH");
	if (n == 10007)
		return cs_by_name("MACCYRILLIC");
	if (n == 20866)
		return cs_by_name("KOI8-R");
	if (n == 936 || n == 54936)
		return cs_by_name("GB18030");
	if (n == 65001)
		return CS_UTF8;
	snprintf(name, sizeof(name), "CP%ld", n);
	return cs_by_name(name);
}

#define FONTS 256
#define DEPTH 64

struct rtf {
	struct sbuf out, pend, unk;
	int pend_cs, ansi, deff, fonts[FONTS];
	bool unk_mode, unk_high, ignore_fonts;
	int unk_cs, used;
};

static void flush(struct rtf *r)
{
	char *u;

	if (!r->pend.n)
		return;
	if (r->pend_cs == CS_NONE) {
		if (r->unk_mode)
			sb_add(&r->unk, r->pend.s, r->pend.n), r->unk_high = true;
		u = cs_convert(r->pend.s, r->pend.n, r->unk_cs >= 0 ? r->unk_cs : cs_by_name("CP1252"));
	} else {
		u = cs_convert(r->pend.s, r->pend.n, r->pend_cs);
		if (r->used == CS_NONE)
			r->used = r->pend_cs;
	}
	if (u)
		sb_add(&r->out, u, strlen(u));
	free(u);
	r->pend.n = 0;
}

static void byte(struct rtf *r, int cs, unsigned char c)
{
	if (r->pend.n && r->pend_cs != cs)
		flush(r);
	r->pend_cs = cs;
	sb_add(&r->pend, (const char *)&c, 1);
}

static void emit(struct rtf *r, uint32_t cp)
{
	flush(r);
	sb_cp(&r->out, cp);
	if (r->unk_mode && cp < 0x80) {
		char c = cp;
		sb_add(&r->unk, &c, 1);
	}
}

static bool skip_dest(const char *w)
{
	static const char *const d[] = { "fonttbl", "colortbl", "stylesheet", "info", "pict", "object", "header",
					 "headerl", "headerr", "headerf", "footer", "footerl", "footerr", "footerf",
					 "footnote", "fldinst", "listtable", "listoverridetable", "rsidtbl", "xmlnstbl",
					 "themedata", "colorschememapping", "latentstyles", "datastore", "generator",
					 "revtbl", "filetbl", "pgdsctbl", "bkmkstart", "bkmkend", "nonshppict", "shp",
					 "objdata", "mmathPr", "wgrffmtfilter", "xe", "tc", "private" };
	for (size_t i = 0; i < sizeof(d) / sizeof(d[0]); i++)
		if (!strcmp(w, d[i]))
			return true;
	return false;
}

static void rtf_run(struct rtf *r, const char *b, size_t n)
{
	struct {
		bool skip, fonttbl;
		int font, uc;
	} st[DEPTH];
	int depth = 0, skip_chars = 0, cur_font_def = -1;

	memset(st, 0, sizeof(st));
	st[0].font = -1;
	st[0].uc = 1;
	for (size_t i = 0; i < n;) {
		char c = b[i];
		bool skip = st[depth].skip;
		int cs;

		if (c == '{') {
			if (depth + 1 < DEPTH) {
				st[depth + 1] = st[depth];
				depth++;
			}
			i++;
			continue;
		}
		if (c == '}') {
			if (depth)
				depth--;
			i++;
			continue;
		}
		if (c == '\r' || c == '\n') {
			i++;
			continue;
		}
		cs = r->ignore_fonts ? CS_NONE
		     : st[depth].font >= 0 && st[depth].font < FONTS && r->fonts[st[depth].font] != CS_NONE - 1
			     ? r->fonts[st[depth].font]
			     : r->ansi;
		if (c != '\\') {
			i++;
			if (skip)
				continue;
			if (skip_chars > 0) {
				skip_chars--;
				continue;
			}
			if ((unsigned char)c >= 0x80)
				byte(r, cs, c);
			else
				emit(r, c == '\t' ? ' ' : (unsigned char)c);
			continue;
		}
		i++;
		if (i >= n)
			break;
		c = b[i];
		if (!letter(c)) {
			i++;
			if (c == '\'' && i + 1 < n) {
				unsigned v = (unsigned)strtoul((char[]){ b[i], b[i + 1], 0 }, NULL, 16);
				i += 2;
				if (skip)
					continue;
				if (skip_chars > 0) {
					skip_chars--;
					continue;
				}
				byte(r, cs, v);
			} else if (c == '*') {
				st[depth].skip = true;
			} else if (!skip && (c == '\\' || c == '{' || c == '}')) {
				emit(r, (unsigned char)c);
			} else if (!skip && c == '~') {
				emit(r, ' ');
			} else if (!skip && c == '_') {
				emit(r, '-');
			}
			continue;
		}
		char w[32];
		size_t k = 0;
		long num = 0;
		bool has = false, neg = false;
		while (i < n && letter(b[i])) {
			if (k < sizeof(w) - 1)
				w[k++] = b[i];
			i++;
		}
		w[k] = 0;
		if (i < n && b[i] == '-')
			neg = true, i++;
		while (i < n && b[i] >= '0' && b[i] <= '9')
			num = num * 10 + b[i++] - '0', has = true;
		if (neg)
			num = -num;
		if (i < n && b[i] == ' ')
			i++;
		if (!strcmp(w, "fonttbl")) {
			st[depth].fonttbl = true;
			st[depth].skip = true;
		} else if (skip_dest(w)) {
			st[depth].skip = true;
		} else if (!strcmp(w, "f") && has) {
			if (st[depth].fonttbl) {
				cur_font_def = num;
				if (num >= 0 && num < FONTS && r->fonts[num] == CS_NONE - 1)
					r->fonts[num] = r->ansi;
			} else {
				st[depth].font = num;
			}
		} else if (!strcmp(w, "fcharset") && st[depth].fonttbl && cur_font_def >= 0 && cur_font_def < FONTS) {
			r->fonts[cur_font_def] = num == 0 || num == 1 || num == 2 ? r->ansi : rtf_cs(num, r->ansi);
		} else if (!strcmp(w, "ansicpg") && has) {
			int a = ansicpg(num);
			if (a >= 0)
				r->ansi = a;
		} else if (!strcmp(w, "deff") && has) {
			r->deff = num;
			st[depth].font = num;
		} else if (!strcmp(w, "plain")) {
			st[depth].font = r->deff;
		} else if (!strcmp(w, "uc") && has) {
			st[depth].uc = num;
		} else if (!strcmp(w, "u") && has) {
			if (!skip) {
				emit(r, (uint32_t)(num < 0 ? num + 65536 : num));
				skip_chars = st[depth].uc;
			}
		} else if (skip) {
			continue;
		} else if (!strcmp(w, "par") || !strcmp(w, "line") || !strcmp(w, "sect") || !strcmp(w, "page") ||
			   !strcmp(w, "row")) {
			emit(r, '\n');
		} else if (!strcmp(w, "tab") || !strcmp(w, "cell") || !strcmp(w, "emspace") || !strcmp(w, "enspace")) {
			emit(r, ' ');
		} else if (!strcmp(w, "rquote")) {
			emit(r, 0x2019);
		} else if (!strcmp(w, "lquote")) {
			emit(r, 0x2018);
		} else if (!strcmp(w, "ldblquote")) {
			emit(r, 0x201c);
		} else if (!strcmp(w, "rdblquote")) {
			emit(r, 0x201d);
		} else if (!strcmp(w, "emdash")) {
			emit(r, 0x2014);
		} else if (!strcmp(w, "endash")) {
			emit(r, 0x2013);
		} else if (!strcmp(w, "bullet")) {
			emit(r, 0x2022);
		}
	}
	flush(r);
}

static char *tidy(char *s)
{
	char *o = s, *p = s;
	int nl = 0;

	while (*p == '\n' || *p == ' ')
		p++;
	while (*p) {
		if (*p == '\n') {
			while (o > s && o[-1] == ' ')
				o--;
			if (++nl <= 2)
				*o++ = '\n';
			p++;
			while (*p == ' ')
				p++;
			continue;
		}
		nl = 0;
		*o++ = *p++;
	}
	while (o > s && (o[-1] == '\n' || o[-1] == ' '))
		o--;
	*o = 0;
	return s;
}

static bool mixed_script(const char *s)
{
	int mixed = 0, cyr = 0;
	bool lat = false, cy = false;
	uint32_t cp;

	do {
		cp = utf8_next(&s);
		if (cp && uc_is_letter(cp) && cp < 0x530) {
			if (cp >= 0x400)
				cy = true;
			else
				lat = true;
			continue;
		}
		mixed += lat && cy;
		cyr += cy;
		lat = cy = false;
	} while (cp);
	return mixed >= 3 && mixed * 5 >= cyr;
}

char *rtf_text(const char *b, size_t n, int force, int prior, int *used)
{
	struct rtf r;

	memset(&r, 0, sizeof(r));
	r.ansi = CS_NONE;
	r.unk_cs = CS_NONE;
	r.used = CS_NONE;
	r.unk_mode = true;
	for (int i = 0; i < FONTS; i++)
		r.fonts[i] = CS_NONE - 1;
	rtf_run(&r, b, n);
	if (!r.unk_high && r.out.s && mixed_script(r.out.s)) {
		free(r.out.s);
		free(r.pend.s);
		free(r.unk.s);
		memset(&r, 0, sizeof(r));
		r.ansi = CS_NONE;
		r.unk_cs = CS_NONE;
		r.used = CS_NONE;
		r.unk_mode = true;
		r.ignore_fonts = true;
		for (int i = 0; i < FONTS; i++)
			r.fonts[i] = CS_NONE - 1;
		rtf_run(&r, b, n);
	}
	if (r.unk_high) {
		int cs = force >= 0 ? force : cs_detect(r.unk.s, r.unk.n, prior);
		bool ign = r.ignore_fonts;
		free(r.out.s);
		free(r.pend.s);
		free(r.unk.s);
		memset(&r, 0, sizeof(r));
		r.ansi = CS_NONE;
		r.unk_cs = cs;
		r.used = CS_NONE;
		r.ignore_fonts = ign;
		for (int i = 0; i < FONTS; i++)
			r.fonts[i] = CS_NONE - 1;
		rtf_run(&r, b, n);
		if (used)
			*used = cs;
	} else if (used) {
		*used = r.used != CS_NONE ? r.used : CS_UTF8;
	}
	free(r.pend.s);
	free(r.unk.s);
	return tidy(sb_done(&r.out));
}

static const char *const latin1_names[] = {
	"nbsp", "iexcl", "cent", "pound", "curren", "yen", "brvbar", "sect", "uml", "copy", "ordf", "laquo",
	"not", "shy", "reg", "macr", "deg", "plusmn", "sup2", "sup3", "acute", "micro", "para", "middot",
	"cedil", "sup1", "ordm", "raquo", "frac14", "frac12", "frac34", "iquest", "Agrave", "Aacute", "Acirc", "Atilde",
	"Auml", "Aring", "AElig", "Ccedil", "Egrave", "Eacute", "Ecirc", "Euml", "Igrave", "Iacute", "Icirc", "Iuml",
	"ETH", "Ntilde", "Ograve", "Oacute", "Ocirc", "Otilde", "Ouml", "times", "Oslash", "Ugrave", "Uacute", "Ucirc",
	"Uuml", "Yacute", "THORN", "szlig", "agrave", "aacute", "acirc", "atilde", "auml", "aring", "aelig", "ccedil",
	"egrave", "eacute", "ecirc", "euml", "igrave", "iacute", "icirc", "iuml", "eth", "ntilde", "ograve", "oacute",
	"ocirc", "otilde", "ouml", "divide", "oslash", "ugrave", "uacute", "ucirc", "uuml", "yacute", "thorn", "yuml",
};

static uint32_t entity(const char *p, size_t *len)
{
	static const struct {
		const char *n;
		uint32_t cp;
	} more[] = { { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' },
		     { "ndash", 0x2013 }, { "mdash", 0x2014 }, { "hellip", 0x2026 }, { "lsquo", 0x2018 },
		     { "rsquo", 0x2019 }, { "ldquo", 0x201c }, { "rdquo", 0x201d }, { "bdquo", 0x201e },
		     { "sbquo", 0x201a }, { "bull", 0x2022 }, { "trade", 0x2122 }, { "euro", 0x20ac } };
	const char *q = p + 1;
	char name[12];
	size_t k = 0;

	if (*q == '#') {
		uint32_t v = 0;
		bool hex = q[1] == 'x' || q[1] == 'X';
		q += hex ? 2 : 1;
		while ((*q >= '0' && *q <= '9') || (hex && ((*q >= 'a' && *q <= 'f') || (*q >= 'A' && *q <= 'F')))) {
			v = v * (hex ? 16 : 10) + (*q <= '9' ? *q - '0' : (*q | 32) - 'a' + 10);
			q++;
		}
		if (*q == ';')
			q++;
		*len = q - p;
		return v > 0x10ffff ? 0xfffd : v;
	}
	while (k < sizeof(name) - 1 && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9')))
		name[k++] = *q++;
	name[k] = 0;
	if (*q != ';')
		return 0;
	*len = q + 1 - p;
	for (size_t i = 0; i < sizeof(more) / sizeof(more[0]); i++)
		if (!strcmp(name, more[i].n))
			return more[i].cp;
	for (size_t i = 0; i < sizeof(latin1_names) / sizeof(latin1_names[0]); i++)
		if (!strcmp(name, latin1_names[i]))
			return 0xa0 + i;
	return 0;
}

static int meta_charset(const char *b, size_t n)
{
	size_t lim = n < 4096 ? n : 4096;

	for (size_t i = 0; i + 8 < lim; i++) {
		if (strncasecmp(b + i, "charset", 7))
			continue;
		const char *p = b + i + 7;
		char name[32];
		size_t k = 0;
		while (*p == ' ' || *p == '=' || *p == '"' || *p == '\'')
			p++;
		while (k < sizeof(name) - 1 && p < b + lim && (letter(*p) || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
			name[k++] = *p++;
		name[k] = 0;
		if (k) {
			int cs = cs_by_name(name);
			if (cs != CS_NONE)
				return cs;
		}
	}
	return CS_NONE;
}

static char *find_ci(const char *h, const char *needle)
{
	size_t n = strlen(needle);

	for (; *h; h++)
		if (!strncasecmp(h, needle, n))
			return (char *)h;
	return NULL;
}

static bool tag_is(const char *t, const char *name)
{
	size_t n = strlen(name);
	return !strncasecmp(t, name, n) && !letter(t[n]) && !(t[n] >= '0' && t[n] <= '9');
}

char *html_text(const char *b, size_t n, int force, int prior, int *used)
{
	static const char *const paras[] = { "p", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "pre", "hr" };
	static const char *const lines[] = { "div", "tr", "li", "table", "dd", "dt", "ul", "ol", "center" };
	int cs = meta_charset(b, n), u;
	char *src, *p;
	struct sbuf o = { 0 };
	bool pre = false, space = false;

	if (cs_bom(b, n, NULL) != CS_NONE || cs == CS_NONE || cs == CS_UTF8) {
		src = cs_decode(b, n, force, prior, &u);
		cs = u;
	} else {
		bool ascii = true;
		for (size_t i = 0; i < n && ascii; i++)
			ascii = (unsigned char)b[i] < 0x80;
		if (!ascii && utf8_valid(b, n, true))
			cs = CS_UTF8;
		src = cs_convert(b, n, cs);
	}
	if (used)
		*used = cs;
	if (!src)
		return NULL;
	for (p = src; *p;) {
		if (!strncmp(p, "<!--", 4)) {
			char *e = strstr(p + 4, "-->");
			p = e ? e + 3 : p + strlen(p);
			continue;
		}
		if (*p == '<') {
			char *t = p + 1, *e = strchr(p, '>');
			bool close = *t == '/';
			if (!e)
				break;
			if (close)
				t++;
			if (!close && (tag_is(t, "script") || tag_is(t, "style") || tag_is(t, "head") || tag_is(t, "title"))) {
				char end[16];
				snprintf(end, sizeof(end), "</%.*s", (int)strcspn(t, " \t\r\n>"), t);
				char *f = find_ci(e, end);
				p = f ? strchr(f, '>') ? strchr(f, '>') + 1 : f + strlen(f) : e + 1;
				continue;
			}
			if (tag_is(t, "pre"))
				pre = !close;
			int need = !close && tag_is(t, "br") ? -1 : 0;
			for (size_t i = 0; !need && i < sizeof(paras) / sizeof(paras[0]); i++)
				if (tag_is(t, paras[i]))
					need = 2;
			for (size_t i = 0; !need && i < sizeof(lines) / sizeof(lines[0]); i++)
				if (tag_is(t, lines[i]))
					need = 1;
			if (need < 0)
				sb_add(&o, "\n", 1);
			while (need > 0 && o.n && !(o.n >= (size_t)need && !memcmp(o.s + o.n - need, "\n\n", need)))
				sb_add(&o, "\n", 1);
			if (need)
				space = false;
			p = e + 1;
			continue;
		}
		if (*p == '&') {
			size_t l = 0;
			uint32_t cp = entity(p, &l);
			if (cp && l) {
				if (space)
					sb_add(&o, " ", 1), space = false;
				sb_cp(&o, cp == 0xa0 ? ' ' : cp);
				p += l;
				continue;
			}
		}
		if (!pre && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
			space = o.n && o.s[o.n - 1] != '\n';
			p++;
			continue;
		}
		if (pre && *p == '\r') {
			p++;
			continue;
		}
		if (space)
			sb_add(&o, " ", 1), space = false;
		sb_add(&o, p, 1);
		p++;
	}
	free(src);
	return tidy(sb_done(&o));
}

char *doc_text(const void *buf, size_t n, const char *name, int force, int prior, int *used)
{
	const char *b = buf;
	size_t skip = 0;

	cs_bom(b, n, &skip);
	if (n - skip >= 5 && !strncmp(b + skip, "{\\rtf", 5))
		return rtf_text(b + skip, n - skip, force, prior, used);
	if (name && (has_suffix_ci(name, ".htm") || has_suffix_ci(name, ".html")))
		return html_text(b, n, force, prior, used);
	return cs_decode(b, n, force, prior, used);
}

static char *key_of(const char *s, bool strip_paren, bool strip_no)
{
	char tmp[512], *k = malloc(512);
	size_t n;

	if (strip_no)
		s = skip_track_no(s);
	snprintf(tmp, sizeof(tmp), "%s", s);
	n = strlen(tmp);
	while (n && (tmp[n - 1] == ' ' || tmp[n - 1] == '\r'))
		tmp[--n] = 0;
	if (strip_paren)
		while (n && (tmp[n - 1] == ')' || tmp[n - 1] == ']')) {
			char open = tmp[n - 1] == ')' ? '(' : '[';
			char *o = strrchr(tmp, open);
			if (!o || o == tmp)
				break;
			*o = 0;
			n = strlen(tmp);
			while (n && tmp[n - 1] == ' ')
				tmp[--n] = 0;
		}
	fold_key(k, 512, tmp);
	return k;
}

static int heading_no(const char *l)
{
	int v = 0, d = 0;

	while (*l == ' ' || *l == '\t')
		l++;
	while (*l >= '0' && *l <= '9' && d < 3)
		v = v * 10 + *l++ - '0', d++;
	if (!d)
		return -1;
	if (*l == '.' || *l == ')')
		l++;
	else if (*l == '-')
		l++;
	else if (!strncmp(l, " - ", 3) || !strncmp(l, " -", 2))
		l += 2;
	else
		return -1;
	while (*l == ' ' || *l == '.')
		l++;
	return (unsigned char)*l >= 0x80 || letter(*l) || *l == '"' || *l == '(' ? v : -1;
}

static bool blank(const char *l)
{
	return !l[strspn(l, " \t\r")];
}

char *doc_section(const char *text, const char *title, int track, const char *const *others, int n_others)
{
	char **lines = NULL, *copy = strdup(text), *l, *best = NULL;
	char *tk = key_of(title, false, true), *tkp = key_of(title, true, true);
	char **ok = calloc(n_others + 1, sizeof(*ok)), **k, **kp;
	int n = 0, cap = 0, best_len = 0, *head, *other;

	for (int i = 0; i < n_others; i++)
		ok[i] = key_of(others[i], true, true);
	for (l = copy;;) {
		char *e = strchr(l, '\n');
		if (n == cap)
			lines = realloc(lines, (cap = cap ? cap * 2 : 256) * sizeof(*lines));
		lines[n++] = l;
		if (!e)
			break;
		*e = 0;
		l = e + 1;
	}
	k = calloc(n, sizeof(*k));
	kp = calloc(n, sizeof(*kp));
	head = calloc(n, sizeof(*head));
	other = calloc(n, sizeof(*other));
	for (int i = 0; i < n; i++) {
		head[i] = heading_no(lines[i]);
		if (strlen(lines[i]) > 160 || blank(lines[i]))
			continue;
		k[i] = key_of(lines[i], false, true);
		kp[i] = key_of(lines[i], true, true);
		for (int o = 0; o < n_others && !other[i]; o++)
			other[i] = ok[o][0] && strcmp(ok[o], tkp) && !strcmp(kp[i], ok[o]);
	}
	for (int i = 0; tk[0] && i < n; i++) {
		if (!k[i] || !((k[i][0] && !strcmp(k[i], tk)) || (kp[i][0] && !strcmp(kp[i], tkp)) ||
			       (track > 0 && head[i] == track && strlen(tkp) >= 6 && strstr(k[i], tkp) == k[i])))
			continue;
		int j = i + 1, len = 0;
		for (; j < n; j++) {
			if (other[j] || (head[j] >= 0 && head[j] != track && strlen(lines[j]) <= 100))
				break;
			len += !blank(lines[j]);
		}
		if (len >= 2 && len > best_len) {
			struct sbuf b = { 0 };
			for (int m = i + 1; m < j; m++) {
				sb_add(&b, lines[m], strlen(lines[m]));
				sb_add(&b, "\n", 1);
			}
			free(best);
			best = tidy(sb_done(&b));
			best_len = len;
		}
	}
	for (int i = 0; i < n; i++) {
		free(k[i]);
		free(kp[i]);
	}
	free(k);
	free(kp);
	free(head);
	free(other);
	for (int i = 0; i < n_others; i++)
		free(ok[i]);
	free(ok);
	free(lines);
	free(copy);
	free(tk);
	free(tkp);
	return best;
}
