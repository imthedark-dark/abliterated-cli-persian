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

The Windows workflow runs the **same shared editor and real chat UI suites as
Linux** on Direct3D 11, plus a native host fixture. The latter uses Windows
`SendInput` scan codes and pointer events for Persian Standard / English typing,
ZWNJ, digits, mixed text, visual movement/selection, native clipboard, undo/redo,
Delete/Backspace, focus changes and Enter. It temporarily focuses its own test
window; do not type or change the clipboard during local CTest runs.

A separate CLANG64 job builds the application and all tests with AddressSanitizer
and UndefinedBehaviorSanitizer. Prebuilt system dependencies are not instrumented.
The packaging test checks ZIP integrity and SHA256, repeats the suites from a
Persian-named directory with MSYS2 removed from PATH, and starts the real EXE for
five frames using an isolated profile. Original assets and the embedded icon are
checked. Tests do not send messages to agent services or change VPN settings.

**Unverified:** an installed composing IME's candidate window and end-to-end
commit/cancel, physical keyboard hardware, Windows 10/11 desktop differences,
accessibility and live agent/VPN services. Synthetic IME lifecycle tests are not
proof of those behaviors. Persian system keyboard entry is tested separately.
Menu labels remain English. The package is unsigned and distributed as a preview.

## راهنمای فارسی

این نسخه از برنامهٔ اصلی ساخته‌شده توسط سازندهٔ معرفی‌شده در بالای صفحه مشتق
شده است. پشتیبانی از فارسی به نسخهٔ ویندوز اضافه شده و لوگو و آیکون اصلی حفظ
شده‌اند. تمام پوشهٔ فایل فشرده را استخراج کنید و سپس برنامه را اجرا کنید؛
فایل اجرایی به کتابخانه‌ها و فونت‌های همراه نیاز دارد.

موتور اتصال حروف و راست‌به‌چپ با لینوکس مشترک است، ولی ورود متن و پنجرهٔ
پیش‌نویس و پیشنهادها از امکانات بومی ویندوز استفاده می‌کنند. متن اصلی برای
کپی و ارسال حفظ می‌شود. منوهای برنامه همچنان انگلیسی‌اند.

آزمون‌های مشترک ویرایش متن و رابط چت روی ویندوز هم اجرا می‌شوند. آزمون جداگانه،
رویدادهای صفحه‌کلید استاندارد فارسی و ماوس را از مسیر خود ویندوز وارد می‌کند.
ساخت با بررسی خطاهای حافظه، آزمون فایل فشرده در پوشه‌ای با نام فارسی و اجرای
پنج‌فریمی برنامهٔ واقعی نیز در فرایند ساخت قرار دارند. هنگام اجرای آزمون‌ها روی
رایانهٔ خودتان تایپ نکنید؛ آزمون برای مدتی پنجرهٔ خودش را فعال می‌کند.

پنجرهٔ پیشنهادهای یک موتور واقعی ورود ترکیبی متن، سخت‌افزار فیزیکی، تمام
نسخه‌های ویندوز، ابزارهای دسترس‌پذیری و سرویس زندهٔ مدل‌ها یا وی‌پی‌ان تأیید
نشده‌اند. آزمون پیام‌های شبیه‌سازی‌شده جای آزمون واقعی موتور ورود متن نیست.
بسته بدون امضای دیجیتال و به‌صورت پیش‌انتشار عرضه می‌شود. برای ساخت روی سیستم
کم‌حافظه، از دستور تک‌پردازشی بالا استفاده کنید.
