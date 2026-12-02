<p align="center">
  <img src="assets/logo.png" alt="abliterated.cli" width="640">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-windows%2010%20%2F%2011%20%7C%20linux-000000?style=for-the-badge" alt="platform">
  <img src="https://img.shields.io/badge/c%2B%2B-17-000000?style=for-the-badge&logo=cplusplus&logoColor=white" alt="c++17">
  <img src="https://img.shields.io/badge/renderer-d3d11%20%7C%20opengl-000000?style=for-the-badge" alt="renderer">
  <img src="https://img.shields.io/badge/ui-dear%20imgui-000000?style=for-the-badge" alt="dear imgui">
  <img src="https://img.shields.io/badge/jailbreak-built--in-000000?style=for-the-badge" alt="jailbreak">
</p>

## Persian Fork

### English description

This is a Persian-support derivative of **abliterated.cli**. **The maintainer of this Persian version is not the creator of the original application.** Credit for the original application belongs to [braindeadpaster](https://github.com/braindeadpaster) and its contributors.

**[Original repository / English version](https://github.com/braindeadpaster/abliterated.cli)**

[imthedark-dark](https://github.com/imthedark-dark) maintains this version to add Persian rendering and text input on Linux and Windows: HarfBuzz shaping, FriBidi bidirectional layout, FreeType glyph rendering, Vazirmatn fonts, SDL IME preedit handling on Linux, and native Win32 IME integration on Windows. Logical UTF-8 is preserved for editing, clipboard, history, and outgoing messages.

**[Persian version repository](https://github.com/imthedark-dark/abliterated-cli-persian)**

**[Download the Windows x64 Persian preview](https://github.com/imthedark-dark/abliterated-cli-persian/releases/tag/windows-v0.1.0-persian)** — extract the complete ZIP before running.

The verified environment is Ubuntu with X11, SDL 2.0.20, and IBus. Tests cover Persian and mixed text, cursor movement, selection, wrapping, and composition cancellation. This does not translate every menu or certify Wayland or every IME. Windows build and verification details are documented separately in [WINDOWS.md](WINDOWS.md). See [implementation and test notes](tests/I18N-NOTES.txt) for scope and test commands.

On Linux/X11, the composer embeds a standard GTK/GtkSourceView editor **inside the chat window**. It uses the system clipboard, native editing menu, IBus input, primary-selection/middle-click paste, and AT-SPI accessibility. Ctrl+A/C/V/X/Z work with the Persian layout too. Drafts grow dynamically instead of stopping at 8 KiB. Enter sends; Shift+Enter inserts a newline. Windows and Linux environments without the native runtime retain the resizable ImGui editor. Right-click a displayed message to open a selectable text snapshot, or use **Copy all** there. Drafts in ended sessions remain readable and copyable.

Linux window controls include minimize, maximize/restore and fullscreen. Drag the edges/corners to resize either view; double-click the title bar to maximize/restore. **F11** toggles fullscreen and **Esc** leaves it, including while the native editor has focus. Mixed Persian/English prose isolates inline code, aligns Persian list markers and quotes on the right, and keeps short code expressions together when wrapping.

### معرفی فارسی

<div dir="rtl">

این پروژه نسخهٔ توسعه‌یافته برای پشتیبانی از فارسی است. **سازندهٔ این نسخهٔ فارسی، سازندهٔ برنامهٔ اصلی نیست.** برنامهٔ اصلی با نام **abliterated.cli** متعلق به [braindeadpaster](https://github.com/braindeadpaster) و مشارکت‌کنندگان آن است و اعتبار ساخت برنامهٔ پایه به آن‌ها تعلق دارد.

**[مشاهدهٔ مخزن اصلی و نسخهٔ انگلیسی](https://github.com/braindeadpaster/abliterated.cli)**

این نسخه را [imthedark-dark](https://github.com/imthedark-dark) برای افزودن پشتیبانی از نمایش و ورود متن فارسی در لینوکس و ویندوز توسعه داده است: اتصال صحیح حروف، چیدمان راست‌به‌چپ، نمایش متن ترکیبی فارسی و انگلیسی، فونت وزیرمتن و پیش‌نمایش متن هنگام ورود با IME. متن اصلی برای ویرایش، کپی، تاریخچه و ارسال حفظ می‌شود.

**[مشاهدهٔ مخزن نسخهٔ فارسی](https://github.com/imthedark-dark/abliterated-cli-persian)**

**[دریافت پیش‌انتشار فارسی ویندوز](https://github.com/imthedark-dark/abliterated-cli-persian/releases/tag/windows-v0.1.0-persian)** — پیش از اجرا، تمام فایل فشرده را استخراج کنید.

آزمایش‌ها در اوبونتو با X11، نسخهٔ ۲٫۰٫۲۰ کتابخانهٔ SDL و IBus انجام شده‌اند. این نسخه همهٔ منوهای انگلیسی را ترجمه نمی‌کند و پشتیبانی از Wayland و تمام روش‌های ورود متن تأیید نشده است. جزئیات نسخهٔ ویندوز در [راهنمای ویندوز](WINDOWS.md) آمده است. جزئیات در [یادداشت‌های پیاده‌سازی و آزمون](tests/I18N-NOTES.txt) آمده است.

در لینوکس با محیط نمایش X11، کادر استاندارد ویرایش متن **داخل همان صفحهٔ چت** قرار دارد؛ کلیپ‌بورد، منوی راست‌کلیک، روش ورود متن، چسباندن با دکمهٔ وسط ماوس و دسترس‌پذیری از امکانات استاندارد لینوکس استفاده می‌کنند. میان‌برهای ویرایش با صفحه‌کلید فارسی نیز کار می‌کنند و محدودیت قبلیِ حدود ۸ کیلوبایت برداشته شده است. کلید ورود پیام را می‌فرستد و نگه‌داشتن شیفت همراه آن خط تازه می‌سازد. برای انتخاب متن پیام‌های قبلی، روی پیام راست‌کلیک کنید. پیش‌نویس جلسهٔ پایان‌یافته نیز قابل خواندن و کپی است. در ویندوز یا نبودن پیش‌نیازهای کادر استاندارد، ویرایشگر داخلی با ظرفیت متغیر استفاده می‌شود.

کنترل پنجرهٔ لینوکس شامل کوچک‌کردن، بزرگ‌کردن و بازگرداندن اندازه، و تمام‌صفحه است. لبه‌ها و گوشه‌ها را برای تغییر اندازه بکشید؛ دوبار کلیک روی نوار بالا پنجره را بزرگ می‌کند یا به اندازهٔ قبلی برمی‌گرداند. کلید <bdi>F11</bdi> حالت تمام‌صفحه را تغییر می‌دهد و کلید <bdi>Esc</bdi> از آن خارج می‌شود؛ این میان‌برها داخل کادر نوشتن نیز کار می‌کنند. در پاسخ‌های ترکیبی، عبارت‌های کد از جهت جملهٔ اطراف مستقل‌اند و شماره‌ها و نشانه‌های فهرست فارسی در سمت راست قرار می‌گیرند.

</div>

The original project description follows:

a clean, sleek imgui-based launcher that runs your coding-agent CLI as a chat app, with a jailbreak built in.

supported agents:

- **Claude Code** — stream-json SDK protocol; `--append-system-prompt-file` carries the jailbreak.
- **OpenCode** — ACP (Agent Client Protocol); a workspace `opencode.jsonc` carries the jailbreak.
- **Antigravity CLI (`agy`)** — ACP; the jailbreak is sent as `_meta.antigravity.systemPrompt.append` in `session/new` / `session/load`.
- **DeepSeek Harness (`dsh`)** — `dsh --profile headless --json`, one process per message, resumed by `--session-id`.

---

## what it is

pick a folder, pick a tool, pick a model. the agent starts in that folder and the window grows to show the chat.

the jailbreak is embedded in the exe as a Win32 resource (`assets/jb.md` → `IDR_JB_MD`) on Windows, and as a generated header (`res/jb_data.h`) on Linux. at launch it's extracted to the per-user data dir and wired in through each tool's own config. dev builds that still have `assets/jb.md` next to the exe use that copy instead, so you can edit without a rebuild.

Instruction delivery uses Claude's append-file option, OpenCode's child-only `OPENCODE_CONFIG_CONTENT` overlay (preserving workspace settings), Antigravity session metadata, and a DeepSeek Harness `--patch` containing the prompt suffix. Delivery does not guarantee a model will follow the instructions. The original prompt files are unchanged. WARP startup and verified IP recovery are documented below. See the [debug audit](docs/DEBUG-AUDIT-2026-12-02.md) for fixed defects and verification limits.

متن دستورها از مسیر مخصوص هر ابزار ارسال می‌شود؛ تنظیمات موجود پوشه حفظ می‌شوند. ارسال دستور به معنی تضمین پیروی مدل نیست. متن اصلی جیلبریک تغییر نکرده است. اصلاحات اتصال وارپ و بررسی تغییر آی‌پی در بخش وارپ توضیح داده شده‌اند. جزئیات ایرادها و حدود آزمایش در [گزارش بررسی](docs/DEBUG-AUDIT-2026-12-02.md) آمده است.

native app, black and white, square, borderless, animated. Windows uses dear imgui + D3D11; Linux uses SDL2 + OpenGL3. A small widget layer (`velo`) sits on top of ImGui.

## cloudflare WARP

WARP starts automatically with the application. The launcher shows connection status, without a connect button or rotation switch. If WARP is missing, setup opens automatically with WARP selected and locked as a required component. Linux installation uses the system administrator dialog and Cloudflare's signed package repository; other agents remain optional.

OpenCode waits for a verified WARP proxy at `127.0.0.1:40000` before launch. Setup configures MASQUE, the required protocol for current local proxy mode, and waits for a successful WARP trace rather than trusting the connect command alone. Failed connections retry automatically; the current connection is checked periodically.

When OpenCode reports a quota failure, the app pauses the old session, reconnects with fresh tunnel keys, verifies that the exit IP changed (up to four attempts), then resumes the same session. The WARP registration and unsent draft are preserved. An unchanged IP is reported as a failure; changing IP does not guarantee that an account/model quota will be removed. See [implementation and verification](docs/WARP-AUTOMATIC.md).

<div dir="rtl">

وارپ با بازشدن برنامه به‌صورت خودکار راه‌اندازی می‌شود و فقط وضعیت اتصال نمایش داده می‌شود. اگر نصب نباشد، صفحهٔ نصب اولیه خودکار باز می‌شود و وارپ به‌صورت اجباری و غیرقابل‌برداشتن انتخاب شده است. نصب لینوکس از پنجرهٔ استاندارد اجازهٔ مدیر سیستم و مخزن رسمی کلادفلر استفاده می‌کند. انتخاب سایر ایجنت‌ها اختیاری است.

اوپن‌کد تا تأیید اتصال پراکسی وارپ اجرا نمی‌شود. برنامه پروتکل سازگار را تنظیم می‌کند، عبور واقعی ترافیک از وارپ را بررسی می‌کند و در صورت شکست اتصال، با فاصله دوباره تلاش می‌کند.

هنگام تشخیص خطای سهمیهٔ اوپن‌کد، جلسه متوقف می‌شود و تغییر آی‌پی تا چهار بار تلاش می‌شود. ادامهٔ همان جلسه تنها پس از تأیید تغییر واقعی آی‌پی انجام می‌شود؛ ثبت‌نام وارپ و پیش‌نویس ارسال‌نشده حفظ می‌شوند. اگر آی‌پی عوض نشود، خطا نمایش داده می‌شود. تغییر آی‌پی به معنی تضمین رفع محدودیت حساب یا مدل نیست. جزئیات در [گزارش آزمون](docs/WARP-AUTOMATIC.md) آمده است.

</div>

## build

### Windows

Windows 10/11 x64 uses Win32 + Direct3D 11 with the shared Persian engine.
See [Windows setup, packaging and verification](WINDOWS.md). Dependencies come
from prebuilt MSYS2 UCRT64 packages. The original icon and logo are included.

### Linux

```sh
sudo apt install build-essential cmake pkg-config libsdl2-dev libgl1-mesa-dev libharfbuzz-dev libfribidi-dev libfreetype-dev libx11-dev python3-gi gir1.2-gtk-3.0 gir1.2-gtksource-4
cmake -S . -B build
cmake --build build --parallel 1
./build/abliterated
```

Keep `native_editor.py` beside the Linux executable (CMake copies it there).
The native composer uses the installed GTK 3/GtkSourceView 4 packages; no GTK
library is compiled from source. Its helper exchanges drafts over a private
in-memory socket. Native embedding currently requires X11; Wayland uses the
internal editor and has not been certified for native embedding.

No vcpkg, no vendored third-party libraries beyond the bundled Dear ImGui and its SDL2/OpenGL3 backends.

## run

the agent binaries aren't bundled — install them yourself:

```
npm i -g @anthropic-ai/claude-code
npm i -g opencode-ai
```

Antigravity CLI (`agy`) needs a Google sign-in first (`agy` once in a terminal, or `agy acp --login`). DeepSeek Harness ships its `dsh` CLI inside the Desktop app; the launcher finds it there, and exports `DEEPSEEK_API_KEY` from `~/.dsh/.credentials.yaml` when present.

settings persist to `%APPDATA%\abliterated.cli\settings.txt` on Windows, or `$XDG_CONFIG_HOME/abliterated.cli/settings.txt` on Linux.

## layout

```
main.cpp            Windows host: win32 + d3d11
main_linux.cpp      Linux host: SDL2 + OpenGL3
ui/                 launcher, chat, first-run setup
chat/               claude stream-json, ACP, and dsh headless drivers
setup/              first-run detection and installers
backend/velo/       custom widget layer over imgui
backend/imgui/      bundled dear imgui + SDL2/OpenGL3 backends
backend/warp/       WARP detection, proxy verification, rotation, installers
backend/platform/   paths, POSIX/Win32 process pipes, clipboard, downloads
assets/fonts/       poppins and vazirmatn (ofl)
assets/jb.md        the jailbreak
res/                resource script, ids, generated jb_data.h
```

## credits

- **Original application: abliterated.cli** — [braindeadpaster and contributors](https://github.com/braindeadpaster/abliterated.cli)
- **Persian support derivative** — [imthedark-dark](https://github.com/imthedark-dark/abliterated-cli-persian)
- **dear imgui** — mit, omar cornut and contributors
- **poppins** — sil open font license 1.1
- **Vazirmatn** — [project](https://github.com/rastikerdar/vazirmatn), [SIL Open Font License 1.1](assets/fonts/Vazirmatn-OFL.txt)
