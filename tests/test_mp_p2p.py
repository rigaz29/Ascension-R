#!/usr/bin/env python3
"""scripts/mp_p2p.py, the node of multiplayer with no host (docs/notes/2026-11-22-multiplayer-phase6.md).

Nodes on 127.0.0.1 (no LAN, no DHT: they are told of each other), each with a made-up game: its matchmaker client
(tests/test_mp_sam.py's) and its signaling client (ps3recomp's tools/test_np_signaling_server.py). Two games that
search meet in one world, the same on both, the smaller id's player the host; an activation crosses the nodes with
each node's address put in; a datagram the runtime relays goes through both nodes; of three players searching for
a two-player mode two meet and the third waits; a game that stops searching is left out.

Usage:
    python tests/test_mp_p2p.py
"""
import asyncio
import socket
import struct
import sys
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "ps3recomp" / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
import mp_p2p  # noqa: E402
import mp_sam  # noqa: E402
import np_signaling_server as nss  # noqa: E402
import test_mp_sam as sam_t  # noqa: E402
import test_np_signaling_server as sig_t  # noqa: E402


def peer(p):
    return sig_t.peer(p)


class P2P(unittest.TestCase):
    def setUp(self):
        self.lines = []

    def node(self, name, p2p=3658):
        n = mp_p2p.Node(name, lambda t: self.lines.append("%s %s" % (name, t)), p2p_port=p2p, node_port=0, lan=False,
                        dht=False, quick_wait=0.5)
        r = mp_p2p.Running(n, sam_port=0, geo_port=0, sig_port=0)
        self.addCleanup(lambda: r.stop())
        return r

    def link(self, *nodes):
        for a in nodes:
            for b in nodes:
                if a is not b:
                    a.call(a.node.contact, ("127.0.0.1", b.ports[3]))
        end = time.time() + 5
        while time.time() < end:
            if all(len(n.call(lambda n=n: dict(n.node.peers))) == len(nodes) - 1 for n in nodes):
                return
            time.sleep(0.05)
        self.fail("the nodes did not meet: %s" % self.lines)

    def game(self, r, account, name):
        g = sam_t.Player(r.ports[0], account, name)
        self.addCleanup(g.close)
        g.sign_in()
        g.open_match()
        return g

    def signaling(self, r, name, p2p):
        c = sig_t.Client(r.ports[2], name, p2p)
        self.addCleanup(c.close)
        kind, p = c.recv()
        self.assertEqual(kind, nss.WELCOME)
        c.token = struct.unpack(">I", p[4:8])[0]
        return c

    def two_in_a_world(self):
        a, b = self.node("PlayerA"), self.node("PlayerB", 3659)
        self.link(a, b)
        ga, gb = self.game(a, 11, "PlayerA"), self.game(b, 22, "PlayerB")
        ga.search(2, 4, 4)            # Quick Play suggesting TFR4: two players meet in a mode for two after the wait
        gb.search(2, 4, 4)
        wa = sam_t.reserved(ga.recv_kind(mp_sam.WORLD_RESERVED, timeout=15))
        wb = sam_t.reserved(gb.recv_kind(mp_sam.WORLD_RESERVED, timeout=15))
        return a, b, wa, wb

    def test_a_range_kept_for_udp(self):
        """The signaling server comes up where Windows keeps the ports it gives for UDP (Hyper-V and the like)."""
        with sig_t.KeptPorts() as k:
            r = self.node("PlayerA")
        self.assertTrue(k.refused)
        self.assertIn(r.ports[2], k.free)

    def test_no_other_socket_has_the_nodes_port(self):
        """Windows gave it to another on 127.0.0.1, a signaling server's at times, and the node heard nobody there."""
        r = self.node("PlayerA")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            with self.assertRaises(OSError):
                s.bind(("127.0.0.1", r.ports[3]))
            s.bind(("127.0.0.1", 0))
            with self.assertRaises(OSError):
                mp_p2p.own_socket(s.getsockname()[1])

    def test_two_nodes_give_their_games_one_world(self):
        a, b, wa, wb = self.two_in_a_world()
        self.assertEqual(wa, wb)                                   # one world: id, head, players, order
        wid, result, head, players = wa
        self.assertIn(head[0x10], (10, 6))                         # a mode for two
        self.assertEqual(len(players), 2)
        lead = "PlayerA" if a.node.id < b.node.id else "PlayerB"
        host = [mp_sam.online_id(e) for e in players if e[0x62] == 1]
        self.assertEqual(host, [lead])                             # the leader's player hosts
        self.assertEqual([e[0x68] for e in players], [0, 1])

    def test_signaling_and_the_relay_cross_the_nodes(self):
        a, b, _, _ = self.two_in_a_world()
        sa, sb = self.signaling(a, "PlayerA", 3658), self.signaling(b, "PlayerB", 3659)
        sa.send(nss.ACTIVATE, nss.oid("PlayerB"))
        self.assertEqual(peer(sa.recv()[1]), ("PlayerB", 1, "127.0.0.1", 3659))   # B's node as A's node sees it
        kind, p = sb.recv()
        self.assertEqual((kind, sig_t.endpoint(p)), (nss.ACTIVATED, ("PlayerA", "127.0.0.1", 3658)))
        sb.send(nss.ACTIVATE, nss.oid("PlayerA"))
        self.assertEqual(peer(sb.recv()[1])[:2], ("PlayerA", 1))
        self.assertEqual(sb.recv()[0], nss.ACTIVATED)              # said again, as B's game may have missed it
        self.assertEqual(sa.recv()[0], nss.ACTIVATED)

        # The games' P2P sockets probe their nodes; A's runtime then relays a datagram to B.
        socks = {}
        for r, c, name in ((a, sa, "PlayerA"), (b, sb, "PlayerB")):
            u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            u.bind(("127.0.0.1", 0))
            u.settimeout(5)
            self.addCleanup(u.close)
            u.sendto(nss.UDP_MAGIC + bytes([nss.U_PROBE]) + nss.oid(name) + struct.pack(">I", c.token),
                     ("127.0.0.1", r.ports[2]))
            self.assertEqual(u.recvfrom(256)[0][4], nss.U_PROBE_REPLY)
            socks[name] = u
        socks["PlayerA"].sendto(nss.UDP_MAGIC + bytes([nss.U_RELAY]) + nss.oid("PlayerB") + b"game data",
                                ("127.0.0.1", a.ports[2]))
        data, _ = socks["PlayerB"].recvfrom(256)
        self.assertEqual(data, nss.UDP_MAGIC + bytes([nss.U_RELAYED]) + nss.oid("PlayerA") + b"game data")

        sa.close()                                                 # A's game leaves: B hears it
        kind, p = sb.recv()
        self.assertEqual((kind, p[:7]), (nss.GONE, b"PlayerA"))

    def three_who_know_only_the_leader(self):
        """The nodes (the leader first) and their games, searching for a mode of three or four."""
        rs = sorted((self.node("Player%s" % c, 3658 + i) for i, c in enumerate("ABC")), key=lambda r: r.node.id)
        for r in rs:
            r.call(lambda n=r.node: (setattr(n.mm, "fill_wait", 0), setattr(n, "gossip", lambda p: None)))
        for r in rs[1:]:
            r.call(r.node.contact, ("127.0.0.1", rs[0].ports[3]))
        self.assertTrue(self.until(lambda: [len(r.node.peers) for r in rs] == [2, 1, 1]), self.lines)
        return rs, [self.game(r, 11 * (i + 1), r.node.name) for i, r in enumerate(rs)]

    def test_members_of_a_world_who_did_not_know_each_other(self):
        # Issue #80: the leader reaches everyone, the others only the leader. They play through its node.
        rs, games = self.three_who_know_only_the_leader()
        for g in games:
            g.search(4, 3, 4, quick=False)
        got = [sam_t.reserved(g.recv_kind(mp_sam.WORLD_RESERVED, timeout=8)) for g in games]
        self.assertTrue(all(w == got[0] for w in got), self.lines)
        _, b, c = rs
        sb = self.signaling(b, b.node.name, b.node.p2p_port)
        sc = self.signaling(c, c.node.name, c.node.p2p_port)
        socks = []
        for r, cl in ((b, sb), (c, sc)):
            u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            u.bind(("127.0.0.1", 0))
            u.settimeout(5)
            self.addCleanup(u.close)
            u.sendto(nss.UDP_MAGIC + bytes([nss.U_PROBE]) + nss.oid(r.node.name) + struct.pack(">I", cl.token),
                     ("127.0.0.1", r.ports[2]))
            self.assertEqual(u.recvfrom(256)[0][4], nss.U_PROBE_REPLY)
            socks.append(u)
        sb.send(nss.ACTIVATE, nss.oid(c.node.name))
        self.assertEqual(peer(sb.recv()[1])[:2], (c.node.name, 1))
        self.assertEqual(sc.recv()[0], nss.ACTIVATED)
        socks[0].sendto(nss.UDP_MAGIC + bytes([nss.U_RELAY]) + nss.oid(c.node.name) + b"game data",
                        ("127.0.0.1", b.ports[2]))
        self.assertEqual(socks[1].recvfrom(256)[0],
                         nss.UDP_MAGIC + bytes([nss.U_RELAYED]) + nss.oid(b.node.name) + b"game data")

    def test_no_world_when_two_members_have_no_way_to_each_other(self):
        rs, games = self.three_who_know_only_the_leader()
        for r in rs[1:]:                                           # the leader carries for nobody
            r.call(lambda n=r.node: [setattr(p, "relays", False) for p in n.peers.values()])
        for g in games:
            g.search(4, 3, 4, quick=False)
        self.assertTrue(self.until(lambda: any("no way to" in line for line in self.lines)), self.lines)
        with self.assertRaises((TimeoutError, socket.timeout)):
            games[0].recv_kind(mp_sam.WORLD_RESERVED, timeout=1.0)

    def test_a_lost_activation_is_said_again_and_heard_once(self):
        a, b, _, _ = self.two_in_a_world()
        lost, send_to = [], a.node.send_to

        def lossy(p, /, **m):
            if m.get("t") == "sig" and not lost:
                lost.append(m)
                return
            send_to(p, **m)
        a.call(lambda: setattr(a.node, "send_to", lossy))
        sa, sb = self.signaling(a, "PlayerA", 3658), self.signaling(b, "PlayerB", 3659)
        sa.send(nss.ACTIVATE, nss.oid("PlayerB"))
        self.assertEqual(sb.recv()[0], nss.ACTIVATED)
        self.assertEqual(len(lost), 1)
        time.sleep(1.5)                                            # said again meanwhile: the game hears no more of it
        sa.send(nss.DEACTIVATE, nss.oid("PlayerB"))
        self.assertEqual(sb.recv()[0], nss.DEACTIVATED)

    def test_a_game_that_was_not_ready_for_an_activation_hears_of_it(self):
        a, b, _, _ = self.two_in_a_world()
        sa, sb = self.signaling(a, "PlayerA", 3658), self.signaling(b, "PlayerB", 3659)
        sa.send(nss.ACTIVATE, nss.oid("PlayerB"))
        self.assertEqual(sb.recv()[0], nss.ACTIVATED)              # B's game has no context yet: lost on it
        time.sleep(1.5)                                            # what A's node says again changes nothing
        sb.send(nss.ACTIVATE, nss.oid("PlayerA"))
        self.assertEqual(sb.recv()[0], nss.PEER)
        kind, p = sb.recv()
        self.assertEqual((kind, sig_t.endpoint(p)), (nss.ACTIVATED, ("PlayerA", "127.0.0.1", 3658)))

    def test_a_node_hears_on_after_a_closed_port(self):
        """What it sends to a player who has just left comes back as an error; the others must still get through."""
        a, b = self.node("PlayerA", 3658), self.node("PlayerB", 3659)
        gone = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        gone.bind(("127.0.0.1", 0))
        addr = gone.getsockname()
        gone.close()
        for _ in range(5):
            for r in (a, b):
                r.call(lambda n=r.node: [n.t.sendto(b"x", addr) for _ in range(20)])
            time.sleep(0.05)
        self.link(a, b)

    def test_three_searching_for_two_two_meet(self):
        rs = [self.node("Player%s" % c, 3658 + i) for i, c in enumerate("ABC")]
        self.link(*rs)
        games = [self.game(r, 11 * (i + 1), "Player%s" % c) for i, (r, c) in enumerate(zip(rs, "ABC"))]
        for r in rs:        # nobody proposes before every node knows of the three: else the first two seen meet
            r.call(lambda n=r.node: setattr(n, "next_propose", float("inf")))
        for g in games:
            g.search(10, 2, 2, quick=False)
        self.assertTrue(self.until(lambda: all(
            r.node.search and sum(p.search is not None for p in list(r.node.peers.values())) == 2 for r in rs)), self.lines)
        for r in rs:
            r.call(lambda n=r.node: setattr(n, "next_propose", 0.0))
        got = {}
        end = time.time() + 15
        while len(got) < 2 and time.time() < end:
            for g in games:
                if g.name in got:
                    continue
                try:
                    got[g.name] = sam_t.reserved(g.recv_kind(mp_sam.WORLD_RESERVED, timeout=0.3))
                except (TimeoutError, socket.timeout):
                    pass
        self.assertEqual(len(got), 2, self.lines)
        w = list(got.values())
        self.assertEqual(w[0], w[1])
        ids = sorted((r.node.id, "Player%s" % c) for r, c in zip(rs, "ABC"))
        self.assertEqual(sorted(got), sorted(n for _, n in ids[:2]))   # the two smallest ids
        left = [g for g in games if g.name not in got][0]
        with self.assertRaises((TimeoutError, socket.timeout)):
            left.recv_kind(mp_sam.WORLD_RESERVED, timeout=1.5)

    def test_three_in_quick_play_stay_together(self):
        """Whatever the game suggested for each: two of them were put in a two-player mode, and the third left."""
        rs = [self.node("Player%s" % c, 3658 + i) for i, c in enumerate("ABC")]
        for r in rs:
            r.call(lambda n=r.node: setattr(n.mm, "fill_wait", 2.0))
        self.link(*rs)
        games = [self.game(r, 11 * (i + 1), "Player%s" % c) for i, (r, c) in enumerate(zip(rs, "ABC"))]
        for g, (mode, players) in zip(games, ((6, (2, 2)), (1, (6, 8)), (10, (2, 2)))):
            g.search(mode, *players)
        worlds = [sam_t.reserved(g.recv_kind(mp_sam.WORLD_RESERVED, timeout=10)) for g in games]
        self.assertEqual(worlds[0], worlds[1])
        self.assertEqual(worlds[0], worlds[2])
        self.assertTrue(any("mode 4: ['Player" in x for x in self.lines), self.lines)

    def test_the_host_is_the_player_the_others_reach(self):
        """The first of the world's list; ours (the lowest id) when nobody is better."""
        n = mp_p2p.Node("A", lan=False, dht=False)
        n.id = "0" * 16
        ids = [n.id] + [c * 16 for c in "123"]
        for nid in ids[1:]:
            n.peers[nid] = mp_p2p.Peer(nid, ("127.0.0.1", 1))
        between = mp_p2p.Peer("9" * 16, ("127.0.0.1", 2))
        self.assertEqual(n.pick_host(ids[:2]), n.id)
        for nid in (ids[1], ids[3]):                    # we reach those two only through another
            n.peers[nid].via, n.peers[nid].addr = between, None
        self.assertEqual(n.pick_host(ids[:2]), n.id)
        n.peers[ids[1]].knows = {ids[2]: {}}
        n.peers[ids[2]].knows = {ids[3]: {}}
        self.assertEqual(n.pick_host(ids), ids[2])
        sent = []
        n.send_to = lambda p, **m: sent.append(m)
        entry = {nid: bytes([i + 1]) * mp_sam.ENTRY_SEARCH for i, nid in enumerate(ids)}
        n.propose([(nid, {"name": "P" + nid[0], "p2p": 1, "entries": [mp_p2p.b64(entry[nid])]}) for nid in ids], 4)
        blob = mp_p2p.unb64(sent[0]["blob"])
        rows = [blob[0x13 + i * mp_sam.ENTRY:][:mp_sam.ENTRY] for i in range(4)]
        self.assertEqual([r[0] for r in rows], [3, 1, 2, 4])
        self.assertEqual([r[mp_sam.ENTRY_SEARCH] for r in rows], [1, 0, 0, 0])
        self.assertEqual([x["id"] for x in sent[0]["players"]], ids)      # its leader first: what 0.7.1 checks

    def test_three_for_three_or_four_wait_then_play(self):
        # Issue #94: a mode that takes 3..4 players starts with three once the fill wait is over, not before.
        rs = [self.node("Player%s" % c, 3658 + i) for i, c in enumerate("ABC")]
        for r in rs:
            r.call(lambda n=r.node: setattr(n.mm, "fill_wait", 2.0))
        self.link(*rs)
        games = [self.game(r, 11 * (i + 1), "Player%s" % c) for i, (r, c) in enumerate(zip(rs, "ABC"))]
        for g in games:
            g.search(4, 3, 4, quick=False)
        with self.assertRaises((TimeoutError, socket.timeout)):
            games[0].recv_kind(mp_sam.WORLD_RESERVED, timeout=1.0)
        got = [sam_t.reserved(g.recv_kind(mp_sam.WORLD_RESERVED, timeout=8)) for g in games]
        self.assertTrue(all(w == got[0] for w in got), self.lines)
        self.assertEqual((got[0][2][0x10], len(got[0][3])), (4, 3))

    def test_quick_play_meets_a_player_who_chose_a_mode(self):
        """Issue #122: one of each online, and neither ever got a match."""
        rs = [self.node("PlayerA"), self.node("PlayerB", 3659)]
        self.link(*rs)
        a, b = self.game(rs[0], 11, "PlayerA"), self.game(rs[1], 22, "PlayerB")
        a.search(4, 3, 4)                               # Quick Play, which suggests a mode for three or four
        b.search(10, 2, 2, quick=False)
        got = [sam_t.reserved(g.recv_kind(mp_sam.WORLD_RESERVED, timeout=12)) for g in (a, b)]
        self.assertEqual(got[0], got[1])
        self.assertEqual((got[0][2][0x10], len(got[0][3])), (10, 2), self.lines)

    def test_two_in_quick_play_do_not_wait_for_a_mode_that_never_fills_up(self):
        rs = [self.node("Player%s" % c, 3658 + i) for i, c in enumerate("ABC")]
        self.link(*rs)
        games = [self.game(r, 11 * (i + 1), "Player%s" % c) for i, (r, c) in enumerate(zip(rs, "ABC"))]
        first = min(range(3), key=lambda i: rs[i].node.id)       # who chose the mode has the smallest id
        for i, g in enumerate(games):
            g.search(*((1, 6, 8) if i == first else (10, 2, 2)), quick=i != first)
        got = [sam_t.reserved(g.recv_kind(mp_sam.WORLD_RESERVED, timeout=12)) for i, g in enumerate(games) if i != first]
        self.assertEqual(got[0], got[1])
        with self.assertRaises((TimeoutError, socket.timeout)):
            games[first].recv_kind(mp_sam.WORLD_RESERVED, timeout=1.0)

    def test_which_players_a_mixed_world_takes(self):
        def world(*players):
            """Each: mode (None: Quick Play), least, most[, an older node]; its id is its place."""
            return mp_p2p.mixed_world([(str(i), {"quick": p[0] is None, "mode": p[0] or 6, "minp": p[1], "maxp": p[2],
                                                 "count": 1, "mix": None if len(p) > 3 else 1})
                                       for i, p in enumerate(players)])
        quick, one, three, team = (None, 2, 2), (10, 2, 2), (4, 3, 4), (2, 4, 4)
        self.assertEqual(world(quick, one), ("1", "0"))
        self.assertEqual(world(quick, quick, one), ())              # two play either way: Quick Play stays together
        self.assertEqual(world(quick, quick, three), ("2", "0", "1"))
        self.assertEqual(world(three, three, three, quick, quick), ())      # five play as they are, four in one world
        self.assertEqual(world(quick, team, one), ("2", "0"))
        self.assertEqual(world(quick, team), ())
        self.assertEqual(world(one, one), ())
        self.assertEqual(world(quick, one + (0,)), ())              # a node up to 0.7.4 does not know of it
        self.assertEqual(world((None, 2, 2, 0), one), ())

    def test_a_chosen_mode_is_the_one_played(self):
        r = self.node("PlayerA")
        n, sent = r.node, []
        entry = b"\1" * mp_sam.ENTRY_SEARCH
        n.id, n.send_to = "f" * 16, lambda p, **m: sent.append(m["t"])
        p = mp_p2p.Peer("0" * 16, ("127.0.0.1", 1))
        n.peers[p.id] = p
        for quick, mode, answer in ((False, 6, "reject"), (False, 10, "accept"), (True, 6, "accept")):
            n.search, n.lock = {"quick": quick, "mode": 10, "entries": [mp_p2p.b64(entry)]}, None
            n.on_propose(p, {"wid": 1, "blob": mp_p2p.b64(mp_sam.world_blob_of(mode, [entry])),
                             "players": [{"id": p.id, "name": "B", "p2p": 1}, {"id": n.id, "name": "PlayerA", "p2p": 2}]})
            self.assertEqual(sent.pop(), answer, (quick, mode))
        n.search = None

    def test_who_searches_for_what_is_written(self):
        import tempfile
        a, b = self.node("PlayerA"), self.node("PlayerB", 3659)
        a.node.status_file = str(Path(tempfile.mkdtemp(prefix="mp-status-"), "a.txt"))
        self.link(a, b)
        rows = lambda: [x.split("\t")[1:] for x in self.status_lines(a) if x.startswith("search\t")]
        self.assertTrue(self.until(lambda: self.status_lines(a)))
        self.assertEqual(rows(), [])
        gb = self.game(b, 22, "PlayerB")
        gb.search(4, 3, 4, quick=False)
        self.assertTrue(self.until(lambda: rows() == [["mode", "4", "3", "4", "PlayerB"]]), rows)
        ga = self.game(a, 11, "PlayerA")
        ga.search(2, 4, 4)                              # ours first, without a name
        self.assertTrue(self.until(lambda: rows() == [["quick", "2", "4", "4", ""], ["mode", "4", "3", "4", "PlayerB"]]),
                        rows)

    def status_lines(self, r):
        """The node's players file; none before it writes one. While the node puts a new one there, Windows refuses it
        or has none for a moment."""
        for _ in range(50):
            try:
                return Path(r.node.status_file).read_text(encoding="utf-8").splitlines()
            except OSError as e:
                why = e
                time.sleep(0.01)
        if not isinstance(why, FileNotFoundError):
            raise why
        return []

    def status(self, r):
        """The node's players file: (me line, {name: (state, how)})."""
        lines = self.status_lines(r)
        me = lines[0].split("\t") if lines else None
        return me, {f[3]: (f[1], f[2]) for f in (line.split("\t") for line in lines[1:]) if f[0] == "player"}

    def until(self, what, seconds=8):
        end = time.time() + seconds
        while time.time() < end:
            if what():
                return True
            time.sleep(0.1)
        return False

    def test_who_is_online_and_what_they_do(self):
        import tempfile
        d = tempfile.mkdtemp(prefix="mp-status-")
        a, b = self.node("PlayerA"), self.node("PlayerB", 3659)
        for r, n in ((a, "a.txt"), (b, "b.txt")):
            r.node.status_file = str(Path(d, n))
        self.link(a, b)
        self.assertTrue(self.until(lambda: self.status(a)[1].get("PlayerB") == ("ready", "direct")), self.status(a))
        me, _ = self.status(a)
        self.assertEqual(me[:3], ["me", "?", "ready"])
        gb = self.game(b, 22, "PlayerB")                          # B's game in the multiplayer menu
        self.assertTrue(self.until(lambda: self.status(a)[1].get("PlayerB", ("",))[0] == "lobby"), self.status(a))
        gb.search(10, 2, 2)
        self.assertTrue(self.until(lambda: self.status(a)[1].get("PlayerB", ("",))[0] == "searching"), self.status(a))
        ga = self.game(a, 11, "PlayerA")
        ga.search(10, 2, 2)
        ga.recv_kind(mp_sam.WORLD_RESERVED, timeout=15)
        self.assertTrue(self.until(lambda: self.status(a)[1].get("PlayerB", ("",))[0] == "playing" and
                                   self.status(b)[1].get("PlayerA", ("",))[0] == "playing"), (self.status(a), self.status(b)))
        gb.send(mp_sam.SESSION, struct.pack(">IB", 0, mp_sam.GAME_TRACKER))    # the match starts...
        sid = struct.unpack(">I", gb.recv_kind(mp_sam.SESSION)[:4])[0]
        gb.send(mp_sam.SESSION_END, struct.pack(">IBB", sid, mp_sam.GAME_TRACKER, 0))   # ...and ends
        self.assertTrue(self.until(lambda: self.status(a)[1].get("PlayerB", ("",))[0] == "lobby"), self.status(a))
        gb.close()                                                 # B's game leaves the multiplayer menu
        self.assertTrue(self.until(lambda: self.status(a)[1].get("PlayerB", ("",))[0] == "ready"), self.status(a))

    def test_another_player_with_our_name(self):
        """No world takes both, so each is told; not of a node only heard of, which may be our own, killed just now."""
        import tempfile
        d = tempfile.mkdtemp(prefix="mp-status-")
        a, b, c = self.node("Kratos"), self.node("KRATOS", 3659), self.node("PlayerC", 3660)
        for r, n in ((a, "a.txt"), (b, "b.txt"), (c, "c.txt")):
            r.node.status_file = str(Path(d, n))
        self.link(a, c)

        def heard(n=a.node):
            n.peers["9" * 16] = q = mp_p2p.Peer("9" * 16, None)
            q.name, q.via = "Kratos", n.peers[c.node.id]
        a.call(heard)
        self.assertTrue(self.until(lambda: "PlayerC" in self.status(a)[1]), self.status(a))
        time.sleep(0.6)
        self.assertNotIn("Kratos", self.status(a)[1])               # nor is it a player online
        self.assertEqual(self.status(a)[0][4:], [])
        a.call(a.node.contact, ("127.0.0.1", b.ports[3]))
        for r in (a, b):
            self.assertTrue(self.until(lambda: self.status(r)[0][4:] == ["twin"]), self.status(r))
        self.assertEqual(self.status(c)[0][4:], [])
        b.call(lambda: b.node.to_all(t="bye"))                      # it goes: said no more
        self.assertTrue(self.until(lambda: self.status(a)[0][4:] == []), self.status(a))

    def test_a_player_who_starts_again_is_there_once(self):
        """Issue #122: a node started again is another one, and what is left of the old one was a second player."""
        a, b, c = self.node("PlayerA"), self.node("PlayerB", 3659), self.node("PlayerC", 3660)
        self.link(a, b, c)
        rows = lambda r=a: [x[:3] for x in r.call(r.node.players) if x[0] == "PlayerC"]
        old = c.node.id

        def tell():                                                 # what b's node says of the others, now
            b.node.gossip(b.node.peers[a.node.id])
        b.call(tell)
        self.assertTrue(self.until(lambda: old in a.call(lambda: dict(a.node.peers[b.node.id].knows))))
        stale = a.call(lambda: dict(a.node.peers[b.node.id].knows))
        c.call(lambda: c.node.to_all(t="bye"))                      # it goes...
        self.assertTrue(self.until(lambda: old not in a.call(lambda: dict(a.node.peers))))
        self.assertEqual(rows(), [])
        a.call(lambda: a.node.on_peers(a.node.peers[b.node.id], {"list": list(stale.values())}))
        self.assertEqual(rows(), [])                                # ...and one who has not heard that still tells of it
        self.assertNotIn(old, a.call(lambda: dict(a.node.punching)))
        self.kill(c)

        d = self.node("PlayerC", 3661)                              # started again
        self.link_to(d, a, b)
        self.assertEqual(rows(), [("PlayerC", "ready", "direct")])
        self.kill(d)                                                # killed: no goodbye, and the others keep it a minute
        e = self.node("PlayerC", 3662)
        self.link_to(e, a, b)
        self.assertIn(d.node.id, a.call(lambda: dict(a.node.peers)))
        self.assertEqual(rows(), [("PlayerC", "ready", "direct")])
        self.assertEqual(rows(b), [("PlayerC", "ready", "direct")])

        f = self.node("playerc", 3663)                              # another player with that name: both answer
        self.link_to(f, a, b)
        both = lambda: sorted(x[0] for x in a.call(a.node.players) if x[0].lower() == "playerc")
        self.assertTrue(self.until(lambda: both() == ["PlayerC", "playerc"]), a.call(a.node.players))

    def kill(self, r):
        r.stop()
        r.stop = lambda: None

    def link_to(self, new, *nodes):
        for r in nodes:
            new.call(new.node.contact, ("127.0.0.1", r.ports[3]))
            self.assertTrue(self.until(lambda: getattr(r.call(lambda: r.node.peers.get(new.node.id)), "spoke", False)))

    def test_a_player_with_other_multiplayer_data(self):
        """Issue #80: online together, searching together, and never one match: the list says so, and the log."""
        import tempfile
        d = tempfile.mkdtemp(prefix="mp-status-")
        us = "1234567880000817"
        a, b, c = self.node("PlayerA"), self.node("PlayerB", 3659), self.node("PlayerC", 3660)
        for r, n in ((a, "a.txt"), (b, "b.txt"), (c, "c.txt")):
            r.node.status_file = str(Path(d, n))
        a.node.game, a.node.build_file = "BCES01741", str(Path(d, "build.txt"))
        a.node.build = a.node.read_build()
        self.assertEqual(int(a.node.build, 16), sam_t.BUILD)
        c.node.game, c.node.build = "BCUS98232", us               # c says so in its hello; b, as 0.7.2, only searches
        self.link(a, b, c)
        others = lambda r: [line.split("\t")[3] for line in self.status_lines(r)[1:] if line.endswith("\tother")]
        self.assertTrue(self.until(lambda: self.status(a)[1].keys() == {"PlayerB", "PlayerC"}), self.status(a))
        self.assertTrue(self.until(lambda: others(a) == ["PlayerC"]), self.status(a))
        self.assertEqual(others(b), [])                            # it does not know its own yet
        ga, gb = self.game(a, 11, "PlayerA"), self.game(b, 22, "PlayerB")
        ga.search(10, 2, 2, quick=False)
        gb.search(10, 2, 2, quick=False, build=int(us, 16))
        self.assertTrue(self.until(lambda: others(a) == ["PlayerB", "PlayerC"] and others(b) == ["PlayerA"]), self.lines)
        self.assertTrue(any("never in one match" in t for t in self.lines), self.lines)
        with self.assertRaises((TimeoutError, socket.timeout)):
            ga.recv_kind(mp_sam.WORLD_RESERVED, timeout=1.5)
        ga.close()
        a.call(a.node.set_build, "0123456789abcdef")               # what the game said is kept, for its own title
        self.assertEqual(a.node.read_build(), "0123456789abcdef")
        for game in ("BCUS98232", "BCAS25016"):                    # every region's disc has the same
            a.node.game = game
            self.assertEqual(int(a.node.read_build(), 16), sam_t.BUILD)
        a.node.game = "NPUA00000"
        self.assertIsNone(a.node.read_build())

    def test_an_older_node_with_a_us_disc(self):
        """Up to 0.7.4 it says another number until its game searches: that alone is no mark."""
        a, b = self.node("PlayerA"), self.node("PlayerB", 3659)
        a.node.build = mp_p2p.BUILDS["BCES01741"]
        b.node.build = mp_p2p.GUESSED
        self.link(a, b)
        peer = lambda: a.call(lambda: a.node.peers[b.node.id].build)
        self.assertIsNone(peer())
        b.call(b.node.set_build, "%016x" % sam_t.BUILD)
        self.assertTrue(self.until(lambda: peer() == a.node.build), peer())
        gb = self.game(b, 22, "PlayerB")                           # a search with it is one with the old patches
        gb.search(10, 2, 2, quick=False, build=int(mp_p2p.GUESSED, 16))
        self.assertTrue(self.until(lambda: peer() == mp_p2p.GUESSED), peer())
        gb.close()

    def test_a_node_asked_to_stop_says_goodbye(self):
        import tempfile
        d = tempfile.mkdtemp(prefix="mp-status-")
        a, b = self.node("PlayerA"), self.node("PlayerB", 3659)
        a.node.stop_file = str(Path(d, "node.stop"))
        b.node.status_file = str(Path(d, "b.txt"))
        self.link(a, b)
        self.assertTrue(self.until(lambda: "PlayerA" in self.status(b)[1]), self.status(b))
        Path(a.node.stop_file).write_text("")
        self.assertTrue(self.until(lambda: a.node.stopped, 3))
        self.assertTrue(self.until(lambda: "PlayerA" not in self.status(b)[1], 3), self.status(b))   # not a minute later

    def test_a_player_heard_of_then_reached_through_another(self):
        import tempfile
        d = tempfile.mkdtemp(prefix="mp-status-")
        rr = mp_p2p.Running(mp_p2p.Node("community", lambda t: None, node_port=0, lan=False, dht=False, community=True))
        self.addCleanup(rr.stop)
        rs = []
        for name in ("PlayerA", "PlayerB"):
            n = mp_p2p.Node(name, lambda t, name=name: self.lines.append("%s %s" % (name, t)), node_port=0, lan=False,
                            dht=False, nodes=[("127.0.0.1", rr.ports[3])], direct=False,
                            status_file=str(Path(d, name + ".txt")))
            r = mp_p2p.Running(n, sam_port=0, geo_port=0, sig_port=0)
            self.addCleanup(r.stop)
            rs.append(r)
        a = rs[0]
        seen = set()

        def how():
            h = self.status(a)[1].get("PlayerB", (None, None))[1]
            seen.add(h)
            return h == "through"
        self.assertTrue(self.until(how, 15), (self.status(a), self.lines[-20:]))
        self.assertNotIn("community", self.status(a)[1])            # a community node is no player

    def test_accept_after_member_left_aborts_without_partial_commit(self):
        # If member B drops after accepting a 3-player proposal and member C then accepts, the leader must abort
        # cleanly instead of raising KeyError after partially committing C.
        rs = sorted((self.node("Player%s" % c, 3658 + i) for i, c in enumerate("ABC")), key=lambda r: r.node.id)
        lead, b, c = rs
        self.link(*rs)
        sent = []

        def setup():
            # Build a 3-player proposal directly with C ordered before B so the old loop commits C before hitting B.
            blob = mp_sam.world_blob_of(4, [b"\x00" * mp_sam.ENTRY_SEARCH] * 3)
            lead.node.local = None
            lead.node.proposal = {
                "wid": 4242,
                "members": [lead.node.id, c.node.id, b.node.id],
                "accepted": {lead.node.id, b.node.id},
                "mode": 4,
                "blob": blob,
                "players": [
                    {"id": lead.node.id, "name": lead.node.name, "p2p": 3658, "via": None},
                    {"id": c.node.id, "name": c.node.name, "p2p": 3660, "via": None},
                    {"id": b.node.id, "name": b.node.name, "p2p": 3659, "via": None},
                ],
                "until": time.monotonic() + 10.0,
            }
            lead.node.lock = {"wid": 4242, "leader": lead.node.id, "until": time.monotonic() + 10.0}
            orig_send = lead.node.send_to

            def spy(peer_obj, /, **m):
                sent.append((peer_obj.id, m.get("t"), m.get("wid")))
                return orig_send(peer_obj, **m)
            lead.node.send_to = spy
            del lead.node.peers[b.node.id]
            lead.node.on_accept(lead.node.peers[c.node.id], {"wid": 4242})
            return lead.node.proposal, lead.node.lock

        proposal, lock = lead.call(setup)
        time.sleep(0.1)
        self.assertIsNone(proposal)
        self.assertIsNone(lock)
        self.assertEqual([x for x in sent if x[1] == "commit"], [])
        self.assertIn((c.node.id, "abort", 4242), sent)

    def test_drop_aborts_active_proposal_immediately(self):
        # When a member leaves while a proposal is waiting for answers, drop() aborts it right away.
        rs = sorted((self.node("Player%s" % c, 3658 + i) for i, c in enumerate("ABC")), key=lambda r: r.node.id)
        lead, b, c = rs
        self.link(*rs)
        sent = []

        def run_case():
            blob = mp_sam.world_blob_of(4, [b"\x00" * mp_sam.ENTRY_SEARCH] * 3)
            lead.node.proposal = {
                "wid": 4343,
                "members": [lead.node.id, b.node.id, c.node.id],
                "accepted": {lead.node.id},
                "mode": 4,
                "blob": blob,
                "players": [
                    {"id": lead.node.id, "name": lead.node.name, "p2p": 3658, "via": None},
                    {"id": b.node.id, "name": b.node.name, "p2p": 3659, "via": None},
                    {"id": c.node.id, "name": c.node.name, "p2p": 3660, "via": None},
                ],
                "until": time.monotonic() + 10.0,
            }
            lead.node.lock = {"wid": 4343, "leader": lead.node.id, "until": time.monotonic() + 10.0}
            orig_send = lead.node.send_to

            def spy(peer_obj, /, **m):
                sent.append((peer_obj.id, m.get("t"), m.get("wid")))
                return orig_send(peer_obj, **m)
            lead.node.send_to = spy
            lead.node.drop(lead.node.peers[b.node.id], "left")
            return lead.node.proposal, lead.node.lock

        proposal, lock = lead.call(run_case)
        self.assertIsNone(proposal)
        self.assertIsNone(lock)
        self.assertIn((c.node.id, "abort", 4343), sent)

    def test_quiet_peer_dropped_after_match_ends(self):
        # A peer from a match that went silent without sending bye stays protected during the first match and a
        # second match played in the same world, and is dropped once playing ends.
        a, b, _, _ = self.two_in_a_world()

        def make_quiet_during_match():
            pa = a.node.peers[b.node.id]
            pa.last = time.monotonic() - (mp_p2p.PEER_TIMEOUT + 5)
            a.node.tick()
            return b.node.id in a.node.peers

        self.assertTrue(a.call(make_quiet_during_match))

        def second_match_same_world():
            a.node.mm.session_closed(None, mp_sam.GAME_TRACKER)
            a.node.mm.session_opened(None, mp_sam.GAME_TRACKER)
            a.node.peers[b.node.id].last = time.monotonic() - (mp_p2p.PEER_TIMEOUT + 5)
            a.node.tick()
            return b.node.id in a.node.peers

        self.assertTrue(a.call(second_match_same_world))

        def end_match_and_tick():
            a.node.mm.session_closed(None, mp_sam.GAME_TRACKER)
            a.node.peers[b.node.id].last = time.monotonic() - (mp_p2p.PEER_TIMEOUT + 5)
            a.node.tick()
            return b.node.id in a.node.peers

        self.assertFalse(a.call(end_match_and_tick))

    def test_invalid_node_ids_are_rejected(self):
        # Malformed or non-hex node IDs must be rejected before entering peers (otherwise bytes.fromhex raises
        # ValueError in carry_datagram/relay_out), and duplicate/invalid IDs in a proposal must be rejected.
        import json
        r = self.node("PlayerA")

        def run_case():
            n = r.node
            for bad in ("", "short", "zzzzzzzzzzzzzzzz", "A" * 16, "a" * 15 + " ", None, 12345):
                pkt = mp_p2p.MAGIC + bytes([mp_p2p.V_JSON]) + json.dumps(
                    {"t": "hello", "v": mp_p2p.PROTOCOL, "id": bad, "name": "Bad"}
                ).encode()
                n.received(pkt, ("127.0.0.1", 55555))
                n.hello_in({"t": "hello", "v": mp_p2p.PROTOCOL, "id": bad, "name": "Bad"}, ("127.0.0.1", 55555))
            good = mp_p2p.Peer("b" * 16, ("127.0.0.1", 55556))
            n.peers[good.id] = good
            n.on_fwded(good, {"src": "not-hex-node-id!", "m": {"t": "hello", "v": mp_p2p.PROTOCOL,
                                                               "id": "not-hex-node-id!", "name": "Bad"}})
            n.on_peers(good, {"list": [{"id": "zzzzzzzzzzzzzzzz", "addr": ["127.0.0.1", 55557]}]})
            # Malformed peer IDs in punch messages must not enter punching or peers (via punch_tick fallback).
            good.relays = True
            for bad in ("", "short", "zzzzzzzzzzzzzzzz", "A" * 16, "a" * 15 + " ", None, 12345, ["bad"]):
                n.on_punch(good, {"peer": bad, "name": "Bad", "addrs": [["127.0.0.1", 55559]]})
            n.punch_tick(time.monotonic() + mp_p2p.PUNCH_FOR + 1.0)
            bad_punching = set(n.punching)
            valid_punch = "c" * 16
            n.on_punch(good, {"peer": valid_punch, "name": "Good", "addrs": [["127.0.0.1", 55560]]})
            valid_punched = valid_punch in n.punching
            n.punching.pop(valid_punch, None)
            # Also verify a valid proposal with duplicate or invalid IDs is rejected.
            sent = []
            n.send_to = lambda peer_obj, /, **m: sent.append((peer_obj.id, m.get("t")))
            entry = sam_t.entry(11, "PlayerA")
            n.search = {"entries": [mp_p2p.b64(entry)]}
            blob = mp_sam.world_blob_of(10, [entry])
            lead_id = "0" * 16
            lead = mp_p2p.Peer(lead_id, ("127.0.0.1", 55558))
            n.peers[lead_id] = lead
            n.on_propose(lead, {
                "wid": 99,
                "blob": mp_p2p.b64(blob),
                "players": [
                    {"id": lead_id, "name": "Lead", "p2p": 3658},
                    {"id": n.id, "name": "PlayerA", "p2p": 3659},
                    {"id": n.id, "name": "Dup", "p2p": 3660},
                ],
            })
            n.on_propose(lead, {
                "wid": 100,
                "blob": mp_p2p.b64(blob),
                "players": [
                    {"id": lead_id, "name": "Lead", "p2p": 3658},
                    {"id": n.id, "name": "PlayerA", "p2p": 3659},
                    {"id": "bad-id", "name": "Bad", "p2p": 3660},
                ],
            })
            return set(n.peers), sent, bad_punching, valid_punched

        peers, sent, bad_punching, valid_punched = r.call(run_case)
        self.assertEqual(peers, {"b" * 16, "0" * 16})
        self.assertEqual(sent, [("0" * 16, "reject"), ("0" * 16, "reject")])
        self.assertEqual(bad_punching, set())
        self.assertTrue(valid_punched)

    def test_the_signaling_port_when_udp_cannot_have_it(self):
        # The number the signaling server's TCP got, refused to UDP (Windows keeps ranges of ports by protocol): the
        # node takes another for both, and the game is welcomed there.
        tried = []
        with sig_t.refusing_udp(True, tried):
            r = self.node("PlayerA")
        self.assertGreaterEqual(len(tried), 2)                      # the second can be taken by chance as well
        self.assertEqual(r.ports[2], tried[-1])
        self.signaling(r, "PlayerA", 3658)

    def test_a_game_that_stops_searching_is_left_out(self):
        a, b = self.node("PlayerA"), self.node("PlayerB", 3659)
        self.link(a, b)
        ga, gb = self.game(a, 11, "PlayerA"), self.game(b, 22, "PlayerB")
        ga.search(10, 2, 2)
        time.sleep(0.3)
        ga.close()                                                 # A's game leaves before B searches
        time.sleep(0.5)
        gb.search(10, 2, 2)
        with self.assertRaises((TimeoutError, socket.timeout)):
            gb.recv_kind(mp_sam.WORLD_RESERVED, timeout=2.5)


if __name__ == "__main__":
    unittest.main()
