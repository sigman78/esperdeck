#!/bin/sh
# A coloured listing for the conformance run: run.sh PORT sh lscolor.sh
sleep 2
ls -la --color=always /usr/bin /etc | head -300
exec sleep 600
