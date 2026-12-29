#ifndef DIAGNOSTIC_H
#define DIAGNOSTIC_H

#include "compiler_types.h"

typedef struct DiagnosticContext {
    uint32_t_c89 error_count;
    uint32_t_c89 warning_count;
} DiagnosticContext;

void diagnostic_initialize(DiagnosticContext *context);
void diagnostic_report_error(DiagnosticContext *context,
                             SourceLocation location,
                             const char *message);
void diagnostic_report_error_with_detail(DiagnosticContext *context,
                                         SourceLocation location,
                                         const char *message,
                                         const char *detail);
void diagnostic_report_error_with_slice(DiagnosticContext *context,
                                        SourceLocation location,
                                        const char *message,
                                        StringSlice slice);
void diagnostic_report_warning(DiagnosticContext *context,
                               SourceLocation location,
                               const char *message);

#endif /* DIAGNOSTIC_H */
