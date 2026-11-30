# Sommelier

Makes Windows games and access mods speak through your Mac's screen reader under CrossOver.

## Needs

- An Apple Silicon Mac, macOS 14 or later
- [CrossOver](https://www.codeweavers.com/crossover), the paid version
- [NotProton](https://github.com/NotProtonNot/NotProton), for Steam games

NotProton needs an activated, paid copy of CrossOver, so CrossOver's free trial is not enough.

## Install

Download Sommelier from the latest release, move Sommelier.app to Applications and open it.

## Use

- Steam games are listed for you. Set each one to NotProton in Steam and launch it once first.
- Other games already installed: choose Add a Non-Steam Game and pick the game's .exe. Keep each game in a folder
  of its own.
- Games with an installer: choose Install a Game from Windows Installer and pick the installer (.exe or .msi), or
  the .zip, .7z or .rar it came in, or open it with Sommelier from Finder. Sommelier installs it with the
  installer's windows hidden, then sets it up. Installers made with Inno Setup, NSIS or Windows Installer work;
  others it says it cannot run.
- A game that downloads as a setup .exe (most audio games' websites offer one) needs no Windows: pick that .exe
  with Install a Game from Windows Installer, and Sommelier installs and sets it up without you clicking through
  the installer.
- Select a game, choose Details, then Set Up. Set up again after updates.
- Some older audio games, such as those made with BGT, can take several minutes to load under Wine on an Apple
  Silicon Mac, as the Mac translates the game's old Intel code. Once loaded, they play at normal speed.
- Voices changes the voices games use for their own audio, if they request a specific Windows voice. From here you can set a specific Mac voice to correspond to common Windows voices like David and Mark.

The app installs a `sommelier` command too (Sommelier menu, Install Command-Line Tool).

To uninstall, choose Uninstall Sommelier from the Sommelier menu. It takes Sommelier out of every game and
bottle it set up, deletes its files and moves the app to the Trash. Your games, saves and bottles stay.

## Building

`mac/install.sh` builds and installs from source; `mac/build-app.sh` builds the app. Both need the .NET SDK, 10
or later, mingw-w64, innoextract and 7-Zip (`brew install dotnet mingw-w64 innoextract sevenzip`).

Licence: MIT. See THIRD-PARTY-NOTICES.md for included components.
