/**
 * codegen.c — MIPS32 target code generation.
 *
 * Translates IR into MIPS32 assembly using **local register allocation**
 * (§5.2.5).  Each variable has a stack slot; registers are a per–basic-block
 * cache.  At every basic-block boundary all dirty registers are spilled.
 *
 * Algorithm per basic block:
 *   for each  z = x op y:
 *     rx = Ensure(x);  ry = Ensure(y)
 *     if x not used after this: Free(rx)
 *     if y not used after this: Free(ry)
 *     rz = Allocate(z)
 *     emit  $rz = $rx op $ry
 */

#include "codegen.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ===================== Configuration ===================== */

#define NUM_REGS     18          /* $t0 – $t9, $s0 – $s7 */
#define MAX_VARS     1024
#define MAX_INSTS    8192
#define MAX_LINE     256

/* ===================== Register file ===================== */

static const char *reg_names[NUM_REGS] = {
    "$t0", "$t1", "$t2", "$t3", "$t4", "$t5", "$t6", "$t7", "$t8", "$t9",
    "$s0", "$s1", "$s2", "$s3", "$s4", "$s5", "$s6", "$s7"
};

typedef struct {
    char  var[32];     /* variable stored here, or "" if free */
    int   valid;       /* 1 = holds a value */
    int   dirty;       /* 1 = value changed, needs spill */
} RegEntry;

static RegEntry regs[NUM_REGS];

/* Reset all registers to free */
static void reset_regs(void) {
    int i;
    for (i = 0; i < NUM_REGS; i++) {
        regs[i].var[0] = '\0';
        regs[i].valid = 0;
        regs[i].dirty = 0;
    }
}

/* Return register number that holds var, or -1 */
static int find_reg(const char *var) {
    int i;
    for (i = 0; i < NUM_REGS; i++)
        if (regs[i].valid && strcmp(regs[i].var, var) == 0)
            return i;
    return -1;
}

/* ===================== Stack-variable table ===================== */

typedef struct {
    char name[32];
    int  offset;       /* negative offset from $fp */
    int  size;         /* bytes (always 4 for scalars) */
} VarInfo;

static VarInfo var_table[MAX_VARS];
static int     var_count;
static int     frame_size;      /* total frame size: 8 + var_count * 4 */

static void reset_vars(void) {
    var_count = 0;
    frame_size = 8;              /* 4 for $ra + 4 for $fp */
}

/* Allocate a stack slot for var with `bytes` size. Returns offset from $fp (negative). */
static int var_offset_sized(const char *name, int bytes) {
    int i;
    for (i = 0; i < var_count; i++)
        if (strcmp(var_table[i].name, name) == 0)
            return var_table[i].offset;
    if (var_count >= MAX_VARS) {
        fprintf(stderr, "Too many variables\n");
        exit(1);
    }
    strncpy(var_table[var_count].name, name, 31);
    var_table[var_count].name[31] = '\0';
    /* Compute offset: after $fp and all previously allocated slots.
       The running total is tracked in frame_size.
       Note: uses `bytes` (not 4) so arrays don't overlap saved $ra/$fp. */
    var_table[var_count].offset = -frame_size - bytes;
    var_table[var_count].size   = bytes;
    var_count++;
    frame_size += bytes;
    return var_table[var_count - 1].offset;
}

/* Wrapper: allocate 4-byte slot */
static int var_offset(const char *name) {
    return var_offset_sized(name, 4);
}

/* ===================== Output helpers ===================== */

static FILE *out;

static void p(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
}

static int is_imm(const char *s) { return s[0] == '#'; }
static int imm_val(const char *s) { return atoi(s + 1); }

static const char *rname(int r) {
    if (r >= 0 && r < NUM_REGS) return reg_names[r];
    return "???";
}

/* ===================== Spill helpers ===================== */

/* Spill register r to its stack slot if dirty */
static void spill_reg(int r) {
    if (!regs[r].valid || !regs[r].dirty) return;
    if (regs[r].var[0] == '\0') return;
    int off = var_offset(regs[r].var);
    p("    sw     %s, %d($fp)\n", rname(r), off);
    regs[r].dirty = 0;
}

/* Spill ALL dirty registers */
static void spill_all(void) {
    int i;
    for (i = 0; i < NUM_REGS; i++)
        spill_reg(i);
}

/* ===================== IR Instruction representation ===================== */

typedef enum {
    I_ASSIGN, I_BINOP, I_UNIOP, I_ADDR, I_DEREF_L, I_DEREF_R,
    I_IF, I_GOTO, I_RETURN, I_READ, I_WRITE, I_ARG, I_CALL, I_PARAM,
    I_LABEL, I_FUNCTION, I_DEC
} InstType;

// We form a inst struct
typedef struct {
    InstType type;
    char z[32];      /* result / left-hand side */
    char x[32];      /* operand 1 */
    char y[32];      /* operand 2 / immediate */
    char op[8];      /* operator: + - * /  */
    char label[32];  /* target for GOTO / IF / LABEL / FUNCTION */
    char func[32];   /* function name for CALL */
    int  is_imm_x;
    int  is_imm_y;
    int  size;       /* for DEC */
} Inst;

#define MAX_BLOCK_INSTS 1024

typedef struct {
    Inst insts[MAX_BLOCK_INSTS];
    int  count;
} BasicBlock;

/* ===================== IR reader & parser ===================== */

static char ir_lines[MAX_INSTS][MAX_LINE];
static int  num_ir_lines;

static void read_ir(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) { perror(path); exit(1); }
    num_ir_lines = 0;
    while (fgets(ir_lines[num_ir_lines], MAX_LINE, fp)) {
        size_t len = strlen(ir_lines[num_ir_lines]);
        while (len > 0 && (ir_lines[num_ir_lines][len-1] == '\n' ||
                           ir_lines[num_ir_lines][len-1] == '\r' ||
                           ir_lines[num_ir_lines][len-1] == ' '))
            ir_lines[num_ir_lines][--len] = '\0';
        if (len == 0) continue;
        num_ir_lines++;
        if (num_ir_lines >= MAX_INSTS) {
            fprintf(stderr, "Too many IR lines\n");
            exit(1);
        }
    }
    fclose(fp);
}

/* Parse one IR line into an Inst */
static void parse_inst(const char *line, Inst *inst) {
    memset(inst, 0, sizeof(Inst));

    if (line[0] == '\0') { inst->type = I_DEC; return; }

    /* LABEL */
    if (strncmp(line, "LABEL", 5) == 0) {
        inst->type = I_LABEL;
        sscanf(line, "LABEL %31s", inst->label);
        char *c = strchr(inst->label, ':');
        if (c) *c = '\0';
        return;
    }

    /* FUNCTION */
    if (strncmp(line, "FUNCTION", 8) == 0) {
        inst->type = I_FUNCTION;
        sscanf(line, "FUNCTION %31s", inst->label);
        char *c = strchr(inst->label, ':');
        if (c) *c = '\0';
        return;
    }

    /* DEC */
    if (line[0] == 'D' && line[1] == 'E' && line[2] == 'C') {
        inst->type = I_DEC;
        sscanf(line, "DEC %31s %d", inst->label, &inst->size);
        return;
    }

    /* GOTO */
    if (strncmp(line, "GOTO", 4) == 0) {
        inst->type = I_GOTO;
        sscanf(line, "GOTO %31s", inst->label);
        return;
    }

    /* RETURN */
    if (strncmp(line, "RETURN", 6) == 0) {
        inst->type = I_RETURN;
        sscanf(line, "RETURN %31s", inst->x);
        return;
    }

    /* READ */
    if (strncmp(line, "READ", 4) == 0) {
        inst->type = I_READ;
        sscanf(line, "READ %31s", inst->z);
        return;
    }

    /* WRITE */
    if (strncmp(line, "WRITE", 5) == 0) {
        inst->type = I_WRITE;
        sscanf(line, "WRITE %31s", inst->x);
        return;
    }

    /* PARAM */
    if (strncmp(line, "PARAM", 5) == 0) {
        inst->type = I_PARAM;
        sscanf(line, "PARAM %31s", inst->z);
        return;
    }

    /* ARG */
    if (strncmp(line, "ARG", 3) == 0) {
        inst->type = I_ARG;
        sscanf(line, "ARG %31s", inst->x);
        return;
    }

    /* CALL */
    if (strstr(line, "CALL")) {
        inst->type = I_CALL;
        sscanf(line, "%31s := CALL %31s", inst->z, inst->func);
        return;
    }

    /* DEREF_R: *z := y */
    if (line[0] == '*') {
        inst->type = I_DEREF_R;
        sscanf(line, "*%31s := %31s", inst->z, inst->y);
        return;
    }

    /* Everything with ":=" */
    if (strstr(line, ":=")) {
        const char *arrow = strstr(line, ":=");
        int pos = arrow - line;
        int j;
        for (j = 0; j < pos && j < 31 && line[j] != ' '; j++)
            inst->z[j] = line[j];
        inst->z[j] = '\0';

        const char *rhs = arrow + 2;
        while (*rhs == ' ') rhs++;

        /* z := &x */
        if (*rhs == '&') {
            inst->type = I_ADDR;
            sscanf(rhs + 1, "%31s", inst->x);
            return;
        }

        /* z := *x */
        if (*rhs == '*') {
            inst->type = I_DEREF_L;
            sscanf(rhs + 1, "%31s", inst->x);
            return;
        }

        /* z := x  or  z := x op y  or  z := #k */
        char a[32], b[32], o[8];
        int n = sscanf(rhs, "%31s %6s %31s", a, o, b);

        if (n == 1) {
            strcpy(inst->x, a);
            inst->is_imm_x = is_imm(a);
            inst->type = I_ASSIGN;
        } else if (n >= 2) {
            strcpy(inst->x, a);
            strcpy(inst->op, o);
            strcpy(inst->y, b);
            inst->is_imm_x = is_imm(a);
            inst->is_imm_y = is_imm(b);

            /* Unary minus: #0 - y */
            if (is_imm(a) && imm_val(a) == 0 && o[0] == '-') {
                inst->type = I_UNIOP;
            } else {
                inst->type = I_BINOP;
            }
        }
        return;
    }

    /* IF x relop y GOTO label */
    if (strncmp(line, "IF", 2) == 0) {
        inst->type = I_IF;
        char rel[8];
        sscanf(line, "IF %31s %6s %31s GOTO %31s",
               inst->x, rel, inst->y, inst->label);
        inst->is_imm_x = is_imm(inst->x);
        inst->is_imm_y = is_imm(inst->y);
        snprintf(inst->op, sizeof(inst->op), "%s", rel);
        return;
    }

    /* fallback */
    inst->type = I_DEC;
}

/* ===================== Register allocation helpers ===================== */

/* Pick a register to evict. Strategy: prefer clean, prefer unused-later. */
/* Returns the register number (1–NUM_REGS-1). */
/* $t0 (reg 0) is reserved as a scratch register for immediates and is never
   allocated to a variable — codegen uses it directly via li $t0, imm. */
static int find_evict(void) {
    int i;
    /* First: try a clean (not dirty) register */
    for (i = 1; i < NUM_REGS; i++)
        if (!regs[i].valid) return i;
    for (i = 1; i < NUM_REGS; i++)
        if (!regs[i].dirty) return i;
    /* Any register except $t0 — spill first one */
    for (i = 1; i < NUM_REGS; i++)
        return i;
    return 1;
}

/* Allocate a register for variable `var`. If already in a register, return it.
   Otherwise, evict someone, spill if dirty, and return the register. */
static int allocate_reg(const char *var) {
    /* Already in a register? */
    int r = find_reg(var);
    if (r >= 0) return r;

    /* Evict */
    r = find_evict();
    
    // if not  dirty, then don't spill. it's handled inside spill_reg
    spill_reg(r);

    /* Take over */
    strncpy(regs[r].var, var, 31);
    regs[r].var[31] = '\0';
    regs[r].valid = 1;
    regs[r].dirty = 1;   /* caller will write to it */
    return r;
}

/* Ensure variable `var` is in a register.
   If already in a register, return it.
   Otherwise, allocate a register and load from stack. */
static int ensure_reg(const char *var, int *loaded) {
    if (is_imm(var)) {
        /* Can't "ensure" an immediate — caller must handle it */
        if (loaded) *loaded = 1;
        return -1;
    }

    int r = find_reg(var);
    if (r >= 0) {
        // if var has been in register r, result is r.
        if (loaded) *loaded = 0;
        return r;
    }

    /* Allocate and load from stack */
    r = allocate_reg(var);
    int off = var_offset(var);
    p("    lw     %s, %d($fp)\n", rname(r), off);
    regs[r].dirty = 0;   /* just loaded, not dirty yet */
    if (loaded) *loaded = 1;
    return r;
}

/* Free register r (mark as available). Spill if dirty first. */
static void free_reg(int r) {
    if (r < 0 || r >= NUM_REGS) return;
    spill_reg(r);          /* spill dirty value to stack before freeing */
    regs[r].valid = 0;
    regs[r].dirty = 0;
    regs[r].var[0] = '\0';
}

/* Load an immediate into a register and return the register number */
static int load_imm_to_reg(int imm) {
    int r = find_evict();
    spill_reg(r);
    p("    li     %s, %d\n", rname(r), imm);
    regs[r].valid = 0;   /* holds a transient value, not a named var */
    regs[r].dirty = 0;
    regs[r].var[0] = '\0';
    return r;
}

/* ===================== Collect uses for liveness ===================== */

/* Forward scan: find which instructions use each variable.
   Returns an array next_use[inst_idx][var] = next instruction index that uses var,
   or a large number if not used again. */
/* Simplified: we check for x and y of each instruction. */
static void compute_liveness(Inst *block, int blen,
                             int *uses_x, int *uses_y, int *uses_z) {
    int i, j;
    int last_use[32];  /* track per-variable last use */
    memset(last_use, 0, sizeof(last_use));

    /* Initialize: not used again */
    for (i = 0; i < blen; i++) {
        uses_x[i] = blen;  /* "never" */
        uses_y[i] = blen;
        uses_z[i] = blen;
    }

    /* Scan forward: for each variable, record its last occurrence */
    /* Actually, simpler approach: for each instruction i, scan forward to find
       the next use of its operands. */
    for (i = 0; i < blen; i++) {
        Inst *inst = &block[i];
        /* For each operand x, find next use */
        if (!is_imm(inst->x) && inst->x[0]) {
            for (j = i + 1; j < blen; j++) {
                Inst *ni = &block[j];
                if (ni->type == I_LABEL || ni->type == I_FUNCTION) continue;
                /* Check if ni uses inst->x */
                if (strcmp(ni->x, inst->x) == 0 ||
                    strcmp(ni->y, inst->x) == 0) {
                    uses_x[i] = j;
                    break;
                }
                /* Check if ni defines inst->x (kills it) */
                if (strcmp(ni->z, inst->x) == 0 &&
                    (ni->type == I_ASSIGN || ni->type == I_BINOP ||
                     ni->type == I_UNIOP || ni->type == I_READ ||
                     ni->type == I_DEREF_L || ni->type == I_CALL)) {
                    break;
                }
            }
        }
        /* Same for y */
        if (!is_imm(inst->y) && inst->y[0]) {
            for (j = i + 1; j < blen; j++) {
                Inst *ni = &block[j];
                if (ni->type == I_LABEL || ni->type == I_FUNCTION) continue;
                if (strcmp(ni->x, inst->y) == 0 ||
                    strcmp(ni->y, inst->y) == 0) {
                    uses_y[i] = j;
                    break;
                }
                if (strcmp(ni->z, inst->y) == 0 &&
                    (ni->type == I_ASSIGN || ni->type == I_BINOP ||
                     ni->type == I_UNIOP || ni->type == I_READ ||
                     ni->type == I_DEREF_L || ni->type == I_CALL)) {
                    break;
                }
            }
        }
        /* For z (result), find if it's used later */
        if (inst->z[0]) {
            for (j = i + 1; j < blen; j++) {
                Inst *ni = &block[j];
                if (ni->type == I_LABEL || ni->type == I_FUNCTION) continue;
                if (strcmp(ni->x, inst->z) == 0 ||
                    strcmp(ni->y, inst->z) == 0) {
                    uses_z[i] = j;
                    break;
                }
            }
        }
    }
}

/* ===================== Emit a single instruction with register allocation ===== */

static int param_counter;   /* for PARAM → $aN */
static int arg_counter;     /* for ARG → $aN */
static int prev_was_arg;    /* detects ARG sequence boundaries */

static void emit_inst(Inst *inst, int next_x, int next_y, int next_z) {
    int rx, ry, rz;
    int loaded_x = 0, loaded_y = 0;

    /* Detect ARG sequence boundaries: first ARG after a non-ARG resets counter */
    int is_arg = (inst->type == I_ARG);

    switch (inst->type) {

    case I_FUNCTION:
        /* Spill everything and reset for new function */
        spill_all();
        reset_regs();
        param_counter = 0;
        arg_counter = 0;
        prev_was_arg = 0;

        /* var_table and frame_size already set up by translate_all() */

        /* Ensure at least 8-byte frame for $ra + $fp */
        {
            int fsize = frame_size < 8 ? 8 : frame_size;
            p("\n# === %s ===\n", inst->label);
            p(".globl %s\n", inst->label);
            p("%s:\n", inst->label);
            p("    addiu  $sp, $sp, -%d\n", fsize);
            p("    sw     $ra, %d($sp)\n", fsize - 4);
            p("    sw     $fp, %d($sp)\n", fsize - 8);
            p("    addiu  $fp, $sp, %d\n", fsize);
        }
        break;

    case I_LABEL:
        spill_all();
        reset_regs();
        p("%s:\n", inst->label);
        break;

    case I_DEC:
        var_offset_sized(inst->label, inst->size);
        break;

    case I_ASSIGN:
        /* z := x  or  z := #k */
        if (inst->is_imm_x) {
            rz = allocate_reg(inst->z);
            p("    li     %s, %d\n", rname(rz), imm_val(inst->x));
        } else {
            rx = ensure_reg(inst->x, &loaded_x);
            rz = allocate_reg(inst->z);
            if (rx >= 0 && rz >= 0 && rx != rz)
                p("    move   %s, %s\n", rname(rz), rname(rx));
            /* If same register, it's a self-assign — skip */
        }
        /* Free operands if not used later */
        if (!inst->is_imm_x && next_x >= 999999) free_reg(rx);
        break;

    case I_BINOP: {
        /* z := x op y */
        int x_is_imm = inst->is_imm_x;
        int y_is_imm = inst->is_imm_y;

        /* Ensure operands in registers */
        int use_rx = -1, use_ry = -1;
        if (!x_is_imm) {
            use_rx = ensure_reg(inst->x, &loaded_x);
        }
        if (!y_is_imm) {
            use_ry = ensure_reg(inst->y, &loaded_y);
        }

        /* Allocate z */
        rz = allocate_reg(inst->z);

        /* Handle division specially (uses lo/hi) */
        if (strcmp(inst->op, "/") == 0) {
            if (x_is_imm) {
                p("    li     %s, %d\n", rname(rz), imm_val(inst->x));
                if (y_is_imm)
                    p("    li     %s, %d\n", rname(rz),
                      imm_val(inst->x) / imm_val(inst->y));
                else {
                    p("    div    %s, %s\n", rname(rz), rname(use_ry));
                    p("    mflo   %s\n", rname(rz));
                }
            } else {
                if (y_is_imm) {
                    /* Use $t0 as scratch for the immediate */
                    p("    li     $t0, %d\n", imm_val(inst->y));
                    p("    div    %s, $t0\n", rname(use_rx));
                } else {
                    p("    div    %s, %s\n", rname(use_rx), rname(use_ry));
                }
                p("    mflo   %s\n", rname(rz));
            }
        }
        else if (x_is_imm && y_is_imm) {
            /* Constant fold */
            int vx = imm_val(inst->x), vy = imm_val(inst->y);
            if      (strcmp(inst->op, "+") == 0) p("    li     %s, %d\n", rname(rz), vx + vy);
            else if (strcmp(inst->op, "-") == 0) p("    li     %s, %d\n", rname(rz), vx - vy);
            else if (strcmp(inst->op, "*") == 0) p("    li     %s, %d\n", rname(rz), vx * vy);
        }
        else {
            /* At least one operand is in a register */
            int src1 = x_is_imm ? -1 : use_rx;
            int src2 = y_is_imm ? -1 : use_ry;

            if (strcmp(inst->op, "+") == 0) {
                if (y_is_imm) {
                    p("    addi   %s, %s, %d\n", rname(rz), rname(src1), imm_val(inst->y));
                } else if (x_is_imm) {
                    p("    li     %s, %d\n", rname(rz), imm_val(inst->x));
                    p("    add    %s, %s, %s\n", rname(rz), rname(rz), rname(src2));
                } else {
                    p("    add    %s, %s, %s\n", rname(rz), rname(src1), rname(src2));
                }
            } else if (strcmp(inst->op, "-") == 0) {
                if (y_is_imm) {
                    p("    addi   %s, %s, -%d\n", rname(rz), rname(src1), imm_val(inst->y));
                } else if (x_is_imm) {
                    p("    li     %s, %d\n", rname(rz), imm_val(inst->x));
                    p("    sub    %s, %s, %s\n", rname(rz), rname(rz), rname(src2));
                } else {
                    p("    sub    %s, %s, %s\n", rname(rz), rname(src1), rname(src2));
                }
            } else if (strcmp(inst->op, "*") == 0) {
                if (y_is_imm) {
                    p("    li     $t0, %d\n", imm_val(inst->y));
                    p("    mul    %s, %s, $t0\n", rname(rz), rname(src1));
                } else if (x_is_imm) {
                    p("    li     %s, %d\n", rname(rz), imm_val(inst->x));
                    p("    mul    %s, %s, %s\n", rname(rz), rname(rz), rname(src2));
                } else {
                    p("    mul    %s, %s, %s\n", rname(rz), rname(src1), rname(src2));
                }
            }
        }
        /* Free operands if not used later */
        if (!x_is_imm && next_x >= 999999) free_reg(use_rx);
        if (!y_is_imm && next_y >= 999999) free_reg(use_ry);
        break;
    }

    case I_UNIOP:
        /* z := #0 - y   (y is the real operand, stored in inst->y) */
        if (!inst->is_imm_y && inst->y[0]) {
            ry = ensure_reg(inst->y, &loaded_y);
            rz = allocate_reg(inst->z);
            p("    sub    %s, $zero, %s\n", rname(rz), rname(ry));
            if (next_y >= 999999) free_reg(ry);
        } else {
            rz = allocate_reg(inst->z);
            p("    li     %s, 0\n", rname(rz));
        }
        break;

    case I_ADDR:
        /* z := &x — for stack vars, compute $fp + offset */
        rz = allocate_reg(inst->z);
        {
            int off = var_offset(inst->x);
            p("    addiu  %s, $fp, %d\n", rname(rz), off);
        }
        break;

    case I_DEREF_L:
        /* z := *x */
        rx = ensure_reg(inst->x, &loaded_x);
        rz = allocate_reg(inst->z);
        p("    lw     %s, 0(%s)\n", rname(rz), rname(rx));
        if (next_x >= 999999) free_reg(rx);
        break;

    case I_DEREF_R:
        /* *z := y */
        rx = ensure_reg(inst->z, &loaded_x);
        ry = ensure_reg(inst->y, &loaded_y);
        p("    sw     %s, 0(%s)\n", rname(ry), rname(rx));
        if (next_x >= 999999 && next_z >= 999999) free_reg(rx);
        if (next_y >= 999999) free_reg(ry);
        break;

    case I_GOTO:
        spill_all();
        reset_regs();
        p("    j      %s\n", inst->label);
        p("    nop\n");
        break;

    case I_IF: {
        /* IF x relop y GOTO label */
        /* Load operands */
        /* For immediates, use $t0 (scratch) */
        int r1, r2;
        if (inst->is_imm_x && inst->is_imm_y) {
            /* Constant fold */
            int v1 = imm_val(inst->x), v2 = imm_val(inst->y);
            int cond = 0;
            if      (strcmp(inst->op, "==") == 0) cond = (v1 == v2);
            else if (strcmp(inst->op, "!=") == 0) cond = (v1 != v2);
            else if (strcmp(inst->op, ">")  == 0) cond = (v1 > v2);
            else if (strcmp(inst->op, "<")  == 0) cond = (v1 < v2);
            else if (strcmp(inst->op, ">=") == 0) cond = (v1 >= v2);
            else if (strcmp(inst->op, "<=") == 0) cond = (v1 <= v2);
            if (cond) {
                p("    j      %s\n", inst->label);
                p("    nop\n");
            }
            break;
        }

        if (inst->is_imm_x) {
            p("    li     $t0, %d\n", imm_val(inst->x));
            r1 = 0;
        } else {
            r1 = ensure_reg(inst->x, &loaded_x);
        }
        if (inst->is_imm_y) {
            p("    li     $t0, %d\n", imm_val(inst->y));
            r2 = 0;
        } else {
            r2 = ensure_reg(inst->y, &loaded_y);
        }

        /* Free operands not used later */
        if (!inst->is_imm_x && next_x >= 999999) free_reg(r1);
        if (!inst->is_imm_y && next_y >= 999999) free_reg(r2);

        /* Spill all dirty regs before crossing block boundary (branch target) */
        spill_all();

        /* Branch */
        if      (strcmp(inst->op, "==") == 0) p("    beq    %s, %s, %s\n", rname(r1), rname(r2), inst->label);
        else if (strcmp(inst->op, "!=") == 0) p("    bne    %s, %s, %s\n", rname(r1), rname(r2), inst->label);
        else if (strcmp(inst->op, ">")  == 0) p("    bgt    %s, %s, %s\n", rname(r1), rname(r2), inst->label);
        else if (strcmp(inst->op, "<")  == 0) p("    blt    %s, %s, %s\n", rname(r1), rname(r2), inst->label);
        else if (strcmp(inst->op, ">=") == 0) p("    bge    %s, %s, %s\n", rname(r1), rname(r2), inst->label);
        else if (strcmp(inst->op, "<=") == 0) p("    ble    %s, %s, %s\n", rname(r1), rname(r2), inst->label);
        p("    nop\n");
        break;
    }

    case I_RETURN:
        if (inst->x[0] != '\0') {
            if (is_imm(inst->x))
                p("    li     $v0, %d\n", imm_val(inst->x));
            else {
                rx = ensure_reg(inst->x, &loaded_x);
                p("    move   $v0, %s\n", rname(rx));
            }
        }
        spill_all();
        reset_regs();
        p("    move   $sp, $fp\n");
        p("    lw     $ra, -4($sp)\n");
        p("    lw     $fp, -8($sp)\n");
        p("    jr     $ra\n");
        p("    nop\n");
        break;

    case I_READ:
        p("    jal    read\n");
        p("    nop\n");
        rz = allocate_reg(inst->z);
        p("    move   %s, $v0\n", rname(rz));
        regs[rz].dirty = 1;   /* we just wrote it */
        break;

    case I_WRITE:
        if (is_imm(inst->x))
            p("    li     $a0, %d\n", imm_val(inst->x));
        else {
            rx = ensure_reg(inst->x, &loaded_x);
            p("    move   $a0, %s\n", rname(rx));
        }
        p("    jal    write\n");
        p("    nop\n");
        break;

    case I_ARG:
        if (!prev_was_arg) arg_counter = 0;  /* start of a new arg sequence */
        if (arg_counter > 3) arg_counter = 3;  /* beyond $a3, just reuse */
        if (is_imm(inst->x))
            p("    li     $a%d, %d\n", arg_counter, imm_val(inst->x));
        else {
            rx = ensure_reg(inst->x, &loaded_x);
            p("    move   $a%d, %s\n", arg_counter, rname(rx));
        }
        arg_counter++;
        break;

    case I_CALL:
        /* CALL clobbers all caller-saved registers. Spill everything. */
        arg_counter = 0;
        spill_all();
        reset_regs();
        p("    jal    %s\n", inst->func);
        p("    nop\n");
        /* Result */
        rz = allocate_reg(inst->z);
        p("    move   %s, $v0\n", rname(rz));
        regs[rz].dirty = 1;
        break;

    case I_PARAM:
        /* PARAM — on function entry, save from $a0–$a3 to the variable */
        if (param_counter < 4) {
            rz = allocate_reg(inst->z);
            p("    move   %s, $a%d\n", rname(rz), param_counter);
            regs[rz].dirty = 1;
        }
        param_counter++;
        break;

    default:
        break;
    }

    /* Track ARG sequence boundaries for next instruction */
    prev_was_arg = is_arg;
}

/* ===================== Emit a basic block ===================== */

static void emit_basic_block(Inst *block, int blen) {
    if (blen == 0) return;

    /* Compute liveness */
    int uses_x[MAX_BLOCK_INSTS];
    int uses_y[MAX_BLOCK_INSTS];
    int uses_z[MAX_BLOCK_INSTS];
    compute_liveness(block, blen, uses_x, uses_y, uses_z);

    /* Emit each instruction */
    int i;
    for (i = 0; i < blen; i++) {
        /* 999999 = "not used later" */
        int nx = (uses_x[i] >= blen) ? 999999 : uses_x[i];
        int ny = (uses_y[i] >= blen) ? 999999 : uses_y[i];
        int nz = (uses_z[i] >= blen) ? 999999 : uses_z[i];
        emit_inst(&block[i], nx, ny, nz);
    }

    /* End of block: spill everything and reset registers */
    spill_all();
    reset_regs();
}

/* ===================== Translate all basic blocks ===================== */

static void translate_all(void) {
    Inst all_insts[MAX_INSTS];
    int  num_insts = 0;
    int  i;

    /* Parse all lines into Inst structures */
    for (i = 0; i < num_ir_lines; i++) {
        parse_inst(ir_lines[i], &all_insts[num_insts]);
        num_insts++;
    }

    /* Group into basic blocks */
    BasicBlock cur_block;
    cur_block.count = 0;

    /* === Step 1: find leaders (首指令) ===
       Leader rules:
       (a) first instruction is a leader
       (b) every LABEL / FUNCTION is a leader (block entry)
       (c) the instruction AFTER GOTO / IF / RETURN is a leader (fall-through) */
    int is_leader[MAX_INSTS];
    memset(is_leader, 0, sizeof(is_leader));
    is_leader[0] = 1;

        for (i = 0; i < num_insts; i++) {
        switch (all_insts[i].type) {
            case I_FUNCTION:
            case I_LABEL:
                is_leader[i] = 1;
                break;
            case I_GOTO:
            case I_IF:
            case I_RETURN:
                if (i + 1 < num_insts)
                    is_leader[i + 1] = 1;
                break;
            default:
                break;
        }
    }

    /* === Step 2: process each basic block [leader, next_leader) === */
    int start = 0;
    for (i = 1; i <= num_insts; i++) {
        if (i == num_insts || is_leader[i]) {
            int blen = i - start;
            Inst *block = &all_insts[start];

            /* If block starts with FUNCTION, pre-scan to compute frame_size */
            if (blen > 0 && block[0].type == I_FUNCTION) {
                reset_vars();
                {
                    int j;
                    for (j = start + 1; j < num_insts && all_insts[j].type != I_FUNCTION; j++) {
                        Inst *si = &all_insts[j];
                        if (si->type == I_DEC)
                            var_offset_sized(si->label, si->size);
                        else {
                            if (si->z[0] && !is_imm(si->z)) var_offset(si->z);
                            if (si->x[0] && !is_imm(si->x)) var_offset(si->x);
                            if (si->y[0] && !is_imm(si->y)) var_offset(si->y);
                        }
                    }
                }
                reset_vars();
                reset_regs();
                param_counter = 0;
                {
                    int j;
                    for (j = start + 1; j < num_insts && all_insts[j].type != I_FUNCTION; j++) {
                        Inst *si = &all_insts[j];
                        if (si->type == I_DEC)
                            var_offset_sized(si->label, si->size);
                        else {
                            if (si->z[0] && !is_imm(si->z)) var_offset(si->z);
                            if (si->x[0] && !is_imm(si->x)) var_offset(si->x);
                            if (si->y[0] && !is_imm(si->y)) var_offset(si->y);
                        }
                    }
                }
            }

            emit_basic_block(block, blen);
            start = i;
        }
    }
}

/* ===================== Public API ===================== */

void generateMIPS(const char *irPath, const char *mipsPath) {
    read_ir(irPath);
    out = fopen(mipsPath, "w");
    if (!out) { perror(mipsPath); exit(1); }

    p("# MIPS32 assembly — generated from %s\n", irPath);
    p(".text\n");

    /* Library: write(int) */
    p("# === library: write ===\n");
    p(".globl write\n");
    p("write:\n");
    p("    li     $v0, 1\n");
    p("    syscall\n");
    p("    li     $a0, 10\n");
    p("    li     $v0, 11\n");
    p("    syscall\n");
    p("    move   $v0, $0\n");
    p("    jr     $ra\n");
    p("    nop\n");

    /* Library: read() */
    p("\n# === library: read ===\n");
    p(".globl read\n");
    p("read:\n");
    p("    li     $v0, 5\n");
    p("    syscall\n");
    p("    jr     $ra\n");
    p("    nop\n");

    /* Translate IR */
    reset_vars();
    reset_regs();
    param_counter = 0;
    translate_all();

    /* Exit */
    p("\n    li     $v0, 10\n");
    p("    syscall\n");

    fclose(out);
    printf("Generated MIPS: %s\n", mipsPath);
}