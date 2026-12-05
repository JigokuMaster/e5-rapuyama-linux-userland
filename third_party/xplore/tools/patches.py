"""Small asserted source patches applied to the staged copy.

Every patch must match exactly once, otherwise staging aborts, so a drifting
source tree is noticed immediately instead of producing a silently wrong build.
"""
import os

def sub(path, old, new, expect=1):
    with open(path, "rb") as f: raw = f.read().decode("latin-1")
    crlf = "\r\n" in raw
    t = raw.replace("\r\n", "\n")
    if t.count(old) != expect:
        raise SystemExit("patch failed (%d matches, expected %d): %r in %s" % (t.count(old), expect, old[:70], path))
    t = t.replace(old, new)
    if crlf: t = t.replace("\n", "\r\n")
    with open(path, "wb") as f: f.write(t.encode("latin-1"))

def apply(root):
    P = lambda *a: os.path.join(root, *a)

    # --- Rules.h: LP64 + 16-bit wchar + real size_t ---------------------------------
    r = P("Include", "Rules.h")
    sub(r, "typedef unsigned long dword;\ntypedef unsigned long ulong;",
        "#if defined __LP64__ || defined LINUX\ntypedef unsigned int dword;   /* 32-bit on every Linux target (ILP32 and LP64) */\n#else\ntypedef unsigned long dword;\n#endif\n#ifdef LINUX\n#include <sys/types.h>   /* ulong */\n#else\ntypedef unsigned long ulong;\n#endif")
    sub(r, "defined __GCC32__ ||", "defined __GCC32__ || defined LINUX ||")
    sub(r, "#if !(defined _SIZE_T_DEFINED_ || defined _SIZE_T_DEFINED)",
        "#ifdef LINUX\n#include <stddef.h>\n#include <stdint.h>\n#elif !(defined _SIZE_T_DEFINED_ || defined _SIZE_T_DEFINED)")

    # --- Util.h: use the C++ runtime's global new/delete -----------------------------
    u = P("Include", "Util.h")
    sub(u, "void *operator new(size_t sz);\nvoid operator delete(void*)\n#ifdef __MWERKS__\n   throw()\n#endif\n;\n\n"
           "                              //placement new/delete\ninline void *operator new(size_t sz, void *p){ return p; }\ninline void operator delete(void*, void*){ }\n",
        "#ifdef LINUX\n#include <new>\n#else\nvoid *operator new(size_t sz);\nvoid operator delete(void*)\n#ifdef __MWERKS__\n   throw()\n#endif\n;\n\n"
        "                              //placement new/delete\ninline void *operator new(size_t sz, void *p){ return p; }\ninline void operator delete(void*, void*){ }\n#endif\n")
    sub(u, "void *operator new[](size_t sz);\nvoid operator delete[](void *vp)\n#ifdef __MWERKS__\n   throw()\n#endif\n;\n",
        "#ifndef LINUX\nvoid *operator new[](size_t sz);\nvoid operator delete[](void *vp)\n#ifdef __MWERKS__\n   throw()\n#endif\n;\n#endif\n")

    # --- Cstr: 'unsigned int' overload duplicates dword when dword is unsigned int -----
    sub(P("Include", "Cstr.h"), "   Cstr &operator <<(unsigned int d);",
        "#ifndef LINUX\n   Cstr &operator <<(unsigned int d);\n#endif")
    sub(P("LibSrc", "Common", "Cstr.cpp"), "template<>\nCSTR &CSTR::operator <<(unsigned int d){ operator <<(dword(d)); return *this; }",
        "#ifndef LINUX\ntemplate<>\nCSTR &CSTR::operator <<(unsigned int d){ operator <<(dword(d)); return *this; }\n#endif")

    # --- OffsetOf: pointer->int cast does not fit dword on LP64 ------------------------
    sub(u, "#define OffsetOf(s, m) (dword(&((s*)4)->m)-4)",
        "#ifdef LINUX\n#define OffsetOf(s, m) ((dword)__builtin_offsetof(s, m))\n#else\n#define OffsetOf(s, m) (dword(&((s*)4)->m)-4)\n#endif")

    # --- pointer tagging (low bits of pointers used as flags) must use pointer-sized ints
    sub(P("LibSrc","Common","Mode.cpp"), "(void*)(dword(this)|3)", "(void*)(size_t(this)|3)")
    ui = P("LibSrc","Common","UserInterface","UserInterface.cpp")
    sub(ui, "switch(dword(context)&3){", "switch(size_t(context)&3){")
    sub(ui, "*(C_list_mode_base*)(dword(context) & ~3);", "*(C_list_mode_base*)(size_t(context) & ~(size_t)3);")
    sub(ui, "(C_ui_control*)(dword(context) & ~3);", "(C_ui_control*)(size_t(context) & ~(size_t)3);")
    sub(ui, "(void*)(dword((C_list_mode_base*)this)|2)", "(void*)(size_t((C_list_mode_base*)this)|2)", 2)
    sub(P("LcgApps","src","Explorer","Explorer.cpp"), "dword indx = (dword)handle;", "dword indx = (dword)(size_t)handle;", 2)
    # dither parity checks only look at pointer low bits
    img = P("LibSrc","Common","Image.cpp")
    import re
    with open(img,"rb") as f: t=f.read().decode("latin-1")
    t, n = re.subn(r"dword\((\+\+dither_line(?:_2)?|dither_pattern)\)&3", r"size_t(\1)&3", t)
    assert n==8, n
    with open(img,"wb") as f: f.write(t.encode("latin-1"))
    # 'ul' literals assume dword == unsigned long
    for dp,_,fs in os.walk(root):
        for fn in fs:
            if fn.endswith((".cpp",".h")) and "ZLib" not in dp and "PNG" not in dp:
                fp=os.path.join(dp,fn)
                with open(fp,"rb") as f: t=f.read().decode("latin-1")
                t2=re.sub(r"\b(\d+|0[xX][0-9a-fA-F]+)[uU][lL]\b", r"\1u", t)
                if t2!=t:
                    with open(fp,"wb") as f: f.write(t2.encode("latin-1"))


    # --- Config tables: 'offset' doubles as a pointer for TYPE_NEXT_VALS -----------------
    sub(P("Include","UI","Config.h"), "   dword offset;              //offset in structure", "   size_t offset;             //offset in structure (or pointer to next table)")
    sub(P("LcgApps","src","Explorer","Explorer.cpp"), "dword(&save_config_values_base)", "size_t(&save_config_values_base)")
    # --- About dialog layout tables keep pointers in an int ------------------------------
    ab = P("LibSrc","Common","UserInterface","About.cpp")
    sub(ab, "   int parameter;", "   intptr_t parameter;", 4)
    sub(ab, "int(heigh_img+2)", "intptr_t(heigh_img+2)")
    sub(ab, "int(heigh_img)", "intptr_t(heigh_img)")
    sub(ab, "int(heigh_text_1)", "intptr_t(heigh_text_1)")
    # --- connection IAP is selected by name on desktop-like systems -----------------------
    sub(P("Include","Socket.h"), "#if defined _WINDOWS || defined _WIN32_WCE\n   const wchar *iap_name,", "#if defined _WINDOWS || defined _WIN32_WCE || defined LINUX\n   const wchar *iap_name,")
    # --- 'namespace system' collides with libc system() -----------------------------------
    import re
    for dp,_,fs in os.walk(root):
        for fn in fs:
            if fn.endswith((".cpp",".h")) and "ZLib" not in dp and "PNG" not in dp:
                fp=os.path.join(dp,fn)
                with open(fp,"rb") as f: t=f.read().decode("latin-1")
                t2=re.sub(r"\bnamespace system\b","namespace xsystem",t)
                t2=re.sub(r"(?<![\w:])system::","xsystem::",t2)
                t2=re.sub(r"::system::","::xsystem::",t2)
                if t2!=t:
                    with open(fp,"wb") as f: f.write(t2.encode("latin-1"))

    # --- embedded libjpeg passes a pointer to its source reader through an int ------------
    j = P("LibSrc","ImgLib","JPG","ImgLoadJPG.cpp")
    sub(j, "   int infile;     /* source stream */", "   intptr_t infile;     /* source stream */")
    sub(j, "static bool jpeg_stdio_src (jpeg_decompress_struct* cinfo, int infile){", "static bool jpeg_stdio_src (jpeg_decompress_struct* cinfo, intptr_t infile){")
    sub(j, "jpglib::jpeg_stdio_src(&cinfo, (int)&file_info)", "jpglib::jpeg_stdio_src(&cinfo, (intptr_t)&file_info)")

    # --- libc wcslen is 32-bit-wchar; use the manual loop with 16-bit wchar ------------------
    sub(P("LibSrc","Common","Memory.cpp"), "#if defined BADA || defined ANDROID\n   dword r = 0;", "#if defined BADA || defined ANDROID || defined LINUX\n   dword r = 0;")

    # --- Linux has one root: show it as a single collapsible "/" entry (type DRIVE, empty name, so child
    #     paths come out as "\home\user", like "C:\dir" on Symbian). This also makes Find, Make dir,
    #     marking and the info dialog work on top-level items.
    fb = P("LcgApps","src","FileBrowser.cpp")
    sub(fb, '#ifdef NO_FILE_SYSTEM_DRIVES\n   FileBrowser_GetDirectoryContents(NULL, L"", NULL, &entries,',
        '#if defined LINUX\n   {\n      C_mode_file_browser::S_entry root;\n      root.type = root.DRIVE;\n      root.name = L"";\n      root.level = 0;\n      entries.push_back(root);\n   }\n#elif defined NO_FILE_SYSTEM_DRIVES\n   FileBrowser_GetDirectoryContents(NULL, L"", NULL, &entries,')
    # label of the root entry
    sub(fb, "#ifdef NO_FILE_SYSTEM_DRIVES\n      if(*name=='\\\\')\n         ++name;\n#endif",
        "#ifdef NO_FILE_SYSTEM_DRIVES\n      if(*name=='\\\\')\n         ++name;\n#endif\n#ifdef LINUX\n      if(!e.level && !*name)\n         name = L\"/\";\n#endif")
    # children of the root: their paths need the leading separator
    sub(fb, '            if(full_name.Length()){\n               n<<full_name <<L"\\\\";',
        '            if(full_name.Length() || e.type==e.DRIVE){\n               n<<full_name <<L"\\\\";')
    sub(fb, "      if(fn.Length())\n         fn <<'\\\\';",
        "#ifdef LINUX\n      fn <<'\\\\';\n#else\n      if(fn.Length())\n         fn <<'\\\\';\n#endif")
    # new name for an item directly in the root keeps its leading separator
    sub(fb, "#ifdef NO_FILE_SYSTEM_DRIVES\n                  if(i!=0)\n#endif",
        "#if defined NO_FILE_SYSTEM_DRIVES && !defined LINUX\n                  if(i!=0)\n#endif")
    # start-up / quick folders: walk the path below the root entry
    goto_linux = r"""#ifdef LINUX
   {
      if(!mod.entries.size())
         return;
      mod.selection = 0;
      wchar buf[1024];
      int n = 0;
      while(path[n] && n<1023){
         buf[n] = path[n];
         ++n;
      }
      buf[n] = 0;
      wchar *cp = buf;
      while(*cp=='\\')
         ++cp;
      FileBrowser_ExpandDir(mod);
      int level = 1;
      while(*cp){
         wchar *np = cp;
         while(*np && *np!='\\')
            ++np;
         if(*np)
            *np++ = 0;
         int found = -1;
         for(int j=mod.selection+1; j<mod.entries.size() && mod.entries[j].level>=level; j++){
            if(mod.entries[j].level==level && !StrCmp((const wchar*)mod.entries[j].name, cp)){
               found = j;
               break;
            }
         }
         if(found==-1)
            break;
         mod.selection = found;
         cp = np;
         while(*cp=='\\')
            ++cp;
         if(!*cp || !FileBrowser_ExpandDir(mod))
            break;
         ++level;
      }
      if(expand)
         FileBrowser_ExpandDir(mod);
      mod.ChangeSelection(mod.selection);
      mod.EnsureVisible();
      return;
   }
#endif
"""
    sub(fb, "   if(*path){\n      Cstr_w tmp = path;", goto_linux + "   if(*path){\n      Cstr_w tmp = path;")
    # recursive scans must not walk pseudo file systems from the root
    sub(fb, "      default:\n         FileBrowser_CollectFolderFiles(mod, fn, filenames, add_folders, folders_first);",
        "      default:\n#ifdef LINUX\n         if(!folder[0] && (!StrCmp(e.name, L\"proc\") || !StrCmp(e.name, L\"sys\") || !StrCmp(e.name, L\"dev\")))\n            break;\n#endif\n         FileBrowser_CollectFolderFiles(mod, fn, filenames, add_folders, folders_first);")
