//----------------------------
// X-plore Linux backend - key table.
// Included INSIDE the `switch(sym){` of IGraph_imp::KeyEvent (SdlGraph.cpp).
// This file is yours: customize it per device, it is not overwritten by updates.
//
// Available variables:
//   sym   SDL key symbol (SDLK_*)          ks   the full SDL_keysym (ks.mod, ks.unicode ...)
//   down  true on key press, false on release
// Set:
//   bit   GKEY_* bit tracked for simultaneous-key detection (optional)
//   vk    K_* key code delivered to the application (0 = none)
// Keys not listed here fall through to the default: printable characters via SDL unicode.
//----------------------------

                              //cursor / OK
      case SDLK_LEFT: bit = GKEY_LEFT; vk = K_CURSORLEFT; break;
      case SDLK_RIGHT: bit = GKEY_RIGHT; vk = K_CURSORRIGHT; break;
      case SDLK_UP: bit = GKEY_UP; vk = K_CURSORUP; break;
      case SDLK_DOWN: bit = GKEY_DOWN; vk = K_CURSORDOWN; break;
      case SDLK_RETURN: case SDLK_KP_ENTER: bit = GKEY_OK; vk = K_ENTER; break;

                              //modifiers (no key code, only bits)
      case SDLK_LSHIFT: case SDLK_RSHIFT: bit = GKEY_SHIFT; break;
      case SDLK_LCTRL: case SDLK_RCTRL: bit = GKEY_CTRL; break;
      case SDLK_LALT: case SDLK_RALT: bit = GKEY_ALT; break;

                              //soft keys: left = menu, right = secondary (Back/Exit)
      case SDLK_LSUPER:
      case SDLK_F1:
         bit = GKEY_SOFT_MENU;
         vk = K_SOFT_MENU;
         break;
      case SDLK_F2:
         bit = GKEY_SOFT_SECONDARY;
         vk = K_SOFT_SECONDARY;
         break;

                              //call / end keys
      case SDLK_F3: bit = GKEY_SEND; vk = K_SEND; break;
      case SDLK_F4: vk = K_HANG; break;

                              //Esc = Back. Backspace is delivered as K_BACKSPACE here; SdlGraph.cpp turns it
                              //into K_DEL for the application unless a text editor consumed it.
      case SDLK_ESCAPE: vk = K_BACK; break;
      case SDLK_BACKSPACE: vk = K_BACKSPACE; break;
      case SDLK_DELETE: vk = K_DEL; break;
      case SDLK_TAB: vk = K_TAB; break;
      case SDLK_HOME: vk = K_HOME; break;
      case SDLK_END: vk = K_END; break;
      case SDLK_PAGEUP: vk = K_PAGE_UP; break;
      case SDLK_PAGEDOWN: vk = K_PAGE_DOWN; break;
