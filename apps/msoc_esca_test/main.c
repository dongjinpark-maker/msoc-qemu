// SPDX-License-Identifier: GPL-2.0
/*
 * Test program of the msoc_esca_test module: IPC between the kernel's ESCA driver and the
 * firmware of the two always-on sub-systems (APM0: PHY layer, ASM: APP layer). Says PASS or
 * FAIL for each step (exit status 0 or 1).
 *
 *   msoc_esca_test [rounds]      default 1000 loopback requests per layer
 */
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "msoc_esca_test.h"

static const char *const layer_name[] = { "phy0", "app" };
static int fail;

static void step(int ok, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));
static void step(int ok, const char *fmt, ...)
{
	va_list ap;

	printf("%s  ", ok ? "PASS" : "FAIL");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	if (!ok)
		fail = 1;
}

static int run(int fd, struct msoc_esca_test_req *r, unsigned layer, unsigned op, unsigned count)
{
	memset(r, 0, sizeof(*r));
	r->layer = layer;
	r->op = op;
	r->count = count;
	return ioctl(fd, MSOC_ESCA_TEST_IOC_RUN, r);
}

static void one(int fd, unsigned layer, unsigned op, unsigned count, const char *what)
{
	struct msoc_esca_test_req r;

	if (run(fd, &r, layer, op, count) != 0) {
		step(0, "%s: %s: ioctl: %s", layer_name[layer], what, strerror(errno));
		return;
	}
	step(r.ok == count && !r.fail && !r.err && !r.busy,
	     "%s: %s: %u of %u, %llu / %llu / %llu us (min / mean / max)%s",
	     layer_name[layer], what, r.ok, count,
	     (unsigned long long)r.min_ns / 1000,
	     (unsigned long long)(count ? r.total_ns / count : 0) / 1000,
	     (unsigned long long)r.max_ns / 1000,
	     r.err ? ", driver error" : r.busy ? ", requests left in the firmware" : "");
}

int main(int argc, char **argv)
{
	unsigned rounds = argc > 1 ? (unsigned)atoi(argv[1]) : 1000;
	int fd = open("/dev/msoc_esca_test", O_RDWR | O_CLOEXEC);

	if (fd < 0) {
		printf("FAIL  open /dev/msoc_esca_test: %s (is msoc_esca_test.ko loaded?)\n",
		       strerror(errno));
		return 1;
	}
	for (unsigned layer = 0; layer < 2; layer++) {
		one(fd, layer, MSOC_ESCA_OP_LOOPBACK, rounds, "loopback on the FRAMEWORK channel");
		one(fd, layer, MSOC_ESCA_OP_IRQSYNC, 20, "channel that answers with an interrupt");
		one(fd, layer, MSOC_ESCA_OP_NOTIFY, 50, "message from the firmware through a queue");
		one(fd, layer, MSOC_ESCA_OP_ASYNC, 20, "request answered through a queue");
	}

	/* both layers from four processes at once */
	{
		pid_t pid[4];
		int bad = 0;

		fflush(stdout);
		for (int i = 0; i < 4; i++) {
			pid[i] = fork();
			if (pid[i] == 0) {
				struct msoc_esca_test_req r;
				int rc = run(fd, &r, i & 1, MSOC_ESCA_OP_LOOPBACK, rounds / 4);

				_exit(rc != 0 || r.ok != rounds / 4 || r.fail || r.err);
			}
		}
		for (int i = 0; i < 4; i++) {
			int st = 0;

			if (pid[i] < 0 || waitpid(pid[i], &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st))
				bad++;
		}
		step(!bad, "four processes at once, %u loopback requests each on both layers",
		     rounds / 4);
	}
	close(fd);
	printf("RESULT %s\n", fail ? "FAIL" : "PASS");
	return fail;
}
