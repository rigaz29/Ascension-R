# Kratos's white eyes at the door of the Sparta hall (#88)

Reported on 0.6.0: at the very start of the cinematic, when Kratos opens the door, his eyes are white. They are his own
from the next shot on. It happens here too, in every picture of that shot.

The note 2026-12-24-light-shafts-and-eyes.md has the rule that leaves out the eyes of the glowing copy: a mesh that was
not seen for 32 counts goes with its nearest neighbour, if that is a part of a known copy no more than 64 KB away. In
later shots the neighbour is a fifth small mesh, 0x2EC0 from the eyes. At the door the first copy's counterpart of it is
nearly always hidden (5 counts of 147), so the second copy's is not known as such, and the next part that is known lies
0x27840 away. The rule never applied in this shot, and waiting longer would not have helped.

## A better sign

Both copies are loaded alike, so every part of one lies as far from its counterpart as the next. In a trace of this shot
44 pairs of the same shape are 0x1DB900 apart, and so are the four eyes, whose shape does not tell. No other two meshes
were at that distance.

So the pairs that do have the same shape now teach the distance (8 counts that agree, all in one frame here), and a mesh
that is not seen while the one at that distance is seen is left out like any other part of the copy
(`gcm_zx_other_seen` in cellGcmSys.c). The old rule stays for three skinned parts that lie elsewhere.

## Checked

- The door shot, pictures 0.07 s apart, 2x, FOV 140%: white eyes in all pictures before, in none after.
- The rest of the cinematic up to the talk after the embrace: nothing white.
- Meshes left out whose own next count was not 0, so wrongly: 0 of 143 by the new rule (5 of 69,403 by the older ones),
  from the way to the hall to the embrace, with rows of soldiers of one model in view.
- `tests/gcm_reports` in ps3recomp: an eye goes with its copy, its counterpart and a mesh 16 bytes off do not.

## What is left

- For about 0.1 s, while the door uncovers him and the picture is still fading in, parts of the glowing copy show. Both
  copies are uncovered in the same frame, and the counts that tell them apart come two or three frames later.
- The report also has a white dot of one pixel in the corner of an eye for less than half a second, and a white patch on
  his belly after the embrace, seen once. Neither was seen here. DLSS, which the report uses, was not tried.
