//----------------------------
// X-plore Linux backend - Fn layer.
// Included at file scope in SdlGraph.cpp. This file is yours: customize it per device, it is not
// overwritten by updates.
//
// Fn works like SYM (see SymMap.inc): Fn is a pure modifier, held while another key is pressed.
//   * FN_KEY_DEFAULT below, or the environment variable XPLORE_KEY_FN (decimal or 0x..); -1 = no Fn key.
//     Use XPLORE_KEYLOG=1 to see the sym= number SDL reports for the Fn key.
//   * fn_table: { SDL key, result }, terminated by { 0, 0 }. The result is either
//       - a character (typed text, any Unicode value, e.g. '1', '@', 0x20AC), or
//       - a key code from the app's key list (K_HOME, K_END, K_PAGE_UP, K_PAGE_DOWN, K_DEL,
//         K_CURSORLEFT ...), which text editors handle too (Home/End move the cursor).
// Keys that are not in the table behave normally while Fn is held.
//----------------------------

static const int FN_KEY_DEFAULT = 305;

static const S_sym_entry fn_table[] = {
                              //examples - replace with what your keyboard prints next to the keys
   //{ SDLK_LEFT,  K_HOME },
   //{ SDLK_RIGHT, K_END },
   //{ SDLK_UP,    K_PAGE_UP },
   //{ SDLK_DOWN,  K_PAGE_DOWN },
   //{ SDLK_q, '1' },
   //{ SDLK_w, '2' },
   { 0, 0 }
};
