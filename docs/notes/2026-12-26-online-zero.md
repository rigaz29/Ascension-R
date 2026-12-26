# The launcher shows 0 online while others play (#80)

## Symptom
#80, 2026-12-26, 0.6.0: the launcher's Play page says "Auto · 0 online" (screenshot), players do not see each other in
the launcher, "since 0.4.5". No report zip.

## Hypotheses
- A regression since 0.4.4 in finding players: no. The node of the 0.6.1 package and 0.4.4's, run side by side on the
  real DHT for 75 s (no UPnP, no LAN, behind a NAT that maps by destination), found the same players, after 21 and
  27 s, the reporter's own node among them. The public count said 8 players.
- The first look: "0 online" was shown while it ran, 20-30 s, as if it were an answer.
- What happens after a first look that reaches nobody: the cause, below.

## Root cause
Unless the game was searching, a node looked on the DHT once and then every 5 minutes, and said hello to each address
found once. A router lets a hello in only from where its own node has sent one, so one hello from the later of two
players is dropped, and the earlier one does not know of the later until its next look; by then the later one's
router has closed again. A node behind a router that maps by destination is not on the DHT at all: others see it only
after it has looked itself. So with no node on that takes a stranger's hello, two launchers could both say 0.

In both runs every other player was reached through one node, the reporter's; whoever starts without such a node on is
in the case above.

Also seen: a player listed twice, two node ids at one address and port. Its node had ended without a goodbye (the
launcher's, then the game's) and stayed for a minute, and in the others' lists for longer.

## Fix (`scripts/mp_p2p.py`, `port/launcher.cpp`)
- A node that knows no other does what a searching one does: looks every 30 s and says hello every 5 s to what it
  found. With others known it looks every 2 minutes (was 5).
- A hello from a known address with a new id replaces the node that was there; what went through it goes on.
- The Play page says "looking for players" until the first look has ended.

## Verification
- `tests/test_mp_nat.py`: two nodes behind cone routers, the second started after the first has looked, no search, no
  third node; and the restarted node. Both fail with the old `mp_p2p.py`. All the `test_mp_*.py` pass.
- The new node on the real DHT: 4 players after 25 s, the same ones the DHT's hub knew.
- Not tested: two real players both behind such routers and nobody else on; whether that is what the reporter had.
  The launcher's new text was not looked at on screen.
