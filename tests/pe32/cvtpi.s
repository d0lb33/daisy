# Memory and MMX forms must agree. CVTPI2PS preserves both upper lanes.
.text
.globl _entry
_entry:
    movl $42, %eax
    movq pair, %mm0
    movups seed, %xmm0
    movaps %xmm0, %xmm1
    cvtpi2ps pair, %xmm0
    cvtpi2ps %mm0, %xmm1
    pcmpeqd singles, %xmm0
    pcmpeqd singles, %xmm1
    pand %xmm1, %xmm0
    pmovmskb %xmm0, %ecx
    cmpl $65535, %ecx
    jne done
    cvtpi2pd pair, %xmm0
    cvtpi2pd %mm0, %xmm1
    pcmpeqd doubles, %xmm0
    pcmpeqd doubles, %xmm1
    pand %xmm1, %xmm0
    pmovmskb %xmm0, %ecx
    cmpl $65535, %ecx
    jne done
    movl $123, %eax
done:
    emms
    ret
.data
.p2align 4
seed:    .long 0, 0, 123, 456
singles: .float -7.0, 42.0
         .long 123, 456
doubles: .double -7.0, 42.0
pair:    .long -7, 42
