# Pad-Hub pad pictures

Patch 0049 builds in small copies of [Pad-Hub](https://github.com/T3chnobone/Pad-Hub)'s controller
pictures (`src/port/padhub/padhub_icons.inc`). To make them again from Pad-Hub's `assets` folder:

```
python3 make_icons.py <Pad-Hub>/assets out
python3 embed.py out <SpaghettiKart>/src/port/padhub/padhub_icons.inc
```

For each pad (`xbox360`, `xboxone`, `ps4`, `ps5`) there is the picture (`padhub_<pad>.png`, drawn as it is),
the white plastic (`padhub_<pad>_body.png`, drawn in the player's colour), the light bar for PS4/PS5
(`padhub_<pad>_led.png`, drawn in the colour it is lit) and the four Xbox 360 ring quadrants
(`padhub_xbox360_q1.png` .. `_q4.png`). A PNG with the same name in the game's `textures` folder
replaces the built-in one.
