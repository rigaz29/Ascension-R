"""Multiplayer with no host (docs/notes/2026-11-22-multiplayer-phase6.md, phase7.md): the node each player's game
runs when the launcher's Multiplayer is on Auto (scripts/mp_node.py auto), and the community node anyone can run.

On this PC the node is the game's matchmaker (SAM) and signaling server, as a host's node is (phase 5), but for its
own game only. With the other players' nodes it keeps a network of its own, on one UDP socket: it finds them through
the BitTorrent DHT (mp_dht.py: every node announces itself under one key and looks up the others), on this PC's
network by multicast, and at the nodes the settings name; then every node says hello to the ones it found and pings
them now and then.

Getting through routers (phase 7). A node asks its router to forward its port (UPnP, mp_upnp.py), and once the router
has (with the address outside the DHT sees), it gives the others that address and port itself (in hello, in what
nodes tell of it, on the DHT): a router may still send the node's own packets out from another port, which is no way
in. It says how it can be reached: open (a forwarded port, a community node), easy (the DHT saw it at one port: a router that maps by
source) or hard (one that maps by destination). Nodes tell each other which nodes they know; a node that hears of
one it does not know asks the node that knows it for an introduction, and both then say hello to each other's
addresses (the one the introducer sees and their own network's) for a few seconds: two easy routers let that
through. When nothing gets through, the two talk through the node that introduced them, which carries their
messages and their games' datagrams (a few pairs at most).

Quick Play: a node whose game searches tells every node it knows, again every two seconds. The node with the smallest
id among the players searching together leads: it picks the game mode as our matchmaker does (mp_sam.py), builds the
world (its own player first: the host) and proposes it; a node that is searching and not promised elsewhere accepts;
with every yes the leader commits, and every node gives its game the same world. A no or no answer ends the proposal
and the leader tries again without the node that said no. Players in Quick Play fill up a world of players who chose
their mode when more of them all get a match that way (mixed_world).

Who is online: every node says what its player is doing (ready: the node runs, in the launcher or the game; lobby:
the game is in the multiplayer menu; searching: Quick Play; playing: a match), in its hello, its pings (and at once
when it changes) and in what other nodes tell of it; the node writes the players it knows of into a file the
launcher shows (status_file). A node that is asked to stop (stop_file appears) says goodbye first, so the others
take it off their lists at once instead of after a minute of silence.

Chat (chat_dir): messages of the players to all others on Auto, or to one (chat_private), mp_chat.py.

Signaling: in a world, each other player is a RemotePlayer of the node's signaling server. Its messages
(ACTIVATED, DEACTIVATED, GONE, MOVED) go to the node it plays behind, which hands them to its game with the address
it sees our node at; datagrams the runtime relays (two games that cannot reach each other) go the same way.

Messages, on UDP: b"ASCR" and then
    1 JSON, with the sender's id
    2 from (16) to (16) and a game datagram the runtime relays
    3 to (8, a node id) and a message of kind 2 for the node that carries it on: from a node to the one between
    4 from (8) and that message: from the node between to the one it is for
"""
import argparse
import asyncio
import base64
import json
import os
import random
import re
import signal
import socket
import struct
import sys
import threading
import time
import types

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "ps3recomp", "tools"))
import mp_chat  # noqa: E402
import mp_dht  # noqa: E402
import mp_reach  # noqa: E402
import mp_sam  # noqa: E402
import mp_upnp  # noqa: E402
import np_signaling_server as nss  # noqa: E402

MAGIC = b"ASCR"
V_JSON, V_RELAY, V_FWD, V_FWDED = 1, 2, 3, 4
PROTOCOL = 1
KEY = mp_dht.key("ascension-r/multiplayer/%d" % PROTOCOL)   # what every node announces on the DHT
KEY_COMMUNITY = mp_dht.key("ascension-r/community/%d" % PROTOCOL)     # and a community node under this one too
NODE_PORT = 36102
LAN_GROUP, LAN_PORT = "239.255.65.82", 36103                 # the nodes on this PC's network
PING_EVERY, PEER_TIMEOUT = 15.0, 60.0
TICK = 0.25
# In a match (#80): the game gives a player up after some seconds without data (MatchConfig.json). With none for
# SILENT_AFTER its node is asked for an answer the way we go to it; none in ANSWER_IN, and every other way is asked,
# again each WAYS_EVERY. A way just taken stays for WAY_STAYS: the answers over the others come in after it.
SILENT_AFTER, ANSWER_IN, WAYS_EVERY, WAY_STAYS, WAYS_MAX = 1.5, 1.0, 1.0, 2.0, 6
# How the line to each player of the match is, for the log: asked each LINE_ASK, written each LINE_SAY. An answer later
# than LINE_LATE counts as none, and the hour of a gap is told from LINE_GAP on.
LINE_ASK, LINE_SAY, LINE_LATE, LINE_GAP = 2.0, 60.0, 5.0, 0.5
SEARCH_EVERY, SEARCH_TIMEOUT = 2.0, 7.0
PROPOSE_TIMEOUT, LOCK_TIMEOUT, BUSY = 2.5, 4.0, 5.0
LAN_EVERY, CONTACT_AGAIN = 5.0, 30.0
DHT_EVERY, DHT_SEARCHING_EVERY, POKE_EVERY = 120.0, 30.0, 5.0   # searching, or knowing no other node (#80)
GOSSIP_EVERY, GOSSIP_MAX = 20.0, 32
LEFT_FOR = 120.0               # what others still tell of a node that said goodbye is not taken: they drop it by then
PUNCH_FOR, PUNCH_EVERY, INTRO_AGAIN = 4.0, 0.25, 60.0
WAY_UNKNOWN = 300              # ms taken for a stretch nobody has said the time of (a node up to 0.7.3)
WAY_PICK_MAX = 800             # ms: a node someone chose carries them up to there. The game puts a player out at 1000
KEPT_MAX, KEPT_FOR = 8, 14 * 86400      # community nodes said hello to at once the next time: how many, how long
WAYS_LOOK, WAY_GAIN, WAY_SHARE = 5.0, 20, 0.8   # another node between, once it is quicker by so many ms and to that share
INTRO_AGAIN_CARRIED = 600.0   # a node reached through another: a direct path tried again this seldom
RELAY_PAIRS = 12                   # the pairs of nodes one node carries games for at a time (four players: 6 pairs)
MESSAGE_PAIRS = 64                 # and the pairs it carries only the nodes' own messages for
# A community node is there for people nobody knows, so nobody may take it all, nor have it flood another's address:
NODES_MAX, NODES_PER_IP = 400, 24           # a provider may have many players behind one address
SAY_RATE, SAY_BURST = 8 * 1024, 64 * 1024   # bytes a second of the nodes' own messages to one address
GAME_RATE, GAME_BURST = 64 * 1024, 128 * 1024       # and of a pair's game; a match of two took under 5 KB/s
COMMUNITY_PAIRS = 64                        # the pairs it carries games for, unless told (eight players: 28 pairs)
TITLE_MAX = 24                              # letters of the name its owner gives it
COMMUNITY_EVERY = 600.0                     # announced under KEY_COMMUNITY
CHECK_AGAIN, CHECK_PROVEN = 1800.0, 21600.0     # whether its port is reached, asked again: until it is, and after
TOTALS_EVERY = 3600.0
# A community node beside a player's own, switched on in the launcher: it is given out only while it is proven that the
# internet reaches it, asked again at these: while it does, once it did not (one more no ends it), and until it does.
HOME_PORT, HOME_PAIRS = 36104, 24
HOME_PROVEN, HOME_DOUBT, HOME_AGAIN = 3600.0, 60.0, 300.0
ACTIVATED_AGAIN = (0.5, 1.0, 2.0, 4.0, 8.0, 16.0)   # an activation is said again after these (a datagram may be lost)
UPNP_LEASE, UPNP_RENEW = 3600, 1800
MAX_PLAYERS = 8
STATES = ("ready", "lobby", "searching", "playing")
# The first eight bytes a game sends its matchmaker: a hash of its multiplayer data, and 80000817. No world takes two
# that differ. The discs of every region give the same (issues #80, #122): known before this PC's game has said its own.
BUILDS = dict.fromkeys(("BCES01741", "BCUS98232", "BCAS25016"), "2a5752d180000817")
# What nodes up to 0.7.4 say of a US disc that has not searched yet. It was a game with Sony's old patches.
GUESSED = "0afeda4080000817"


def build_of(v):
    return v if isinstance(v, str) and len(v) == 16 and all(c in "0123456789abcdef" for c in v) else None


def id_of(v):
    """A node's id as another node says it, or None."""
    return v if isinstance(v, str) and re.fullmatch("[0-9a-f]{16}", v) else None


def told_build(v):
    """A build as a node says it, not as its game's search does: None for the old guess."""
    return None if v == GUESSED else build_of(v)


def b64(b):
    return base64.b64encode(b).decode("ascii")


def unb64(s, n=None):
    try:
        b = base64.b64decode(s, validate=True)
    except (ValueError, TypeError):
        return None
    return b if n is None or len(b) == n else None


def is_near(ip):
    """An address of this PC or of a network at home: of no use to a node on the internet."""
    return ip.startswith("127.") or mp_upnp.is_private(ip)


def title_of(v):
    """A community node's name as its owner gave it, fit for one line of a list; "" for none."""
    return " ".join("".join(c for c in v if c.isprintable()).split())[:TITLE_MAX] if isinstance(v, str) else ""


def addr_of(v):
    """An (ip, port) a message gave as [ip, port], or None."""
    try:
        ip, port = v
        socket.inet_aton(ip)
        port = int(port)
        return (ip, port) if 0 < port < 65536 and ip.count(".") == 3 else None
    except (TypeError, ValueError, OSError):
        return None


def local_addresses():
    """This PC's IPv4 addresses on its networks (not loopback or self-assigned)."""
    try:
        ips = socket.gethostbyname_ex(socket.gethostname())[2]
    except OSError:
        return []
    return [ip for ip in ips if not ip.startswith(("127.", "169.254."))][:4]


def keep_hearing(transport):
    """Windows reports a datagram that found nobody at its port (a player who left) as an error of the next receive, and
    asyncio of some Pythons (3.12.10, 3.14.3) then stops receiving for good: the socket is told not to report it."""
    if sys.platform != "win32":
        return
    import ctypes
    off, got = ctypes.c_ulong(0), ctypes.c_ulong(0)
    ioctl = ctypes.windll.ws2_32.WSAIoctl
    ioctl.argtypes = [ctypes.c_size_t, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong,
                      ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
    for code in (0x9800000C, 0x9800000F):       # SIO_UDP_CONNRESET, SIO_UDP_NETRESET
        ioctl(transport.get_extra_info("socket").fileno(), code, ctypes.byref(off), 4, None, 0, ctypes.byref(got),
              None, None)


def own_socket(port):
    """A UDP socket on that port of every address, and nobody else's: Windows lets another one have the same port on
    127.0.0.1 alone (a signaling server's, of a node on this PC), and what is sent there then never comes in here."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        if sys.platform == "win32":
            s.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        s.bind(("0.0.0.0", port))
        s.setblocking(False)
        return s
    except OSError:
        s.close()
        raise


class Buckets:
    """At most rate bytes a second for each key, and burst at once."""

    def __init__(self, rate, burst):
        self.rate, self.burst, self.left = rate, burst, {}

    def take(self, key, n):
        now = time.monotonic()
        have, at = self.left.get(key, (self.burst, now))
        have = min(self.burst, have + (now - at) * self.rate)
        ok = have >= n
        self.left[key] = (have - n if ok else have, now)
        if len(self.left) > 4096:       # the full ones are as good as new
            self.left = {k: (h, t) for k, (h, t) in self.left.items() if h + (now - t) * self.rate < self.burst}
        return ok


class Peer:
    """Another player's node: reached at addr, or through the node via when nothing got through."""

    def __init__(self, nid, addr):
        self.id, self.addr = nid, addr
        self.via = None
        self.public = None          # its address as the node that told us of it sees it
        self.heard = None           # where a message of its own came from while we go through via
        self.forwarded = None       # the address and port its router forwards to it (UPnP), as it said
        self.outside = None         # its address as the internet sees it, as it said: for one we see at a near one
        self.name = ""
        self.nat = "?"
        self.lan = []
        self.relays = False         # it carries other nodes' messages
        self.knows = {}             # the nodes it told us it knows: id -> what it said of them
        self.state = "ready"        # what its player is doing (STATES)
        self.last = self.pinged = self.gossiped = time.monotonic()
        self.rtt = None             # ms there and back, when we reach it ourselves
        self.asked = None           # (mark, when) of the ping whose answer says so
        self.numbers = False        # its answers say which ping they are to (0.7.4 on)
        self.froms = {}             # the addresses its own messages came straight from -> when the last one did
        self.spoke = False          # it said hello itself: not only heard of, or taken to be behind another node
        self.doubted = -1e9         # when another node came with its player's name: it may be what is left of that one
        self.ways = False           # it understands "way" messages (0.7.2)
        self.way_at = -1e9          # when a way to it was last taken in a match
        self.pick = None            # the community node its player chose, by its id
        self.chat = False           # it takes chat messages (since 0.7.6)
        self.title = ""             # a community node's name, and how many players it says are on it (since 0.7.4)
        self.guests = None
        self.build = None           # its game's multiplayer data (BUILDS), once it said so or searched
        self.search = None          # its game's search while it searches (the message)
        self.search_from = 0.0      # ...since when
        self.search_at = 0.0
        self.busy_until = 0.0       # said no to a world, or did not answer: not proposed to before then

    def ip(self):
        return (self.addr or self.public or ("0.0.0.0", 0))[0]

    def answers(self):
        """It said hello itself, and something since a node with the same name came."""
        return self.spoke and self.last >= self.doubted


class Line:
    """The line to one player of our match since the log last told of it: how long an answer of its node takes, the
    game datagrams both ways, the longest time without one, and how many of its never came in (its node says how many it
    sent). A report said who was in a match and not how it went (issue #80)."""

    def __init__(self):
        self.since = None               # when this stretch began; None while the games are not connected
        self.asked, self.next = {}, 0.0         # number of a question -> when; when the next is due
        self.last = {}                  # "in", "out" -> when the last datagram was
        self.theirs = None              # [what its node had sent, what had come in] at the start, and now
        self.fresh(None)

    def fresh(self, now):
        self.since = now
        self.ms, self.silent = [], 0
        self.count = {"in": 0, "out": 0}
        self.gap = {"in": (0.0, ""), "out": (0.0, "")}
        if self.theirs is not None:
            self.theirs[0] = self.theirs[1]

    def stop(self):
        self.asked.clear()
        self.last.clear()
        self.theirs = None
        self.fresh(None)

    def passed(self, way, now):
        if self.since is not None:
            self.count[way] += 1
            self.waited(way, now)
            self.last[way] = now

    def waited(self, way, now):
        gap = now - self.last.get(way, now)
        if gap > self.gap[way][0]:
            self.gap[way] = (gap, time.strftime("%H:%M:%S"))

    def answered(self, n, now):
        t = self.asked.pop(n, None)
        if t is not None:
            if now - t <= LINE_LATE:
                self.ms.append((now - t) * 1e3)
            else:
                self.silent += 1

    def told(self, sent, got):
        """Its node has sent so many of its game's datagrams, and so many are here."""
        if self.theirs is None or sent < self.theirs[1][0]:
            self.theirs = [(sent, got), (sent, got)]
        self.theirs[1] = (sent, got)

    def text(self, now):
        for n in [n for n, t in self.asked.items() if now - t > LINE_LATE]:
            del self.asked[n]
            self.silent += 1
        long = max(now - self.since, 0.001)
        part = []
        if self.ms:
            ms = sorted(self.ms)
            part.append("%.0f ms there and back, at most %.0f" % (ms[len(ms) // 2], ms[-1]))
        if self.silent:
            part.append("%d of %d questions not answered" % (self.silent, self.silent + len(self.ms)))
        if not self.count["in"] and not self.count["out"] and not self.last:
            part.append("no game data through this node: the games reach each other themselves, or send nothing")
        for way in ("in", "out") if self.last else ():
            self.waited(way, now)
            gap, at = self.gap[way]
            part.append("%.0f/s %s, longest gap %.0f ms%s" % (
                self.count[way] / long, way, gap * 1e3, " at " + at if gap >= LINE_GAP else ""))
        if self.theirs is not None and self.theirs[1][0] > self.theirs[0][0]:
            sent, got = (b - a for a, b in zip(*self.theirs))
            part.append("%d of %d lost on the way in" % (max(sent - got, 0), sent))
        return "; ".join(part)


class RemotePlayer:
    """A player of the signaling server whose game is behind another node: its messages and the datagrams relayed to
    it go to that node, which hands them on."""
    remote = True

    def __init__(self, node, peer, name, port):
        self.node, self.known = node, peer
        self.name, self.port = name, port
        self.ip = peer.ip()
        self.server_ip = "0.0.0.0"    # what a message to it says of our player's address: its node puts its own in
        self.local_ip = None
        self.udp = None
        self.token = 0
        self.activated = set()
        self.sent = self.got = 0      # game datagrams relayed to it and from it
        self.got_at = 0.0             # when the last one came
        self.asked = None             # its node asked for an answer since they stopped: when
        self.ways_at = 0.0            # and when every way to it was last asked
        self.answers = False          # said once in the log: its node answers, its game sends nothing
        self.said = None              # our player's activation of it, said again for a while: [payload, since, times]
        self.line = Line()

    @property
    def peer(self):
        """Its node: the one we know now, when it was lost and met again since the world was made."""
        return self.node.peers.get(self.known.id, self.known)

    def send(self, kind, payload=b""):
        if kind == nss.ACTIVATED:
            self.said = [payload, time.monotonic(), 0]
        elif kind in (nss.DEACTIVATED, nss.GONE):
            self.said = None
        self.node.sig_out(self.peer, self.name, kind, payload)

    def say_again(self, now):
        if self.said and self.said[2] < len(ACTIVATED_AGAIN) and now - self.said[1] >= ACTIVATED_AGAIN[self.said[2]]:
            self.said[2] += 1
            self.node.sig_out(self.peer, self.name, nss.ACTIVATED, self.said[0])

    def where_for(self, viewer):
        return self.peer.ip(), self.port

    def endpoint_for(self, viewer):
        a, port = self.where_for(viewer)
        return nss.ip4(a) + struct.pack(">H", port)

    def address_for(self, viewer):
        return self.where_for(viewer)[0]

    def relay_ready(self):
        return True

    def relayed_from(self, sender, payload, transport):
        self.sent += 1
        self.line.passed("out", time.perf_counter())
        self.node.relay_out(self.peer, sender.name, self.name, payload)


def kind_of(m):
    """What a search is for: the mode its player chose; None for Quick Play, which takes any."""
    return None if m["quick"] else m["mode"]


def range_of(m):
    """The least and the most players a search's mode takes."""
    least, most = m.get("minp"), m.get("maxp")
    ok = isinstance(least, int) and isinstance(most, int) and 2 <= least <= most <= MAX_PLAYERS
    return (least, most) if ok else (2, 2)


def mixed_world(group):
    """The nodes of a world of players in Quick Play and players who chose a mode, that one's; () when there is none.

    Quick Play takes any mode, so it can fill up a chosen one: with few players online the two never met (issue #122).
    Only when more players get a match that way than with each kind for itself: nobody loses one by it. Every node works
    this out from the searches it knows, so all of them come to the same. Up to 0.7.4 a node knows nothing of this and
    would wait or lead without it: only those who say "mix" are in one."""
    group = sorted(group, key=lambda g: g[0])
    size = lambda g: sum(m["count"] for _, m in g)
    played = lambda g, least, most: min(size(g), most) if size(g) >= least else 0
    quick, chosen = [g for g in group if g[1]["quick"]], {}
    for g in group:
        if not g[1]["quick"]:
            chosen.setdefault(g[1]["mode"], []).append(g)
    alone = {mode: played(g, *range_of(g[0][1])) for mode, g in chosen.items()}
    best, most_played = (), played(quick, 2, MAX_PLAYERS) + sum(alone.values())
    for mode in sorted(chosen):
        least, most = range_of(chosen[mode][0][1])
        world = []
        for g in chosen[mode] + quick:
            if g[1].get("mix") and size(world) + g[1]["count"] <= most:
                world.append(g)
        if size(world) < least or len({bool(m["quick"]) for _, m in world}) < 2:
            continue
        n = size(world) + played([g for g in quick if g not in world], 2, MAX_PLAYERS) + sum(alone.values()) - alone[mode]
        if n > most_played:
            best, most_played = tuple(nid for nid, _ in world), n
    return best


class Matchmaker(mp_sam.Matchmaker):
    """The game's matchmaker: its search goes to the node, and the world the nodes agree on comes back to it."""

    def __init__(self, node, quick_wait, log):
        super().__init__(quick_wait=quick_wait, log=log)
        self.node = node

    async def searched(self, s):
        self.queue = [s]
        self.node.start_search(s)

    def gone(self, conn):
        if self.node.local is not None and self.node.local.conn is conn:
            self.node.cancel_search("its game stopped searching")
        self.queue = [q for q in self.queue if q.conn is not conn]
        if conn.closed:
            self.node.say_world()
            self.node.set_playing(False)

    def session_opened(self, conn, service):
        if service == mp_sam.GAME_TRACKER:
            self.node.set_playing(True)
        self.node.presence()

    def session_closed(self, conn, service):
        if service == mp_sam.GAME_TRACKER:
            self.node.set_playing(False)

    def deliver(self, q, wid, blob):
        q.conn.send(mp_sam.WORLD_RESERVED, struct.pack(">IHB", wid, len(blob), 0) + blob)
        q.conn.world = wid
        self.queue = [x for x in self.queue if x is not q]

    def update(self, q, mode, entries):
        ids = b"".join(e[8:24] for e in entries)
        q.conn.send(mp_sam.SEARCH_UPDATE, struct.pack(">H", 2 + len(ids)) + bytes([mode, len(entries)]) + ids)


class Socket(asyncio.DatagramProtocol):
    def __init__(self, node):
        self.node = node

    def connection_made(self, t):
        keep_hearing(t)
        self.node.t = t

    def datagram_received(self, data, addr):
        self.node.received(data, addr[:2])

    def error_received(self, exc):
        pass


class Lan(asyncio.DatagramProtocol):
    def __init__(self, node):
        self.node = node

    def datagram_received(self, data, addr):
        self.node.lan_heard(data, addr[:2])

    def error_received(self, exc):
        pass


class Node:
    def __init__(self, name, log=lambda text: None, p2p_port=3658, node_port=NODE_PORT, lan=True, dht=True,
                 dht_cache=None, quick_wait=5.0, boot=None, private=False, nodes=(), relays=True, upnp=False,
                 community=False, direct=True, status_file=None, stop_file=None, game=None, build_file=None,
                 pairs=None, title="", home=False, stun=None, nodes_file=None, pick_file=None, chat_dir=None,
                 chat_private=True):
        self.title = title_of(title)    # a community node's name
        self.id = os.urandom(8).hex()
        self.name, self.log, self.p2p_port = name, log, p2p_port
        self.want_port, self.use_lan, self.use_dht, self.use_upnp = node_port, lan, dht, upnp
        self.dht_cache, self.boot, self.private = dht_cache, boot, private
        self.nodes = list(nodes)        # (host, port): nodes the settings name (a community node)
        self.node_addrs = set()         # their addresses, once looked up
        self.direct = direct            # off (tests): no node but the named ones is reached itself
        self.status_file = status_file  # where the players this node knows of are written (the launcher reads it)
        self.stop_file = stop_file      # its appearing asks the node to stop
        self.game, self.build_file = game, build_file   # this PC's title, and where its game's build is kept
        self.build = self.read_build()
        self.nodes_file = nodes_file    # the community nodes it reached, for its next start
        self.kept = self.read_kept()    # address -> [name, when it last answered]
        self.pick_file = pick_file      # the community node its player chose in the launcher, which writes it
        self.pick, self.pick_text, self.pick_looked = None, "", -1e9
        self.pick_said = None           # the id of that node, as the others were told it
        self.looked_at = None           # when the first look-up on the DHT that got answers ended
        self.stopped = False
        self.playing = False            # our game is in a match
        self.said_state = "ready"
        self.said_twin = False
        self.left = {}              # the nodes that said goodbye -> when: an id is one start's, so it does not come back
        self.status_written = None
        self.relays = relays or community
        self.community = community      # no game here: it introduces nodes and carries their messages
        self.pairs = pairs or (COMMUNITY_PAIRS if community else RELAY_PAIRS)
        self.say_limit = Buckets(SAY_RATE, SAY_BURST) if community else None
        self.game_limit = Buckets(GAME_RATE, GAME_BURST) if community else None
        self.reach = None               # the question whether anyone reaches our port (a community node)
        self.home = home                # a community node on a player's PC: not up before its port is proven to be reached
        self.up = not home
        self.kin = None                 # the player's node and the community node of one PC know each other
        self.home_state = "checking" if home else None      # checking, open, closed, shared, unknown; taken: no port
        self.stun = stun                # tests: the servers it asks
        self.router_asked = False       # the router said yes or no to the port, or there is none that does
        self.public_tasks = []
        self.outside = None             # our address as the internet sees it, when it is one for everybody
        self.reached = None             # how we know that someone does: "servers", "player"
        self.totals = {"nodes": 0, "bytes": 0, "datagrams": 0, "over": 0}      # since the last line about them
        self.totals_at = time.monotonic()
        self.nat = "open" if community else "?"
        self.lan_addrs = []
        self.peers = {}
        self.contacted = {}             # address -> when we last said hello there
        self.punching = {}              # node id -> {addrs, until, next, via, name}
        self.intro_asked = {}           # node id -> when we last asked for it
        self.ticked, self.late, self.lines_at = None, 0.0, None     # the match's lines in the log: see lines()
        self.carrying = {}              # (id, id) -> when we last carried a message between the two
        self.carrying_games = {}        # the same for their games' datagrams
        self.refused_at = -1e9
        self.ways_looked = 0.0
        self.probed = {}                # address -> when a player of our match was last asked for an answer there
        self.dropped = {}               # (node id, why) -> when we last said that its game data is dropped
        self.dht_found, self.poked = [], 0.0
        self.search = None              # our game's search, as the others are told it
        self.search_since = self.search_sent = 0.0
        self.local = None               # that search (mp_sam), whose connection gets the world
        self.lock = None                # {wid, leader, until, players, blob}: a world we said yes to
        self.proposal = None            # ours, while the others answer
        self.next_propose = 0.0
        self.world = None
        self.last_update = None
        self.lan_sent = 0.0
        self.t = self.lan_t = self.sig_udp = None
        self.dht = None
        self.gateway = self.gateway_ip = None
        self.forwarded = None           # (ip, port) our router forwards to this node (UPnP), once it is public
        self.mm = Matchmaker(self, quick_wait, log)
        self.srv = nss.Server(lambda text: log("[signaling] " + text))
        self.servers = []
        self.tasks = []
        self.ports = (0, 0, 0, 0)
        self.chat = mp_chat.Chat(self, chat_dir, Buckets, chat_private) if chat_dir and not community else None

    # -- start ------------------------------------------------------------------------------------------------------

    async def start(self, sam_port=10070, geo_port=10012, sig_port=nss.DEFAULT_PORT):
        """The game's matchmaker and signaling server on this PC (each port, or any when it is taken; none for a
        community node), the node's socket (NODE_PORT, or any), the LAN, the DHT and the router. The ports taken:
        (sam, geo, signaling, node)."""
        loop = asyncio.get_running_loop()

        async def server(handler, port):
            try:
                return await asyncio.start_server(handler, "127.0.0.1", port)
            except OSError:
                return await asyncio.start_server(handler, "127.0.0.1", 0)

        async def signaling(port):
            """The signaling server's TCP and UDP, on one number as the game has them: port, or another when it is
            taken, or when UDP cannot have it (Windows keeps ranges of ports by protocol, for Hyper-V and the like)."""
            for attempt in range(nss.PORT_TRIES):
                sig = await server(lambda r, w: nss.Player(self.srv, r, w).run(), nss.port_to_try(attempt, port))
                number = sig.sockets[0].getsockname()[1]
                try:
                    udp, _ = await loop.create_datagram_endpoint(lambda: nss.Udp(self.srv),
                                                                 local_addr=("127.0.0.1", number))
                    keep_hearing(udp)
                    return sig, udp, number
                except OSError:
                    sig.close()
                    await sig.wait_closed()
            raise OSError("no port that both TCP and UDP can have for the signaling server")
        front = (0, 0, 0)
        if not self.community:
            sam = await server(lambda r, w: mp_sam.Client(self.mm, r, w).run(), sam_port)
            geo = await server(mp_sam.geo, geo_port)
            sig, self.sig_udp, sport = await signaling(sig_port)
            self.srv.udp_port = sport
            self.servers = [sam, geo, sig]
            front = (sam.sockets[0].getsockname()[1], geo.sockets[0].getsockname()[1], sport)
        try:
            await loop.create_datagram_endpoint(lambda: Socket(self), sock=own_socket(self.want_port))
        except OSError:
            if self.community:
                raise
            await loop.create_datagram_endpoint(lambda: Socket(self), sock=own_socket(0))
        self.port = self.t.get_extra_info("sockname")[1]
        self.lan_addrs = [[ip, self.port] for ip in local_addresses()]
        if self.use_lan:
            await self.lan_start(loop)
        if self.use_dht:
            self.dht = mp_dht.Dht(lambda d, a: self.t.sendto(d, a), self.log, self.dht_cache,
                                  boot=self.boot or mp_dht.BOOTSTRAP, private=self.private)
            if self.up:
                self.announce()
            if self.community and not self.home:
                self.tasks.append(asyncio.ensure_future(self.reach_loop()))
        if self.home:
            self.tasks.append(asyncio.ensure_future(self.home_loop()))
        if self.use_upnp:
            self.tasks.append(asyncio.ensure_future(self.upnp_loop()))
        if self.nodes:
            self.tasks.append(asyncio.ensure_future(self.nodes_loop()))
        self.started = time.monotonic()
        if self.use_dht and self.direct and self.kept:
            self.tasks.append(asyncio.ensure_future(self.kept_loop()))
        self.tasks.append(asyncio.ensure_future(self.ticker()))
        self.ports = front + (self.port,)
        self.log("%s %s%s: %snode port %d%s%s%s%s" % (
            "community node" if self.community else "node", self.id[:8], "" if self.community else " for " + self.name,
            "" if self.community else "matchmaker %d, geo %d, signaling %d on this PC; " % front, self.port,
            ", LAN" if self.use_lan else "", ", DHT" if self.use_dht else "", ", UPnP" if self.use_upnp else "",
            ", carries for others" if self.relays else ""))
        return self.ports

    async def lan_start(self, loop):
        """Multicast: the nodes on this network say where they are. The listening socket shares its port with the
        other nodes on this PC."""
        try:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            s.bind(("", LAN_PORT))
            s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                         socket.inet_aton(LAN_GROUP) + socket.inet_aton("0.0.0.0"))
            s.setblocking(False)
            self.lan_t, _ = await loop.create_datagram_endpoint(lambda: Lan(self), sock=s)
            out = self.t.get_extra_info("socket")
            out.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
            out.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 1)
        except OSError as e:
            self.use_lan = False
            self.log("no LAN discovery: %s" % e)

    def close(self):
        for s in self.servers:
            s.close()
        for c in list(self.mm.clients):
            c.w.close()
        for pl in list(self.srv.players.values()):
            if not getattr(pl, "remote", False) and getattr(pl, "w", None) is not None:
                pl.w.close()
        for t in self.tasks + self.public_tasks:
            t.cancel()
        for t in (self.t, self.lan_t, self.sig_udp):
            if t:
                t.close()
        if self.dht:
            self.dht.save_cache()
        if self.gateway:   # the router's mapping goes now; a node that is killed leaves it to run out
            threading.Thread(target=self.unmap, args=(self.gateway, self.port), daemon=True).start()

    @staticmethod
    def unmap(gateway, port):
        try:
            gateway.delete(port)
        except mp_upnp.Error:
            pass

    # -- messages ---------------------------------------------------------------------------------------------------

    b64, unb64 = staticmethod(b64), staticmethod(unb64)

    def send_json(self, addr, /, **m):
        m["id"] = self.id
        try:
            data = MAGIC + bytes([V_JSON]) + json.dumps(m, separators=(",", ":")).encode()
            if self.say_limit is None or self.say_limit.take(addr[0], len(data)):
                self.t.sendto(data, addr)
        except (OSError, AttributeError, TypeError):
            pass

    def send_to(self, p, /, **m):
        """A message to a node: to its address, or through the node between when it has none."""
        if p.via is not None:
            m["id"] = self.id
            self.send_json(p.via.addr, t="fwd", to=p.id, m=m)
        elif p.addr is not None:
            self.send_json(p.addr, **m)

    def to_all(self, **m):
        for p in list(self.peers.values()):
            self.send_to(p, **m)

    def hello(self, re):
        return {"t": "hello", "name": self.name, "v": PROTOCOL, "re": re, "nat": self.nat, "lan": self.lan_addrs,
                "relays": self.relays, "state": self.state(), "fwd": list(self.forwarded) if self.forwarded else None,
                "pub": list(self.outside) if self.outside else None, "ways": True, "build": self.build,
                "pick": self.pick_said, "chat": self.chat is not None, **self.about()}

    def about(self):
        """What a community node tells players of itself, for their list of nodes."""
        return {"title": self.title, "players": self.guests()} if self.community else {}

    def guests(self):
        """How many players are on this node: those it reaches itself, and that answer."""
        return sum(p.via is None and p.name != "community" and p.answers() for p in self.peers.values())

    def about_in(self, p, m):
        if p.name == "community" and "players" in m:
            n = m["players"]
            p.title = title_of(m.get("title"))
            p.guests = n if isinstance(n, int) and not isinstance(n, bool) and 0 <= n <= 9999 else None

    def read_build(self):
        """What this title's game said the last time it searched here, or what is known of it."""
        try:
            with open(self.build_file or "", encoding="ascii") as f:
                game, build = f.read().split()
            if game == self.game and build_of(build):
                return build
        except (OSError, ValueError):
            pass
        return BUILDS.get(self.game)

    def set_build(self, build):
        if build == self.build:
            return
        self.build = build
        self.to_all(t="ping", state=self.state(), build=build)
        if self.game and self.build_file:
            try:
                with open(self.build_file, "w", encoding="ascii", newline="\n") as f:
                    f.write("%s %s\n" % (self.game, build))
            except OSError:
                pass

    def other_build(self, build):
        """Whether a game of that build never meets ours: both known, and not the same."""
        return build is not None and self.build is not None and build != self.build

    def state(self):
        if self.community:
            return "ready"
        if self.playing:
            return "playing"
        if self.search:
            return "searching"
        return "lobby" if self.mm.clients else "ready"

    def set_playing(self, on):
        if self.playing != on:
            self.playing = on
            self.presence()

    def presence(self):
        """Our player's state to every node at once, when it changed."""
        st = self.state()
        if st != self.said_state:
            self.said_state = st
            self.to_all(t="ping", state=st)

    def players(self):
        """(name, state, how, other, through) of every player this node knows of: reached itself, through another node,
        or heard of from one; other: its game's data is not ours, so no match takes both; through: that node's name.

        A node started again has a new id, and the old one is known for a while yet, here or to others: the player was
        there twice (issue #122). So of the nodes with one name only those that answer count, each of them (two
        players can have one name), and one when none does; with our own name, only those that answer."""
        out, seen, names = [], {self.id}, {self.name.lower()}
        peers = [p for p in self.peers.values() if p.name and p.name != "community"]
        names.update(p.name.lower() for p in peers if p.answers())
        for p in sorted(peers, key=lambda p: (p.name.lower(), not p.spoke, -p.last)):
            seen.add(p.id)
            if not p.answers():
                if p.name.lower() in names:
                    continue
                names.add(p.name.lower())
            out.append((p.name, p.state, "through" if p.via is not None else "direct", self.other_build(p.build),
                        "" if p.via is None else p.via.title if p.via.name == "community" else p.via.name))
        for p in list(self.peers.values()):
            for nid, e in p.knows.items():
                name = str(e.get("name") or "")[:16]
                if nid not in seen and name and name != "community" and name.lower() not in names:
                    seen.add(nid)
                    names.add(name.lower())
                    st = e.get("state") if e.get("state") in STATES else "ready"
                    out.append((name, st, "heard", self.other_build(told_build(e.get("build"))), ""))
        return out

    # -- the community nodes of last time, and the one its player chose --------------------------------------------

    def read_kept(self):
        try:
            with open(self.nodes_file or "", encoding="utf-8") as f:
                rows = json.load(f)
            now, out = time.time(), {}
            for r in rows[:KEPT_MAX]:
                a, at = (str(r["ip"]), int(r["port"])), float(r["seen"])
                if mp_dht.reachable(*a, self.private) and now - KEPT_FOR < at < now + 86400:
                    out[a] = [title_of(r.get("name")), at]
            return out
        except (OSError, ValueError, TypeError, KeyError, AttributeError):
            return {}

    def keep_nodes(self):
        """The community nodes reached now are kept for the next start: a look-up takes up to half a minute."""
        if not self.nodes_file or not self.use_dht:
            return
        now, changed = time.time(), False
        for p in self.peers.values():
            if p.name == "community" and p.via is None and p.spoke and p.answers() and p.addr and \
                    mp_dht.reachable(*p.addr, self.private):
                was = self.kept.get(p.addr)
                if was is None or was[0] != p.title or now - was[1] > 3600:
                    self.kept[p.addr] = [p.title, now]
                    changed = True
        if not changed:
            return
        self.kept = dict(sorted(self.kept.items(), key=lambda e: -e[1][1])[:KEPT_MAX])
        try:
            tmp = self.nodes_file + ".new"
            with open(tmp, "w", encoding="utf-8", newline="\n") as f:
                json.dump([{"ip": a[0], "port": a[1], "name": t, "seen": int(at)} for a, (t, at) in self.kept.items()], f)
            os.replace(tmp, self.nodes_file)
        except OSError:
            pass

    async def kept_loop(self):
        """The nodes of last time, said hello to before the DHT has found anything; a lost hello is said again."""
        for wait in (0.0, 1.5, 4.0, 10.0):
            await asyncio.sleep(wait)
            for a in list(self.kept):
                if self.peer_at(a) is None:
                    self.send_json(a, **self.hello(0))

    def read_pick(self, now):
        """The node its player chose, once a second: host:port in a small file, so that nothing has to start again."""
        if not self.pick_file or now - self.pick_looked < 1.0:
            return
        self.pick_looked = now
        try:
            with open(self.pick_file, encoding="ascii") as f:
                text = f.read(64).strip()
        except (OSError, ValueError):
            text = ""
        if text != self.pick_text:
            self.pick_text = text
            ip, _, port = text.partition(":")
            good = port.isdigit() and mp_dht.reachable(ip, int(port), True)     # one on this network too
            self.pick = (ip, int(port)) if good else None
            self.ways_looked = 0.0
            self.log("a community node was chosen: it is used wherever it can be" if self.pick else
                     "no community node is chosen: the quickest is used")
        if self.pick and (self.use_dht or self.pick in self.node_addrs):
            self.contact(self.pick)         # not when it is reached, nor more than twice a minute

    def picked(self):
        """The chosen node, when it is there now."""
        p = self.peer_at(self.pick) if self.pick else None
        return p if p is not None and p.name == "community" and p.spoke and p.answers() and p.relays else None

    def say_pick(self):
        """The others are told which one it is, so that what they send us goes through it as well."""
        p = self.picked()
        nid = p.id if p is not None else None
        if nid != self.pick_said:
            self.pick_said = nid
            self.ways_looked = 0.0
            if self.pick:
                self.log("the chosen node, %s, is there" % nid[:8] if nid else "the chosen node does not answer: the "
                         "quickest is used")
            self.to_all(t="ping", state=self.state(), pick=nid)

    def chosen_way(self, nid):
        """The node between us and nid that one of the two chose, or None: ours, or the one nid's node says; with two,
        both sides come to the same one by their ids. Not one that does not reach nid, or is too far for the game."""
        q = self.peers.get(nid)
        ours, theirs = self.picked(), self.peers.get(q.pick) if q is not None and q.pick else None
        ok = [p is not None and p.name == "community" and p.via is None and p.addr is not None and p.relays and
              p.answers() and nid in p.knows and self.way_time(p, nid) <= WAY_PICK_MAX for p in (ours, theirs)]
        if ok[0] and ok[1]:
            return ours if self.id < nid else theirs
        return ours if ok[0] else theirs if ok[1] else None

    def looking(self, now):
        """The first look-up is still under way, or what it found has not answered yet."""
        return bool(self.use_dht and self.dht and now - self.started < 90.0 and
                    (self.looked_at is None or now - self.looked_at < 4.0))

    def community_nodes(self):
        """(ms, players, used, name, address, chosen) of every community node this node reaches, the ones in use first,
        then the quickest: ms None until a ping was answered; used: a player goes through it. One up to 0.7.3 says
        neither its name nor its players: those it told us of are counted, and we."""
        out = []
        for p in self.peers.values():
            if p.name == "community" and p.via is None and p.spoke:
                n = p.guests
                if n is None:
                    n = 1 + sum(e.get("name") not in ("", None, "community") for e in p.knows.values())
                used = any(q.via is p and q.name != "community" for q in self.peers.values())
                out.append((None if p.rtt is None else round(p.rtt), n, used, p.title, p.addr, p.addr == self.pick))
        return sorted(out, key=lambda r: (not r[2], r[0] is None, r[0] or 0, r[3]))

    def twin(self):
        """Whether another player online has our player's name. The game tells players apart by it, so no world takes
        both, and neither was told why. A node of ours that was killed is still heard of for a while: it says no hello."""
        return not self.community and any(p.spoke and p.name.lower() == self.name.lower() for p in self.peers.values())

    def write_status(self):
        twin = self.twin()
        if twin != self.said_twin:
            self.said_twin = twin
            self.log("another player online has our online ID, %s: the two are never in one match" % self.name if twin
                     else "no other player online has our online ID any more")
        if not self.status_file:
            return
        rows = self.players()
        clean = lambda s: "".join(c for c in str(s) if c.isprintable() and c not in "\t\r\n")
        text = "me\t%s\t%s\t%d%s\n" % (self.nat, self.state(), len(rows), "\ttwin" if twin else "")
        own = self.kin if self.kin is not None and self.kin.home else None
        if own is not None or self.home_state:
            text += "mine\t%s\t%d\t%d\t%d\n" % ((own or self).home_state, own.guests() if own else 0,
                                               len(own.carrying_games) if own else 0, own.port if own else HOME_PORT)
        if self.looking(time.monotonic()):
            text += "look\n"
        nodes = self.community_nodes()
        if self.pick and not any(r[5] for r in nodes):      # chosen, and not there now
            nodes.insert(0, (None, 0, None, self.kept.get(self.pick, [""])[0], self.pick, True))
        text += "".join("node\t%s\t%d\t%s\t%s\t%s:%d%s\n" % (
            "?" if ms is None else ms, n, "away" if used is None else "used" if used else "-", clean(title), a[0], a[1],
            "\tpick" if chosen else "") for ms, n, used, title, a, chosen in nodes)
        found = [("", self.search)] if self.search else []
        found += sorted((nm for nm in self.searches() if not self.other_build(build_of(nm[1]["build"]))),
                        key=lambda nm: nm[0].lower())
        text += "".join("search\t%s\t%d\t%d\t%d\t%s\n" % (
            ("quick" if m["quick"] else "mode", m["mode"]) + range_of(m) + (clean(name),)) for name, m in found)
        text += "".join("player\t%s\t%s\t%s%s%s\n" % (
            st, how, clean(name), "\tother" if other else "\t" if through else "", "\t" + clean(through) if through else "")
            for name, st, how, other, through in rows)
        if text == self.status_written:
            return
        try:
            tmp = self.status_file + ".new"
            with open(tmp, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
            os.replace(tmp, self.status_file)
            self.status_written = text
        except OSError:
            pass

    def peer_at(self, addr):
        for p in self.peers.values():
            if p.via is None and p.addr == addr:
                return p
        return None

    def received(self, data, addr):
        if data[:1] == b"d":
            if self.dht:
                self.dht.received(data, addr)
            return
        if self.reach is not None and mp_reach.is_answer(data):
            self.reach.received(data, addr)
            return
        if len(data) < 5 or data[:4] != MAGIC:
            return
        kind = data[4]
        if kind == V_JSON:
            try:
                m = json.loads(data[5:])
            except ValueError:
                return
            if isinstance(m, dict) and id_of(m.get("id")) is not None and m["id"] != self.id:
                self.handle(m, addr)
        elif kind == V_RELAY:
            p = self.game_from(data[5:], addr)
            if p is not None:
                self.relay_in(data[5:], p)
        elif kind == V_FWD:
            self.carry_datagram(data[5:], addr)
        elif kind == V_FWDED:
            via = self.peer_at(addr)
            src = self.peers.get(data[5:13].hex()) if len(data) >= 13 else None
            # Whichever node it came through: each side picks its own way to the other, and they may differ (#80).
            if via is not None and data[13:18] == MAGIC + bytes([V_JSON]):
                self.way_in(data[18:], data[5:13].hex(), via)
            elif via is not None and src is not None and data[13:18] == MAGIC + bytes([V_RELAY]):
                src.last = time.monotonic()
                self.relay_in(data[18:], src, "through node %s%s" % (
                    via.id[:8], "" if src.via is via else " (ours goes %s)" % (
                        "through node " + src.via.id[:8] if src.via is not None else "straight to it")))

    def game_from(self, data, addr):
        """The node a game datagram straight from addr is of. One we go through another node to may reach us itself:
        known by its player's name and the address it is seen at, and said hello to, so that we reach it so too."""
        p = self.peer_at(addr) or next((q for q in self.peers.values() if addr in q.froms), None)
        if p is None and len(data) >= 32:
            r = self.srv.players.get(nss.name_of(data[:16]).lower())
            if isinstance(r, RemotePlayer) and addr[0] in (r.peer.ip(), r.peer.heard and r.peer.heard[0]):
                p = r.peer
            if p is not None and self.proves(p):
                self.probe(p, addr)
            else:
                self.contact(addr)
        return p

    def handle(self, m, addr, via=None):
        """A message from the node m names: from addr, or carried by the node via."""
        t = m.get("t")
        if t == "hello":
            self.hello_in(m, addr, via)
            return
        if t == "way":
            self.on_way(m, addr, via)
            return
        p = self.peers.get(m["id"])
        if p is None:
            if via is None:
                self.contact(addr)                   # a node that knows us and we not it: hello (now and then)
            return
        p.last = time.monotonic()
        if via is None:
            self.heard_at(p, addr)
        if via is None and self.proves(p):
            if p.via is not None or p.addr != addr:
                self.probe(p, addr)
        elif via is None and p.via is None:
            self.moved(p, addr)
        elif via is None and p.via is not None:     # it reaches us itself and we go through another: hello, to do as it
            p.heard = addr
            self.contact(addr)
        handler = getattr(self, "on_" + str(t), None)
        if handler:
            try:
                handler(p, m)
            except (KeyError, TypeError, ValueError, AttributeError, IndexError) as e:
                self.log("node %s: %s message not understood (%r)" % (p.id[:8], t, e))

    def heard_at(self, p, addr):
        """A message of p's own came straight from addr."""
        p.froms[addr] = time.monotonic()
        if len(p.froms) > 8:
            del p.froms[min(p.froms, key=p.froms.get)]

    def moved(self, p, addr):
        """A message straight from p, from another address than the one we send to: its router gave it another port, or
        there are two networks between us. Then each side followed the other's address and never met: so the node with
        the higher id holds on to the one it has while p is heard there (up to 0.7.1 neither did)."""
        if p.addr == addr or (p.ways and self.id > p.id and
                              time.monotonic() - p.froms.get(p.addr, -1e9) < SILENT_AFTER):
            return
        self.log("node %s now at %s:%d" % ((p.id[:8],) + addr))
        p.addr = addr

    # -- the way to a player of our match ------------------------------------------------------------------------
    # What comes in one way does not say that we get through there as well, and a match has no time to find out. So a
    # way is asked (n 0), answered the way it came (n 1), which proves it to the node that asked, and that said back
    # (n 2) proves it to the other: both take it. Through a node between, the three go as the game's data does: one
    # that carries messages and has no place for another game does not pass them on.

    def ours(self):
        """Our game at the signaling server, or None."""
        return self.srv.players.get(self.name.lower())

    def plays_with(self, p):
        """Whether p's player is in the world our game is in: a match, or the lobby before the next one, where the
        games keep their connection."""
        if not self.world or not any(x["id"] == p.id for x in self.world["players"]):
            return False
        ours = self.ours()
        return self.playing or (ours is not None and any(isinstance(r, RemotePlayer) and r.known.id == p.id
                                                         for r in ours.activated))

    def proves(self, p):
        return p.ways and self.plays_with(p)

    def say_way(self, p, n, addr, via):
        m = {"t": "way", "n": n, "id": self.id}
        if via is None:
            self.send_json(addr, **m)
            return
        try:
            self.t.sendto(MAGIC + bytes([V_FWD]) + bytes.fromhex(p.id) + MAGIC + bytes([V_JSON]) +
                          json.dumps(m, separators=(",", ":")).encode(), via.addr)
        except (OSError, TypeError):
            pass

    def way_in(self, data, src, via):
        """A question about a way, or an answer to one, that the node via carried from src."""
        try:
            m = json.loads(data)
        except ValueError:
            return
        if isinstance(m, dict) and m.get("t") == "way" and m.get("id") == src and src != self.id:
            self.on_way(m, None, via)

    def probe(self, p, addr):
        now = time.monotonic()
        if now - self.probed.get(addr, -1e9) >= WAYS_EVERY:
            self.probed[addr] = now
            self.say_way(p, 0, addr, None)

    def on_way(self, m, addr, via):
        nid, n = m["id"], m.get("n")
        p = self.peers.get(nid) or next((r.known for r in self.srv.players.values()
                                         if isinstance(r, RemotePlayer) and r.known.id == nid), None)
        if p is None or n not in (0, 1, 2):
            return
        if via is None:
            self.heard_at(p, addr)
        if n == 0:                      # answered in any case: its match may go on when ours is over
            self.say_way(p, 1, addr, via)
        elif self.plays_with(p) and self.take(p, addr, via) and n == 1:
            self.say_way(p, 2, addr, via)

    def take(self, p, addr, via):
        """The way to p from now on, proven both ways; False when one was taken just before."""
        now = time.monotonic()
        same = p.via is via and (via is not None or p.addr == addr) and self.peers.get(p.id) is p
        if not same and now - p.way_at < WAY_STAYS:
            return False
        p.way_at = now
        if not same:
            self.log("node %s (%s) now %s, in the match" % (
                p.id[:8], p.name, "through node " + via.id[:8] if via is not None else "at %s:%d" % addr))
            if via is not None and p.addr is not None:
                p.public = p.addr                   # asked again if this way goes too
            p.via, p.addr = via, addr if via is None else None
            p.last = now
            self.peers[p.id] = p
        return True

    def ask(self, p):
        """An answer from p's node, the way we go to it."""
        if p.ways:
            self.say_way(p, 0, p.addr, p.via)
        else:
            self.send_to(p, t="ping", state=self.state())

    def remote_of(self, p):
        """The players behind p's node."""
        return [r for r in self.srv.players.values() if isinstance(r, RemotePlayer) and r.known.id == p.id]

    def lines(self, now):
        """How the match goes, for the log and so for a problem report: a line each LINE_SAY while games are connected."""
        ours, late = self.ours(), now - self.ticked if self.ticked else 0.0
        self.ticked = now
        self.late = max(self.late, late - TICK)
        playing, ended = [], []
        for r in self.srv.players.values():
            if not isinstance(r, RemotePlayer):
                continue
            if self.world is None or ours is None or r not in ours.activated or ours not in r.activated:
                if r.line.since is not None:
                    ended.append(r)
                continue
            if r.line.since is None:
                r.line.fresh(now)
            playing.append(r)
            if now >= r.line.next and r.peer.numbers:
                r.line.next = now + LINE_ASK
                n = random.getrandbits(32)
                r.line.asked[n] = now
                self.send_to(r.peer, t="ping", state=self.state(), n=n, game=[self.world["wid"], r.sent])
        self.say_rest(ended, now)
        for r in ended:
            r.line.stop()
        if not playing:
            self.lines_at, self.late = None, 0.0
        elif self.lines_at is None:
            self.lines_at, self.late = now + LINE_SAY, 0.0
        elif now >= self.lines_at:
            self.say_lines(playing, now)
            self.lines_at = now + LINE_SAY

    def say_rest(self, players, now):
        """What came after the last whole minute."""
        rest = [r for r in players if r.line.since is not None and now - r.line.since >= LINE_LATE]
        if rest:
            self.say_lines(rest, now)

    def say_lines(self, playing, now):
        self.log("the match, %.0f s: %s; this node at most %.0f ms late" % (
            now - min(r.line.since for r in playing),
            " | ".join("%s, %s: %s" % (r.name, "through node " + r.peer.via.id[:8] if r.peer.via is not None else
                                       "straight", r.line.text(now)) for r in playing), self.late * 1e3))
        self.late = 0.0
        for r in playing:
            r.line.fresh(now)

    def watch(self, r, now):
        """A player whose game data stopped in the match. Its node may still answer (its game stands still, or is
        gone), or the way to it is lost: the node between ended or has no place for another game, a router changed. Then
        every way is asked."""
        p = r.peer
        ours = self.ours()
        if ours is None or r not in ours.activated or ours not in r.activated or now - r.got_at < SILENT_AFTER:
            r.asked, r.answers = None, False
            return
        if r.asked is None:
            r.asked, r.ways_at = now, 0.0
            self.log("no game data of %s for %.1f s: asking its node, %s" % (
                r.name, now - r.got_at, "through node " + p.via.id[:8] if p.via is not None else "straight"))
            self.ask(p)
            return
        last = p.way_at if p.ways else p.last       # when the way we go to it was last proven
        if now - max(last, r.asked) < ANSWER_IN + (WAYS_EVERY if last >= r.asked else 0.0):
            if last >= r.asked:             # the clock of some Pythons stands still for 16 ms: a fast answer
                if not r.answers:
                    r.answers = True
                    self.log("the node of %s answers, its game sends nothing" % r.name)
                if now - r.ways_at >= WAYS_EVERY:
                    r.ways_at = now
                    self.ask(p)
            return
        if now - r.ways_at < WAYS_EVERY:
            return
        r.ways_at = now
        between = sorted((q for q in self.peers.values() if q is not p and q.via is None and q.addr is not None and
                          q.relays), key=lambda q: (p.id not in q.knows, -q.last))[:WAYS_MAX]
        self.log("node %s (%s) does not answer: asking through %d nodes and at its own addresses" % (
            p.id[:8], r.name, len(between)))
        for a in dict.fromkeys(a for a in [p.addr, p.forwarded, p.heard, p.public] + p.lan + list(p.froms) if a):
            if p.ways:
                self.say_way(p, 0, a, None)
            else:
                self.send_json(a, **self.hello(0))
        for q in between:
            if p.ways:
                self.say_way(p, 0, None, q)
            else:                                   # up to 0.7.1: it follows the node a hello comes through
                self.send_json(q.addr, t="fwd", to=p.id, m=dict(self.hello(0), id=self.id))

    def contact(self, addr):
        now = time.monotonic()
        if self.peer_at(addr) is not None or (not self.direct and addr not in self.node_addrs):
            return
        if self.kin is not None and addr in (self.kin.forwarded, self.kin.outside):
            return                  # this PC's other node: reached on this PC, not around by the router
        if now - self.contacted.get(addr, -1e9) < CONTACT_AGAIN:
            return
        self.contacted[addr] = now
        self.send_json(addr, **self.hello(0))

    def hello_in(self, m, addr, via=None):
        if m.get("v") != PROTOCOL or id_of(m.get("id")) is None or \
                (via is None and not self.direct and addr not in self.node_addrs):
            return
        nid = m["id"]
        if not self.up:
            if via is None and not m.get("re"):
                self.came_in(addr)
            if not self.reached:
                return
            self.go_up()
        p = self.peers.get(nid)
        new = p is None
        if new and self.community and not self.has_room(addr if via is None else via.addr):
            return
        if self.community and via is None and not m.get("re"):
            self.came_in(addr)
        if new:
            old = self.peer_at(addr) if via is None else None
            p = self.peers[nid] = Peer(nid, addr if via is None else None)
            if old is not None:                     # its player's node started again and never said goodbye
                self.log("node %s (%s) started again as node %s" % (old.id[:8], old.name, nid[:8]))
                del self.peers[old.id]
                for q in self.peers.values():
                    if q.via is old:
                        q.via = p
                if self.proposal and old.id in self.proposal["members"]:
                    self.abort("%s started again before the world started" % (old.name or old.id[:8]))
        if via is None:
            self.heard_at(p, addr)
            if not new and self.proves(p):
                if p.via is not None or p.addr != addr:
                    self.probe(p, addr)
            elif p.via is None and p.addr is not None:
                self.moved(p, addr)
            else:
                if p.via is not None:
                    self.log("node %s (%s) reached at %s:%d itself" % ((nid[:8], p.name) + addr))
                p.via, p.addr = None, addr
            self.punching.pop(nid, None)
        elif p.via is None and p.addr is not None:
            pass                                    # it reaches us itself: that stays
        elif p.via is not None and self.proves(p):
            pass                                    # in a match the way changes by "way" messages alone
        elif p.via is not None and p.via is not via and p.ways and self.peers.get(p.via.id) is p.via and \
                p.via.via is None and p.via.answers() and nid in p.via.knows:
            pass                                    # our way to it is good: both sides look for a better one themselves
        else:
            p.via, p.addr = via, None
        p.name, p.last = str(m.get("name", ""))[:16], time.monotonic()
        p.nat = m.get("nat") if m.get("nat") in ("open", "easy", "hard", "?") else "?"
        p.lan = [a for a in (addr_of(x) for x in (m.get("lan") or [])[:4]) if a]
        p.forwarded = addr_of(m.get("fwd")) if m.get("fwd") else None
        p.outside = addr_of(m.get("pub")) if m.get("pub") else None
        p.relays = bool(m.get("relays"))
        p.ways = bool(m.get("ways"))
        p.pick = id_of(m.get("pick"))
        p.chat = m.get("chat") is True
        p.build = told_build(m.get("build")) or p.build    # none said: an older node, known by its search
        p.spoke = True
        self.about_in(p, m)
        if m.get("state") in STATES:
            p.state = m["state"]
        self.left.pop(nid, None)
        if new:
            self.log("node %s (%s, %s) at %s" % (nid[:8], p.name, p.nat,
                                                 "%s:%d" % addr if via is None else "node %s" % via.id[:8]))
            for q in self.peers.values():               # another one with its name: still there, or started again as p?
                if q is not p and q.spoke and q.name.lower() == p.name.lower() != "community":
                    q.last = min(q.last, p.last - 0.001)    # the clock may stand still: what comes now is later
                    q.doubted = p.last
                    self.send_to(q, t="ping", state=self.state())
            if self.search:
                self.send_to(p, **self.search)
            p.gossiped = 0.0                        # tell it what we know at the next tick
            p.pinged = 0.0                          # and ask how far it is
        if not m.get("re"):
            self.send_to(p, **self.hello(1))

    def has_room(self, addr):
        """Whether a community node takes another node in, from that address."""
        if len(self.peers) < NODES_MAX and sum(q.ip() == addr[0] for q in self.peers.values()) < NODES_PER_IP:
            return True
        if time.monotonic() - self.refused_at > PEER_TIMEOUT:
            self.refused_at = time.monotonic()
            self.log("no room for another node (%d nodes)" % len(self.peers))
        return False

    def came_in(self, addr):
        """A hello nobody asked for, from an address on the internet that we sent nothing to: our port is reached."""
        if self.reached or mp_upnp.is_private(addr[0]) or addr[0] in self.say_limit.left:   # hellos, punches: all of it
            return
        self.reached = "player"
        self.log("the port is open: a player's node came in by itself")

    def on_bye(self, p, m):
        now = time.monotonic()
        self.left = {k: t for k, t in self.left.items() if now - t < LEFT_FOR}
        self.left[p.id] = now
        for q in self.peers.values():
            q.knows.pop(p.id, None)
        self.drop(p, "left")

    def on_ping(self, p, m):
        if m.get("state") in STATES:
            p.state = m["state"]
        p.build = told_build(m.get("build")) or p.build
        if "pick" in m:
            p.pick = id_of(m["pick"])
            self.ways_looked = 0.0
        self.about_in(p, m)
        self.send_to(p, t="pong", n=m.get("n"))
        g = m.get("game")               # the world, and what its node has sent us of its game there
        if (isinstance(g, list) and len(g) == 2 and all(type(x) is int and 0 <= x < 1 << 40 for x in g) and
                self.world and g[0] == self.world["wid"]):
            for r in self.remote_of(p):
                if r.line.since is not None:
                    r.line.told(g[1], r.got)

    def on_chat(self, p, m):
        if self.chat is not None:
            self.chat.hear(p, m)

    def on_chatwho(self, p, m):
        if self.chat is not None:
            self.chat.tell(p)

    def on_chatkey(self, p, m):
        if self.chat is not None:
            self.chat.met(p, m)

    def on_chatpm(self, p, m):
        if self.chat is not None:
            self.chat.hear_private(p, m)

    def on_chatok(self, p, m):
        if self.chat is not None:
            self.chat.has_it(p, m)

    def on_pong(self, p, m):
        """How long it took. A node up to 0.7.3 does not say which ping it answers: the last one, then."""
        n = m.get("n")
        if type(n) is int:
            p.numbers = True
            for r in self.remote_of(p):
                r.line.answered(n, time.perf_counter())
        if p.asked is None or p.via is not None or m.get("n") not in (None, p.asked[0]):
            return
        ms, p.asked = (time.perf_counter() - p.asked[1]) * 1e3, None
        if ms < PEER_TIMEOUT * 1e3:
            p.rtt = ms if p.rtt is None else p.rtt + (ms - p.rtt) * 0.3

    def lan_heard(self, data, addr):
        if data[:5] != MAGIC + bytes([V_JSON]):
            return
        try:
            m = json.loads(data[5:])
        except ValueError:
            return
        if isinstance(m, dict) and m.get("t") == "lan" and m.get("id") != self.id and isinstance(m.get("port"), int):
            self.contact((addr[0], m["port"]))

    # -- what nodes know of each other: introductions, punching, carrying ----------------------------------------

    def gossip(self, p):
        known = [{"id": q.id, "name": q.name, "nat": q.nat, "addr": list(self.told(q, p)), "lan": q.lan, "state": q.state,
                  "build": q.build, "rtt": None if q.rtt is None else round(q.rtt),
                  "fwd": list(q.forwarded) if q.forwarded else None}
                 for q in self.peers.values() if q is not p and q.via is None and q.addr is not None]
        random.shuffle(known)
        self.send_to(p, t="peers", list=known[:GOSSIP_MAX])

    @staticmethod
    def told(q, p):
        """Where p is told that q is: where we see it, unless that is an address of our PC or network and p is not
        there; then where the internet sees it, if q said."""
        if q.addr is not None and is_near(q.addr[0]) and not is_near(p.ip()):
            return q.forwarded or q.outside or q.addr
        return q.addr

    def on_peers(self, p, m):
        p.knows = {}
        for e in m["list"][:GOSSIP_MAX]:
            if not isinstance(e, dict) or id_of(e.get("id")) is None:
                continue
            a = addr_of(e.get("addr"))
            if a is None or time.monotonic() - self.left.get(e["id"], -1e9) < LEFT_FOR:
                continue
            p.knows[e["id"]] = e
            if e["id"] == self.id:
                continue
            q = self.peers.get(e["id"])
            if q is None or q.via is not None:
                if q is not None and q.public is None:
                    q.public = a
                self.meet(e, a, p, addr_of(e.get("fwd")) if e.get("fwd") else None)

    def meet(self, e, a, through, forwarded=None):
        """A node we know of but do not reach ourselves: hello to where it is (it may be open), and an introduction
        by the node that told us, once a minute at most (once in ten minutes for one we reach through another)."""
        now = time.monotonic()
        nid = e["id"]
        again = INTRO_AGAIN_CARRIED if nid in self.peers else INTRO_AGAIN
        if nid in self.punching or now - self.intro_asked.get(nid, -1e9) < again:
            return
        self.intro_asked[nid] = now
        if forwarded:
            self.contact(forwarded)                  # its router's open door first
        self.contact(a)
        if through.via is None:
            self.send_to(through, t="intro", to=nid)

    def on_intro(self, p, m):
        """Two nodes that know us and not each other: both say hello to the other's addresses now."""
        q = self.peers.get(m["to"])
        if q is None or q is p or q.via is not None or p.via is not None:
            return
        def where(n, to):
            return [list(a) for a in ([n.forwarded] if n.forwarded else []) + [self.told(n, to)] + n.lan]
        self.send_to(q, t="punch", peer=p.id, name=p.name, addrs=where(p, q))
        self.send_to(p, t="punch", peer=q.id, name=q.name, addrs=where(q, p))

    def on_punch(self, p, m):
        nid = id_of(m["peer"])
        if nid is None or nid == self.id or p.via is not None:
            return
        q = self.peers.get(nid)
        if q is not None and q.via is None:
            return
        addrs = []
        for a in (addr_of(x) for x in m["addrs"][:6]):
            if a and a not in addrs:
                addrs.append(a)
        if not addrs:
            return
        self.punching[nid] = {"addrs": addrs, "until": time.monotonic() + PUNCH_FOR, "next": 0.0, "via": p,
                              "name": str(m.get("name", ""))[:16], "public": addrs[0]}
        self.log("punching toward node %s (%s) at %s" % (nid[:8], m.get("name"), ", ".join("%s:%d" % a for a in addrs)))

    def punch_tick(self, now):
        for nid, pu in list(self.punching.items()):
            q = self.peers.get(nid)
            if q is not None and q.via is None:
                del self.punching[nid]
                continue
            if now >= pu["until"]:
                del self.punching[nid]
                via = pu["via"]
                if q is not None and q.via is not None and self.peers.get(q.via.id) is q.via and q.via.via is None \
                        and q.via.relays:
                    continue
                relay = self.way_to(nid)
                if relay is None and self.peers.get(via.id) is via and via.via is None and via.relays:
                    relay = via
                if relay is None:
                    self.log("node %s (%s): nothing got through, and no node to carry it" % (nid[:8], pu["name"]))
                    continue
                if q is None:
                    q = self.peers[nid] = Peer(nid, None)
                    q.name = pu["name"]
                q.via, q.addr, q.public = relay, None, pu["public"]
                self.log("node %s (%s): nothing got through; through node %s" % (nid[:8], q.name, relay.id[:8]))
                self.send_to(q, **self.hello(0))
                continue
            if now >= pu["next"]:
                pu["next"] = now + PUNCH_EVERY
                for a in pu["addrs"]:
                    self.send_json(a, **self.hello(0))

    def carry(self, p, to, game=False, asked=False):
        """Whether this node carries for the pair now: a game's datagrams (RELAY_PAIRS pairs at most) or the nodes'
        messages (MESSAGE_PAIRS). Counted apart: the messages of nodes that only know each other must not take the
        places of the ones that play. asked: only whether there is a place, which it does not take."""
        if not self.relays or to is None or to is p or to.via is not None or p.via is not None:
            return False
        pair = tuple(sorted((p.id, to.id)))
        now = time.monotonic()
        carrying, most = (self.carrying_games, self.pairs) if game else (self.carrying, MESSAGE_PAIRS)
        for k in [k for k, when in carrying.items() if now - when > PEER_TIMEOUT]:
            del carrying[k]
        if pair not in carrying and len(carrying) >= most:
            if now - self.refused_at > PEER_TIMEOUT:
                self.refused_at = now
                self.log("not carrying %s for nodes %s and %s: %d pairs already" % (
                    "the game" if game else "messages", p.id[:8], to.id[:8], most))
            return False
        if asked:
            return True
        if pair not in carrying:
            self.log("carrying %sfor nodes %s and %s" % ("the game " if game else "", p.id[:8], to.id[:8]))
        carrying[pair] = now
        return True

    def on_fwd(self, p, m):
        inner = m["m"]
        to = self.peers.get(m["to"])
        if isinstance(inner, dict) and inner.get("id") == p.id and self.carry(p, to):
            self.send_json(to.addr, t="fwded", src=p.id, m=inner)

    def on_fwded(self, p, m):
        inner = m["m"]
        if isinstance(inner, dict) and id_of(m["src"]) is not None and inner.get("id") == m["src"] and m["src"] != self.id:
            self.handle(inner, None, via=p)

    def carry_datagram(self, data, addr):
        p = self.peer_at(addr)
        if p is None or len(data) < 8:
            self.contact(addr)      # it takes us for a node that carries for it: known again, we do
            return
        to = self.peers.get(data[:8].hex())
        if self.carry(p, to, game=True, asked=data[8:13] == MAGIC + bytes([V_JSON])):
            if self.game_limit is not None and not self.game_limit.take(tuple(sorted((p.id, to.id))), len(data)):
                self.totals["over"] += 1
                return
            self.totals["bytes"] += len(data)
            self.totals["datagrams"] += 1
            try:
                self.t.sendto(MAGIC + bytes([V_FWDED]) + bytes.fromhex(p.id) + data[8:], to.addr)
            except OSError:
                pass

    # -- the network --------------------------------------------------------------------------------------------

    async def ticker(self):
        while True:
            await asyncio.sleep(TICK)
            try:
                self.tick()
            except Exception as e:   # the node goes on: one bad message must not stop the game's matchmaking
                self.log("tick: %r" % e)

    def tick(self):
        if self.stop_file and not self.stopped and os.path.exists(self.stop_file):
            self.log("asked to stop: goodbye to %d nodes" % len(self.peers))
            self.to_all(t="bye")
            self.stopped = True
            return
        now = time.monotonic()
        playing = set(p.id for p in self.peers.values() if self.plays_with(p))
        for p in list(self.peers.values()):
            if now - p.last > PEER_TIMEOUT and p.id not in playing:
                self.drop(p, "gone quiet")
            elif now - p.pinged > PING_EVERY:
                p.pinged = now
                p.asked = (random.getrandbits(32), time.perf_counter())
                self.send_to(p, t="ping", state=self.state(), n=p.asked[0], **self.about())
            if p.via is None and p.id in self.peers and now - p.gossiped > GOSSIP_EVERY:
                p.gossiped = now
                self.gossip(p)
        if self.kin is not None and self.kin.home and self.kin.up:
            self.node_addrs.add(("127.0.0.1", self.kin.port))
            self.contact(("127.0.0.1", self.kin.port))
        self.punch_tick(now)
        self.read_pick(now)
        self.say_pick()
        self.keep_nodes()
        if self.chat is not None:
            self.chat.tick(now)
        self.better_ways(now)
        if self.community:
            self.community_tick(now)
        if self.use_lan and now - self.lan_sent > LAN_EVERY:
            self.lan_sent = now
            try:
                self.t.sendto(MAGIC + bytes([V_JSON]) + json.dumps({"t": "lan", "id": self.id, "port": self.port}).encode(),
                              (LAN_GROUP, LAN_PORT))
            except OSError:
                pass
        # Two routers that map by source let crossed hellos through: both sides have to be at it at once, so a node that
        # knows no other says hello too, not only one whose game searches. Once was not enough: it showed 0 online.
        if (self.search or not self.peers) and self.dht_found and now - self.poked > POKE_EVERY:
            self.poked = now
            for a in self.dht_found[:20]:
                if self.peer_at(a) is None:
                    self.send_json(a, **self.hello(0))
        if self.search and now - self.search_sent > SEARCH_EVERY:
            self.search_sent = now
            self.to_all(**self.search)
        if self.proposal and now > self.proposal["until"]:
            for nid in self.proposal["members"]:
                if nid not in self.proposal["accepted"] and nid in self.peers:
                    self.peers[nid].busy_until = now + BUSY
            self.abort("no answer from every node")
        if self.lock and self.lock["leader"] != self.id and now > self.lock["until"]:
            self.lock = None
        for r in list(self.srv.players.values()):
            if isinstance(r, RemotePlayer):
                r.say_again(now)
                self.watch(r, now)
        self.lines(time.perf_counter())
        self.match()
        self.presence()
        self.write_status()

    def community_tick(self, now):
        self.totals["nodes"] = max(self.totals["nodes"], len(self.peers))
        if now - self.totals_at >= TOTALS_EVERY:
            self.say_totals(now)
        for d, keep in ((self.contacted, CONTACT_AGAIN), (self.intro_asked, INTRO_AGAIN_CARRIED)):
            if len(d) > 4096:           # it runs for months, a player's node for an evening
                for k in [k for k, at in d.items() if now - at > keep]:
                    del d[k]

    def say_totals(self, now):
        n, self.totals = self.totals, {"nodes": len(self.peers), "bytes": 0, "datagrams": 0, "over": 0}
        self.log("in the last %d minutes: %d players' nodes at most, %.1f MB of games carried (%d datagrams%s); now %d "
                 "nodes, %d pairs" % ((now - self.totals_at) / 60, n["nodes"], n["bytes"] / 1e6, n["datagrams"],
                                      ", %d over a pair's limit left out" % n["over"] if n["over"] else "",
                                      len(self.peers), len(self.carrying_games)))
        self.totals_at = now

    def drop(self, p, why):
        if self.peers.get(p.id) is not p:
            return
        self.log("node %s (%s) %s" % (p.id[:8], p.name, why))
        del self.peers[p.id]
        if self.proposal and p.id in self.proposal["members"]:
            self.abort("%s left before the world started" % (p.name or p.id[:8]))
        for q in list(self.peers.values()):
            if q.via is p:
                other = self.way_to(q.id)
                if other is None:
                    self.drop(q, "lost with the node between")
                else:
                    q.via = other
                    self.log("node %s (%s) now through node %s" % (q.id[:8], q.name, other.id[:8]))
                    self.send_to(q, **self.hello(0))

    def way_to(self, nid):
        """The node between us and nid: the one a player chose, else the quickest we reach ourselves that carries for
        others and says it reaches nid itself, or None."""
        return self.chosen_way(nid) or min((p for p in self.peers.values()
                    if p.via is None and p.addr is not None and p.relays and nid in p.knows),
                   key=lambda p: self.way_time(p, nid), default=None)

    @staticmethod
    def way_time(p, nid):
        """ms there and back to nid through p: ours to p, and what p says of its own to nid."""
        rest = p.knows.get(nid, {}).get("rtt")
        if isinstance(rest, bool) or not isinstance(rest, (int, float)) or not 0 <= rest < 1e5:
            rest = WAY_UNKNOWN
        return (WAY_UNKNOWN if p.rtt is None else p.rtt) + rest

    def better_ways(self, now):
        """The nodes we reach through another go through the quickest one. The first between was the one that introduced
        us, however far away, and a game puts out a player who is too far. Not in a match: there "way" messages do it."""
        if now - self.ways_looked < WAYS_LOOK or self.lock:
            return
        self.ways_looked = now
        for q in list(self.peers.values()):
            if q.via is None or self.plays_with(q) or (self.proposal and q.id in self.proposal["members"]):
                continue
            best, was = self.way_to(q.id), self.way_time(q.via, q.id)
            if best is None or best is q.via:
                continue
            if best is self.chosen_way(q.id):
                self.log("node %s (%s) now through node %s, the chosen one" % (q.id[:8], q.name, best.id[:8]))
                q.via = best
                self.send_to(q, **self.hello(0))
                continue
            ms = self.way_time(best, q.id)
            if ms <= was - WAY_GAIN and ms <= was * WAY_SHARE:
                self.log("node %s (%s) now through node %s: about %.0f ms, %.0f before" % (
                    q.id[:8], q.name, best.id[:8], ms, was))
                q.via = best
                self.send_to(q, **self.hello(0))

    def know_members(self, players, leader):
        """Every player of a world must reach every other, and its leader only knows that it reaches them itself: the
        ones we do not know are reached through the leader, or the node the leader reaches them through. The names of
        those no way leads to."""
        lost = []
        for x in players:
            nid = str(x["id"])
            if nid == self.id or nid in self.peers:
                continue
            between = self.peers.get(str(x["via"])) if x.get("via") else leader
            if between is None or between.via is not None or not between.relays:
                between = self.way_to(nid)
            if between is None:
                lost.append(str(x["name"])[:16])
                continue
            q = self.peers[nid] = Peer(nid, None)
            q.name, q.via = str(x["name"])[:16], between
            self.log("node %s (%s), of the world proposed, through node %s" % (nid[:8], q.name, between.id[:8]))
            self.send_to(q, **self.hello(0))
        return lost

    def classify(self):
        """How others can reach this node: open (a forwarded port, a community node), easy (one port for every
        node: punching gets through), hard (another port for each), ? (not known yet). The port the router forwards
        counts when the router's address outside is public and the one the DHT sees (or the DHT has not said yet):
        that address and port are then given out as they are (forwarded)."""
        nat = "?"
        public = self.dht.public[0] if self.dht and self.dht.public else None
        forwarded = None
        if self.gateway_ip and not mp_upnp.is_private(self.gateway_ip) and public in (None, self.gateway_ip):
            forwarded = (self.gateway_ip, self.port)
        if self.community or forwarded:
            nat = "open"
        elif self.dht and self.dht.symmetric:
            nat = "hard"
        elif public:
            nat = "easy"
        outside = self.dht.public if public and not self.dht.symmetric else None
        changed = nat != self.nat or forwarded != self.forwarded or outside != self.outside
        if nat != self.nat:
            self.log("reachable: %s" % nat)
        self.nat, self.forwarded, self.outside = nat, forwarded, outside
        if changed:
            self.to_all(**self.hello(1))

    def announce(self):
        """On the DHT from now on."""
        if self.dht:
            self.public_tasks.append(asyncio.ensure_future(self.dht_loop()))
            if self.community:
                self.public_tasks.append(asyncio.ensure_future(self.community_loop()))

    def go_up(self):
        if not self.up:
            self.up, self.home_state = True, "open"
            self.log("up: players find this node now")
            self.announce()

    def go_down(self):
        """Nobody comes in any more: the players are told, and find another way, and nobody new is sent here."""
        self.log("down: %d nodes told" % len(self.peers))
        for t in self.public_tasks:
            t.cancel()
        self.to_all(t="bye")
        self.public_tasks, self.up, self.reached = [], False, None
        self.peers.clear()
        for d in (self.punching, self.carrying, self.carrying_games):
            d.clear()

    async def home_loop(self):
        """The community node of a player's PC: up while the internet reaches it. Most homes' ports are not reached, and
        a node that is not would only be one more that players try in vain."""
        self.reach = mp_reach.Reach(lambda d, a: self.t.sendto(d, a), **(self.stun or {}))
        for _ in range(48):                 # the router opens it first
            if not self.use_upnp or self.router_asked:
                break
            await asyncio.sleep(0.25)
        said, noes = None, 0
        while True:
            proven, seen, asked = False, [], 0
            try:
                proven, seen, asked = await self.reach.check()
            except Exception as e:
                self.log("the port could not be checked: %r" % e)
            if proven:
                state = "open"
            elif not seen or not asked:
                state = "unknown"
            elif self.gateway_ip and (mp_upnp.is_private(self.gateway_ip) or self.gateway_ip not in [a[0] for a in seen]):
                state = "shared"            # what the router has for its address outside is not that: another NAT
            else:
                state = "closed"
            noes = 0 if proven or state == "unknown" else noes + 1
            if state != said:
                said = state
                self.log("from the internet: %s (%d servers answered, %d asked for an answer from elsewhere)" % (
                    state, len(seen), asked))
            if proven:
                self.reached = "servers"
                self.go_up()
            elif self.up and noes >= 2:
                self.go_down()
            if not self.up:
                self.home_state = state
            await asyncio.sleep(HOME_PROVEN if self.up and not noes else HOME_DOUBT if self.up else HOME_AGAIN)

    async def dht_loop(self):
        while True:
            try:
                if self.forwarded:      # the port the router forwards, said outright: not the one it sends from
                    found = await self.dht.lookup(KEY, announce_port=self.forwarded[1], implied=False)
                else:
                    found = await self.dht.lookup(KEY, announce_port=None if self.nat == "hard" else self.port)
                self.classify()
                if self.dht.good and self.looked_at is None:
                    self.looked_at = time.monotonic()
                self.dht_found = [a for a in found if a not in (self.dht.public, self.forwarded) and
                                  self.peer_at(a) is None]
                for a in self.dht_found:
                    self.contact(a)
            except Exception as e:
                self.log("dht: %r" % e)
            started = time.monotonic()
            while time.monotonic() - started < DHT_EVERY:
                await asyncio.sleep(1.0)
                if (self.search or not self.peers) and time.monotonic() - started >= DHT_SEARCHING_EVERY:
                    break

    async def community_loop(self):
        """Announced as a community node too: what counts the players leaves it out by that (mp_status.py), and it can
        be told from a player's node. A look-up of its own, with its own questions, over the same socket."""
        await asyncio.sleep(20.0)
        while True:
            try:
                ours = self.forwarded
                await self.dht.lookup(KEY_COMMUNITY, announce_port=ours[1] if ours else self.port, implied=not ours)
            except Exception as e:
                self.log("dht: %r" % e)
            await asyncio.sleep(COMMUNITY_EVERY)

    async def reach_loop(self):
        """Whether anyone reaches the port, for the one who runs this node: without that it helps nobody."""
        self.reach = mp_reach.Reach(lambda d, a: self.t.sendto(d, a))
        await asyncio.sleep(12.0 if self.use_upnp else 1.0)     # the router opens it first
        while True:
            proven, seen, asked = False, [], 0
            try:
                proven, seen, asked = await self.reach.check()
            except Exception as e:
                self.log("the port could not be checked: %r" % e)
            if proven:
                if self.reached != "servers":
                    self.log("the port is open: a server this node never wrote to got through")
                self.reached = "servers"
                if len(seen) == 1 and seen[0][1] != self.port:
                    self.log("from outside it is port %d, not %d: forward UDP %d to this machine's %d" % (
                        seen[0][1], self.port, self.port, self.port))
            elif self.reached != "player":
                self.reached = None
                if not seen:
                    self.log("the port could not be checked: no server answered. Is UDP let out?")
                elif not asked:
                    self.log("the port could not be checked: no server had a second address")
                else:
                    self.log("NOT PROVEN that the port is open: nothing came in from outside (%d servers asked). Players "
                             "may not reach this node: open UDP %d in the firewall (a rented server's own too) and "
                             "forward it on the router to this machine%s" % (
                                 asked, self.port, "" if len({p for _, p in seen}) < 2 else
                                 ". The router gives each address another port, so without that it cannot work"))
            await asyncio.sleep(CHECK_PROVEN if self.reached else CHECK_AGAIN)

    async def upnp_loop(self):
        loop = asyncio.get_running_loop()
        gw = await loop.run_in_executor(None, mp_upnp.discover)
        if gw is None:
            self.log("UPnP: no router answered")
            self.router_asked = True
            return
        while True:
            try:
                await loop.run_in_executor(None, lambda: gw.add(self.port, lease=UPNP_LEASE))
                ext = await loop.run_in_executor(None, gw.external_ip)
                if self.gateway is None:
                    self.log("UPnP: the router forwards UDP %d to this PC; its address outside is %s%s" % (
                        self.port, "private (another NAT in front)" if mp_upnp.is_private(ext) else "public",
                        "" if ext else " (it did not say)"))
                self.gateway, self.gateway_ip = gw, ext
                self.router_asked = True
                self.classify()
            except mp_upnp.Error as e:
                self.log("UPnP: %s" % e)
                self.router_asked = True
                if self.gateway is not None:    # renewed no more: the port is not given out on its word now
                    self.gateway = self.gateway_ip = None
                    self.classify()
                return
            await asyncio.sleep(UPNP_RENEW)

    async def nodes_loop(self):
        """The nodes the settings name: looked up and said hello to until they answer, and again whenever lost."""
        loop = asyncio.get_running_loop()
        while True:
            for host, port in self.nodes:
                try:
                    infos = await asyncio.wait_for(loop.getaddrinfo(host, port, family=socket.AF_INET,
                                                                    type=socket.SOCK_DGRAM), 5)
                    a = infos[0][4][:2]
                    self.node_addrs.add(a)
                    self.contact(a)
                except (OSError, asyncio.TimeoutError, IndexError):
                    self.log("node %s:%d not found" % (host, port))
            await asyncio.sleep(CONTACT_AGAIN)

    # -- Quick Play -----------------------------------------------------------------------------------------------

    def start_search(self, s):
        self.local = s
        self.set_build("%016x" % s.build)
        self.search = {"t": "search", "name": self.name, "build": "%016x" % s.build, "quick": s.quick, "mode": s.mode,
                       "minp": s.minp, "maxp": s.maxp, "count": s.count, "entries": [b64(e) for e in s.entries],
                       "p2p": self.p2p_port, "mix": 1}
        self.search_since = time.monotonic()
        self.search_sent = 0.0
        self.last_update = None
        self.log("search: %s, mode %d, players %d..%d%s; %d nodes known" % (
            self.name, s.mode, s.minp, s.maxp, " (Quick Play)" if s.quick else "", len(self.peers)))

    def cancel_search(self, why):
        if self.search is None:
            return
        self.log("search over: %s" % why)
        self.to_all(t="cancel")
        if self.proposal:
            self.abort("our search is over")
        self.search = self.local = None
        self.lock = None

    def on_search(self, p, m):
        entries = m["entries"]
        ok = (isinstance(entries, list) and 0 < len(entries) <= MAX_PLAYERS and m["count"] == len(entries) and
              all(unb64(e, mp_sam.ENTRY_SEARCH) for e in entries) and isinstance(m["build"], str) and
              len(m["build"]) == 16 and isinstance(m["p2p"], int) and isinstance(m["mode"], int))
        if not ok:
            return
        p.build = build_of(m["build"]) or p.build
        if p.search is None:
            self.log("node %s (%s) searches: mode %d%s" % (p.id[:8], m.get("name"), m["mode"],
                     "; its game's data is %s, ours %s: never in one match" % (p.build, self.build)
                     if self.other_build(p.build) else ""))
        now = time.monotonic()
        if p.search is None or now - p.search_at >= SEARCH_TIMEOUT or kind_of(p.search) != kind_of(m):
            p.search_from = now
        p.search, p.search_at = m, now

    def on_cancel(self, p, m):
        p.search = None

    def searches(self):
        """(player's name, its search) of the nodes whose games search now, ours not among them."""
        now = time.monotonic()
        return [(p.name, p.search) for p in self.peers.values()
                if p.search and p.answers() and now - p.search_at < SEARCH_TIMEOUT]

    def match(self):
        """The leader's part: the players searching with ours, the mode they take, and a proposal."""
        if not self.search or self.lock or self.proposal or self.local is None:
            return
        now = time.monotonic()
        cands = sorted((p for p in self.peers.values() if p.search and now - p.search_at < SEARCH_TIMEOUT and
                        now >= p.busy_until and p.search["build"] == self.search["build"]), key=lambda p: p.id)
        group, names = [(self.id, self.search)], {self.name.lower()}
        for p in cands:
            n = str(p.search.get("name", "")).lower()
            if n in names:          # one name once: the runtime finds players by it
                continue
            names.add(n)
            group.append((p.id, p.search))
        mixed = mixed_world(group)
        if mixed and self.id in mixed:
            group = [g for g in group if g[0] in mixed]
        else:
            group = [g for g in group if g[0] not in mixed and kind_of(g[1]) == kind_of(self.search)]
            mixed = ()
        entries = [unb64(e) for _, m in group for e in m["entries"]]
        if self.last_update != len(entries):
            self.last_update = len(entries)
            self.mm.update(self.local, self.search["mode"], entries[:MAX_PLAYERS])
        if min(nid for nid, _ in group) != self.id or now < self.next_propose:
            return                  # another node leads, or ours waits a moment after a proposal that failed
        late = now - self.search_since >= self.mm.quick_wait
        filled = now - self.search_since >= self.mm.fill_wait   # issue #94: a mode not filled up waits for the rest
        if mixed:
            chosen = min((g for g in group if not g[1]["quick"]), key=lambda g: g[0])[1]
            since = [self.search_since] + [self.peers[nid].search_from for nid, _ in group[1:]]
            if now - max(since) >= self.mm.quick_wait and (
                    filled or sum(m["count"] for _, m in group) >= range_of(chosen)[1]):
                self.propose(group, chosen["mode"])
            return
        quick = self.search["quick"]
        if quick and not late:
            return                  # who presses Quick Play together is seen within a few seconds, not at once
        for n in range(len(group), 1, -1):
            if sum(m["count"] for _, m in group[:n]) > MAX_PLAYERS:
                continue
            if quick and n < len(group) and not filled and sum(m["count"] for _, m in group) <= MAX_PLAYERS:
                return              # all of them, and only after that wait some: three were always split up
            objs = [types.SimpleNamespace(count=m["count"], quick=bool(m["quick"]), mode=m["mode"], minp=m["minp"],
                                          maxp=m["maxp"]) for _, m in group[:n]]
            mode = self.mm.pick_mode(objs, late, filled)
            if mode is not None:
                self.propose(group[:n], mode)
                return

    def propose(self, group, mode):
        wid = struct.unpack(">I", os.urandom(4))[0] or 1
        host = self.pick_host([nid for nid, _ in group])
        entries = [unb64(e) for _, m in sorted(group, key=lambda g: g[0] != host) for e in m["entries"]]
        blob = mp_sam.world_blob_of(mode, entries)
        via = lambda nid: self.peers[nid].via.id if nid in self.peers and self.peers[nid].via is not None else None
        players = [{"id": nid, "name": m["name"], "p2p": m["p2p"], "via": via(nid)} for nid, m in group]
        now = time.monotonic()
        self.proposal = {"wid": wid, "members": [nid for nid, _ in group], "accepted": {self.id}, "mode": mode,
                         "blob": blob, "players": players, "until": now + PROPOSE_TIMEOUT}
        self.lock = {"wid": wid, "leader": self.id, "until": now + LOCK_TIMEOUT}
        self.log("proposing world %d, mode %d: %s, host %s" % (
            wid, mode, [x["name"] for x in players], next(x["name"] for x in players if x["id"] == host)))
        for nid in self.proposal["members"][1:]:
            self.send_to(self.peers[nid], t="propose", wid=wid, mode=mode, blob=b64(blob), players=players)

    def pick_host(self, ids):
        """The first player of a world is its host, and when that one is lost the match ends for all of them (#80): the
        one the most others reach straight, as far as this node knows; ours, the first of ids, when that says nothing."""
        def straight(a, b):
            if self.id in (a, b):
                q = self.peers.get(b if a == self.id else a)
                return q is not None and q.via is None
            return any(x in self.peers and y in self.peers[x].knows for x, y in ((a, b), (b, a)))
        return max(ids, key=lambda a: sum(straight(a, b) for b in ids if b != a))    # the first of equals

    def on_propose(self, p, m):
        now = time.monotonic()
        players, blob = m["players"], unb64(m["blob"])
        ids = [x["id"] for x in players]
        mine = [unb64(e) for e in self.search["entries"]] if self.search else []
        rows = blob[0x11] if blob is not None and len(blob) >= 0x13 else -1
        ok = (self.search is not None and self.proposal is None and (self.lock is None or now > self.lock["until"])
              and all(id_of(x) is not None for x in ids) and len(set(ids)) == len(ids)
              and self.id in ids and p.id == min(ids) and ids[0] == p.id and rows > 0
              and len(blob) == 0x13 + rows * mp_sam.ENTRY and
              all(any(blob[0x13 + i * mp_sam.ENTRY:0x13 + i * mp_sam.ENTRY + mp_sam.ENTRY_SEARCH] == e
                      for i in range(rows)) for e in mine)
              and (self.search["quick"] or blob[0x10] == self.search["mode"]))      # ours chose its mode
        if ok:
            lost = self.know_members(players, p)
            if lost:
                self.log("world %d refused: no way to %s yet" % (m["wid"], ", ".join(lost)))
                ok = False
        if ok:
            self.lock = {"wid": m["wid"], "leader": p.id, "until": now + LOCK_TIMEOUT, "players": players, "blob": blob}
        self.send_to(p, t="accept" if ok else "reject", wid=m["wid"])

    def on_accept(self, p, m):
        pr = self.proposal
        if not pr or m["wid"] != pr["wid"] or p.id not in pr["members"]:
            return
        pr["accepted"].add(p.id)
        if len(pr["accepted"]) == len(pr["members"]):
            if any(nid not in self.peers for nid in pr["members"][1:]):
                self.abort("a node left before the world started")
                return
            loop = asyncio.get_running_loop()
            wid = pr["wid"]
            for nid in pr["members"][1:]:      # three times: a node that misses it plays a world of its own
                for k in range(3):
                    loop.call_later(0.2 * k, lambda nid=nid, wid=wid: (
                        self.send_to(self.peers[nid], t="commit", wid=wid) if nid in self.peers else None))
            self.proposal = None
            self.enter_world(pr["wid"], pr["blob"], pr["players"], pr["mode"])

    def on_reject(self, p, m):
        pr = self.proposal
        if pr and m["wid"] == pr["wid"]:
            p.busy_until = time.monotonic() + BUSY
            self.abort("%s said no" % (p.name or p.id[:8]))

    def abort(self, why):
        pr = self.proposal
        if not pr:
            return
        self.log("world %d dropped: %s" % (pr["wid"], why))
        for nid in pr["members"][1:]:
            if nid in self.peers:
                self.send_to(self.peers[nid], t="abort", wid=pr["wid"])
        self.proposal = self.lock = None
        self.next_propose = time.monotonic() + 1.0 + random.random()

    def on_commit(self, p, m):
        lk = self.lock
        if lk and lk.get("blob") is not None and lk["wid"] == m["wid"] and lk["leader"] == p.id:
            self.enter_world(lk["wid"], lk["blob"], lk["players"], lk["blob"][0x10])

    def on_abort(self, p, m):
        if self.lock and self.lock["wid"] == m["wid"] and self.lock["leader"] == p.id:
            self.lock = None

    def say_world(self):
        """How the games' data went in the world we leave: what this node relayed, by player."""
        if self.world is None or self.world.get("said"):
            return
        rows = [self.srv.players.get(str(x["name"])[:16].lower()) for x in self.world["players"] if x["id"] != self.id]
        rows = [r for r in rows if isinstance(r, RemotePlayer) and (r.sent or r.got)]
        self.say_rest(rows, time.perf_counter())
        if rows:
            self.world["said"] = True
            self.log("world %d, game data relayed: %s" % (self.world["wid"], "; ".join(
                "%s %d out, %d in, %s" % (r.name, r.sent, r.got, "through node " + r.peer.via.id[:8]
                                          if r.peer.via is not None else "straight") for r in rows)))

    def enter_world(self, wid, blob, players, mode):
        q = self.local
        self.say_world()
        self.world = {"wid": wid, "players": players}
        for x in players:
            if x["id"] == self.id or x["id"] not in self.peers:
                continue
            name = str(x["name"])[:16]
            old = self.srv.players.get(name.lower())
            if old is not None and not getattr(old, "remote", False):
                continue            # our own game's name: never another player's
            self.srv.players[name.lower()] = RemotePlayer(self, self.peers[x["id"]], name, int(x["p2p"]))
        self.log("world %d, mode %d: %s" % (wid, mode, [x["name"] for x in players]))
        self.to_all(t="cancel")
        self.search = self.local = self.lock = None
        self.playing = True             # until its GameTracker session ends, or the game goes
        if q is not None:
            self.mm.deliver(q, wid, blob)

    # -- signaling and the relay through the nodes ----------------------------------------------------------------

    def sig_out(self, peer, to_name, kind, payload):
        self.send_to(peer, t="sig", to=to_name, k=kind, p=b64(payload))

    def on_sig(self, p, m):
        to = self.srv.players.get(str(m["to"]).lower())
        payload = unb64(m["p"])
        kind = int(m["k"])
        if to is None or getattr(to, "remote", False) or payload is None or len(payload) < 16:
            return
        sender = self.srv.players.get(nss.name_of(payload[:16]).lower())
        if not isinstance(sender, RemotePlayer) or sender.peer.id != p.id:
            return                  # only the node a player plays behind speaks for it
        if kind in (nss.ACTIVATED, nss.MOVED) and len(payload) >= 22:
            payload = payload[:16] + nss.ip4(p.ip()) + payload[20:22]   # where we see its node
        if kind == nss.ACTIVATED:
            if to in sender.activated:
                return              # said again: the game has it
            sender.activated.add(to)
            sender.got_at = time.monotonic()        # its data may start
        elif kind == nss.DEACTIVATED:
            sender.activated.discard(to)
        elif kind == nss.GONE:
            sender.activated.clear()
            to.activated.discard(sender)
            self.srv.players.pop(sender.name.lower(), None)
        to.send(kind, payload)

    def relay_out(self, peer, from_name, to_name, payload):
        packet = MAGIC + bytes([V_RELAY]) + nss.oid(from_name) + nss.oid(to_name) + payload
        try:
            if peer.via is not None:
                self.t.sendto(MAGIC + bytes([V_FWD]) + bytes.fromhex(peer.id) + packet, peer.via.addr)
            elif peer.addr is not None:
                self.t.sendto(packet, peer.addr)
        except OSError:
            pass

    def relay_in(self, data, peer, how="straight from its node"):
        if len(data) < 32:
            return
        name = nss.name_of(data[:16])
        sender = self.srv.players.get(name.lower())
        to = self.srv.players.get(nss.name_of(data[16:32]).lower())
        why = ("no such player in our world" if not isinstance(sender, RemotePlayer) else
               "it plays behind another node" if sender.peer.id != peer.id else
               "not for our game" if to is None or getattr(to, "remote", False) else
               "our game's P2P socket is not known yet" if to.udp is None else
               "neither game has activated the other" if not nss.linked(sender, to) else None)
        if why:
            now = time.monotonic()
            if now - self.dropped.get((peer.id, why), -1e9) > PEER_TIMEOUT:
                self.dropped[(peer.id, why)] = now
                self.log("game data of %s from node %s dropped: %s" % (name, peer.id[:8], why))
            return
        if not sender.got:
            self.log("game data of %s comes in, %s" % (sender.name, how))
        sender.got += 1
        sender.got_at = time.monotonic()
        sender.line.passed("in", time.perf_counter())
        self.sig_udp.sendto(nss.UDP_MAGIC + bytes([nss.U_RELAYED]) + nss.oid(sender.name) + data[32:], to.udp)


class Running:
    """A node on an event loop of its own (a thread), for tests and scripts that go on meanwhile."""

    def __init__(self, node, **ports):
        self.node = node
        self.loop = asyncio.new_event_loop()
        ready = threading.Event()
        self.error = None

        def run():
            asyncio.set_event_loop(self.loop)
            try:
                self.ports = self.loop.run_until_complete(node.start(**ports))
            except OSError as e:
                self.error = e
                ready.set()
                return
            ready.set()
            self.loop.run_forever()

        self.thread = threading.Thread(target=run, daemon=True)
        self.thread.start()
        ready.wait(10)
        if self.error:
            raise self.error

    def call(self, fn, *args):
        """fn(*args) on the node's loop, and its result."""
        import concurrent.futures
        f = concurrent.futures.Future()

        def go():
            try:
                f.set_result(fn(*args))
            except Exception as e:
                f.set_exception(e)
        self.loop.call_soon_threadsafe(go)
        return f.result(5)

    def stop(self):
        async def shut():
            self.node.close()
            tasks = [t for t in asyncio.all_tasks() if t is not asyncio.current_task()]
            for t in tasks:
                t.cancel()
            await asyncio.gather(*tasks, return_exceptions=True)
            await asyncio.sleep(0.05)
        try:
            asyncio.run_coroutine_threadsafe(shut(), self.loop).result(5)
        finally:
            self.loop.call_soon_threadsafe(self.loop.stop)
            self.thread.join(5)
            if not self.thread.is_alive():
                self.loop.close()


def printable(text):
    """A line of the log as it may go on a screen: the players' names in it are what others chose to send."""
    return "".join(c if c.isprintable() else "?" for c in text)


def hide_addresses(text):
    """The players' addresses out of a line of the log: each becomes a mark of its own, for this run only."""
    if len(MARKS) > 10000:
        MARKS.clear()
    def mark(m):
        ip = m.group(0)
        if ip.startswith(("0.0.0.0", "127.")):
            return ip
        return "<%s>" % MARKS.setdefault(ip, "address %d" % (len(MARKS) + 1))
    return re.sub(r"\b\d{1,3}(?:\.\d{1,3}){3}\b", mark, text)


MARKS = {}


def main(argv):
    ap = argparse.ArgumentParser(description="A community node of Ascension-R's multiplayer: it introduces players' "
                                             "nodes to each other and carries for the ones that cannot reach each other "
                                             "(docs/COMMUNITY_NODE.md).")
    ap.add_argument("role", choices=("community",))
    ap.add_argument("--name", default="", help="what players see it as in the launcher's list of nodes, such as "
                                               "\"Anna (Oslo)\": %d letters at most" % TITLE_MAX)
    ap.add_argument("--port", type=int, default=NODE_PORT, help="the UDP port players' nodes reach it at (default "
                                                                "%(default)s): open it in the firewall and the router")
    ap.add_argument("--pairs", type=int, default=COMMUNITY_PAIRS, help="for how many pairs of players it carries games "
                                                                       "at a time (default %(default)s; a match of four "
                                                                       "has 6 at most)")
    ap.add_argument("--no-upnp", action="store_true", help="do not ask the router to open the port")
    ap.add_argument("--no-dht", action="store_true", help="not on the BitTorrent DHT: only nodes that name it find it")
    ap.add_argument("--lan", action="store_true", help="also found by multicast on this network")
    ap.add_argument("--upnp", action="store_true", help=argparse.SUPPRESS)      # up to 0.7.3 it had to be asked for
    ap.add_argument("--dht-cache", help="where the DHT nodes that answered are kept")
    ap.add_argument("--log", help="also write the log here")
    ap.add_argument("--show-addresses", action="store_true", help="players' IP addresses in the log as they are")
    a = ap.parse_args(argv)
    if not 1 <= a.port <= 65535 or a.pairs < 1:
        ap.error("--port is 1 to 65535, --pairs 1 or more")
    if a.name and title_of(a.name) != a.name.strip():
        ap.error("--name is one line of %d letters at most" % TITLE_MAX)
    out = open(a.log, "a", encoding="utf-8", errors="replace") if a.log else None
    if hasattr(sys.stdout, "reconfigure"):      # a name this console has no letters for must not stop the node
        sys.stdout.reconfigure(errors="replace")

    def log(text):
        line = time.strftime("%H:%M:%S ") + printable(text if a.show_addresses else hide_addresses(text))
        print(line, flush=True)
        if out:
            out.write(line + "\n")
            out.flush()

    async def run():
        node = Node("community", log, node_port=a.port, lan=a.lan, dht=not a.no_dht, dht_cache=a.dht_cache,
                    upnp=not a.no_upnp, community=True, pairs=a.pairs, title=a.name)
        try:
            await node.start()
        except OSError as e:
            log("UDP port %d cannot be used (%s): is another node running here? --port takes another" % (a.port, e))
            return 1
        log("its name in the launcher's list: %s" % (node.title or "none (--name gives it one)"))
        log("players find it by themselves; or by name: [online] nodes = <this machine's address>:%d" % node.port)
        if sys.platform != "win32":     # a service is stopped by SIGTERM: goodbye to the players then as well
            asyncio.get_running_loop().add_signal_handler(signal.SIGTERM, asyncio.current_task().cancel)
        try:
            while True:
                await asyncio.sleep(3600)
        except asyncio.CancelledError:
            return 0
        finally:
            node.say_totals(time.monotonic())
            node.to_all(t="bye")
            await asyncio.sleep(0.2)
            node.close()

    try:
        return asyncio.run(run())
    except KeyboardInterrupt:
        return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
