/*
 * ESCA firmware: start. After the tables are set up the core sleeps; a request from the AP
 * wakes it with the mailbox interrupt, which acknowledges the request, and the work is done
 * in the PendSV handler below every interrupt (ipc.c).
 */
#include "esca_fw.h"
#include "layout_check.h"

#define SCB_SHPR3		REG32(0xE000ED20)

void main(void)
{
	plat_init();
	framework_init();
	ipc_init();

	SCB_SHPR3 |= 0xffU << 16;		/* PendSV: lowest priority */
	NVIC_ISER0 = BIT(MBOX_NVIC_IRQ);

	for (;;)
		__asm__ volatile("wfi");
}
