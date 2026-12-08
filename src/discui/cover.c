#include "mpdc.h"
#include "ui.h"

#include <dirent.h>
#include <disc/conn.h>
#include <disc/text.h>
#include <stdio.h>
#include <jpeglib.h>
#include <math.h>
#include <png.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define SIZE 360
#define THUMB_PX 196
#define CD_SPINDLE_PX 68
#define CACHE 4
#define MAX_FILE (12 << 20)
#define MAX_PIXELS (6 << 20)
#define CHUNK (1 << 20)
#define VINYL_PX 180
#define LABEL_PX 86

struct entry {
	char *key;
	uint8_t *buf;
	uint8_t *thumb_buf;
	lv_image_dsc_t dsc;
	lv_image_dsc_t thumb_dsc;
	lv_color_t accent;
	bool has_accent;
	unsigned age;
};

static struct entry cache[CACHE];
static unsigned age;
static struct entry *current_entry;
static char current_key[1100];

static pthread_t thread;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static char *job_uri, *job_dir, *job_key;
static char *done_key;
static uint8_t *done_buf, *done_thumb;
static lv_color_t done_accent;
static bool done_has_accent;
static bool done;
static char *mpd_sock;

static void dsc_init(lv_image_dsc_t *d, uint8_t *buf, int w, int h)
{
	memset(d, 0, sizeof(*d));
	d->header.magic = LV_IMAGE_HEADER_MAGIC;
	d->header.cf = LV_COLOR_FORMAT_ARGB8888;
	d->header.w = w;
	d->header.h = h;
	d->header.stride = w * 4;
	d->data_size = w * h * 4;
	d->data = buf;
}

static void resample(const uint8_t *src, int w, int h, int ch, uint8_t *dst)
{
	int s = w < h ? w : h, ox = (w - s) / 2, oy = (h - s) / 2;

	for (int y = 0; y < SIZE; y++) {
		int y0 = oy + y * s / SIZE, y1 = oy + (y + 1) * s / SIZE;
		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < SIZE; x++) {
			int x0 = ox + x * s / SIZE, x1 = ox + (x + 1) * s / SIZE;
			unsigned r = 0, g = 0, b = 0, n = 0;
			if (x1 <= x0)
				x1 = x0 + 1;
			for (int yy = y0; yy < y1; yy++) {
				const uint8_t *p = src + ((size_t)yy * w + x0) * ch;
				for (int xx = x0; xx < x1; xx++, p += ch) {
					r += p[0];
					g += p[1];
					b += p[2];
					n++;
				}
			}
			uint8_t *d = dst + ((size_t)y * SIZE + x) * 4;
			d[0] = b / n;
			d[1] = g / n;
			d[2] = r / n;
			d[3] = 0xff;
		}
	}
}

struct jerr {
	struct jpeg_error_mgr pub;
	jmp_buf jb;
};

static void jpeg_fail(j_common_ptr c)
{
	longjmp(((struct jerr *)c->err)->jb, 1);
}

static uint8_t *decode_jpeg(const uint8_t *data, size_t len)
{
	struct jpeg_decompress_struct ci;
	struct jerr je;
	uint8_t *rgb = NULL, *out = NULL;

	ci.err = jpeg_std_error(&je.pub);
	je.pub.error_exit = jpeg_fail;
	if (setjmp(je.jb)) {
		jpeg_destroy_decompress(&ci);
		free(rgb);
		free(out);
		return NULL;
	}
	jpeg_create_decompress(&ci);
	jpeg_mem_src(&ci, (unsigned char *)data, len);
	jpeg_read_header(&ci, TRUE);
	ci.out_color_space = JCS_RGB;
	ci.scale_num = 1;
	ci.scale_denom = 1;
	unsigned side = ci.image_width < ci.image_height ? ci.image_width : ci.image_height;
	while (ci.scale_denom < 8 && side / (ci.scale_denom * 2) >= SIZE)
		ci.scale_denom *= 2;
	jpeg_start_decompress(&ci);
	if ((uint64_t)ci.output_width * ci.output_height > MAX_PIXELS || ci.output_components != 3) {
		jpeg_destroy_decompress(&ci);
		return NULL;
	}
	rgb = malloc((size_t)ci.output_width * ci.output_height * 3);
	while (rgb && ci.output_scanline < ci.output_height) {
		JSAMPROW row = rgb + (size_t)ci.output_scanline * ci.output_width * 3;
		jpeg_read_scanlines(&ci, &row, 1);
	}
	jpeg_finish_decompress(&ci);
	out = rgb ? malloc(SIZE * SIZE * 4) : NULL;
	if (out)
		resample(rgb, ci.output_width, ci.output_height, 3, out);
	jpeg_destroy_decompress(&ci);
	free(rgb);
	return out;
}

static uint8_t *decode_png(const uint8_t *data, size_t len)
{
	png_image img = { .version = PNG_IMAGE_VERSION };
	uint8_t *rgba, *out;

	if (!png_image_begin_read_from_memory(&img, data, len))
		return NULL;
	if ((uint64_t)img.width * img.height > MAX_PIXELS) {
		png_image_free(&img);
		return NULL;
	}
	img.format = PNG_FORMAT_RGBA;
	rgba = malloc(PNG_IMAGE_SIZE(img));
	if (!rgba || !png_image_finish_read(&img, NULL, rgba, 0, NULL)) {
		png_image_free(&img);
		free(rgba);
		return NULL;
	}
	out = malloc(SIZE * SIZE * 4);
	if (out)
		resample(rgba, img.width, img.height, 4, out);
	free(rgba);
	return out;
}

static uint8_t *decode(const uint8_t *data, size_t len)
{
	if (len > 3 && data[0] == 0xff && data[1] == 0xd8)
		return decode_jpeg(data, len);
	if (len > 8 && !memcmp(data, "\x89PNG", 4))
		return decode_png(data, len);
	return NULL;
}

static uint8_t *read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf = NULL;
	long n;

	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && n < MAX_FILE && fseek(f, 0, SEEK_SET) == 0) {
		buf = malloc(n);
		if (buf && fread(buf, 1, n, f) != (size_t)n) {
			free(buf);
			buf = NULL;
		}
		*len = n;
	}
	fclose(f);
	return buf;
}

static int rank(const char *name)
{
	static const struct {
		const char *stem;
		int score;
	} names[] = { { "front", 100 }, { "folder", 80 }, { "albumart", 80 }, { "cover", 60 }, { "album", 30 } };
	const char *dot = strrchr(name, '.');
	size_t stem;

	if (!dot || (strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg") && strcasecmp(dot, ".png")))
		return 0;
	stem = dot - name;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (stem == strlen(names[i].stem) && !strncasecmp(name, names[i].stem, stem))
			return names[i].score;
	return 5;
}

static void real_folder(char *dir)
{
	struct stat st;
	char *slash;

	if ((stat(dir, &st) || !S_ISDIR(st.st_mode)) && (slash = strrchr(dir, '/')))
		*slash = 0;
}

static char *folder_image(char *dir)
{
	struct dirent *e;
	char best[512] = "", *out = NULL;
	int best_score = 0;
	DIR *d;

	real_folder(dir);
	d = opendir(dir);
	while (d && (e = readdir(d))) {
		int s = e->d_name[0] == '.' ? 0 : rank(e->d_name);
		if (s > best_score) {
			best_score = s;
			snprintf(best, sizeof(best), "%s", e->d_name);
		}
	}
	if (d)
		closedir(d);
	if (best_score && asprintf(&out, "%s/%s", dir, best) < 0)
		out = NULL;
	return out;
}

static uint8_t *embedded(struct mpd_connection **c, const char *uri, size_t *len)
{
	uint8_t *buf = NULL;
	size_t n = 0;
	int r;

	if (!*c) {
		*c = mpd_connection_new(mpd_sock, 0, 5000);
		if (*c && (mpd_connection_get_error(*c) != MPD_ERROR_SUCCESS || !mpd_run_binarylimit(*c, CHUNK))) {
			mpd_connection_free(*c);
			*c = NULL;
		}
	}
	if (!*c)
		return NULL;
	for (;;) {
		uint8_t *nb = realloc(buf, n + CHUNK);
		if (!nb)
			break;
		buf = nb;
		r = mpd_run_readpicture(*c, uri, n, buf + n, CHUNK);
		if (r <= 0)
			break;
		n += r;
		if (n >= MAX_FILE)
			break;
	}
	if (mpd_connection_get_error(*c) != MPD_ERROR_SUCCESS && !mpd_connection_clear_error(*c)) {
		mpd_connection_free(*c);
		*c = NULL;
	}
	if (!n) {
		free(buf);
		return NULL;
	}
	*len = n;
	return buf;
}

static uint32_t argb(float a, float r, float g, float b);
static float clampf(float v);
static float mix(float a, float b, float t);

static uint8_t *make_thumb(const uint8_t *bgra360)
{
	uint8_t *dst = calloc(THUMB_PX * THUMB_PX, 4);
	const float R = THUMB_PX / 2.0f;

	if (!dst)
		return NULL;
	for (int y = 0; y < THUMB_PX; y++) {
		int y0 = y * SIZE / THUMB_PX, y1 = (y + 1) * SIZE / THUMB_PX;
		float dy = y + 0.5f - R;
		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < THUMB_PX; x++) {
			float dx = x + 0.5f - R;
			float edge = clampf(R - sqrtf(dx * dx + dy * dy));
			if (edge <= 0.0f)
				continue;
			int x0 = x * SIZE / THUMB_PX, x1 = (x + 1) * SIZE / THUMB_PX;
			unsigned b = 0, g = 0, r = 0, n = 0;
			if (x1 <= x0)
				x1 = x0 + 1;
			for (int yy = y0; yy < y1; yy++) {
				const uint8_t *p = bgra360 + ((size_t)yy * SIZE + x0) * 4;
				for (int xx = x0; xx < x1; xx++, p += 4) {
					b += p[0];
					g += p[1];
					r += p[2];
					n++;
				}
			}
			uint8_t *d = dst + ((size_t)y * THUMB_PX + x) * 4;
			d[0] = b / n;
			d[1] = g / n;
			d[2] = r / n;
			d[3] = (uint8_t)(edge * 255.0f + 0.5f);
		}
	}
	return dst;
}

static bool extract_accent(const uint8_t *bgra, int w, int h, lv_color_t *out)
{
	uint64_t sum_r[18] = { 0 }, sum_g[18] = { 0 }, sum_b[18] = { 0 }, sum_w[18] = { 0 };
	unsigned cnt[18] = { 0 };
	int mx = w / 10, my = h / 10, best = -1;

	for (int y = my; y < h - my; y += 4) {
		const uint8_t *row = bgra + (size_t)y * w * 4;
		for (int x = mx; x < w - mx; x += 4) {
			const uint8_t *p = row + (size_t)x * 4;
			if (p[3] < 128)
				continue;
			int b = p[0], g = p[1], r = p[2];
			int cmax = r > g ? (r > b ? r : b) : (g > b ? g : b);
			int cmin = r < g ? (r < b ? r : b) : (g < b ? g : b);
			int delta = cmax - cmin;
			int hdeg, bkt;
			uint64_t wt;

			if (cmax < 40 || cmin > 235 || delta < 28)
				continue;
			if (cmax == r) {
				hdeg = (60 * (g - b)) / delta;
				if (hdeg < 0)
					hdeg += 360;
			} else if (cmax == g) {
				hdeg = 120 + (60 * (b - r)) / delta;
			} else {
				hdeg = 240 + (60 * (r - g)) / delta;
			}
			bkt = hdeg >= 360 ? 0 : hdeg / 20;
			wt = (uint64_t)delta * (uint64_t)(128 + cmax / 2);
			sum_r[bkt] += wt * (uint64_t)r;
			sum_g[bkt] += wt * (uint64_t)g;
			sum_b[bkt] += wt * (uint64_t)b;
			sum_w[bkt] += wt;
			cnt[bkt]++;
		}
	}
	for (int i = 0; i < 18; i++)
		if (cnt[i] >= 8 && (best < 0 || sum_w[i] > sum_w[best]))
			best = i;
	if (best < 0 || !sum_w[best])
		return false;

	float r = (float)(sum_r[best] / sum_w[best]) / 255.0f;
	float g = (float)(sum_g[best] / sum_w[best]) / 255.0f;
	float b = (float)(sum_b[best] / sum_w[best]) / 255.0f;
	float cmax = fmaxf(r, fmaxf(g, b)), cmin = fminf(r, fminf(g, b)), delta = cmax - cmin;
	float hue = 0.0f, s = cmax > 0.0f ? delta / cmax : 0.0f, v = cmax;

	if (delta > 1e-5f) {
		if (cmax == r)
			hue = fmodf((g - b) / delta + 6.0f, 6.0f);
		else if (cmax == g)
			hue = (b - r) / delta + 2.0f;
		else
			hue = (r - g) / delta + 4.0f;
	}
	if (s < 0.45f)
		s = 0.45f;
	else if (s > 0.88f)
		s = 0.88f;
	if (v < 0.55f)
		v = 0.55f;
	else if (v > 0.92f)
		v = 0.92f;

	float c = v * s, x = c * (1.0f - fabsf(fmodf(hue, 2.0f) - 1.0f)), m = v - c;
	int hi = (int)hue % 6;
	switch (hi) {
	case 0: r = c; g = x; b = 0; break;
	case 1: r = x; g = c; b = 0; break;
	case 2: r = 0; g = c; b = x; break;
	case 3: r = 0; g = x; b = c; break;
	case 4: r = x; g = 0; b = c; break;
	default: r = c; g = 0; b = x; break;
	}
	r += m;
	g += m;
	b += m;

	float luma = 0.299f * r + 0.587f * g + 0.114f * b;
	if (luma < 0.42f && luma < 0.99f) {
		float t = (0.42f - luma) / (1.0f - luma);
		r = mix(r, 1.0f, t);
		g = mix(g, 1.0f, t);
		b = mix(b, 1.0f, t);
	} else if (luma > 0.84f) {
		float k = 0.84f / luma;
		r *= k;
		g *= k;
		b *= k;
	}
	*out = lv_color_make((uint8_t)(clampf(r) * 255.0f + 0.5f), (uint8_t)(clampf(g) * 255.0f + 0.5f),
			     (uint8_t)(clampf(b) * 255.0f + 0.5f));
	return true;
}

static void *worker(void *arg)
{
	struct mpd_connection *c = NULL;
	char *last_img = NULL;
	uint8_t *last_buf = NULL, *last_thumb = NULL;
	lv_color_t last_accent = lv_color_hex(0x009688);
	bool last_has_accent = false;

	(void)arg;
	for (;;) {
		char *uri, *dir, *key, *img;
		uint8_t *data = NULL, *out = NULL, *thumb = NULL;
		lv_color_t accent = lv_color_hex(0x009688);
		bool has_accent = false;
		size_t len = 0;

		pthread_mutex_lock(&mu);
		while (!job_key)
			pthread_cond_wait(&cv, &mu);
		uri = job_uri;
		dir = job_dir;
		key = job_key;
		job_uri = job_dir = job_key = NULL;
		pthread_mutex_unlock(&mu);

		img = dir ? folder_image(dir) : NULL;
		if (img && last_img && !strcmp(img, last_img) && last_buf) {
			out = malloc(SIZE * SIZE * 4);
			if (out)
				memcpy(out, last_buf, SIZE * SIZE * 4);
			if (out && last_thumb) {
				thumb = malloc(THUMB_PX * THUMB_PX * 4);
				if (thumb)
					memcpy(thumb, last_thumb, THUMB_PX * THUMB_PX * 4);
			}
			accent = last_accent;
			has_accent = last_has_accent;
		} else if (img && (data = read_file(img, &len))) {
			out = decode(data, len);
			free(data);
			if (out) {
				thumb = make_thumb(out);
				has_accent = extract_accent(thumb ? thumb : out, thumb ? THUMB_PX : SIZE, thumb ? THUMB_PX : SIZE, &accent);
				free(last_img);
				free(last_buf);
				free(last_thumb);
				last_img = strdup(img);
				last_buf = malloc(SIZE * SIZE * 4);
				if (last_buf)
					memcpy(last_buf, out, SIZE * SIZE * 4);
				last_thumb = thumb ? malloc(THUMB_PX * THUMB_PX * 4) : NULL;
				if (last_thumb)
					memcpy(last_thumb, thumb, THUMB_PX * THUMB_PX * 4);
				last_accent = accent;
				last_has_accent = has_accent;
			}
		}
		if (!out && uri && (data = embedded(&c, uri, &len))) {
			out = decode(data, len);
			free(data);
			if (out) {
				thumb = make_thumb(out);
				has_accent = extract_accent(thumb ? thumb : out, thumb ? THUMB_PX : SIZE, thumb ? THUMB_PX : SIZE, &accent);
			}
		}
		free(img);
		free(uri);
		free(dir);
		pthread_mutex_lock(&mu);
		free(done_key);
		free(done_buf);
		free(done_thumb);
		done_key = key;
		done_buf = out;
		done_thumb = thumb;
		done_accent = accent;
		done_has_accent = has_accent;
		done = true;
		pthread_mutex_unlock(&mu);
		loop_wake();
	}
	return NULL;
}

static struct entry *lookup(const char *key)
{
	for (int i = 0; i < CACHE; i++)
		if (cache[i].key && !strcmp(cache[i].key, key)) {
			cache[i].age = ++age;
			return &cache[i];
		}
	return NULL;
}

static void set_current(struct entry *e)
{
	if (current_entry == e)
		return;
	current_entry = e;
	app_notify(EV_COVER);
}

static void insert(const char *key, uint8_t *buf, uint8_t *thumb, lv_color_t accent, bool has_accent)
{
	struct entry *victim = NULL;

	for (int i = 0; i < CACHE; i++) {
		if (&cache[i] == current_entry)
			continue;
		if (!victim || cache[i].age < victim->age)
			victim = &cache[i];
	}
	free(victim->key);
	free(victim->buf);
	free(victim->thumb_buf);
	victim->key = strdup(key);
	victim->buf = buf;
	victim->thumb_buf = thumb;
	victim->accent = accent;
	victim->has_accent = has_accent;
	victim->age = ++age;
	dsc_init(&victim->dsc, buf, SIZE, SIZE);
	if (thumb)
		dsc_init(&victim->thumb_dsc, thumb, THUMB_PX, THUMB_PX);
	else
		memset(&victim->thumb_dsc, 0, sizeof(victim->thumb_dsc));
	if (!strcmp(key, current_key))
		set_current(victim);
}

void cover_poll(void)
{
	char *key;
	uint8_t *buf, *thumb;
	lv_color_t accent;
	bool has_accent;

	pthread_mutex_lock(&mu);
	if (!done) {
		pthread_mutex_unlock(&mu);
		return;
	}
	key = done_key;
	buf = done_buf;
	thumb = done_thumb;
	accent = done_accent;
	has_accent = done_has_accent;
	done_key = NULL;
	done_buf = NULL;
	done_thumb = NULL;
	done_has_accent = false;
	done = false;
	pthread_mutex_unlock(&mu);
	if (buf) {
		insert(key, buf, thumb, accent, has_accent);
	} else {
		free(thumb);
		if (key && !strcmp(key, current_key))
			set_current(NULL);
	}
	free(key);
}

void cover_request(const char *uri)
{
	struct entry *e;
	char *path, *slash;

	snprintf(current_key, sizeof(current_key), "%s", uri ? uri : "");
	if (!uri || !uri[0] || app.safe_mode) {
		set_current(NULL);
		return;
	}
	if ((e = lookup(uri))) {
		set_current(e);
		return;
	}
	path = mpdc_path_for_uri(uri);
	if (path && (slash = strrchr(path, '/')))
		*slash = 0;
	pthread_mutex_lock(&mu);
	free(job_uri);
	free(job_dir);
	free(job_key);
	job_uri = strdup(uri);
	job_dir = path;
	job_key = strdup(uri);
	pthread_cond_signal(&cv);
	pthread_mutex_unlock(&mu);
}

const lv_image_dsc_t *cover_current(void)
{
	return current_entry ? &current_entry->dsc : NULL;
}

const lv_image_dsc_t *cover_thumb(void)
{
	return current_entry && current_entry->thumb_buf ? &current_entry->thumb_dsc : NULL;
}

bool cover_accent(lv_color_t *out)
{
	if (!current_entry || !current_entry->has_accent)
		return false;
	if (out)
		*out = current_entry->accent;
	return true;
}

static uint32_t argb(float a, float r, float g, float b)
{
	return (uint32_t)(clampf(a) * 255.0f + 0.5f) << 24 | (uint32_t)(clampf(r) * 255.0f + 0.5f) << 16 |
	       (uint32_t)(clampf(g) * 255.0f + 0.5f) << 8 | (uint32_t)(clampf(b) * 255.0f + 0.5f);
}

static float clampf(float v)
{
	return v < 0 ? 0 : v > 1 ? 1 : v;
}

static float mix(float a, float b, float t)
{
	return a + (b - a) * t;
}

const lv_image_dsc_t *cover_placeholder(void)
{
	static lv_image_dsc_t d;
	static uint32_t *px;

	if (px)
		return &d;
	px = malloc(SIZE * SIZE * 4);
	for (int y = 0; y < SIZE; y++)
		for (int x = 0; x < SIZE; x++) {
			float t = clampf((x + y) / (2.0f * SIZE));
			px[y * SIZE + x] = argb(1, mix(0.05f, 0.12f, t), mix(0.22f, 0.10f, t), mix(0.25f, 0.18f, t));
		}
	dsc_init(&d, (uint8_t *)px, SIZE, SIZE);
	return &d;
}

const lv_image_dsc_t *cover_placeholder_thumb(void)
{
	static lv_image_dsc_t d;
	static uint32_t *px;
	const float R = THUMB_PX / 2.0f;

	if (px)
		return &d;
	px = calloc(THUMB_PX * THUMB_PX, 4);
	for (int y = 0; y < THUMB_PX; y++) {
		float dy = y + 0.5f - R;
		for (int x = 0; x < THUMB_PX; x++) {
			float dx = x + 0.5f - R;
			float edge = clampf(R - sqrtf(dx * dx + dy * dy));
			if (edge <= 0.0f)
				continue;
			float t = clampf((x + y) / (2.0f * THUMB_PX));
			px[y * THUMB_PX + x] = argb(edge, mix(0.05f, 0.12f, t), mix(0.22f, 0.10f, t), mix(0.25f, 0.18f, t));
		}
	}
	dsc_init(&d, (uint8_t *)px, THUMB_PX, THUMB_PX);
	return &d;
}

const lv_image_dsc_t *cd_spindle(void)
{
	static lv_image_dsc_t d;
	static uint32_t *px;
	const int n = CD_SPINDLE_PX;
	const float R = n / 2.0f;

	if (px)
		return &d;
	px = calloc(n * n, 4);
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++) {
			float dx = x + 0.5f - R, dy = y + 0.5f - R, dist = sqrtf(dx * dx + dy * dy);
			if (dist >= R - 0.5f)
				continue;
			if (dist <= 11.2f) {
				px[y * n + x] = argb(1.0f, 0.0f, 0.0f, 0.0f);
				continue;
			}
			float ang = atan2f(dy, dx);
			float sheen = (ang > -1.35f && ang < -0.35f) || (ang > 1.80f && ang < 2.75f) ? 0.22f : 0.0f;
			float a = 0.0f, cr = 0.80f, cg = 0.84f, cb = 0.88f;

			if (dist < 12.6f) {
				float t = clampf((dist - 11.2f) / 1.4f);
				a = mix(1.0f, 0.72f, t);
				cr = mix(0.0f, 0.52f, t);
				cg = mix(0.0f, 0.55f, t);
				cb = mix(0.0f, 0.60f, t);
			} else if (dist < 23.0f) {
				a = 0.30f + sheen * 0.7f;
				cr = clampf(0.76f + sheen);
				cg = clampf(0.80f + sheen);
				cb = clampf(0.86f + sheen);
			} else if (dist < 25.4f) {
				float ridge = 1.0f - fabsf(dist - 24.0f) / 1.4f;
				a = mix(0.24f, 0.68f, clampf(ridge));
				cr = 0.86f;
				cg = 0.88f;
				cb = 0.92f;
			} else {
				float fade = clampf((R - 1.0f - dist) / 7.6f);
				float ring = clampf(1.0f - fabsf(dist - 30.2f) / 1.1f);
				a = fade * (0.16f + sheen * 0.4f) + ring * 0.36f;
				cr = 0.82f;
				cg = 0.85f;
				cb = 0.90f;
			}
			px[y * n + x] = argb(a, cr, cg, cb);
		}
	dsc_init(&d, (uint8_t *)px, n, n);
	return &d;
}

const lv_image_dsc_t *vinyl_disc(void)
{
	static lv_image_dsc_t d;
	static uint32_t *px;
	const int n = VINYL_PX;
	const float R = n / 2.0f;

	if (px)
		return &d;
	px = calloc(n * n, 4);
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++) {
			float dx = x + 0.5f - R, dy = y + 0.5f - R, r = sqrtf(dx * dx + dy * dy) / R;
			float edge = clampf((1.0f - r) * R);
			if (edge <= 0)
				continue;
			float t = clampf(r);
			float cr = mix(0.25f, 0.07f, t), cg = mix(0.09f, 0.02f, t), cb = mix(0.16f, 0.05f, t);
			for (int g = 0; g < 4; g++) {
				float gr = 0.91f - g * 0.08f, w = clampf(1.0f - fabsf(r - gr) * R / 1.2f) * 0.45f;
				cr = mix(cr, 0.85f, w);
				cg = mix(cg, 0.65f, w);
				cb = mix(cb, 0.30f, w);
			}
			float ang = atan2f(dy, dx);
			if (ang > -1.2f && ang < -0.35f) {
				float w = clampf(1.0f - fabsf(r - 0.82f) * R / 3.0f) * 0.18f;
				cr = mix(cr, 1, w);
				cg = mix(cg, 1, w);
				cb = mix(cb, 1, w);
			}
			px[y * n + x] = argb(edge, cr, cg, cb);
		}
	dsc_init(&d, (uint8_t *)px, n, n);
	return &d;
}

static float seg_dist(float px_, float py, float ax, float ay, float bx, float by)
{
	float vx = bx - ax, vy = by - ay, t = ((px_ - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy);
	t = clampf(t);
	float dx = px_ - (ax + t * vx), dy = py - (ay + t * vy);
	return sqrtf(dx * dx + dy * dy);
}

const lv_image_dsc_t *vinyl_label(void)
{
	static lv_image_dsc_t d;
	static uint32_t *px;
	const int n = LABEL_PX;
	const float R = n / 2.0f, a = -0.7625f, ca = cosf(a), sa = sinf(a);
	const float bars[3][2] = { { -0.32f, 0.42f }, { 0.0f, 0.26f }, { 0.32f, 0.46f } };

	if (px)
		return &d;
	px = calloc(n * n, 4);
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++) {
			float dx = x + 0.5f - R, dy = y + 0.5f - R, r = sqrtf(dx * dx + dy * dy) / R;
			float cr = 1.0f, cg = mix(0.94f, 0.64f, r), cb = mix(0.36f, 0.0f, r);
			for (int i = 0; i < 3; i++) {
				float bx = bars[i][0] * R, h = bars[i][1] * R;
				float ax = bx * ca - (-h) * sa, ay = bx * sa + (-h) * ca, ex = bx * ca - h * sa, ey = bx * sa + h * ca;
				float w = clampf(0.10f * R - seg_dist(dx, dy, ax, ay, ex, ey) + 0.5f);
				cr = mix(cr, 0.33f, w);
				cg = mix(cg, 0.13f, w);
				cb = mix(cb, 0.25f, w);
			}
			px[y * n + x] = argb(1, cr, cg, cb);
		}
	dsc_init(&d, (uint8_t *)px, n, n);
	return &d;
}

const lv_image_dsc_t *cd_sheen(void)
{
	static lv_image_dsc_t d;
	static uint32_t *px;
	const int n = THUMB_PX;
	const float R = n / 2.0f;

	if (px)
		return &d;
	px = calloc(n * n, 4);
	for (int y = 0; y < n; y++) {
		float dy = y + 0.5f - R;
		for (int x = 0; x < n; x++) {
			float dx = x + 0.5f - R;
			float dist = sqrtf(dx * dx + dy * dy);
			if (dist <= 22.0f || dist >= R - 2.0f)
				continue;
			float r_mask = clampf((dist - 22.0f) / 8.0f) * clampf((R - 2.0f - dist) / 8.0f);
			float u = (dx * 0.7660f - dy * 0.6428f);
			float b1 = clampf(1.0f - fabsf(u - 22.0f) / 20.0f);
			float b2 = clampf(1.0f - fabsf(u + 30.0f) / 16.0f);
			float band = (b1 * b1 * 0.20f + b2 * b2 * 0.13f) * r_mask;
			if (band <= 0.002f)
				continue;
			float tint = clampf((dx + dy) / (2.0f * R) + 0.5f);
			float cr = mix(0.68f, 0.96f, tint);
			float cg = mix(0.95f, 0.86f, 1.0f - fabsf(tint - 0.5f) * 2.0f);
			float cb = mix(1.00f, 0.88f, tint);
			px[y * n + x] = argb(band, cr, cg, cb);
		}
	}
	dsc_init(&d, (uint8_t *)px, n, n);
	return &d;
}

const lv_image_dsc_t *vinyl_tonearm(void)
{
	static lv_image_dsc_t d;
	static uint32_t *px;
	const int w = 88, h = 140;

	if (px)
		return &d;
	px = calloc(w * h, 4);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			float px_ = x + 0.5f, py = y + 0.5f;
			float pd = sqrtf((px_ - 66.0f) * (px_ - 66.0f) + (py - 20.0f) * (py - 20.0f));
			float sd = seg_dist(px_, py, 66.0f, 20.0f, 24.0f, 106.0f);
			float hd = seg_dist(px_, py, 24.0f, 106.0f, 16.0f, 124.0f);
			float a = 0.0f, cr = 0.78f, cg = 0.80f, cb = 0.84f;

			if (pd < 14.0f) {
				a = clampf(14.0f - pd);
				if (pd < 7.5f) {
					cr = 0.22f;
					cg = 0.23f;
					cb = 0.26f;
				} else {
					cr = 0.70f;
					cg = 0.72f;
					cb = 0.76f;
				}
			}
			if (sd < 3.0f) {
				float wa = clampf(3.0f - sd) * 0.92f;
				if (wa > a) {
					a = wa;
					cr = 0.82f;
					cg = 0.84f;
					cb = 0.88f;
				}
			}
			if (hd < 6.0f) {
				float wa = clampf(6.0f - hd) * 0.95f;
				if (wa > a) {
					a = wa;
					cr = 0.18f;
					cg = 0.19f;
					cb = 0.22f;
				}
			}
			if (a > 0.0f)
				px[y * w + x] = argb(a, cr, cg, cb);
		}
	}
	dsc_init(&d, (uint8_t *)px, w, h);
	return &d;
}

void cover_init(void)
{
	mpd_sock = strdup(MPD_SOCK);
	pthread_create(&thread, NULL, worker, NULL);
}
