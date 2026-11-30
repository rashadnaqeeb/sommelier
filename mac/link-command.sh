#!/bin/sh
# Put the installed sommelier command on the PATH: a link in ~/.local/bin, and that folder added to the PATH in
# ~/.zprofile when it is not on it already. Says what it did.
set -eu
dest="$HOME/Library/Application Support/Sommelier"
bin="$HOME/.local/bin"
mkdir -p "$bin"
ln -sf "$dest/sommelier" "$bin/sommelier"
echo "Linked $bin/sommelier."
case ":$PATH:" in
  *":$bin:"*) ;;
  *)
    if ! grep -qs '.local/bin' "$HOME/.zprofile"; then
      printf '\n# Added by Sommelier\nexport PATH="$HOME/.local/bin:$PATH"\n' >> "$HOME/.zprofile"
      echo "Added ~/.local/bin to the PATH in ~/.zprofile. Open a new Terminal window to use sommelier."
    fi
    ;;
esac
