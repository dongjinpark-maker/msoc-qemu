// SPDX-License-Identifier: GPL-2.0
/*
 * Test program of the msoc_test module: asks the module for the two SoC registers and for a
 * round trip, checks the answers, and says PASS or FAIL (exit status 0 or 1).
 *
 * Built as a static arm64 program, so the same file runs on Android and on any arm64 Linux.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "msoc_test.h"

int main(void)
{
	struct msoc_test_info info;
	__u32 value = 41;
	int fd, fail = 0;

	fd = open("/dev/msoc_test", O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		printf("FAIL  open /dev/msoc_test: %s (is msoc_test.ko loaded?)\n", strerror(errno));
		return 1;
	}
	if (ioctl(fd, MSOC_TEST_IOC_INFO, &info) != 0) {
		printf("FAIL  MSOC_TEST_IOC_INFO: %s\n", strerror(errno));
		fail = 1;
	} else {
		printf("%s  pro_id 0x%08x (expected 0x%08x), rst_stat 0x%08x\n",
		       info.pro_id == MSOC_PRO_ID_EXPECTED ? "PASS" : "FAIL", info.pro_id,
		       MSOC_PRO_ID_EXPECTED, info.rst_stat);
		fail |= info.pro_id != MSOC_PRO_ID_EXPECTED;
	}
	if (ioctl(fd, MSOC_TEST_IOC_PING, &value) != 0) {
		printf("FAIL  MSOC_TEST_IOC_PING: %s\n", strerror(errno));
		fail = 1;
	} else {
		printf("%s  ping 41 -> %u\n", value == 42 ? "PASS" : "FAIL", value);
		fail |= value != 42;
	}
	close(fd);
	printf("RESULT %s\n", fail ? "FAIL" : "PASS");
	return fail;
}
