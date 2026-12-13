# Shower Monitor bitmap font

`pixel_font` is a hand-authored 5x7 grid font. Its glyphs are defined
directly as black-or-white pixels in `tools/generate_pixel_font.py`; they are
not rasterized from an antialiased outline font. The generator expands that
grid to native 1x and 2x LVGL fonts. Lowercase ASCII maps to uppercase, which
matches the device's uppercase UI labels.
The generator also creates a 10x number font, including the placeholder dash,
for the dashboard's large litre reading and reboot countdown.

The generated pixel fonts contain printable ASCII only, with the normal thin
`<` and `>` text glyphs. The dashboard's thicker session progress chevrons use
two private-use glyphs in `status_font.c`, so they do not change how
angle brackets render in other text. The power (`⏻`), settings/BOOT (`⚙`), stop
(`⏹`), and play (`▶`) symbols are defined only in the dedicated 16x16 1-bit
icon font.

Regenerate the LVGL C files from the repository root with:

```sh
python3 tools/generate_pixel_font.py
```
