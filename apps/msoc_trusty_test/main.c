// SPDX-License-Identifier: GPL-2.0
/*
 * Test program of the msoc_trusty_test module: talks to Trusty running as a secure
 * partition, through /dev/msoc_trusty_test.
 *   - direct requests: idle query, version string, CPU count, an unknown message
 *   - every CPU: Trusty's execution context of that CPU answers and runs (FFA_RUN)
 *   - Trusty asks for the CPU: after a nopcall it rings its doorbell, the kernel gets the
 *     schedule receiver interrupt and the module runs Trusty
 *   - a standard call: queued with a direct request, done by a Trusty thread when Trusty
 *     gets the CPU, result fetched with another direct request
 * Prints one PASS/FAIL line per check and RESULT PASS|FAIL.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "msoc_trusty_test.h"

#define WAIT_STEP_US	20000
#define WAIT_STEPS	100		/* 2 s */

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

/* one direct request; 0 if Trusty answered, then *m holds the response */
static int request(int fd, struct msoc_trusty_test_msg *m, __u64 msg, __u64 a, __u64 b, __u64 c)
{
	*m = (struct msoc_trusty_test_msg){ .data = { msg, a, b, c } };
	return ioctl(fd, MSOC_TRUSTY_TEST_IOC_SEND, m);
}

/* the same, for the calls whose result is a small signed number */
static long call(int fd, __u64 msg, __u64 a, __u64 b)
{
	struct msoc_trusty_test_msg m;

	if (request(fd, &m, msg, a, b, 0) != 0)
		return -1000 - errno;
	return (long)m.data[0];
}

static int pin(int cpu)
{
	cpu_set_t set;

	CPU_ZERO(&set);
	CPU_SET(cpu, &set);
	return sched_setaffinity(0, sizeof(set), &set);
}

static void unpin(int ncpu)
{
	cpu_set_t set;
	int i;

	CPU_ZERO(&set);
	for (i = 0; i < ncpu; i++)
		CPU_SET(i, &set);
	sched_setaffinity(0, sizeof(set), &set);
}

static void test_requests(int fd)
{
	struct msoc_trusty_test_msg m;
	char str[256];
	long len, r;
	int i;

	if (request(fd, &m, TRUSTY_FFA_MSG_IS_IDLE, 0, 0, 0) != 0) {
		check(0, "direct request: %s", strerror(errno));
		return;
	}
	check(m.data[0] <= 1, "direct request to partition 0x%04x from cpu %u: idle query -> %llu",
	      m.partition_id, m.cpu, (unsigned long long)m.data[0]);

	len = call(fd, TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_GET_VERSION_STR, 0xffffffffu);
	if (len > 0 && len < (long)sizeof(str)) {
		for (i = 0; i < len; i++) {
			r = call(fd, TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_GET_VERSION_STR, i);
			str[i] = r >= 0x20 && r < 0x7f ? (char)r : '.';
		}
		str[len] = 0;
		while (len > 0 && str[len - 1] == '.')	/* the string ends with a newline */
			str[--len] = 0;
		check(strstr(str, "Project:") != NULL, "version string, %ld characters: %s", len, str);
	} else {
		check(0, "version string length %ld", len);
	}

	r = call(fd, TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_GET_SMP_MAX_CPUS, 0);
	check(r > 0, "CPUs Trusty is built for: %ld", r);
	r = call(fd, 63, 0, 0);
	check(r == SM_ERR_NOT_SUPPORTED, "unknown message is refused (%ld)", r);
}

static void test_cpus(int fd, int ncpu)
{
	struct msoc_trusty_test_msg m;
	struct msoc_trusty_test_run run;
	int cpu, i, ok;
	long idle;

	for (cpu = 0; cpu < ncpu; cpu++) {
		if (pin(cpu) != 0) {
			check(0, "cpu %d: cannot run there: %s", cpu, strerror(errno));
			continue;
		}
		ok = request(fd, &m, TRUSTY_FFA_MSG_IS_IDLE, 0, 0, 0) == 0 && m.cpu == (unsigned)cpu &&
		     m.data[0] <= 1;
		/* give Trusty this CPU until it has nothing left to run here */
		idle = -1;
		memset(&run, 0xff, sizeof(run));
		for (i = 0; ok && i < 50; i++) {
			if (ioctl(fd, MSOC_TRUSTY_TEST_IOC_RUN, &run) != 0 || run.ret != 0 ||
			    run.cpu != (unsigned)cpu)
				break;
			idle = call(fd, TRUSTY_FFA_MSG_IS_IDLE, 0, 0);
			if (idle != 0)
				break;
		}
		check(ok && run.ret == 0 && idle == 1,
		      "cpu %d: Trusty's context answers, FFA_RUN %d, idle afterwards %ld", cpu,
		      run.ret, idle);
	}
	unpin(ncpu);
}

static int stats(int fd, struct msoc_trusty_test_stats *s)
{
	memset(s, 0, sizeof(*s));
	return ioctl(fd, MSOC_TRUSTY_TEST_IOC_STATS, s);
}

static void test_sched_recv(int fd)
{
	struct msoc_trusty_test_stats before, now;
	long r;
	int i;

	if (stats(fd, &before) != 0) {
		check(0, "module counters: %s", strerror(errno));
		return;
	}
	r = call(fd, TRUSTY_FFA_MSG_RUN_NOPCALL, 0, 0);
	check(r == 0, "nopcall (%ld)", r);
	now = before;
	for (i = 0; i < WAIT_STEPS && now.runs == before.runs; i++) {
		usleep(WAIT_STEP_US);
		stats(fd, &now);
	}
	check(now.sched_recv > before.sched_recv && now.runs > before.runs && now.run_errors == 0,
	      "Trusty asked for the CPU: schedule receiver callbacks %llu -> %llu, "
	      "FFA_RUN by the module %llu -> %llu, failed %llu",
	      (unsigned long long)before.sched_recv, (unsigned long long)now.sched_recv,
	      (unsigned long long)before.runs, (unsigned long long)now.runs,
	      (unsigned long long)now.run_errors);
}

static void test_stdcall(int fd, int ncpu)
{
	struct msoc_trusty_test_run run;
	long r;
	int i, cpu;

	/* as Trusty's driver does first; without it Trusty takes the caller for an old one */
	r = call(fd, TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_API_VERSION, TRUSTY_API_VERSION_CURRENT);
	check(r == TRUSTY_API_VERSION_CURRENT, "API version %ld", r);

	r = call(fd, TRUSTY_FFA_MSG_QUEUE_STDCALL, SMC_SC_LOCKED_NOP, 0);
	check(r == 0, "standard call queued (%ld)", r);
	if (r != 0)
		return;
	r = SM_ERR_CPU_IDLE;
	for (i = 0; i < WAIT_STEPS; i++) {
		r = call(fd, TRUSTY_FFA_MSG_GET_STDCALL_RET, 0, 0);
		if (r != SM_ERR_CPU_IDLE)
			break;
		usleep(WAIT_STEP_US);
	}
	check(r == 0, "standard call done by a Trusty thread, result %ld after %d queries", r, i + 1);
	if (r != SM_ERR_CPU_IDLE)
		return;

	/* not done: Trusty did not get the CPU by itself. Finish the call so that it is not left queued. */
	for (cpu = 0; cpu < ncpu; cpu++)
		if (pin(cpu) == 0)
			ioctl(fd, MSOC_TRUSTY_TEST_IOC_RUN, &run);
	unpin(ncpu);
	r = call(fd, TRUSTY_FFA_MSG_GET_STDCALL_RET, 0, 0);
	printf("      after FFA_RUN on every CPU from this program: result %ld\n", r);
}

int main(void)
{
	int ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
	int fd = open("/dev/msoc_trusty_test", O_RDWR);

	if (fd < 0) {
		printf("open /dev/msoc_trusty_test: %s\n", strerror(errno));
		printf("RESULT FAIL\n");
		return 1;
	}
	test_requests(fd);
	test_cpus(fd, ncpu);
	test_sched_recv(fd);
	test_stdcall(fd, ncpu);
	close(fd);
	printf("RESULT %s\n", failed ? "FAIL" : "PASS");
	return failed;
}
