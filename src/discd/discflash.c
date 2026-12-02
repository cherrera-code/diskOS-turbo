#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <linux/fs.h>
#include <mtd/mtd-user.h>

#define BLOCK 131072
#define PAGE 2048
#define TRIES 3
#define INCOMPLETE "the NAND rootfs is incomplete; write it again before rebooting (disc-update, or disc-flash rootfs)"

static unsigned char src[BLOCK], got[BLOCK];

static void die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fputs("discflash: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	exit(1);
}

static int find_mtd(const char *name)
{
	char line[128], quoted[64];
	int n, found = -1;
	FILE *f = fopen("/proc/mtd", "r");

	if (!f)
		return -1;
	snprintf(quoted, sizeof(quoted), "\"%s\"\n", name);
	while (fgets(line, sizeof(line), f)) {
		const char *q = strchr(line, '"');

		if (q && !strcmp(q, quoted) && sscanf(line, "mtd%d:", &n) == 1) {
			found = n;
			break;
		}
	}
	fclose(f);
	return found;
}

static int full_pread(int fd, void *buf, size_t len, off_t off)
{
	size_t done = 0;

	while (done < len) {
		ssize_t r = pread(fd, (char *)buf + done, len - done, off + (off_t)done);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		done += (size_t)r;
	}
	return 0;
}

static void load(int img, off_t size, unsigned i)
{
	off_t off = (off_t)i * BLOCK;
	size_t n = size - off < BLOCK ? (size_t)(size - off) : BLOCK;

	memset(src + n, 0, BLOCK - n);
	if (full_pread(img, src, n, off))
		die("cannot read block %u of the image", i);
}

static struct mtd_ecc_stats ecc(int mtd)
{
	struct mtd_ecc_stats s = {0};

	ioctl(mtd, ECCGETSTATS, &s);
	return s;
}

static int matches(int mtd, off_t off, int strict)
{
	struct mtd_ecc_stats a = ecc(mtd), b;
	int same = !full_pread(mtd, got, BLOCK, off) && !memcmp(got, src, BLOCK);

	b = ecc(mtd);
	return same && b.failed == a.failed && (!strict || b.corrected == a.corrected);
}

static int program(int mtd, off_t off)
{
	struct erase_info_user e = { .start = (uint32_t)off, .length = BLOCK };

	for (int t = 0; t < TRIES; t++)
		if (!ioctl(mtd, MEMERASE, &e) && pwrite(mtd, src, BLOCK, off) == BLOCK && matches(mtd, off, 0))
			return 0;
	return -1;
}

static int list_bad(void)
{
	char mtd_path[64];
	struct mtd_info_user info;
	unsigned count = 0;
	int num = find_mtd("rootfs"), mtd;

	if (num < 0)
		die("no rootfs partition in /proc/mtd");
	snprintf(mtd_path, sizeof(mtd_path), "/dev/mtd%d", num);
	mtd = open(mtd_path, O_RDONLY);
	if (mtd < 0 || ioctl(mtd, MEMGETINFO, &info))
		die("%s: %s", mtd_path, strerror(errno));
	printf("%s bad blocks:", mtd_path);
	for (unsigned b = 0; b < info.size / info.erasesize; b++) {
		loff_t off = (loff_t)b * info.erasesize;
		int r = ioctl(mtd, MEMGETBADBLOCK, &off);

		if (r < 0)
			die("cannot check block %u: %s", b, strerror(errno));
		if (r) {
			printf(" %u", b);
			count++;
		}
	}
	printf(" (%u)\n", count);
	return 0;
}

int main(int argc, char **argv)
{
	int dry = argc == 3 && !strcmp(argv[1], "-n");
	const char *path = argv[argc - 1];
	char bdev_path[64], mtd_path[64];
	struct mtd_info_user info;
	struct timespec t0, t1;
	unsigned char sb[96];
	struct stat st;
	uint64_t used = 0;
	unsigned n, total, ngood = 0, *good, written = 0, same = 0, newbad = 0, p = 0;
	int num, bdev, mtd, img;

	if (argc == 2 && !strcmp(argv[1], "-b"))
		return list_bad();
	if (argc != 2 + dry) {
		fprintf(stderr, "usage: discflash [-n] SQUASHFS | discflash -b\n");
		return 2;
	}
	num = find_mtd("rootfs");
	if (num < 0)
		die("no rootfs partition in /proc/mtd");
	snprintf(bdev_path, sizeof(bdev_path), "/dev/mtdblock_bbt_ro%d", num);
	snprintf(mtd_path, sizeof(mtd_path), "/dev/mtd%d", num);

	bdev = open(bdev_path, O_RDONLY | O_EXCL);
	if (bdev < 0 && errno == EBUSY)
		die("%s is mounted; boot the image with disc-tryboot first", bdev_path);
	if (bdev < 0)
		die("%s: %s", bdev_path, strerror(errno));
	mtd = open(mtd_path, dry ? O_RDONLY : O_RDWR);
	if (mtd < 0 || ioctl(mtd, MEMGETINFO, &info))
		die("%s: %s", mtd_path, strerror(errno));
	if ((info.type != MTD_NANDFLASH && info.type != MTD_MLCNANDFLASH) || info.erasesize != BLOCK ||
	    info.writesize != PAGE || !(info.flags & MTD_WRITEABLE))
		die("%s is not a writable NAND with 128 KiB blocks and 2 KiB pages", mtd_path);

	img = open(path, O_RDONLY);
	if (img < 0 || fstat(img, &st) || full_pread(img, sb, sizeof(sb), 0))
		die("cannot read %s", path);
	for (int k = 7; k >= 0; k--)
		used = used << 8 | sb[40 + k];
	if (memcmp(sb, "hsqs", 4) || used < sizeof(sb) || used > (uint64_t)st.st_size)
		die("%s is not a squashfs image", path);
	n = (unsigned)((st.st_size + BLOCK - 1) / BLOCK);

	total = info.size / BLOCK;
	good = malloc(total * sizeof(*good));
	if (!good)
		die("out of memory");
	for (unsigned b = 0; b < total; b++) {
		loff_t off = (loff_t)b * BLOCK;
		int r = ioctl(mtd, MEMGETBADBLOCK, &off);

		if (r < 0)
			die("cannot check block %u: %s", b, strerror(errno));
		if (!r)
			good[ngood++] = b;
	}
	if (n > ngood)
		die("%s needs %u blocks, %s has %u good ones", path, n, mtd_path, ngood);

	if (!dry) {
		sigset_t hold;

		/* disc-sh starts every session with ^C; a write must not stop halfway */
		sigemptyset(&hold);
		sigaddset(&hold, SIGINT);
		sigaddset(&hold, SIGTERM);
		sigaddset(&hold, SIGHUP);
		sigaddset(&hold, SIGQUIT);
		sigprocmask(SIG_BLOCK, &hold, NULL);
	}
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (unsigned i = 0; i < n; i++, p++) {
		load(img, st.st_size, i);
		for (;;) {
			off_t off;
			loff_t bad;

			if (p >= ngood)
				die("out of good blocks after %u went bad; " INCOMPLETE, newbad);
			off = (off_t)good[p] * BLOCK;
			if (matches(mtd, off, 1)) {
				same++;
				break;
			}
			if (dry || !program(mtd, off)) {
				written++;
				break;
			}
			bad = off;
			if (ioctl(mtd, MEMSETBADBLOCK, &bad))
				die("block %u fails and cannot be marked bad; " INCOMPLETE, good[p]);
			fprintf(stderr, "discflash: block %u fails, marked bad\n", good[p]);
			newbad++;
			p++;
		}
	}
	if (!dry) {
		if (ioctl(bdev, BLKFLSBUF, 0))
			die("%s: cannot drop its cache: %s", bdev_path, strerror(errno));
		for (unsigned i = 0; i < n; i++) {
			load(img, st.st_size, i);
			if (full_pread(bdev, got, BLOCK, (off_t)i * BLOCK) || memcmp(got, src, BLOCK))
				die("block %u reads back wrong through %s%s", i, bdev_path,
				    newbad ? " (it may still map the new bad blocks the old way: reboot, then disc-verify)" : "");
		}
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	printf("rootfs: %u blocks, %u %s, %u unchanged, %u newly bad, %.1f s\n", n, written, dry ? "differ" : "written",
	       same, newbad, (double)(t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9);
	return 0;
}
