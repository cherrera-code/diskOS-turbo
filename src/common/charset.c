#include "charset_tab.h"

#include <disc/charset.h>
#include <disc/text.h>
#include <errno.h>
#include <iconv.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { L_RU, L_UK, L_BG, L_SR, L_EL, L_DE, L_FR, L_ES, L_PT, L_IT, L_NORD, L_FI, L_PL, L_CS, L_HU, L_HR, L_RO, L_TR, L_LT,
       L_LV, L_ET, L_N };
#define WEST (B(L_DE) | B(L_FR) | B(L_ES) | B(L_PT) | B(L_IT) | B(L_NORD) | B(L_FI))
#define CE (B(L_PL) | B(L_CS) | B(L_HU) | B(L_HR) | B(L_RO))
#define BALT (B(L_LT) | B(L_LV) | B(L_ET))
#define B(l) (1u << (l))
#define DOM 800
#define LP_MISS -12.0f

struct cs {
	const char *name;
	int fam;
	unsigned langs;
	bool multi, autodet;
	float prior;
};

static const struct cs css[] = {
	{ "UTF-8", FAM_NONE, 0, false, false, 0 },
	{ "UTF-16LE", FAM_NONE, 0, false, false, 0 },
	{ "UTF-16BE", FAM_NONE, 0, false, false, 0 },
	{ "UTF-32LE", FAM_NONE, 0, false, false, 0 },
	{ "UTF-32BE", FAM_NONE, 0, false, false, 0 },
	{ "CP1251", FAM_CYR, B(L_RU) | B(L_UK) | B(L_BG) | B(L_SR), false, true, -0.01f },
	{ "KOI8-R", FAM_CYR, B(L_RU), false, true, -1.0f },
	{ "KOI8-U", FAM_CYR, B(L_UK) | B(L_RU), false, true, -1.5f },
	{ "CP866", FAM_CYR, B(L_RU) | B(L_UK), false, true, -1.5f },
	{ "ISO-8859-5", FAM_CYR, B(L_RU) | B(L_BG) | B(L_SR), false, true, -3.0f },
	{ "MACCYRILLIC", FAM_CYR, B(L_RU) | B(L_UK) | B(L_BG), false, false, 0 },
	{ "CP1252", FAM_WEST, WEST, false, true, 0 },
	{ "CP850", FAM_WEST, WEST, false, true, -2.0f },
	{ "MACINTOSH", FAM_WEST, WEST, false, false, 0 },
	{ "CP1250", FAM_CE, CE, false, true, -1.0f },
	{ "ISO-8859-2", FAM_CE, CE, false, true, -2.0f },
	{ "CP1253", FAM_GREEK, B(L_EL), false, true, -0.5f },
	{ "ISO-8859-7", FAM_GREEK, B(L_EL), false, true, -1.0f },
	{ "CP1254", FAM_TR, B(L_TR) | WEST, false, true, -1.0f },
	{ "CP1257", FAM_BALTIC, BALT, false, true, -1.0f },
	{ "CP437", FAM_WEST, WEST, false, false, 0 },
	{ "CP1125", FAM_CYR, B(L_UK) | B(L_RU), false, false, 0 },
	{ "ISO-8859-1", FAM_WEST, WEST, false, false, 0 },
	{ "ISO-8859-15", FAM_WEST, WEST, false, false, 0 },
	{ "ISO-8859-16", FAM_CE, CE, false, false, 0 },
	{ "CP1255", FAM_OTHER, 0, false, false, 0 },
	{ "CP1256", FAM_OTHER, 0, false, false, 0 },
	{ "CP874", FAM_OTHER, 0, false, false, 0 },
	{ "CP1258", FAM_OTHER, 0, false, false, 0 },
	{ "CP932", FAM_JA, 0, true, true, 0 },
	{ "EUC-JP", FAM_JA, 0, true, true, 0 },
	{ "GB18030", FAM_ZH, 0, true, true, 0 },
	{ "CP950", FAM_ZH, 0, true, true, 0 },
	{ "CP949", FAM_KO, 0, true, true, 0 },
};
#define N_CS (int)(sizeof(css) / sizeof(css[0]))

static const struct {
	const char *alias, *name;
} aliases[] = {
	{ "WINDOWS-1251", "CP1251" }, { "WINDOWS-1252", "CP1252" }, { "WINDOWS-1250", "CP1250" },
	{ "WINDOWS-1253", "CP1253" }, { "WINDOWS-1254", "CP1254" }, { "WINDOWS-1257", "CP1257" },
	{ "WINDOWS-1255", "CP1255" }, { "WINDOWS-1256", "CP1256" }, { "WINDOWS-1258", "CP1258" },
	{ "WINDOWS-874", "CP874" }, { "KOI8R", "KOI8-R" }, { "KOI8U", "KOI8-U" }, { "IBM866", "CP866" },
	{ "IBM850", "CP850" }, { "IBM437", "CP437" }, { "MAC-CYRILLIC", "MACCYRILLIC" }, { "X-MAC-CYRILLIC", "MACCYRILLIC" },
	{ "MACROMAN", "MACINTOSH" }, { "X-MAC-ROMAN", "MACINTOSH" }, { "MAC", "MACINTOSH" }, { "LATIN1", "ISO-8859-1" },
	{ "ISO8859-1", "ISO-8859-1" }, { "US-ASCII", "UTF-8" }, { "ASCII", "UTF-8" }, { "UTF8", "UTF-8" },
	{ "UTF-16", "UTF-16LE" }, { "UCS-2", "UTF-16LE" }, { "SHIFT_JIS", "CP932" }, { "SHIFT-JIS", "CP932" },
	{ "SJIS", "CP932" }, { "WINDOWS-31J", "CP932" }, { "MS932", "CP932" }, { "EUCJP", "EUC-JP" },
	{ "GBK", "GB18030" }, { "GB2312", "GB18030" }, { "CP936", "GB18030" }, { "EUC-CN", "GB18030" },
	{ "BIG5", "CP950" }, { "BIG-5", "CP950" }, { "EUC-KR", "CP949" }, { "UHC", "CP949" }, { "KS_C_5601-1987", "CP949" },
	{ "ISO-8859-9", "CP1254" }, { "ISO-8859-13", "CP1257" },
};

static const char *const models[L_N] = {
	"о1097 е845 а801 и735 н670 т626 с547 р473 в454 л440 к349 м321 д298 п281 у262 я201 ы190 ь174 г170 з165 б159 ч144 "
	"й121 х97 ж94 ш73 ю64 ц48 щ36 э32 ф26 ъ4 ё4",
	"о940 а720 н650 и610 в540 і510 т500 е490 р470 с430 к360 л350 у330 д320 м310 п290 я250 з230 ь170 г160 б150 ч130 "
	"х120 й120 ц100 ї80 ж80 ю80 є60 ш60 ф30 щ30 ґ2",
	"а1080 о920 и890 е870 т720 н690 р520 с470 в440 д410 к340 л330 п300 м280 з190 ъ180 у170 г170 я160 б150 ч130 ш70 "
	"ж70 ц70 х50 щ40 й40 ю20 ф20 ь5",
	"а1150 и980 о900 е850 н630 р500 с500 т450 ј450 у430 в350 к350 д340 л330 м310 п290 з160 г150 б140 ч100 ц90 ћ90 "
	"ш60 ж60 њ50 љ40 х30 ђ20 џ10 ф10",
	"α1100 ο900 ι800 ε750 τ800 σ650 ν680 η450 υ400 ρ450 π420 κ400 μ360 λ300 ω150 δ170 γ170 χ120 θ120 φ80 β60 ξ50 "
	"ζ40 ψ20 ς120 ά60 έ50 ή40 ί70 ό60 ύ40 ώ20 ϊ3 ϋ1 ΐ1 ΰ1",
	"ü65 ä58 ö25 ß31 é1",
	"é190 à49 è27 ê22 ç9 ô6 ù6 û6 â5 î5 œ2 ï1 ë1",
	"ó83 í70 á50 é43 ñ31 ú17 ü1",
	"ã73 ê45 ç39 é34 ó15 í13 á12 ú12 à7 â6 ô6 õ4",
	"è60 à30 ò20 ù15 é10 ì8 í1 ó1",
	"ä180 å130 ö130 æ90 ø80 é5 á2 ó2 ú2 í2 ý1 ð1 þ1",
	"ä370 ö44 å1",
	"ł182 ę111 ą99 ó85 ż83 ś66 ć40 ń36 ź8",
	"ě122 á87 ž82 í80 š69 é63 ý46 č46 ř38 ů20 ň8 ú6 ť4 ó2 ď2 ä1 ô1 ľ1 ĺ1 ŕ1",
	"é340 á370 ó110 ö100 ő90 í60 ü60 ú30 ű30",
	"č110 ć100 š90 ž70 đ40",
	"ă400 î140 ș150 ş150 ț150 ţ150 â100",
	"ı510 ü190 ş180 ç120 ğ110 ö80 İ60 â10",
	"ė170 į130 š90 ž80 ą60 č50 ų40 ū40 ę20",
	"ā390 ē170 ī160 š70 č50 ņ40 ļ40 ū30 ķ30 ž20 ģ10",
	"ä120 õ100 ü70 ö30 š5 ž5",
};

static const char han_s[] =
	"的一是不了人我在有他这中大来上国个到说们为子和你地出道也时年得就那要下以生会自着去之过家学对可她里后小么心多天而能好"
	"都然没日于起还发成事只作当想看文无开手十用主行方又如前所本见经头面公同三已老从动两长知民样现分将外但身些与高意进把法"
	"此实回二理美点月明其种声全工己话儿者向情部正名定女问力机给等几很业最间新什打便位因重被走电四第门相次东政海口使教西再"
	"平真听世气信北少关并内加化由却代军产入先山五太水万市眼体别处总才场师书比住员九笑性通目华报立马命张活难神数件安表原车"
	"白应路期叫死常提感金何更反合放做系计或司利受光王果亲界及今京务制解各任至清物台象记边共风战干接它许八特觉望直服毛林题"
	"建南度统色字请交爱让认算论百吃义科怎元社术结六功指思非流每青管夫连远资队跟带花快条院变联言权往展该领传近留红治决周保"
	"达办运武半候七必城父强步完革深区即求品士转量空甚众技轻程告江语英基派满式李息写呢识极令黄德收脸钱党倒未持取设始版双历"
	"越史商千片容研像找友孩站广改议形委早房音火际则首单据导影失拿网香似斯专石若兵弟谁校读志飞观争究包组造落视济喜离虽坐集"
	"编宝谈府拉黑且随格尽剑讲布杀微怕母调局根曾准团段终乐切级克精哪官示冷域泪梦夜爸妈哭雨雪春秋冬夏风云星空梦想永远回忆";
static const char han_t[] =
	"的一是不了人我在有他這中大來上國個到說們為子和你地出道也時年得就那要下以生會自著去之過家學對可她裡後小麼心多天而能好"
	"都然沒日於起還發成事只作當想看文無開手十用主行方又如前所本見經頭面公同三已老從動兩長知民樣現分將外但身些與高意進把法"
	"此實回二理美點月明其種聲全工己話兒者向情部正名定女問力機給等幾很業最間新什打便位因重被走電四第門相次東政海口使教西再"
	"平真聽世氣信北少關並內加化由卻代軍產入先山五太水萬市眼體別處總才場師書比住員九笑性通目華報立馬命張活難神數件安表原車"
	"白應路期叫死常提感金何更反合放做系計或司利受光王果親界及今京務制解各任至清物台象記邊共風戰乾接它許八特覺望直服毛林題"
	"建南度統色字請交愛讓認算論百吃義科怎元社術結六功指思非流每青管夫連遠資隊跟帶花快條院變聯言權往展該領傳近留紅治決周保"
	"達辦運武半候七必城父強步完革深區即求品士轉量空甚眾技輕程告江語英基派滿式李息寫呢識極令黃德收臉錢黨倒未持取設始版雙歷"
	"越史商千片容研像找友孩站廣改議形委早房音火際則首單據導影失拿網香似斯專石若兵弟誰校讀志飛觀爭究包組造落視濟喜離雖坐集"
	"編寶談府拉黑且隨格盡劍講布殺微怕母調局根曾準團段終樂切級克精哪官示冷域淚夢夜爸媽哭雨雪春秋冬夏風雲星空夢想永遠回憶";

static float lp[L_N][DOM], ascii_lp[L_N];
static uint32_t *set_s, *set_t;
static size_t n_set_s, n_set_t;
static const uint16_t *sb_map[N_CS];
static pthread_once_t once = PTHREAD_ONCE_INIT;

static int dom(uint32_t cp)
{
	if (cp >= 0xc0 && cp <= 0x24f)
		return cp - 0xc0;
	if (cp >= 0x370 && cp <= 0x3ff)
		return 400 + cp - 0x370;
	if (cp >= 0x400 && cp <= 0x4ff)
		return 544 + cp - 0x400;
	return -1;
}

static int cmp_u32(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

static uint32_t *make_set(const char *s, size_t *n)
{
	uint32_t *v = malloc(strlen(s) * sizeof(*v)), cp;
	size_t k = 0;

	while ((cp = utf8_next(&s)))
		v[k++] = cp;
	qsort(v, k, sizeof(*v), cmp_u32);
	*n = k;
	return v;
}

static void init(void)
{
	for (int l = 0; l < L_N; l++) {
		const char *s = models[l];
		uint32_t cps[64];
		float w[64], sum = 0;
		int k = 0;

		for (int i = 0; i < DOM; i++)
			lp[l][i] = LP_MISS;
		while (*s && k < 64) {
			while (*s == ' ')
				s++;
			cps[k] = utf8_next(&s);
			w[k] = strtof(s, (char **)&s);
			sum += w[k++];
		}
		for (int i = 0; i < k; i++)
			if (dom(cps[i]) >= 0)
				lp[l][dom(cps[i])] = logf(w[i] / 10000.0f);
		ascii_lp[l] = l >= L_DE ? 0.5f * logf(1 - sum / 10000.0f) : 0;
	}
	float base = 0;
	for (int l = L_DE; l < L_N; l++)
		if (ascii_lp[l] > base || !base)
			base = ascii_lp[l];
	for (int l = L_DE; l < L_N; l++)
		ascii_lp[l] -= base;
	set_s = make_set(han_s, &n_set_s);
	set_t = make_set(han_t, &n_set_t);
	for (int i = 0; i < N_CS; i++)
		for (int j = 0; j < cs_sb_count; j++)
			if (!strcmp(css[i].name, cs_sb_tabs[j].name))
				sb_map[i] = cs_sb_tabs[j].map;
}

int cs_by_name(const char *name)
{
	if (!name || !*name)
		return CS_NONE;
	for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++)
		if (!strcasecmp(name, aliases[i].alias))
			name = aliases[i].name;
	for (int i = 0; i < N_CS; i++)
		if (!strcasecmp(name, css[i].name))
			return i;
	return CS_NONE;
}

const char *cs_name(int cs)
{
	return cs >= 0 && cs < N_CS ? css[cs].name : "";
}

int cs_family(int cs)
{
	return cs >= 0 && cs < N_CS ? css[cs].fam : FAM_NONE;
}

static bool is_letter(uint32_t cp)
{
	return uc_is_letter(cp) && cp != 0x384 && cp != 0x385 && cp != 0x387 && cp < 0x2000;
}

static bool is_upper(uint32_t cp)
{
	return uc_lower(cp) != cp;
}

static bool is_lower(uint32_t cp)
{
	return uc_upper(cp) != cp;
}

enum { K_OTHER, K_LAT, K_CYR, K_GRK };

static int script(uint32_t cp)
{
	if (cp < 0x250)
		return K_LAT;
	if (cp >= 0x370 && cp < 0x400)
		return K_GRK;
	if (cp >= 0x400 && cp < 0x530)
		return K_CYR;
	return K_OTHER;
}

static bool punct_ok(uint32_t cp)
{
	static const uint16_t ok[] = { 0xa0, 0xa1, 0xa7, 0xa9, 0xab, 0xae, 0xb0, 0xb4, 0xb7, 0xbb, 0xbf, 0xd7,
				       0x2013, 0x2014, 0x2018, 0x2019, 0x201a, 0x201c, 0x201d, 0x201e, 0x2022, 0x2026,
				       0x2032, 0x2116, 0x2122 };
	for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++)
		if (ok[i] == cp)
			return true;
	return false;
}

static uint32_t dec(const uint16_t *map, unsigned char c)
{
	if (c < 0x80)
		return c;
	return map[c - 0x80] ? map[c - 0x80] : 0xfffd;
}

static float score_sb(const unsigned char *b, size_t n, const uint16_t *map, unsigned langs, int *letters)
{
	float lsum[L_N] = { 0 }, s = 0, best = -INFINITY;
	uint32_t prev = ' ', cur = n ? dec(map, b[0]) : ' ', next;
	bool w_lat = false, w_cg = false;
	int run = 0, ascii = 0, hist[3] = { 0, 0, 0 };

	for (size_t i = 0; i < n; i++, prev = cur, cur = next) {
		bool lt = is_letter(cur), high = b[i] >= 0x80;
		next = i + 1 < n ? dec(map, b[i + 1]) : ' ';
		if (lt) {
			int sc = script(cur);
			w_lat |= sc == K_LAT;
			w_cg |= sc == K_CYR || sc == K_GRK;
		} else if (w_lat || w_cg) {
			if (w_lat && w_cg)
				s -= 8;
			hist[0] = hist[1];
			hist[1] = hist[2];
			hist[2] = w_cg ? 2 : 1;
			if (hist[0] == 1 && hist[1] == 2 && hist[2] == 1)
				s -= 6;
			w_lat = w_cg = false;
		}
		run = high && lt && script(cur) == K_LAT ? run + 1 : 0;
		if (run >= 3)
			s -= 4;
		if (!high) {
			ascii += lt;
			if (lt && is_upper(cur) && prev >= 0x80 && is_letter(prev) && is_lower(prev))
				s -= 5;
			continue;
		}
		if (cur == 0xfffd || (cur >= 0x80 && cur < 0xa0)) {
			s -= 15;
		} else if (lt) {
			uint32_t lo = uc_lower(cur);
			int d = dom(lo);
			(*letters)++;
			for (int l = 0; l < L_N; l++)
				if (langs & B(l))
					lsum[l] += d >= 0 ? lp[l][d] : LP_MISS;
			if (lo != cur)
				s -= !is_letter(prev) ? 1 : is_lower(prev) ? 5 : 0;
		} else {
			bool before = is_letter(prev), after = is_letter(next);
			bool open = cur == 0x201c || cur == 0x2018 || cur == 0xab || cur == 0xbb || cur == 0x201e ||
				    cur == 0x201a || cur == 0xbf || cur == 0xa1;
			bool close = cur == 0x201d || cur == 0x2019 || cur == 0xbb || cur == 0x2026 || cur == 0x2122;
			bool apos = cur == 0x2019 || cur == 0x2018 || cur == 0xb4 || cur == 0x2032;
			if (cur >= 0x2500 && cur <= 0x259f)
				s -= before && after ? 15 : 9;
			else if (!punct_ok(cur))
				s -= before && after ? 15 : 9;
			else if (before && after)
				s -= apos ? 5 : 15;
			else if ((before && !close) || (after && !open && before))
				s -= 8;
			else
				s -= 5;
		}
	}
	if (w_lat && w_cg)
		s -= 8;
	for (int l = 0; l < L_N; l++)
		if (langs & B(l) && lsum[l] + ascii * ascii_lp[l] > best)
			best = lsum[l] + ascii * ascii_lp[l];
	return s + (best == -INFINITY ? 0 : best);
}

static size_t mb_len(int fam_cs, const unsigned char *p, size_t n)
{
	unsigned c = p[0];
	const char *nm = css[fam_cs].name;

	if (c < 0x80)
		return 1;
	if (!strcmp(nm, "CP932")) {
		if (c >= 0xa1 && c <= 0xdf)
			return 1;
		if ((c >= 0x81 && c <= 0x9f) || (c >= 0xe0 && c <= 0xfc)) {
			if (n < 2)
				return (size_t)-1;
			return (p[1] >= 0x40 && p[1] <= 0xfc && p[1] != 0x7f) ? 2 : 0;
		}
		return 0;
	}
	if (!strcmp(nm, "EUC-JP")) {
		if (c == 0x8e) {
			if (n < 2)
				return (size_t)-1;
			return p[1] >= 0xa1 && p[1] <= 0xdf ? 2 : 0;
		}
		if (c == 0x8f) {
			if (n < 3)
				return (size_t)-1;
			return p[1] >= 0xa1 && p[1] <= 0xfe && p[2] >= 0xa1 && p[2] <= 0xfe ? 3 : 0;
		}
		if (c >= 0xa1 && c <= 0xfe) {
			if (n < 2)
				return (size_t)-1;
			return p[1] >= 0xa1 && p[1] <= 0xfe ? 2 : 0;
		}
		return 0;
	}
	if (c < 0x81 || c > 0xfe)
		return 0;
	if (n < 2)
		return (size_t)-1;
	if (!strcmp(nm, "GB18030")) {
		if (p[1] >= 0x30 && p[1] <= 0x39) {
			if (n < 4)
				return (size_t)-1;
			return p[2] >= 0x81 && p[2] <= 0xfe && p[3] >= 0x30 && p[3] <= 0x39 ? 4 : 0;
		}
		return p[1] >= 0x40 && p[1] <= 0xfe && p[1] != 0x7f ? 2 : 0;
	}
	if (!strcmp(nm, "CP950"))
		return (p[1] >= 0x40 && p[1] <= 0x7e) || (p[1] >= 0xa1 && p[1] <= 0xfe) ? 2 : 0;
	return (p[1] >= 0x41 && p[1] <= 0x5a) || (p[1] >= 0x61 && p[1] <= 0x7a) || (p[1] >= 0x81 && p[1] <= 0xfe) ? 2 : 0;
}

static int mb_class(int cs, const unsigned char *p, size_t k)
{
	const char *nm = css[cs].name;
	unsigned c = p[0], t = k > 1 ? p[1] : 0;

	if (!strcmp(nm, "CP932")) {
		if (k == 1)
			return -1;
		if ((c == 0x82 && t >= 0x9f && t <= 0xf1) || (c == 0x83 && t <= 0x96) || (c >= 0x88 && c <= 0x9f) ||
		    (c >= 0xe0 && c <= 0xea))
			return 1;
		return c == 0x81 || c == 0x82 ? 0 : -1;
	}
	if (!strcmp(nm, "EUC-JP")) {
		if (k == 2 && ((c == 0xa4 || c == 0xa5) || (c >= 0xb0 && c <= 0xf4)))
			return 1;
		return k == 2 && c >= 0xa1 && c <= 0xa3 ? 0 : -1;
	}
	if (!strcmp(nm, "GB18030")) {
		if (k == 2 && c >= 0xb0 && c <= 0xf7 && t >= 0xa1)
			return 1;
		return k == 2 && c >= 0xa1 && c <= 0xa3 && t >= 0xa1 ? 0 : -1;
	}
	if (!strcmp(nm, "CP950")) {
		if (c >= 0xa4 && c <= 0xc6)
			return 1;
		return c >= 0xa1 && c <= 0xa3 ? 0 : -1;
	}
	if (t >= 0xa1 && c >= 0xb0 && c <= 0xc8)
		return 1;
	return t >= 0xa1 && ((c >= 0xa1 && c <= 0xac) || (c >= 0xca && c <= 0xfd)) ? 0 : -1;
}

static float mb_bytes(int cs, const unsigned char *b, size_t n)
{
	unsigned good = 0, rare = 0;

	for (size_t i = 0; i < n;) {
		size_t k = mb_len(cs, b + i, n - i);
		if (k == (size_t)-1)
			break;
		if (!k)
			return -1;
		if (b[i] >= 0x80) {
			int c = mb_class(cs, b + i, k);
			good += c > 0;
			rare += c < 0;
		}
		i += k;
	}
	return good < 2 ? 0 : (float)good / (good + rare);
}

static bool in_set(const uint32_t *v, size_t n, uint32_t cp)
{
	return bsearch(&cp, v, n, sizeof(*v), cmp_u32) != NULL;
}

static float cjk_ratio(int cs, const char *s)
{
	unsigned kana = 0, hangul = 0, han = 0, common = 0, bad = 0, total;
	int fam = css[cs].fam;
	uint32_t cp;

	while ((cp = utf8_next(&s))) {
		if (cp < 0x80 || (cp >= 0x3000 && cp <= 0x303f) || (cp >= 0xff01 && cp <= 0xff5e) || cp == 0xa0)
			continue;
		if ((cp >= 0x3040 && cp <= 0x30ff) || (cp >= 0x31f0 && cp <= 0x31ff))
			kana++;
		else if (cp >= 0xac00 && cp <= 0xd7a3)
			hangul++;
		else if ((cp >= 0x4e00 && cp <= 0x9fff) || (cp >= 0x3400 && cp <= 0x4dbf) || (cp >= 0xf900 && cp <= 0xfaff)) {
			han++;
			if ((fam != FAM_ZH || !strcmp(css[cs].name, "GB18030")) && in_set(set_s, n_set_s, cp))
				common++;
			else if ((fam != FAM_ZH || strcmp(css[cs].name, "GB18030")) && in_set(set_t, n_set_t, cp))
				common++;
		} else if (cp == 0x2018 || cp == 0x2019 || cp == 0x201c || cp == 0x201d || cp == 0x2026 || cp == 0x2014 ||
			   cp == 0xb7)
			continue;
		else
			bad++;
	}
	total = kana + hangul + han + bad;
	if (total < 2)
		return 0;
	if (fam == FAM_JA)
		return kana * 20 < total ? 0 : (float)(kana + common) / total;
	if (fam == FAM_ZH)
		return kana * 20 >= total ? 0 : (float)common / total;
	return (float)hangul / total;
}

int cs_bom(const void *buf, size_t n, size_t *skip)
{
	const unsigned char *b = buf;
	size_t k = 0;
	int cs = CS_NONE;

	if (n >= 4 && !memcmp(b, "\xff\xfe\0\0", 4))
		cs = CS_UTF32LE, k = 4;
	else if (n >= 4 && !memcmp(b, "\0\0\xfe\xff", 4))
		cs = CS_UTF32BE, k = 4;
	else if (n >= 3 && !memcmp(b, "\xef\xbb\xbf", 3))
		cs = CS_UTF8, k = 3;
	else if (n >= 2 && b[0] == 0xff && b[1] == 0xfe)
		cs = CS_UTF16LE, k = 2;
	else if (n >= 2 && b[0] == 0xfe && b[1] == 0xff)
		cs = CS_UTF16BE, k = 2;
	if (skip)
		*skip = k;
	return cs;
}

static int utf16_guess(const unsigned char *b, size_t n)
{
	size_t pairs = n / 2, z[2] = { 0, 0 }, top[2] = { 0, 0 }, cnt[2][256];

	if (n < 4)
		return CS_NONE;
	memset(cnt, 0, sizeof(cnt));
	for (size_t i = 0; i + 1 < n; i += 2)
		for (int p = 0; p < 2; p++) {
			z[p] += !b[i + p];
			cnt[p][b[i + p]]++;
		}
	for (int p = 0; p < 2; p++)
		for (int v = 1; v <= 0x30; v++)
			if (cnt[p][v] + cnt[p][0] > top[p])
				top[p] = cnt[p][v] + cnt[p][0];
	if (z[0] * 33 < pairs && (z[1] * 10 >= pairs * 3 || top[1] * 10 >= pairs * 9))
		return CS_UTF16LE;
	if (z[1] * 33 < pairs && (z[0] * 10 >= pairs * 3 || top[0] * 10 >= pairs * 9))
		return CS_UTF16BE;
	return CS_NONE;
}

static int detect_legacy(const unsigned char *b, size_t n, int prior)
{
	float sc[N_CS], best = -INFINITY, bratio = 0;
	int bi = CS_NONE, cj = CS_NONE, lt[N_CS];
	size_t high = 0;

	pthread_once(&once, init);
	for (size_t i = 0; i < n; i++)
		high += b[i] >= 0x80;
	for (int i = 0; i < N_CS; i++) {
		sc[i] = -INFINITY;
		if (!css[i].autodet || css[i].multi || !sb_map[i])
			continue;
		lt[i] = 0;
		sc[i] = score_sb(b, n, sb_map[i], css[i].langs, &lt[i]) + css[i].prior;
		if (sc[i] > best)
			best = sc[i], bi = i;
	}
	if (high >= 2)
		for (int i = 0; i < N_CS; i++) {
			float r, br;
			char *u;
			if (!css[i].multi || (br = mb_bytes(i, b, n)) < 0.5f || !(u = cs_convert(b, n, i)))
				continue;
			r = cjk_ratio(i, u);
			free(u);
			if (br < r)
				r = br;
			if (prior == css[i].fam && r >= 0.4f)
				r += 0.2f;
			if (r > bratio)
				bratio = r, cj = i;
		}
	if (cj != CS_NONE && bratio >= 0.5f && (best < -4.5f * high || bratio >= 0.85f))
		return cj;
	if (prior != FAM_NONE && high < 30)
		for (int i = 0; i < N_CS; i++)
			if (sc[i] > -INFINITY && lt[i] && css[i].fam == prior && sc[i] + (high < 8 ? high : 8) > best)
				best = sc[i] + (high < 8 ? high : 8), bi = i;
	return bi == CS_NONE ? cs_by_name("CP1252") : bi;
}

int cs_detect(const void *buf, size_t n, int prior)
{
	const unsigned char *b = buf;
	int cs = cs_bom(buf, n, NULL);
	bool ascii = true;

	if (cs != CS_NONE)
		return cs;
	if ((cs = utf16_guess(b, n)) != CS_NONE)
		return cs;
	for (size_t i = 0; i < n && ascii; i++)
		ascii = b[i] < 0x80;
	if (ascii || utf8_valid(buf, n, true))
		return CS_UTF8;
	return detect_legacy(b, n, prior);
}

static size_t put(char *o, uint32_t cp)
{
	if (!cp)
		return 0;
	if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
		cp = 0xfffd;
	return utf8_put(o, cp);
}

static size_t conv_iconv(const unsigned char *b, size_t n, int cs, char *out, size_t cap)
{
	iconv_t cd = iconv_open("UTF-8", css[cs].name);
	char *in = (char *)b, *o = out;
	size_t inl = n, ol = cap;

	if (cd == (iconv_t)-1)
		return (size_t)-1;
	while (inl) {
		if (iconv(cd, &in, &inl, &o, &ol) != (size_t)-1)
			break;
		if (errno == EILSEQ && ol >= 3) {
			o += utf8_put(o, 0xfffd);
			ol -= 3;
			in++;
			inl--;
			iconv(cd, NULL, NULL, NULL, NULL);
		} else {
			break;
		}
	}
	iconv_close(cd);
	return o - out;
}

char *cs_convert(const void *buf, size_t n, int cs)
{
	const unsigned char *b = buf;
	size_t cap = n * 3 + 8, o = 0;
	char *out;

	if (cs < 0 || cs >= N_CS)
		return NULL;
	pthread_once(&once, init);
	if (!(out = malloc(cap)))
		return NULL;
	if (cs == CS_UTF8) {
		for (size_t i = 0; i < n;) {
			unsigned c = b[i];
			size_t k = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
			if (i + k <= n && utf8_valid((const char *)b + i, k, false)) {
				if (c)
					memcpy(out + o, b + i, k), o += k;
				i += k;
			} else {
				o += utf8_put(out + o, 0xfffd);
				i++;
			}
		}
	} else if (cs == CS_UTF16LE || cs == CS_UTF16BE) {
		bool be = cs == CS_UTF16BE;
		for (size_t i = 0; i + 1 < n; i += 2) {
			uint32_t u = be ? (uint32_t)b[i] << 8 | b[i + 1] : (uint32_t)b[i + 1] << 8 | b[i];
			if (u >= 0xd800 && u < 0xdc00 && i + 3 < n) {
				uint32_t l = be ? (uint32_t)b[i + 2] << 8 | b[i + 3] : (uint32_t)b[i + 3] << 8 | b[i + 2];
				if (l >= 0xdc00 && l < 0xe000) {
					u = 0x10000 + ((u - 0xd800) << 10) + (l - 0xdc00);
					i += 2;
				}
			}
			if (u == 0xfeff && !i)
				continue;
			o += put(out + o, u);
		}
	} else if (cs == CS_UTF32LE || cs == CS_UTF32BE) {
		for (size_t i = 0; i + 3 < n; i += 4) {
			uint32_t u = cs == CS_UTF32BE ? (uint32_t)b[i] << 24 | b[i + 1] << 16 | b[i + 2] << 8 | b[i + 3]
						      : (uint32_t)b[i + 3] << 24 | b[i + 2] << 16 | b[i + 1] << 8 | b[i];
			o += put(out + o, u);
		}
	} else if (sb_map[cs]) {
		for (size_t i = 0; i < n; i++)
			o += put(out + o, dec(sb_map[cs], b[i]));
	} else {
		o = conv_iconv(b, n, cs, out, cap - 1);
		if (o == (size_t)-1) {
			free(out);
			return NULL;
		}
	}
	out[o] = 0;
	return realloc(out, o + 1) ?: out;
}

char *cs_decode(const void *buf, size_t n, int force, int prior, int *used)
{
	const unsigned char *b = buf;
	size_t skip = 0;
	int cs = cs_bom(buf, n, &skip);

	if (cs == CS_NONE && (cs = utf16_guess(b, n)) == CS_NONE) {
		bool ascii = true;
		for (size_t i = 0; i < n && ascii; i++)
			ascii = b[i] < 0x80;
		if (ascii || utf8_valid(buf, n, true))
			cs = CS_UTF8;
		else if (force >= 0 && force < N_CS)
			cs = force;
		else
			cs = detect_legacy(b, n, prior);
	}
	if (used)
		*used = cs;
	return cs_convert(b + skip, n - skip, cs);
}

int cs_prior(const char *s)
{
	unsigned cnt[FAM_OTHER + 1] = { 0 }, latin1 = 0, all = 0;
	const char *p = s;
	uint32_t cp;
	int best = FAM_NONE;

	if (!s)
		return FAM_NONE;
	while ((cp = utf8_next(&p))) {
		if (cp < 0x80)
			continue;
		all++;
		if (cp < 0x100)
			latin1++;
		if (cp >= 0x400 && cp < 0x530)
			cnt[FAM_CYR]++;
		else if (cp >= 0x370 && cp < 0x400)
			cnt[FAM_GREEK]++;
		else if (cp >= 0x3040 && cp <= 0x30ff)
			cnt[FAM_JA] += 4;
		else if (cp >= 0xac00 && cp <= 0xd7a3)
			cnt[FAM_KO]++;
		else if (cp >= 0x4e00 && cp <= 0x9fff)
			cnt[FAM_ZH]++;
		else if (cp == 0x131 || cp == 0x11f || cp == 0x130)
			cnt[FAM_TR]++;
		else if (cp >= 0x100 && cp < 0x250)
			cnt[cp == 0x101 || cp == 0x113 || cp == 0x12b || cp == 0x16b || cp == 0x13c || cp == 0x137 ||
					cp == 0x146 || cp == 0x123 || cp == 0x117 || cp == 0x12f || cp == 0x173
				    ? FAM_BALTIC
				    : FAM_CE]++;
		else if (cp >= 0xc0 && cp < 0x100)
			cnt[FAM_WEST]++;
	}
	if (all >= 3 && latin1 == all) {
		unsigned char buf[256];
		size_t k = 0;
		p = s;
		while ((cp = utf8_next(&p)))
			if (k < sizeof(buf))
				buf[k++] = cp < 0x100 ? cp : '?';
		return cs_family(detect_legacy(buf, k, FAM_NONE));
	}
	for (int f = FAM_CYR; f <= FAM_OTHER; f++)
		if (cnt[f] > (best == FAM_NONE ? 0 : cnt[best]))
			best = f;
	return best;
}
