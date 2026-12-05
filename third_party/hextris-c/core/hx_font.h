/*
 * hx_font.h - built-in 5x7 bitmap font (upper case, digits, a few symbols).
 * Optional helper for graphics backends that have no font support.
 */
#ifndef HX_FONT_INCLUDED_H
#define HX_FONT_INCLUDED_H

#ifdef __cplusplus
extern "C" {
#endif

#define HX_FONT_W 5
#define HX_FONT_H 7

/* 1 if pixel (col 0..4, row 0..6) of glyph `ch` is set; lower case is mapped
   to upper case, unknown characters are blank. */
int hx_font_pixel(int ch, int col, int row);

#ifdef __cplusplus
}
#endif

#endif /* HX_FONT_INCLUDED_H */
