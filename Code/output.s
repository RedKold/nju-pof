# MIPS32 assembly generated from IR
# File: output.ir

.text

# === function main ===
.globl main
main:
    addiu  $sp, $sp, -24
    li     $t0, 42
    sw    $t0, 8($sp)
    lw     $t0, 8($sp)
    sw    $t0, 0($sp)
    lw     $t0, 8($sp)
    sw    $t0, 0($sp)
    lw     $t0, 0($sp)
    sw    $t0, 12($sp)
    lw    $t0, 12($sp)
    move   $a0, $t0
    li     $v0, 1
    syscall
    li     $a0, 10
    li     $v0, 11
    syscall
    lw     $t0, 12($sp)
    sw    $t0, 0($sp)
    li     $t0, 0
    sw    $t0, 0($sp)
    lw     $v0, -1($sp)
    addiu  $sp, $sp, 24
    jr     $ra
    nop

# --- program exit ---
    li     $v0, 10
    syscall
