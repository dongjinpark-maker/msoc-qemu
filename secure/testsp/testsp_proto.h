/* SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause */
/*
 * msoc test partition: what it understands in a direct request.
 *
 * Shared by the partition (secure/testsp) and its client in the normal world
 * (modules/msoc_ffa_test). Plain macros only, no includes.
 *
 * A request carries a command in the first data word and arguments in the next ones; the
 * response carries a status in the first data word and results in the next ones. The data
 * words are x3..x7 of FFA_MSG_SEND_DIRECT_REQ/RESP (data0..data4 of the Linux FF-A driver).
 */
#ifndef TESTSP_PROTO_H
#define TESTSP_PROTO_H

/* b9eedc68-1cd4-4df4-8ba1-7daf7303ef56: the partition's UUID (testsp.dts) */

/* data1 = value. Response: data1 = value + 1, data2 = requests answered so far. */
#define TESTSP_CMD_ECHO			1
/*
 * data1 = handle of a memory region shared with the partition (FFA_MEM_SHARE).
 * The partition retrieves and maps it. One region at a time.
 * Response: data1 = pages, data2 = address ranges, data3 = address of the first range.
 */
#define TESTSP_CMD_MEM_RETRIEVE		2
/*
 * data1 = seed. The partition adds up every byte of the retrieved region, then writes
 * TESTSP_FILL_BYTE(seed, n) into byte n, counting through the ranges in their order.
 * Response: data1 = sum of the bytes as found, data2 = bytes.
 */
#define TESTSP_CMD_MEM_SUM_FILL		3
/* The partition unmaps the region and gives it back (FFA_MEM_RELINQUISH). */
#define TESTSP_CMD_MEM_RELINQUISH	4
/* data1 = bitmap. The partition lets the requester send it these notifications. */
#define TESTSP_CMD_NOTIF_BIND		5
/*
 * What reached the partition since this command was last sent.
 * Response: data1 = bitmap of notifications from the normal world,
 *           data2 = times it was run to pick up notifications (FFA_RUN),
 *           data3 = notification pending interrupts it took.
 */
#define TESTSP_CMD_NOTIF_STATE		6
/* data1 = bitmap. The partition sends these notifications to the requester. */
#define TESTSP_CMD_NOTIF_SET		7

#define TESTSP_FILL_BYTE(seed, n)	((unsigned char)((seed) + 3 * (n)))

/*
 * Status: 0, a negative FF-A error code as the partition manager returned it
 * (-1 NOT_SUPPORTED, -2 INVALID_PARAMETERS, -3 NO_MEMORY, -4 BUSY, -6 DENIED, ...),
 * or one of the partition's own:
 */
#define TESTSP_ERR_COMMAND		(-100)	/* unknown command */
#define TESTSP_ERR_STATE		(-101)	/* nothing retrieved, or a region is still held */
#define TESTSP_ERR_LAYOUT		(-102)	/* a region the partition cannot map */

/* notification numbers the test uses (any of 0..63 would do) */
#define TESTSP_NOTIF_TO_PARTITION	3
#define TESTSP_NOTIF_FROM_PARTITION	5

#endif /* TESTSP_PROTO_H */
