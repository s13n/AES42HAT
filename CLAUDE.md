# AES42HAT: guidance for Claude

## Firmware (`fw/src`): order of class and struct members

The controller is a Cortex-M0+. Its load and store instructions with an immediate
offset only reach the first 32 bytes of an object for bytes, 64 bytes for
halfwords and 128 bytes for words. Members further away cost extra instructions.
So when writing a class or struct, or adding members to one, order them like this:

1. bytes and bools, the most used first
2. halfwords
3. words, pointers and references
4. small arrays
5. large arrays, buffers and large nested objects

Putting scalars before arrays matters more than sorting strictly by size.

- Base classes come first and use up part of the range: 4 bytes per vtable
  pointer, 8 bytes each for `arm::Interrupt` and `Handler`.
- Keep the constructor's initializer list in the order of the members, and make
  sure that no initializer relies on a member that is initialized later.
- Don't reorder where the layout is fixed: hardware registers, DMA descriptors and
  the data they transfer, data formats, and structs with positional aggregate
  initialization. Keep `alignas` as it is.
- Many existing classes don't follow this order yet. Put new members in the right
  place, but don't reorder a whole class unless asked to.
- When reordering to save space, compare the code size before and after with `-Os`:
  not every plausible order helps.
