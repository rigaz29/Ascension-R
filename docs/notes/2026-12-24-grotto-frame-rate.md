# The Grotto's frame rate: three causes (2026-12-24)

Issues #27 and #100: in chapter 15 the swim and the cave after it fall to 19-22 fps on an RTX 5060 at render scale 1.5,
shadows 2x and a field of view of 140%. Played here with those settings (i5-12400F, RX 6700 XT, Unlocked): 11-13 fps at
the worst in the cave. The numbers below are that session's input played again from the checkpoint before the water.

## 1. The field of view's check, 0.5 ms a call

With `graphics.fov` not at 100%, `gowa_in_play` runs for each perspective camera of a frame. It looks Kratos up, and
`is_there` (port/cheats.cpp) asked VirtualQuery whether the addresses hold memory. VirtualQuery goes through all of the
region after the address: 0.52 ms over 240 MB, three times a call. `is_there` now reads a byte with ReadProcessMemory,
0.25 us, which fails the same way where there is nothing.

The first pool of the swim at 140%: 45-50 fps before, 75-92 after. This was in every scene at such a field of view.

## 2. The lit vertexes' room

The vertex pass lights into `vp_lit`, 40 MB a batch. In the cave that was full, and what found no room was lit by the
CPU: 8,000 segments a second. With room enough the cave's worst was 16-19 fps in place of 11-13.

A batch that finds its half full now has the next one start with a larger buffer (`vpass_grow`, up to 2 x 160 MB, not
when the video memory's budget would not hold it). In the cave it goes to 2 x 64 MB, once. `VTX_LIT_MB` keeps it at a size.

## 3. Hidden meshes: `graphics.skip_hidden`, off by default

In the cave 85-95% of the occlusion counts are 0, about 1,700 a frame, and few are back when the EDGE jobs read them. The
report says "visible" until then, so the jobs work out, light and draw the hidden meshes: the GPU has 10 ms of work in a
frame of 60. With the option a report whose count is still out reads 0 when the mesh's last counts were all 0
(`cellGcm_zpass_hidden`), in play only and not for 8 flips after the view cuts (port/photo_camera.cpp). The cave: 18-19
to 24-29 fps, both with the two changes above.

It is off because the picture is not right with it: in a still view of the cave a piece of a wall or a vine is missing
in about one picture of 20, and never with it off (59 pictures). Large meshes left out turn up with a large count some
frames later, and the same few counts (3370, 5530, 7220, 8290) come up for different meshes: a count seems to reach the
wrong mesh at times. Not found why. What did not help:

- counts that never came taken for "seen" (there were none);
- several readers to a report;
- leaving out the jobs that read before the GET_REPORT: the same frame rate, and more large meshes wrongly left out;
- more counts of 0 before a mesh is left out: some had been unseen for over 100 flips.

## Not tried

An NVIDIA or Intel GPU, and `skip_hidden` in other levels.
