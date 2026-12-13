#!/usr/bin/env python3
"""Generate the project's hand-authored 5x7 bitmap font in LVGL C format."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
OUTPUT_DIR = ROOT / "main/fonts"

# Each glyph is a hand-authored grid of five columns by seven rows.
# Lowercase ASCII intentionally maps to the corresponding uppercase glyph;
# the device UI currently presents labels in uppercase.
GLYPHS = {
    " ": ("00000",) * 7,
    "!": ("00100", "00100", "00100", "00100", "00100", "00000", "00100"),
    '"': ("01010", "01010", "01010", "00000", "00000", "00000", "00000"),
    "#": ("01010", "01010", "11111", "01010", "11111", "01010", "01010"),
    "$": ("00100", "01111", "10100", "01110", "00101", "11110", "00100"),
    "%": ("11001", "11010", "00100", "01000", "10110", "00110", "00000"),
    "&": ("01100", "10010", "10100", "01000", "10101", "10010", "01101"),
    "'": ("00100", "00100", "00100", "00000", "00000", "00000", "00000"),
    "(": ("00010", "00100", "01000", "01000", "01000", "00100", "00010"),
    ")": ("01000", "00100", "00010", "00010", "00010", "00100", "01000"),
    "*": ("00000", "10101", "01110", "11111", "01110", "10101", "00000"),
    "+": ("00000", "00100", "00100", "11111", "00100", "00100", "00000"),
    ",": ("00000", "00000", "00000", "00000", "00110", "00100", "01000"),
    "-": ("00000", "00000", "00000", "11111", "00000", "00000", "00000"),
    ".": ("00000", "00000", "00000", "00000", "00000", "00110", "00110"),
    "/": ("00001", "00010", "00010", "00100", "01000", "01000", "10000"),
    "0": ("01110", "10001", "10011", "10101", "11001", "10001", "01110"),
    "1": ("00100", "01100", "00100", "00100", "00100", "00100", "01110"),
    "2": ("01110", "10001", "00001", "00010", "00100", "01000", "11111"),
    "3": ("11110", "00001", "00001", "01110", "00001", "00001", "11110"),
    "4": ("00010", "00110", "01010", "10010", "11111", "00010", "00010"),
    "5": ("11111", "10000", "10000", "11110", "00001", "00001", "11110"),
    "6": ("01110", "10000", "10000", "11110", "10001", "10001", "01110"),
    "7": ("11111", "00001", "00010", "00100", "01000", "01000", "01000"),
    "8": ("01110", "10001", "10001", "01110", "10001", "10001", "01110"),
    "9": ("01110", "10001", "10001", "01111", "00001", "00001", "01110"),
    ":": ("00000", "00110", "00110", "00000", "00110", "00110", "00000"),
    ";": ("00000", "00110", "00110", "00000", "00110", "00100", "01000"),
    "<": ("00010", "00100", "01000", "10000", "01000", "00100", "00010"),
    "=": ("00000", "11111", "00000", "11111", "00000", "00000", "00000"),
    ">": ("01000", "00100", "00010", "00001", "00010", "00100", "01000"),
    "?": ("01110", "10001", "00001", "00010", "00100", "00000", "00100"),
    "@": ("01110", "10001", "10111", "10101", "10111", "10000", "01111"),
    "A": ("01110", "10001", "10001", "11111", "10001", "10001", "10001"),
    "B": ("11110", "10001", "10001", "11110", "10001", "10001", "11110"),
    "C": ("01111", "10000", "10000", "10000", "10000", "10000", "01111"),
    "D": ("11110", "10001", "10001", "10001", "10001", "10001", "11110"),
    "E": ("11111", "10000", "10000", "11110", "10000", "10000", "11111"),
    "F": ("11111", "10000", "10000", "11110", "10000", "10000", "10000"),
    "G": ("01111", "10000", "10000", "10111", "10001", "10001", "01111"),
    "H": ("10001", "10001", "10001", "11111", "10001", "10001", "10001"),
    "I": ("01110", "00100", "00100", "00100", "00100", "00100", "01110"),
    "J": ("00111", "00010", "00010", "00010", "10010", "10010", "01100"),
    "K": ("10001", "10010", "10100", "11000", "10100", "10010", "10001"),
    "L": ("10000", "10000", "10000", "10000", "10000", "10000", "11111"),
    "M": ("10001", "11011", "10101", "10101", "10001", "10001", "10001"),
    "N": ("10001", "11001", "11001", "10101", "10011", "10011", "10001"),
    "O": ("01110", "10001", "10001", "10001", "10001", "10001", "01110"),
    "P": ("11110", "10001", "10001", "11110", "10000", "10000", "10000"),
    "Q": ("01110", "10001", "10001", "10001", "10101", "10010", "01101"),
    "R": ("11110", "10001", "10001", "11110", "10100", "10010", "10001"),
    "S": ("01111", "10000", "10000", "01110", "00001", "00001", "11110"),
    "T": ("11111", "00100", "00100", "00100", "00100", "00100", "00100"),
    "U": ("10001", "10001", "10001", "10001", "10001", "10001", "01110"),
    "V": ("10001", "10001", "10001", "10001", "10001", "01010", "00100"),
    "W": ("10001", "10001", "10001", "10101", "10101", "10101", "01010"),
    "X": ("10001", "10001", "01010", "00100", "01010", "10001", "10001"),
    "Y": ("10001", "10001", "01010", "00100", "00100", "00100", "00100"),
    "Z": ("11111", "00001", "00010", "00100", "01000", "10000", "11111"),
    "[": ("01110", "01000", "01000", "01000", "01000", "01000", "01110"),
    "\\": ("10000", "01000", "01000", "00100", "00010", "00010", "00001"),
    "]": ("01110", "00010", "00010", "00010", "00010", "00010", "01110"),
    "^": ("00100", "01010", "10001", "00000", "00000", "00000", "00000"),
    "_": ("00000", "00000", "00000", "00000", "00000", "00000", "11111"),
    "`": ("01000", "00100", "00010", "00000", "00000", "00000", "00000"),
    "{": ("00011", "00100", "00100", "11000", "00100", "00100", "00011"),
    "|": ("00100", "00100", "00100", "00100", "00100", "00100", "00100"),
    "}": ("11000", "00100", "00100", "00011", "00100", "00100", "11000"),
    "~": ("00000", "00000", "01001", "10110", "00000", "00000", "00000"),
}

# Private-use glyphs keep the heavier dashboard chevrons separate from text.
STATUS_GLYPHS_1X = {
    0xE000: ("00011", "00110", "01100", "11000", "01100", "00110", "00011"),
    0xE001: ("11000", "01100", "00110", "00011", "00110", "01100", "11000"),
}

ICON_GLYPHS_16 = {
    "⏹": (
        "0000000000000000",
        "0000000000000000",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0011111111111100",
        "0000000000000000",
        "0000000000000000",
    ),
    "⏻": (
        "0000000110000000",
        "1111000110001111",
        "1111000110001111",
        "1100000110000011",
        "1100000110000011",
        "1100000110000011",
        "1100000110000011",
        "1100000000000011",
        "1100000000000011",
        "1100000000000011",
        "1100000000000011",
        "1100000000000011",
        "1100000000000011",
        "1100000000000011",
        "1111111111111111",
        "1111111111111111",
    ),
    "⚙": (
        "0000000110000000",
        "0110000110000110",
        "0111101111011110",
        "0011111111111100",
        "0011111111111100",
        "0001111111111000",
        "0011110000111100",
        "1111110000111111",
        "1111110000111111",
        "0011110000111100",
        "0001111111111000",
        "0011111111111100",
        "0011111111111100",
        "0111101111011110",
        "0110000110000110",
        "0000000110000000",
    ),
    "▶": (
        "0010000000000000",
        "0011100000000000",
        "0011110000000000",
        "0011111100000000",
        "0011111110000000",
        "0011111111100000",
        "0011111111110000",
        "0011111111111100",
        "0011111111111100",
        "0011111111110000",
        "0011111111100000",
        "0011111110000000",
        "0011111100000000",
        "0011110000000000",
        "0011100000000000",
        "0010000000000000",
    ),
}


def canonical_character(character: str) -> str:
    return character.upper() if "a" <= character <= "z" else character


def pack_glyph(rows: tuple[str, ...], scale: int) -> bytes:
    pixels = []
    for row in rows:
        expanded = [int(pixel) for pixel in row for _ in range(scale)]
        for _ in range(scale):
            pixels.extend(expanded)

    packed = bytearray((len(pixels) + 7) // 8)
    for index, pixel in enumerate(pixels):
        if pixel:
            packed[index // 8] |= 0x80 >> (index % 8)
    return bytes(packed)


def format_bytes(values: bytes, indent: str = "    ") -> str:
    lines = [values[offset:offset + 12] for offset in range(0, len(values), 12)]
    return ",\n".join(
        indent + ", ".join(f"0x{value:02x}" for value in line) for line in lines
    )


def generate_font(scale: int, suffix: str) -> None:
    bitmap = bytearray()
    offsets: dict[str, int] = {}
    descriptors = ["    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},"]
    advance = 6 * scale
    for codepoint in range(32, 127):
        character = chr(codepoint)
        canonical = canonical_character(character)
        rows = GLYPHS[canonical]
        if canonical not in offsets:
            offsets[canonical] = len(bitmap)
            if canonical != " ":
                bitmap.extend(pack_glyph(rows, scale))
        width = 0 if canonical == " " else 5 * scale
        height = 0 if canonical == " " else 7 * scale
        descriptors.append(
            "    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, "
            ".ofs_x = 0, .ofs_y = 0},"
            % (offsets[canonical], advance * 16, width, height)
        )

    line_height = 8 * scale
    baseline = scale
    font_name = f"pixel_font_{suffix}"
    source = f'''/* Hand-authored 5x7 binary bitmap font, expanded {scale}x. */

#include "lvgl.h"

static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {{
{format_bytes(bitmap)}
}};

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
{chr(10).join(descriptors)}
}};

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
    {{
        .range_start = 32, .range_length = 95, .glyph_id_start = 1,
        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,
        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
    }}
}};

static lv_font_fmt_txt_glyph_cache_t glyph_cache;
static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = 1,
    .bpp = 1,
    .kern_classes = 0,
    .bitmap_format = LV_FONT_FMT_TXT_PLAIN,
    .cache = &glyph_cache
}};

const lv_font_t {font_name} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {line_height},
    .base_line = {baseline},
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = 0,
    .underline_thickness = 1,
    .dsc = &font_dsc
}};
'''
    output = OUTPUT_DIR / f"{font_name}.c"
    output.write_text(source, encoding="utf-8")
    print(f"Wrote {output.relative_to(ROOT)} ({len(bitmap)} bitmap bytes)")


def generate_icon_font_16() -> None:
    bitmap = bytearray()
    descriptors = [
        "    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},"
    ]
    cmaps = []
    sorted_icons = sorted(ICON_GLYPHS_16.items(), key=lambda item: ord(item[0]))
    for glyph_index, (character, rows) in enumerate(sorted_icons, start=1):
        bitmap_index = len(bitmap)
        bitmap.extend(pack_glyph(rows, scale=1))
        descriptors.append(
            "    {.bitmap_index = %d, .adv_w = 288, .box_w = 16, .box_h = 16, "
            ".ofs_x = 0, .ofs_y = 0}," % bitmap_index
        )
        cmaps.append(
            "    {\n"
            "        .range_start = %d, .range_length = 1, .glyph_id_start = %d,\n"
            "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,\n"
            "        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY\n"
            "    }" % (ord(character), glyph_index)
        )

    cmap_text = ",\n".join(cmaps)
    source = f'''/* Hand-authored 16x16 binary UI icon font. */

#include "lvgl.h"

static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {{
{format_bytes(bitmap)}
}};

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
{chr(10).join(descriptors)}
}};

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
{cmap_text}
}};

static lv_font_fmt_txt_glyph_cache_t glyph_cache;
static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = {len(cmaps)},
    .bpp = 1,
    .kern_classes = 0,
    .bitmap_format = LV_FONT_FMT_TXT_PLAIN,
    .cache = &glyph_cache
}};

const lv_font_t icon_font_16 = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = 18,
    .base_line = 2,
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = 0,
    .underline_thickness = 1,
    .dsc = &font_dsc
}};
'''
    output = OUTPUT_DIR / "icon_font_16.c"
    output.write_text(source, encoding="utf-8")
    print(f"Wrote {output.relative_to(ROOT)} ({len(bitmap)} bitmap bytes)")


def generate_status_font_1x() -> None:
    bitmap = bytearray()
    descriptors = [
        "    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},"
    ]
    for rows in STATUS_GLYPHS_1X.values():
        bitmap_index = len(bitmap)
        bitmap.extend(pack_glyph(rows, scale=1))
        descriptors.append(
            "    {.bitmap_index = %d, .adv_w = 96, .box_w = 5, .box_h = 7, "
            ".ofs_x = 0, .ofs_y = 0}," % bitmap_index
        )

    start_codepoint = min(STATUS_GLYPHS_1X)
    glyph_count = len(STATUS_GLYPHS_1X)
    source = f'''/* Private-use bitmap glyphs for dashboard session indicators. */

#include "lvgl.h"

static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {{
{format_bytes(bitmap)}
}};

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
{chr(10).join(descriptors)}
}};

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
    {{
        .range_start = {start_codepoint}, .range_length = {glyph_count},
        .glyph_id_start = 1, .unicode_list = NULL, .glyph_id_ofs_list = NULL,
        .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
    }}
}};

static lv_font_fmt_txt_glyph_cache_t glyph_cache;
static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = 1,
    .bpp = 1,
    .kern_classes = 0,
    .bitmap_format = LV_FONT_FMT_TXT_PLAIN,
    .cache = &glyph_cache
}};

const lv_font_t status_font = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = 8,
    .base_line = 1,
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = 0,
    .underline_thickness = 1,
    .dsc = &font_dsc
}};
'''
    output = OUTPUT_DIR / "status_font.c"
    output.write_text(source, encoding="utf-8")
    print(f"Wrote {output.relative_to(ROOT)} ({len(bitmap)} bitmap bytes)")


def generate_digit_font_10x() -> None:
    scale = 10
    bitmap = bytearray()
    descriptors = [
        "    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},"
    ]
    bitmap.extend(pack_glyph(GLYPHS["-"], scale))
    descriptors.append(
        "    {.bitmap_index = 0, .adv_w = %d, .box_w = %d, .box_h = %d, "
        ".ofs_x = 0, .ofs_y = 0},"
        % (6 * scale * 16, 5 * scale, 7 * scale)
    )
    for character in "0123456789":
        bitmap_index = len(bitmap)
        bitmap.extend(pack_glyph(GLYPHS[character], scale))
        descriptors.append(
            "    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, "
            ".ofs_x = 0, .ofs_y = 0},"
            % (bitmap_index, 6 * scale * 16, 5 * scale, 7 * scale)
        )

    source = f'''/* Hand-authored 5x7 number glyphs, expanded 10x. */

#include "lvgl.h"

static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {{
{format_bytes(bitmap)}
}};

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
{chr(10).join(descriptors)}
}};

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
    {{
        .range_start = {ord('-')}, .range_length = 1, .glyph_id_start = 1,
        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,
        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
    }},
    {{
        .range_start = {ord('0')}, .range_length = 10, .glyph_id_start = 2,
        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,
        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
    }}
}};

static lv_font_fmt_txt_glyph_cache_t glyph_cache;
static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = 2,
    .bpp = 1,
    .kern_classes = 0,
    .bitmap_format = LV_FONT_FMT_TXT_PLAIN,
    .cache = &glyph_cache
}};

const lv_font_t digit_font_10x = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {8 * scale},
    .base_line = {scale},
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = 0,
    .underline_thickness = 1,
    .dsc = &font_dsc
}};
'''
    output = OUTPUT_DIR / "digit_font_10x.c"
    output.write_text(source, encoding="utf-8")
    print(f"Wrote {output.relative_to(ROOT)} ({len(bitmap)} bitmap bytes)")


def main() -> None:
    if set(range(32, 127)) - {ord(character) for character in GLYPHS} - set(range(ord("a"), ord("z") + 1)):
        raise ValueError("font glyph table does not cover printable ASCII")
    for character, rows in GLYPHS.items():
        if len(rows) != 7 or any(len(row) != 5 or set(row) - {"0", "1"} for row in rows):
            raise ValueError(f"invalid 5x7 glyph: {character!r}")
    for character, rows in ICON_GLYPHS_16.items():
        if len(rows) != 16 or any(len(row) != 16 or set(row) - {"0", "1"} for row in rows):
            raise ValueError(f"invalid 16x16 icon glyph: {character!r}")
    if sorted(STATUS_GLYPHS_1X) != list(
        range(min(STATUS_GLYPHS_1X), min(STATUS_GLYPHS_1X) + len(STATUS_GLYPHS_1X))
    ):
        raise ValueError("status font codepoints must be contiguous")
    for codepoint, rows in STATUS_GLYPHS_1X.items():
        if len(rows) != 7 or any(len(row) != 5 or set(row) - {"0", "1"} for row in rows):
            raise ValueError(f"invalid status glyph: U+{codepoint:04X}")

    OUTPUT_DIR.mkdir(parents=True, exist_ok=True)
    generate_font(scale=1, suffix="1x")
    generate_font(scale=2, suffix="2x")
    generate_status_font_1x()
    generate_digit_font_10x()
    generate_icon_font_16()


if __name__ == "__main__":
    main()
