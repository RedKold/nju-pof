#ifndef CODEGEN_H
#define CODEGEN_H

/**
 * codegen.h - MIPS32 target code generation interface.
 *
 * Reads the intermediate-representation (IR) file produced by
 * translateProgram and emits a MIPS32 assembly file.
 *
 * Strategy: "all-stack" (spill-all). Every variable and temporary
 * lives on the stack.  Two scratch registers ($t0, $t1) suffice for
 * all operations.  This avoids the need for liveness analysis while
 * producing correct (if not optimal) code.
 */

/**
 * Generate a MIPS32 assembly file from an IR file.
 *
 * @param irFilename   Path to the input IR file.
 * @param mipsFilename Path where the .s output should be written.
 */
void generateMIPS(const char *irFilename, const char *mipsFilename);

#endif /* CODEGEN_H */