//----------------------------
// X-plore Linux backend - "Messaging" section.
//
// On Symbian this section lists the attachments of received messages (e.g. files received over
// Bluetooth). Here the "messages" are the files found in the receive folders; opening one is the
// same as opening any file, deleting one deletes the file.
//
// Receive folders: environment XPLORE_INBOX = dir[:dir...]  (default: ~/Bluetooth:~/Downloads:~/received)
// Folders that don't exist are skipped. Newest file first.
//----------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <AppBase.h>
#include <Util.h>
#include <Cstr.h>
#include <C_vector.h>
#include <C_file.h>
#include <Directory.h>
#include <TimeDate.h>
#include <Socket.h>
#include <UI/UserInterface.h>
#include <Main.h>
#include <Main_Explorer.h>

//----------------------------

C_messaging_session *C_messaging_session::Create(){
   return new(true) C_messaging_session;
}

//----------------------------
                              //native path 'dir' -> application format (leading '\', '\' separators, trailing '\')
static Cstr_w AppDirPath(const char *dir){
   Cstr_w w;
   w.FromUtf8(dir);
   for(dword i=0; i<w.Length(); i++){
      if(w[i]=='/')
         w.At(i) = '\\';
   }
   if(!w.Length() || w[w.Length()-1]!='\\')
      w<<'\\';
   return w;
}

//----------------------------

static void ScanInboxDir(const Cstr_w &dir, C_vector<C_mailbox_arch_sim::S_item> &items){

   C_dir d;
   if(!d.ScanBegin(dir))
      return;
   while(true){
      dword atts = 0, size = 0;
      const wchar *name = d.ScanGet(&atts, &size);
      if(!name)
         break;
      if(atts&(C_file::ATT_DIRECTORY | C_file::ATT_HIDDEN))
         continue;
      C_mailbox_arch_sim::S_item itm;
      itm.filename = name;
      itm.full_filename = dir;
      itm.full_filename<<name;
      itm.id = items.size();
      itm.size = size;
      itm.modify_date.Clear();
      C_file::GetFileWriteTime(itm.full_filename, itm.modify_date);
      items.push_back(itm);
   }
}

//----------------------------

void C_mailbox_arch_sim::EnumMessages(C_messaging_session *){

   items.clear();

   const char *env = getenv("XPLORE_INBOX");
   Cstr_c list;
   if(env && *env){
      list = env;
   }else{
      const char *home = getenv("HOME");
      if(!home || !*home)
         home = "";
      Cstr_c s;
      s<<home <<"/Bluetooth:" <<home <<"/Downloads:" <<home <<"/received";
      list = s;
   }
   const char *cp = list;
   while(*cp){
      const char *e = cp;
      while(*e && *e!=':')
         ++e;
      if(e>cp){
         Cstr_c one;
         one.Allocate(cp, e-cp);
         ScanInboxDir(AppDirPath(one), items);
      }
      cp = *e ? e+1 : e;
   }
                              //newest first (simple insertion sort, lists are short)
   for(int i=1; i<items.size(); i++){
      S_item t = items[i];
      int j = i;
      while(j>0 && items[j-1].modify_date.Compare(t.modify_date)<0){
         items[j] = items[j-1];
         --j;
      }
      items[j] = t;
   }
}

//----------------------------

bool C_mailbox_arch_sim::S_item::DeleteMessage(C_messaging_session*){
   return C_file::DeleteFile(full_filename);
}

//----------------------------

bool C_mailbox_arch_sim::S_item::SetMessageAsRead(C_messaging_session*){
   return true;
}

//----------------------------

C_file *C_mailbox_arch_sim::S_item::CreateFile(const C_messaging_session*) const{

   C_file *fl = new(true) C_file;
   if(!fl->Open(full_filename)){
      delete fl;
      return NULL;
   }
   return fl;
}

//----------------------------
