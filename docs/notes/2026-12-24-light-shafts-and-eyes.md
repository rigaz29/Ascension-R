# The Sparta illusion again: the light behind the king, Kratos's eyes, the field of view (2026-12-24)

Three things in the cinematic of chapter 16, two reported after 0.5.0.

## The light behind the king blinks (#99)

The light is a shaft (fxGodRays). Each frame the title draws a square of 64 x 64 at its source, counted by an occlusion
report, and two frames later reads the count to set how bright the shaft is: 4096 is all of it, 0 has it not drawn.
On the console the count is there by then.

Here it nearly always is not. Of 815 reads of this shaft 687 came before the count, and the report says 0xFFFF until
then ("visible", the right answer for a mesh). So the shaft was drawn at its full brightness whatever hid the source,
and in the parts of the scene where the true count is 0 it went out for a frame each time a count did come in time.

Now the counts are kept by shaft as they come (`cellGcm_zpass_watch`, ps3recomp `libs/video/cellGcmSys.c`): the hook at
`0x0036C7F8` says whose report it is, the one at `0x0036C014` hands the title the last count of the same shaft
(`port/god_rays.cpp`). It is a few frames old, and it is never another object's: the reports' addresses go round.

This is every shaft in the game, not only this one: a shaft whose source goes behind something now dims, as it does on
the console, where it stayed bright before.

## Kratos's eyes glow (#88)

The rule for the second copy of Kratos (note 2026-12-22-white-kratos-unlocked.md) asked only about skinned meshes, and
left a mesh out only if another of the same shape was seen. Two kinds of parts fell through:

- the four meshes of the eyes hang on a bone and are not skinned,
- three skinned ones have other vertex data than their counterparts in the first copy.

The counts of all seven are 0 (two of the eyes were seen for a moment at the start). A mesh with 32 counts of 0 running
now looks for its nearest neighbour by the address of its vertex stream, as a
model's streams lie one after another. If that is a part of a known copy, no more than 64 KB away, it is left out with
it, until it is seen itself. The eyes lie 0x2EC0 to 0x8640 from the copy's parts and 0x27840 or more from any mesh that
was seen. Meshes that are not skinned are never matched by shape, since such things stand in many places.

## The field of view in this cinematic

Not in a release: since the photo camera (note 2026-12-23-photo-camera.md) `gowa_in_play` took this cinematic for play,
because it does not drive Kratos the way others do (`+0x254` is 0), and the field of view setting widened it. What it
does do is let go of the ground under him (`+0x143C`) and of his limbs' animation (`+0x18C8`): both are 0 from the
start of the cinematic, and both are set in the rooms with a camera of their own (the hallway of chapter 2, Hecatonchires
past the first door), in the fight with the Fury and in the open.

## Checked

- The cinematic with the settings of the report (Unlocked, 2x, shadows 4x), FOV 140%, 480 pictures 0.1 s apart: the light
  is steady at the balcony, Kratos's eyes are his own in every picture, and the framing is the title's.
- Forcing the four meshes of the eyes out by hand gives the same eyes, so nothing else draws the glow.
- `tests/gcm_reports` in ps3recomp has the parts without another and the counts kept by shaft.
- The hallway of chapter 2 with its own camera, FOV 140%: still play, factor 1.40.
- The parasites' fight: nothing missing in the pictures, no gaps in the sound.

Not tried: DLSS, and a real console beside it.
