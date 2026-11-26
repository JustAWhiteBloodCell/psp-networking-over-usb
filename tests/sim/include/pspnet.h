/* Host simulation: the sceNet calls the test modules use. */
#pragma once
#include "psp_sim.h"
int sceNetInit(int poolsize, int calloutprio, int calloutstack, int netintrprio, int netintrstack);
int sceNetTerm(void);
void sceNetEtherNtostr(unsigned char *mac, char *name);
void sceNetEtherStrton(char *name, unsigned char *mac);
