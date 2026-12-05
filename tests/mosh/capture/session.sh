#!/bin/sh
# The program capture.sh runs under mosh-server. The middle screen is
# random 256-colour cells: it compresses badly, so its instruction
# needs several fragments.
printf 'hello from mosh\r\n'
sleep 2
python3 -c '
import random
r = random.Random(7501)
for y in range(22):
    print("".join("\033[38;5;%d;48;5;%dm%c" % (r.randrange(256), r.randrange(256),
                  r.randrange(33, 127)) for x in range(80)), end="\033[0m\r\n")
'
sleep 2
printf '\033[H\033[2J\033[1;31mred\033[0m done\r\n'
sleep 2
