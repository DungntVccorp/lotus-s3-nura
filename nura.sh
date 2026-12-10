#!/bin/bash
# Usage: ~/nura-work/nura.sh <cmd...>   — runs <cmd> in the pmbootstrap build container
# NURA_HOSTDEV=1: bind the VM /dev so loop partition nodes (loop0p1..) appear (needed for install images)
set -e
TTY=""; [ -t 0 ] && TTY="-it"
DEV=""; [ -n "$NURA_HOSTDEV" ] && DEV="-v /dev:/dev"
exec kiri run --rm $TTY $DEV --privileged --platform linux/amd64 \
  -v "$HOME/nura-work:/work" -v nura-pmb:/pmb -w /work \
  -e XDG_CONFIG_HOME=/work/config \
  nura-builder "$@"
