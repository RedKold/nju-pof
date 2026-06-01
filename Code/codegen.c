/**
 * codegen.c — MIPS32 target code generation.
 *
 * Strategy: "infinite registers".  Every variable name and compiler
 * temporary is mapped to a unique symbolic register ($t0 … $tN).
 * No stack-frame management, no register allocation.
 *
 * IR instructions involving function calls (ARG, PARAM, CALL, RETURN)
 * are emitted as placeholders for now.
 */

#include "codegen.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ===================== Name → register map ===================== */

#define MAX_MAP 1024

typedef struct { char name[32]; int reg; } RegMap;

static RegMap reg_map[MAX_MAP];
static int    map_cnt;
static int    next_reg;       /* next free register number */

static void reset_map(void) {
    map_cnt = 0;
    next_reg = 0;
}

/* return the register number assigned to `name` */
static int get_reg(const char *name) {
    int i;
    for (i = 0; i < map_cnt; i++)
        if (strcmp(reg_map[i].name, name) == 0)
            return reg_map[i].reg;
    /* new entry */
    if (map_cnt >= MAX_MAP) {
        fprintf(stderr, "Too many variables\n");
        exit(1);
    }
    strncpy(reg_map[map_cnt].name, name, 31);
    reg_map[map_cnt].name[31] = '\0';
    reg_map[map_cnt].reg = next_reg;
    map_cnt++;
    return next_reg++;
}

/* Return non-zero if `s` is an immediate like "#42". */
static int is_imm(const char *s) { return s[0] == '#'; }
static int imm_val(const char *s) { return atoi(s + 1); }

/* ===================== IR file reader ===================== */

#define MAX_LINE 256
#define MAX_IR 8192

static char  ir_lines[MAX_IR][MAX_LINE];
static int   num_lines;

static void read_ir(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) { perror(path); exit(1); }
    num_lines = 0;
    while (fgets(ir_lines[num_lines], MAX_LINE, fp)) {
        size_t len = strlen(ir_lines[num_lines]);
        while (len > 0 && (ir_lines[num_lines][len-1] == '\n' ||
                           ir_lines[num_lines][len-1] == '\r' ||
                           ir_lines[num_lines][len-1] == ' '))
            ir_lines[num_lines][--len] = '\0';
        num_lines++;
        if (num_lines >= MAX_IR) { fprintf(stderr, "Too many IR lines\n"); exit(1); }
    }
    fclose(fp);
}

/* ===================== Translation helpers ===================== */

static FILE *out;

static void p(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
}

/* Load an IR operand (variable or immediate) into register `dst`. */
static void load_to(const char *operand, int dst) {
    if (is_imm(operand))
        p("    li     $t%d, %d\n", dst, imm_val(operand));
    else
        p("    move   $t%d, $t%d\n", dst, get_reg(operand));
}

/* ===================== Per-line translation ===================== */

static void translate_line(const char *line) {
    char left[32], right[32], arg2[32], op[8], label[32];

    /* ----- empty / comment ----- */
    if (line[0] == '\0' || line[0] == '#') return;

    /* ----- LABEL x : ----- */
    if (strncmp(line, "LABEL", 5) == 0) {
        sscanf(line, "LABEL %31s", label);
        /* remove trailing colon if present */
        char *c = strchr(label, ':');
        if (c) *c = '\0';
        p("%s:\n", label);
        return;
    }

    /* ----- FUNCTION x : ----- */
    if (strncmp(line, "FUNCTION", 8) == 0) {
        sscanf(line, "FUNCTION %31s", label);
        char *c = strchr(label, ':');
        if (c) *c = '\0';
        p("\n# === %s ===\n", label);
        p(".globl %s\n", label);
        p("%s:\n", label);
        return;
    }

    /* ----- DEC x size ----- */
    if (line[0] == 'D' && line[1] == 'E' && line[2] == 'C') {
        /* No action — infinite-register model.  The name will get a
           register the first time it appears in a real operation. */
        return;
    }

    /* ----- GOTO label ----- */
    if (strncmp(line, "GOTO", 4) == 0) {
        sscanf(line, "GOTO %31s", label);
        p("    j      %s\n", label);
        p("    nop\n");
        return;
    }

    /* ----- RETURN x ----- */
    if (strncmp(line, "RETURN", 6) == 0) {
        sscanf(line, "RETURN %31s", right);
        if (is_imm(right))
            p("    li     $v0, %d\n", imm_val(right));
        else
            p("    move   $v0, $t%d\n", get_reg(right));
        p("    jr     $ra\n");
        p("    nop\n");
        return;
    }

    /* ----- READ x ----- */
    if (strncmp(line, "READ", 4) == 0) {
        sscanf(line, "READ %31s", right);
        p("    li     $v0, 5\n");
        p("    syscall\n");
        p("    move   $t%d, $v0\n", get_reg(right));
        return;
    }

    /* ----- WRITE x ----- */
    if (strncmp(line, "WRITE", 5) == 0) {
        sscanf(line, "WRITE %31s", right);
        load_to(right, 0);               /* $t0 = value */
        p("    move   $a0, $t0\n");
        p("    li     $v0, 1\n");
        p("    syscall\n");
        p("    li     $a0, 10\n");       /* newline */
        p("    li     $v0, 11\n");
        p("    syscall\n");
        return;
    }

    /* ----- ARG x ----- */
    if (strncmp(line, "ARG", 3) == 0) {
        /* placeholder */
        return;
    }

    /* ----- PARAM x ----- */
    if (strncmp(line, "PARAM", 5) == 0) {
        /* placeholder */
        return;
    }

    /* ----- x := CALL f ----- */
    if (strstr(line, "CALL")) {
        sscanf(line, "%31s := CALL %31s", left, right);
        /* placeholder: store a dummy 0 */
        p("    li     $t%d, 0\n", get_reg(left));
        return;
    }

    /* ----- *x := y  (DEREF_R) ----- */
    if (line[0] == '*') {
        char rhs[32];
        sscanf(line, "*%31s := %31s", left, rhs);
        p("    move   $t0, $t%d\n", get_reg(left));    /* addr */
        p("    move   $t1, $t%d\n", get_reg(rhs));     /* val  */
        p("    sw     $t1, 0($t0)\n");
        return;
    }

    /* ----- Everything with ":=" (assign / binop / uniop / addr) ----- */
    if (strstr(line, ":=")) {
        /* Split on ":=" */
        const char *arrow = strstr(line, ":=");
        int pos = arrow - line;
        int j;
        for (j = 0; j < pos && j < 31 && line[j] != ' '; j++)
            left[j] = line[j];
        left[j] = '\0';

        const char *rhs = arrow + 2;
        while (*rhs == ' ') rhs++;
        int dest = get_reg(left);

        /* x := &y */
        if (*rhs == '&') {
            sscanf(rhs + 1, "%31s", right);
            p("    # x := &y  -  not handled yet\n");
            return;
        }

        /* x := *y */
        if (*rhs == '*') {
            sscanf(rhs + 1, "%31s", right);
            int src = get_reg(right);
            p("    lw     $t%d, 0($t%d)\n", dest, src);
            return;
        }

        /* x := y [op z] */
        char a[32], b[32], o[8];
        int n = sscanf(rhs, "%31s %6s %31s", a, o, b);

        if (n == 1) {
            /* x := y  or  x := #k */
            if (is_imm(a))
                p("    li     $t%d, %d\n", dest, imm_val(a));
            else
                p("    move   $t%d, $t%d\n", dest, get_reg(a));
        }
        else if (n >= 2) {
            int src1 = is_imm(a) ? -1 : get_reg(a);
            int src2 = is_imm(b) ? -1 : get_reg(b);

            /* unary minus: #0 - y */
            if (is_imm(a) && imm_val(a) == 0 && o[0] == '-') {
                p("    sub    $t%d, $zero, $t%d\n", dest, get_reg(b));
                return;
            }

            /* normal binary */
            if (!is_imm(a)) p("    move   $t0, $t%d\n", src1);
            else            p("    li     $t0, %d\n", imm_val(a));

            if (strcmp(o, "+") == 0) {
                if (is_imm(b)) p("    addi   $t0, $t0, %d\n", imm_val(b));
                else           p("    add    $t0, $t0, $t%d\n", src2);
            } else if (strcmp(o, "-") == 0) {
                if (is_imm(b)) p("    addi   $t0, $t0, -%d\n", imm_val(b));
                else           p("    sub    $t0, $t0, $t%d\n", src2);
            } else if (strcmp(o, "*") == 0) {
                if (is_imm(b)) { p("    li     $t1, %d\n", imm_val(b));
                                 p("    mul    $t0, $t0, $t1\n"); }
                else            p("    mul    $t0, $t0, $t%d\n", src2);
            } else if (strcmp(o, "/") == 0) {
                if (is_imm(b)) { p("    li     $t1, %d\n", imm_val(b));
                                 p("    div    $t0, $t1\n");
                                 p("    mflo   $t0\n"); }
                else            { p("    div    $t0, $t%d\n", src2);
                                  p("    mflo   $t0\n"); }
            }
            p("    move   $t%d, $t0\n", dest);
        }
        return;
    }

    /* ----- IF x relop y GOTO label ----- */
    if (strncmp(line, "IF", 2) == 0) {
        char t1[32], t2[32], rel[8];
        sscanf(line, "IF %31s %6s %31s GOTO %31s", t1, rel, t2, label);
        int r1 = is_imm(t1) ? -1 : get_reg(t1);
        int r2 = is_imm(t2) ? -1 : get_reg(t2);
        if (!is_imm(t1)) p("    move   $t0, $t%d\n", r1);
        else             p("    li     $t0, %d\n", imm_val(t1));
        if (!is_imm(t2)) p("    move   $t1, $t%d\n", r2);
        else             p("    li     $t1, %d\n", imm_val(t2));
        if (strcmp(rel, "==") == 0)      p("    beq    $t0, $t1, %s\n", label);
        else if (strcmp(rel, "!=") == 0) p("    bne    $t0, $t1, %s\n", label);
        else if (strcmp(rel, ">") == 0)  p("    bgt    $t0, $t1, %s\n", label);
        else if (strcmp(rel, "<") == 0)  p("    blt    $t0, $t1, %s\n", label);
        else if (strcmp(rel, ">=") == 0) p("    bge    $t0, $t1, %s\n", label);
        else if (strcmp(rel, "<=") == 0) p("    ble    $t0, $t1, %s\n", label);
        p("    nop\n");
        return;
    }

    /* fallback – print the raw line as a comment */
    p("    # ??? %s\n", line);
}

/* ===================== Public API ===================== */

void generateMIPS(const char *irPath, const char *mipsPath) {
    read_ir(irPath);
    out = fopen(mipsPath, "w");
    if (!out) { perror(mipsPath); exit(1); }

    p("# MIPS32 assembly — generated from %s\n", irPath);
    p(".text\n");

    reset_map();

    int i;
    for (i = 0; i < num_lines; i++)
        translate_line(ir_lines[i]);

    /* exit syscall */
    p("\n    li     $v0, 10\n");
    p("    syscall\n");

    fclose(out);
    printf("Generated MIPS: %s\n", mipsPath);
}