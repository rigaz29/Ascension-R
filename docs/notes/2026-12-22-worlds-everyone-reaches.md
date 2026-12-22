# Four-player lobbies that close before the map (issue #80)

Reports from 0.4.4: worlds of four were made and dropped, some with a player whose activation never came, some about
10 s after everybody had answered the reporting player. Worlds of two worked more often.

The game needs every pair of a world connected: six for four players. A report only shows its own player's three.
Reading `mp_p2p.py` for ways the other pairs can fail gave four:

1. **Members who do not know each other.** The leader proposes the players *it* reaches. A member that did not know
   another one (a node started a minute ago, both behind routers that give each peer another port) left it out in
   `enter_world` without a word, and that pair never connected. Reproduced with three nodes, two of them knowing only
   the leader: one world, and those two could not reach each other.
   Now the proposal says how the leader reaches each player (`via`), and a member reaches the ones it does not know
   through that node or the leader. With no way to one of them it refuses, and logs which.
2. **An activation sent once.** ACTIVATED went over UDP one time, and was thrown away when it came before the other
   node had entered the world. It is now said again after 0.5 to 16 s; a node passes it to its game once.
3. **Eight pairs carried, whatever for.** A node's own messages (pings between nodes that merely know each other) took
   the same eight places as games did, and past them everything was dropped silently. Games now have 12 places of
   their own, messages 64, and a refusal is logged.
4. **A node lost and met again.** The world kept the old record of it, so everything from the new one was refused; and
   when a carrying node left, the nodes behind it were dropped. The record is now looked up by id, and another node
   that reaches them takes over.

An older node ignores `via` and does not refuse, so everyone in a match should have the new version.

Which of these hit the reporter is not known: their logs do not show the other players' pairs. 1 fits best (nodes in
those sessions were started again and again, a minute before a world). The tests cover each of
the four; no match of four has been played on this version.
