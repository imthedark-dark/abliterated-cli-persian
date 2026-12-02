# Windows Persian version

[Original application by braindeadpaster and contributors](https://github.com/braindeadpaster/abliterated.cli).
This derivative adds Persian support; it does not claim authorship of the original application.

## What is included

The Windows host uses Win32 and Direct3D 11, sharing the HarfBuzz, FriBidi and
FreeType rendering/editor implementation with Linux. Vazirmatn is loaded beside
the executable. Logical UTF-8 is preserved in editing, clipboard and messages.
Windows owns the native composition and candidate windows; ImGui positions them
at the shaped caret. Composition is canceled when focus moves to another input
or window. The SDL/X11 cancellation workaround is used only on Linux.

The original logo and multi-size Windows icon are preserved and included in the
Windows package; the icon is also embedded in the executable. Native DLLs, fonts
and their distributor-provided licenses are included. Extract the whole ZIP
before launching `abliterated.exe`; do not copy the EXE alone.

## Build from prebuilt packages

Install [MSYS2](https://www.msys2.org/) on Windows 10/11 x64 and open **UCRT64**.
Update it using its official instructions, then install binary packages:

```sh
pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-harfbuzz mingw-w64-ucrt-x86_64-fribidi mingw-w64-ucrt-x86_64-freetype mingw-w64-ucrt-x86_64-python
cmake -S . -B build-windows -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-windows --parallel 1
ctest --test-dir build-windows --output-on-failure
python scripts/package-windows.py build-windows "$(cygpath -m "$MINGW_PREFIX")"
```

Libraries are installed as binaries, not compiled from source. CMake is the
Windows build entry point. The Visual Studio solution delegates to the same
MSYS2/CMake toolchain; set `MSYS2_ROOT` if it is not installed in `C:\msys64`.
The resulting ZIP is `build-windows/abliterated-cli-persian-windows-x64.zip`.

## Verification boundary

The Windows workflow builds the real Win32/D3D11 application, tests shaping,
wrapping, visual cursor/selection movement, WM_CHAR UTF-16 input, clipboard,
IME lifecycle state, the embedded icon and D3D11 frame readback. It runs the
packaged dependencies from a Persian-named directory with MSYS2 removed from
PATH. Tests do not start agents, send messages, or operate a VPN.

Synthetic IME lifecycle tests do not prove an installed IME's candidate window,
physical keyboard behavior, accessibility, or every Windows version. Manual
verification should include Persian keyboard input, mixed English/Persian,
copy/paste, undo, selection, native composition/candidates, Enter-to-commit,
focus changes, and a folder name containing Persian characters. Menu labels
remain English. The package is unsigned.

## راهنمای فارسی

این نسخه از برنامهٔ اصلی ساخته‌شده توسط سازندهٔ معرفی‌شده در بالای صفحه مشتق
شده است. پشتیبانی از فارسی به نسخهٔ ویندوز اضافه شده و لوگو و آیکون اصلی حفظ
شده‌اند. تمام پوشهٔ فایل فشرده را استخراج کنید و سپس برنامه را اجرا کنید؛
فایل اجرایی به کتابخانه‌ها و فونت‌های همراه نیاز دارد.

موتور اتصال حروف و راست‌به‌چپ با لینوکس مشترک است، ولی ورود متن و پنجرهٔ
پیش‌نویس و پیشنهادها از امکانات بومی ویندوز استفاده می‌کنند. متن اصلی برای
کپی و ارسال حفظ می‌شود. منوهای برنامه همچنان انگلیسی‌اند.

آزمون خودکار رابط ویندوز با آزمون واقعی صفحه‌کلید و همهٔ روش‌های ورود متن یکی
نیست. نتیجهٔ ساخت و آزمون هر نسخه در بخش Actions مخزن و گزارش انتشار آن
قابل بررسی است. برای ساخت روی سیستم کم‌حافظه، از دستور تک‌پردازشی بالا استفاده کنید.
