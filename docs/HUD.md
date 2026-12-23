# Android Auto turn arrows on the factory head-up display (E60/E61, CIC HIGH)

The plugin can draw the turn-by-turn guidance that the phone sends to Android Auto (arrow, distance,
roundabout exit number) on the factory HUD of an E60/E61, the same display BMW's own navigation uses.
It works with any navigation app that sends standard Android Auto navigation status messages.

## What was verified, and where

| | |
|---|---|
| Car | **one** BMW E61 525xd with factory HUD |
| Head unit | CIC HIGH, software 4.6.11, HmiMain `B1003-500-0947B` (Build 51) |
| Apps | Google Maps and Waze, on the road on 23.12.2026 |
| Seen working on the road | turn arrows with distance (Google Maps and Waze), roundabout with exit number, route start (a block and "0 m" while standing, arrows once moving); car warnings (e.g. fuel reserve) are shown over our arrow as usual |
| Drawn by the code, not yet seen on the road | slight and sharp turns, U-turns, destination, blanking at route end / AA exit / unplug (checked parked on 22.12 and in host tests) |
| Reverse / PDC | AA stayed off the PDC view (owner's report) |

**Not verified:**
- Any other HmiMain build. The sender checks 15 code fingerprints and 2 vtable entries of `B1003-500-0947B`; on any
  other build the HUD part stays off by itself and logs why. Other cars need their own addresses.
- BMW's own route guidance running at the same time. The plugin sends nothing while BMW reports guidance active
  (`RG_GuidanceActive`, read every 250 ms), but the hand-over in both directions was not tested on the road.
- `on send bg` (HUD keeps updating while AA is in the background): tested on the host only.
- Speed value while moving (it is only read for the `test send` frame).
- Lanes, speed limit and street names are not shown: the phone does not send lanes or limits to this head unit, and
  street names were left out on purpose.
- After 10 s without a message from the phone the HUD goes blank (Waze can be silent for up to a minute on a long
  straight road); it comes back with the next message.

## How to enable

Setting file `hud.txt` in `/mnt/hbdebug/aap/` (read at every Connect, no reboot needed):

| hud.txt | effect |
|---|---|
| absent or `off` | nothing (default) |
| `test look` | read-only: logs the HUD areas, address, state and speed; draws nothing |
| `test send` | one test arrow and "123 m" per Connect, only standing and with BMW guidance off; cleared after 6 s |
| `on send` | the phone's guidance while AA is on the screen |
| `on send bg` | the same, also while AA is in the background (host-tested only) |

Put it on the CIC with the network tools (`tools/mk_update.sh <dir> hud.txt` and `tools/aapnet.py run-staged <dir>`,
see [NET.md](NET.md)) or `python aapnet.py put hud.txt hud.txt`. The USB-stick installer does not copy `hud.txt`.

Recommended first run, parked, BMW guidance off, logs on: `test look`, then `test send`, then `on send` with a route.
In `plugin.log` look for `HUD areas: ... kind=1 areas=1 2 3 0 4 5`, the `HUD look: device` line with 257 (0x0101), and `refused=0`.

## How to roll back

- Switch it off: put a `hud.txt` with the single word `off` (or ship one with `default` through `mk_update.sh`, which
  deletes it). Takes effect at the next Connect.
- If anything of ours stays on the HUD: unplug the phone; a CIC restart clears it in any case.
- Full removal: the uninstall stick (`AAP_UNINSTALL.TXT`) removes `/mnt/hbdebug/aap` including `hud.txt`.

## Safety

This is a hobby project without any warranty. It patches the running HmiMain in memory (a wrapper around its MOST
gateway call while `send` is active) and sends drawing commands to the HUD over MOST. A fault there can restart the
head unit. Install and test only when parked. The arrow is a convenience: follow the road and the signs, not the
arrow. BMW's own guidance always has priority. Nothing is written to any other control unit, and nothing is coded.

Technical details, addresses and open risks: [HUD-0947B.md](HUD-0947B.md) and [HUD-MOST-RE.md](HUD-MOST-RE.md).

## Credits

- HUD drawing protocol (payloads, header subtype 1, alternating arrow areas, colour): documented by
  [Pedro98XX/bmw-cic-hud-carplay](https://github.com/Pedro98XX/bmw-cic-hud-carplay) (CarPlay arrows on the E60 HUD),
  which builds on the cluster-arrow work of [m-zeb](https://github.com/m-zeb)
  ([wdijahah/bmw-cic-mmi PR 36](https://github.com/wdijahah/bmw-cic-mmi/pull/36)) and the HUD terminal documentation in
  [JayJay3071/nbt-android-auto](https://github.com/JayJay3071/nbt-android-auto). Only their documentation was used as a
  description of the protocol; no code was copied (their code is GPL-3.0). The arrow shapes here are drawn by our own code.
- Android Auto plugin: [josemalm32/bmw-cic-androidauto](https://github.com/josemalm32/bmw-cic-androidauto) and its contributors.
- E61 port, HUD sender, 33-minute video fix: Claude (Anthropic) and seriyodessit.
