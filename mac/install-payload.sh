#!/bin/sh
# Install the payload this script sits in (see build-payload.sh) into ~/Library/Application Support/Sommelier.
# Each part is copied beside the installed one and swapped in, so a failed copy leaves the old one in place.
# voices.txt is written only when there is none. Nothing runs at login: each game's launch options or launcher
# starts the helper, and it exits with the game.
set -eu
src=$(cd "$(dirname "$0")" && pwd)
dest="$HOME/Library/Application Support/Sommelier"
mkdir -p "$dest"
chmod 700 "$dest"
for part in helper win tools; do
  rm -rf "$dest/$part.new"
  cp -R "$src/$part" "$dest/$part.new"
  rm -rf "$dest/$part"
  mv "$dest/$part.new" "$dest/$part"
done
for script in sommelier-run sommelier link-command.sh; do
  cp "$src/$script" "$dest/$script.new"
  chmod 755 "$dest/$script.new"
  mv "$dest/$script.new" "$dest/$script"
done
if [ ! -f "$dest/voices.txt" ]; then
  cp "$src/voices.txt" "$dest/voices.txt"
fi
cp "$src/version" "$dest/version"
