#!/bin/ksh
# loader4: the CIC runs this ~2 s BEFORE /fs/usb0 exists (it starts on
# /mnt/umassXXXX). Wait (sleep, or a busy loop if no sleep) up to ~90 s for /fs/usb0/AARUN.sh, then run as before.
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/opt/bin:/mnt/EFS_RO/bin:/proc/boot
export PATH
U=/fs/usb0
for M in /mnt/umass*; do [ -f $M/AASTICK.TXT ] && echo "loader4 start $M" >> $M/LOADER0.TXT; done
sync
N=0; L=90
sleep 0 2>/dev/null || L=400000
while [ ! -f $U/AARUN.sh ] && [ $N -lt $L ]; do
 [ $L = 90 ] && sleep 1
 N=$((N+1))
done
echo "loader4 wait=$N" >> $U/LOADER.TXT
sync
[ -f $U/AARUN.sh ] && ksh $U/AARUN.sh > $U/AARUN.OUT 2>&1
echo "install rc=$?" >> $U/LOADER.TXT
sync
[ -f $U/AADIAG2.sh ] && ksh $U/AADIAG2.sh > $U/AADIAG2.OUT 2>&1
echo "diag rc=$?" >> $U/LOADER.TXT
sync
