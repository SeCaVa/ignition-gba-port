ENTRY(_start)
MEMORY {
  rom (rx) : ORIGIN = 0x08000000, LENGTH = 32M
  fast (rwx) : ORIGIN = 0x03000000, LENGTH = 28K
  scene (rw) : ORIGIN = 0x02008000, LENGTH = 36K
  ram (rw) : ORIGIN = 0x02011000, LENGTH = 188K
}
SECTIONS {
  .boot : { KEEP(*(.boot)) } > rom
  .tracks : { KEEP(*(.tracks)) } > rom
  .romcode : { *(.romcode*) *(.text.length .text.tangent*) *(.rodata.str*) *(.rodata.names.* .rodata.ink_table .rodata.dims.*)
    *(.rodata.inverse.* .rodata.place_points .rodata.gearing .rodata.grip_by_class .rodata.gain.* .rodata.radius.* .rodata.vehicle_radius .rodata.vehicle_zoom .rodata.vehicle_shade)
    *(.rodata.small_inv)
    . = ALIGN(4); } > rom
  .ARM.exidx : { *(.ARM.exidx*) } > rom
  /* Fixed-source DMA fills must read from RAM, even for constants. */
  .text : { _fast = .; *(.text*) *(.rodata*) *(.iwram) . = ALIGN(4); _endfast = .; } > fast AT> rom
  _code = LOADADDR(.text);
  .data : { _data = .; *(.data*) . = ALIGN(4); _enddata = .; } > ram AT> rom
  _load = LOADADDR(.data);
  .scene (NOLOAD) : { *(.scene) } > scene
  .bss (NOLOAD) : { _bss = .; *(.bss*) *(COMMON) . = ALIGN(4); _endbss = .; } > ram
}
