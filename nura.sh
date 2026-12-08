#!/bin/bash
# Usage: ~/nura-work/nura.sh <cmd...>   — runs <cmd> in the pmbootstrap build container
set -e
TTY=""; [ -t 0 ] && TTY="-it"
exec kiri run --rm $TTY --privileged --platform linux/amd64 \
  -v "$HOME/nura-work:/work" -w /work \
  -e XDG_CONFIG_HOME=/work/config \
  nura-builder "$@"
