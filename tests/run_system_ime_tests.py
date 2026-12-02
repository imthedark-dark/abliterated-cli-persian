#!/usr/bin/env python3
"""Opt-in interactive X11/IBus test: briefly controls keyboard and restores state."""
import ctypes as C, pathlib, subprocess, time, os, json, sys, shlex
repo=pathlib.Path(__file__).resolve().parents[1]
root=pathlib.Path(sys.argv[1]).resolve()
root.mkdir(parents=True,exist_ok=True)
build=repo/'build'
flags=(build/'CMakeFiles/abliterated.dir/flags.make').read_text()
def flag(name):return shlex.split(next(line.split('=',1)[1] for line in flags.splitlines() if line.startswith(name+' =')))
link=shlex.split((build/'CMakeFiles/abliterated.dir/link.txt').read_text())
objects=[str(build/item) for item in link if item.endswith('.o') and not item.endswith('/main_linux.cpp.o')]
libs=[item for item in link if item.endswith('.so') or item=='-ldl']
sanitizer=[]; sources=[]
if os.environ.get('I18N_SANITIZE')=='1':
    sanitizer=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
    sources=[str(repo/'src/i18n_helper.cpp'),str(repo/'src/ime_sdl.cpp')]
    objects=[obj for obj in objects if not obj.endswith(('/src/i18n_helper.cpp.o','/src/ime_sdl.cpp.o'))]
subprocess.run(['c++','-std=c++17','-O0','-g',*sanitizer,*flag('CXX_DEFINES'),*flag('CXX_INCLUDES'),str(repo/'tests/system_ime_tests.cpp'),*sources,*objects,*libs,'-pthread','-o',str(build/'system-ime-tests')],cwd=repo,check=True)
x=C.CDLL('libX11.so.6'); t=C.CDLL('libXtst.so.6')
x.XOpenDisplay.restype=C.c_void_p
D=x.XOpenDisplay(None)
if not D:raise RuntimeError('This interactive test requires an X11 display')
for name,args in {'XGetInputFocus':[C.c_void_p,C.POINTER(C.c_ulong),C.POINTER(C.c_int)],'XSetInputFocus':[C.c_void_p,C.c_ulong,C.c_int,C.c_ulong],'XRaiseWindow':[C.c_void_p,C.c_ulong],'XFlush':[C.c_void_p],'XKeysymToKeycode':[C.c_void_p,C.c_ulong],'XTranslateCoordinates':[C.c_void_p,C.c_ulong,C.c_ulong,C.c_int,C.c_int,C.POINTER(C.c_int),C.POINTER(C.c_int),C.POINTER(C.c_ulong)],'XDefaultRootWindow':[C.c_void_p]}.items():getattr(x,name).argtypes=args
x.XDefaultRootWindow.restype=C.c_ulong
x.XStringToKeysym.argtypes=[C.c_char_p];x.XStringToKeysym.restype=C.c_ulong
x.XKeysymToKeycode.restype=C.c_uint
for n,a in {'XTestFakeKeyEvent':[C.c_void_p,C.c_uint,C.c_int,C.c_ulong],'XTestFakeButtonEvent':[C.c_void_p,C.c_uint,C.c_int,C.c_ulong],'XTestFakeMotionEvent':[C.c_void_p,C.c_int,C.c_int,C.c_int,C.c_ulong]}.items():getattr(t,n).argtypes=a
original=C.c_ulong();revert=C.c_int();x.XGetInputFocus(D,C.byref(original),C.byref(revert))
engine=subprocess.check_output(['ibus','engine'],text=True).strip()
subprocess.run(['xkbcomp','-xkb',os.environ['DISPLAY'],str(root/'original.xkb')],check=True,stderr=subprocess.DEVNULL)
keys={n:x.XKeysymToKeycode(D,x.XStringToKeysym(n.encode())) for n in list('abcdefghijklmnopqrstuvwxyz0123456789')+['comma','space','Shift_L','Control_L','Return','BackSpace','Left','Right','Escape']}
for n in ('window','stop','multi.txt','single.txt'):(root/n).unlink(missing_ok=True)
p=None; results=[]
def check(name,want,field='multi.txt',transform=None):
    end=time.monotonic()+3
    while time.monotonic()<end:
        actual=(root/field).read_text() if (root/field).exists() else ''
        if transform:actual=transform(actual)
        if actual==want:break
        time.sleep(.05)
    ok=actual==want;results.append({'case':name,'pass':ok,'expected':want,'actual':actual})
    print(name,ok,repr(actual),flush=True)
    if not ok:raise AssertionError(name)
def ensure():
    f=C.c_ulong();r=C.c_int();x.XGetInputFocus(D,C.byref(f),C.byref(r))
    if f.value!=win:raise RuntimeError('Keyboard focus moved; stopping to avoid typing elsewhere')
def key(n,mods=()):
    ensure()
    for m in mods:t.XTestFakeKeyEvent(D,keys[m],1,0)
    t.XTestFakeKeyEvent(D,keys[n],1,0);t.XTestFakeKeyEvent(D,keys[n],0,0)
    for m in reversed(mods):t.XTestFakeKeyEvent(D,keys[m],0,0)
    x.XFlush(D);time.sleep(.09)
def text(s):
    for n in s:key('space' if n==' ' else n)
def layout(name):
    subprocess.run(['ibus','engine','xkb:ir::fas' if name=='ir' else 'xkb:us::eng'],check=True)
    subprocess.run(['setxkbmap',name],check=True);time.sleep(.3)
def click(cx,cy):
    a=C.c_int();b=C.c_int();child=C.c_ulong()
    x.XTranslateCoordinates(D,win,x.XDefaultRootWindow(D),cx,cy,C.byref(a),C.byref(b),C.byref(child))
    t.XTestFakeMotionEvent(D,-1,a.value,b.value,0);t.XTestFakeButtonEvent(D,1,1,0);t.XTestFakeButtonEvent(D,1,0,0);x.XFlush(D);time.sleep(.3)
try:
    layout('us')
    # Keycodes must be resolved in US layout, even when the test starts in Persian.
    keys={n:x.XKeysymToKeycode(D,x.XStringToKeysym(n.encode())) for n in keys}
    if not all(keys.values()):raise RuntimeError('Unable to resolve test keyboard keys')
    log=open(root/'probe.log','w')
    p=subprocess.Popen([str(build/'system-ime-tests'),str(root)],stdout=log,stderr=subprocess.STDOUT,env=dict(os.environ,SDL_IM_MODULE='ibus'))
    end=time.monotonic()+10
    while not (root/'window').exists() and time.monotonic()<end:time.sleep(.05)
    win=int((root/'window').read_text());time.sleep(.5)
    x.XRaiseWindow(D,win);x.XSetInputFocus(D,win,1,0);x.XFlush(D);time.sleep(.3);click(820,120)
    layout('ir');text('sghl');check('Persian system keyboard','سلام')
    key('space');text('ld');key('space',('Shift_L',))
    key('v');key('comma');key('l');check('Persian ZWNJ','سلام می‌روم')
    key('space');text('123');check('Persian digits','سلام می‌روم ۱۲۳')
    layout('us');key('space');text('abc 123');check('Mixed keyboard layouts','سلام می‌روم ۱۲۳ abc 123')
    key('Return');layout('ir')
    text('nkdh');check('Multiline Persian','سلام می‌روم ۱۲۳ abc 123\nدنیا')
    layout('us');key('a',('Control_L',));key('c',('Control_L',));check('Real SDL clipboard logical Unicode','سلام می‌روم ۱۲۳ abc 123\nدنیا','clipboard.txt')
    click(820,345);key('v',('Control_L',));check('Paste into single line','سلام می‌روم ۱۲۳ abc 123 دنیا','single.txt')
    key('a',('Control_L',));key('BackSpace');check('Single line clear','','single.txt')
    key('u',('Control_L','Shift_L'));text('06cc')
    time.sleep(.3)
    from PIL import ImageGrab
    a=C.c_int();b=C.c_int();child=C.c_ulong()
    x.XTranslateCoordinates(D,win,x.XDefaultRootWindow(D),0,0,C.byref(a),C.byref(b),C.byref(child))
    ImageGrab.grab(bbox=(a.value,b.value,a.value+900,b.value+500)).save(root/'ime-preedit.png')
    check('Uncommitted IBus text stays outside buffer','','single.txt')
    key('Return');check('IBus Unicode composition commit','ی','single.txt')
    check('IME Enter confirms composition without submitting','0','submissions.txt')
    key('u',('Control_L','Shift_L'));text('200c');key('Return');check('IBus ZWNJ composition commit','ی‌','single.txt')
    key('u',('Control_L','Shift_L'));text('06af');key('Escape');check('Cancel IBus composition','ی‌','single.txt')
    click(820,345);key('u',('Control_L','Shift_L'));text('06ac');key('BackSpace');text('f');key('Return');check('Edit IBus composition before commit','ی‌گ','single.txt')
    key('z',('Control_L',));check('Native undo after IBus commit','ی‌','single.txt')
    key('z',('Control_L','Shift_L'));check('Native redo after IBus commit','ی‌گ','single.txt')
    key('BackSpace');check('Backspace on committed Persian','ی‌','single.txt')
    key('a',('Control_L',));key('c',('Control_L',));check('Copy committed IBus text','ی‌','clipboard.txt')
    key('a',('Control_L',));key('BackSpace');layout('ir');text('sghl');check('Type Persian after IME cancellation and undo','سلام','single.txt')
    key('Right');text('f');check('Visual RTL caret via X11','سلابم','single.txt')
    layout('us');key('u',('Control_L','Shift_L'));text('06cc');time.sleep(.3)
    ImageGrab.grab(bbox=(a.value,b.value,a.value+900,b.value+500)).save(root/'ime-rtl-preedit.png')
    check('RTL preedit does not change committed text','سلابم','single.txt')
    check('SDL preedit received for visible overlay','u06cc','preedit.txt')
    key('Escape');check('Cancel preedit in RTL editor','سلابم','single.txt')
    check('Canceled preview cleared','','preedit.txt')
    key('u',('Control_L','Shift_L'));text('06cc')
    check('Preedit before window focus loss','u06cc','preedit.txt')
    x.XSetInputFocus(D,x.XDefaultRootWindow(D),1,0);x.XFlush(D);time.sleep(.3)
    check('Window focus loss clears preview','','preedit.txt')
    x.XSetInputFocus(D,win,1,0);x.XFlush(D);time.sleep(.3)
    check('Window focus switch preserves logical text','سلابم','single.txt')
    key('u',('Control_L','Shift_L'));text('06cc')
    check('Preedit before changing input field','u06cc','preedit.txt')
    click(820,120)
    check('Changing input field cancels old preedit','','preedit.txt')
    text('x')
    check('New field receives only new typing after IME reset','سلام می‌روم ۱۲۳ abc 123\nدنیا',
          'multi.txt',lambda s:s.replace('x','',1) if s.count('x')==1 else '<missing new character>')
    check('Old input unchanged after IME focus reset','سلابم','single.txt')
    click(820,345);key('Return')
    check('Ordinary Enter still submits after IME reset','1','submissions.txt')
    check('Submit preserves logical Unicode','سلابم','single.txt')
finally:
    (root/'results.json').write_text(json.dumps(results,ensure_ascii=False,indent=2))
    (root/'stop').touch()
    if p:
        try:p.wait(timeout=5)
        except subprocess.TimeoutExpired:p.terminate();p.wait(timeout=5)
    subprocess.run(['ibus','engine',engine],check=True)
    subprocess.run(['xkbcomp',str(root/'original.xkb'),os.environ['DISPLAY']],stderr=subprocess.DEVNULL,check=True)
    x.XSetInputFocus(D,original.value,revert.value,0);x.XFlush(D)
    assert subprocess.check_output(['ibus','engine'],text=True).strip()==engine
    print('original_keyboard_and_focus_restored',flush=True)
if p.returncode:raise RuntimeError('Native probe exited with errors; inspect probe.log')
