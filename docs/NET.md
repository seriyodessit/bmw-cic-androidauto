# v4.6-net: maintenance over USB-Ethernet (E61 CIC 4.6.11)

Goal: one more USB-stick install. After it, updates, settings and log retrieval go over a
USB-Ethernet cable between the CIC and a Windows laptop.

## Hardware and addresses
- Adapter: TRENDnet TU2-ET100, ASIX AX88772C, `0b95:772b`, plugged into the glovebox USB through a USB2 hub.
- CIC side: `en2` = 192.168.77.1/24 (`en0`/`en1` are internal and are never touched).
- Laptop side: static IP 192.168.77.2/24 on its Ethernet adapter. Use the interface name that `netsh interface show interface` prints:
  `netsh interface ip set address name="Ethernet" static 192.168.77.2 255.255.255.0`
  To undo it: `netsh interface ip set address name="Ethernet" dhcp`.
  The laptop only opens outgoing connections, so it needs no firewall rule.
- Power: the glovebox port is weak. The phone discharges during AA even on its own. A bus-powered hub feeding the phone plus the adapter (about 100-150 mA) may brown out. Do not count on spare current on that hub; a powered USB hub is the likely future setup. Unproven how much current is left.

## Components
| file | where on the CIC | role |
|---|---|---|
| `aapnetd` | /mnt/hbdebug/aap | daemon: network bring-up + TCP service |
| `devn-asix-r1.so` | /mnt/hbdebug/aap | patched QNX ASIX driver, md5 fbbea50f1c002d2200fd6f023a9d9ccd (11-bit RX header check). Not included in this repository (QNX binary) |
| `net.key` | /mnt/hbdebug/aap (0600) | shared secret, 32 hex chars. On the stick it is `AANET.KEY`; on the host it is `out/net.key` |
| `net.txt` | /mnt/hbdebug/aap (optional) | `off` = the plugin does not start aapnetd |
| `AAPlugin.so` | EFS_RO Plugins/AAP | starts aapnetd once per boot |
| `libcicaa.so` | /mnt/hbdebug/aap | phone selection fix (see "AA with the adapter on the hub") |
| `tools/aapnet.py` | laptop | client |
| `tools/mk_update.sh` + `tools/update/update.sh.in` | build host | packages a staged update |

### Start (plugin)
`aap_create()` ends with `netd_start()`. It does nothing when `aapnetd` or `net.key` is missing, or when `net.txt` says `off`. Otherwise it creates one detached thread that does:
1. `spawnl(P_NOWAIT, aapnetd, "start")`
2. `waitpid` for that pid.

So `create()` itself is never delayed. A static flag allows only one start per HmiMain process.

`aapnetd start` then does the following:
1. It closes fds 3..255 that it inherited from HmiMain. HmiMain has a TCP listener on 7331 plus flash/console fds.
2. It calls `procmgr_daemon(0,0)`: detach, fds 0-2 go to /dev/null.
3. It checks `/dev/shmem/aapnetd.pid` (plus `/proc/<pid>/exefile`) and exits if another instance is already running.
4. It lowers its priority to 8. HmiMain runs at 10-12.
5. It sets PATH the same way as the installer.
6. It loads the key and refuses to serve without a valid one.
7. It waits 20 s.
8. It registers USB insertion/removal callbacks (`usbd_connect`, wildcard, filtering on 0b95:772b).

### Network bring-up (state machine, ticks every 2 s)
- The adapter is seen on USB → wait 6 s → our interface is absent → load the driver:
  1. Hash-check `devn-asix-r1.so` against the sha256 compiled into aapnetd. A wrong or missing file is never loaded.
  2. Copy it to `/dev/shmem/devn-asix-r1.so`, only if that copy is missing or different.
  3. Run `/bin/mount -T io-net -o verbose=3 /dev/shmem/devn-asix-r1.so`. This is the proven NET4 sequence.
- Our interface is the lowest `enN` with N in 2..7 under `/dev/io-net`. Every `ifconfig` or `umount` command refuses N < 2.
- Interface appears → `/sbin/ifconfig enN 192.168.77.1 netmask 255.255.255.0 up` → bind TCP 192.168.77.1:7700 (never INADDR_ANY) → listen.
- Failure backoff for mount, ifconfig and bind: 10 s ×6, then 60 s ×6, then 300 s. Mount logging is capped after 3 failures (then one line every 10th).
- rc3: a mount that returns 0 but gives no interface leaves a driver instance inside io-net. After 2 of those, aapnetd stops mounting until the adapter is plugged in again (in the no-callback fallback: for the rest of the boot). STAT shows `mount_noif`.
- rc3: a failing `accept()` sleeps 200 ms instead of spinning.
- If `usbd_connect` fails: timed mount attempts with the same backoff and no USB gating.
- Interface disappears → close the listener, mount again when the adapter is back.
- Adapter removed and re-inserted while `enN` stayed → `umount /dev/io-net/enN` once, then mount again.
- Idle cost: one `select()` wake-up every 2 s plus a few `access()` calls. No busy loop.

### Protocol (TCP 7700, one client at a time, text lines + raw bytes)
```
S: AAPNET1 <version> <nonce 32 hex>
C: AUTH <hex HMAC-SHA256(key = the 32 key characters, msg = "AAPNET1 " + nonce)>
S: OK | ERR auth (2 s delay, 10 s after 3 failures in a row, then close)
C: STAT | LOG | LIST [dir]            S: OK <n>\n<n bytes>
C: GET <path>                         S: OK <n>\n<n bytes>SHA <sha256 of those bytes>\n
C: PUT <path> <len> <sha256>          S: GO  ... C: <len bytes>  S: OK <sha256> | ERR ...
C: RESTART-PLAYER                     S: OK ...   (creates /dev/shmem/aap.stop)
C: RUN-STAGED [timeout_s]             S: RC <exit> <raw status>\nOK <n>\n<update.log tail>
C: REBOOT YES                         S: OK ...   (then <dir>/dspload sysreboot)
C: QUIT
```
Limits:
- Handshake timeout 10 s.
- Idle timeout 120 s.
- Each socket read or write: 30 s.
- Command line: 640 bytes; a longer line closes the connection.
- File: 8 MB.
- Text reply: 256 KB.
- RUN-STAGED: 600 s by default, 1800 s at most; the process is killed with SIGKILL on timeout.

Path rules (`path_resolve`):
- The path is relative to /mnt/hbdebug/aap, or absolute under it.
- Characters allowed: `[A-Za-z0-9._+-/]`.
- Refused: empty components, components starting with `.` (this covers `.` and `..`), more than 6 levels, more than 200 chars.
- Syntax is checked fully before anything touches the filesystem.
- Then each component is checked with `readlink()`, and any symlink is refused. The base directory itself is checked too.
- PUT may create missing sub directories.
- PUT writes `.<name>.aapnet-tmp` and checks it in two steps: the stream hash, then a read-back hash after fsync. Only then does it chmod and rename it into place. Clients cannot name these temp files because of the dot rule.
- Modes: 0755 for aapnetd, cicaalive, dspload and *.sh; 0600 for hu.key and hu.crt; 0644 for everything else.
- `net.key` cannot be PUT (lock-out protection); it can only be changed with a stick.

No other command runs anything. RUN-STAGED runs only `ksh staged/update.sh staged/`, with output to `staged/update.log`.

### Logging
- `logs/aapnetd.log` is written only while `logs.on` exists (same convention as the other components).
- At most 30 lines per minute go to the HDD.
- The file is rotated to `.1` above 128 KB.
- The last ~6 KB are always kept in RAM; the `LOG` command returns them.

### AA with the adapter on the hub (field report 29.11)
Field report: with the TRENDnet adapter on the hub together with the phone, Connect did nothing until the adapter was unplugged. A stick plus the adapter worked.

Code finding (proven by reading v4.5.2 `find_inst`):
- The phone candidate filter accepts USB class 0xff (vendor specific). The ASIX reports 0xff.
- The loop took the first candidate in the insertion list.
- `aoa_switch()` failed on the adapter with -1 or -2, and `switched` stayed 0.
- So the same adapter was retried every second for the whole wait, and the phone was never tried.

v4.6 fix (`src/libcicaa/aa_usbsel.h`):
- VID 0b95 is never a candidate.
- A candidate whose AOA switch fails is skipped for 15 s, so the next one is tried.
- rc3: when every candidate is skipped, the one whose skip ends first is tried anyway. A lone phone whose AOA switch failed once is therefore retried every second, exactly as in v4.5.2; several candidates are tried in turn.
- Every device on the bus is logged once per bus change, with the reason it was skipped. Example: `USB dev ... vid=0b95 pid=772b class=ff/.. -> asix-ethernet`.

Host test `tools/open/test/usbsel_host_test.c`. **Unproven in the car** until a session with the adapter and phone on the hub; the cicaa.log will show the device list either way.

## Proven vs unproven
Proven:
- **On the car (NET4, 29.11):** the R1 driver load sequence from a root shell script, en2 at 192.168.77.1, ping 0 % loss, and a clean `umount`.
- **On the car (NET1):** `mount` with no device returns rc=1 harmlessly.
- **On the host:**
  - Every protocol rule: auth, replay, path confinement and symlinks, 8 MB limit, hash mismatch, read-back, net.key protection, RUN-STAGED output, exit code and timeout kill, REBOOT path, LIST, logs.on behaviour. See `tools/open/test/aapnetd_host_test.py` (67 checks).
  - The phone selection.
  - `ksh -n` and `sh -n` of every CIC script.
- **Static, against the car's own libraries:** the build has no warnings and `verify.py` / `check_extra.py` pass, so every import of aapnetd exists in the car's libc, libsocket and libusbdi.

Unproven until the car:
1. That HmiMain's children may run `mount -T io-net`, `ifconfig` and `mount -uw /mnt/EFS_RO`. This needs root. The `uid` line in STAT shows it; Strong indirect evidence for root: libcicaa inside HmiMain reads `hu.key`, which the root installer wrote with mode 0600, and dspload's `pathmgr_symlink` from the plugin works. If not root, the network does not come up, and update.sh stops with `REMOUNT_RW_FAIL_NO_CHANGE`.
2. That `procmgr_daemon(0,0)` detaches as documented. If it does not, aapnetd simply stays a child of HmiMain and the plugin thread keeps waiting; this is harmless.
3. The hand-written socket ABI: sockaddr_in with sin_len, AF_INET 2, SOCK_STREAM 1 (BSD values), and the fd_set bit layout (only fds < 32 are used). SOL_SOCKET/SO_REUSEADDR failures are only logged.
4. The `dirent` layout used by LIST (d_name at 20, taken from libc readdir disassembly). It is checked at run time: namelen must equal strlen.
5. Hot-plug: whether io-usb reports the adapter to a second client (us) while devn-asix owns it, and what devn-asix does with en2 on unplug and re-plug.
6. That `ifconfig` from aapnetd works the same as from the stick script.
7. RESTART-PLAYER: by code reading, the plugin starts the display again (up to 3 start tries per AA session); not tried in the car.
8. The phone-selection fix in the car.

## Install (the last stick)
1. Build:
   ```
   tools/open/build_c.sh
   tools/openplugin/build_plugin.sh
   tools/open/test/run_host_tests.sh
   tools/stick/make_stick_net.sh
   ```
2. Copy the content of `out/stick-v4.6-net/` to the stick root. Keep AABACKUP/; delete the old vfc.txt, vflush.txt and AADIAG2.sh. (rc3: if AADIAG2.sh is still there, AARUN.sh renames it to AADIAG2.off and logs `STALE_AADIAG2_DISABLED`.)
3. Plug the stick into a running CIC. It reboots about 1 min later.
4. Check AAINSTALL.TXT for: `INSTALLED /mnt/hbdebug/aap/aapnetd`, `.../devn-asix-r1.so`, `.../net.key`, `SETTING_INSTALLED gps.txt: off`, `PLUGIN_INSTALLED`.
5. Laptop:
   - Copy `tools/aapnet.py` and `out/net.key` into one folder.
   - Set the static IP (see above).
   - Plug the adapter into the hub, wait about 30 s after the CIC has booted.
   - Run `python aapnet.py stat`.
   - First things to look at: `uid`, `iface`, `listen`, `last_mount_out`.

If stat does not answer: the plugin log (`=== create ...` then `aapnetd spawn pid=`) and `logs/aapnetd.log` come back with the next stick insertion, because the installer copies `logs/` to `AALOGS/`.

## Updating over the cable
```
tools/mk_update.sh out/upd cicaalive                 # or: no names = all eight binaries; or gps.txt etc.
python aapnet.py run-staged out/upd --reboot          # PUT each file to staged/, update.sh last, run, reboot if needed
python aapnet.py logs logs_YYYYMMDD
python aapnet.py put mic.txt mic.txt                  # a single setting file directly
```
`update.sh` repeats the stick installer's steps:
- HDD files: verify, copy, rename, verify.
- The plugin: all three files, a free-space check, `mount -uw` only for the copy, then `mount -ur`.
- A changed dspload rebuilds the patched DSP image.

It prints `RESULT CHANGED=x REBOOT_NEEDED=y` and never reboots by itself.
After every run (success or abort) it empties `staged/` except `update.sh` and `update.log`, so a later, smaller update never installs files left from an older one (rc2). A run killed by the timeout leaves `staged/` as it was.

## Rollback
- **Network off, everything else stays:** put `net.txt` = `off` on the stick (installer settings list), or `python aapnet.py put off.txt net.txt`. Reboot afterwards.
- **Back to v4.5.2:** install the `out/stick-v4.5.2` stick. It leaves aapnetd, the driver and net.key on the HDD, but its plugin never starts aapnetd. Its libcicaa again has the adapter-blocks-phone behaviour.
- **Full removal:** the UNINSTALL stick (`AAP_UNINSTALL.TXT`) removes `/mnt/hbdebug/aap` (aapnetd included) and Plugins/AAP, then reboots.
- **If a network update breaks the plugin:** the stick installer works exactly as before.

## Risks for the reviewer
1. The driver runs inside io-net, which also serves the internal en0. It is loaded only when the adapter is on USB, only with the exact R1 hash, and with backoff. It is the same binary and command as NET4.
2. The ASIX filter and skip list in libcicaa change the AA connect path, even though they only skip devices.
3. Process start from HmiMain: the extra thread, fd closing, `procmgr_daemon`, `setprio`. Look at `netd_start` and the top of `main()`.
4. `mount -uw /mnt/EFS_RO` inside update.sh while HmiMain runs. This is the same as the stick installer.
5. A bad aapnetd PUT or update cuts the link until the next stick. aapnet.py requires `--force` for aapnetd and the driver.
6. Key handling: `out/net.key` is git-ignored and must not be published. There is no transport encryption; the link is a point-to-point cable.
