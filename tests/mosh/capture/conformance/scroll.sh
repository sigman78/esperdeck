#!/bin/sh
# Whole-screen scroll with a background colour set, so mosh-server's diff
# carries DECSTBM plus LF and the rows scrolled in must take the colour
# (BCE). run.sh PORT sh scroll.sh
sleep 2
H=$(stty size | cut -d' ' -f1)
W=$(stty size | cut -d' ' -f2)
printf '\033[0m\033[H\033[2J'
i=1
while [ "$i" -le "$H" ]; do
    printf '\033[%d;1Hline %d' "$i" "$i"
    i=$((i + 1))
done
sleep 1
printf '\033[%d;1H\033[44m\n\n\n\n\n\033[0m' "$H"
sleep 1
i=$((H - 4))
while [ "$i" -le "$H" ]; do
    printf '\033[%d;%dH|' "$i" "$W"
    i=$((i + 1))
done
exec sleep 600
