#!/usr/bin/env bash
# Checks and applies deploy/msp.nft. Needs root (or CAP_NET_ADMIN).
#   scripts/setup_firewall.sh            check, apply, show
#   scripts/setup_firewall.sh --check    syntax check only
#   scripts/setup_firewall.sh --remove   delete the msp_guard table
set -euo pipefail

RULES="$(cd "$(dirname "$0")/.." && pwd)/deploy/msp.nft"

command -v nft >/dev/null || { echo "nft not found (apt install nftables)" >&2; exit 1; }

case "${1:-apply}" in
  --check)
    nft -c -f "$RULES" && echo "syntax OK: $RULES"
    ;;
  --remove)
    nft delete table inet msp_guard 2>/dev/null && echo "removed table inet msp_guard" || echo "table not present"
    ;;
  apply)
    if [[ $EUID -ne 0 ]]; then echo "run as root: sudo $0" >&2; exit 1; fi
    nft -c -f "$RULES"
    nft -f "$RULES"
    nft list table inet msp_guard
    ;;
  *)
    echo "usage: $0 [--check|--remove]" >&2; exit 2
    ;;
esac
