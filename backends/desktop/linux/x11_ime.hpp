// x11_ime.hpp -- X11 input method (IME/compose) for the
// desktop shell, wired to the engine IME contract
// (fusion_ime_begin/update/commit/cancel, input.xp):
//
//   XIM preedit callbacks  -> fusion_ime_begin/update (the
//                             engine paints the preedit in the
//                             focused field)
//   committed string       -> fusion_ime_commit (UTF-8 at the
//                             caret, one undo entry)
//   XIM unavailable        -> built-in dead-key compose table
//                             (acute/grave/circumflex/tilde/
//                             diaeresis/cedilla/ring/macron/
//                             breve/ogonek/caron/double-acute)
//                             with the accent as preedit
//
// Honest limits: StatusNothing -- no status/candidate window
// of our own (an external IM server may show its own);
// preedit attributes/caret from the IM are not rendered beyond
// the engine's preedit text; the compose fallback covers the
// Latin dead-key set above, not full XCompose sequences.
#pragma once

#include <locale.h>
#include <stdio.h>
#include <string.h>
#include <functional>
#include <string>
#include <vector>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

namespace fusion_x11 {

// Pure dead-key compose state machine (unit-tested without X).
struct Compose {
    KeySym pending = NoSymbol; // dead keysym awaiting a letter

    static const char *accent_utf8(KeySym dead) {
        switch (dead) {
            case XK_dead_acute: return "\xc2\xb4";
            case XK_dead_grave: return "`";
            case XK_dead_circumflex: return "^";
            case XK_dead_tilde: return "~";
            case XK_dead_diaeresis: return "\xc2\xa8";
            case XK_dead_cedilla: return "\xc2\xb8";
            case XK_dead_abovering: return "\xc2\xb0";
            case XK_dead_macron: return "\xc2\xaf";
            case XK_dead_breve: return "\xcb\x98";
            case XK_dead_ogonek: return "\xcb\x9b";
            case XK_dead_caron: return "\xcb\x87";
            case XK_dead_doubleacute: return "\xcb\x9d";
            default: return nullptr;
        }
    }
    static bool is_dead(KeySym sym) {
        return accent_utf8(sym) != nullptr;
    }

    // Composed UTF-8 for dead+letter, or nullptr.
    static const char *compose(KeySym dead, KeySym letter) {
        struct Row { KeySym dead; const char *letters;
                     const char *results; };
        // Parallel strings: letters[i] (ASCII) -> UTF-8 result
        // at the same index in a NUL-separated list is awkward;
        // use explicit pairs instead.
        struct Pair { KeySym dead; char letter; const char *utf8; };
        static const Pair kPairs[] = {
            {XK_dead_acute, 'a', "\xc3\xa1"}, {XK_dead_acute, 'e', "\xc3\xa9"},
            {XK_dead_acute, 'i', "\xc3\xad"}, {XK_dead_acute, 'o', "\xc3\xb3"},
            {XK_dead_acute, 'u', "\xc3\xba"}, {XK_dead_acute, 'y', "\xc3\xbd"},
            {XK_dead_acute, 'A', "\xc3\x81"}, {XK_dead_acute, 'E', "\xc3\x89"},
            {XK_dead_acute, 'I', "\xc3\x8d"}, {XK_dead_acute, 'O', "\xc3\x93"},
            {XK_dead_acute, 'U', "\xc3\x9a"}, {XK_dead_acute, 'c', "\xc4\x87"},
            {XK_dead_acute, 'n', "\xc5\x84"}, {XK_dead_acute, 's', "\xc5\x9b"},
            {XK_dead_acute, 'z', "\xc5\xba"},
            {XK_dead_grave, 'a', "\xc3\xa0"}, {XK_dead_grave, 'e', "\xc3\xa8"},
            {XK_dead_grave, 'i', "\xc3\xac"}, {XK_dead_grave, 'o', "\xc3\xb2"},
            {XK_dead_grave, 'u', "\xc3\xb9"}, {XK_dead_grave, 'A', "\xc3\x80"},
            {XK_dead_grave, 'E', "\xc3\x88"}, {XK_dead_grave, 'O', "\xc3\x92"},
            {XK_dead_grave, 'U', "\xc3\x99"},
            {XK_dead_circumflex, 'a', "\xc3\xa2"}, {XK_dead_circumflex, 'e', "\xc3\xaa"},
            {XK_dead_circumflex, 'i', "\xc3\xae"}, {XK_dead_circumflex, 'o', "\xc3\xb4"},
            {XK_dead_circumflex, 'u', "\xc3\xbb"}, {XK_dead_circumflex, 'A', "\xc3\x82"},
            {XK_dead_circumflex, 'E', "\xc3\x8a"}, {XK_dead_circumflex, 'O', "\xc3\x94"},
            {XK_dead_tilde, 'a', "\xc3\xa3"}, {XK_dead_tilde, 'n', "\xc3\xb1"},
            {XK_dead_tilde, 'o', "\xc3\xb5"}, {XK_dead_tilde, 'A', "\xc3\x83"},
            {XK_dead_tilde, 'N', "\xc3\x91"}, {XK_dead_tilde, 'O', "\xc3\x95"},
            {XK_dead_diaeresis, 'a', "\xc3\xa4"}, {XK_dead_diaeresis, 'e', "\xc3\xab"},
            {XK_dead_diaeresis, 'i', "\xc3\xaf"}, {XK_dead_diaeresis, 'o', "\xc3\xb6"},
            {XK_dead_diaeresis, 'u', "\xc3\xbc"}, {XK_dead_diaeresis, 'y', "\xc3\xbf"},
            {XK_dead_diaeresis, 'A', "\xc3\x84"}, {XK_dead_diaeresis, 'O', "\xc3\x96"},
            {XK_dead_diaeresis, 'U', "\xc3\x9c"},
            {XK_dead_cedilla, 'c', "\xc3\xa7"}, {XK_dead_cedilla, 'C', "\xc3\x87"},
            {XK_dead_cedilla, 's', "\xc5\x9f"}, {XK_dead_cedilla, 't', "\xc5\xa3"},
            {XK_dead_abovering, 'a', "\xc3\xa5"}, {XK_dead_abovering, 'A', "\xc3\x85"},
            {XK_dead_macron, 'a', "\xc4\x81"}, {XK_dead_macron, 'e', "\xc4\x93"},
            {XK_dead_macron, 'i', "\xc4\xab"}, {XK_dead_macron, 'o', "\xc5\x8d"},
            {XK_dead_macron, 'u', "\xc5\xab"},
            {XK_dead_breve, 'a', "\xc4\x83"}, {XK_dead_breve, 'g', "\xc4\x9f"},
            {XK_dead_ogonek, 'a', "\xc4\x85"}, {XK_dead_ogonek, 'e', "\xc4\x99"},
            {XK_dead_caron, 'c', "\xc4\x8d"}, {XK_dead_caron, 's', "\xc5\xa1"},
            {XK_dead_caron, 'z', "\xc5\xbe"}, {XK_dead_caron, 'n', "\xc5\x88"},
            {XK_dead_doubleacute, 'o', "\xc5\x91"},
            {XK_dead_doubleacute, 'u', "\xc5\xb1"},
        };
        if (letter < 32 || letter > 126) return nullptr;
        for (const Pair &p : kPairs)
            if (p.dead == dead && p.letter == (char)letter)
                return p.utf8;
        return nullptr;
    }

    // Feed one keysym. Returns: 1 = committed text in *out,
    // 0 = swallowed as preedit (accent pending), -1 = not
    // compose input, caller handles normally.
    int feed(KeySym sym, std::string *out) {
        if (pending == NoSymbol) {
            if (is_dead(sym)) {
                pending = sym;
                return 0;
            }
            return -1;
        }
        KeySym dead = pending;
        pending = NoSymbol;
        if (sym == XK_space || is_dead(sym)) {
            *out = accent_utf8(dead);
            if (is_dead(sym)) pending = sym;
            return 1;
        }
        if (sym == XK_Escape) return 0; // cancel composition
        const char *composed = compose(dead, sym);
        if (composed) {
            *out = composed;
            return 1;
        }
        // Unknown combination: accent, then the letter itself.
        *out = accent_utf8(dead);
        if (sym >= 32 && sym < 127) *out += (char)sym;
        return 1;
    }
    const char *preedit() const {
        return pending == NoSymbol ? "" : accent_utf8(pending);
    }
};

class Ime {
  public:
    // Preedit changed: active + current preedit UTF-8 ("" ends).
    std::function<void(bool active, const std::string &preedit)>
        on_preedit;

    // True when a real XIM input context is live; false means
    // the compose fallback drives input (logged loudly).
    bool using_xim() const { return ic_ != nullptr; }
    bool composing() const {
        return preedit_active_ || compose_.pending != NoSymbol;
    }

    void init(Display *dpy, Window win) {
        dpy_ = dpy;
        win_ = win;
        setlocale(LC_ALL, "");
        XSetLocaleModifiers("");
        im_ = XOpenIM(dpy, nullptr, nullptr, nullptr);
        if (!im_) {
            printf("desktop: no XIM input method available; "
                   "dead-key compose fallback active\n");
            return;
        }
        XIMStyles *styles = nullptr;
        XGetIMValues(im_, XNQueryInputStyle, &styles, nullptr);
        XIMStyle chosen = 0;
        if (styles) {
            for (int i = 0; i < styles->count_styles; i++) {
                XIMStyle s = styles->supported_styles[i];
                if (s & XIMPreeditCallbacks && s & XIMStatusNothing)
                    chosen = s;
                else if (!chosen && s & XIMPreeditNothing &&
                         s & XIMStatusNothing)
                    chosen = s;
            }
            XFree(styles);
        }
        if (!chosen) {
            printf("desktop: XIM offers no usable style; dead-key "
                   "compose fallback active\n");
            XCloseIM(im_);
            im_ = nullptr;
            return;
        }
        XIMCallback start_cb{(XPointer)this,
                             reinterpret_cast<XIMProc>(
                                 reinterpret_cast<void *>(
                                     &Ime::preedit_start))};
        XIMCallback draw_cb{(XPointer)this,
                            (XIMProc)&Ime::preedit_draw};
        XIMCallback done_cb{(XPointer)this,
                            (XIMProc)&Ime::preedit_done};
        XIMCallback caret_cb{(XPointer)this,
                             (XIMProc)&Ime::preedit_caret};
        XVaNestedList preedit_attrs = XVaCreateNestedList(
            0, XNPreeditStartCallback, &start_cb,
            XNPreeditDrawCallback, &draw_cb, XNPreeditDoneCallback,
            &done_cb, XNPreeditCaretCallback, &caret_cb, nullptr);
        ic_ = XCreateIC(im_, XNInputStyle, chosen, XNClientWindow,
                        win, XNFocusWindow, win, XNPreeditAttributes,
                        preedit_attrs, nullptr);
        XFree(preedit_attrs);
        if (!ic_) {
            printf("desktop: XCreateIC failed; dead-key compose "
                   "fallback active\n");
            XCloseIM(im_);
            im_ = nullptr;
            return;
        }
        printf("desktop: XIM input context live (style 0x%lx, "
               "preedit %s)\n",
               chosen,
               (chosen & XIMPreeditCallbacks) ? "callbacks"
                                              : "nothing");
    }

    void set_focus(bool focused) {
        if (!ic_) return;
        if (focused) XSetICFocus(ic_);
        else XUnsetICFocus(ic_);
    }

    // XFilterEvent gate: true = IM consumed the event.
    bool filter(XEvent *ev) {
        if (!ic_) return false;
        return XFilterEvent(ev, win_) == True;
    }

    // Key press -> committed UTF-8 and/or keysym.
    // Returns committed byte length (0 = none); *sym_out gets
    // the keysym for control/navigation handling. When the
    // compose fallback swallows a dead key, returns -1 and
    // fires on_preedit with the accent.
    int lookup(XKeyEvent *ev, std::string *committed,
               KeySym *sym_out) {
        committed->clear();
        *sym_out = NoSymbol;
        if (ic_) {
            char buf[256];
            Status status = 0;
            int len = Xutf8LookupString(ic_, ev, buf, sizeof(buf) - 1,
                                        sym_out, &status);
            if ((status == XLookupChars || status == XLookupBoth) &&
                len > 0)
                committed->assign(buf, len);
            return (int)committed->size();
        }
        // Compose fallback path.
        char buf[8] = {0};
        KeySym sym = NoSymbol;
        XLookupString(ev, buf, sizeof(buf) - 1, &sym, nullptr);
        *sym_out = sym;
        std::string out;
        int rc = compose_.feed(sym, &out);
        if (rc == 0) {
            if (on_preedit)
                on_preedit(compose_.pending != NoSymbol,
                           compose_.preedit());
            return -1;
        }
        if (rc == 1) {
            if (on_preedit) on_preedit(false, "");
            *committed = out;
            return (int)out.size();
        }
        if (buf[0] >= 32 && buf[0] < 127) *committed = buf;
        return (int)committed->size();
    }

    void shutdown() {
        if (ic_) XDestroyIC(ic_);
        if (im_) XCloseIM(im_);
        ic_ = nullptr;
        im_ = nullptr;
    }

  private:
    Display *dpy_ = nullptr;
    Window win_ = None;
    XIM im_ = nullptr;
    XIC ic_ = nullptr;
    Compose compose_;
    bool preedit_active_ = false;
    std::string preedit_text_;

    void emit_preedit() {
        if (on_preedit) on_preedit(preedit_active_, preedit_text_);
    }
    static int preedit_start(XIC, XPointer client, XPointer) {
        Ime *self = (Ime *)client;
        self->preedit_active_ = true;
        self->preedit_text_.clear();
        self->emit_preedit();
        return -1; // no length limit
    }
    static void preedit_draw(XIC, XPointer client,
                             XIMPreeditDrawCallbackStruct *draw) {
        Ime *self = (Ime *)client;
        // Rebuild the preedit string from the change: the
        // callback gives chg_first/chg_length + new text; the
        // simple correct-enough model for a single-line field
        // is splice into the current string by character count
        // (multi-byte aware enough for display; commit text is
        // authoritative and comes via lookup).
        std::string insert;
        if (draw->text) {
            if (draw->text->encoding_is_wchar) {
                // Wide chars -> UTF-8 via wcstombs on a copy.
                wchar_t *wide = draw->text->string.wide_char;
                if (wide) {
                    size_t need = wcstombs(nullptr, wide, 0);
                    if (need != (size_t)-1) {
                        std::string tmp(need, '\0');
                        wcstombs(&tmp[0], wide, need);
                        insert = tmp;
                    }
                }
            } else if (draw->text->string.multi_byte) {
                insert = draw->text->string.multi_byte;
            }
        }
        // Splice by UTF-8 codepoint indices.
        auto cp_offsets = [](const std::string &s) {
            std::vector<size_t> offs;
            for (size_t i = 0; i < s.size(); i++)
                if (((unsigned char)s[i] & 0xC0) != 0x80)
                    offs.push_back(i);
            offs.push_back(s.size());
            return offs;
        };
        std::vector<size_t> offs = cp_offsets(self->preedit_text_);
        int first = draw->chg_first;
        int length = draw->chg_length;
        if (first < 0) first = 0;
        if (first > (int)offs.size() - 1) first = (int)offs.size() - 1;
        int end = first + length;
        if (end > (int)offs.size() - 1) end = (int)offs.size() - 1;
        self->preedit_text_ =
            self->preedit_text_.substr(0, offs[first]) + insert +
            self->preedit_text_.substr(offs[end]);
        self->preedit_active_ = true;
        self->emit_preedit();
    }
    static void preedit_done(XIC, XPointer client, XPointer) {
        Ime *self = (Ime *)client;
        self->preedit_active_ = false;
        self->preedit_text_.clear();
        self->emit_preedit();
    }
    static void preedit_caret(XIC, XPointer, XPointer) {
        // Engine renders preedit at the caret; IM caret moves
        // inside the preedit are not separately rendered
        // (stated limit in the header).
    }
};

} // namespace fusion_x11
