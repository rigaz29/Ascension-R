# Lobbies that close after about 10 s: game data dropped between two players (#80)

A report from 0.4.6 (`2026-12-22-worlds-everyone-reaches.md` is the version before): three players now play, but
lobbies of three to six still close at the countdown. In the report's log every player answered, and two of its three
lobbies closed 10 and 12 s after the world was made, another player's game leaving first.

The 10 s are our MatchConfig's: `GameMeshInitialRecvTimeOutSecs` and `GameMeshReceiveTimeOutSecs`. A game gives a player
up when no game data came from it for that long. So signaling worked and the data did not arrive, for some pair.

## What dropped it

1. **Two ways between two players.** Nodes that do not reach each other go through a third, and each side picks its own:
   A may go through C and B through D. `mp_p2p.py` took a game datagram only through the node it sends through itself
   (`src.via is via`), or straight from an address it sends to itself. The nodes' own messages had no such check. So
   both players saw each other, both games said "activated", and every game datagram was dropped without a word.
   With two players in reach of the same third node this cannot happen; the more nodes there are, the likelier.
   `build/issues/80/cross.py` (four nodes, two of which cannot reach each other): 7 of 40 pairs ended up so, and 0 of
   their 280 datagrams arrived, against 274 of 280 messages.
   Now a datagram is taken whichever node brings it. One straight from a node we go through another to is taken when
   it comes from that player's address, and that node is said hello to, so both go straight from then on.
2. **One address for two players.** The game tells its peers apart by address, and the runtime gave it the address
   the player's node is seen at, with port 3658 for everybody. Two players behind one router had the same one, and a
   player met only through the leader (new in 0.4.6) had 0.0.0.0: what the game sent to either went to the first.
   Now every connection has an address of its own for as long as it lives (`sceNpSignaling.c`, `title_ip`): the real one
   when it is known and nobody has it, else one of 198.18.0.x. The hooks on the P2P socket put it in place of the
   address the player is really at, which may now change during a match without the game losing the player.

Neither is proven to be what the reporter met. Their PC reached the three others itself; the pairs among those are not
in its log.

## What a log says now

- The game's log: when the first game datagram of each player came, 3 s without any, and at the end how many were sent and
  received and which way they went.
- The node's log: the way each player's data comes in, why any of it is dropped, and the count at the end of a world.

Everyone in a match should have the new version: a node drops what comes in to its own player.

## Tested

- `tests/test_mp_nat.py`: both ways the same, different, and one of them straight; it fails on 0.4.6's node.
- `tools/test_np_signaling.py` in ps3recomp: four players, two at one address and two at none, and one that moves.
- Two games on this PC (`mp_local.py --two --relay`) with `PS3_NP_SIGNALING_OWN_ADDRESS=1`, which gives every peer a
  made-up address: the lobby, the countdown and a Bout of Honour match, each player's blows on both screens.

Not tested: three or more real games, and other networks.
