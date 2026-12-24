# The Grotto's frame rate: three causes (2026-12-24)

Issues #27 and #100: in chapter 15 the swim and the cave after it fall to 19-22 fps on an RTX 5060 at render scale 1.5,
shadows 2x and a field of view of 140%. Played here with those settings (i5-12400F, RX 6700 XT, Unlocked). The numbers below are that session's input played again from the
checkpoint before the water, without the game's measuring switches: `VTX_STATS=1`, on in the first runs of the day, goes
through every index drawn and took over a third of the cave's frame rate (18-19 fps with it, 29-37 without), more of it the
more is drawn. Numbers taken with it make anything that draws less look better than it is.

## 1. The field of view's check, 0.5 ms a call

With `graphics.fov` not at 100%, `gowa_in_play` runs for each perspective camera of a frame. It looks Kratos up, and
`is_there` (port/cheats.cpp) asked VirtualQuery whether the addresses hold memory. VirtualQuery goes through all of the
region after the address: 0.52 ms over 240 MB, three times a call. `is_there` now reads a byte with ReadProcessMemory,
0.25 us, which fails the same way where there is nothing.

The first pool of the swim at 140%: 47 fps before, 84-92 after. This was in every scene at such a field of view.

## 2. The lit vertexes' room

The vertex pass lights into `vp_lit`, 40 MB a batch. In the cave that was full, and what found no room was lit by the
CPU: 8,000 segments a second. With this and the check above the cave is at 29-37 fps, 16-25 before.

A batch that finds its half full now has the next one start with a larger buffer (`vpass_grow`, up to 2 x 160 MB, not
when the video memory's budget would not hold it). In the cave it goes to 2 x 64 MB, once. `VTX_LIT_MB` keeps it at a size.

## 3. Hidden meshes: `graphics.skip_hidden`, off by default

In the cave 85-95% of the occlusion counts are 0, about 1,700 a frame, and few are back when the EDGE jobs read them. The
report says "visible" until then, so the jobs work out, light and draw the hidden meshes: the GPU has 10 ms of work in a
frame of 27 to 34. With the option a report whose count is still out reads 0 when the mesh's last counts were all 0
(`cellGcm_zpass_hidden`), in play only and not for 8 flips after the view cuts (port/photo_camera.cpp).

At first a piece of a wall or a vine was missing now and then, in a still view too. Not counts that reached the wrong
mesh, as this note had it (the title writes one count into eight reports, so the same number for several meshes is
right), but two other things:

- **The rule changed its own answer.** The same meshes were seen a few flips after they were left out, again and again.
  The likely reason (inferred, no capture of it): a mesh left out is not in the depth its shape is counted against, so
  some shapes count 0 while the mesh is drawn and not 0 once it is not. A mesh that is seen after it was left out is now drawn for 256 flips, twice as long each time after that, up to 4,096.
- **The 0 written for one mesh was read as a count by the next** with the same report, 5,000 times a second. Such a
  reader is now judged by its own counts, and gets the title's words back when it is to be drawn.

One still view of the cave, the rules in turn every 10 s:

| | off | first rule | now |
|---|---|---|---|
| fps | 40 | 44 | 43 |
| meshes seen after they were left out, in 5 s | - | about 130 | about 8 |
| pictures with a hole | 0 of 23 | 1 of 17 | 0 of 21 |

Along the route the cave goes from 37/32/29 to 41/37/33 fps (10 s each), the first pool stays the same. It is still off by
default: what comes into view from behind something is drawn a frame or two late, and it was tried in this level only.

## 4. Where the rest of the time goes

Sampled in the cave with the option off: the three EDGE queues (w14-16) are busy 94-95% of the time each, w12 93%, and
the main thread waits for them. In EDGE nothing stands out: a third is the title's own code, a fifth the SPU runtime's
channels and transfers, the rest is spread over the native kernels, 2-4% each. Nothing like the check of section 1 is left.

## Not tried

An NVIDIA or Intel GPU, and `skip_hidden` in other levels.
