# ScottUnlock for Scott Pilgrim vs. The World: The Game – Complete Edition

## Features
If enabled:
- Skip the intro screens
- Unlock the debug menu with the following options:
	- kill all spawn enemies
	- max HP
	- unlock skills
	- Level Up!
	- attribute modify (you can go far beyond the 100 limit)
	- ghost mode
- Mr. Chau always appears on the level select map when playing offline
- Ultra Wide support

## Install
[Download the latest .zip](https://github.com/Carlmundo/ScottUnlock/raw/refs/heads/main/ScottUnlock.zip) and extract the files (`winmm.dll` and `ScottUnlock.ini`) into the game folder, beside `Scott.exe`.

## Use
1. Start the game and load into a level.
2. Press Ctrl+D or click the right stick (also known as R3/RS).
	- Ctrl+D always uses Player 1
	- Right-stick clicks use that controller's player

The ini file contents are:
```ini
SkipIntro = 1
Debug = 1
MrChau = 0
UltraWide = 0
```
Change a setting to 0 to turn it off, or 1 to turn it on.

## Uninstall
Delete `winmm.dll` and `ScottUnlock.ini` from the game folder.
