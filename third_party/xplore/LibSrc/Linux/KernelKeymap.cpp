//----------------------------
// X-plore Linux backend - kernel console keymap (Fn, Sym and the other layers of the E5 keyboard).
//
// The E5 keyboard layout lives in the kernel console keymap (loadkeys / e5-keymap): Fn is a sticky
// modifier (Ctrl-R, table 128), Sym and Shift select other tables. SDL only reports raw keys, so
// this file loads the keymap with KDGKBENT and applies it like the kernel console does (kbd_keycode;
// same logic as yaft's notty.h and the LVGL apps' lvkeys.h). Keys are still read through SDL.
//
// What it decides, per key event (KernelKeymapKey):
//   * modifier keys (Shift, Ctrl, Alt, Sym ...): tracked; they still reach the application,
//     except the sticky ones (Fn), which are pure keymap modifiers and are swallowed.
//   * any other key while a layer is active (Fn armed, Sym held, ...): the keymap's character or
//     navigation key replaces the key. Plain keys and Shift+key stay SDL's (it knows the layout).
//   * keys the keymap gives no usable result for fall back to SDL.
// Softkeys are never touched (XPLORE_KK_BYPASS).
//
// This file must not include application headers: <linux/keyboard.h> defines K_ENTER, K_HOME ...
// as macros which would clash with the application's key enum. SdlGraph.cpp maps the neutral codes.
//
// Environment:
//   XPLORE_KERNEL_KEYMAP=0   don't use the kernel keymap
//   XPLORE_KK_OFFSET=n       subtract n from SDL's scancode to get the kernel keycode
//                            (0 for evdev-based SDL; 8 for X11-style scancodes)
//   XPLORE_KK_BYPASS=a,b,..  keycodes the keymap must never touch (default 1,56,125 = Esc and the softkeys)
//----------------------------

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/kd.h>

#if defined(__has_include)
#  if __has_include(<linux/keyboard.h>)
#     define KK_OK 1
#  endif
#else
#  define KK_OK 1
#endif

#include "KernelKeymap.h"

#ifdef KK_OK

#include <linux/keyboard.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 02000000
#endif

#define KK_KEYS 256
#define KK_TABLES 256

static bool g_ok = false;
static int g_offset = 0;
static int g_bypass[16] = { 1, 56, 125 };
static int g_nbypass = 3;
static uint16_t g_map[KK_TABLES][KK_KEYS];
static bool g_has[KK_TABLES];
static int g_down[8];                        //how many keys of each kind are held
static unsigned g_state;                     //kinds currently held (bit = KG_*)
static unsigned g_slock;                     //sticky kinds armed for the next key (Fn)
static unsigned g_lock;                      //locks toggled on
static int g_caps;
static int g_last_code, g_last_r;            //key held with a layer result (for auto-repeat)

static bool ReadTable(int fd, int table, uint16_t *out){
   struct kbentry ke;
   ke.kb_table = (unsigned char)table;
   ke.kb_index = 0;
   ke.kb_value = 0;
   if(ioctl(fd, KDGKBENT, &ke) < 0 || ke.kb_value==K_NOSUCHMAP)
      return false;
   for(int code=1; code<KK_KEYS; code++){
      ke.kb_table = (unsigned char)table;
      ke.kb_index = (unsigned char)code;
      ke.kb_value = 0;
      uint16_t v = ioctl(fd, KDGKBENT, &ke) < 0 ? 0 : ke.kb_value;
      out[code] = (v==K_HOLE || v==K_NOSUCHMAP) ? 0 : v;
   }
   return true;
}

bool KernelKeymapInit(){
   const char *e = getenv("XPLORE_KERNEL_KEYMAP");
   if(e && *e=='0')
      return false;
   if((e = getenv("XPLORE_KK_OFFSET")))
      g_offset = atoi(e);
   if((e = getenv("XPLORE_KK_BYPASS"))){
      g_nbypass = 0;
      while(*e && g_nbypass<16){
         g_bypass[g_nbypass++] = atoi(e);
         while(*e && *e!=',')
            e++;
         if(*e==',')
            e++;
      }
   }
   static const char *const cons[] = { "/dev/tty0", "/dev/console", "/dev/tty1", NULL };
   int fd = -1;
   for(int i=0; cons[i] && fd<0; i++)
      fd = open(cons[i], O_RDONLY | O_NOCTTY | O_CLOEXEC);
   if(fd<0)
      return false;
   memset(g_map, 0, sizeof(g_map));
   memset(g_has, 0, sizeof(g_has));
   int layers = 0;
   for(int t=0; t<KK_TABLES; t++){
      if(ReadTable(fd, t, g_map[t])){
         g_has[t] = true;
         if(t>1)
            layers++;
      }
   }
   close(fd);
   g_ok = g_has[0] && layers>0;
   return g_ok;
}

void KernelKeymapReset(){
   memset(g_down, 0, sizeof(g_down));
   g_state = g_slock = 0;
   g_last_code = g_last_r = 0;
}

static bool IsModifier(uint16_t v){
   const int t = KTYP(v);
   return v && (t==KT_SHIFT || t==KT_LOCK || t==KT_SLOCK || v==K_CAPS);
}

static void KShift(int kg, bool up){
   if(kg==KG_CAPSSHIFT){
      kg = KG_SHIFT;
      if(!up)
         g_caps = 0;
   }
   if(kg<0 || kg>7)
      return;
   if(up){
      if(g_down[kg])
         g_down[kg]--;
   }else
      g_down[kg]++;
   if(g_down[kg])
      g_state |= 1u << kg;
   else
      g_state &= ~(1u << kg);
}

static int Translate(uint16_t v){
   static const char padc[] = "0123456789+-*/\r,.";
   const int c = KVAL(v);
   switch(KTYP(v)){
   case KT_LATIN:
   case KT_LETTER:
      if(c==13 || c==10) return KK_ENTER;
      if(c==8 || c==127) return KK_BACKSPACE;
      if(c==9) return KK_TAB;
      if(c==27) return KK_ESC;
      return c>=32 ? c : 0;              //other control characters: leave the key to SDL
   case KT_SPEC:
      return v==K_ENTER ? KK_ENTER : 0;
   case KT_CUR:
      {
         static const int m[4] = { KK_DOWN, KK_LEFT, KK_RIGHT, KK_UP };
         return c<4 ? m[c] : 0;
      }
   case KT_FN:
      switch(c){
      case 20: return KK_HOME;           //Find
      case 22: return KK_DELETE;         //Remove
      case 23: return KK_END;            //Select
      case 24: return KK_PGUP;
      case 25: return KK_PGDN;
      }
      return 0;
   case KT_PAD:
      if(c<17){
         const int ch = (unsigned char)padc[c];
         return ch=='\r' ? KK_ENTER : ch;
      }
      return 0;
   }
   return 0;
}

int KernelKeymapKey(int scancode, bool down, bool repeat, bool shift, bool *eat){
   *eat = false;
   const int code = scancode - g_offset;
   if(!g_ok || code<=0 || code>=KK_KEYS)
      return 0;
   for(int i=0; i<g_nbypass; i++)
      if(g_bypass[i]==code)
         return 0;
   const bool up = !down;
   const unsigned fin = ((g_state | g_slock) ^ g_lock) & (KK_TABLES-1);
   const uint16_t vf = g_has[fin] ? g_map[fin][code] : 0;
   const uint16_t v0 = g_map[0][code];
   const uint16_t m = IsModifier(vf) ? vf : (IsModifier(v0) ? v0 : 0);

   if(m){
      const int t = KTYP(m);
      if(t==KT_SHIFT){
         if(!repeat)
            KShift(KVAL(m), up);
         if(down)
            g_slock = 0;                 //any other key ends a sticky modifier
      }else if(t==KT_LOCK){
         if(down && !repeat && KVAL(m)<8)
            g_lock ^= 1u << KVAL(m);
         if(down)
            g_slock = 0;
      }else if(t==KT_SLOCK){
                              //Fn: pure keymap modifier, arms the next key
         if(!repeat)
            KShift(KVAL(m), up);
         if(down && !repeat && KVAL(m)<8)
            g_slock ^= 1u << KVAL(m);
         *eat = true;
      }else if(m==K_CAPS){
         if(down && !repeat)
            g_caps = !g_caps;
      }
      return 0;                          //Shift, Ctrl, Alt, Sym ... still go to the application
   }

   if(up){
      if(code==g_last_code)
         g_last_code = g_last_r = 0;
      return 0;
   }
   if(repeat && code==g_last_code && g_last_r)
      return g_last_r;
   int r = 0;
   if(fin & ~1u){                        //a layer (Fn, Sym ...) is active; plain/Shift keys stay SDL's
      uint16_t v = g_has[fin] ? g_map[fin][code] : 0;
      if(KTYP(v)==KT_LETTER && g_caps && g_has[fin^1u] && g_map[fin^1u][code])
         v = g_map[fin^1u][code];
      r = Translate(v);
   }
   if(!repeat)
      g_slock = 0;
   g_last_code = r ? code : 0;
   g_last_r = r;
   return r;
}

#else   //no kernel keyboard headers

bool KernelKeymapInit(){ return false; }
void KernelKeymapReset(){}
int KernelKeymapKey(int, bool, bool, bool, bool *eat){ *eat = false; return 0; }

#endif
