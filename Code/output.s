# MIPS32 assembly — generated from output.ir
.text
# === library: write ===
.globl write
write:
    li     $v0, 1
    syscall
    li     $a0, 10
    li     $v0, 11
    syscall
    move   $v0, $0
    jr     $ra
    nop

# === library: read ===
.globl read
read:
    li     $v0, 5
    syscall
    jr     $ra
    nop

# === hanoi ===
.globl hanoi
hanoi:
    addiu  $sp, $sp, -140
    sw     $ra, 136($sp)
    sw     $fp, 132($sp)
    addiu  $fp, $sp, 140
    move   $t1, $a0
    move   $t2, $a1
    move   $t3, $a2
    move   $t4, $a3
    move   $t5, $t1
    sw     $t1, -12($fp)
    li     $t1, 1
    sw     $t5, -28($fp)
    sw     $t1, -32($fp)
    sw     $t2, -16($fp)
    sw     $t3, -20($fp)
    sw     $t4, -24($fp)
    beq    $t5, $t1, label1
    nop
    j      label2
    nop
label1:
    lw     $t1, -16($fp)
    move   $t2, $t1
    li     $t1, 1000000
    mul    $t3, $t2, $t1
    sw     $t2, -36($fp)
    sw     $t1, -40($fp)
    lw     $t1, -24($fp)
    move   $t2, $t1
    add    $t1, $t3, $t2
    sw     $t3, -44($fp)
    sw     $t2, -48($fp)
    move   $a0, $t1
    move   $a0, $t1
    jal    write
    nop
    move   $t2, $t1
    sw     $t1, -52($fp)
    sw     $t2, -56($fp)
    j      label3
    nop
label2:
    lw     $t1, -12($fp)
    move   $t2, $t1
    li     $t3, 1
    sub    $t4, $t2, $t3
    sw     $t2, -60($fp)
    sw     $t3, -64($fp)
    lw     $t2, -16($fp)
    move   $t3, $t2
    lw     $t5, -24($fp)
    move   $t6, $t5
    lw     $t7, -20($fp)
    move   $t8, $t7
    move   $a0, $t4
    move   $a1, $t3
    move   $a2, $t6
    move   $a3, $t8
    sw     $t3, -72($fp)
    sw     $t4, -68($fp)
    sw     $t6, -76($fp)
    sw     $t8, -80($fp)
    jal    hanoi
    nop
    move   $t1, $v0
    lw     $t2, -16($fp)
    move   $t3, $t2
    li     $t4, 1000000
    mul    $t5, $t3, $t4
    sw     $t3, -88($fp)
    sw     $t4, -92($fp)
    lw     $t3, -24($fp)
    move   $t4, $t3
    add    $t6, $t5, $t4
    sw     $t5, -96($fp)
    sw     $t4, -100($fp)
    move   $a0, $t6
    move   $a0, $t6
    jal    write
    nop
    move   $t4, $t6
    sw     $t6, -104($fp)
    lw     $t5, -12($fp)
    move   $t6, $t5
    li     $t5, 1
    sub    $t7, $t6, $t5
    sw     $t6, -112($fp)
    sw     $t5, -116($fp)
    lw     $t5, -20($fp)
    move   $t6, $t5
    move   $t5, $t2
    move   $t2, $t3
    move   $a0, $t7
    move   $a1, $t6
    move   $a2, $t5
    move   $a3, $t2
    sw     $t1, -84($fp)
    sw     $t2, -132($fp)
    sw     $t4, -108($fp)
    sw     $t5, -128($fp)
    sw     $t6, -124($fp)
    sw     $t7, -120($fp)
    jal    hanoi
    nop
    move   $t1, $v0
    sw     $t1, -136($fp)
label3:
    li     $t1, 0
    move   $v0, $t1
    sw     $t1, -140($fp)
    move   $sp, $fp
    lw     $ra, -4($sp)
    lw     $fp, -8($sp)
    jr     $ra
    nop

# === main ===
.globl main
main:
    addiu  $sp, $sp, -40
    sw     $ra, 36($sp)
    sw     $fp, 32($sp)
    addiu  $fp, $sp, 40
    li     $t1, 3
    move   $t2, $t1
    sw     $t1, -16($fp)
    move   $t1, $t2
    sw     $t2, -12($fp)
    li     $t2, 1
    li     $t3, 2
    li     $t4, 3
    move   $a0, $t1
    move   $a1, $t2
    move   $a2, $t3
    move   $a3, $t4
    sw     $t1, -20($fp)
    sw     $t2, -24($fp)
    sw     $t3, -28($fp)
    sw     $t4, -32($fp)
    jal    hanoi
    nop
    move   $t1, $v0
    li     $t2, 0
    move   $v0, $t2
    sw     $t1, -36($fp)
    sw     $t2, -40($fp)
    move   $sp, $fp
    lw     $ra, -4($sp)
    lw     $fp, -8($sp)
    jr     $ra
    nop

    li     $v0, 10
    syscall
