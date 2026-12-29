#ifndef POWERPC_OPTIMIZER_H
#define POWERPC_OPTIMIZER_H

#include "compiler_types.h"

typedef struct PeepholeStats {
    uint32_t_c89 lines_before;
    uint32_t_c89 lines_after;
    uint32_t_c89 passes_run;
} PeepholeStats;

/*
 * Optimize an AIX 4.3 PowerPC 604 assembly file in place.
 * Returns BOOL_TRUE on success, BOOL_FALSE on I/O or allocation failure.
 */
bool_c89 powerpc_optimizer_optimize_file(const char *asm_path,
                                         PeepholeStats *out_stats);

#endif /* POWERPC_OPTIMIZER_H */
