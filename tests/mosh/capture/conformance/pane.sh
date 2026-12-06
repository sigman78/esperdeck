#!/bin/sh
# Prints the tmux pane that run.sh started, with SGR (tmux capture-pane -e).
tmux -L conf capture-pane -p -e -t conf
