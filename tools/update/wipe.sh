#!/bin/ksh
# run-staged: deletes the microphone sample and the copied log pieces, nothing else (docs/MIC2.md section 5).
# Only unlinks: the disk blocks are not overwritten. No reboot needed.
PATH=/bin:/usr/bin:/proc/boot
L=/mnt/hbdebug/aap/logs
N=0; BAD=0
for F in "$L/mic16k.raw" "$L"/part_*; do
 [ -f "$F" ] || continue
 rm -f "$F"
 if [ -f "$F" ]; then echo "STILL_THERE $F"; BAD=1; else echo "DELETED $F"; N=$((N + 1)); fi
done
sync
echo "RESULT DELETED=$N CHANGED=0 REBOOT_NEEDED=0"
exit $BAD
