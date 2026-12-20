#ifndef PSXRECOMP_DIAGNOSTIC_HISTORY_H
#define PSXRECOMP_DIAGNOSTIC_HISTORY_H

/* Keep the freeze watchdog and its guest cycle profile independent of the debug server. */
#if defined(PSX_NO_DEBUG_TOOLS) && !defined(PSX_COSIM)
#define PSX_DETAILED_HISTORY 0
#else
#define PSX_DETAILED_HISTORY 1
#endif

#endif
