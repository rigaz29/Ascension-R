# The endless loading screen, and no copy of the disc any more (2027-01-02)

Now and then a load never ended: the sign of the loading screen turns at 60 fps, nothing more is opened, and the log has
three times

    [spu-evt] SPURS user event on unbound port 1 dropped (img=487109037 value=0x01000000)

## What the message is

`spu_printf` in Edge Zlib's task. Its local store, written out at the message: `EDGE ZLIB ERROR: inflate error (%d)` with
-3 (Z_DATA_ERROR), then the same failure reported by the two callers. The input was no zlib block but 54,442 bytes of
HECA.PSARC's music, byte for byte as on the disc, only not what was asked for.

## Where the wrong bytes come from

FIOS copies up to 2 GB of the disc to `/dev_hdd1/cache/<id>/fios`: `cache.idx` (a head of 512 bytes, then 2,000 entries of
512 bytes: a time at +0x00, the offset in the archive at +0x18, the size at +0x20, the archive's id at +0x28) and
`cache.dat` (a head of 512 bytes, then 2,000 pieces of 1 MB). Nothing it reads from there is checked.

Each start used a copy of the cache, and afterwards every piece was compared with the disc's archives:

| the start | the cache after it | the load |
|---|---|---|
| one game, the cache full, 308 new pieces | all right | goes on |
| two games at once on one cache | a piece listed for PHI.PSARC holds other data | goes on, one with the three messages |
| one game, and the one piece that holds HECA100AI changed for a piece of music | | never ends, the three messages |
| the mount refused, or no cache file to open | not touched | goes on |

The game writes in a safe order: the entry made empty, `cellFsFsync`, the data, `cellFsFsync`, the entry made valid. So a
game that is ended in between leaves the cache right. Two games at once do not, and our fsync only hands the bytes to
Windows, so a PC that stops all at once may not either (not tried). The wrong piece stays until the game needs the room,
and it can be one of a chapter far ahead: the load that fails is days away from what broke the cache.

The message is also in the logs of six reports (#67, #73, #75, #83, #84, #137). That their caches were broken is likely and
not proven.

## The change

On the PS3 the copy is there because the hard drive is faster than the disc. Here the disc is a folder on the PC, most
often on the same drive. `cellSysCacheMount` now answers ACCESS_ERROR (`g_ps3_no_syscache`, set in main.cpp) and FIOS reads
the archives. It also saves the 2 GB and their writing.

The load of a new game, from the first archive of the level to HECA200, this PC (NVMe), two runs each in turns: 9.0 and
9.1 s with the cache, 5.8 and 5.7 s without.

With the cache whose one piece was wrong the new build goes on (1 of 1) and the old way stops (2 of 2). Two games at once: 4
of 4 go on.

- `GOWA_DISC_CACHE=1` has the cache as before.
- The old files are deleted when the game starts: `cache.idx` and `cache.dat` in `<vfs>\cache\<id>\fios`, nothing else. A
  game of an older version that has them open keeps them, until the next start. **Game cache** in the System tab shows
  while they are there, and Clear deletes them before.
- The log now says what `spu_printf` was to print, so the next message of this kind names itself.
