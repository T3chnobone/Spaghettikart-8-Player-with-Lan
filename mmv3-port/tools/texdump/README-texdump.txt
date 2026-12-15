texdump.exe - dump every game texture without playing (for MMV3 texture packs)

1. Copy texdump.exe into the game folder (next to MICRO.EXE), or into its textures folder.
2. Double-click it. It reads the level files in LEVELS\ and writes every track, menu and
   pre-race texture page to textures\dump\ as <hash>.png. Files already there are left alone.
   It takes a few seconds. The game does not need to be running (or closed).
3. Edit or upscale the files (for example with upscale.exe, which reads textures\dump\), keep the
   names, and put them in textures\ or textures\upscaled\. With HD texture packs on, mmv3 uses
   them in place of the game's textures.

The names and pixels are exactly the ones mmv3's in-game dump (F1 > Graphics > Dump textures)
gives the same textures, so files from both can be mixed.

textures\dump-sources.txt lists which level file and page each texture comes from, so you can
tell which track a file belongs to (for example POOL\POOL1.BIN page 3).

Not included: car textures. Before each race the game copies the pictures of the cars taking
part into three shared texture pages, so what those pages look like (and their names) depends on
which cars are racing. Videos and anything the game draws into a texture while running are not
included either. Turn on F1 > Graphics > Dump textures while playing to get those.
