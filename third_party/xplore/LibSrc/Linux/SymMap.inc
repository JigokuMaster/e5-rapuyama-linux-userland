//----------------------------
// X-plore Linux backend - SYM layer.
// Included at file scope in SdlGraph.cpp. This file is yours: customize it per device, it is not
// overwritten by updates.
//
// The Nokia E5 keyboard picks special characters with SYM + key (SYM is held, then a key is pressed).
// Tell the backend which SDL key is SYM, then list what each key produces while SYM is held.
//   * SYM_KEY_DEFAULT below, or the environment variable XPLORE_KEY_SYM (decimal or 0x..); -1 = no SYM key.
//     Use XPLORE_KEYLOG=1 to see the sym= numbers SDL reports for each key.
//   * sym_table: { SDL key, character }, terminated by { 0, 0 }. Characters are delivered like typed text
//     (to text editors and to the application), so any Unicode value is fine, e.g. 0x20AC.
// Keys that are not in the table behave normally while SYM is held.
//----------------------------

static const int SYM_KEY_DEFAULT = 307;

struct S_sym_entry{
   int sym;
   unsigned ch;
};

static const S_sym_entry sym_table[] = {
                              //examples - replace with the characters printed on your keyboard
   //{ SDLK_q, '1' },
   //{ SDLK_w, '2' },
   //{ SDLK_a, '@' },
   //{ SDLK_e, 0x20AC },       //euro sign
   { 0, 0 }
};
