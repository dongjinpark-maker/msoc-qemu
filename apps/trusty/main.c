// SPDX-License-Identifier: GPL-2.0
/*
 * Test program for Trusty's Linux driver (modules/trusty): a TIPC round trip from Android
 * to a trusted app.
 *
 *   program -- /dev/trusty-ipc-dev0 --> trusty-ipc (virtio) --> virtqueue in memory shared
 *   with Trusty --> Trusty's TIPC --> AVB app (S-EL0), and the reply back the same way.
 *
 * The AVB app is used because it accepts connections from the normal world and has a
 * request without side effects: "get version" (trusty/user/app/avb/ipc/avb_ipc.h).
 * Prints one PASS/FAIL line per check and RESULT PASS|FAIL.
 */
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/* the driver's include/uapi/linux/trusty/ipc.h */
#define TIPC_IOC_MAGIC		'r'
#define TIPC_IOC_CONNECT	_IOW(TIPC_IOC_MAGIC, 0x80, char *)

#define TIPC_DEV		"/dev/trusty-ipc-dev0"
/* the core device is "trusty-ffa:trusty-core" when it comes from the device tree */
#define VERSION_ATTR		"/sys/bus/platform/drivers/trusty-core/*/trusty_version"
#define AVB_PORT		"com.android.trusty.avb"
#define AVB_GET_VERSION		(2u << 1)
#define AVB_RESP_BIT		1u
#define ROUND_TRIPS		50

struct avb_message {
	uint32_t cmd;
	uint32_t result;
	uint32_t payload[4];
};

static int failed;

static void check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(int ok, const char *fmt, ...)
{
	va_list ap;

	printf("%s  ", ok ? "PASS" : "FAIL");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	if (!ok)
		failed = 1;
}

/* the device node appears when Trusty's virtio device has been set up */
static int open_tipc(int wait_ms)
{
	int fd;

	for (;;) {
		fd = open(TIPC_DEV, O_RDWR);
		if (fd >= 0 || wait_ms <= 0)
			return fd;
		usleep(100000);
		wait_ms -= 100;
	}
}

static int avb_get_version(int fd, struct avb_message *resp)
{
	struct avb_message req = { .cmd = AVB_GET_VERSION };
	ssize_t n;

	if (write(fd, &req, 8) != 8)
		return -1;
	memset(resp, 0xff, sizeof(*resp));
	n = read(fd, resp, sizeof(*resp));
	return (int)n;
}

int main(void)
{
	struct avb_message resp;
	struct timespec t0, t1;
	char line[256] = "";
	int fd, fd2, n, i, ok;
	FILE *f;
	double ms;

	glob_t g;

	f = glob(VERSION_ATTR, 0, NULL, &g) == 0 ? fopen(g.gl_pathv[0], "r") : NULL;
	if (f) {
		if (fgets(line, sizeof(line), f))
			line[strcspn(line, "\n")] = 0;
		fclose(f);
	}
	check(strstr(line, "Project:") != NULL, "driver read Trusty's version: %s", line);

	fd = open_tipc(10000);
	check(fd >= 0, "open %s%s%s", TIPC_DEV, fd < 0 ? ": " : "", fd < 0 ? strerror(errno) : "");
	if (fd < 0) {
		printf("RESULT FAIL\n");
		return 1;
	}

	n = ioctl(fd, TIPC_IOC_CONNECT, AVB_PORT);
	check(n == 0, "connect to %s%s%s", AVB_PORT, n ? ": " : "", n ? strerror(errno) : "");
	if (n == 0) {
		n = avb_get_version(fd, &resp);
		check(n == 12 && resp.cmd == (AVB_GET_VERSION | AVB_RESP_BIT) && resp.result == 0,
		      "AVB app answered: %d bytes, cmd 0x%x, result %u, version %u", n, resp.cmd,
		      resp.result, resp.payload[0]);

		clock_gettime(CLOCK_MONOTONIC, &t0);
		for (i = 0, ok = 1; i < ROUND_TRIPS && ok; i++)
			ok = avb_get_version(fd, &resp) == 12 && resp.result == 0;
		clock_gettime(CLOCK_MONOTONIC, &t1);
		ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
		check(ok, "%d more round trips, %.1f ms each", i, ms / (i ? i : 1));
	}

	/* a second channel while the first is open, to a port nobody listens on */
	fd2 = open(TIPC_DEV, O_RDWR);
	if (fd2 >= 0) {
		n = ioctl(fd2, TIPC_IOC_CONNECT, "com.android.trusty.msoc.no-such-port");
		check(n != 0, "connect to a port that does not exist is refused (%s)",
		      n ? strerror(errno) : "connected");
		close(fd2);
	} else {
		check(0, "second open: %s", strerror(errno));
	}

	close(fd);
	printf("RESULT %s\n", failed ? "FAIL" : "PASS");
	return failed;
}
