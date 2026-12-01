#include <disc/lrc.h>
#include <disc/text.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_LINES 2000
#define MAX_LINE 1000

static const char *const credit_labels[] = {
	"作词", "作詞", "作曲", "编曲", "編曲", "词", "曲", "制作人", "製作人", "出品人", "监制", "監製", "录音", "錄音",
	"混音", "母带", "母帶", "和声", "和聲", "吉他", "贝斯", "貝斯", "鼓", "键盘", "鍵盤", "弦乐", "弦樂", "制作",
	"製作", "演唱", "原唱", "lyrics", "lyricist", "composer", "composed", "written", "arranger", "arranged",
	"producer", "produced", "mixed", "mixing", "mastered", "mastering", "vocals", "vocal", "guitars", "guitar",
	"bass", "drums",
};
static const char *const placeholders[] = { "纯音乐", "純音樂", "暂无歌词", "暫無歌詞", "没有填词", "沒有填詞" };

static bool digit(char c)
{
	return c >= '0' && c <= '9';
}

static int stamp(const char *p, char close, unsigned *ms)
{
	const char *q = p + 1;
	unsigned m = 0, s = 0, f = 0;
	int d;

	for (d = 0; d < 3 && digit(*q); d++)
		m = m * 10 + *q++ - '0';
	if (!d || *q++ != ':')
		return 0;
	for (d = 0; d < 2 && digit(*q); d++)
		s = s * 10 + *q++ - '0';
	if (!d)
		return 0;
	if ((*q == '.' || *q == ':') && digit(q[1])) {
		q++;
		for (d = 0; d < 3 && digit(*q); d++)
			f = f * 10 + *q++ - '0';
		while (digit(*q))
			q++;
		f = d == 1 ? f * 100 : d == 2 ? f * 10 : f;
	}
	if (*q == '-' && digit(q[1]))
		for (q++; digit(*q); q++)
			;
	if (*q != close)
		return 0;
	*ms = (m * 60 + s) * 1000 + f;
	return q + 1 - p;
}

static int meta(const char *p, long *offset, bool *is_offset)
{
	static const char *const keys[] = { "ar", "ti", "al", "au", "by", "re", "ve", "length", "offset", "id", "hash",
					    "la", "lang", "kana", "sign", "qq", "total", "tool", "#" };
	const char *q = p + 1;
	size_t k = 0;
	bool known = false;

	while ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || *q == '#')
		q++, k++;
	if (*q != ':')
		return 0;
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		known |= strlen(keys[i]) == k && !strncasecmp(p + 1, keys[i], k);
	if (!known)
		return 0;
	*is_offset = k == 6 && !strncasecmp(p + 1, "offset", 6);
	if (*is_offset)
		*offset = strtol(q + 1, NULL, 10);
	q = strchr(q, ']');
	return q ? q + 1 - p : 0;
}

bool lrc_has_stamps(const char *s)
{
	unsigned ms;

	for (const char *p = s; (p = strchr(p, '[')); p++)
		if (stamp(p, ']', &ms))
			return true;
	return false;
}

static char *clean_text(const char *s, size_t n)
{
	char *o = malloc(n + 1);
	size_t k = 0;
	unsigned ms;

	for (size_t i = 0; i < n;) {
		int l;
		if ((s[i] == '<' && (l = stamp(s + i, '>', &ms))) || (s[i] == '[' && (l = stamp(s + i, ']', &ms)))) {
			i += l;
			continue;
		}
		if (s[i] == '\t')
			o[k++] = ' ', i++;
		else
			o[k++] = s[i++];
	}
	while (k && (o[k - 1] == ' ' || o[k - 1] == '\r'))
		k--;
	o[k] = 0;
	if (k > MAX_LINE) {
		size_t c = MAX_LINE;
		while (c && ((unsigned char)o[c] & 0xc0) == 0x80)
			c--;
		o[c] = 0;
	}
	k = 0;
	while (o[k] == ' ')
		k++;
	if (k)
		memmove(o, o + k, strlen(o + k) + 1);
	return o;
}

static bool is_credit(const char *t)
{
	for (size_t i = 0; i < sizeof(credit_labels) / sizeof(credit_labels[0]); i++) {
		size_t n = strlen(credit_labels[i]);
		const char *p = t;
		if (strncasecmp(p, credit_labels[i], n))
			continue;
		p += n;
		if (((unsigned char)credit_labels[i][0] < 0x80) && ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')))
			continue;
		while (*p == ' ')
			p++;
		if (!strncasecmp(p, "by", 2) && (p[2] == ' ' || p[2] == ':'))
			for (p += 2; *p == ' '; p++)
				;
		if (*p == ':')
			p++;
		else if (!strncmp(p, "：", 3))
			p += 3;
		else
			continue;
		while (*p == ' ')
			p++;
		if (*p)
			return true;
	}
	for (size_t i = 0; i < sizeof(placeholders) / sizeof(placeholders[0]); i++)
		if (strstr(t, placeholders[i]))
			return true;
	return false;
}

static int letters(const char *s)
{
	int n = 0;
	uint32_t cp;

	while ((cp = utf8_next(&s)))
		n += uc_is_letter(cp) || (cp >= '0' && cp <= '9');
	return n;
}

struct vec {
	struct lyr_line *v;
	int n, cap;
	int *seq;
};

static void push(struct vec *v, unsigned ms, char *text)
{
	if (v->n >= MAX_LINES) {
		free(text);
		return;
	}
	if (v->n == v->cap) {
		v->cap = v->cap ? v->cap * 2 : 64;
		v->v = realloc(v->v, v->cap * sizeof(*v->v));
		v->seq = realloc(v->seq, v->cap * sizeof(*v->seq));
	}
	v->seq[v->n] = v->n;
	v->v[v->n++] = (struct lyr_line){ ms, text };
}

static char *join(char *a, const char *b)
{
	size_t n = strlen(a);
	if (!*b)
		return a;
	if (!n) {
		free(a);
		return strdup(b);
	}
	a = realloc(a, n + strlen(b) + 2);
	a[n] = '\n';
	strcpy(a + n + 1, b);
	return a;
}

static struct vec *sort_v;

static int by_time(const void *x, const void *y)
{
	int i = *(const int *)x, j = *(const int *)y;
	unsigned a = sort_v->v[i].ms, b = sort_v->v[j].ms;
	return a != b ? (a < b ? -1 : 1) : i - j;
}

static bool finish_synced(struct vec *v, struct lyrics *out)
{
	int *idx = malloc((v->n + 1) * sizeof(*idx)), k = 0, texts = 0;
	struct lyr_line *r = malloc((v->n + 1) * sizeof(*r));

	for (int i = 0; i < v->n; i++)
		idx[i] = i;
	sort_v = v;
	qsort(idx, v->n, sizeof(*idx), by_time);
	for (int i = 0; i < v->n; i++) {
		struct lyr_line *e = &v->v[idx[i]];
		if (is_credit(e->text)) {
			free(e->text);
			continue;
		}
		if (k && r[k - 1].ms == e->ms) {
			r[k - 1].text = join(r[k - 1].text, e->text);
			free(e->text);
			continue;
		}
		r[k++] = *e;
	}
	int m = 0;
	for (int i = 0; i < k; i++) {
		if (!r[i].text[0] && ((i + 1 < k && r[i + 1].ms - r[i].ms < 3000) || (m && !r[m - 1].text[0]))) {
			free(r[i].text);
			continue;
		}
		texts += r[i].text[0] != 0;
		r[m++] = r[i];
	}
	free(idx);
	free(v->v);
	free(v->seq);
	out->v = r;
	out->n = m;
	out->synced = true;
	if (texts < 2) {
		lrc_free(out);
		return false;
	}
	return true;
}

static bool finish_plain(struct vec *v, struct lyrics *out)
{
	int m = 0, nonempty = 0, lt = 0;

	for (int i = 0; i < v->n; i++) {
		char *t = v->v[i].text;
		if ((!t[0] && (!m || !v->v[m - 1].text[0])) || is_credit(t)) {
			free(t);
			continue;
		}
		nonempty += t[0] != 0;
		lt += letters(t);
		v->v[m++] = v->v[i];
	}
	while (m && !v->v[m - 1].text[0])
		free(v->v[--m].text);
	free(v->seq);
	out->v = v->v;
	out->n = m;
	out->synced = false;
	if (nonempty < 2 && lt < 20) {
		lrc_free(out);
		return false;
	}
	return true;
}

bool lrc_parse(const char *s, struct lyrics *out)
{
	struct vec tv = { 0 }, pv = { 0 };
	long offset = 0;
	int last_first = -1, last_n = 0, timed_text = 0;

	memset(out, 0, sizeof(*out));
	if (!s)
		return false;
	if (!strncmp(s, "\xef\xbb\xbf", 3))
		s += 3;
	while (*s) {
		size_t len = strcspn(s, "\r\n");
		const char *p = s, *end = s + len;
		unsigned stamps[16];
		int ns = 0;
		bool metaonly = false;

		while (p < end) {
			unsigned ms;
			long off;
			bool is_off;
			int l;
			while (p < end && (*p == ' ' || *p == '\t'))
				p++;
			if (p < end && *p == '[' && (l = stamp(p, ']', &ms))) {
				if (ns < 16)
					stamps[ns++] = ms;
				p += l;
			} else if (p < end && *p == '[' && !ns && (l = meta(p, &off, &is_off)) && p + l <= end) {
				if (is_off)
					offset = off;
				p += l;
				metaonly = true;
			} else {
				break;
			}
		}
		if (metaonly && !ns && p >= end) {
			s = *end == '\r' && end[1] == '\n' ? end + 2 : *end ? end + 1 : end;
			continue;
		}
		if (metaonly && !ns)
			p = s;
		char *text = clean_text(p, end - p);
		if (ns) {
			last_first = tv.n;
			for (int i = 0; i < ns; i++) {
				long t = (long)stamps[i] - offset;
				push(&tv, t < 0 ? 0 : (unsigned)t, strdup(text));
			}
			last_n = tv.n - last_first;
			timed_text += text[0] != 0;
		} else if (text[0] && last_first >= 0) {
			for (int i = last_first; i < last_first + last_n; i++)
				tv.v[i].text = join(tv.v[i].text, text);
		}
		push(&pv, 0, text);
		s = *end == '\r' && end[1] == '\n' ? end + 2 : *end ? end + 1 : end;
	}
	if (timed_text >= 2) {
		for (int i = 0; i < pv.n; i++)
			free(pv.v[i].text);
		free(pv.v);
		free(pv.seq);
		return finish_synced(&tv, out);
	}
	for (int i = 0; i < tv.n; i++)
		free(tv.v[i].text);
	free(tv.v);
	free(tv.seq);
	return finish_plain(&pv, out);
}

bool lrc_from_frags(const struct lyr_frag *f, int n, struct lyrics *out)
{
	struct vec tv = { 0 };
	bool words = false;

	memset(out, 0, sizeof(*out));
	for (int i = 0; i < n; i++)
		if (strpbrk(f[i].text, "\r\n"))
			words = true;
	for (int i = 0; i < n; i++) {
		const char *t = f[i].text;
		bool start = !words || !tv.n || *t == '\n' || *t == '\r';
		if (words && i && !start) {
			size_t pl = strlen(f[i - 1].text);
			start = pl && (f[i - 1].text[pl - 1] == '\n' || f[i - 1].text[pl - 1] == '\r');
		}
		while (*t == '\n' || *t == '\r')
			t++;
		char *c = words ? strndup(t, strcspn(t, "\r\n")) : clean_text(t, strcspn(t, "\r\n"));
		if (start) {
			push(&tv, f[i].ms, c);
		} else {
			size_t a = strlen(tv.v[tv.n - 1].text);
			tv.v[tv.n - 1].text = realloc(tv.v[tv.n - 1].text, a + strlen(c) + 1);
			strcpy(tv.v[tv.n - 1].text + a, c);
			free(c);
		}
	}
	for (int i = 0; words && i < tv.n; i++) {
		char *c = clean_text(tv.v[i].text, strlen(tv.v[i].text));
		free(tv.v[i].text);
		tv.v[i].text = c;
	}
	return finish_synced(&tv, out);
}

bool lrc_slice(struct lyrics *l, unsigned start, unsigned end)
{
	int m = 0, texts = 0;

	if (!l->synced)
		return l->n > 0;
	for (int i = 0; i < l->n; i++) {
		if (l->v[i].ms < start || (end && l->v[i].ms >= end)) {
			free(l->v[i].text);
			continue;
		}
		l->v[i].ms -= start;
		texts += l->v[i].text[0] != 0;
		l->v[m++] = l->v[i];
	}
	l->n = m;
	if (texts < 2) {
		lrc_free(l);
		return false;
	}
	return true;
}

void lrc_free(struct lyrics *l)
{
	for (int i = 0; i < l->n; i++)
		free(l->v[i].text);
	free(l->v);
	l->v = NULL;
	l->n = 0;
}
