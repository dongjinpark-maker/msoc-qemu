// SPDX-License-Identifier: GPL-2.0
/*
 * Test program of the msoc_ffa_test module. Through /dev/msoc_ffa_test it has the module
 *   - send direct requests to the test partition,
 *   - share memory with it (one range, then two), let it read and write the memory and
 *     take the memory back,
 *   - exchange a notification in each direction,
 * and checks what came back. Prints one PASS/FAIL line per check and RESULT PASS|FAIL.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "msoc_ffa_test.h"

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

static void test_requests(int fd)
{
	struct msoc_ffa_test_msg a = { .value = 41 }, b = { .value = 0x1122334455667700ULL };

	if (ioctl(fd, MSOC_FFA_TEST_IOC_SEND, &a) != 0 || ioctl(fd, MSOC_FFA_TEST_IOC_SEND, &b) != 0) {
		check(0, "direct request: %s", strerror(errno));
		return;
	}
	check(a.reply == 42, "direct request to partition 0x%04x: 41 -> %llu", a.partition_id,
	      (unsigned long long)a.reply);
	check(b.reply == b.value + 1, "direct request: 0x%llx -> 0x%llx",
	      (unsigned long long)b.value, (unsigned long long)b.reply);
	check(b.count == a.count + 1, "request counter %llu -> %llu",
	      (unsigned long long)a.count, (unsigned long long)b.count);
}

static void test_mem(int fd, unsigned int pages)
{
	struct msoc_ffa_test_mem m = { .pages = pages };
	unsigned int ranges = pages > 1 ? 2 : 1;

	if (ioctl(fd, MSOC_FFA_TEST_IOC_MEM, &m) != 0) {
		check(0, "memory share, %u pages: %s", pages, strerror(errno));
		return;
	}
	check(m.share == 0, "share %u pages: handle 0x%llx (%d)", pages,
	      (unsigned long long)m.handle, m.share);
	check(m.retrieve == 0 && m.sp_pages == pages && m.ranges == ranges,
	      "partition retrieved %llu pages in %u ranges (%d)",
	      (unsigned long long)m.sp_pages, m.ranges, m.retrieve);
	check(m.access == 0 && m.sum_seen == m.sum_sent,
	      "partition read the kernel's data: byte sum %llu, sent %llu (%d)",
	      (unsigned long long)m.sum_seen, (unsigned long long)m.sum_sent, m.access);
	check(m.early_reclaim < 0, "reclaim while the partition holds the memory is refused (%d)",
	      m.early_reclaim);
	check(m.relinquish == 0, "partition relinquished the memory (%d)", m.relinquish);
	check(m.reclaim == 0, "reclaim (%d)", m.reclaim);
	check(m.fill_ok == 1, "kernel reads the partition's pattern in every byte");
}

static void test_notify(int fd)
{
	struct msoc_ffa_test_notify n = { 0 };

	if (ioctl(fd, MSOC_FFA_TEST_IOC_NOTIFY, &n) != 0) {
		check(0, "notifications: %s", strerror(errno));
		return;
	}
	check(n.bind == 0 && n.send == 0, "notification to the partition: bound (%d), sent (%d)",
	      n.bind, n.send);
	check(n.sp_bitmap == n.sent_bitmap, "partition received bitmap 0x%llx, sent 0x%llx",
	      (unsigned long long)n.sp_bitmap, (unsigned long long)n.sent_bitmap);
	check(n.sched_recv >= 1 && n.sp_runs >= 1,
	      "kernel ran the partition for it: schedule receiver callbacks %u, partition runs %u",
	      n.sched_recv, n.sp_runs);
	check(n.sp_npi >= 1, "partition took the notification pending interrupt (%u)", n.sp_npi);
	check(n.request == 0 && n.sp_set == 0,
	      "notification from the partition: registered (%d), set by the partition (%d)",
	      n.request, n.sp_set);
	check(n.received == 0, "kernel callback ran with the partition's notification (%d)",
	      n.received);
}

int main(void)
{
	int fd = open("/dev/msoc_ffa_test", O_RDWR | O_CLOEXEC);

	if (fd < 0) {
		printf("FAIL  open /dev/msoc_ffa_test: %s (no test partition on the arm_ffa bus?)\n",
		       strerror(errno));
		printf("RESULT FAIL\n");
		return 1;
	}
	test_requests(fd);
	test_mem(fd, 1);
	test_mem(fd, 5);
	test_notify(fd);
	close(fd);
	printf("RESULT %s\n", failed ? "FAIL" : "PASS");
	return failed;
}
