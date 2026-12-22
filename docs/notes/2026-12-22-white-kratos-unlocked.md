# White Kratos again, Unlocked: the readers that come before their reports (2026-12-22)

#88 after 0.4.5: much better, not gone. The reporter plays Unlocked at 2x internal resolution, shadows 4x and FOV 140%.
The first fix (2026-12-21-late-occlusion-copies.md) had been tried at the Default cap only. With the reporter's
settings the released rule shows a yellow Kratos, whole or in pieces, in five places of the illusion: the door, the
legs after it, the greeting, the window (all of him, for two seconds) and the carpet.

## Why

At that load the EDGE job often reads its occlusion report before the FIFO walker has reached the GET_REPORT of the same
frame. The report then holds the title's own marks: 0xFFFFFFFF as the count, and not 0 in the word after it. Three
things went wrong with that:

- The title moves its reports around: one mesh used hundreds of addresses. The last report at the address belonged to
  another object, and its count, still on the way, was put down to the mesh. The second copy "was seen" that way.
- A read before the GET_REPORT was not covered by the rule at all.
- The job draws nothing only if the count is 0 and the word after it is 0 as well. A 0 written as the count alone
  changed nothing.

With the counts put down to the right mesh, the second copy's are 0 in 43,113 of 43,166.

## What changed

`cellGcm_zpass_expect` (ps3recomp, `libs/video/cellGcmSys.c`):

- A read before the GET_REPORT goes with the address's next report, if that comes within a flip.
- The rule covers it, and writes 0 to both words.
- A mesh with 30 counts of 0 while another copy was seen is known as the copy to be left out, and stays out until it is
  seen itself (two counts running). Before that it came through for some frames after each cut.
- A count is good for 8 flips, not 4: 31 ms are 4 flips at 120 a second.

## Checked

- The scene with the reporter's settings (FSR 3 in place of DLSS): 184 pictures, and 99 close together around the door.
  One small piece at the thigh is yellow in two pictures running, about 0.2 s after the cut from the door.
- At the Default cap, 149 pictures: Kratos never yellow.
- The parasites' fight, Unlocked: looks as before, no gaps in the sound.
- `tests/gcm_reports` in ps3recomp has the order of events; the old code fails three of its checks.

Not tried: DLSS, and other scenes with the restore or decay material.

The wrong texture for a moment on the carpet, the cloak or a pillar is still there at the Default cap, and is something
else.
