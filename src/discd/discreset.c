#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

#define PAGE 0x1000
#define CPM_BASE 0x10000000
#define CLKGR0 (0x20 / 4)
#define CLKGR0_TCU (1u << 18)
#define TCU_BASE 0x10002000
#define WDT_TDR (0x00 / 4)
#define WDT_TCER (0x04 / 4)
#define WDT_TCNT (0x08 / 4)
#define WDT_TCSR (0x0c / 4)
#define TCU_TSCR (0x3c / 4)
#define TSCR_WDT (1u << 16)
#define TCSR_RTC_CLK 2u

static volatile uint32_t *map(int fd, off_t base)
{
	void *p = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, base);

	return p == MAP_FAILED ? NULL : p;
}

int main(void)
{
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	volatile uint32_t *cpm = NULL, *tcu = NULL;

	if (fd >= 0) {
		cpm = map(fd, CPM_BASE);
		tcu = map(fd, TCU_BASE);
	}
	if (!cpm || !tcu) {
		perror("discreset: /dev/mem");
		return 1;
	}
	sync();
	/* The kernel's restart path halts on this board; a watchdog compare value of 0 resets at once. */
	cpm[CLKGR0] &= ~CLKGR0_TCU;
	tcu[TCU_TSCR] = TSCR_WDT;
	tcu[WDT_TCER] = 0;
	tcu[WDT_TCSR] = TCSR_RTC_CLK;
	tcu[WDT_TDR] = 0;
	tcu[WDT_TCNT] = 0;
	tcu[WDT_TCER] = 1;
	sleep(5);
	fprintf(stderr, "discreset: still running\n");
	return 1;
}
