; Bignum multiply-accumulate for mbedTLS on the SH3 (pm_mbedtls_config.h):
;   for i < n: c:d[i] = s[i] * b + d[i] + c, returns c.
; SHCL's calls: d, s, n, b in R4 to R7, c at @(16,R15), the result in R0.
; R0 to R7 are free to use.

    .export  _pm_sh_mla

    .section .text, code, align=4

_pm_sh_mla:    .entry
    mov.l    @(16,R15),R3
    .prolog
    tst      R6,R6
    bt       done
    mov      #0,R2
; T is 0 here and at each pass: the high word never carries out.
loop:
    mov.l    @R5+,R1
    dmulu.l  R1,R7
    mov.l    @R4,R0
    sts      MACL,R1
    addc     R3,R1
    sts      MACH,R3
    addc     R2,R3
    addc     R0,R1
    addc     R2,R3
    mov.l    R1,@R4
    dt       R6
    bf/s     loop
    add      #4,R4
done:
    rts
    mov      R3,R0
    .endf

    .end
