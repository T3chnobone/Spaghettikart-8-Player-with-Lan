# Smooth menu arrows

Patch 0053 builds in these four pictures (`src/port/textures/menu_arrows.inc`): the left/right arrows used on the
main menu profile picker, VIDEO SETTINGS, the Time Trial ghost picker and LAN GAME setup, and the chevrons on the
DATA page. They are white with a black outline; the game tints them in each menu's colour. To make them again:

```
python3 make_arrows.py out
python3 embed.py out <SpaghettiKart>/src/port/textures/menu_arrows.inc
```

A PNG with the same name (`menu_arrow_left.png`, `menu_arrow_right.png`, `menu_chevron_left.png`,
`menu_chevron_right.png`) in the game's `textures` folder replaces the built-in one.
