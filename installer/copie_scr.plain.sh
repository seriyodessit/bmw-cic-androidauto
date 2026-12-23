#!/bin/ksh
# AAPlugin installer, adapted for one BMW E61 CIC (firmware 4.6.11,
# LxH_E_I09471A_CL34325_ece). Encoded as copie_scr.sh on the stick by
# tools/stick/make_stick.sh, which replaces @MODE@ and @VERSION@.
#
# Proven on this car (probe stick 24.11.2026): the CIC runs copie_scr.sh at boot
# ONLY from the glovebox USB, mounted as /fs/usb0 (it copies the script to
# /HBpersistence/copie_scr.sh and runs it with ksh). date/head do not exist.
#
# MODE
#  DRYRUN    writes NOTHING to the CIC. Backs up + lists the current state to the
#            stick, checks the tools, runs the helper and the DSP patch with output
#            on the stick, and prints every action it WOULD do. Never reboots.
#  INSTALL   1. logs CIC -> stick (AALOGS/)
#            2. backup BEFORE any write (AABACKUP/PRE once, AABACKUP/LAST each run):
#               listings + copies of /mnt/EFS_RO/Hmi/data/ro/Plugins and /mnt/hbdebug
#            3. installs what differs: HDD /mnt/hbdebug/aap (libcicaa.so cicaalive
#               dspload hu.crt hu.key settings dvd_dm642_aa.bin), flash
#               /mnt/EFS_RO/Hmi/data/ro/Plugins/AAP (AAPlugin.so .xml .manifest):
#               copy -> verify -> atomic rename -> verify; EFS_RO is remounted rw only
#               for the plugin copy and set back to ro right after.
#            4. reboots only if something changed (so it never loops).
#  UNINSTALL backup as above, logs -> stick, then restores the pre-install state:
#            removes Plugins/AAP (+ /mnt/hbuser/*/ro/Plugins/AAP) and /mnt/hbdebug/aap.
#            If AABACKUP/PRE shows that one of them existed before, it is copied back
#            from that backup instead. Reboots only if something was removed.
# v4.6-net: INSTALL also puts aapnetd + devn-asix-r1.so (HDD) and AANET.KEY -> net.key; the
#            new plugin starts aapnetd at boot (USB-Ethernet maintenance link, docs/NET.md).
#            net.txt "off" on the stick = aapnetd not started. UNINSTALL removes them with the folder.
# Existing plugins on this car (A4AApp, PIM) are never touched.
# Reports go to the stick only: AAINSTALL.TXT / AADRYRUN.TXT / AAUNINSTALL.TXT.
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/opt/bin:/mnt/EFS_RO/bin:/proc/boot
export PATH
umask 022
MODE=@MODE@
USB=/fs/usb0
PAY="$USB/AAP"
DIR=/mnt/hbdebug/aap
PLUG=/mnt/EFS_RO/Hmi/data/ro/Plugins
TARGET="$PLUG/AAP"
EFS=/mnt/EFS_RO
BK="$USB/AABACKUP"
case "$MODE" in
INSTALL)   [ -d "$PAY" ] || exit 0; LOG="$USB/AAINSTALL.TXT";;
DRYRUN)    [ -d "$PAY" ] || exit 0; LOG="$USB/AADRYRUN.TXT";;
UNINSTALL) [ -f "$USB/AAP_UNINSTALL.TXT" ] || exit 0; LOG="$USB/AAUNINSTALL.TXT";;
*) exit 0;;
esac
echo "AAPlugin $MODE @VERSION@" > "$LOG" || exit 80
exec >> "$LOG" 2>&1
flush() { sync 2>/dev/null; }
# mkdir -p fails on QNX under /fs ("mkdir: /fs: Function not implemented"): create level by level
mkd() { [ -d "$1" ] && return 0; mkd "${1%/*}" || return 1; mkdir "$1"; }
uname -a 2>/dev/null
cat /mnt/hbdata/.version 2>/dev/null; echo
DRY=0; [ "$MODE" = DRYRUN ] && DRY=1
# W cmd...: run a command that changes the CIC; in DRYRUN only print it.
W() { if [ "$DRY" = 1 ]; then echo "WOULD: $*"; return 0; fi; "$@"; }
die() { echo "ABORT $1 (code $2)"; flush; exit $2; }
# rc3: loader4 runs AADIAG2.sh after this script; the 29.11 diag poked HmiMain and the CIC
# rebooted. A stale copy left on an INSTALL stick is renamed so it can never run again.
if [ "$MODE" = INSTALL ] && [ -f "$USB/AADIAG2.sh" ]; then
 mv -f "$USB/AADIAG2.sh" "$USB/AADIAG2.off" && echo "STALE_AADIAG2_DISABLED (renamed to AADIAG2.off)"
fi

echo "== tools"
for T in ls cp mv rm mkdir chmod mount df sync cat uname; do
 P=$(whence -p $T 2>/dev/null); echo "TOOL $T ${P:-MISSING}"
done

# ---- free KB on a mount (number before the "NN%" column of df -k) ----
freekb() {
 P=0
 for X in $(df -k "$1" 2>/dev/null); do
  case "$X" in *%) case "$P" in ''|*[!0-9]*) ;; *) echo "$P"; return;; esac;; esac
  P=$X
 done
 echo 0
}
sizeb() { set -- $(ls -l "$1" 2>/dev/null); echo "${5:-0}"; }

# ---- backup BEFORE any write: listings + copies to the stick ----
backup() {
 B="$BK/$1"
 rm -rf "$B" 2>/dev/null
 mkd "$B" || return 1
 {
  echo "== version"; cat /mnt/hbdata/.version; echo
  echo "== df"; df -k
  echo "== Plugins"; ls -lR "$PLUG"
  echo "== hbdebug"; ls -lR /mnt/hbdebug
  echo "== hbuser alt plugins"; ls -lR /mnt/hbuser/*/ro/Plugins
  echo "== DSP"; ls -l /mnt/EFS_RO/DSP/DM642
 } > "$B/LISTING.TXT" 2>&1
 cp -R "$PLUG" "$B/" || return 2
 cp -R /mnt/hbdebug "$B/" || return 3
 for ALT in /mnt/hbuser/*/ro/Plugins; do
  [ -d "$ALT" ] || continue
  A=${ALT#/mnt/hbuser/}; A=${A%%/*}
  mkd "$B/hbuser_$A" && cp -R "$ALT" "$B/hbuser_$A/" || return 4
 done
 echo "pre-state: Plugins/AAP=$([ -d "$TARGET" ] && echo yes || echo no) hbdebug/aap=$([ -d "$DIR" ] && echo yes || echo no)" > "$B/STATE.TXT"
 echo done > "$B/DONE.TXT"
 flush
 return 0
}
echo "== backup"
if [ ! -f "$BK/PRE/DONE.TXT" ]; then
 backup PRE || die "BACKUP_PRE_FAILED_NO_CHANGE rc=$?" 79
 echo "BACKUP_PRE_OK $BK/PRE"; cat "$BK/PRE/STATE.TXT"
else
 echo "BACKUP_PRE_KEPT $BK/PRE"; cat "$BK/PRE/STATE.TXT"
fi
backup LAST || die "BACKUP_LAST_FAILED_NO_CHANGE rc=$?" 79
echo "BACKUP_LAST_OK $BK/LAST"

# ---- logs CIC -> stick ----
if [ -d "$DIR/logs" ]; then
 mkd "$USB/AALOGS"
 for F in "$DIR"/logs/*; do
  [ -f "$F" ] || continue
  B=${F##*/}
  cp "$F" "$USB/AALOGS/$B" && W rm -f "$F" && echo "LOG_COPIED $B"
 done
fi
[ -d "$PLUG/CMD" ] && echo "NOTE old development plugin Plugins/CMD present: left untouched"

# ---- helper (byte compare, DSP patch, reboot) ----
if [ "$DRY" = 1 ]; then
 V="$PAY/dspload"                      # run from the stick: nothing copied to the CIC
else
 V=/tmp/aap_dspload                    # RAM
 if [ -f "$PAY/dspload" ]; then
  cp "$PAY/dspload" "$V" && chmod 755 "$V" || die NO_HELPER 81
  "$V" verify "$V" "$PAY/dspload" || die HELPER_BAD 81
 elif [ "$MODE" = UNINSTALL ] && [ -f "$DIR/dspload" ]; then
  cp "$DIR/dspload" "$V" && chmod 755 "$V" || V=
 else
  V=
 fi
fi
if [ -n "$V" ]; then
 "$V" verify "$V" "$V"; echo "HELPER_RUNS rc=$? ($V)"
fi
CHANGED=0

# =========================== UNINSTALL ===========================
if [ "$MODE" = UNINSTALL ]; then
 PRE="$BK/PRE"
 [ -f "$PRE/DONE.TXT" ] || echo "NOTE no AABACKUP/PRE on this stick: using the probed baseline (no Plugins/AAP, no /mnt/hbdebug/aap)"
 # flash plugin
 PST=; [ -f "$PRE/STATE.TXT" ] && read PST < "$PRE/STATE.TXT"   # no grep on the CIC
 echo "PRE ${PST:-unknown}"
 if [ -d "$PRE/Plugins/AAP" ] && [ -f "$PRE/DONE.TXT" ] && case "$PST" in *"Plugins/AAP=yes"*) true;; *) false;; esac; then
  echo "PRE state had Plugins/AAP: restoring it from $PRE/Plugins/AAP"
  flush
  mount -uw $EFS || mount -u -w /dev/fs0p3 $EFS || die REMOUNT_RW_FAIL_NO_CHANGE 85
  rm -f "$TARGET"/* ; cp "$PRE/Plugins/AAP"/* "$TARGET/" && chmod 555 "$TARGET"/* && echo PLUGIN_RESTORED || echo PLUGIN_RESTORE_FAILED
  flush; mount -ur $EFS || mount -u -r /dev/fs0p3 $EFS; flush
  CHANGED=1
 elif [ -d "$TARGET" ]; then
  flush
  mount -uw $EFS || mount -u -w /dev/fs0p3 $EFS || die REMOUNT_RW_FAIL_NO_CHANGE 85
  rm -rf "$TARGET"
  [ -d "$TARGET" ] && { echo "PLUGIN_REMOVE_FAILED"; ls -la "$TARGET"; } || echo "PLUGIN_REMOVED $TARGET"
  flush; mount -ur $EFS || mount -u -r /dev/fs0p3 $EFS; flush
  CHANGED=1
 else
  echo "PLUGIN_ABSENT"
 fi
 for ALT in /mnt/hbuser/*/ro/Plugins; do
  [ -d "$ALT/AAP" ] || continue
  rm -rf "$ALT/AAP" && echo "ALT_REMOVED $ALT/AAP"; CHANGED=1
 done
 # HDD folder
 if [ -d "$PRE/hbdebug/aap" ] && case "$PST" in *"hbdebug/aap=yes"*) true;; *) false;; esac; then
  rm -rf "$DIR" && cp -R "$PRE/hbdebug/aap" /mnt/hbdebug/ && echo "HDD_RESTORED $DIR" || echo HDD_RESTORE_FAILED
  CHANGED=1
 elif [ -d "$DIR" ]; then
  rm -rf "$DIR" && echo "HDD_REMOVED $DIR" || echo HDD_REMOVE_FAILED
  CHANGED=1
 else
  echo "HDD_ABSENT"
 fi
 echo "== after"; ls -l "$PLUG" /mnt/hbdebug
 flush
 if [ "$CHANGED" = 1 ]; then
  if [ -n "$V" ]; then echo UNINSTALLED_REBOOTING; flush; "$V" sysreboot
  else echo "UNINSTALLED: no helper to reboot, restart the CIC (hold the power button ~25 s) or switch the car off"; fi
 else
  echo NOTHING_TO_UNINSTALL_NO_REBOOT
 fi
 flush; exit 0
fi

# ======================= INSTALL / DRYRUN =======================
[ -n "$V" ] || die NO_HELPER 81
# inst SRC DST MODE: copy only if different, verify, atomic rename
inst() {
 if "$V" verify "$2" "$1"; then echo "SAME $2"; return 0; fi
 if [ "$DRY" = 1 ]; then echo "WOULD_INSTALL $2 <- $1 ($3)"; CHANGED=1; return 0; fi
 cp "$1" "$2.new" || { echo "CP_FAIL $2"; return 1; }
 "$V" verify "$2.new" "$1" || { echo "VERIFY_FAIL $2"; rm -f "$2.new"; return 1; }
 chmod "$3" "$2.new"
 mv -f "$2.new" "$2" || { echo "MV_FAIL $2"; return 1; }
 "$V" verify "$2" "$1" || { echo "FINAL_FAIL $2"; return 1; }
 echo "INSTALLED $2"; CHANGED=1
}
for F in libcicaa.so cicaalive dspload aapnetd devn-asix-r1.so AAPlugin.so AAPlugin.xml AAPlugin.manifest; do
 [ -f "$PAY/$F" ] || die "PAYLOAD_MISSING_$F" 87
done

# ---- HDD files ----
[ -d "$DIR" ] || W mkd "$DIR" || die NO_HDD_DIR 82
inst "$PAY/libcicaa.so" "$DIR/libcicaa.so" 644 || die HDD 82
inst "$PAY/cicaalive" "$DIR/cicaalive" 755 || die HDD 82
inst "$PAY/dspload" "$DIR/dspload" 755 || die HDD 82
inst "$PAY/aapnetd" "$DIR/aapnetd" 755 || die HDD 82                  # v4.6-net
inst "$PAY/devn-asix-r1.so" "$DIR/devn-asix-r1.so" 644 || die HDD 82  # v4.6-net
if [ -f "$USB/AANET.KEY" ]; then
 inst "$USB/AANET.KEY" "$DIR/net.key" 600 || die HDD 82
elif [ ! -f "$DIR/net.key" ]; then
 echo "WARNING no AANET.KEY on the stick and none installed: the network link (aapnetd) will not start"
fi
if [ -f "$USB/AAHU.CRT" ] && [ -f "$USB/AAHU.KEY" ]; then
 inst "$USB/AAHU.CRT" "$DIR/hu.crt" 600 || die HDD 82
 inst "$USB/AAHU.KEY" "$DIR/hu.key" 600 || die HDD 82
elif [ ! -f "$DIR/hu.crt" ]; then
 echo "WARNING no AAHU.CRT/AAHU.KEY on the stick and none installed: Android Auto will not connect"
fi
# Logging: AAP/logs.on on the stick -> /mnt/hbdebug/aap/logs.on (plugin "Logging"
# button can still switch it later). Not on the stick -> left as it is.
if [ -f "$PAY/logs.on" ]; then
 if [ -f "$DIR/logs.on" ]; then echo "LOGS_ON_SAME"; else W cp "$PAY/logs.on" "$DIR/logs.on" && echo "LOGS_ON_INSTALLED"; fi
fi
# Optional settings from the stick root (geom keymap vlead_ms video driver gps idrive idr_s mic vfc .txt).
# idrive.txt (v2, E61): "off" = iDrive not sent to the phone, "invert" = rotary reversed.
# idr_s.txt (v3, E61): keyframe refresh period in seconds (3..120), 0 = off, default 10 (v4: 30, v4.1: off).
# vflush.txt (v4.3 only): ignored since v4.4A (repeat frames removed); kept in the list so an old copy is removed.
# vfc.txt (v4, E61): video flow control "K hold_ms guard_ms" (default 7 150 3000) or "off".
# dspdbg.txt (v4.5.2, E61): "60" = DSP debug level 60 all session + classified DSP log (logs ON); absent = off.
# mic.txt (v3.1, E61): "on" = car microphone + voice key for the Android Auto assistant
# (OPT-IN); "default" or no mic.txt on the stick = removed = off (v3 behaviour).
# net.txt (v4.6-net): "off" = the plugin does not start aapnetd.
# vtrim.txt (v4.6.1): "off" = no video PTS trim; "N" = margin in ms (20..1000), default 60.
# vsess.txt (v4.6.8, parked tests only): "off" | "N" s, valid for one AA start, see docs/V4.6.8-PTS.md; absent = normal.
# alat.txt (v4.6.1): media audio latency "alead_ms [keep_ms [over_ms]]" (default 200 43 64) or "off" (= v4.6).
# anamorph.txt (v4.6.2): "wide" or "normal" = anamorphic 720x480 AA UI; needs the matching geom.txt (docs/V4.6.2-ANAMORPH.md).
for N in geom keymap vlead_ms video driver gps idrive idr_s mic vfc vflush dspdbg net vtrim vsess alat anamorph; do
 typeset -u U=$N
 F=
 for S in "$USB/$N.txt" "$USB/$N.TXT" "$USB/$U.TXT"; do
  [ -f "$S" ] && { F=$S; break; }
 done
 if [ -z "$F" ]; then
  [ -f "$DIR/$N.txt" ] && { W rm -f "$DIR/$N.txt"; echo "SETTING_REMOVED $N.txt (not on stick -> built-in default)"; }
  continue
 fi
 read W1 < "$F"
 case "$W1" in
 default*) W rm -f "$DIR/$N.txt"; echo "SETTING_REMOVED $N.txt"; continue;;
 esac
 if "$V" verify "$DIR/$N.txt" "$F"; then echo "SETTING_SAME $N.txt"
 else W cp "$F" "$DIR/$N.txt" && echo "SETTING_INSTALLED $N.txt: $W1"; fi
done
# DSP image: rebuilt from the car's own copy (dspload accepts only a known size+CRC);
# it is only ever linked into RAM by the plugin (pathmgr), flash is never modified.
if [ "$DRY" = 1 ]; then
 mkd "$USB/AADRYRUN"
 "$V" patch "$USB/AADRYRUN/dvd_dm642_aa.bin" && echo "DSP_PATCH_OK (copy on stick: AADRYRUN/dvd_dm642_aa.bin)" || echo "DSP_PATCH_FAILED_UNKNOWN_DSP_IMAGE"
 [ -f "$USB/AADRYRUN/dvd_dm642_aa.bin" ] && inst "$USB/AADRYRUN/dvd_dm642_aa.bin" "$DIR/dvd_dm642_aa.bin" 644
else
 "$V" patch /tmp/aap_dsp.bin || die DSP_PATCH_FAILED_UNKNOWN_DSP_IMAGE 83
 inst /tmp/aap_dsp.bin "$DIR/dvd_dm642_aa.bin" 644 || die DSP 83
 rm -f /tmp/aap_dsp.bin
fi

# ---- plugin on flash ----
PCHG=0
for S in so xml manifest; do "$V" verify "$TARGET/AAPlugin.$S" "$PAY/AAPlugin.$S" || PCHG=1; done
if [ "$PCHG" = 1 ]; then
 NEED=0
 for S in so xml manifest; do NEED=$((NEED + $(sizeb "$PAY/AAPlugin.$S") / 1024 + 1)); done
 FREE=$(freekb $EFS)
 echo "EFS_RO free ${FREE} KB, plugin needs ${NEED} KB (+1024 KB margin)"
 [ "$FREE" -ge $((NEED + 1024)) ] || die "EFS_RO_TOO_FULL_NO_CHANGE" 88
 if [ "$DRY" = 1 ]; then
  echo "WOULD: mount -uw $EFS; mkdir -p $TARGET; copy+verify .AAPlugin.{so,xml,manifest}.new; chmod 555; mv to AAPlugin.*; verify; mount -ur $EFS"
  CHANGED=1
 else
  flush
  mount -uw $EFS || mount -u -w /dev/fs0p3 $EFS || die REMOUNT_RW_FAIL_NO_CHANGE 85
  OK=1
  mkd "$TARGET" || OK=0
  for S in so xml manifest; do
   [ "$OK" = 1 ] || break
   cp "$PAY/AAPlugin.$S" "$TARGET/.AAPlugin.$S.new" && "$V" verify "$TARGET/.AAPlugin.$S.new" "$PAY/AAPlugin.$S" || OK=0
  done
  if [ "$OK" = 1 ]; then
   for S in so xml manifest; do
    chmod 555 "$TARGET/.AAPlugin.$S.new"
    mv -f "$TARGET/.AAPlugin.$S.new" "$TARGET/AAPlugin.$S" && "$V" verify "$TARGET/AAPlugin.$S" "$PAY/AAPlugin.$S" || OK=0
   done
  fi
  rm -f "$TARGET"/.AAPlugin.*.new
  flush; mount -ur $EFS || mount -u -r /dev/fs0p3 $EFS; flush
  if [ "$OK" != 1 ]; then echo "PLUGIN_WRITE_FAILED"; ls -l "$TARGET"; flush; exit 86; fi
  echo PLUGIN_INSTALLED; CHANGED=1
 fi
else
 echo PLUGIN_SAME
fi
# ---- alternative HmiMain plugin folders (none on this car per probe) ----
for ALT in /mnt/hbuser/*/ro/Plugins; do
 [ -d "$ALT" ] || continue
 [ -d "$ALT/AAP" ] || W mkd "$ALT/AAP" || { echo "ALT_DIR_FAIL $ALT"; continue; }
 for S in xml manifest; do inst "$PAY/AAPlugin.$S" "$ALT/AAP/AAPlugin.$S" 644; done
done
echo "== after"; ls -l "$PLUG" "$TARGET" "$DIR" 2>&1
flush
if [ "$DRY" = 1 ] && [ -f "$USB/TEST/cicaa_probe" ]; then
 echo "== cicaa_probe (read-only: no USB, no DSP, writes only to the stick)"
 "$USB/TEST/cicaa_probe" "$PAY/libcicaa.so" > "$USB/TEST/probe.txt" 2>&1; echo "CICAA_PROBE rc=$?"
 flush
fi
if [ "$DRY" = 1 ]; then
 echo "DRYRUN_DONE changes_needed=$CHANGED (nothing was written to the CIC, no reboot)"
elif [ "$CHANGED" = 1 ]; then
 echo "INSTALLED_REBOOTING"; flush
 "$DIR/dspload" sysreboot
else
 echo "UP_TO_DATE_NO_REBOOT"
fi
flush
exit 0
