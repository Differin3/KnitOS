ENTRY(_start)

SECTIONS
{
    . = 0x800000;

    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    /* W^X: код/rodata живут в PDE 2 (RX), данные — в отдельном 4-МБ PDE 3 (RW).
       Пользовательский CS ограничен 12 МиБ, поэтому данные и стек
       неисполняемы; код помечен read-only на уровне PDE. */
    . = ALIGN(0x400000);
    .data : { *(.data*) }
    .bss : { *(.bss*) }
}