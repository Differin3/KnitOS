.text
.globl setjmp
.type setjmp,@function
setjmp:
    mov 4(%esp), %eax
    mov %ebx, 0(%eax)
    mov %esi, 4(%eax)
    mov %edi, 8(%eax)
    mov %ebp, 12(%eax)
    mov %esp, 16(%eax)
    mov (%esp), %ecx
    mov %ecx, 20(%eax)
    xor %eax, %eax
    ret
.globl longjmp
.type longjmp,@function
longjmp:
    mov 4(%esp), %eax
    mov 8(%esp), %edx
    mov 0(%eax), %ebx
    mov 4(%eax), %esi
    mov 8(%eax), %edi
    mov 12(%eax), %ebp
    mov 16(%eax), %esp
    mov 20(%eax), %ecx
    mov %edx, %eax
    test %eax, %eax
    jne 1f
    inc %eax
1:  jmp *%ecx
