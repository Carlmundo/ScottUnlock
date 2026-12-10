# Unlock Debug Menu for Scott Pilgrim vs. The World: The Game – Complete Edition

## Features
Unlocks the debug menu with the following options:
- kill all spawn enemies
- max HP
- unlock skills
- Level Up!
- attribute modify (you can go far beyond the 100 limit)
- ghost mode

## Install
[Download the release .zip](https://github.com/Carlmundo/ScottUnlock/releases/latest/download/ScottUnlock.zip) and extract the files (`winmm.dll` and `ScottUnlock.ini`) into the game folder, beside `Scott.exe`.

## Use
1. Start the game and load into a level.
2. Press Ctrl+D or click the right stick (also known as R3/RS).
	- Ctrl+D always uses Player 1
	- Right-stick clicks use that controller's player

The ini file contents are:
```ini
Debug = 1
```
Set `Debug = 0` to turn off the debug menu.

## Uninstall
Delete `winmm.dll` and `ScottUnlock.ini` from the game folder.
