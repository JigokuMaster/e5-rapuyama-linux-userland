//----------------------------
// X-plore Linux backend - step 1
// Placeholders for features that are not part of step 1. Each block says which
// later step replaces it. Nothing here should crash: all of it fails "politely".
//----------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <AppBase.h>
#include <Util.h>
#include <Cstr.h>
#include <C_vector.h>
#include <C_file.h>
#include <TimeDate.h>
#include <Socket.h>
#include <UI/UserInterface.h>
#include <Main.h>
#include <Main_Explorer.h>
#include <SimpleSoundPlayer.h>

//----------------------------
// System font: not used on this backend, the built-in bitmap fonts are used instead.
// (STEP 5: optional FreeType renderer for non-Latin languages.)

C_application_base::S_system_font::S_system_font():
   igraph(NULL),
   font_width(NULL),
   use(false),
   use_antialias(false),
   last_used_font(NULL),
   last_text_color(0)
{
   memset(font_handle, 0, sizeof(font_handle));
   memset(font_baseline, 0, sizeof(font_baseline));
}

void C_application_base::S_system_font::Close(){}
dword C_application_base::S_system_font::GetCharWidth(wchar, bool, bool, bool) const{ return 0; }
void C_application_base::S_system_font::SetClipRect(const S_rect&){}

C_application_base::E_LCD_SUBPIXEL_MODE C_application_base::DetermineSubpixelMode() const{
   return LCD_SUBPIXEL_UNKNOWN;
}

void C_application_base::InitSystemFont(int size_delta, bool, int){
                              //always fall back to the internal fonts
   system_font.use = false;
   InitInternalFonts(CreateDtaFile(), size_delta);
}

void C_application_base::RenderSystemChar(int, int, wchar, dword, dword, dword){}

//----------------------------
// Text editor: implemented in TextEditLinux.cpp (step 2).

//----------------------------
// Network. STEP 4: BSD sockets (FTP/HTTP/etc. servers and clients).

C_internet_connection *CreateConnection(C_socket_notify*, const wchar*, int){ return NULL; }
C_socket *CreateSocket(C_internet_connection*, void*, bool, bool, const wchar*){ return NULL; }

//----------------------------
// Sound. STEP 6: ALSA/OSS or SDL_mixer based player.

C_simple_sound_player *C_simple_sound_player::Create(const wchar*, int){ return NULL; }

//----------------------------
// Desktop integration (wallpaper) - not applicable on this device. (Messaging: Messaging.cpp)

bool C_wallpaper_utils::CanSetWallpaper(){ return false; }
bool C_wallpaper_utils::SetWallpaper(const wchar*){ return false; }


//----------------------------
// Task / process manager screens.
// STEP 3: EnumProcesses via /proc, EnumTasks/StartTask/TerminateTask via the escd task manager.

void C_explorer_client::EnumProcesses(C_vector<C_mode_item_list::S_item>&){}
void C_explorer_client::EnumTasks(C_vector<C_mode_item_list::S_item>&, bool){}
bool C_explorer_client::C_mode_item_list::S_item::TerminateProcess(){ return false; }
bool C_explorer_client::C_mode_item_list::S_item::TerminateTask(){ return false; }
bool C_explorer_client::C_mode_item_list::S_item::StartTask(){ return false; }

//----------------------------
// Device info screen: RAM and battery from /proc and /sys.

static bool ReadLine(const char *path, char *buf, int cap){
   FILE *f = fopen(path, "r");
   if(!f) return false;
   bool ok = fgets(buf, cap, f)!=NULL;
   fclose(f);
   return ok;
}

void C_explorer_client::S_device_info::Read(){
   total_ram = free_ram = 0;
   FILE *f = fopen("/proc/meminfo", "r");
   if(f){
      char line[256];
      unsigned long long total = 0, avail = 0, free_kb = 0;
      while(fgets(line, sizeof(line), f)){
         sscanf(line, "MemTotal: %llu kB", &total);
         sscanf(line, "MemAvailable: %llu kB", &avail);
         sscanf(line, "MemFree: %llu kB", &free_kb);
      }
      fclose(f);
      if(!avail) avail = free_kb;
      total_ram = dword(total*1024 > 0xffffffffULL ? 0xffffffffULL : total*1024);
      free_ram = dword(avail*1024 > 0xffffffffULL ? 0xffffffffULL : avail*1024);
   }
   battery_percent = -1;
   char buf[64];
   static const char *const bats[] = {
      "/sys/class/power_supply/battery/capacity",
      "/sys/class/power_supply/BAT0/capacity",
      "/sys/class/power_supply/bq27x00-battery/capacity",
   };
   for(unsigned i=0; i<sizeof(bats)/sizeof(bats[0]); i++){
      if(ReadLine(bats[i], buf, sizeof(buf))){
         battery_percent = atoi(buf);
         break;
      }
   }
}

//----------------------------
