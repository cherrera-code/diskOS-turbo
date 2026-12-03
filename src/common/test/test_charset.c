#include "check.h"
#include <disc/charset.h>

#include <iconv.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __SANITIZE_ADDRESS__
#define MAX_DETECT_MS 2000
#else
#define MAX_DETECT_MS 100
#endif

static const struct {
	const char *lang, *text, *cs;
} samples[] = {
	{ "ru", "Я помню чудное мгновенье: передо мной явилась ты, как мимолётное виденье, как гений чистой красоты. "
		"В томленьях грусти безнадежной, в тревогах шумной суеты, звучал мне долго голос нежный и снились милые черты.",
	  "CP1251 KOI8-R KOI8-U CP866 ISO-8859-5" },
	{ "uk", "Щедрик, щедрик, щедрівочка, прилетіла ластівочка, стала собі щебетати, господаря викликати: "
		"вийди, вийди, господарю, подивися на кошару, там овечки покотились, а ягнички народились.",
	  "CP1251 KOI8-U" },
	{ "bg", "Шуми Марица окървавена, плаче вдовица люто ранена. Марш, марш, с генерала наш, раз, два, три, марш, "
		"войници! Нека всички днес да видят, че сме ний народ свободен, със една голяма сила.",
	  "CP1251 ISO-8859-5" },
	{ "sr", "Боже правде, ти што спасе од пропасти до сад нас, чуј и одсад наше гласе и од сад нам буди спас. "
		"Моћном руком води, брани будућности српске брод, Боже спаси, Боже храни, српске земље, српски род!",
	  "CP1251 ISO-8859-5" },
	{ "el", "Σε γνωρίζω από την κόψη του σπαθιού την τρομερή, σε γνωρίζω από την όψη που με βια μετράει τη γη. "
		"Απ' τα κόκκαλα βγαλμένη των Ελλήνων τα ιερά, και σαν πρώτα ανδρειωμένη, χαίρε, ω χαίρε, Ελευθεριά!",
	  "CP1253 ISO-8859-7" },
	{ "de", "Sah ein Knab ein Röslein stehn, Röslein auf der Heiden, war so jung und morgenschön, lief er schnell, "
		"es nah zu sehn, sah's mit vielen Freuden. Röslein, Röslein, Röslein rot, Röslein auf der Heiden. "
		"Knabe sprach: ich breche dich, Röslein auf der Heiden! Röslein sprach: ich steche dich, daß du ewig "
		"denkst an mich, und ich will's nicht leiden.",
	  "CP1252 CP850" },
	{ "fr", "Au clair de la lune, mon ami Pierrot, prête-moi ta plume pour écrire un mot. Ma chandelle est morte, "
		"je n'ai plus de feu. Ouvre-moi ta porte pour l'amour de Dieu. Au clair de la lune, Pierrot répondit : "
		"je n'ai pas de plume, je suis dans mon lit.",
	  "CP1252 CP850" },
	{ "es", "De la Sierra Morena, cielito lindo, vienen bajando un par de ojitos negros, cielito lindo, de "
		"contrabando. ¡Ay, ay, ay, ay! Canta y no llores, porque cantando se alegran, cielito lindo, los "
		"corazones. Ese lunar que tienes, cielito lindo, junto a la boca, no se lo des a nadie, que a mí me toca.",
	  "CP1252 CP850" },
	{ "pt", "Ó mar salgado, quanto do teu sal são lágrimas de Portugal! Por te cruzarmos, quantas mães choraram, "
		"quantos filhos em vão rezaram! Quantas noivas ficaram por casar para que fosses nosso, ó mar! Valeu a "
		"pena? Tudo vale a pena se a alma não é pequena.",
	  "CP1252 CP850" },
	{ "it", "Fratelli d'Italia, l'Italia s'è desta, dell'elmo di Scipio s'è cinta la testa. Dov'è la Vittoria? Le "
		"porga la chioma, ché schiava di Roma Iddio la creò. Stringiamci a coorte, siam pronti alla morte, "
		"l'Italia chiamò. Noi fummo da secoli calpesti, derisi, perché non siam popolo, perché siam divisi.",
	  "CP1252 CP850" },
	{ "sv", "Du gamla, du fria, du fjällhöga nord, du tysta, du glädjerika sköna! Jag hälsar dig, vänaste land "
		"uppå jord, din sol, din himmel, dina ängder gröna. Du tronar på minnen från fornstora dar, då ärat "
		"ditt namn flög över jorden.",
	  "CP1252 CP850" },
	{ "da", "Der er et yndigt land, det står med brede bøge nær salten østerstrand; det bugter sig i bakke, dal, "
		"det hedder gamle Danmark, og det er Frejas sal. Der sad i fordums tid de harniskklædte kæmper, "
		"udhvilede fra strid.",
	  "CP1252 CP850" },
	{ "fi", "Oi maamme, Suomi, synnyinmaa, soi, sana kultainen! Ei laaksoa, ei kukkulaa, ei vettä, rantaa "
		"rakkaampaa, kuin kotimaa tää pohjoinen, maa kallis isien. Sun kukoistukses kuorestaan kerrankin "
		"puhkeaa.",
	  "CP1252 CP850" },
	{ "pl", "Jeszcze Polska nie zginęła, kiedy my żyjemy. Co nam obca przemoc wzięła, szablą odbierzemy. Marsz, "
		"marsz, Dąbrowski, z ziemi włoskiej do Polski. Za twoim przewodem złączym się z narodem. Przejdziem "
		"Wisłę, przejdziem Wartę, będziem Polakami.",
	  "CP1250 ISO-8859-2" },
	{ "cs", "Kde domov můj, kde domov můj? Voda hučí po lučinách, bory šumí po skalinách, v sadě skví se jara "
		"květ, zemský ráj to na pohled! A to je ta krásná země, země česká domov můj, země česká domov můj!",
	  "CP1250 ISO-8859-2" },
	{ "hu", "Isten, áldd meg a magyart jó kedvvel, bőséggel, nyújts feléje védő kart, ha küzd ellenséggel; bal "
		"sors akit régen tép, hozz rá víg esztendőt, megbűnhődte már e nép a múltat s jövendőt!",
	  "CP1250 ISO-8859-2" },
	{ "hr", "Lijepa naša domovino, oj junačka zemljo mila, stare slave djedovino, da bi vazda sretna bila! Mila, "
		"kano si nam slavna, mila si nam ti jedina, mila kuda si nam ravna, mila kuda si planina! Teci Dravo, "
		"Savo teci, nit' ti Dunav silu gubi, sinje more svijetu reci, da svoj narod Hrvat ljubi.",
	  "CP1250 ISO-8859-2" },
	{ "ro", "Deşteaptă-te, române, din somnul cel de moarte, în care te-adânciră barbarii de tirani! Acum ori "
		"niciodată croieşte-ţi altă soartă, la care să se-nchine şi cruzii tăi duşmani!",
	  "CP1250 ISO-8859-2" },
	{ "tr", "Korkma, sönmez bu şafaklarda yüzen al sancak; sönmeden yurdumun üstünde tüten en son ocak. O benim "
		"milletimin yıldızıdır, parlayacak; o benimdir, o benim milletimindir ancak. Çatma, kurban olayım, "
		"çehreni ey nazlı hilâl!",
	  "CP1254" },
	{ "lt", "Lietuva, Tėvyne mūsų, tu didvyrių žeme, iš praeities Tavo sūnūs te stiprybę semia. Tegul Tavo vaikai "
		"eina vien takais dorybės, tegul dirba Tavo naudai ir žmonių gerybei.",
	  "CP1257" },
	{ "lv", "Dievs, svētī Latviju, mūs' dārgo tēviju, svētī jel Latviju, ak, svētī jel to! Kur latvju meitas "
		"zied, kur latvju dēli dzied, laid mums tur laimē diet, mūs' Latvijā!",
	  "CP1257" },
	{ "ja", "さくら さくら 野山も里も 見わたす限り かすみか雲か 朝日ににおう さくら さくら 花ざかり。"
		"さくら さくら やよいの空は 見わたす限り かすみか雲か 匂いぞ出ずる いざや いざや 見にゆかん。"
		"君が代は 千代に八千代に さざれ石の 巌となりて 苔のむすまで",
	  "CP932 EUC-JP" },
	{ "zh-s", "床前明月光，疑是地上霜。举头望明月，低头思故乡。春眠不觉晓，处处闻啼鸟。夜来风雨声，花落知多少。"
		  "白日依山尽，黄河入海流。欲穷千里目，更上一层楼。我爱你，你爱我，我们的心永远在一起。",
	  "GB18030" },
	{ "zh-t", "床前明月光，疑是地上霜。舉頭望明月，低頭思故鄉。春眠不覺曉，處處聞啼鳥。夜來風雨聲，花落知多少。"
		  "白日依山盡，黃河入海流。欲窮千里目，更上一層樓。我愛你，你愛我，我們的心永遠在一起。",
	  "CP950" },
	{ "ko", "아리랑 아리랑 아라리요 아리랑 고개로 넘어간다 나를 버리고 가시는 님은 십리도 못가서 발병난다 "
		"청천하늘엔 잔별도 많고 우리네 가슴엔 희망도 많다",
	  "CP949" },
};

static char *enc(const char *s, const char *cs, size_t *n)
{
	iconv_t cd = iconv_open(cs, "UTF-8");
	size_t inl = strlen(s), cap = inl * 2 + 8, ol = cap;
	char *in = (char *)s, *out = malloc(cap), *o = out;

	if (cd == (iconv_t)-1) {
		fprintf(stderr, "no iconv %s\n", cs);
		free(out);
		return NULL;
	}
	if (iconv(cd, &in, &inl, &o, &ol) == (size_t)-1) {
		free(out);
		out = NULL;
	}
	iconv_close(cd);
	*n = o - out;
	return out;
}

static size_t prefix(const char *s, size_t want)
{
	size_t n = strlen(s), k = want < n ? want : n;
	while (k < n && s[k] != ' ')
		k++;
	return k;
}

static int round_trip(const char *text, size_t len, const char *cs, int prior, bool quiet)
{
	char *t = strndup(text, len), *b, *u;
	size_t n;
	int used, ok;

	if (!(b = enc(t, cs, &n))) {
		free(t);
		return -1;
	}
	u = cs_decode(b, n, CS_NONE, prior, &used);
	ok = u && !strcmp(u, t);
	if (!ok && !quiet)
		fprintf(stderr, "  %s as %s -> %s: %.60s\n", cs, cs_name(used), u ? "mismatch" : "NULL", u ? u : "");
	free(t);
	free(b);
	free(u);
	return ok;
}

int main(void)
{
	int tried = 0, word_fail = 0;

	for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
		char list[128], *save, *cs;
		snprintf(list, sizeof(list), "%s", samples[i].cs);
		for (cs = strtok_r(list, " ", &save); cs; cs = strtok_r(NULL, " ", &save)) {
			const char *t = samples[i].text;
			int r = round_trip(t, strlen(t), cs, FAM_NONE, false);
			if (r < 0)
				continue;
			tried++;
			if (!r)
				fprintf(stderr, "%s full %s\n", samples[i].lang, cs);
			CHECK(r == 1);
			r = round_trip(t, prefix(t, 40), cs, FAM_NONE, false);
			if (!r)
				fprintf(stderr, "%s line %s\n", samples[i].lang, cs);
			CHECK(r == 1);
			if (round_trip(t, prefix(t, 12), cs, FAM_NONE, true) == 0)
				word_fail++;
		}
	}
	printf("charset: %d sample encodings, %d two-word misses (logged only)\n", tried, word_fail);

	{
		const char *ru_en = "Припев: walk along the river, мы идём вдоль реки!\nКуплет второй, и снова мы поём вместе.";
		CHECK(round_trip(ru_en, strlen(ru_en), "CP1251", FAM_NONE, false) == 1);
		const char *quotes = "\x93It\x92s a long way\x94 \x96 she said\x85 to the top";
		int used;
		char *u = cs_decode(quotes, strlen(quotes), CS_NONE, FAM_NONE, &used);
		CHECK(u && !strcmp(u, "“It’s a long way” – she said… to the top"));
		free(u);
		u = cs_decode("Mixed by Peter T\x84gtgren\nRecorded 1997.", 38, CS_NONE, FAM_NONE, &used);
		CHECK(u && !strcmp(u, "Mixed by Peter Tägtgren\nRecorded 1997."));
		free(u);
		CHECK(round_trip("ÄRGER ÜBER GRÖSSE", strlen("ÄRGER ÜBER GRÖSSE"), "CP1252", FAM_NONE, false) == 1);
		CHECK(round_trip("Café del Mar", strlen("Café del Mar"), "CP1252", FAM_NONE, false) == 1);
		CHECK(round_trip("Żółć gęślą jaźń", strlen("Żółć gęślą jaźń"), "CP1250", FAM_NONE, false) == 1);
		CHECK(round_trip("Det blåser kaldt over fjorden, og båten går sakte hjem", 56, "CP1252", FAM_NONE, false) == 1);
	}
	{
		const char *kino = "Кино - Группа крови";
		const char *cyr[] = { "CP1251", "KOI8-R", "CP866", "ISO-8859-5" };
		for (size_t i = 0; i < sizeof(cyr) / sizeof(cyr[0]); i++) {
			int r = round_trip(kino, strlen(kino), cyr[i], FAM_CYR, false);
			if (r != 1)
				fprintf(stderr, "kino %s\n", cyr[i]);
			CHECK(r == 1);
		}
		const char *caps = "ГРУППА КРОВИ";
		CHECK(round_trip(caps, strlen(caps), "CP1251", FAM_CYR, false) == 1);
	}
	{
		int used;
		char *u;
		u = cs_decode("\xef\xbb\xbfhello", 8, CS_NONE, FAM_NONE, &used);
		CHECK(used == CS_UTF8 && !strcmp(u, "hello"));
		free(u);
		u = cs_decode("\xff\xfeh\0i\0", 6, CS_NONE, FAM_NONE, &used);
		CHECK(used == CS_UTF16LE && !strcmp(u, "hi"));
		free(u);
		u = cs_decode("\xfe\xff\0h\0i", 6, CS_NONE, FAM_NONE, &used);
		CHECK(used == CS_UTF16BE && !strcmp(u, "hi"));
		free(u);
		u = cs_decode("h\0e\0l\0l\0o\0 \0w\0", 14, CS_NONE, FAM_NONE, &used);
		CHECK(used == CS_UTF16LE && !strcmp(u, "hello w"));
		free(u);
		u = cs_decode("\x1f\x04\x40\x04\x38\x04 \0\x3c\x04\x38\x04\x40\x04", 14, CS_NONE, FAM_NONE, &used);
		CHECK(used == CS_UTF16LE && !strcmp(u, "При мир"));
		free(u);
		u = cs_decode("\xff\xfe\0\0h\0\0\0", 8, CS_NONE, FAM_NONE, &used);
		CHECK(used == CS_UTF32LE && !strcmp(u, "h"));
		free(u);
		u = cs_decode("caf\xc3\xa9 \xd0", 7, CS_NONE, FAM_NONE, &used);
		CHECK(used == CS_UTF8 && !strcmp(u, "café \xef\xbf\xbd"));
		free(u);
		u = cs_decode("", 0, CS_NONE, FAM_NONE, &used);
		CHECK(u && !*u);
		free(u);
		u = cs_decode("\xcf\xf0\xe8\xe2\xe5\xf2", 6, cs_by_name("CP866"), FAM_NONE, &used);
		CHECK(used == cs_by_name("CP866"));
		free(u);
		u = cs_decode("caf\xc3\xa9", 5, cs_by_name("CP866"), FAM_NONE, &used);
		CHECK(used == CS_UTF8 && !strcmp(u, "café"));
		free(u);
		CHECK(cs_by_name("windows-1251") == cs_by_name("CP1251"));
		CHECK(cs_by_name("Shift_JIS") == cs_by_name("CP932"));
		CHECK(cs_by_name("nope") == CS_NONE);
		CHECK(cs_prior("Привет") == FAM_CYR);
		CHECK(cs_prior("\xc3\x8f\xc3\xb0\xc3\xa8\xc3\xa2\xc3\xa5\xc3\xb2 \xc3\xac\xc3\xa8\xc3\xb0") == FAM_CYR);
		CHECK(cs_prior("Café") == FAM_WEST);
		CHECK(cs_prior("hello") == FAM_NONE);
	}
	{
		unsigned char rnd[4096];
		unsigned seed = 1;
		for (int r = 0; r < 50; r++) {
			for (size_t i = 0; i < sizeof(rnd); i++)
				rnd[i] = (seed = seed * 1103515245 + 12345) >> 16;
			free(cs_decode(rnd, (r * 97) % sizeof(rnd), CS_NONE, FAM_NONE, NULL));
		}
	}
	{
		const char *t = samples[0].text;
		size_t n, len = 0;
		char *one = enc(t, "CP1251", &n), *big = malloc(65536);
		while (len + n < 65536)
			memcpy(big + len, one, n), len += n;
		struct timespec a, b;
		clock_gettime(CLOCK_MONOTONIC, &a);
		free(cs_decode(big, len, CS_NONE, FAM_NONE, NULL));
		clock_gettime(CLOCK_MONOTONIC, &b);
		double ms = (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
		printf("charset: 64 KB CP1251 detected in %.1f ms\n", ms);
		CHECK(ms < MAX_DETECT_MS * (getenv("DISC_TEST_SLOW") ? 10 : 1));
		free(one);
		free(big);
	}
	CHECK_DONE();
}
