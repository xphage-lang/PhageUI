// x11_clipboard.hpp -- X11 selection clipboard for the desktop
// shell, wired to the engine clipboard contract
// (fusion_clipboard_seq / fusion_clipboard_get /
// fusion_clipboard_sync, docs in core.xp):
//
//   engine copy/cut (seq bump)  -> shell owns CLIPBOARD and
//                                  PRIMARY with the engine text
//   Ctrl+V / paste hook         -> shell requests CLIPBOARD as
//                                  UTF8_STRING, syncs it into the
//                                  engine, then sends Ctrl+V
//   other apps paste            -> SelectionRequest answered
//                                  with TARGETS / UTF8_STRING /
//                                  TEXT / STRING
//
// Large payloads use INCR in both directions (16 KiB
// threshold): serving streams chunks as the requestor deletes
// the property; receiving accumulates until the zero-length
// terminator. SelectionClear (another app took ownership) is
// logged and tracked, never fought. Paste requests time out
// loudly instead of hanging the frame loop.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <functional>
#include <map>
#include <string>

#include <X11/Xlib.h>
#include <X11/Xatom.h>

namespace fusion_x11 {

class Clipboard {
  public:
    // Paste completion: ok=false on timeout/refusal (text empty).
    std::function<void(bool ok, const std::string &text)> on_paste;

    static const size_t kIncrThreshold = 16 * 1024;
    static const size_t kIncrChunk = 32 * 1024;

    void init(Display *dpy, Window win) {
        dpy_ = dpy;
        win_ = win;
        clipboard_ = XInternAtom(dpy, "CLIPBOARD", False);
        primary_ = XA_PRIMARY;
        utf8_ = XInternAtom(dpy, "UTF8_STRING", False);
        targets_ = XInternAtom(dpy, "TARGETS", False);
        incr_ = XInternAtom(dpy, "INCR", False);
        text_atom_ = XInternAtom(dpy, "TEXT", False);
        prop_ = XInternAtom(dpy, "FUSION_CLIPBOARD", False);
    }

    void note_time(Time t) { last_time_ = t; }
    bool owns_clipboard() const { return own_clipboard_; }

    // Engine copied/cut: take both selections with its text.
    void own(const std::string &text) {
        owned_text_ = text;
        XSetSelectionOwner(dpy_, clipboard_, win_, last_time_);
        XSetSelectionOwner(dpy_, primary_, win_, last_time_);
        own_clipboard_ =
            XGetSelectionOwner(dpy_, clipboard_) == win_;
        own_primary_ = XGetSelectionOwner(dpy_, primary_) == win_;
        printf("desktop: clipboard owned (CLIPBOARD=%d PRIMARY=%d, "
               "%zu bytes)\n",
               (int)own_clipboard_, (int)own_primary_, text.size());
        XFlush(dpy_);
    }

    // Ask the CLIPBOARD owner for UTF-8 text; completion lands
    // in on_paste (possibly via INCR chunks).
    void request_paste(long long now_ms, bool primary = false) {
        if (paste_pending_) return;
        paste_pending_ = true;
        paste_incr_ = false;
        paste_buffer_.clear();
        paste_deadline_ms_ = now_ms + 2000;
        XConvertSelection(dpy_, primary ? primary_ : clipboard_,
                          utf8_, prop_, win_, last_time_);
        XFlush(dpy_);
    }
    bool paste_pending() const { return paste_pending_; }

    void poll(long long now_ms) {
        if (paste_pending_ && now_ms > paste_deadline_ms_) {
            paste_pending_ = false;
            printf("desktop: WARNING clipboard paste timed out "
                   "(owner did not answer)\n");
            if (on_paste) on_paste(false, "");
        }
    }

    // Returns true when the event was a selection event.
    bool handle_event(const XEvent &ev) {
        if (ev.type == SelectionRequest) {
            serve(ev.xselectionrequest);
            return true;
        }
        if (ev.type == SelectionClear) {
            if (ev.xselectionclear.selection == clipboard_)
                own_clipboard_ = false;
            if (ev.xselectionclear.selection == primary_)
                own_primary_ = false;
            printf("desktop: clipboard ownership lost to another "
                   "app (selection %lu)\n",
                   ev.xselectionclear.selection);
            return true;
        }
        if (ev.type == SelectionNotify) {
            receive_notify(ev.xselection);
            return true;
        }
        if (ev.type == PropertyNotify) {
            return property_notify(ev.xproperty);
        }
        return false;
    }

  private:
    Display *dpy_ = nullptr;
    Window win_ = None;
    Atom clipboard_ = None, primary_ = None, utf8_ = None;
    Atom targets_ = None, incr_ = None, text_atom_ = None;
    Atom prop_ = None;
    Time last_time_ = CurrentTime;
    std::string owned_text_;
    bool own_clipboard_ = false, own_primary_ = false;

    struct IncrSend {
        Atom property;
        size_t offset;
    };
    std::map<Window, IncrSend> incr_sends_;

    bool paste_pending_ = false;
    bool paste_incr_ = false;
    std::string paste_buffer_;
    long long paste_deadline_ms_ = 0;

    static std::string to_latin1(const std::string &utf8) {
        std::string out;
        size_t i = 0;
        while (i < utf8.size()) {
            unsigned char c = (unsigned char)utf8[i];
            uint32_t cp = c;
            size_t len = 1;
            if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
            else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
            else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
            if (i + len > utf8.size()) break;
            for (size_t k = 1; k < len; k++)
                cp = (cp << 6) | ((unsigned char)utf8[i + k] & 0x3F);
            out += cp < 256 ? (char)cp : '?';
            i += len;
        }
        return out;
    }

    void serve(const XSelectionRequestEvent &req) {
        XSelectionEvent notify{};
        notify.type = SelectionNotify;
        notify.display = dpy_;
        notify.requestor = req.requestor;
        notify.selection = req.selection;
        notify.target = req.target;
        notify.time = req.time;
        notify.property = None;
        Atom prop = req.property != None ? req.property : req.target;
        bool ours = (req.selection == clipboard_ && own_clipboard_) ||
                    (req.selection == primary_ && own_primary_);
        if (ours && req.target == targets_) {
            Atom list[4] = {targets_, utf8_, text_atom_, XA_STRING};
            XChangeProperty(dpy_, req.requestor, prop, XA_ATOM, 32,
                            PropModeReplace,
                            (const unsigned char *)list, 4);
            notify.property = prop;
        } else if (ours && (req.target == utf8_ ||
                            req.target == text_atom_ ||
                            req.target == XA_STRING)) {
            std::string payload = req.target == XA_STRING
                                      ? to_latin1(owned_text_)
                                      : owned_text_;
            if (payload.size() > kIncrThreshold) {
                // INCR: announce lower bound, stream on delete.
                long lower = (long)payload.size();
                XSelectInput(dpy_, req.requestor,
                             PropertyChangeMask);
                XChangeProperty(dpy_, req.requestor, prop, incr_, 32,
                                PropModeReplace,
                                (const unsigned char *)&lower, 1);
                incr_sends_[req.requestor] = IncrSend{prop, 0};
                incr_payloads_[req.requestor] = payload;
                incr_targets_[req.requestor] = req.target;
                notify.property = prop;
            } else {
                XChangeProperty(dpy_, req.requestor, prop,
                                req.target, 8, PropModeReplace,
                                (const unsigned char *)payload.data(),
                                (int)payload.size());
                notify.property = prop;
            }
        }
        XSendEvent(dpy_, req.requestor, False, 0, (XEvent *)&notify);
        XFlush(dpy_);
    }

    bool property_notify(const XPropertyEvent &ev) {
        // INCR serving: requestor deleted the property -> next
        // chunk (zero-length chunk terminates).
        if (ev.state == PropertyDelete) {
            auto it = incr_sends_.find(ev.window);
            if (it != incr_sends_.end() &&
                it->second.property == ev.atom) {
                const std::string &payload =
                    incr_payloads_[ev.window];
                size_t offset = it->second.offset;
                size_t chunk = 0;
                if (offset < payload.size()) {
                    chunk = payload.size() - offset;
                    if (chunk > kIncrChunk) chunk = kIncrChunk;
                }
                XChangeProperty(
                    dpy_, ev.window, ev.atom,
                    incr_targets_[ev.window], 8, PropModeReplace,
                    (const unsigned char *)payload.data() + offset,
                    (int)chunk);
                XFlush(dpy_);
                if (chunk == 0) {
                    incr_sends_.erase(it);
                    incr_payloads_.erase(ev.window);
                    incr_targets_.erase(ev.window);
                } else {
                    it->second.offset = offset + chunk;
                }
                return true;
            }
            return false;
        }
        // INCR receiving: new chunk on our property.
        if (paste_pending_ && paste_incr_ && ev.window == win_ &&
            ev.atom == prop_ && ev.state == PropertyNewValue) {
            std::string chunk;
            if (read_property(&chunk)) {
                XDeleteProperty(dpy_, win_, prop_);
                XFlush(dpy_);
                if (chunk.empty()) {
                    paste_pending_ = false;
                    paste_incr_ = false;
                    if (on_paste) on_paste(true, paste_buffer_);
                } else {
                    paste_buffer_ += chunk;
                }
            }
            return true;
        }
        return false;
    }

    bool read_property(std::string *out) {
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char *data = nullptr;
        int rc = XGetWindowProperty(dpy_, win_, prop_, 0,
                                    1 << 20, False, AnyPropertyType,
                                    &type, &format, &nitems, &after,
                                    &data);
        if (rc != Success || !data) return false;
        out->assign((const char *)data, nitems * (format / 8));
        XFree(data);
        return true;
    }

    void receive_notify(const XSelectionEvent &ev) {
        if (!paste_pending_) return;
        if (ev.property == None) {
            paste_pending_ = false;
            printf("desktop: WARNING clipboard owner refused "
                   "UTF8_STRING paste\n");
            if (on_paste) on_paste(false, "");
            return;
        }
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char *data = nullptr;
        int rc = XGetWindowProperty(dpy_, win_, prop_, 0, 0, False,
                                    AnyPropertyType, &type, &format,
                                    &nitems, &after, &data);
        if (data) XFree(data);
        if (rc == Success && type == incr_) {
            // Start the INCR dance: deleting the property tells
            // the owner to send the first chunk.
            paste_incr_ = true;
            paste_buffer_.clear();
            XDeleteProperty(dpy_, win_, prop_);
            XFlush(dpy_);
            return;
        }
        std::string text;
        if (read_property(&text)) {
            XDeleteProperty(dpy_, win_, prop_);
            paste_pending_ = false;
            if (on_paste) on_paste(true, text);
        } else {
            paste_pending_ = false;
            if (on_paste) on_paste(false, "");
        }
    }

    std::map<Window, std::string> incr_payloads_;
    std::map<Window, Atom> incr_targets_;
};

} // namespace fusion_x11
