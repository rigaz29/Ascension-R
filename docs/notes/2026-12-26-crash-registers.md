# Two crashes that were not the port's, and registers in the crash lines (2026-12-26)

RecompLauncher's reports 1670 and 1777, both of 0.4.5 on one PC (RTX 5080 Laptop GPU), after 14 and 30 minutes of play.
Both on the render thread in `rf_prepass`, read against 0.4.5's map:

    0xC0000005 at +0x241DBB, writing 0x49E2A80F658     call srv_write
    0xC0000005 at +0x24D5A1, writing 0x4CE2A0FF358     push rdi, srv_write's second instruction

- Both store to the stack and nothing else. In the second, the `push rsi` before it had just stored 8 bytes higher, in
  the same page.
- Windows puts stacks below 0x100'00000000: the high half was 0x09 to 0xF8 in 25 processes here. Without bit 42 the two
  addresses are 0x9E'2A80F658 and 0xCE'2A0FF358, where a stack would be. It is the same bit in both.
- A small program tried what could end so. rsp itself wrong, or the stack's page made read-only: Windows cannot hand
  the exception over, and the process ends with no crash lines. An address with bit 42 set and rsp right: the lines
  come, of the same form as the reports'. The walk in both reports also went through rsp, up to kernel32.

So the store went to an address the registers did not give: most likely an unstable CPU. Nothing in the port was changed
for it, and which CPU it was the reports do not say.

`crash_report` now writes, after the stack, the sixteen registers, the thread's stack range, and the CPU's name,
signature and microcode. With rsp there, a case like this shows from the report alone.
