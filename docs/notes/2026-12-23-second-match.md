# No second match until everybody restarts (#94)

Three players on a virtual LAN (Host/Join, 0.4.6): the first match after starting the game works. Sometimes the screen
then says "An error occurred while communicating with the matchmaking service", and a new search shows the others for a
moment and drops them, until all of them start the game again.

Players who stay together go from match to match on the connections they have. It is a group that breaks up (one leaves,
or an error) and searches again that makes new ones: the game destroys its signaling context and makes another. Two
things went wrong there, both when one player got to the new match before another.

## The activation nobody heard

The first player there activates its connections while a slower one has no context yet. That player's runtime had
nowhere to put the server's ACTIVATED and dropped it, and the server said it once only. The slower player then got
ESTABLISHED from its own activation, but never EXT_MUTUAL_ACTIVATED, and the match was given up: at the latest after
`GameMeshRemotePeerActivationTimeOutSecs` (40 s in our MatchConfig). The first match is safe because the runtime signs
in to the signaling server with its first context: before that a player is "not here", and activating it is tried
again.

Auto had the same: every node runs the signaling server for its own game, and what another node says again after an
activation (0.4.6) was dropped as already known.

Now, when a player activates another that has activated it before, the server tells it so again, after the PEER answer
(`tools/np_signaling_server.py` in ps3recomp). The runtime takes the first ACTIVATED of a connection and ignores the
rest, older versions too. With Host/Join the host's version is the one that counts; with Auto each player's own.

Some of #80's lobbies fit this: they closed after about 44 s with no EXT_MUTUAL_ACTIVATED from one player.

## The closed port that ended the match

Winsock fails the next receive on a UDP socket when a datagram it sent found no one at its port (WSAECONNRESET, 54 to
the game). A BSD socket that is not connected never hears of that. The game takes it for the end of its P2P socket and
leaves the match with that same screen, "13:67:54:2:0". One player whose port is not open yet, or not any more because
they left, was enough. Over the internet the answer is mostly lost at a router; on a LAN or a virtual one it arrives.
`sysNet.c` now turns this off on every UDP socket (SIO_UDP_CONNRESET, and SIO_UDP_NETRESET with it).

## The numbers on the screen

Where the error comes from, then its details; it says "matchmaking service" for the players' connections too. The
reporter's was 34:2:0:0:0. 34 is set in one place only (0x34A6BC): the connection of a quick match (2) has gone and
nothing else has said why. That one was not seen here, so what set it off is not known; there was no log.

## Tested

- Two games on this PC (`mp_local.py --two --mode 6`): a lobby, both leave it, both search again, one of them frozen
  until 4 s after the world is made, as a slower PC would be.

  | signaling server | sockets | second match |
  |---|---|---|
  | old | old | both on the error screen, 13:67:54:2:0 |
  | old | new | the other seen for a moment, then gone |
  | new | new | connected, and played |

  Without the freeze the old server gets through on one PC, as both are ready within a moment.
- `tools/test_np_signaling.py`: two matches in a row, a context for each, either player first. Fails with the old
  server.
- `tools/test_np_signaling_server.py` and `tests/test_mp_p2p.py`: the second to activate hears of the first, through
  one server and through two nodes.
- `libs/network/tests/test_sys_net.c`: a datagram to a closed port, then a receive. Fails with the old sockets on
  Windows.

Not tested: three real games, and other networks. Not changed: when the host of a lobby is left alone in it, it waits
there for others, and a player who searches again does not get into that lobby.
