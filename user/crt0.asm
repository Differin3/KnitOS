BITS 32
section .text
global _start
extern main
extern exit

; Стандартная точка входа user-программы: читает argc/argv/envp с исходного
; стека (их формирует ядро), вызывает main(argc, argv, envp), затем exit(ret).
_start:
    mov eax, [esp]          ; argc
    lea ebx, [esp + 4]      ; argv
    lea ecx, [ebx + eax*4 + 4] ; envp за завершающим NULL массива argv
    push ecx                ; 3-й аргумент
    push ebx                ; 2-й аргумент
    push eax                ; 1-й аргумент
    call main
    add esp, 12
    push eax                ; код возврата
    call exit
    hlt
