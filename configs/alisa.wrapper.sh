#!/bin/bash
set -eu
cd "$(dirname "$(realpath "$0")")"
export PATH="$PWD/admin-tools:$PATH" ALISA_HOME="$PWD/admin-tools/alisa-state"
cd alisa-voice-linux
exec python3 -c 'from alisa_cli import cli; raise SystemExit(cli.main())' native "$@"
