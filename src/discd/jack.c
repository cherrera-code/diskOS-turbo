#include "jack.h"

#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <syslog.h>
#include <unistd.h>

#define PAGE 0x1000
#define GPIO_BASE 0x10010000
#define PB_PIN_WORD (0x100 / 4)
#define JACK_35_BIT 20

#define CPM_BASE 0x10000000
#define CLKGR0 (0x20 / 4)
#define CLKGR0_SADC (1u << 13)

#define SADC_BASE 0x10070000
#define SADC_ENA (0x00 / 4)
#define SADC_CFG (0x04 / 4)
#define SADC_MASK (0x08 / 4)
#define SADC_FLAG (0x0c / 4)
#define SADC_DATA_23 (0x14 / 4)
#define SADC_CLK (0x20 / 4)
#define SADC_STABLE (0x24 / 4)
#define SADC_POWER_OFF (1u << 15)
#define SADC_CFG_RUN 1u
#define SADC_ALL 0x3fu
#define SADC_CLK_STOCK 0x00630177
#define SADC_VREF_MV 1800
#define JACK_44_CH 2

struct det {
	int state, pending;
};

static volatile uint32_t *gpio, *sadc;
static int mv44 = -1;
static bool timeout_logged;
static struct det se = { -1, -1 }, bal = { -1, -1 };

static int read_35(void)
{
	return (gpio[PB_PIN_WORD] >> JACK_35_BIT) & 1;
}

static bool wait_bits(volatile uint32_t *reg, uint32_t mask, uint32_t want, int tries, int step_us)
{
	for (int i = 0; i < tries; i++) {
		if ((*reg & mask) == want)
			return true;
		usleep(step_us);
	}
	return (*reg & mask) == want;
}

static int read_44_mv(void)
{
	const uint32_t bit = 1u << JACK_44_CH;

	sadc[SADC_FLAG] = bit;
	sadc[SADC_ENA] |= bit;
	if (!wait_bits(&sadc[SADC_FLAG], bit, bit, 50, 100)) {
		if (!timeout_logged)
			syslog(LOG_WARNING, "4.4 mm detect: ADC conversion timeout");
		timeout_logged = true;
		return -1;
	}
	mv44 = (int)((sadc[SADC_DATA_23] & 0x3ff) * SADC_VREF_MV >> 10);
	sadc[SADC_FLAG] = bit;
	return mv44;
}

static int read_44(void)
{
	int mv = read_44_mv();

	if (mv < 0)
		return -1;
	if (mv >= 1501 || (mv >= 801 && mv <= 949))
		return 1;
	if (mv >= 1151 && mv <= 1349)
		return 0;
	return -1;
}

static bool det_update(struct det *d, int v)
{
	if (v < 0)
		return false;
	if (v == d->state) {
		d->pending = -1;
		return false;
	}
	if (v != d->pending) {
		d->pending = v;
		return false;
	}
	d->state = v;
	d->pending = -1;
	return true;
}

static void *map(int fd, off_t base, int prot, const char *what)
{
	void *p = mmap(NULL, PAGE, prot, MAP_SHARED, fd, base);

	if (p == MAP_FAILED) {
		syslog(LOG_WARNING, "%s detect off: mmap: %m", what);
		return NULL;
	}
	return p;
}

static void init_35(int fd)
{
	gpio = map(fd, GPIO_BASE, PROT_READ, "3.5 mm");
	if (gpio)
		se.state = read_35();
}

static bool sadc_clock_on(int fd)
{
	volatile uint32_t *cpm = map(fd, CPM_BASE, PROT_READ | PROT_WRITE, "4.4 mm");
	uint32_t gr;

	if (!cpm)
		return false;
	gr = cpm[CLKGR0];
	if (gr & CLKGR0_SADC) {
		cpm[CLKGR0] = cpm[CLKGR0] & ~CLKGR0_SADC;
		syslog(LOG_INFO, "4.4 mm detect: SADC clock enabled (CLKGR0 was %08x)", gr);
	}
	munmap((void *)cpm, PAGE);
	return true;
}

static bool sadc_start(void)
{
	syslog(LOG_INFO, "4.4 mm detect: SADC found ena %08x cfg %08x clk %08x stable %08x", sadc[SADC_ENA],
	       sadc[SADC_CFG], sadc[SADC_CLK], sadc[SADC_STABLE]);
	sadc[SADC_ENA] |= SADC_POWER_OFF;
	if (!wait_bits(&sadc[SADC_ENA], SADC_POWER_OFF, SADC_POWER_OFF, 200, 50))
		return false;
	sadc[SADC_MASK] |= SADC_ALL;
	sadc[SADC_FLAG] = SADC_ALL;
	sadc[SADC_CLK] = SADC_CLK_STOCK;
	sadc[SADC_STABLE] = (sadc[SADC_STABLE] & ~0xffffu) | 1;
	sadc[SADC_CFG] |= SADC_CFG_RUN;
	sadc[SADC_ENA] &= ~SADC_POWER_OFF;
	if (!wait_bits(&sadc[SADC_ENA], SADC_POWER_OFF, 0, 200, 50))
		return false;
	usleep(2000);
	return true;
}

static void init_44(int fd)
{
	int v;

	if (!sadc_clock_on(fd))
		return;
	sadc = map(fd, SADC_BASE, PROT_READ | PROT_WRITE, "4.4 mm");
	if (!sadc)
		return;
	if (!sadc_start()) {
		syslog(LOG_WARNING, "4.4 mm detect off: SADC power timeout");
		munmap((void *)sadc, PAGE);
		sadc = NULL;
		return;
	}
	v = read_44();
	bal.state = v < 0 ? 0 : v;
}

void jack_init(void)
{
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);

	if (fd < 0) {
		syslog(LOG_WARNING, "jack detect off: /dev/mem: %m");
		return;
	}
	init_35(fd);
	init_44(fd);
	close(fd);
}

bool jack_tick(void)
{
	bool changed = false;

	if (gpio)
		changed |= det_update(&se, read_35());
	if (sadc)
		changed |= det_update(&bal, read_44());
	return changed;
}

int jack_state(void)
{
	if (se.state < 0 && bal.state < 0)
		return -1;
	return se.state > 0 || bal.state > 0;
}

int jack_35(void)
{
	return se.state;
}

int jack_44(void)
{
	return bal.state;
}

int jack_44_mv(void)
{
	return sadc ? mv44 : -1;
}
