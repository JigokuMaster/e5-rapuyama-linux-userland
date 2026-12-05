//----------------------------
// X-plore Linux backend - step 2
// Software text editor (single-line and multi-line), built on C_text_editor_common.
//
// Windows/Symbian let a native edit control process the keys. Here the SDL backend offers every
// key-down to LinuxTextEditKey() first; if an editor is active and wants the key, the key
// never reaches the application mode (same effect as the native control grabbing it).
// The mode is told about changes via TextEditNotify (it redraws itself, as on other platforms).
//
// Keys NOT consumed (go to the mode as usual): Enter (unless multi-line), Esc/Back, softkeys,
// Send/Hang, Tab, PageUp/Down, F-keys, Up/Down (the multi-line control moves its own cursor),
// anything with Alt held, Ctrl+<other than A/C/X/V>.
//----------------------------

#include "UserInterface/TextEditorCommon.h"

//----------------------------
// Clipboard: process-local (no system clipboard on this target).

static Cstr_w g_clipboard;

void C_text_editor::ClipboardCopy(const wchar *text){
   g_clipboard = text;
}

Cstr_w C_text_editor::ClipboardGet(){
   return g_clipboard;
}

//----------------------------

class C_text_editor_linux: public C_text_editor_common{

   static C_text_editor_linux *active_this;

//----------------------------

   bool HasSelection() const{ return cursor_pos!=cursor_sel; }

   void SelRange(int &mn, int &mx) const{
      mn = cursor_pos; mx = cursor_sel;
      if(mn>mx) Swap(mn, mx);
   }

//----------------------------
// A masked password field is cleared by the first edit (like the native controls).

   void DropMask(){
      if(!mask_password)
         return;
      mask_password = false;
      text.clear();
      text.push_back(0);
      cursor_pos = cursor_sel = 0;
      txt_first_char = 0;
   }

//----------------------------

   bool CharAllowed(dword c) const{
      if(c<32 && c!='\n')
         return false;
      if(c=='\n' && !(te_flags&TXTED_ALLOW_EOL))
         return false;
      if((te_flags&TXTED_NUMERIC) && !(c>='0' && c<='9'))
         return false;
      if((te_flags&TXTED_ANSI_ONLY) && c>0xff)
         return false;
      return true;
   }

//----------------------------

   void Insert(const wchar *txt){
      DropMask();
      ReplaceSelection(txt);
   }

//----------------------------
// Start/end of the line the cursor is on (multi-line), or of the whole text (single-line).

   int LineStart(int pos) const{
      if(!(te_flags&TXTED_ALLOW_EOL))
         return 0;
      const wchar *t = text.begin();
      while(pos>0 && t[pos-1]!='\n')
         --pos;
      return pos;
   }
   int LineEnd(int pos) const{
      const int len = int(GetTextLength());
      if(!(te_flags&TXTED_ALLOW_EOL))
         return len;
      const wchar *t = text.begin();
      while(pos<len && t[pos]!='\n')
         ++pos;
      return pos;
   }

//----------------------------

   void CopySelection(){
      int mn, mx;
      SelRange(mn, mx);
      if(mx>mn){
         Cstr_w s;
         s.Allocate(text.begin()+mn, mx-mn);
         ClipboardCopy(s);
      }
   }

//----------------------------

   void DoPaste(){
      if(!CanPaste())
         return;
      Cstr_w c = ClipboardGet();
      Cstr_w f;
      for(dword i=0; i<c.Length(); i++){
         dword ch = c[i];
         if(ch=='\r')
            continue;
         if(ch=='\t')
            ch = ' ';
         if(ch=='\n' && !(te_flags&TXTED_ALLOW_EOL))
            ch = ' ';
         if(CharAllowed(ch))
            f<<wchar(ch);
      }
      if(f.Length())
         Insert(f);
   }

//----------------------------
public:

   C_text_editor_linux(C_application_ui *app, dword flg, int fi, dword ff, dword ml, C_text_editor::C_text_editor_notify *_not):
      C_text_editor_common(app, flg & ~dword(TXTED_REAL_VISIBLE), fi, ff, _not)
   {
      max_len = ml ? ml : 1000;
      if(!(flg&TXTED_CREATE_INACTIVE))
         Activate(true);
      SetCase(CASE_ALL, CASE_CAPITAL);
   }

   ~C_text_editor_linux(){
      Activate(false);
   }

//----------------------------

   virtual void Activate(bool b){
      if(b){
         active_this = this;
         ResetCursor();
      }else
      if(active_this==this)
         active_this = NULL;
      C_text_editor_common::Activate(b);
   }

//----------------------------

   virtual void Cut(){
      if(IsSecret() || IsReadOnly() || !HasSelection())
         return;
      CopySelection();
      Insert(L"");
      TextEditNotify(false, true, true);
   }
   virtual void Copy(){
      if(!IsSecret())
         CopySelection();
   }
   virtual bool CanPaste() const{
      if(mask_password || IsReadOnly())
         return false;
      return ClipboardGet().Length()!=0;
   }
   virtual void Paste(){
      if(!CanPaste())
         return;
      DoPaste();
      TextEditNotify(false, true, true);
   }

//----------------------------
// Cursor blinking; called from the main loop.

   static void Tick(){
      C_text_editor_linux *te = active_this;
      if(te && te->TickCursor())
         te->TextEditNotify(true, false, false);
   }

//----------------------------
// Returns true if the key was consumed by the active editor.

   static bool HandleKey(int vk, dword key_bits){

      C_text_editor_linux *te = active_this;
      if(!te)
         return false;
      if(key_bits&GKEY_ALT)
         return false;
      const bool shift = (key_bits&GKEY_SHIFT);
      const bool ctrl = (key_bits&GKEY_CTRL);
      const bool ro = te->IsReadOnly();
      const bool multi = (te->te_flags&TXTED_ALLOW_EOL);
      const int len = int(te->GetTextLength());

      bool changed = false, moved = false;
      int pos = te->cursor_pos, sel = te->cursor_sel;
      int mn, mx;
      te->SelRange(mn, mx);

      if(ctrl){
         int c = vk;
         if(c>='A' && c<='Z') c += 'a'-'A';
         switch(c){
         case 'a':
            if(te->mask_password) return true;
            te->SetCursorPos(len, 0);
            moved = true;
            break;
         case 'c': te->Copy(); return true;
         case 'x': te->Cut(); return true;
         case 'v': te->Paste(); return true;
         case K_HOME:
         case K_END:
         case K_CURSORLEFT:
         case K_CURSORRIGHT:
            break;                    //handled below
         default:
            return false;
         }
         if(moved){
            te->TextEditNotify(false, true, false);
            return true;
         }
      }

      switch(vk){
      case K_CURSORLEFT:
      case K_CURSORRIGHT:
         if(te->mask_password)
            return true;
         {
            const bool left = (vk==K_CURSORLEFT);
            if(!shift && sel!=pos){
                              //collapse selection to its edge
               pos = left ? mn : mx;
            }else if(ctrl){
                              //word jump
               const wchar *t = te->text.begin();
               if(left){
                  while(pos>0 && t[pos-1]==' ') --pos;
                  while(pos>0 && t[pos-1]!=' ' && t[pos-1]!='\n') --pos;
               }else{
                  while(pos<len && t[pos]!=' ' && t[pos]!='\n') ++pos;
                  while(pos<len && t[pos]==' ') ++pos;
               }
            }else
               pos += left ? -1 : 1;
            pos = Max(0, Min(len, pos));
            if(!shift)
               sel = pos;
            te->SetCursorPos(pos, sel);
            moved = true;
         }
         break;

      case K_HOME:
      case K_END:
         if(te->mask_password)
            return true;
         {
            const bool home = (vk==K_HOME);
            if(ctrl)
               pos = home ? 0 : len;
            else
               pos = home ? te->LineStart(pos) : te->LineEnd(pos);
            if(!shift)
               sel = pos;
            te->SetCursorPos(pos, sel);
            moved = true;
         }
         break;

      case K_CURSORUP:
      case K_CURSORDOWN:
                              //multi-line: the control moves its own cursor
         if(multi)
            return false;
                              //single-line: Up/Down go to start/end of the text; Shift extends the selection
         if(shift){
            te->SetCursorPos(vk==K_CURSORUP ? 0 : len, sel);
            moved = true;
            break;
         }
         if(sel!=pos && !te->mask_password){
                              //drop the selection, but still let the mode see the key (it may move focus)
            const int p = vk==K_CURSORUP ? 0 : len;
            te->SetCursorPos(p, p);
            te->TextEditNotify(false, true, false);
         }
         return false;

      case K_BACKSPACE:
      case K_DEL:
         if(ro)
            return true;
         if(te->mask_password){
            te->DropMask();
            changed = true;
            break;
         }
         if(mx==mn){
            if(vk==K_BACKSPACE){
               if(!mn)
                  return true;
               te->SetCursorPos(mn-1, mn);
            }else{
               if(mn>=len)
                  return true;
               te->SetCursorPos(mn, mn+1);
            }
         }
         te->Insert(L"");
         changed = true;
         break;

      case K_ENTER:
         if(!multi || ro)
            return false;
         te->Insert(L"\n");
         changed = true;
         break;

      default:
         {
            const bool printable = (vk>=32 && vk<K_HARD_1) || vk>K_SEARCH;
            if(!printable)
               return false;
            if(ro || ctrl)
               return ro;         //read-only editors swallow typing; Ctrl+key is not text
            if(!te->CharAllowed(dword(vk)))
               return true;
            wchar s[2] = { wchar(vk), 0 };
            te->Insert(s);
            changed = true;
         }
      }
      te->ResetCursor();
      te->TextEditNotify(false, moved||changed, changed);
      return true;
   }
};

C_text_editor_linux *C_text_editor_linux::active_this;

//----------------------------
// Hooks used by the SDL backend (SdlGraph.cpp).

bool LinuxTextEditKey(int vk, dword key_bits){ return C_text_editor_linux::HandleKey(vk, key_bits); }
void LinuxTextEditTick(){ C_text_editor_linux::Tick(); }

//----------------------------

C_text_editor *C_application_ui::CreateTextEditorInternal(dword flags, int font_index, dword font_flags, const wchar *init_text, dword max_length, C_text_editor::C_text_editor_notify *notify){

   C_text_editor *te = new(true) C_text_editor_linux(this, flags, font_index, font_flags, max_length, notify);
   if(init_text)
      te->SetInitText(init_text);
   return te;
}

//----------------------------
// Input-mode indicator (abc/123) is not drawn on this backend yet.

void C_application_ui::DrawTextEditorState(const C_text_editor &te, dword &soft_button_menu_txt_id, dword &soft_button_secondary_txt_id, int ty){
}

//----------------------------
