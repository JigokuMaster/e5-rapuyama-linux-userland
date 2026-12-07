//----------------------------
// X-plore Linux backend - step 1
// POSIX platform layer: files, directories, threads, time, log, misc system calls.
//
// Path convention: the application uses '\' as path separator and "\" as the root
// (e.g. "\home\user\file.txt").  A path without leading '\' is relative to the
// directory of the executable (override: environment variable XPLORE_HOME).
//----------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/statvfs.h>
#include <sys/resource.h>

#include <Util.h>
#include <Cstr.h>
#include <C_file.h>
#include <Directory.h>
#include <TimeDate.h>
#include <Thread.h>
#include <LogMan.h>
#include <Lang.h>

//----------------------------
// UTF-8 <-> UTF-16 (wchar is 16 bits in this code base)

static int ToUtf8(const wchar *w, char *out, int cap){
   int n = 0;
   while(*w){
      dword c = *w++;
      if(c>=0xd800 && c<0xdc00 && *w>=0xdc00 && *w<0xe000){
         c = 0x10000 + ((c-0xd800)<<10) + (*w++ - 0xdc00);
      }
      if(n+5 >= cap)
         break;
      if(c<0x80) out[n++] = char(c);
      else if(c<0x800){ out[n++] = char(0xc0|(c>>6)); out[n++] = char(0x80|(c&0x3f)); }
      else if(c<0x10000){ out[n++] = char(0xe0|(c>>12)); out[n++] = char(0x80|((c>>6)&0x3f)); out[n++] = char(0x80|(c&0x3f)); }
      else{ out[n++] = char(0xf0|(c>>18)); out[n++] = char(0x80|((c>>12)&0x3f)); out[n++] = char(0x80|((c>>6)&0x3f)); out[n++] = char(0x80|(c&0x3f)); }
   }
   out[n] = 0;
   return n;
}

//----------------------------

static int FromUtf8(const char *s, wchar *out, int cap){
   int n = 0;
   const unsigned char *p = (const unsigned char*)s;
   while(*p && n+2 < cap){
      dword c = *p++;
      int extra = 0;
      if(c>=0xf0){ c &= 7; extra = 3; }
      else if(c>=0xe0){ c &= 15; extra = 2; }
      else if(c>=0xc0){ c &= 31; extra = 1; }
      else if(c>=0x80){ c = 0xfffd; }
      while(extra-- && (*p&0xc0)==0x80)
         c = (c<<6) | (*p++ & 0x3f);
      if(c>=0x10000){
         c -= 0x10000;
         out[n++] = wchar(0xd800 + (c>>10));
         out[n++] = wchar(0xdc00 + (c&0x3ff));
      }else
         out[n++] = wchar(c);
   }
   out[n] = 0;
   return n;
}

//----------------------------

const char *LinuxBaseDir(){
   static char dir[4096];
   if(!dir[0]){
      const char *env = getenv("XPLORE_HOME");
      if(env && *env){
         strncpy(dir, env, sizeof(dir)-1);
      }else{
         ssize_t n = readlink("/proc/self/exe", dir, sizeof(dir)-1);
         if(n>0){
            dir[n] = 0;
            char *sl = strrchr(dir, '/');       //strip executable name
            if(sl) *sl = 0;
         }else if(!getcwd(dir, sizeof(dir)-1))
            strcpy(dir, ".");
      }
      int l = (int)strlen(dir);
      while(l>1 && dir[l-1]=='/')
         dir[--l] = 0;
      if(!dir[0])
         strcpy(dir, "/");
   }
   return dir;
}

//----------------------------
// Application path -> native path. Returns false for unsupported names (e.g. registry style ':...').

static bool NativePath(const wchar *fn, char *out, int cap){
   if(!fn || *fn==':')
      return false;
   if(!*fn){                        //"" is the root of the file system (no drives on Linux)
      strcpy(out, "/");
      return true;
   }
   char tmp[4096];
   ToUtf8(fn, tmp, sizeof(tmp));
   for(char *p=tmp; *p; p++)
      if(*p=='\\') *p = '/';
   if(tmp[0]=='/'){
      strncpy(out, tmp, cap-1);
      out[cap-1] = 0;
   }else{
      const char *base = LinuxBaseDir();
      if(strlen(base)+strlen(tmp)+2 >= (size_t)cap)
         return false;
      strcpy(out, base);
      if(strcmp(base, "/"))
         strcat(out, "/");
      strcat(out, tmp);
   }
   return true;
}

//----------------------------

static void FillDateTime(S_date_time &td, time_t t){
   struct tm tmv;
   localtime_r(&t, &tmv);
   td.year = word(tmv.tm_year+1900);
   td.month = word(tmv.tm_mon);          //0-based
   td.day = word(tmv.tm_mday-1);         //0-based
   td.hour = word(tmv.tm_hour);
   td.minute = word(tmv.tm_min);
   td.second = word(tmv.tm_sec);
   td.MakeSortValue();
}

//----------------------------

void S_date_time::GetCurrent(){
   time_t t = time(NULL);
   struct tm tmv;
   localtime_r(&t, &tmv);
   year = word(tmv.tm_year+1900);
   month = word(tmv.tm_mon);          //0-based
   day = word(tmv.tm_mday-1);         //0-based
   hour = word(tmv.tm_hour);
   minute = word(tmv.tm_min);
   second = word(tmv.tm_sec);
   sort_value = GetSeconds();
}

//----------------------------

int S_date_time::GetTimeZoneMinuteShift(){
   time_t t = time(NULL);
   struct tm tmv;
   localtime_r(&t, &tmv);
   return int(tmv.tm_gmtoff/60);
}

//----------------------------

dword GetTickTime(){
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return dword(ts.tv_sec*1000 + ts.tv_nsec/1000000);
}

//----------------------------

void Fatal(const char *msg, dword code){
   fprintf(stderr, "Fatal error: %s (%u)\n", msg, code);
   exit(1);
}

void Fatal(const wchar *msg, dword code){
   char tmp[512];
   ToUtf8(msg, tmp, sizeof(tmp));
   Fatal(tmp, code);
}

//----------------------------

E_LANGUAGE GetSystemLanguage(){
   const char *l = getenv("LC_ALL");
   if(!l || !*l) l = getenv("LANG");
   if(!l || strlen(l)<2)
      return LANG_ENGLISH;
   struct S_l{ const char *code; E_LANGUAGE lang; };
   static const S_l map[] = {
      {"cs", LANG_CZECH}, {"sk", LANG_SLOVAK}, {"pl", LANG_POLISH}, {"ru", LANG_RUSSIAN},
      {"bg", LANG_BULGARIAN}, {"de", LANG_GERMAN}, {"it", LANG_ITALIAN}, {"hu", LANG_HUNGARIAN},
      {"tr", LANG_TURKISH}, {"sv", LANG_SWEDISH}, {"fi", LANG_FINNISH}, {"fr", LANG_FRENCH},
      {"pt", LANG_PORTUGUESE}, {"es", LANG_SPANISH}, {"nl", LANG_DUTCH}, {"da", LANG_DANISH},
      {"id", LANG_INDONESIAN}, {"nb", LANG_NORWEGIAN}, {"no", LANG_NORWEGIAN}, {"he", LANG_HEBREW},
      {"ja", LANG_JAPANESE}, {"zh", LANG_CHINESE}, {"el", LANG_GREEK}, {"sr", LANG_SERBIAN},
      {"is", LANG_ICELANDIC}, {"sl", LANG_SLOVENIAN}, {"sq", LANG_ALBANIAN}, {"ar", LANG_ARABIC},
      {"be", LANG_BELARUSSIAN}, {"hr", LANG_CROATIAN}, {"et", LANG_ESTONIAN}, {"ko", LANG_KOREAN},
      {"lv", LANG_LATVIAN}, {"lt", LANG_LITHUANIAN}, {"mk", LANG_MACEDONIAN}, {"mn", LANG_MONGOLIAN},
      {"ro", LANG_ROMANIAN}, {"uk", LANG_UKRAINIAN}, {"vi", LANG_VIETNAMESE},
   };
   for(unsigned i=0; i<sizeof(map)/sizeof(map[0]); i++)
      if(l[0]==map[i].code[0] && l[1]==map[i].code[1])
         return map[i].lang;
   return LANG_ENGLISH;
}

//----------------------------
// xsystem

namespace xsystem{

dword GetDeviceId(){ return 0; }
void SetAsSystemApp(bool){}
void RebootDevice(){}
bool CanRebootDevice(){ return false; }

void Sleep(dword ms){
   struct timespec ts;
   ts.tv_sec = ms/1000;
   ts.tv_nsec = long(ms%1000) * 1000000;
   nanosleep(&ts, NULL);
}

bool OpenFileBySystem(C_application_base&, const wchar*, dword){ return false; }   //step N: xdg-open / own launcher
void OpenWebBrowser(C_application_base&, const char*){}

}//xsystem

//----------------------------
// C_file

namespace{

class C_file_imp: public C_file::C_file_base{
public:
   FILE *f;
   C_file::E_FILE_MODE mode;
   dword size;                         //file size when opened for reading
   char *membuf;                       //content of a file that reports size 0 (procfs, sysfs), read at open

   C_file_imp(FILE *_f, C_file::E_FILE_MODE m, dword sz, char *mb = NULL): f(_f), mode(m), size(sz), membuf(mb){}
   ~C_file_imp(){ if(f) fclose(f); free(membuf); }

   virtual C_file::E_FILE_MODE GetMode() const{ return mode; }
   virtual bool Read(void *mem, dword len){
      return mode==C_file::FILE_READ && fread(mem, 1, len, f)==len;
   }
   virtual bool ReadByte(byte &b){
      int c = fgetc(f);
      if(c==EOF) return false;
      b = byte(c);
      return true;
   }
   virtual C_file::E_WRITE_STATUS Write(const void *mem, dword len){
      if(mode!=C_file::FILE_WRITE) return C_file::WRITE_FAIL;
      if(fwrite(mem, 1, len, f)==len) return C_file::WRITE_OK;
      return errno==ENOSPC ? C_file::WRITE_DISK_FULL : C_file::WRITE_FAIL;
   }
   virtual C_file::E_WRITE_STATUS WriteFlush(){
      if(mode!=C_file::FILE_WRITE) return C_file::WRITE_FAIL;
      if(fflush(f)==0) return C_file::WRITE_OK;
      return errno==ENOSPC ? C_file::WRITE_DISK_FULL : C_file::WRITE_FAIL;
   }
   virtual bool IsEof() const{ return GetCurrPos() >= GetFileSize(); }
   virtual dword GetFileSize() const{
      if(mode==C_file::FILE_READ)
         return size;
      fflush(f);
      struct stat st;
      if(fstat(fileno(f), &st)) return 0;
      return st.st_size>0xffffffffLL ? 0xffffffffu : dword(st.st_size);
   }
   virtual dword GetCurrPos() const{
      off_t p = ftello(f);
      return p<0 ? 0 : dword(p);
   }
   virtual bool SetPos(dword pos){ return fseeko(f, pos, SEEK_SET)==0; }
};

}//anon

//----------------------------

bool C_file::Open(const wchar *fname, dword file_mode){

   Close();
   char path[4096];
   if(!NativePath(fname, path, sizeof(path)))
      return false;
   const dword base_mode = file_mode & 0xff;
   switch(base_mode){
   case FILE_READ:
      {
         struct stat st;
         if(stat(path, &st) || !S_ISREG(st.st_mode))
            return false;
         if(st.st_size==0){
                              //procfs/sysfs files say "0 bytes" but have content: read it now and serve it from memory
            int fd = open(path, O_RDONLY | O_NONBLOCK);
            if(fd>=0){
               const size_t MAXLEN = 8*1024*1024;
               size_t cap = 8192, len = 0;
               char *buf = (char*)malloc(cap);
               while(buf){
                  if(len==cap){
                     if(cap>=MAXLEN) break;
                     char *nb = (char*)realloc(buf, cap*2);
                     if(!nb) break;
                     buf = nb;
                     cap *= 2;
                  }
                  ssize_t n = read(fd, buf+len, cap-len);
                  if(n<=0) break;     //EOF, error, or would block
                  len += (size_t)n;
               }
               close(fd);
               if(buf && len){
                  FILE *mf = fmemopen(buf, len, "rb");
                  if(mf){
                     imp = new C_file_imp(mf, FILE_READ, dword(len), buf);
                     return true;
                  }
               }
               free(buf);
            }
         }
         FILE *f = fopen(path, "rb");
         if(!f) return false;
         imp = new C_file_imp(f, FILE_READ, st.st_size>0xffffffffLL ? 0xffffffffu : dword(st.st_size));
      }
      break;
   case FILE_WRITE:
      {
         if(file_mode&FILE_WRITE_CREATE_PATH)
            MakeSurePathExists(fname);
         if(file_mode&FILE_WRITE_READONLY){
            struct stat st;
            if(!stat(path, &st) && !(st.st_mode&S_IWUSR))
               chmod(path, st.st_mode | S_IWUSR);
         }
         FILE *f = NULL;
         if(file_mode&FILE_WRITE_NOREPLACE){
            f = fopen(path, "r+b");
            if(!f) f = fopen(path, "w+b");
         }else
            f = fopen(path, "wb");
         if(!f) return false;
         if(file_mode&FILE_WRITE_NOREPLACE)
            fseeko(f, 0, SEEK_END);
         imp = new C_file_imp(f, FILE_WRITE, 0);
      }
      break;
   default:
      return false;
   }
   return true;
}

//----------------------------

bool C_file::DeleteFile(const wchar *fn){
   char p[4096];
   return NativePath(fn, p, sizeof(p)) && !unlink(p);
}

bool C_file::RenameFile(const wchar *o, const wchar *n){
   char a[4096], b[4096];
   return NativePath(o, a, sizeof(a)) && NativePath(n, b, sizeof(b)) && !rename(a, b);
}

//----------------------------

bool C_file::MakeSurePathExists(const wchar *path){
   char p[4096];
   if(!NativePath(path, p, sizeof(p)))
      return false;
   for(char *c=p+1; *c; c++){
      if(*c=='/'){
         *c = 0;
         mkdir(p, 0777);              //existing dirs fail harmlessly
         *c = '/';
      }
   }
   return true;
}

//----------------------------
// Lexically normalized absolute path, in application format ('\' separators).

void C_file::GetFullPath(const wchar *filename, Cstr_w &full_path){
   char p[4096];
   if(!NativePath(filename, p, sizeof(p))){
      full_path = filename;
      return;
   }
   char out[4096];
   int n = 0;
   const char *s = p;
   while(*s){
      while(*s=='/') ++s;
      if(!*s) break;
      const char *e = s;
      while(*e && *e!='/') ++e;
      int len = int(e-s);
      if(len==1 && s[0]=='.'){
      }else if(len==2 && s[0]=='.' && s[1]=='.'){
         while(n>0 && out[n-1]!='/') --n;
         if(n>0) --n;
      }else if(n+len+2 < (int)sizeof(out)){
         out[n++] = '/';
         memcpy(out+n, s, len);
         n += len;
      }
      s = e;
   }
   if(!n) out[n++] = '/';
   out[n] = 0;
   for(int i=0; i<n; i++)
      if(out[i]=='/') out[i] = '\\';
   wchar w[4096];
   FromUtf8(out, w, 4096);
   full_path = w;
}

//----------------------------

bool C_file::GetFileWriteTime(const wchar *fn, S_date_time &td){
   char p[4096];
   struct stat st;
   if(!NativePath(fn, p, sizeof(p)) || stat(p, &st))
      return false;
   FillDateTime(td, st.st_mtime);
   return true;
}

bool C_file::SetFileWriteTime(const wchar *fn, const S_date_time &td){
   char p[4096];
   if(!NativePath(fn, p, sizeof(p)))
      return false;
   struct tm tmv;
   memset(&tmv, 0, sizeof(tmv));
   tmv.tm_year = td.year-1900;
   tmv.tm_mon = td.month;
   tmv.tm_mday = td.day+1;
   tmv.tm_hour = td.hour;
   tmv.tm_min = td.minute;
   tmv.tm_sec = td.second;
   tmv.tm_isdst = -1;
   time_t t = mktime(&tmv);
   struct timeval tv[2];
   tv[0].tv_sec = tv[1].tv_sec = t;
   tv[0].tv_usec = tv[1].tv_usec = 0;
   return !utimes(p, tv);
}

//----------------------------

static dword StatToAtts(const char *name_for_hidden, const struct stat &st, const char *native_path){
   dword a = 0;
   if(S_ISDIR(st.st_mode)) a |= C_file::ATT_DIRECTORY;
   if(name_for_hidden[0]=='.') a |= C_file::ATT_HIDDEN;
   a |= dword(st.st_mode & 0777) << 8;                   //ATT_P_* bits map 1:1
   if(!access(native_path, R_OK)) a |= C_file::ATT_ACCESS_READ;
   if(!access(native_path, W_OK)) a |= C_file::ATT_ACCESS_WRITE;
   else a |= C_file::ATT_READ_ONLY;
   return a;
}

bool C_file::GetAttributes(const wchar *fn, dword &atts){
   char p[4096];
   struct stat st;
   if(!NativePath(fn, p, sizeof(p)) || stat(p, &st))
      return false;
   const char *nm = strrchr(p, '/');
   atts = StatToAtts(nm ? nm+1 : p, st, p);
   return true;
}

bool C_file::SetAttributes(const wchar *fn, dword mask, dword value){
   char p[4096];
   struct stat st;
   if(!NativePath(fn, p, sizeof(p)) || stat(p, &st))
      return false;
   mode_t m = st.st_mode & 07777;
   const dword perm_mask = (mask>>8) & 0777, perm_val = (value>>8) & 0777;
   m = mode_t((m & ~perm_mask) | (perm_val & perm_mask));
   if(mask&ATT_READ_ONLY){
      if(value&ATT_READ_ONLY) m &= ~(S_IWUSR|S_IWGRP|S_IWOTH);
      else m |= S_IWUSR;
   }
   return !chmod(p, m);
}

//----------------------------
// C_dir

namespace{
struct S_scan{
   DIR *d;
   char path[4096];
   wchar name[1100];
};
}

bool C_dir::ScanBegin(const wchar *dir){
   ScanEnd();
   S_scan *sd = new S_scan;
   if(!NativePath(dir, sd->path, sizeof(sd->path)) || !(sd->d = opendir(sd->path))){
      delete sd;
      return false;
   }
   int l = strlen(sd->path);
   if(l && sd->path[l-1]!='/')
      strcat(sd->path, "/");
   find_data = sd;
   return true;
}

void C_dir::ScanEnd(){
   S_scan *sd = (S_scan*)find_data;
   if(sd){
      if(sd->d) closedir(sd->d);
      delete sd;
      find_data = NULL;
   }
}

const wchar *C_dir::ScanGet(dword *atts, dword *size, S_date_time *dt){
   S_scan *sd = (S_scan*)find_data;
   if(!sd)
      return NULL;
   struct dirent *de;
   while((de = readdir(sd->d))){
      const char *n = de->d_name;
      if(n[0]=='.' && (!n[1] || (n[1]=='.' && !n[2])))
         continue;
      char full[8192];
      snprintf(full, sizeof(full), "%s%s", sd->path, n);
      struct stat st;
      if(stat(full, &st) && lstat(full, &st))
         continue;
      if(atts) *atts = StatToAtts(n, st, full);
      if(size) *size = S_ISDIR(st.st_mode) ? 0 : (st.st_size>0xffffffffLL ? 0xffffffffu : dword(st.st_size));
      if(dt) FillDateTime(*dt, st.st_mtime);
      FromUtf8(n, sd->name, sizeof(sd->name)/sizeof(wchar));
      return sd->name;
   }
   return NULL;
}

bool C_dir::ScanMemoryCards(){ return false; }   //step N: list mounts from /proc/mounts

//----------------------------

bool C_dir::MakeDirectory(const wchar *path, bool success_if_exists){
   char p[4096];
   if(!NativePath(path, p, sizeof(p)))
      return false;
   if(!mkdir(p, 0777))
      return true;
   if(errno==EEXIST && success_if_exists){
      struct stat st;
      return !stat(p, &st) && S_ISDIR(st.st_mode);
   }
   return false;
}

static bool RemoveRec(const char *path){
   DIR *d = opendir(path);
   if(d){
      struct dirent *de;
      while((de = readdir(d))){
         if(!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
         char sub[8192];
         snprintf(sub, sizeof(sub), "%s/%s", path, de->d_name);
         struct stat st;
         if(!lstat(sub, &st) && S_ISDIR(st.st_mode)){
            if(!RemoveRec(sub)){ closedir(d); return false; }
         }else if(unlink(sub)){
            closedir(d);
            return false;
         }
      }
      closedir(d);
   }
   return !rmdir(path);
}

bool C_dir::RemoveDirectory(const wchar *path, bool recursively){
   char p[4096];
   if(!NativePath(path, p, sizeof(p)))
      return false;
   return recursively ? RemoveRec(p) : !rmdir(p);
}

bool C_dir::GetDriveSpace(const wchar *folder, S_size *total, S_size *free){
   char p[4096];
   struct statvfs sv;
   if(!NativePath(folder, p, sizeof(p)) || statvfs(p, &sv))
      return false;
   unsigned long long t = (unsigned long long)sv.f_blocks * sv.f_frsize;
   unsigned long long f = (unsigned long long)sv.f_bavail * sv.f_frsize;
   if(total){ total->lo = dword(t); total->hi = dword(t>>32); }
   if(free){ free->lo = dword(f); free->hi = dword(f>>32); }
   return true;
}

//----------------------------
// C_thread (pthreads; suspend is polled, like on the Android backend)

namespace{
class C_thread_access: public C_thread{
public:
   inline void RunThread(){ C_thread::RunThread(); }
};
struct S_thread_imp{
   pthread_t handle;
   C_thread *thrd;
   int nice;
};
}

static void *StartPThread(void *arg){
   S_thread_imp *ti = (S_thread_imp*)arg;
   if(ti->nice)
      setpriority(PRIO_PROCESS, 0, ti->nice);   //on Linux this is per-thread
   ((C_thread_access*)ti->thrd)->RunThread();
   return NULL;
}

void C_thread::CreateThread(E_PRIORITY priority){
   quit_request = false;
   KillThread();
   status = STATUS_STARTING;
   S_thread_imp *ti = new S_thread_imp;
   ti->thrd = this;
   switch(priority){
   case PRIORITY_VERY_LOW: ti->nice = 19; break;
   case PRIORITY_LOW: ti->nice = 10; break;
   case PRIORITY_HIGH: ti->nice = -5; break;      //will silently fail without privileges
   case PRIORITY_VERY_HIGH: ti->nice = -10; break;
   default: ti->nice = 0;
   }
   imp = ti;
   if(pthread_create(&ti->handle, NULL, &StartPThread, ti)){
      delete ti;
      imp = NULL;
      status = STATUS_UNINITIALIZED;
   }
}

void C_thread::KillThread(){
   if(imp){
      S_thread_imp *ti = (S_thread_imp*)imp;
      pthread_detach(ti->handle);
      imp = NULL;                    //note: ti is intentionally not freed, the running thread may still read it
   }
   status = STATUS_UNINITIALIZED;
}

void C_thread::SuspendThreadSelf(){
   while(suspend_request)
      xsystem::Sleep(20);
}

void C_thread::ResumeThread(){
   suspend_request = false;
}

//----------------------------
// C_logman: plain file log

bool C_logman::Open(const wchar *fname, bool replace){
   Close();
   char p[4096];
   if(!NativePath(fname, p, sizeof(p)))
      return false;
   imp = fopen(p, replace ? "wb" : "ab");
   return imp!=NULL;
}

C_logman::C_logman(): imp(NULL){}

void C_logman::Close(){
   if(imp){
      fclose((FILE*)imp);
      imp = NULL;
   }
}

void C_logman::AddBinary(const void *buf, dword len){
   if(imp){
      fwrite(buf, 1, len, (FILE*)imp);
      fflush((FILE*)imp);
   }
}

//----------------------------
