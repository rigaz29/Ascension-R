# White Kratos in the Sparta illusion: the counts that come too late (2026-12-21)

#45 and #88: in chapter 16's illusion (Kratos greeted as a general of Sparta) he is drawn in one pale yellow, with no
skin, from the door to the end of the cinematic.

## Why

The title draws two whole copies of Kratos in one place: the one to be seen, and one in the glow of the restore
material (its output has attribute 20, as the decay's). Both go through EDGE, mesh by mesh, and each mesh has an RSX
occlusion report of its own (descriptor word 22). The job reads the report first and draws nothing when the count is 0.
In a frame of the close-up every mesh of the second copy counts 0 and the first copy's meshes thousands, so the RSX
never shows the second.

Here the job reads the report within a millisecond of its GET_REPORT, and the count comes from the GPU a frame or two
later (~31 ms). Until then the report says "visible", which is the safe answer for a mesh that is only drawn for
nothing. For the second copy it is the wrong one: drawn over the first every frame, it is what one sees.

Having the FIFO wait for the counts is no way out: it hung the GPU when it was tried (GCM_ZPASS_SYNC, 2026-11-02).

## What changed

- `native/spu_edge_copy.c`, at the start of each EDGE job: a lit skinned job with a report and attribute 20 hands the
  report over with its mesh (the vertex stream's address) and its shape (a hash of the stream's size and first 512
  bytes, the same for the two copies).
- `cellGcm_zpass_expect` (ps3recomp, `libs/video/cellGcmSys.c`) keeps the counts by mesh. A report whose count is still
  out reads 0 when the mesh had counts in the last 4 flips, was not seen in the last 2, and another copy of the shape
  was seen in the last 4. Seen is two counts running that are not 0: the second copy has a lone one now and then (17
  frames of 683, one piece each), and taking those at their word showed a yellow piece for three frames. Otherwise the
  report stays "visible".

So a mesh is only left out while another copy of it is seen: a late or wrong count can cost a copy, not the character.
`GOWA_EDGE_COPY=0` turns it off.

## What did not work

All on the same replay of the scene:

| rule | Kratos | the rest |
|---|---|---|
| every report's last counts | right | a mesh coming into view would be a frame or two late, anywhere in the game |
| a mesh drawn before without a report is a base, the one with a report a layer on it | right | not so: the job without one is the depth or shadow pass, and the rule was the first one again |
| the same, with only a lit job as the base | yellow | the two copies have vertex streams of their own |
| every such job left out | - | characters go missing: for most the job with the report is the only lit one |

## Checked

- The scene, 90 pictures over 18 s: Kratos right in all of them; with `GOWA_EDGE_COPY=0` yellow in all that show him.
- The parasites' fight: no job there has such a report, so nothing is left out. The check costs 65 cycles a job, 0.15%
  of one core.
- At the Default cap only. Unlocked was not tried in this scene. (It was not right there: 2026-12-22-white-kratos-unlocked.md.)

In about 1 picture of 20 something in the scene (the carpet, the general's cloak, a pillar) has another texture for a
moment. That is there with the copies' check on and off alike, and is not looked into here.
