#!/usr/bin/python3
"""Linux X11 composer: a real, accessible GTK editor embedded in the SDL window.

The private socket carries UTF-8 drafts only in memory. No temporary text files,
shell commands, or network services are used. GTK owns IME, selection and menus.
"""
import json
import socket
import sys

import gi
gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("GdkX11", "3.0")
gi.require_version("GtkSource", "4")
from gi.repository import Gdk, GLib, Gtk, GtkSource


class Editor:
    def __init__(self, fd):
        self.socket = socket.socket(fileno=fd)
        self.socket.setblocking(False)
        self.incoming = bytearray()
        self.outgoing = bytearray()
        self.writer = 0
        self.change_source = 0
        self.epoch = 0
        self.setting = False
        self.preedit = ""
        self.shortcuts = {}
        self.fullscreen = False
        # A GTK toplevel keeps its standard AT-SPI root. The host reparents its
        # X window before mapping it, so it appears only inside the chat.
        # GtkPlug alone would require an ATK socket in the non-GTK host.
        self.plug = Gtk.Window(type=Gtk.WindowType.TOPLEVEL)
        self.plug.set_decorated(False)
        self.plug.set_skip_taskbar_hint(True)
        self.plug.set_skip_pager_hint(True)
        self.plug.set_title("Chat message editor")
        self.buffer = GtkSource.Buffer()
        self.buffer.set_highlight_syntax(False)
        self.buffer.set_max_undo_levels(100)
        self.view = GtkSource.View.new_with_buffer(self.buffer)
        self.view.set_wrap_mode(Gtk.WrapMode.WORD_CHAR)
        self.view.set_show_line_numbers(False)
        self.view.set_accepts_tab(False)
        self.view.set_left_margin(6)
        self.view.set_right_margin(6)
        self.view.set_top_margin(4)
        self.view.set_bottom_margin(4)
        self.view.get_accessible().set_name("Chat message")
        self.view.get_accessible().set_description("Write a message. Enter sends; Shift+Enter starts a new line.")
        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.add(self.view)
        self.plug.add(scroll)
        scroll.show_all()
        self.plug.realize()
        # This window is embedded under SDL, not managed by Mutter itself.
        # Waiting for a compositor _NET_WM_FRAME_DRAWN acknowledgement here
        # freezes GTK's frame clock after the first paint on GNOME/X11.
        self.plug.get_window().set_frame_sync_enabled(False)
        self.buffer.connect("changed", self.changed)
        self.view.connect("preedit-changed", self.on_preedit)
        self.view.connect("key-press-event", self.key)
        self.view.connect("paste-clipboard", self.paste_image)
        self.view.connect("button-press-event", self.request_focus)
        self.view.connect("focus-in-event", self.focus_changed, True)
        self.view.connect("focus-out-event", self.focus_changed, False)
        self.view.drag_dest_add_uri_targets()
        self.view.connect("drag-data-received", self.drop)
        self.plug.connect("delete-event", lambda *_: True)
        GLib.io_add_watch(self.socket.fileno(), GLib.IO_IN | GLib.IO_HUP | GLib.IO_ERR, self.read)
        self.send({"type": "ready", "window": self.plug.get_window().get_xid()})

    def request_focus(self, _view, event):
        self.view.grab_focus()
        # A context menu owns its own native grab/focus. An asynchronous focus
        # request after right-click would steal that focus and strand its grab.
        if event.button != 3 and not self.plug.is_active():
            self.send({"type": "focus-request"})
        return False

    def focus_changed(self, _view, _event, active):
        self.send({"type": "focus", "active": active})
        return False

    def send(self, packet):
        self.outgoing.extend((json.dumps(packet, ensure_ascii=False) + "\n").encode("utf-8"))
        if not self.writer:
            self.writer = GLib.io_add_watch(self.socket.fileno(), GLib.IO_OUT | GLib.IO_HUP | GLib.IO_ERR, self.write)

    def write(self, _fd, condition):
        if condition & (GLib.IO_HUP | GLib.IO_ERR):
            Gtk.main_quit()
            return False
        try:
            count = self.socket.send(self.outgoing)
            del self.outgoing[:count]
        except BlockingIOError:
            return True
        except OSError:
            Gtk.main_quit()
            return False
        if not self.outgoing:
            self.writer = 0
            return False
        return True

    def read(self, _fd, condition):
        if condition & (GLib.IO_HUP | GLib.IO_ERR):
            Gtk.main_quit()
            return False
        try:
            data = self.socket.recv(65536)
            if not data:
                Gtk.main_quit()
                return False
            self.incoming.extend(data)
        except BlockingIOError:
            return True
        while b"\n" in self.incoming:
            line, _, self.incoming = self.incoming.partition(b"\n")
            self.command(json.loads(line))
        return True

    def command(self, packet):
        if packet["type"] == "set":
            if self.change_source:
                GLib.source_remove(self.change_source)
                self.change_source = 0
            self.epoch = packet["epoch"]
            self.setting = True
            self.buffer.begin_not_undoable_action()
            self.buffer.set_text(packet["text"])
            self.buffer.end_not_undoable_action()
            self.buffer.place_cursor(self.buffer.get_end_iter())
            self.setting = False
        elif packet["type"] == "configure":
            self.view.set_editable(packet["editable"])
            self.fullscreen = packet.get("fullscreen", False)
            self.shortcuts = packet.get("shortcuts", self.shortcuts)
            self.plug.set_size_request(max(1, packet["width"]), max(1, packet["height"]))
            self.plug.show_all()
        elif packet["type"] == "focus":
            self.view.grab_focus()
        elif packet["type"] == "hide":
            self.plug.hide()

    def changed(self, _buffer):
        if not self.setting and not self.change_source:
            self.change_source = GLib.idle_add(self.flush_text)

    def flush_text(self):
        self.change_source = 0
        self.send({"type": "text", "epoch": self.epoch,
                   "text": self.buffer.get_text(*self.buffer.get_bounds(), True)})
        return False

    def action(self, key):
        # Send the latest complete draft before an Enter/queue action.
        if self.change_source:
            GLib.source_remove(self.change_source)
            self.flush_text()
        self.send({"type": "key", "key": key})

    def on_preedit(self, _view, text):
        self.preedit = text

    def paste_image(self, _view):
        if self.view.get_editable() and Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).wait_is_image_available():
            self.action("paste-image")

    def key(self, _view, event):
        if event.keyval == Gdk.KEY_F11:
            self.action("fullscreen")
            return True
        if event.keyval == Gdk.KEY_Escape and self.fullscreen:
            if self.view.im_context_filter_keypress(event) or self.preedit:
                return True
            self.action("exit-fullscreen")
            return True
        ctrl = bool(event.state & Gdk.ModifierType.CONTROL_MASK)
        shift = bool(event.state & Gdk.ModifierType.SHIFT_MASK)
        alt = bool(event.state & (Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.SUPER_MASK))
        if event.keyval in (Gdk.KEY_Return, Gdk.KEY_KP_Enter) and not shift and not alt:
            if self.view.im_context_filter_keypress(event) or self.preedit:
                return True
            if self.view.get_editable():
                self.action("queue" if ctrl else "send")
            return True
        # GTK handles the ordinary layout. For non-Latin keys use the XKB
        # physical key names supplied by the host, not hard-coded keycodes.
        shortcut = self.shortcuts.get(str(event.hardware_keycode), "") if event.keyval > 127 else chr(event.keyval).lower()
        if ctrl and not alt:
            if event.keyval > 127:
                if shortcut in ("c", "x", "v"):
                    self.view.emit({"c": "copy-clipboard", "x": "cut-clipboard", "v": "paste-clipboard"}[shortcut])
                    return True
                if shortcut == "a":
                    self.buffer.select_range(*self.buffer.get_bounds())
                    return True
                if shortcut in ("z", "y") and self.view.get_editable():
                    redo = shift or shortcut == "y"
                    if redo and self.buffer.can_redo(): self.buffer.redo()
                    elif not redo and self.buffer.can_undo(): self.buffer.undo()
                    return True
        if event.keyval in (Gdk.KEY_Up, Gdk.KEY_Down, Gdk.KEY_Escape):
            text = self.buffer.get_text(*self.buffer.get_bounds(), True)
            if text.startswith("/") and not any(c.isspace() for c in text):
                self.action({Gdk.KEY_Up: "up", Gdk.KEY_Down: "down", Gdk.KEY_Escape: "escape"}[event.keyval])
                return True
        return False

    def drop(self, _view, context, _x, _y, data, _info, timestamp):
        uris = data.get_uris()
        if not uris:
            return
        paths = []
        for uri in uris:
            try:
                path, host = GLib.filename_from_uri(uri)
                if not host or host == "localhost": paths.append(path)
            except GLib.Error:
                pass
        self.send({"type": "files", "paths": paths})
        Gtk.drag_finish(context, True, False, timestamp)


if __name__ == "__main__":
    editor = Editor(int(sys.argv[1]))
    Gtk.main()
    editor.socket.close()
