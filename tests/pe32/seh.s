# A PE32 registration record is a link and a handler. Raise once from
# inside the handler, then leave the outer handler via the catching frame.
.text
.globl _entry
_entry:
    pushl $handler
    pushl %fs:0
    movl %esp, %fs:0
    pushl $0
    pushl $0
    pushl $0
    pushl $0xe0000001
    calll _RaiseException@16
    # A normal return from the outer RaiseException means the catch failed.
    movl $41, %eax
cleanup:
    popl %fs:0
    addl $4, %esp
    ret

handler:
    movl 4(%esp), %eax
    movl 8(%esp), %edx
    movl %fs:0, %ecx
    cmpl %edx, %ecx
    je resume
    cmpl $0xe0000002, (%eax)
    je nested
    # The dispatcher's marker must point to our registration.
    cmpl %edx, (%ecx)
    jne resume
    pushl %ecx
    pushl $0
    pushl $0
    pushl $0
    pushl $0xe0000002
    calll _RaiseException@16
    popl %ecx
    cmpl %ecx, %fs:0
    jne resume
    cmpl $1, seen
    jne resume
    # Transfer control to the catch. Its ret belongs to the entry point.
    movl 8(%esp), %esp
    movl $123, %eax
    jmp cleanup
nested:
    # Both markers must be present, ahead of the same registration.
    movl (%ecx), %ecx
    cmpl %edx, %ecx
    je resume
    cmpl %edx, (%ecx)
    jne resume
    incl seen
resume:
    xorl %eax, %eax
    ret

.data
seen: .long 0
