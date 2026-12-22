# Starting a 4-player free-for-all with three (issue #94)

On PSN a small free-for-all (FFR4) could start with three players and the 8-player modes with six or seven. Ours
waited for the fourth until the game gave up searching (MatchConfig's `SAMTotalSearchTime`, 120 s).

## What decides it

The game reads per-mode rules from the TSS `Playlist` block: `GameModes[i].MatchmakingSettings`, parsed by
`func_005192B8` (called from the playlist parser `func_00519794`). When the object is there, all 13 keys must be:

| key | stored as | seen |
|-----|-----------|------|
| NumRequiredPlayers | u8 | the lobby starts its countdown with this many players, not before |
| NumRequiredPlayersForSAM | u8 | the search's least players (FFR4 with 2: "players 2..4") |
| NumRequiredPlayersToStartCountdown | u8 | 2 with NumRequiredPlayers 4: no countdown, so the gate is NumRequiredPlayers |
| NumRequiredPlayersToSustainCountdown | u8 | not tested |
| UseAlternatePlayerCountsOnlyWithFullTeamParty, DisableBalancingIfPartySizeEqualsTeamSize | bool | not tested |
| TotalCountdown | u16 | 30 and 90 gave the same 60 s countdown |
| AdditionalTotalForPlayerJoin, MaxAdditionalTotal | u16 | not tested |
| AvailableInQuickPlay, RandomizePlayerIds, RequireExactTeamBalance | bool | not tested |
| ExactTeamBalanceKickDelay | u16 | not tested |

Without the object the game keeps its own counts: FFR4 searched 4..4 and its lobby showed "Searching for Match"
with two empty places for good. The 8-player modes search 6..8 that way.

## What we ship

`online/tss/Playlist.json` gives FFR4 `NumRequiredPlayers`, `...ForSAM` and `...ToStartCountdown` 3 and
`...ToSustainCountdown` 2; the other modes are as they were. The matchmakers (`mp_sam.py` for Host/Join and
`mp_local.py`, `mp_p2p.py` for Auto) take a mode with fewer than its most only after a search has waited
`FILL_WAIT` (20 s), since nobody joins a world once it is made: four players searching still play as four, three
start after 20 s, and the 8-player modes now wait the same 20 s for eight before starting with six or seven.

## Runs

Two games on this PC (`mp_local.py --two --mode 4`, a world of two in FFR4):

- No MatchmakingSettings: lobby waited for two more players for over 2 minutes.
- All counts 2: "Players Ready" countdown at once, `game start: Per4FR`, both played.
- NumRequiredPlayers 4, the rest 2: no countdown.
- The shipped settings (3): no parse error, the two waited, as they should.

A match of three players was not run (two games are what this PC holds).
