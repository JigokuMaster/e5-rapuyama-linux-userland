// Interface of KernelKeymap.cpp (no kernel or application headers here).
#ifndef XPLORE_KERNELKEYMAP_H
#define XPLORE_KERNELKEYMAP_H

// results of KernelKeymapKey: > 0 = a character (Unicode), < 0 = one of these
enum{
   KK_ENTER = -1, KK_BACKSPACE = -2, KK_TAB = -3, KK_ESC = -4,
   KK_DOWN = -5, KK_LEFT = -6, KK_RIGHT = -7, KK_UP = -8,
   KK_HOME = -9, KK_DELETE = -10, KK_END = -11, KK_PGUP = -12, KK_PGDN = -13
};

bool KernelKeymapInit();               //false: no kernel keymap with a sticky key (Fn) available
void KernelKeymapReset();              //forget the armed sticky key (focus lost)
// Feed every SDL key event. Returns 0 when the key is not changed by the keymap; otherwise the
// replacement (see above). *eat is set for the Fn key itself, which must not reach the application.
int KernelKeymapKey(int scancode, bool down, bool repeat, bool shift, bool *eat);

#endif
