#!/bin/sh
# Build Sommelier from source and install it into ~/Library/Application Support/Sommelier, with the sommelier
# command on the PATH. The Sommelier app does the same from the payload it carries; this is for building by hand.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/sommelier-payload-XXXXXX")
trap 'rm -rf "$work"' EXIT
sh "$here/build-payload.sh" "$work/payload"
sh "$work/payload/install-payload.sh"
sh "$HOME/Library/Application Support/Sommelier/link-command.sh"
echo "Installed to $HOME/Library/Application Support/Sommelier"
echo "Set up a game: sommelier setup \"<Steam game name>\" or sommelier setup <path to the game's exe>"
