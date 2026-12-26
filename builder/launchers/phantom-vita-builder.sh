#!/bin/sh
# Phantom Vita's builder: opens its page in your browser. Needs Python 3.8 or newer (python3).
cd "$(dirname "$0")" || exit 1
PYTHONPATH=builder exec python3 -B -m phantom_builder "$@"
