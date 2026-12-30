#include "powerpc_optimizer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct AsmLine {
    char text[160];
    bool_c89 deleted;
} AsmLine;

static bool_c89 parse_addi_r3_fp(const char *s, long *out_off) {
    char trailing = '\0';
    return (sscanf(s, "    addi 3, 31, %ld%c", out_off, &trailing) == 1) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 parse_fp_mem_op(const char *s, const char *prefix, long *out_off) {
    size_t plen = strlen(prefix);
    char tail[16];
    if (strncmp(s, prefix, plen) != 0) {
        return BOOL_FALSE;
    }
    if (sscanf(s + plen, "%ld%15s", out_off, tail) != 2) {
        return BOOL_FALSE;
    }
    return (strcmp(tail, "(31)") == 0) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 parse_lwz_r5_fp(const char *s, long *out_off) {
    return parse_fp_mem_op(s, "    lwz 5, ", out_off);
}

static bool_c89 parse_stw_r3_fp(const char *s, long *out_off) {
    return parse_fp_mem_op(s, "    stw 3, ", out_off);
}

static bool_c89 parse_lwz_r3_fp(const char *s, long *out_off) {
    return parse_fp_mem_op(s, "    lwz 3, ", out_off);
}

static bool_c89 parse_lwz_r4_fp(const char *s, long *out_off) {
    return parse_fp_mem_op(s, "    lwz 4, ", out_off);
}

static bool_c89 parse_lbz_r3_fp(const char *s, long *out_off) {
    return parse_fp_mem_op(s, "    lbz 3, ", out_off);
}

static bool_c89 parse_lhz_r3_fp(const char *s, long *out_off) {
    return parse_fp_mem_op(s, "    lhz 3, ", out_off);
}

static bool_c89 parse_li_reg(const char *s, int *out_reg, long *out_imm) {
    char trailing = '\0';
    return (strncmp(s, "    li ", 7U) == 0 &&
            sscanf(s + 7, "%d, %ld%c", out_reg, out_imm, &trailing) == 2) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 parse_mr(const char *s, int *out_dst, int *out_src) {
    char trailing = '\0';
    return (strncmp(s, "    mr ", 7U) == 0 &&
            sscanf(s + 7, "%d, %d%c", out_dst, out_src, &trailing) == 2) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 parse_fmr(const char *s, int *out_dst, int *out_src) {
    char trailing = '\0';
    return (strncmp(s, "    fmr ", 8U) == 0 &&
            sscanf(s + 8, "%d, %d%c", out_dst, out_src, &trailing) == 2) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 parse_label_def(const char *s, unsigned long *out_lbl) {
    char tail[8];
    if (strncmp(s, "L_", 2U) != 0) {
        return BOOL_FALSE;
    }
    if (sscanf(s + 2, "%lu%7s", out_lbl, tail) != 2) {
        return BOOL_FALSE;
    }
    return (strcmp(tail, ":") == 0) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 parse_branch_uncond(const char *s, unsigned long *out_lbl) {
    char trailing = '\0';
    return (sscanf(s, "    b L_%lu%c", out_lbl, &trailing) == 1) ? BOOL_TRUE : BOOL_FALSE;
}

static bool_c89 parse_cond_branch(const char *s, char *out_op, unsigned long *out_lbl) {
    char trailing = '\0';
    if (sscanf(s, "    %7s L_%lu%c", out_op, out_lbl, &trailing) != 2) {
        return BOOL_FALSE;
    }
    if (strcmp(out_op, "beq") == 0 || strcmp(out_op, "bne") == 0 ||
        strcmp(out_op, "blt") == 0 || strcmp(out_op, "ble") == 0 ||
        strcmp(out_op, "bgt") == 0 || strcmp(out_op, "bge") == 0) {
        return BOOL_TRUE;
    }
    return BOOL_FALSE;
}

static const char *invert_cond_branch(const char *op) {
    if (strcmp(op, "beq") == 0) return "bne";
    if (strcmp(op, "bne") == 0) return "beq";
    if (strcmp(op, "blt") == 0) return "bge";
    if (strcmp(op, "bge") == 0) return "blt";
    if (strcmp(op, "ble") == 0) return "bgt";
    if (strcmp(op, "bgt") == 0) return "ble";
    return NULL;
}

static bool_c89 is_cmp_cr0_instruction(const char *s) {
    return (strncmp(s, "    cmpw 0, ", 12U) == 0 ||
            strncmp(s, "    cmpwi 0, ", 13U) == 0 ||
            strncmp(s, "    cmplw 0, ", 13U) == 0 ||
            strncmp(s, "    cmplwi 0, ", 14U) == 0) ? BOOL_TRUE : BOOL_FALSE;
}

static int power_of_two_shift(long val) {
    int k;
    if (val <= 1L) {
        return -1;
    }
    if ((val & (val - 1L)) != 0L) {
        return -1;
    }
    for (k = 1; k <= 30; k += 1) {
        if ((1L << k) == val) {
            return k;
        }
    }
    return -1;
}

static size_t next_live(const AsmLine *lines, size_t count, size_t idx) {
    while (idx < count && lines[idx].deleted) {
        idx += 1U;
    }
    return idx;
}

static uint32_t_c89 count_label_references(const AsmLine *lines, size_t count, unsigned long lbl_id) {
    char needle[32];
    size_t nlen;
    size_t i;
    uint32_t_c89 refs = 0U;

    sprintf(needle, " L_%lu", lbl_id);
    nlen = strlen(needle);
    for (i = 0U; i < count; i += 1U) {
        const char *hit;
        if (lines[i].deleted) {
            continue;
        }
        hit = strstr(lines[i].text, needle);
        if (hit != NULL && hit[nlen] == '\0') {
            refs += 1U;
        }
    }
    return refs;
}

static bool_c89 run_peephole_pass(AsmLine *lines, size_t count) {
    bool_c89 changed = BOOL_FALSE;
    bool_c89 in_text = BOOL_FALSE;
    long temp_base = 1000000L;
    size_t i;

    for (i = 0U; i < count; i += 1U) {
        size_t i1, i2, i3, i4, i5, i6;
        long off1, off2, off3, off4, imm;
        int r1, r2;
        unsigned long lbl1, lbl2;
        char br_op1[8], br_op2[8];

        if (lines[i].deleted) {
            continue;
        }

        if (strncmp(lines[i].text, "    .csect ", 11U) == 0) {
            in_text = (strstr(lines[i].text, ".text[PR]") != NULL) ? BOOL_TRUE : BOOL_FALSE;
            temp_base = 1000000L;
            continue;
        }
        if (sscanf(lines[i].text, "# temp_base=%ld", &off1) == 1) {
            temp_base = off1;
            continue;
        }
        if (!in_text) {
            continue;
        }

        /* Trivial self-move: mr R, R or fmr F, F */
        if ((parse_mr(lines[i].text, &r1, &r2) || parse_fmr(lines[i].text, &r1, &r2)) && r1 == r2) {
            lines[i].deleted = BOOL_TRUE;
            changed = BOOL_TRUE;
            continue;
        }

        i1 = next_live(lines, count, i + 1U);
        if (i1 >= count) {
            continue;
        }

        /* Unconditional branch to immediately following label */
        if (parse_branch_uncond(lines[i].text, &lbl1) &&
            parse_label_def(lines[i1].text, &lbl2) &&
            lbl1 == lbl2) {
            lines[i].deleted = BOOL_TRUE;
            changed = BOOL_TRUE;
            continue;
        }

        /* Dead-code elimination: unreachable instruction after unconditional branch or blr */
        if ((parse_branch_uncond(lines[i].text, &lbl1) ||
             strcmp(lines[i].text, "    blr") == 0) &&
            strncmp(lines[i1].text, "    ", 4U) == 0 &&
            strncmp(lines[i1].text, "    .", 5U) != 0) {
            lines[i1].deleted = BOOL_TRUE;
            changed = BOOL_TRUE;
            continue;
        }

        /* Fold mr 4, rX; <op> 3, 3, 4 (or cmpw/cmplw/subf) -> direct rX operand */
        {
            int dst1, src1;
            if (parse_mr(lines[i].text, &dst1, &src1) && dst1 == 4 && src1 >= 14) {
                if (strcmp(lines[i1].text, "    cmpw 0, 3, 4") == 0) {
                    sprintf(lines[i1].text, "    cmpw 0, 3, %d", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    cmplw 0, 3, 4") == 0) {
                    sprintf(lines[i1].text, "    cmplw 0, 3, %d", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    add 3, 3, 4") == 0) {
                    sprintf(lines[i1].text, "    add 3, 3, %d", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    subf 3, 4, 3") == 0) {
                    sprintf(lines[i1].text, "    subf 3, %d, 3", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    mullw 3, 3, 4") == 0) {
                    sprintf(lines[i1].text, "    mullw 3, 3, %d", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    and 3, 3, 4") == 0) {
                    sprintf(lines[i1].text, "    and 3, 3, %d", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    or 3, 3, 4") == 0) {
                    sprintf(lines[i1].text, "    or 3, 3, %d", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    xor 3, 3, 4") == 0) {
                    sprintf(lines[i1].text, "    xor 3, 3, %d", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
            /* Fold mr 3, rX; stw/stb/sth 3, 0(5) -> stw/stb/sth rX, 0(5) */
            if (parse_mr(lines[i].text, &dst1, &src1) && dst1 == 3 && src1 >= 14) {
                if (strcmp(lines[i1].text, "    stw 3, 0(5)") == 0) {
                    sprintf(lines[i1].text, "    stw %d, 0(5)", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    stb 3, 0(5)") == 0) {
                    sprintf(lines[i1].text, "    stb %d, 0(5)", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (strcmp(lines[i1].text, "    sth 3, 0(5)") == 0) {
                    sprintf(lines[i1].text, "    sth %d, 0(5)", src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        /* Fold mr 3, rX; <op> rD, rD, 3 -> <op> rD, rD, rX (and subf rD, 3, rD) */
        {
            int dst1, src1;
            if (parse_mr(lines[i].text, &dst1, &src1) && dst1 == 3 && src1 >= 14) {
                char opname[16];
                int rd, ra, rb;
                char trailing = '\0';
                if (sscanf(lines[i1].text, "    %15s %d, %d, %d%c", opname, &rd, &ra, &rb, &trailing) == 4 &&
                    rd >= 14 && rd == ra && rb == 3 &&
                    (strcmp(opname, "add") == 0 || strcmp(opname, "mullw") == 0 ||
                     strcmp(opname, "and") == 0 || strcmp(opname, "or") == 0 ||
                     strcmp(opname, "xor") == 0 || strcmp(opname, "slw") == 0 ||
                     strcmp(opname, "srw") == 0 || strcmp(opname, "sraw") == 0)) {
                    sprintf(lines[i1].text, "    %s %d, %d, %d", opname, rd, ra, src1);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (sscanf(lines[i1].text, "    subf %d, %d, %d%c", &rd, &ra, &rb, &trailing) == 3 &&
                    rd >= 14 && ra == 3 && rb == rd) {
                    sprintf(lines[i1].text, "    subf %d, %d, %d", rd, src1, rd);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        /* Indexed load folding: add 3, rA, rB; lwz/lbz/lhz/lha/lfs/lfd d, 0(3) -> lwzx/... d, rA, rB */
        {
            int ra, rb;
            char trailing = '\0';
            if (sscanf(lines[i].text, "    add 3, %d, %d%c", &ra, &rb, &trailing) == 2 && ra != 0) {
                const char *xop = NULL;
                int dst = 3;
                if (strcmp(lines[i1].text, "    lwz 3, 0(3)") == 0) { xop = "lwzx"; dst = 3; }
                else if (strcmp(lines[i1].text, "    lbz 3, 0(3)") == 0) { xop = "lbzx"; dst = 3; }
                else if (strcmp(lines[i1].text, "    lhz 3, 0(3)") == 0) { xop = "lhzx"; dst = 3; }
                else if (strcmp(lines[i1].text, "    lha 3, 0(3)") == 0) { xop = "lhax"; dst = 3; }
                else if (strcmp(lines[i1].text, "    lfs 1, 0(3)") == 0) { xop = "lfsx"; dst = 1; }
                else if (strcmp(lines[i1].text, "    lfd 1, 0(3)") == 0) { xop = "lfdx"; dst = 1; }
                if (xop != NULL) {
                    sprintf(lines[i].text, "    %s %d, %d, %d", xop, dst, ra, rb);
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        /* Destination-register folding (GPR): <op> 3, <rest>; mr rD, 3 (rD >= 14) -> <op> rD, <rest> */
        {
            int dst_r, src_r;
            if (strchr(lines[i].text, '\n') == NULL &&
                parse_mr(lines[i1].text, &dst_r, &src_r) && dst_r >= 14 && src_r == 3 &&
                strncmp(lines[i].text, "    ", 4U) == 0) {
                char opname[16];
                const char *p = lines[i].text + 4;
                size_t olen = 0U;
                while (p[olen] != '\0' && p[olen] != ' ' && olen + 1U < sizeof(opname)) {
                    opname[olen] = p[olen];
                    olen += 1U;
                }
                opname[olen] = '\0';
                if (p[olen] == ' ' && p[olen + 1U] == '3' && p[olen + 2U] == ',' &&
                    (strcmp(opname, "lwz") == 0 || strcmp(opname, "lbz") == 0 ||
                     strcmp(opname, "lhz") == 0 || strcmp(opname, "lha") == 0 ||
                     strcmp(opname, "lwzx") == 0 || strcmp(opname, "lbzx") == 0 ||
                     strcmp(opname, "lhzx") == 0 || strcmp(opname, "lhax") == 0 ||
                     strcmp(opname, "add") == 0 || strcmp(opname, "addi") == 0 ||
                     strcmp(opname, "subf") == 0 || strcmp(opname, "mullw") == 0 ||
                     strcmp(opname, "mulli") == 0 || strcmp(opname, "and") == 0 ||
                     strcmp(opname, "andi.") == 0 || strcmp(opname, "or") == 0 ||
                     strcmp(opname, "ori") == 0 || strcmp(opname, "xor") == 0 ||
                     strcmp(opname, "xori") == 0 || strcmp(opname, "rlwinm") == 0 ||
                     strcmp(opname, "slw") == 0 || strcmp(opname, "srw") == 0 ||
                     strcmp(opname, "sraw") == 0 || strcmp(opname, "srawi") == 0 ||
                     strcmp(opname, "mr") == 0 || strcmp(opname, "li") == 0 ||
                     strcmp(opname, "extsb") == 0 || strcmp(opname, "neg") == 0)) {
                    char rest[128];
                    strncpy(rest, p + olen + 2U, sizeof(rest) - 1U);
                    rest[sizeof(rest) - 1U] = '\0';
                    sprintf(lines[i].text, "    %s %d%s", opname, dst_r, rest);
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        /* Destination-register folding (FPR): <fop> 1, <rest>; fmr fD, 1 (fD >= 14) -> <fop> fD, <rest> */
        {
            int dst_f, src_f;
            if (strchr(lines[i].text, '\n') == NULL &&
                parse_fmr(lines[i1].text, &dst_f, &src_f) && dst_f >= 14 && src_f == 1 &&
                strncmp(lines[i].text, "    ", 4U) == 0) {
                char opname[16];
                const char *p = lines[i].text + 4;
                size_t olen = 0U;
                while (p[olen] != '\0' && p[olen] != ' ' && olen + 1U < sizeof(opname)) {
                    opname[olen] = p[olen];
                    olen += 1U;
                }
                opname[olen] = '\0';
                if (p[olen] == ' ' && p[olen + 1U] == '1' && p[olen + 2U] == ',' &&
                    (strcmp(opname, "fadd") == 0 || strcmp(opname, "fadds") == 0 ||
                     strcmp(opname, "fsub") == 0 || strcmp(opname, "fsubs") == 0 ||
                     strcmp(opname, "fmul") == 0 || strcmp(opname, "fmuls") == 0 ||
                     strcmp(opname, "fdiv") == 0 || strcmp(opname, "fdivs") == 0 ||
                     strcmp(opname, "fmadd") == 0 || strcmp(opname, "fmadds") == 0 ||
                     strcmp(opname, "fmsub") == 0 || strcmp(opname, "fmsubs") == 0 ||
                     strcmp(opname, "fsel") == 0 || strcmp(opname, "fabs") == 0 ||
                     strcmp(opname, "fneg") == 0 || strcmp(opname, "fmr") == 0 ||
                     strcmp(opname, "lfd") == 0 || strcmp(opname, "lfs") == 0 ||
                     strcmp(opname, "lfdx") == 0 || strcmp(opname, "lfsx") == 0)) {
                    char rest[128];
                    strncpy(rest, p + olen + 2U, sizeof(rest) - 1U);
                    rest[sizeof(rest) - 1U] = '\0';
                    sprintf(lines[i].text, "    %s %d%s", opname, dst_f, rest);
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        /* Fold fmr 1, fX; fadd/fsub/fmul/fdiv fD, fD, 1 -> fadd/fsub/fmul/fdiv fD, fD, fX */
        {
            int fdst, fsrc;
            if (parse_fmr(lines[i].text, &fdst, &fsrc) && fdst == 1 && fsrc >= 14) {
                char opname[16];
                int fd, fa, fb;
                char trailing = '\0';
                if (sscanf(lines[i1].text, "    %15s %d, %d, %d%c", opname, &fd, &fa, &fb, &trailing) == 4 &&
                    fd >= 14 && fd == fa && fb == 1 &&
                    (strcmp(opname, "fadd") == 0 || strcmp(opname, "fadds") == 0 ||
                     strcmp(opname, "fsub") == 0 || strcmp(opname, "fsubs") == 0 ||
                     strcmp(opname, "fmul") == 0 || strcmp(opname, "fmuls") == 0 ||
                     strcmp(opname, "fdiv") == 0 || strcmp(opname, "fdivs") == 0)) {
                    sprintf(lines[i1].text, "    %s %d, %d, %d", opname, fd, fa, fsrc);
                    lines[i].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        /* Fold lfd/lfs 1, 0(11); fmr fD, 1 -> lfd/lfs fD, 0(11) */
        {
            int fdst, fsrc;
            if ((strcmp(lines[i].text, "    lfd 1, 0(11)") == 0 ||
                 strcmp(lines[i].text, "    lfs 1, 0(11)") == 0) &&
                parse_fmr(lines[i1].text, &fdst, &fsrc) && fdst >= 14 && fsrc == 1) {
                sprintf(lines[i].text, "    %s %d, 0(11)",
                        (lines[i].text[6] == 'd') ? "lfd" : "lfs", fdst);
                lines[i1].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
        }

        /* Redundant round-trip copy: mr rX, 3; mr 3, rX -> mr rX, 3 (and fmr) */
        {
            int dst1, src1, dst2, src2;
            if ((parse_mr(lines[i].text, &dst1, &src1) &&
                 parse_mr(lines[i1].text, &dst2, &src2) &&
                 dst1 == src2 && src1 == dst2) ||
                (parse_fmr(lines[i].text, &dst1, &src1) &&
                 parse_fmr(lines[i1].text, &dst2, &src2) &&
                 dst1 == src2 && src1 == dst2)) {
                lines[i1].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
        }

        /* Store followed immediately by identical load of same register & slot:
         * keep the store (slot may be read again later) and drop the redundant load. */
        if (parse_stw_r3_fp(lines[i].text, &off1) &&
            parse_lwz_r3_fp(lines[i1].text, &off2) &&
            off1 == off2) {
            lines[i1].deleted = BOOL_TRUE;
            changed = BOOL_TRUE;
            continue;
        }

        /* Immediate strength reduction: li 4, IMM + ALU/CMP 3, 3, 4 */
        if (parse_li_reg(lines[i].text, &r1, &imm) && r1 == 4) {
            if (strcmp(lines[i1].text, "    add 3, 3, 4") == 0 &&
                imm >= -32768L && imm <= 32767L) {
                if (imm == 0L) {
                    lines[i].deleted = BOOL_TRUE;
                    lines[i1].deleted = BOOL_TRUE;
                } else {
                    sprintf(lines[i].text, "    addi 3, 3, %ld", imm);
                    lines[i1].deleted = BOOL_TRUE;
                }
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    subf 3, 4, 3") == 0 &&
                imm >= -32767L && imm <= 32768L) {
                if (imm == 0L) {
                    lines[i].deleted = BOOL_TRUE;
                    lines[i1].deleted = BOOL_TRUE;
                } else {
                    sprintf(lines[i].text, "    addi 3, 3, %ld", -imm);
                    lines[i1].deleted = BOOL_TRUE;
                }
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    cmpw 0, 3, 4") == 0 &&
                imm >= -32768L && imm <= 32767L) {
                sprintf(lines[i].text, "    cmpwi 0, 3, %ld", imm);
                lines[i1].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    cmplw 0, 3, 4") == 0 &&
                imm >= 0L && imm <= 65535L) {
                sprintf(lines[i].text, "    cmplwi 0, 3, %ld", imm);
                lines[i1].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    or 3, 3, 4") == 0 &&
                imm >= 0L && imm <= 65535L) {
                if (imm == 0L) {
                    lines[i].deleted = BOOL_TRUE;
                    lines[i1].deleted = BOOL_TRUE;
                } else {
                    sprintf(lines[i].text, "    ori 3, 3, %ld", imm);
                    lines[i1].deleted = BOOL_TRUE;
                }
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    xor 3, 3, 4") == 0 &&
                imm >= 0L && imm <= 65535L) {
                if (imm == 0L) {
                    lines[i].deleted = BOOL_TRUE;
                    lines[i1].deleted = BOOL_TRUE;
                } else {
                    sprintf(lines[i].text, "    xori 3, 3, %ld", imm);
                    lines[i1].deleted = BOOL_TRUE;
                }
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    and 3, 3, 4") == 0 &&
                imm >= 0L && imm <= 65535L) {
                sprintf(lines[i].text, "    andi. 3, 3, %ld", imm);
                lines[i1].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    mullw 3, 3, 4") == 0) {
                int sh = power_of_two_shift(imm);
                if (imm == 1L) {
                    lines[i].deleted = BOOL_TRUE;
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (sh > 0) {
                    sprintf(lines[i].text, "    rlwinm 3, 3, %d, 0, %d", sh, 31 - sh);
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (imm >= -32768L && imm <= 32767L) {
                    sprintf(lines[i].text, "    mulli 3, 3, %ld", imm);
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
            if (strcmp(lines[i1].text, "    slw 3, 3, 4") == 0 && imm >= 1L && imm <= 31L) {
                sprintf(lines[i].text, "    rlwinm 3, 3, %ld, 0, %ld", imm, 31L - imm);
                lines[i1].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    srw 3, 3, 4") == 0 && imm >= 1L && imm <= 31L) {
                sprintf(lines[i].text, "    rlwinm 3, 3, %ld, %ld, 31", 32L - imm, imm);
                lines[i1].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (strcmp(lines[i1].text, "    sraw 3, 3, 4") == 0 && imm >= 1L && imm <= 31L) {
                sprintf(lines[i].text, "    srawi 3, 3, %ld", imm);
                lines[i1].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            /* PowerPC 604e: divwu by power of 2 (20 cycles -> 1 cycle rlwinm)
             * and magic-multiplier mulhwu for d = 3, 5, 10, 100 (20 cycles -> 5 cycles) */
            if (strcmp(lines[i1].text, "    divwu 3, 3, 4") == 0) {
                int sh = power_of_two_shift(imm);
                if (imm == 1L) {
                    lines[i].deleted = BOOL_TRUE;
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (sh > 0) {
                    sprintf(lines[i].text, "    rlwinm 3, 3, %d, %d, 31", 32 - sh, sh);
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (imm == 3L) {
                    sprintf(lines[i].text, "    lis 4, -21846\n    ori 4, 4, 43691\n    mulhwu 3, 3, 4\n    rlwinm 3, 3, 31, 1, 31");
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (imm == 5L) {
                    sprintf(lines[i].text, "    lis 4, -13108\n    ori 4, 4, 52429\n    mulhwu 3, 3, 4\n    rlwinm 3, 3, 30, 2, 31");
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (imm == 10L) {
                    sprintf(lines[i].text, "    lis 4, -13108\n    ori 4, 4, 52429\n    mulhwu 3, 3, 4\n    rlwinm 3, 3, 29, 3, 31");
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (imm == 100L) {
                    sprintf(lines[i].text, "    lis 4, -23593\n    ori 4, 4, 2622\n    mulhwu 3, 3, 4\n    rlwinm 3, 3, 26, 6, 31");
                    lines[i1].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        i2 = next_live(lines, count, i1 + 1U);
        if (i2 >= count) {
            continue;
        }

        /* Jump-over-jump folding: b<cond> L_A; b L_B; L_A: -> b<!cond> L_B */
        {
            unsigned long lbl3 = 0UL;
            if (parse_cond_branch(lines[i].text, br_op1, &lbl1) &&
                parse_branch_uncond(lines[i1].text, &lbl2) &&
                parse_label_def(lines[i2].text, &lbl3) &&
                lbl1 == lbl3 &&
                count_label_references(lines, count, lbl1) == 1U) {
                const char *inv = invert_cond_branch(br_op1);
                if (inv != NULL) {
                    sprintf(lines[i].text, "    %s L_%lu", inv, lbl2);
                    lines[i1].deleted = BOOL_TRUE;
                    lines[i2].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        /* Dead slice ptr load: lwz 3, off1(31); lwz 4, off2(31); mr 3, 4 -> lwz 3, off2(31) */
        if (parse_lwz_r3_fp(lines[i].text, &off1) &&
            parse_lwz_r4_fp(lines[i1].text, &off2) &&
            parse_mr(lines[i2].text, &r1, &r2) && r1 == 3 && r2 == 4) {
            sprintf(lines[i].text, "    lwz 3, %ld(31)", off2);
            lines[i1].deleted = BOOL_TRUE;
            lines[i2].deleted = BOOL_TRUE;
            changed = BOOL_TRUE;
            continue;
        }

        /* Direct register compare-branch: mr 3, rX; cmpwi/cmplwi 0, 3, IMM; b<cc> L -> cmpwi/cmplwi 0, rX, IMM; b<cc> L */
        if (parse_mr(lines[i].text, &r1, &r2) && r1 == 3 && r2 >= 14 &&
            parse_cond_branch(lines[i2].text, br_op1, &lbl1)) {
            char trailing = '\0';
            if (strncmp(lines[i1].text, "    cmpwi 0, 3, ", 16U) == 0 &&
                sscanf(lines[i1].text + 16, "%ld%c", &imm, &trailing) == 1) {
                sprintf(lines[i1].text, "    cmpwi 0, %d, %ld", r2, imm);
                lines[i].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (strncmp(lines[i1].text, "    cmplwi 0, 3, ", 17U) == 0 &&
                sscanf(lines[i1].text + 17, "%ld%c", &imm, &trailing) == 1) {
                sprintf(lines[i1].text, "    cmplwi 0, %d, %ld", r2, imm);
                lines[i].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
        }

        /* Redundant move into r4 before overwriting r3 */
        if (parse_li_reg(lines[i].text, &r1, &imm) && r1 == 3 &&
            parse_mr(lines[i1].text, &r1, &r2) && r1 == 4 && r2 == 3 &&
            parse_lwz_r3_fp(lines[i2].text, &off1)) {
            sprintf(lines[i].text, "    li 4, %ld", imm);
            lines[i1].deleted = BOOL_TRUE;
            changed = BOOL_TRUE;
            continue;
        }
        if (parse_lwz_r3_fp(lines[i].text, &off1) &&
            parse_mr(lines[i1].text, &r1, &r2) && r1 == 4 && r2 == 3 &&
            parse_lwz_r3_fp(lines[i2].text, &off2)) {
            sprintf(lines[i].text, "    lwz 4, %ld(31)", off1);
            lines[i1].deleted = BOOL_TRUE;
            changed = BOOL_TRUE;
            continue;
        }

        i3 = next_live(lines, count, i2 + 1U);
        if (i3 >= count) {
            continue;
        }

        /* PowerPC 604e: unsigned remainder by power of 2 (25 cycles -> 1 cycle andi.) */
        if (parse_li_reg(lines[i].text, &r1, &imm) && r1 == 4 &&
            strcmp(lines[i1].text, "    divwu 5, 3, 4") == 0 &&
            strcmp(lines[i2].text, "    mullw 5, 5, 4") == 0 &&
            strcmp(lines[i3].text, "    subf 3, 5, 3") == 0) {
            int sh = power_of_two_shift(imm);
            if (sh > 0 && imm <= 65536L) {
                sprintf(lines[i].text, "    andi. 3, 3, %ld", imm - 1L);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
        }

        /* Temp-stack push/pop folding (4 instructions -> 1 instruction) */
        if (parse_stw_r3_fp(lines[i].text, &off1) && off1 >= temp_base &&
            parse_mr(lines[i2].text, &r1, &r2) && r1 == 4 && r2 == 3 &&
            parse_lwz_r3_fp(lines[i3].text, &off2) && off1 == off2) {
            if (parse_mr(lines[i1].text, &r1, &r2) && r1 == 3 && r2 >= 14) {
                sprintf(lines[i].text, "    mr 4, %d", r2);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (parse_li_reg(lines[i1].text, &r1, &imm) && r1 == 3) {
                sprintf(lines[i].text, "    li 4, %ld", imm);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (parse_lwz_r3_fp(lines[i1].text, &off3) && off3 != off1) {
                sprintf(lines[i].text, "    lwz 4, %ld(31)", off3);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (parse_lbz_r3_fp(lines[i1].text, &off3) && off3 != off1) {
                sprintf(lines[i].text, "    lbz 4, %ld(31)", off3);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (parse_lhz_r3_fp(lines[i1].text, &off3) && off3 != off1) {
                sprintf(lines[i].text, "    lhz 4, %ld(31)", off3);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
        }

        i4 = next_live(lines, count, i3 + 1U);
        if (i4 >= count) {
            continue;
        }

        /* Remove provably-non-zero divide-by-zero trap: li 4, NZ; cmpwi 0, 4, 0; bne L; tw 31, 0, 0; L: */
        {
            unsigned long lbl_div_ok = 0UL;
            if (parse_li_reg(lines[i].text, &r1, &imm) && r1 == 4 && imm != 0L &&
                strcmp(lines[i1].text, "    cmpwi 0, 4, 0") == 0 &&
                parse_cond_branch(lines[i2].text, br_op1, &lbl1) && strcmp(br_op1, "bne") == 0 &&
                strcmp(lines[i3].text, "    tw 31, 0, 0") == 0 &&
                parse_label_def(lines[i4].text, &lbl_div_ok) && lbl1 == lbl_div_ok &&
                count_label_references(lines, count, lbl1) == 1U) {
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                lines[i4].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
        }

        /* 2-argument call temp push/pop folding (5 instructions -> 1 instruction) */
        if (parse_stw_r3_fp(lines[i].text, &off1) && off1 >= temp_base &&
            parse_stw_r3_fp(lines[i2].text, &off2) && off2 >= temp_base && off1 != off2 &&
            parse_lwz_r3_fp(lines[i3].text, &off3) && off3 == off1 &&
            parse_lwz_r4_fp(lines[i4].text, &off4) && off4 == off2) {
            if (parse_mr(lines[i1].text, &r1, &r2) && r1 == 3 && r2 >= 14) {
                sprintf(lines[i].text, "    mr 4, %d", r2);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                lines[i4].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (parse_li_reg(lines[i1].text, &r1, &imm) && r1 == 3) {
                sprintf(lines[i].text, "    li 4, %ld", imm);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                lines[i4].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
            if (parse_lwz_r3_fp(lines[i1].text, &off3) && off3 != off1 && off3 != off2) {
                sprintf(lines[i].text, "    lwz 4, %ld(31)", off3);
                lines[i1].deleted = BOOL_TRUE;
                lines[i2].deleted = BOOL_TRUE;
                lines[i3].deleted = BOOL_TRUE;
                lines[i4].deleted = BOOL_TRUE;
                changed = BOOL_TRUE;
                continue;
            }
        }

        i5 = next_live(lines, count, i4 + 1U);
        if (i5 >= count) {
            continue;
        }
        i6 = next_live(lines, count, i5 + 1U);
        if (i6 >= count) {
            continue;
        }

        /* Compound assignment to local variable (8 insns -> 3 or 4 insns):
         *   addi 3, 31, LOC; stw 3, T(31); (li 3, IMM | lwz 3, LOC2(31));
         *   mr 4, 3; lwz 5, T(31); lwz 3, 0(5); (add 3, 3, 4 | subf 3, 4, 3); stw 3, 0(5) */
        {
            size_t i7 = next_live(lines, count, i6 + 1U);
            if (i7 < count &&
                parse_addi_r3_fp(lines[i].text, &off1) &&
                parse_stw_r3_fp(lines[i1].text, &off2) && off2 >= temp_base &&
                parse_mr(lines[i3].text, &r1, &r2) && r1 == 4 && r2 == 3 &&
                parse_lwz_r5_fp(lines[i4].text, &off3) && off3 == off2 &&
                strcmp(lines[i5].text, "    lwz 3, 0(5)") == 0 &&
                strcmp(lines[i7].text, "    stw 3, 0(5)") == 0 &&
                (strcmp(lines[i6].text, "    add 3, 3, 4") == 0 ||
                 strcmp(lines[i6].text, "    subf 3, 4, 3") == 0)) {
                bool_c89 is_add = (strcmp(lines[i6].text, "    add 3, 3, 4") == 0) ? BOOL_TRUE : BOOL_FALSE;
                if (parse_li_reg(lines[i2].text, &r1, &imm) && r1 == 3 &&
                    imm >= -32767L && imm <= 32767L) {
                    sprintf(lines[i].text, "    lwz 3, %ld(31)", off1);
                    sprintf(lines[i1].text, "    addi 3, 3, %ld", is_add ? imm : -imm);
                    sprintf(lines[i2].text, "    stw 3, %ld(31)", off1);
                    lines[i3].deleted = BOOL_TRUE;
                    lines[i4].deleted = BOOL_TRUE;
                    lines[i5].deleted = BOOL_TRUE;
                    lines[i6].deleted = BOOL_TRUE;
                    lines[i7].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
                if (parse_lwz_r3_fp(lines[i2].text, &off4) && off4 != off2) {
                    sprintf(lines[i].text, "    lwz 3, %ld(31)", off1);
                    sprintf(lines[i1].text, "    lwz 4, %ld(31)", off4);
                    sprintf(lines[i2].text, "%s", is_add ? "    add 3, 3, 4" : "    subf 3, 4, 3");
                    sprintf(lines[i3].text, "    stw 3, %ld(31)", off1);
                    lines[i4].deleted = BOOL_TRUE;
                    lines[i5].deleted = BOOL_TRUE;
                    lines[i6].deleted = BOOL_TRUE;
                    lines[i7].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }

        /* Comparison materialization + conditional branch folding (7 lines -> 2 lines) */
        if (is_cmp_cr0_instruction(lines[i].text) &&
            strcmp(lines[i1].text, "    li 3, 1") == 0 &&
            parse_cond_branch(lines[i2].text, br_op1, &lbl1) &&
            strcmp(lines[i3].text, "    li 3, 0") == 0 &&
            parse_label_def(lines[i4].text, &lbl2) && lbl1 == lbl2 &&
            strcmp(lines[i5].text, "    cmpwi 0, 3, 0") == 0 &&
            parse_cond_branch(lines[i6].text, br_op2, &lbl2) &&
            (strcmp(br_op2, "beq") == 0 || strcmp(br_op2, "bne") == 0)) {
            if (count_label_references(lines, count, lbl1) == 1U) {
                const char *final_br = (strcmp(br_op2, "beq") == 0)
                                           ? invert_cond_branch(br_op1)
                                           : br_op1;
                if (final_br != NULL) {
                    sprintf(lines[i1].text, "    %s L_%lu", final_br, lbl2);
                    lines[i2].deleted = BOOL_TRUE;
                    lines[i3].deleted = BOOL_TRUE;
                    lines[i4].deleted = BOOL_TRUE;
                    lines[i5].deleted = BOOL_TRUE;
                    lines[i6].deleted = BOOL_TRUE;
                    changed = BOOL_TRUE;
                    continue;
                }
            }
        }
    }

    return changed;
}

static void eliminate_unused_leaf_frames(AsmLine *lines, size_t count) {
    size_t i = 0U;
    while (i < count) {
        size_t fn_start;
        size_t fn_end;
        size_t k;
        size_t idx_stw31 = (size_t)-1;
        size_t idx_stwu = (size_t)-1;
        size_t idx_mr31 = (size_t)-1;
        size_t idx_addi1 = (size_t)-1;
        size_t idx_lwz31 = (size_t)-1;
        bool_c89 ok = BOOL_TRUE;

        if (lines[i].deleted || lines[i].text[0] != '.' ||
            strchr(lines[i].text, ':') == NULL) {
            i += 1U;
            continue;
        }
        fn_start = i;
        fn_end = i + 1U;
        while (fn_end < count) {
            if (!lines[fn_end].deleted &&
                (strncmp(lines[fn_end].text, "    .csect ", 11U) == 0 ||
                 (lines[fn_end].text[0] == '.' && strchr(lines[fn_end].text, ':') != NULL))) {
                break;
            }
            fn_end += 1U;
        }

        for (k = fn_start + 1U; k < fn_end; k += 1U) {
            if (lines[k].deleted) continue;
            if (strncmp(lines[k].text, "    bl ", 7U) == 0 ||
                strcmp(lines[k].text, "    bctrl") == 0 ||
                strncmp(lines[k].text, "    mflr ", 9U) == 0 ||
                strncmp(lines[k].text, "    mtlr ", 9U) == 0) {
                ok = BOOL_FALSE;
                break;
            }
            if (strcmp(lines[k].text, "    stw 31, -4(1)") == 0 && idx_stw31 == (size_t)-1) {
                idx_stw31 = k;
            } else if (strncmp(lines[k].text, "    stwu 1, -", 13U) == 0 && idx_stwu == (size_t)-1) {
                idx_stwu = k;
            } else if (strcmp(lines[k].text, "    mr 31, 1") == 0 && idx_mr31 == (size_t)-1) {
                idx_mr31 = k;
            } else if (strncmp(lines[k].text, "    addi 1, 1, ", 15U) == 0) {
                if (idx_addi1 != (size_t)-1) { ok = BOOL_FALSE; break; }
                idx_addi1 = k;
            } else if (strcmp(lines[k].text, "    lwz 31, -4(1)") == 0) {
                if (idx_lwz31 != (size_t)-1) { ok = BOOL_FALSE; break; }
                idx_lwz31 = k;
            } else if (idx_mr31 != (size_t)-1 && idx_addi1 == (size_t)-1) {
                if (strstr(lines[k].text, "(31)") != NULL ||
                    (strncmp(lines[k].text, "    addi ", 9U) == 0 && strstr(lines[k].text, ", 31,") != NULL) ||
                    (strncmp(lines[k].text, "    add ", 8U) == 0 && strstr(lines[k].text, ", 31,") != NULL) ||
                    (strncmp(lines[k].text, "    mr ", 7U) == 0 && strstr(lines[k].text, ", 31") != NULL)) {
                    ok = BOOL_FALSE;
                    break;
                }
            }
        }

        if (ok && idx_stw31 != (size_t)-1 && idx_stwu != (size_t)-1 &&
            idx_mr31 != (size_t)-1 && idx_addi1 != (size_t)-1 && idx_lwz31 != (size_t)-1) {
            lines[idx_stw31].deleted = BOOL_TRUE;
            lines[idx_stwu].deleted = BOOL_TRUE;
            lines[idx_mr31].deleted = BOOL_TRUE;
            lines[idx_addi1].deleted = BOOL_TRUE;
            lines[idx_lwz31].deleted = BOOL_TRUE;
        }
        i = fn_end;
    }
}

bool_c89 powerpc_optimizer_optimize_file(const char *asm_path,
                                         PeepholeStats *out_stats) {
    FILE *fp;
    AsmLine *lines = NULL;
    size_t count = 0U;
    size_t capacity = 0U;
    char buf[256];
    uint32_t_c89 passes = 0U;
    uint32_t_c89 after_count = 0U;
    size_t i;

    fp = fopen(asm_path, "rb");
    if (fp == NULL) {
        return BOOL_FALSE;
    }

    while (fgets(buf, (int)sizeof(buf), fp) != NULL) {
        size_t len = strlen(buf);
        while (len > 0U && (buf[len - 1U] == '\n' || buf[len - 1U] == '\r')) {
            buf[len - 1U] = '\0';
            len -= 1U;
        }
        if (count >= capacity) {
            size_t new_cap = (capacity == 0U) ? 1024U : (capacity * 2U);
            AsmLine *new_lines = (AsmLine *)realloc(lines, new_cap * sizeof(AsmLine));
            if (new_lines == NULL) {
                free(lines);
                fclose(fp);
                return BOOL_FALSE;
            }
            lines = new_lines;
            capacity = new_cap;
        }
        if (len >= sizeof(lines[count].text)) {
            len = sizeof(lines[count].text) - 1U;
        }
        memcpy(lines[count].text, buf, len);
        lines[count].text[len] = '\0';
        lines[count].deleted = BOOL_FALSE;
        count += 1U;
    }
    fclose(fp);

    while (passes < 8U) {
        passes += 1U;
        if (!run_peephole_pass(lines, count)) {
            break;
        }
    }
    eliminate_unused_leaf_frames(lines, count);

    fp = fopen(asm_path, "wb");
    if (fp == NULL) {
        free(lines);
        return BOOL_FALSE;
    }
    for (i = 0U; i < count; i += 1U) {
        if (!lines[i].deleted) {
            fprintf(fp, "%s\n", lines[i].text);
            after_count += 1U;
        }
    }
    fclose(fp);
    free(lines);

    if (out_stats != NULL) {
        out_stats->lines_before = (uint32_t_c89)count;
        out_stats->lines_after = after_count;
        out_stats->passes_run = passes;
    }
    return BOOL_TRUE;
}
