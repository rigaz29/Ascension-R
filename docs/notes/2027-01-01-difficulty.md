# What the difficulty changes

Read from the code and from the title's memory in the first level, and tried on the parasites' fight by writing the difficulty
while the game ran. The difficulty is a halfword at `0x83AC06` (0 Easy, 1 Normal, 2 Hard, 3 Titan), read by `func_002446DC`, which
answers Normal in multiplayer. 30 places ask it.

## The table

The word at `0x83AC2C` points at the game's tuning data; `+0x184` there is a table of `+0x188` (4) rows of 36 bytes. The first word
of a row points at ten more floats.

| where | Easy | Normal | Hard | Titan | what it scales | read by |
|---|---|---|---|---|---|---|
| sub `+0x00` | 2 | 1 | 1 | 0.75 | what Kratos's hits take | `goPlayer` slot `0x20` |
| sub `+0x04` | 0.5 | 1 | 2.5 | 5 | what hits on Kratos take | slot `0x28` |
| sub `+0x08` | 1 | 1 | 1 | 1 | not looked for | |
| sub `+0x0C`, `+0x10` | 1 | 1 | 1 | 1 | Kratos's most health, most magic | `tHealthMeter`, `tMagicMeterPlayer` slot `0x28` |
| sub `+0x14` | 1 | 1 | 1 | 1 | slot `0x2C` of `goPlayer`, not followed | |
| sub `+0x18`, `+0x1C`, `+0x20` | 1.5 | 1 | 0.75 | 0.25 | health, magic and rage orbs | `func_001817F0` |
| sub `+0x24` | 1.5 | 1 | 1 | 0.75 | red orbs | the same |
| row `+0x04` | 0.75 | 1 | 1 | 1 | what magic costs | `func_00249130` |
| row `+0x08` | 0.75 | 1 | 1 | 1 | how fast rage runs out | `tGodMode` |
| row `+0x0C` | 0.75 | 1 | 1 | 1 | how fast the stick-turning struggle falls back | `func_001A0080` |
| row `+0x10` | 0.75 | 1 | 2 | 3 | how many may attack Kratos at once | `tAttackedByAIFightSystem` |
| row `+0x14`, `+0x18` | 0.75 | 1 | 2 | 3 | how many attacks of each of two kinds may run at once: 10 and 4, an attack has its cost in each | the same, asked by `func_00055520` |
| row `+0x1C` | 2 | 1 | 0.5 | 0 | an attack's wait before the enemy may use it, or attack, again | `func_0005063C`, `func_0005C888` |
| row `+0x20` | 1 | 1 | 0.5 | 0 | a wait in the enemy's own definition (`+0x74`, `+0x78`) before it goes for Kratos | `func_00055520` |

Attacking at once is a sum: each enemy has a cost at `+0x220` of its definition (a parasite 1, the others in that level 4) and
Kratos a limit of 12 at `+0x222`. Of those that cost 4 that is 2 on Easy, 3 on Normal, 6 on Hard and 9 on Titan, never above 15.

## Outside the table

- The tutorial's messages (`func_00037C24`, `func_00037D8C`) do not come on Titan.
- On Normal and Hard only, every fifth death (`+0xA0` of the tuning data) opens another death page (`func_000A14FC`), most likely
  the one that offers an easier game. Not seen.
- A move can be kept to some difficulties by a mask at `+0x4C` (`func_0014DCA8`), and an enemy's behaviour tree can have a branch
  for each (`func_0005C710`). In the first level neither is used: all of about 10,400 moves have every bit set, and no such
  branch was found. Other levels were not looked at.
- No level's script asks for the difficulty: of the 39 archives only the shell's menu does. So the enemies' number, the puzzles
  and the bosses' phases are not made for each difficulty there.
- An enemy's health is the same on all of them (10 and 11 for the parasites).

## Tried

| | Easy | Normal | Hard | Titan |
|---|---|---|---|---|
| the same hits on Kratos | 1 | 2 | 5, 7.5 | 10, 15 |
| Kratos's hit on a parasite | 4 (2026-11-07) | 2 | | 1.5 |

With Titan's `+0x04` written over as 10, a hit took 30: a level above Titan needs no change to the title's code, only other numbers
in the row. How often the enemies attack was not measured; that part is from the code.

## Harder than Titan

`[cheats] beyond_titan`, off by default, 1 to 3 (`beyond_titan` in `cheats.cpp`). Once a vblank Titan's row gets its own numbers times
these. Only a game on Titan reads that row; multiplayer reads Normal's, and the option goes off there like every cheat.

| | Titan | 1 | 2 | 3 |
|---|---|---|---|---|
| what hits on Kratos take | 5 | 7.5 | 10 | 15 |
| what his take | 0.75 | 0.75 | 0.6 | 0.5 |
| health, magic, rage orbs | 0.25 | 0.2 | 0.1 | 0 |
| red orbs | 0.75 | 0.75 | 0.6 | 0.5 |
| enemies near him, attacks running | 3 | 3 | 4 | 5 |

- The title's numbers are kept and put back when it is turned off. Each number is looked at by itself: one that is not what was
  put there was loaded again, and is taken as the title's. The first version looked at all of them together, and a table half
  loaded got the rest multiplied twice.
- The two limits of running attacks are worked out from the row when Kratos is set up, not at each attack: turned on in the
  middle of a fight, that part comes with the next load. The rest counts at once.
- Seen in the game: every level's row, off again, the row written over in play, a parasite taking 1.0 from a hit (2.0 on Normal,
  1.5 on Titan), and the limits 50 and 20 on level 3 against Titan's 30 and 12.
- 80 seconds of the parasites' fight on level 2, begun on Titan: 17 hits on Kratos, of 20 and 30 mostly (10 and 15 on Titan), and
  his took 1.2. He has 100 at the start of the game.
- Not tried: a whole chapter on it, bosses, the Trial of Archimedes.
