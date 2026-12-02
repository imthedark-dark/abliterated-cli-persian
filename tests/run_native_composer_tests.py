#!/usr/bin/python3
"""Real GTK/X11 integration test. Run in a dedicated Xvfb + D-Bus session only."""
import ctypes as C
import json
import os
import pathlib
import subprocess
import sys
import time
import shutil
import tempfile

if os.environ.get("NATIVE_TEST_DISPLAY") != "1":
    output = pathlib.Path(sys.argv[1]).resolve()
    output.mkdir(parents=True, exist_ok=True)
    runtime = tempfile.TemporaryDirectory(prefix="ablit-native-")
    xvfb = os.environ.get("XVFB") or shutil.which("Xvfb")
    if not xvfb: raise SystemExit("Install the system xvfb package, or set XVFB to its executable.")
    reader, writer = os.pipe()
    with (output/"xvfb.log").open("w") as server_log:
        server = subprocess.Popen([xvfb,"-displayfd",str(writer),"-screen","0","1100x800x24","-nolisten","tcp","-noreset"],
                                  pass_fds=(writer,),stdout=server_log,stderr=subprocess.STDOUT)
        os.close(writer)
        try:
            with os.fdopen(reader) as stream: number = stream.readline().strip()
            if not number: raise RuntimeError("Xvfb failed to start")
            env = dict(os.environ, DISPLAY=":"+number, NATIVE_TEST_DISPLAY="1", GTK_IM_MODULE="ibus",
                       XDG_CONFIG_HOME=str(output/"config"), XDG_CACHE_HOME=str(output/"cache"))
            env.update(XDG_RUNTIME_DIR=runtime.name,GIO_USE_VFS="local",GTK_USE_PORTAL="0")
            result = subprocess.run(["dbus-run-session","--","/usr/bin/python3",__file__,str(output)],env=env,timeout=180)
        finally:
            server.terminate(); server.wait(timeout=5)
            runtime.cleanup()
    raise SystemExit(result.returncode)
import gi
gi.require_version("Gtk", "3.0")
gi.require_version("Atspi", "2.0")
from gi.repository import Gtk, Gdk, GLib, Atspi
from PIL import ImageGrab, ImageChops

repo = pathlib.Path(__file__).resolve().parents[1]
out = pathlib.Path(sys.argv[1]).resolve()
out.mkdir(parents=True, exist_ok=True)
ime_log = (out/"ibus.log").open("w")
ime = subprocess.Popen(["ibus-daemon", "--replace", "--xim", "--panel=disable", "--config=disable"], stdout=ime_log, stderr=subprocess.STDOUT)
time.sleep(.7)
for name in ("status.json", "window", "command.json"):
    (out/name).unlink(missing_ok=True)
x = C.CDLL("libX11.so.6")
t = C.CDLL("libXtst.so.6")
x.XOpenDisplay.restype = C.c_void_p
display = x.XOpenDisplay(None)
for name, args in {
    "XSetInputFocus": [C.c_void_p, C.c_ulong, C.c_int, C.c_ulong],
    "XRaiseWindow": [C.c_void_p, C.c_ulong], "XFlush": [C.c_void_p],
    "XKeysymToKeycode": [C.c_void_p, C.c_ulong],
    "XDefaultRootWindow": [C.c_void_p],
    "XResizeWindow": [C.c_void_p, C.c_ulong, C.c_uint, C.c_uint],
    "XQueryTree": [C.c_void_p, C.c_ulong, C.POINTER(C.c_ulong), C.POINTER(C.c_ulong), C.POINTER(C.POINTER(C.c_ulong)), C.POINTER(C.c_uint)],
    "XTranslateCoordinates": [C.c_void_p, C.c_ulong, C.c_ulong, C.c_int, C.c_int, C.POINTER(C.c_int), C.POINTER(C.c_int), C.POINTER(C.c_ulong)],
}.items(): getattr(x, name).argtypes = args
x.XDefaultRootWindow.restype = C.c_ulong
x.XStringToKeysym.argtypes = [C.c_char_p]
x.XStringToKeysym.restype = C.c_ulong
x.XKeysymToKeycode.restype = C.c_uint
for name, args in {
    "XTestFakeKeyEvent": [C.c_void_p, C.c_uint, C.c_int, C.c_ulong],
    "XTestFakeButtonEvent": [C.c_void_p, C.c_uint, C.c_int, C.c_ulong],
    "XTestFakeMotionEvent": [C.c_void_p, C.c_int, C.c_int, C.c_int, C.c_ulong],
}.items(): getattr(t, name).argtypes = args

# Advertise the frame-ack protocol used by GNOME/Mutter. An embedded child is
# not managed by the WM, so it will never receive _NET_WM_FRAME_DRAWN. Plain
# Xvfb lacked this capability and previously hid the GTK frame-clock freeze.
x.XInternAtom.argtypes=[C.c_void_p,C.c_char_p,C.c_int]
x.XInternAtom.restype=C.c_ulong
x.XCreateSimpleWindow.argtypes=[C.c_void_p,C.c_ulong,C.c_int,C.c_int,C.c_uint,C.c_uint,C.c_uint,C.c_ulong,C.c_ulong]
x.XCreateSimpleWindow.restype=C.c_ulong
x.XChangeProperty.argtypes=[C.c_void_p,C.c_ulong,C.c_ulong,C.c_ulong,C.c_int,C.c_int,C.c_void_p,C.c_int]
def atom(name):return x.XInternAtom(display,name.encode(),False)
test_root=x.XDefaultRootWindow(display)
wm_check=x.XCreateSimpleWindow(display,test_root,0,0,1,1,0,0,0)
def property32(window,name,kind,values):
    data=(C.c_ulong*len(values))(*values)
    x.XChangeProperty(display,window,atom(name),atom(kind),32,0,data,len(values))
property32(test_root,"_NET_SUPPORTING_WM_CHECK","WINDOW",[wm_check])
property32(wm_check,"_NET_SUPPORTING_WM_CHECK","WINDOW",[wm_check])
property32(test_root,"_NET_SUPPORTED","ATOM",[atom("_NET_WM_FRAME_DRAWN")])
x.XFlush(display)

def pump(delay=.1):
    end = time.monotonic()+delay
    while time.monotonic() < end:
        while GLib.MainContext.default().pending(): GLib.MainContext.default().iteration(False)
        time.sleep(.005)

def status():
    try: return json.loads((out/"status.json").read_text())
    except (FileNotFoundError, json.JSONDecodeError): return {}

results = []
def check(name, predicate, timeout=8):
    end = time.monotonic()+timeout
    while time.monotonic()<end and not predicate(): pump(.03)
    ok = bool(predicate())
    results.append({"case": name, "pass": ok})
    print(name, ok, flush=True)
    if not ok:
        ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).save(out/"failure.png")
        with (out/"windows.txt").open("w") as tree:
            subprocess.run(["xwininfo","-root","-tree"],stdout=tree,stderr=subprocess.STDOUT)
        raise AssertionError(name+": "+repr(status())[:250])

def command(**packet):
    (out/"command.tmp").write_text(json.dumps(packet))
    (out/"command.tmp").replace(out/"command.json")
    pump(.2)

subprocess.run(["ibus", "engine", "xkb:us::eng"], check=True)
subprocess.run(["setxkbmap", "us"], check=True)
keys = {n:x.XKeysymToKeycode(display,x.XStringToKeysym(n.encode())) for n in
        list("abcdefghijklmnopqrstuvwxyz123")+["space","Shift_L","Control_L","Return","Escape","BackSpace","F10","Down","Up"]}
clipboard = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD)
def key(name, mods=()):
    for m in mods:t.XTestFakeKeyEvent(display,keys[m],True,0)
    t.XTestFakeKeyEvent(display,keys[name],True,0)
    t.XTestFakeKeyEvent(display,keys[name],False,0)
    for m in reversed(mods):t.XTestFakeKeyEvent(display,keys[m],False,0)
    x.XFlush(display);pump(.1)

def click(cx,cy,button=1):
    a,b,child=C.c_int(),C.c_int(),C.c_ulong()
    x.XTranslateCoordinates(display,window,x.XDefaultRootWindow(display),cx,cy,C.byref(a),C.byref(b),C.byref(child))
    t.XTestFakeMotionEvent(display,-1,a.value,b.value,0)
    t.XTestFakeButtonEvent(display,button,True,0);t.XTestFakeButtonEvent(display,button,False,0)
    x.XFlush(display);pump(.3)

def layout(name):
    subprocess.run(["ibus","engine","xkb:ir::fas" if name=="ir" else "xkb:us::eng"],check=True)
    subprocess.run(["setxkbmap",name],check=True)
    pump(.2)

def accessible(name):
    queue=[Atspi.get_desktop(0)]
    for _ in range(200):
        if not queue: return None
        item=queue.pop(0)
        try:
            if item.get_name()==name:return item
            queue.extend(item.get_child_at_index(i) for i in range(item.get_child_count()))
        except GLib.Error: pass
    return None

log=(out/"fixture.log").open("w")
process=subprocess.Popen([str(repo/"build/native-composer-tests"),str(out)],stdout=log,stderr=subprocess.STDOUT)
try:
    check("native GTK editor starts",lambda:status().get("native"))
    window=int((out/"window").read_text())
    root,parent,children,count=C.c_ulong(),C.c_ulong(),C.POINTER(C.c_ulong)(),C.c_uint()
    x.XQueryTree(display,window,C.byref(root),C.byref(parent),C.byref(children),C.byref(count))
    check("editor is an actual child of the chat window",lambda:count.value>0)
    check("system accessibility exposes the chat text control",lambda:accessible("Chat message") is not None)
    x.XRaiseWindow(display,window);x.XSetInputFocus(display,window,1,0);x.XFlush(display)
    click(850,190)
    bounds=accessible("Chat message").get_component_iface().get_extents(Atspi.CoordType.SCREEN)
    crop=(bounds.x+8,bounds.y+4,bounds.x+bounds.width-8,bounds.y+45)
    def pixels():return ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).crop(crop)
    def changed_pixels(before):
        histogram=ImageChops.difference(before,pixels()).convert("L").histogram()
        return sum(histogram[20:])
    empty=pixels();command(text="سلام فارسی و English 123")
    check("embedded editor paints text without compositor frame acknowledgements",lambda:changed_pixels(empty)>100)
    first=pixels();command(text="متن دوم با تصویر تازه / Second frame")
    check("subsequent edits repaint instead of freezing after the first frame",lambda:changed_pixels(first)>100)
    ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).save(out/"native-frame-sync.png")
    command(text="")
    layout("ir")
    for char in "sghl":key(char)
    check("type Persian using native system keyboard",lambda:status().get("text")=="سلام")
    click(65,45)
    check("first click returns from native input to chat controls",lambda:status().get("popup"))
    key("Escape")
    check("Escape closes the application popup",lambda:not status().get("popup"))
    click(850,190)
    key("a",("Control_L",));key("c",("Control_L",))
    check("Ctrl+A and Ctrl+C work while layout is Persian",lambda:clipboard.wait_for_text()=="سلام")
    large=("متن بلند با نیم‌فاصله و English 123\n"*2500)+"پایانِ کامل"
    clipboard.set_text(large,-1);pump()
    key("v",("Control_L",))
    check("native paste keeps every byte of a large Persian draft",lambda:status().get("text")==large,20)
    check("system accessibility can read the complete draft",lambda:accessible("Chat message").get_text_iface().get_text(0,-1)==large)
    key("a",("Control_L",));key("c",("Control_L",))
    check("native copy returns the entire large draft",lambda:clipboard.wait_for_text()==large)
    key("x",("Control_L",));check("Persian-layout cut",lambda:status().get("text")=="")
    key("z",("Control_L",));check("Persian-layout undo",lambda:status().get("text")==large)
    key("z",("Control_L","Shift_L"));check("Persian-layout redo",lambda:status().get("text")=="")
    command(text="سلام")
    key("Return",("Shift_L",));check("Shift+Enter adds a newline",lambda:status().get("text")=="سلام\n")
    before=status().get("send",0);key("Return")
    check("Enter requests Send once",lambda:status().get("send")==before+1)
    check("Enter does not append or truncate text",lambda:status().get("text")=="سلام\n")
    before=status().get("queue",0);key("Return",("Control_L",))
    check("Ctrl+Enter requests Queue once",lambda:status().get("queue")==before+1)
    layout("us");command(text="")
    before=status().get("send",0)
    key("u",("Control_L","Shift_L"))
    for char in "06cc":
        if char not in keys:keys[char]=x.XKeysymToKeycode(display,x.XStringToKeysym(char.encode()))
        key(char)
    key("Return")
    check("native IBus Unicode composition commits Persian",lambda:status().get("text")=="ی")
    check("IME confirmation never sends a message",lambda:status().get("send")==before)
    key("u",("Control_L","Shift_L"));key("1");key("2");key("Escape")
    check("native IBus cancellation preserves committed text",lambda:status().get("text")=="ی")
    layout("ir");key("a",("Control_L",))
    clipboard.set_text("چسباندن از منوی سیستم\nSystem menu",-1);pump()
    click(850,190,3)
    ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).save(out/"native-context-menu.png")
    check("native system menu exposes Paste",lambda:accessible("Paste") is not None)
    bounds=accessible("Paste").get_component_iface().get_extents(Atspi.CoordType.SCREEN)
    t.XTestFakeMotionEvent(display,-1,bounds.x+bounds.width//2,bounds.y+bounds.height//2,0)
    t.XTestFakeButtonEvent(display,1,True,0);t.XTestFakeButtonEvent(display,1,False,0)
    x.XFlush(display);pump(.3)
    check("native context menu pastes through the system clipboard",lambda:status().get("text")=="چسباندن از منوی سیستم\nSystem menu")
    before=status().get("text");click(65,45);key("s")
    check("clicking outside the editor releases keyboard focus",lambda:status().get("text")==before)
    check("chat buttons still open application popups",lambda:status().get("popup"))
    check("native editor hides while an application popup is open",lambda:(control:=accessible("Chat message")) is None or not control.get_state_set().contains(Atspi.StateType.SHOWING))
    key("Escape")
    check("native editor returns after closing the popup",lambda:(control:=accessible("Chat message")) is not None and control.get_state_set().contains(Atspi.StateType.SHOWING))
    command(text="/h");click(850,190);key("Down")
    check("native arrow keys navigate chat slash commands",lambda:status().get("slashSelection")==1)
    key("Return")
    check("native Enter completes the selected slash command",lambda:status().get("text")=="/history ")
    command(text="/h");key("Escape")
    check("native Escape dismisses slash commands without losing the draft",lambda:status().get("slashDismissed") and status().get("text")=="/h")
    command(text="سلام فارسی");click(850,190)
    native_text=accessible("Chat message").get_text_iface()
    first=native_text.get_character_extents(0,Atspi.CoordType.SCREEN)
    last=native_text.get_character_extents(3,Atspi.CoordType.SCREEN)
    start_x,end_x=first.x+first.width,last.x
    baseline=first.y+first.height//2
    t.XTestFakeMotionEvent(display,-1,start_x,baseline,0)
    t.XTestFakeButtonEvent(display,1,True,0);x.XFlush(display);pump(.1)
    for step in range(1,11):
        t.XTestFakeMotionEvent(display,-1,round(start_x+(end_x-start_x)*step/10),baseline,0)
        x.XFlush(display);pump(.02)
    t.XTestFakeButtonEvent(display,1,False,0);x.XFlush(display);pump(.1)
    key("c",("Control_L",))
    check("mouse drag selects and copies Persian text in logical order",lambda:clipboard.wait_for_text()=="سلام")
    command(text="متن تست")
    click(850,190);key("a",("Control_L",))
    ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).save(out/"native-selection.png")
    command(running=False)
    key("a",("Control_L",));key("c",("Control_L",))
    check("ended session still permits native copying",lambda:clipboard.wait_for_text()=="متن تست")
    key("s")
    check("ended session remains read-only",lambda:status().get("text")=="متن تست")
    command(running=True,text="پس از تغییر اندازه")
    x.XResizeWindow(display,window,850,650);x.XFlush(display);pump(.5);click(700,190)
    key("a",("Control_L",));key("c",("Control_L",))
    check("editor remains embedded and usable after resizing",lambda:clipboard.wait_for_text()=="پس از تغییر اندازه")
    command(text="")
    primary=Gtk.Clipboard.get(Gdk.SELECTION_PRIMARY);primary.set_text("انتخاب لینوکس",-1);pump()
    click(700,190,2)
    check("Linux primary selection pastes with the middle button",lambda:status().get("text")=="انتخاب لینوکس")
    command(composerHeight=123,text="")
    check("native editor shrinks to the normal chat input height",lambda:accessible("Chat message").get_component_iface().get_extents(Atspi.CoordType.SCREEN).height==64)
    bounds=accessible("Chat message").get_component_iface().get_extents(Atspi.CoordType.SCREEN)
    crop=(bounds.x+8,bounds.y+4,bounds.x+bounds.width-8,bounds.y+45)
    empty=pixels();command(text="کادر کوچک هم درست رسم می‌شود")
    check("compact chat input repaints Persian after resizing",lambda:changed_pixels(empty)>100)
    ImageGrab.grab(xdisplay=os.environ["DISPLAY"]).save(out/"native-compact.png")
    command(stop=True);process.wait(timeout=10)
    check("host and native editor close cleanly",lambda:process.returncode==0)
finally:
    if process.poll() is None:
        command(stop=True)
        try:process.wait(timeout=5)
        except subprocess.TimeoutExpired:process.terminate();process.wait(timeout=5)
    (out/"verification.json").write_text(json.dumps({"display":"isolated Xvfb with GNOME frame-sync capability","cases":results},ensure_ascii=False,indent=2))
    log.close()
    ime.terminate();ime.wait(timeout=5);ime_log.close()
