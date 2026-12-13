/*
 * Host driver for the boot chain's crypto code (scripts/fw_crypto_test.py). Reads requests
 * from stdin, one per line, and answers on stdout:
 *   sha <offset> <hex data>               -> hex SHA-384 of the data, placed at buffer + offset
 *   verify <hex key> <hex sig> <hex data> -> 1 or 0
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <msoc_crypto.h>

static size_t unhex(const char *s, unsigned char *out, size_t max)
{
	size_t n = 0;

	if (strcmp(s, "-") == 0) {
		return 0;
	}
	while (s[0] != 0 && s[1] != 0 && n < max) {
		unsigned int v;

		sscanf(s, "%2x", &v);
		out[n++] = (unsigned char)v;
		s += 2;
	}
	return n;
}

int main(void)
{
	static char line[1 << 22];
	static unsigned char a[1 << 20], b[1 << 12], c[1 << 12];
	static unsigned char buf[(1 << 20) + 64] __attribute__((aligned(64)));

	while (fgets(line, sizeof(line), stdin) != NULL) {
		char *cmd = strtok(line, " \n");

		if (cmd == NULL) {
			continue;
		}
		if (strcmp(cmd, "sha") == 0) {
			unsigned int off = (unsigned int)atoi(strtok(NULL, " \n"));
			size_t n = unhex(strtok(NULL, " \n"), a, sizeof(a));
			unsigned char out[MSOC_SHA384_LEN];

			memcpy(buf + off, a, n);
			msoc_sha384(buf + off, n, out);
			for (unsigned int i = 0; i < MSOC_SHA384_LEN; i++) {
				printf("%02x", out[i]);
			}
			printf("\n");
		} else if (strcmp(cmd, "verify") == 0) {
			size_t kn = unhex(strtok(NULL, " \n"), b, sizeof(b));
			size_t sn = unhex(strtok(NULL, " \n"), c, sizeof(c));
			size_t n = unhex(strtok(NULL, " \n"), a, sizeof(a));

			printf("%d\n", msoc_crypto_verify(b, kn, c, sn, a, n) ? 1 : 0);
		}
		fflush(stdout);
	}
	return 0;
}
