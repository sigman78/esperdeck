#!/bin/sh
# The tsm conformance cases (docs/mosh.md "tsm conformance"), drawn in
# a tmux pane under mosh-server. run.sh starts it; compare.sh compares
# the deck's screen with the pane. Each case sits on its own rows. A
# sentinel '|' in the last column keeps tmux's capture from trimming
# erased cells.
sleep 2                     # the client's resize lands first
W=$(stty size | cut -d' ' -f2)
e=$(printf '\033')
at() { printf '\033[%d;%dH' "$1" "$2"; }
bar() { at "$1" "$W"; printf '\033[0m|'; }

printf '\033[0m\033[H\033[2J'

# rows 1-2: deferred wrap; exactly W cells, then a row that wraps once
at 1 1; i=0; while [ $i -lt "$W" ]; do printf 'a'; i=$((i+1)); done
printf 'b'
# row 3: W cells then CR LF must not leave an empty row
at 3 1; i=0; while [ $i -lt "$W" ]; do printf 'c'; i=$((i+1)); done
printf '\r\nd'

# row 5: BCE on EL; row 6: BCE on ECH mid-row
at 5 1; printf 'EL\033[44m\033[K'; bar 5
at 6 1; printf 'ECH\033[42m\033[10X\033[0m after'; bar 6

# rows 8-11: DECSTBM region, LF at the bottom margin scrolls in BCE rows
at 8 1; printf 'r8'; at 9 1; printf 'r9'; at 10 1; printf 'r10'; at 11 1; printf 'r11'
printf '\033[8;11r'; at 11 1; printf '\033[45m\n\n\033[0m'; printf '\033[r'
bar 8; bar 9; bar 10; bar 11

# rows 13-15: SGR set mosh writes
at 13 1; printf '\033[1mB\033[0m \033[2mF\033[0m \033[3mI\033[0m \033[4mU\033[0m \033[5mK\033[0m \033[7mR\033[0m \033[8mX\033[0m.'
printf ' \033[31mr\033[32mg\033[33my\033[34mb\033[35mm\033[36mc\033[37mw\033[0m'
printf ' \033[91mR\033[92mG\033[93mY\033[94mB\033[0m \033[41;30mbg\033[0m \033[101mBB\033[0m'
at 14 1; n=0; while [ $n -lt 32 ]; do printf '\033[38;5;%dm#\033[48;5;%dm \033[0m' $((n*8)) $((255-n*8)); n=$((n+1)); done
at 15 1; n=0; while [ $n -lt 16 ]; do printf '\033[38;2;%d;%d;%dmT\033[48;2;%d;10;20m \033[0m' $((n*16)) $((255-n*16)) 128 $((n*16)); n=$((n+1)); done
printf ' \033[1;4;31;43mmix\033[22mnb\033[24mnu\033[39mdf\033[49mdb\033[0m'

# rows 17-20: wide characters at the right margin
at 17 1; printf 'wide \344\275\240\345\245\275 end'
at 18 $((W-1)); printf '\344\275\240'             # fits in the last two cells
at 19 "$W"; printf '\344\275\240'                 # one cell left: wraps to row 20
# row 21: a combining mark with no base, then a normal pair
at 21 1; printf '\314\201x e\314\201 \302\240'

# row 23: long OSC 52 and OSC 8 must be swallowed whole
at 23 1; printf 'osc['
printf '\033]52;c;'; i=0; while [ $i -lt 60 ]; do printf 'QUFBQUFB'; i=$((i+1)); done; printf '\a'
printf '\033]8;;http://example.invalid/'; i=0; while [ $i -lt 40 ]; do printf 'pathpath'; i=$((i+1)); done
printf '\033\link\033]8;;\033\]'

# row 25: modes mosh ignores
at 25 1; printf '\033[?1004h\033[?9h\033[?1005h\033[?1015hmodes ok\033[?1004l\033[?9l\033[?1005l\033[?1015l'

at 27 1; printf 'done'
exec sleep 600
