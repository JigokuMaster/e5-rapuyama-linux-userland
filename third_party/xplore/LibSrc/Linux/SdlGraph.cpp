//----------------------------
// X-plore Linux backend - step 1
// SDL 1.2 backend: screen (IGraph), keyboard/mouse input, timers/alarms, main loop.
//
// Environment:
//   XPLORE_SIZE=WxH     window/screen size (default 320x240, the Nokia E5 screen)
//   XPLORE_MOUSE=1      report a pointing device (touch UI); default is keyboard-only
//   XPLORE_FULLSCREEN=1 request a fullscreen video mode
//   XPLORE_KEYLOG=1     print every key event (sym/scancode/unicode) to stderr - to find E5 key codes
//   XPLORE_KEY_MENU=n   SDL keysym number acting as left softkey (Menu), in addition to F1
//   XPLORE_KEY_BACK2=n  SDL keysym number acting as right softkey (Back/secondary), in addition to F2
//   XPLORE_KEY_SYM=n    SDL keysym number of the SYM key (layer table: SymMap.inc)
//   XPLORE_KEY_FN=n     SDL keysym number of the Fn key (layer table: FnMap.inc)
//----------------------------
#include <SDL.h>
#ifdef main
#undef main
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <sys/stat.h>

#include <AppBase.h>
#include <Util.h>
#include <Cstr.h>
#include <TimeDate.h>
#include <IGraph.h>

static bool g_quit = false;

                              //software text editor (TextEditLinux.cpp)
bool LinuxTextEditKey(int vk, dword key_bits);   //true = key consumed by the active editor
void LinuxTextEditTick();                        //cursor blinking
static bool g_keylog = false;
static int g_key_menu = -1, g_key_sec = -1;

static int EnvInt(const char *name){
   const char *e = getenv(name);
   return e && *e ? (int)strtol(e, NULL, 0) : -1;
}

                              //SYM layer (SYM + key = special character): configure in SymMap.inc
#include "SymMap.inc"
static int g_key_sym = -1;
static bool g_sym_held = false;

                              //Fn layer (Fn + key = character or key code): configure in FnMap.inc
#include "FnMap.inc"
#include "KernelKeymap.h"
static bool g_kk = false;
static int g_key_fn = -1;
static bool g_fn_held = false;     //Fn armed: applies to the next key
static bool g_fn_phys = false;     //Fn physically down

static unsigned FnLookup(int sym){
   for(const S_sym_entry *e=fn_table; e->sym; e++){
      if(e->sym==sym)
         return e->ch;
   }
   return 0;
}

static unsigned SymLookup(int sym){
   for(const S_sym_entry *e=sym_table; e->sym; e++){
      if(e->sym==sym)
         return e->ch;
   }
   return 0;
}

//----------------------------

class IGraph_imp: public IGraph{
   friend IGraph *IGraphCreate(C_application_base *app, dword flags);

   C_application_base *app;
   SDL_Surface *screen;       //window / video surface (owned by SDL)
   SDL_Surface *bb_surf;      //wraps 'backbuffer'
   byte *backbuffer;
   int sx, sy;
   dword key_bits;            //currently pressed combination of keys (GKEY_*)
   bool mouse_down;
   bool key_down[SDLK_LAST];  //for detecting auto-repeat

//----------------------------

   static void GetWantedSize(int &w, int &h){
      w = 320; h = 240;
      const char *e = getenv("XPLORE_SIZE");
      int a, b;
      if(e && sscanf(e, "%dx%d", &a, &b)==2 && a>=64 && b>=64 && a<=4096 && b<=4096){
         w = a; h = b;
      }
   }

//----------------------------

   bool Construct(dword flags){
      app->ig_flags = flags;
      app->InitInputCaps();
      if(SDL_Init(SDL_INIT_VIDEO)<0){
         fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
         return false;
      }
      g_keylog = getenv("XPLORE_KEYLOG")!=NULL;
      g_key_menu = EnvInt("XPLORE_KEY_MENU");
      g_key_sec = EnvInt("XPLORE_KEY_BACK2");
      g_key_sym = EnvInt("XPLORE_KEY_SYM");
      if(g_key_sym<0)
         g_key_sym = SYM_KEY_DEFAULT;
      g_kk = KernelKeymapInit();
      if(g_keylog)
         fprintf(stderr, "kernel keymap (Fn): %s\n", g_kk ? "loaded" : "not available");
      g_key_fn = EnvInt("XPLORE_KEY_FN");
      if(g_key_fn<0)
         g_key_fn = FN_KEY_DEFAULT;
      GetWantedSize(sx, sy);
      Uint32 vflags = SDL_SWSURFACE;
      if(getenv("XPLORE_FULLSCREEN"))
         vflags |= SDL_FULLSCREEN;
      screen = SDL_SetVideoMode(sx, sy, 32, vflags);
      if(!screen){
         fprintf(stderr, "SDL_SetVideoMode failed: %s\n", SDL_GetError());
         return false;
      }
      sx = screen->w;
      sy = screen->h;
      SDL_WM_SetCaption("X-plore", "X-plore");
      SDL_EnableUNICODE(1);
      SDL_EnableKeyRepeat(400, 60);

                              //back buffer: 32-bit if the app allows it, 16-bit 565 otherwise
      const byte bpp = (flags&IG_SCREEN_ALLOW_32BIT) ? 32 : 16;
      const_cast<S_pixelformat&>(app->GetPixelFormat()).Init(bpp);
      const S_pixelformat &pf = app->GetPixelFormat();
      app->_scrn_sx = sx;
      app->_scrn_sy = sy;
      screen_pitch = sx * pf.bytes_per_pixel;
      backbuffer = (byte*)calloc(screen_pitch, sy);
      if(!backbuffer)
         return false;
      bb_surf = SDL_CreateRGBSurfaceFrom(backbuffer, sx, sy, pf.bits_per_pixel, screen_pitch, pf.r_mask, pf.g_mask, pf.b_mask, 0);
      if(!bb_surf)
         return false;
      return true;
   }

//----------------------------
// IGraph interface

   virtual void _UpdateScreen(const S_rect *rects = NULL, dword num_rects = 0) const{
      if(!screen || !bb_surf)
         return;
      SDL_Rect sr[16];
      if(!rects || !num_rects || num_rects>16){
         SDL_BlitSurface(bb_surf, NULL, screen, NULL);
         SDL_UpdateRect(screen, 0, 0, 0, 0);
         return;
      }
      int n = 0;
      for(dword i=0; i<num_rects; i++){
         int x0 = Max(0, rects[i].x), y0 = Max(0, rects[i].y);
         int x1 = Min(sx, rects[i].x+rects[i].sx), y1 = Min(sy, rects[i].y+rects[i].sy);
         if(x1<=x0 || y1<=y0)
            continue;
         sr[n].x = (Sint16)x0; sr[n].y = (Sint16)y0;
         sr[n].w = (Uint16)(x1-x0); sr[n].h = (Uint16)(y1-y0);
         SDL_Rect dst = sr[n];
         SDL_BlitSurface(bb_surf, &sr[n], screen, &dst);
         ++n;
      }
      if(n)
         SDL_UpdateRects(screen, n, sr);
   }

   virtual void *_GetBackBuffer() const{ return backbuffer; }

   virtual void _UpdateFlags(dword new_flags, dword flags_mask){
      app->ig_flags = (app->ig_flags & ~flags_mask) | (new_flags & flags_mask);
   }

   virtual S_point _GetFullScreenSize() const{ return S_point(sx, sy); }

//----------------------------
// Keyboard

   void KeyEvent(const SDL_keysym &ks, bool down){
      int sym = ks.sym;
      if(g_keylog)
         fprintf(stderr, "key %s sym=%d scancode=%d unicode=%d mod=0x%x\n", down ? "down" : "up  ", sym, (int)ks.scancode, (int)ks.unicode, (unsigned)ks.mod);
      bool repeat = false;
      if(sym>=0 && sym<SDLK_LAST){
         if(down){
            repeat = key_down[sym];
            key_down[sym] = true;
         }else
            key_down[sym] = false;
      }
                              //user-configured softkey aliases (the E5 keypad doesn't send F1/F2)
      if(sym==g_key_menu) sym = SDLK_F1;
      else if(sym==g_key_sec) sym = SDLK_F2;
      if(g_key_sym>=0 && sym==g_key_sym){
                              //SYM is a pure modifier: it only switches the SYM layer on/off
         g_sym_held = down;
         return;
      }
      int kk_vk = 0;
      if(g_kk){
                              //kernel console keymap: the E5 Fn key is a sticky modifier there
         bool eat = false;
         kk_vk = KernelKeymapKey((int)ks.scancode, down, repeat, (ks.mod&KMOD_SHIFT)!=0, &eat);
         if(eat)
            return;
      }
      if(g_key_fn>=0 && sym==g_key_fn){
                              //Fn is sticky like in the kernel keymap: tap Fn, then press the key
                              //(it is released before the next key); holding it works as well
         if(down && !repeat)
            g_fn_held = !g_fn_held;
         g_fn_phys = down;
         return;
      }
      unsigned sym_char = g_sym_held ? SymLookup(sym) : 0;
      if(g_fn_held && down){
         if(!sym_char)
            sym_char = FnLookup(sym);
         if(!g_fn_phys)
            g_fn_held = false;           //any key ends the sticky Fn
      }
      if(!sym_char && kk_vk){
         switch(kk_vk){
         case KK_ENTER: sym_char = K_ENTER; break;
         case KK_BACKSPACE: sym_char = K_BACKSPACE; break;
         case KK_TAB: sym_char = K_TAB; break;
         case KK_ESC: sym_char = K_BACK; break;
         case KK_DOWN: sym_char = K_CURSORDOWN; break;
         case KK_LEFT: sym_char = K_CURSORLEFT; break;
         case KK_RIGHT: sym_char = K_CURSORRIGHT; break;
         case KK_UP: sym_char = K_CURSORUP; break;
         case KK_HOME: sym_char = K_HOME; break;
         case KK_DELETE: sym_char = K_DEL; break;
         case KK_END: sym_char = K_END; break;
         case KK_PGUP: sym_char = K_PAGE_UP; break;
         case KK_PGDN: sym_char = K_PAGE_DOWN; break;
         default: if(kk_vk>0) sym_char = (unsigned)kk_vk;
         }
      }
      dword bits = key_bits, bit = 0;
      int vk = 0;
      if(sym_char)
         vk = (int)sym_char;           //SYM + key = special character, delivered as typed text
      else
      switch(sym){
                              //explicit key table: edit KeyMap.inc (kept separate so it can be customized per device)
#include "KeyMap.inc"
      default:
         {
            const bool shift = (key_bits&GKEY_SHIFT);
            if((key_bits&(GKEY_CTRL|GKEY_ALT)) && sym>=32 && sym<127){
                              //with ctrl/alt, unicode is a control code; deliver plain letter/digit like Windows build
               vk = sym;
               if(shift && vk>='a' && vk<='z')
                  vk -= 'a'-'A';
            }else if(ks.unicode>=32 && ks.unicode!=127)
               vk = ks.unicode;
         }
      }
      if(bit && !repeat){
         if(down) bits |= bit;
         else bits &= ~bit;
      }
      if(down && vk && LinuxTextEditKey(vk, bits)){
                              //consumed by the active text editor, application mode doesn't see it
         key_bits = bits;
         return;
      }
                              //Symbian convention: the Backspace key is the app's "delete" key (K_DEL).
                              //(The editor above already got the real Backspace.)
      if(vk==K_BACKSPACE)
         vk = K_DEL;
      if((down && vk) || key_bits!=bits){
         key_bits = bits;
         if(!down)
            vk = 0;
         app->ProcessInputInternal((IG_KEY)vk, repeat, key_bits, S_point(0, 0), 0);
      }
   }

//----------------------------

public:
   IGraph_imp(C_application_base *_app):
      app(_app),
      screen(NULL),
      bb_surf(NULL),
      backbuffer(NULL),
      sx(0), sy(0),
      key_bits(0),
      mouse_down(false)
   {
      memset(key_down, 0, sizeof(key_down));
      screen_pitch = 0;
   }

   ~IGraph_imp(){
      if(bb_surf) SDL_FreeSurface(bb_surf);
      free(backbuffer);
      SDL_Quit();
   }

//----------------------------
// Process pending SDL events. Called from the main loop only.

   void PumpEvents(){
      SDL_Event e;
      while(SDL_PollEvent(&e) && !g_quit){
         switch(e.type){
         case SDL_QUIT:
            g_quit = true;
            break;
         case SDL_KEYDOWN: KeyEvent(e.key.keysym, true); break;
         case SDL_KEYUP: KeyEvent(e.key.keysym, false); break;
         case SDL_MOUSEBUTTONDOWN:
            if(e.button.button==SDL_BUTTON_LEFT){
               mouse_down = true;
               app->ProcessInputInternal(K_NOKEY, false, key_bits, S_point(e.button.x, e.button.y), MOUSE_BUTTON_1_DOWN);
            }
            break;
         case SDL_MOUSEBUTTONUP:
            if(e.button.button==SDL_BUTTON_LEFT && mouse_down){
               mouse_down = false;
               app->ProcessInputInternal(K_NOKEY, false, key_bits, S_point(e.button.x, e.button.y), MOUSE_BUTTON_1_UP);
            }
            break;
         case SDL_MOUSEMOTION:
            if(mouse_down)
               app->ProcessInputInternal(K_NOKEY, false, key_bits, S_point(e.motion.x, e.motion.y), MOUSE_BUTTON_1_DRAG);
            break;
         case SDL_ACTIVEEVENT:
            if(e.active.state&SDL_APPINPUTFOCUS){
               if(!e.active.gain){
                  key_bits = 0;               //don't keep keys "stuck" when focus is lost
                  memset(key_down, 0, sizeof(key_down));
                  g_sym_held = false;
                  g_fn_held = false;
                  g_fn_phys = false;
                  KernelKeymapReset();
               }
               app->FocusChange(e.active.gain!=0);
            }
            break;
         case SDL_VIDEOEXPOSE:
            _UpdateScreen(NULL, 0);
            break;
         }
      }
   }
};

//----------------------------

IGraph *IGraphCreate(C_application_base *app, dword flags){
   IGraph_imp *ig = new IGraph_imp(app);
   if(!ig->Construct(flags)){
      delete ig;
      return NULL;
   }
   return ig;
}

//----------------------------
// Application observer: timers, alarms, lifecycle.

class C_app_observer{
public:
   class C_timer_imp: public C_application_base::C_timer{
   public:
      C_app_observer *obs;
      void *context;
      bool alarm;
      dword ms;               //period (timer) or alarm time (alarm, S_date_time seconds)
      dword last_tick;
      bool on;

      C_timer_imp(C_app_observer *o): obs(o), context(NULL), alarm(false), ms(0), last_tick(0), on(false){
         obs->Register(this);
      }
      ~C_timer_imp(){
         obs->Unregister(this);
      }
      virtual void Pause(){ on = false; }
      virtual void Resume(){
         if(!on){
            on = true;
            last_tick = GetTickTime();
         }
      }
   };

   enum{ MAX_TIMERS = 64 };
   C_timer_imp *timers[MAX_TIMERS];
   int num_timers;
   C_application_base *app;
   dword last_alarm_check;

   C_app_observer(): num_timers(0), app(NULL), last_alarm_check(0){}

   void Register(C_timer_imp *t){
      if(num_timers<MAX_TIMERS)
         timers[num_timers++] = t;
   }
   void Unregister(C_timer_imp *t){
      for(int i=0; i<num_timers; i++){
         if(timers[i]==t){
            timers[i] = timers[--num_timers];
            return;
         }
      }
   }
   bool IsRegistered(C_timer_imp *t) const{
      for(int i=0; i<num_timers; i++)
         if(timers[i]==t) return true;
      return false;
   }

   C_application_base::C_timer *CreateTimer(dword ms, void *context){
      C_timer_imp *t = new C_timer_imp(this);
      t->alarm = false;
      t->ms = ms;
      t->context = context;
      t->Resume();
      return t;
   }
   C_application_base::C_timer *CreateAlarm(dword time, void *context){
      C_timer_imp *t = new C_timer_imp(this);
      t->alarm = true;
      t->ms = time;
      t->context = context;
      t->Resume();
      return t;
   }
   void MakeTouchFeedback(C_application_base::E_TOUCH_FEEDBACK_MODE){}
   void Exit(){ g_quit = true; }

//----------------------------

   bool InitApp(const char *arg){
                              //argv[1] is opened as a document only if it is an existing regular file.
                              //(Launchers such as GMenu2X pass a directory / other arguments; ignore those.)
      char resolved[PATH_MAX];
      const char *open_path = NULL;
      struct stat st;
      if(arg && *arg && realpath(arg, resolved) && !stat(resolved, &st) && S_ISREG(st.st_mode))
         open_path = resolved;
      app = CreateApplication();
      if(!app)
         return false;
      app->InitInternal(this, open_path!=NULL);
      app->Construct();
      if(!app->GetIGraph()){
         fprintf(stderr, "X-plore: graphics init failed\n");
         return false;
      }
      app->UpdateScreen();
      if(open_path){
         wchar w[4096];
         int n = 0;
         for(const unsigned char *p=(const unsigned char*)open_path; *p && n<4094; p++)
            w[n++] = (*p=='/') ? wchar('\\') : wchar(*p);   //ASCII only for now
         w[n] = 0;
         app->OpenDocument(w);
         app->UpdateScreen();
      }
      app->FocusChange(true);
      return true;
   }

   void Close(){
      delete app;
      app = NULL;
   }

//----------------------------

   void RunTimers(){
      const dword now = GetTickTime();
                              //snapshot, as callbacks may delete timers
      C_timer_imp *due[MAX_TIMERS];
      int n = 0;
      for(int i=0; i<num_timers; i++){
         C_timer_imp *t = timers[i];
         if(t->on && !t->alarm && dword(now - t->last_tick) >= t->ms)
            due[n++] = t;
      }
      for(int i=0; i<n; i++){
         C_timer_imp *t = due[i];
         if(!IsRegistered(t) || !t->on)
            continue;
         const dword d = now - t->last_tick;
         t->last_tick = now;
         app->TimerTick(t, t->context, d);
      }
                              //alarms: checked once per second
      if(dword(now - last_alarm_check) >= 1000){
         last_alarm_check = now;
         S_date_time dt;
         dt.GetCurrent();
         C_timer_imp *al[MAX_TIMERS];
         n = 0;
         for(int i=0; i<num_timers; i++)
            if(timers[i]->on && timers[i]->alarm && dt.sort_value >= timers[i]->ms)
               al[n++] = timers[i];
         for(int i=0; i<n; i++){
            if(!IsRegistered(al[i]) || !al[i]->on)
               continue;
            al[i]->Pause();
            app->AlarmNotify(al[i], al[i]->context);
         }
      }
   }

//----------------------------
// Milliseconds until the next timer is due (capped).

   dword NextWait(dword cap) const{
      const dword now = GetTickTime();
      dword w = cap;
      for(int i=0; i<num_timers; i++){
         const C_timer_imp *t = timers[i];
         if(!t->on || t->alarm)
            continue;
         dword el = now - t->last_tick;
         dword left = el>=t->ms ? 0 : t->ms - el;
         if(left<w) w = left;
      }
      return w;
   }

//----------------------------

   void MainLoop(){
      IGraph_imp *ig = static_cast<IGraph_imp*>(app->GetIGraph());
      while(!g_quit){
         ig->PumpEvents();
         if(g_quit)
            break;
         RunTimers();
         LinuxTextEditTick();
                              //SDL 1.2 has no blocking wait with time-out, so poll with a short sleep
         { dword w = NextWait(10); SDL_Delay(w ? w : 1); }
      }
   }
};

//----------------------------

void C_application_base::Exit(){ app_obs->Exit(); }
C_application_base::C_timer *C_application_base::CreateTimer(dword ms, void *context){ return app_obs->CreateTimer(ms, context); }
C_application_base::C_timer *C_application_base::CreateAlarm(dword time, void *context){ return app_obs->CreateAlarm(time, context); }
void C_application_base::MakeTouchFeedback(E_TOUCH_FEEDBACK_MODE mode){ app_obs->MakeTouchFeedback(mode); }

//----------------------------

void C_application_base::InitInputCaps(){
   has_kb = has_full_kb = true;
   //Pointing-device UI (touch buttons in the bottom bar, bigger hit areas) is off by default;
   //it's meant for touchscreens. XPLORE_MOUSE=1 turns it on (e.g. when testing with a touch screen).
   has_mouse = getenv("XPLORE_MOUSE")!=NULL;
}

void C_application_base::MinMaxApplication(bool min){
   if(min)
      SDL_WM_IconifyWindow();
}

//----------------------------

int main(int argc, char **argv){
   C_app_observer obs;
   if(!obs.InitApp(argc>1 ? argv[1] : NULL))
      return 1;
   obs.MainLoop();
   obs.Close();
   return 0;
}

//----------------------------
