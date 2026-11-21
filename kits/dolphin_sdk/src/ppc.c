/* The SDK library ppc, under its own names (decisions.md D53). The host orders its own memory accesses for the
   code it runs, so the processor's synchronization has nothing to do. */
#include "internal.h"

/* void PPCSync(void) */
void PPCSync(void);

void PPCSync(void) {}
