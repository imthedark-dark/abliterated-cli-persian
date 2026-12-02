#!/usr/bin/env python3
"""Exercise the real SDL/GTK window on an X11 desktop with a window manager.
Only operates on an isolated fixture; never opens an agent or changes clipboard/layout.
Run: python3 tests/run_window_tests.py /absolute/evidence/directory
"""
import ctypes as C
import json
import os
from pathlib import Path
import subprocess
import sys
import time

root = Path(__file__).resolve().parents[1]
out = Path(sys.argv[1]).resolve()
out.mkdir(parents=True, exist_ok=True)
x = C.CDLL('libX11.so.6')
t = C.CDLL('libXtst.so.6')
x.XOpenDisplay.restype = C.c_void_p
d = x.XOpenDisplay(None)
if not d: raise RuntimeError('An X11 desktop with a window manager is required')
for name, args in {'XDefaultRootWindow':[C.c_void_p], 'XFlush':[C.c_void_p],
    'XSetInputFocus':[C.c_void_p,C.c_ulong,C.c_int,C.c_ulong],
    'XGetInputFocus':[C.c_void_p,C.POINTER(C.c_ulong),C.POINTER(C.c_int)],
    'XTranslateCoordinates':[C.c_void_p,C.c_ulong,C.c_ulong,C.c_int,C.c_int,C.POINTER(C.c_int),C.POINTER(C.c_int),C.POINTER(C.c_ulong)],
    'XKeysymToKeycode':[C.c_void_p,C.c_ulong], 'XInternAtom':[C.c_void_p,C.c_char_p,C.c_int]}.items():
    getattr(x,name).argtypes=args
x.XDefaultRootWindow.restype=C.c_ulong
x.XInternAtom.restype=C.c_ulong
for name,args in {'XTestFakeMotionEvent':[C.c_void_p,C.c_int,C.c_int,C.c_int,C.c_ulong],
    'XTestFakeButtonEvent':[C.c_void_p,C.c_uint,C.c_int,C.c_ulong],
    'XTestFakeKeyEvent':[C.c_void_p,C.c_uint,C.c_int,C.c_ulong]}.items():getattr(t,name).argtypes=args
class Data(C.Union): _fields_=[('l',C.c_long*5)]
class Client(C.Structure):
    _fields_=[('type',C.c_int),('serial',C.c_ulong),('send_event',C.c_int),('display',C.c_void_p),('window',C.c_ulong),('message_type',C.c_ulong),('format',C.c_int),('data',Data)]
class Event(C.Union): _fields_=[('client',Client),('pad',C.c_long*24)]
x.XSendEvent.argtypes=[C.c_void_p,C.c_ulong,C.c_int,C.c_long,C.POINTER(Event)]
rootwin=x.XDefaultRootWindow(d)
previous,revert=C.c_ulong(),C.c_int()
x.XGetInputFocus(d,C.byref(previous),C.byref(revert))
def activate(w):
    e=Event();e.client.type=33;e.client.display=d;e.client.window=w;e.client.message_type=x.XInternAtom(d,b'_NET_ACTIVE_WINDOW',False);e.client.format=32;e.client.data.l[0]=2
    x.XSendEvent(d,rootwin,False,(1<<20)|(1<<19),C.byref(e));x.XFlush(d)
def state(): return json.loads((out/'status.json').read_text())
def wait(test, timeout=6):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        try:
            s=state()
            if test(s):
                time.sleep(.5) # Let the desktop restore/maximize animation finish.
                return state()
        except (FileNotFoundError,json.JSONDecodeError):pass
        time.sleep(.05)
    raise AssertionError('Timed out; last state: '+str(state()))
def command(**kw):
    (out/'command.tmp').write_text(json.dumps(kw));(out/'command.tmp').replace(out/'command.json')
    time.sleep(.8)
def motion(px,py):
    a,b,c=C.c_int(),C.c_int(),C.c_ulong()
    x.XTranslateCoordinates(d,w,rootwin,px,py,C.byref(a),C.byref(b),C.byref(c))
    t.XTestFakeMotionEvent(d,-1,a.value,b.value,0);x.XFlush(d);time.sleep(.08)
def button(down):t.XTestFakeButtonEvent(d,1,down,0);x.XFlush(d);time.sleep(.08)
def click(px,py):motion(px,py);button(True);button(False)
def key(sym):
    k=x.XKeysymToKeycode(d,sym);t.XTestFakeKeyEvent(d,k,True,0);t.XTestFakeKeyEvent(d,k,False,0);x.XFlush(d);time.sleep(.8)
checks=[]
def check(ok,name):
    checks.append({'name':name,'passed':bool(ok)});print(name, 'PASS' if ok else 'FAIL',flush=True)
    if not ok:raise AssertionError(name+' '+str(state()))
proc=None
try:
    for name in ('window','status.json','command.json'):(out/name).unlink(missing_ok=True)
    log=(out/'fixture.log').open('w')
    proc=subprocess.Popen([str(root/'build/native-composer-tests'),str(out)],cwd=root,env={**os.environ,'ABLITERATED_WINDOW_TEST':'1'},stdout=log,stderr=log)
    wait(lambda s:s['native']);w=int((out/'window').read_text());activate(w);time.sleep(.5)
    command(width=1000,height=600,text='سلام؛ متن آزمایش English 123')
    original=state()['geometry']
    check(original[2:]==[1000,600],'OS resize remains stable across frames')
    # Actual titlebar hit targets (fullscreen, minimize, maximize, close).
    click(1000-60,20);s=wait(lambda s:s['flags']&128);time.sleep(.6)
    check(state()['geometry']==s['geometry'],'Maximized geometry not overwritten by render loop')
    maxsize=state()['geometry'][2:]
    click(maxsize[0]-60,20);wait(lambda s:not s['flags']&128)
    check(state()['geometry']==original,'Maximize button restores original position and size')
    click(1000-140,20);wait(lambda s:s['flags']&1)
    check(state()['geometry'][2:]!=original[2:],'Fullscreen button fills desktop')
    click(state()['geometry'][2]-140,20);wait(lambda s:not s['flags']&1)
    check(state()['geometry']==original,'Fullscreen button restores window')
    command(windowAction='maximize');wait(lambda s:s['flags']&128)
    command(windowAction='fullscreen');wait(lambda s:s['flags']&1)
    command(windowAction='fullscreen');wait(lambda s:(s['flags']&128) and not (s['flags']&1))
    check(state()['geometry'][2:]==maxsize,'Fullscreen returns to previously maximized window')
    command(windowAction='maximize');wait(lambda s:not s['flags']&128)
    # Double-click caption.
    click(400,20);click(400,20);wait(lambda s:s['flags']&128)
    check(True,'Caption double click maximizes')
    time.sleep(.5);click(400,20);click(400,20);wait(lambda s:not s['flags']&128)
    check(state()['geometry']==original,'Caption double click restores')
    # Native GTK focus must forward F11 and Esc without losing the draft.
    click(650,190);key(0xffc8);wait(lambda s:s['flags']&1)
    check(True,'F11 works with native editor focused')
    key(0xff1b);wait(lambda s:not s['flags']&1)
    check(state()['text']=='سلام؛ متن آزمایش English 123','Escape leaves fullscreen and preserves draft')
    click(state()['geometry'][2]-100,20);wait(lambda s:s['flags']&64)
    check(True,'Minimize button works')
    command(windowAction='restore');activate(w);wait(lambda s:not s['flags']&64)
    # Real WM edge drag, not SDL_SetWindowSize.
    before=state()['geometry'];motion(before[2]-2,before[3]-2);button(True)
    t.XTestFakeMotionEvent(d,-1,before[0]+before[2]+70,before[1]+before[3]+30,0);x.XFlush(d);time.sleep(.4);button(False);time.sleep(.8)
    check(state()['geometry'][2]>before[2],'Window manager handles corner resize')
    command(width=300,height=200)
    check(state()['geometry'][2]>=900 and state()['geometry'][3]>=560,'Minimum chat size keeps the controls accessible')
    before=state()['geometry'];motion(400,20);button(True)
    t.XTestFakeMotionEvent(d,-1,before[0]+430,before[1]+40,0);x.XFlush(d);time.sleep(.3);button(False);time.sleep(.5)
    check(state()['geometry'][:2]==[before[0]+30,before[1]+20],'Caption drag follows pointer without jumping')
    command(windowAction='launcher');check(state()['geometry'][2:]==[560,404],'Back restores launcher size')
    command(width=670,height=450);check(state()['geometry'][2:]==[670,450],'Launcher is resizable')
    command(windowAction='chat');check(state()['geometry'][2]>=900,'Returning to chat restores chat size within work area')
    check(state()['text']=='سلام؛ متن آزمایش English 123','Draft survives all window operations')
    from PIL import ImageGrab
    a,b,ww,hh=state()['geometry'];ImageGrab.grab().crop((a,b,a+ww,b+hh)).save(out/'window-final.png')
finally:
    (out/'results.json').write_text(json.dumps(checks,indent=2))
    if proc:
        if proc.poll() is None:command(stop=True)
        try:proc.wait(timeout=4)
        except subprocess.TimeoutExpired:proc.terminate();proc.wait(timeout=3)
    # The window manager automatically restores focus to the previous app.
