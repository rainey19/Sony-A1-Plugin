/* Lens message recorder: the unused RX tail after the Stage 1 handler and the lens-tc routine. */
OUTPUT_FORMAT("elf32-littlearm")
ENTRY(rec_rx)
PROVIDE(rx_continue = 0x00941B6D);

SECTIONS
{
    . = 0x00F41F88;
    .text : { *(.text) }
    ASSERT(. <= 0x00F42000, "recorder does not fit")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment*) *(.note*) }
}
