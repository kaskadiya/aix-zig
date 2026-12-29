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

static void print_source_caret(SourceLocation location) {
    FILE *fp;
    char line_buf[512];
    uint32_t_c89 cur_line = 0U;
    size_t len;
    uint32_t_c89 col;
    uint32_t_c89 i;

    if (location.file_path == NULL || location.line_number == 0U) {
        return;
    }
    fp = fopen(location.file_path, "rb");
    if (fp == NULL) {
        return;
    }
    while (fgets(line_buf, (int)sizeof(line_buf), fp) != NULL) {
        cur_line += 1U;
        if (cur_line == location.line_number) {
            len = 0U;
            while (line_buf[len] != '\0') {
                len += 1U;
            }
            while (len > 0U && (line_buf[len - 1U] == '\n' || line_buf[len - 1U] == '\r')) {
                line_buf[len - 1U] = '\0';
                len -= 1U;
            }
            fprintf(stderr, "    %s\n    ", line_buf);
            col = (location.column_number > 0U) ? (location.column_number - 1U) : 0U;
            for (i = 0U; i < col && i < (uint32_t_c89)len; i += 1U) {
                fputc((line_buf[i] == '\t') ? '\t' : ' ', stderr);
            }
            fprintf(stderr, "^\n");
            break;
        }
    }
    fclose(fp);
}

void diagnostic_report_error(DiagnosticContext *context,
                             SourceLocation location,
                             const char *message) {
    print_location_prefix(location);
    fprintf(stderr, "error: %s\n", message);
    print_source_caret(location);
    context->error_count += 1U;
}

void diagnostic_report_error_with_detail(DiagnosticContext *context,
                                         SourceLocation location,
                                         const char *message,
                                         const char *detail) {
    print_location_prefix(location);
    fprintf(stderr, "error: %s: %s\n", message, detail);
    print_source_caret(location);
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
    print_source_caret(location);
    context->error_count += 1U;
}

void diagnostic_report_warning(DiagnosticContext *context,
                               SourceLocation location,
                               const char *message) {
    print_location_prefix(location);
    fprintf(stderr, "warning: %s\n", message);
    print_source_caret(location);
    context->warning_count += 1U;
}
