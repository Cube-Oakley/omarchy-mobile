/* Print the ARM generic counter (the SoC-wide Qtimer) as microseconds. */
#include <stdio.h>
#include <stdint.h>
int main(void)
{
	uint64_t cnt, frq;
	asm volatile("isb; mrs %0, cntvct_el0" : "=r"(cnt));
	asm volatile("mrs %0, cntfrq_el0" : "=r"(frq));
	printf("%llu %llu\n", (unsigned long long)(cnt * 1000000 / frq), (unsigned long long)frq);
	return 0;
}
