/* Host simulation only: B-k and B-u start (psp_sim.c constructor), then wait. tests/wire/test_sim.py
 * sends CTL commands to it (DOC-10 section 10). The simulated restart ends the process. */
#include <unistd.h>

int main(void) {
	sleep(20);
	return 0;  /* No CTL came. */
}
