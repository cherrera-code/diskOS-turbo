#include "jack.h"

#include <fcntl.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <syslog.h>
#include <unistd.h>

#define GPIO_BASE 0x10010000
#define GPIO_SIZE 0x1000
#define PB_PIN_WORD (0x100 / 4)
#define JACK_35_BIT 20
#define JACK_44_ADC "/dev/jz_adc_aux_2"
#define ADC_ENABLE _IO('A', 0x0b)

struct det {
	int state, pending;
};

static volatile uint32_t *gpio;
static int adc = -1;
static struct det se = { -1, -1 }, bal = { -1, -1 };

static int read_35(void)
{
	return (gpio[PB_PIN_WORD] >> JACK_35_BIT) & 1;
}

static int read_44(void)
{
	int32_t mv;

	if (read(adc, &mv, sizeof(mv)) != sizeof(mv))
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

static void init_35(void)
{
	int fd = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
	void *p;

	if (fd < 0) {
		syslog(LOG_WARNING, "3.5 mm detect off: /dev/mem: %m");
		return;
	}
	p = mmap(NULL, GPIO_SIZE, PROT_READ, MAP_SHARED, fd, GPIO_BASE);
	close(fd);
	if (p == MAP_FAILED) {
		syslog(LOG_WARNING, "3.5 mm detect off: mmap: %m");
		return;
	}
	gpio = p;
	se.state = read_35();
}

static void init_44(void)
{
	int v;

	adc = open(JACK_44_ADC, O_RDWR | O_CLOEXEC);
	if (adc < 0) {
		syslog(LOG_WARNING, "4.4 mm detect off: " JACK_44_ADC ": %m");
		return;
	}
	if (ioctl(adc, ADC_ENABLE) < 0) {
		syslog(LOG_WARNING, "4.4 mm detect off: ADC enable: %m");
		close(adc);
		adc = -1;
		return;
	}
	v = read_44();
	bal.state = v < 0 ? 0 : v;
}

void jack_init(void)
{
	init_35();
	init_44();
}

bool jack_tick(void)
{
	bool changed = false;

	if (gpio)
		changed |= det_update(&se, read_35());
	if (adc >= 0)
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
