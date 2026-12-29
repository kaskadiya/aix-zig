#include "diagnostic.h"

#include <stdio.h>

void diagnostic_initialize(DiagnosticContext *context) {
    context->error_count = 0;
    context->warning_count = 0;
}

static void print_location_prefix(SourceLocation location) {
    const char *path;

    path = (location.file_path != NULL) ? location.file_path : "<input>";
    fprintf(stderr, "%s:%lu:%lu: ",
            path,
            (unsigned long)location.line_number,
            (unsigned long)location.column_number);
}

void diagnostic_report_error(DiagnosticContext *context,
                             SourceLocation location,
                             const char *message) {
    print_location_prefix(location);
    fprintf(stderr, "error: %s\n", message);
    context->error_count += 1U;
}

void diagnostic_report_error_with_detail(DiagnosticContext *context,
                                         SourceLocation location,
                                         const char *message,
                                         const char *detail) {
    print_location_prefix(location);
    fprintf(stderr, "error: %s: %s\n", message, detail);
    context->error_count += 1U;
}

void diagnostic_report_error_with_slice(DiagnosticContext *context,
                                        SourceLocation location,
                                        const char *message,
                                        StringSlice slice) {
    print_location_prefix(location);
    fprintf(stderr, "error: %s: %.*s\n",
            message,
            (int)slice.length,
            slice.data != NULL ? slice.data : "");
    context->error_count += 1U;
}

void diagnostic_report_warning(DiagnosticContext *context,
                               SourceLocation location,
                               const char *message) {
    print_location_prefix(location);
    fprintf(stderr, "warning: %s\n", message);
    context->warning_count += 1U;
}
