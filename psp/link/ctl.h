/* CTL restart commands in B-k (DOC-10 section 10). */
#ifndef PNOU_CTL_H
#define PNOU_CTL_H

#include <psptypes.h>

#include "pnou_proto.h"

/* WIRE-90: 1 = in the build. PNOU_ENABLE_CTL is the default of the three. */
#ifndef PNOU_ENABLE_CTL
#define PNOU_ENABLE_CTL 1
#endif
#ifndef PNOU_ENABLE_CTL_EXIT_VSH
#define PNOU_ENABLE_CTL_EXIT_VSH PNOU_ENABLE_CTL
#endif
#ifndef PNOU_ENABLE_CTL_LOADEXEC
#define PNOU_ENABLE_CTL_LOADEXEC PNOU_ENABLE_CTL
#endif
#ifndef PNOU_ENABLE_CTL_COLD_RESET
#define PNOU_ENABLE_CTL_COLD_RESET PNOU_ENABLE_CTL
#endif

/* The PNOU_HELLO_F_CTL_* bits of the ops in this build (WIRE-91). */
u16 pnou_ctl_hello_flags(void);
/* 0 if the op can be done, else a PSP errno (EOPNOTSUPP or EINVAL). */
int pnou_ctl_check(const pnou_ctl_req *q);
/* Does the op. Returns only if it failed. */
int pnou_ctl_do(const pnou_ctl_req *q);

#endif
