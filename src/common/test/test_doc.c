#include "check.h"
#include <disc/charset.h>
#include <disc/doc.h>

#include <stdlib.h>
#include <string.h>

int main(void)
{
	int used;
	char *t;

	const char *rtf1 = "{\\rtf1\\ansi\\deff0\\deftab720{\\fonttbl{\\f0\\fnil MS Sans Serif;}{\\f1\\froman\\fcharset2 Symbol;}"
			   "{\\f2\\fswiss\\fcharset204{\\*\\fname Arial;}Arial Cyr;}}\n{\\colortbl\\red0\\green0\\blue0;}\n"
			   "\\deflang1049\\pard\\plain\\f2\\fs24 Don\\rquote t Wait\\plain\\f2\\fs22\\i \n\\par \n\\par "
			   "\\'cf\\'f0\\'e8\\'e2\\'e5\\'f2, \\'ec\\'e8\\'f0\n\\par Second line\\tab here\n\\par }";
	t = rtf_text(rtf1, strlen(rtf1), CS_NONE, 0, &used);
	CHECK(t && !strcmp(t, "Don’t Wait\n\nПривет, мир\nSecond line here"));
	free(t);

	const char *rtf2 = "{\\rtf1\\ansi\\ansicpg1251\\uc1 \\deff0{\\fonttbl{\\f0\\froman\\fcharset0 Times;}"
			   "{\\f1\\fswiss\\fcharset0 Arial;}}{\\*\\generator Msftedit;}\\pard\\f1 Caf\\'e9? "
			   "\\u1055?\\u1088?\\u1080? \\ldblquote x\\rdblquote\\par}";
	t = rtf_text(rtf2, strlen(rtf2), CS_NONE, 0, &used);
	CHECK(t && !strcmp(t, "Cafй? При “x”"));
	free(t);

	const char *rtf3 = "{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0\\fnil Sans;}}\\pard Bl\\'e5 \\'f6gon\\par "
			   "Det bl\\'e5ser kallt \\'f6ver fj\\'e4llen och sj\\'f6n\\par}";
	t = rtf_text(rtf3, strlen(rtf3), CS_NONE, 0, &used);
	CHECK(t && !strcmp(t, "Blå ögon\nDet blåser kallt över fjällen och sjön"));
	CHECK(used == cs_by_name("CP1252"));
	free(t);

	const char *h1 = "<html><head><meta http-equiv=\"Content-Type\" content=\"text/html; charset=windows-1251\">"
			 "<title>T</title><style>p{}</style></head><body><h2>1. \xcf\xe5\xf1\xed\xff</h2>\n<p>First\n line"
			 " &amp; more<br>Second&nbsp;line &#1055;&#x440; &eacute;</p><!-- c --><pre>a\n  b</pre></body>";
	t = html_text(h1, strlen(h1), CS_NONE, 0, &used);
	CHECK(t && !strcmp(t, "1. Песня\n\nFirst line & more\nSecond line Пр é\n\na\nb"));
	CHECK(used == cs_by_name("CP1251"));
	free(t);

	const char *doc = "BAND LYRICS\nAlbum (2000)\n\n1. Opening Song\n2. Second Song (Bonus Track)\n3. Third Song\n\n\n"
			  "1. Opening Song\n\nLine one of the first\nLine two of the first\n\nChorus of the first\n\n"
			  "2. Second Song\n\nThe second begins\nOpening Song is mentioned\nand goes on\n\n\n"
			  "3. Third Song\n\nThird text one\nThird text two\n";
	const char *others[] = { "01 - Opening Song", "02 - Second Song (Bonus Track)", "03 - Third Song" };
	t = doc_section(doc, "Opening Song", 1, others, 3);
	CHECK(t && !strcmp(t, "Line one of the first\nLine two of the first\n\nChorus of the first"));
	free(t);
	t = doc_section(doc, "Second Song (Bonus Track)", 2, others, 3);
	CHECK(t && !strcmp(t, "The second begins\nOpening Song is mentioned\nand goes on"));
	free(t);
	t = doc_section(doc, "Third Song", 3, NULL, 0);
	CHECK(t && !strcmp(t, "Third text one\nThird text two"));
	free(t);
	CHECK(!doc_section(doc, "Missing Song", 4, others, 3));

	const char *ru = "1. Демоны замка\n\nПервая строка\nВторая строка\n\n2. Другая песня\n\nНе та\nсовсем\n";
	t = doc_section(ru, "Демоны Замка", 1, NULL, 0);
	CHECK(t && !strcmp(t, "Первая строка\nВторая строка"));
	free(t);
	t = doc_section("Title Here\n\n2 hearts beat as one\nand another line\n", "Title here", 0, NULL, 0);
	CHECK(t && !strcmp(t, "2 hearts beat as one\nand another line"));
	free(t);

	t = doc_text("\xff\xfe" "1\0.\0 \0A\0\n\0x\0\n\0y\0", 18, "Lyrics.txt", CS_NONE, 0, &used);
	CHECK(t && !strcmp(t, "1. A\nx\ny") && used == CS_UTF16LE);
	free(t);
	CHECK_DONE();
}
