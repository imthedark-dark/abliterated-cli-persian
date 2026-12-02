# Agent and Persian UI audit — 2026-12-02

## English

This audit covers the four application adapters (Claude, OpenCode, Antigravity,
DeepSeek Harness), their instruction delivery, process lifecycle and the modified
Persian UI. It does **not** certify every hosted model, a provider's availability,
or whether a model will comply with a jailbreak prompt.

| Defect | Correction |
| --- | --- |
| DeepSeek loaded `jb.md` but never sent it | Create a per-run launcher patch with a system-prompt suffix; pass it before headless arguments; remove it after shutdown. |
| Existing OpenCode workspace configuration skipped instruction installation; a new file pinned an unrelated model | Supply an instruction overlay only to the child environment; preserve project files and inherited inline instructions/model. |
| DeepSeek JSON errors and nonzero process exits were hidden | Display both protocol errors and process failure diagnostics. |
| DeepSeek accepted another task between steps or before process teardown; stopping could reopen the chat | Keep the whole turn busy, gate readiness until pipes drain, and preserve stopped state. |
| A shortened DeepSeek stream displaced its complete final answer | Replace the last text-producing step with the lossless final answer while preserving earlier steps. |
| DeepSeek claimed image attachments were sent despite its text-only transport | Reject unsupported images visibly and retain the draft/attachments in the composer. |
| Grouped ACP model choices were blank; category-based config IDs were ignored; failed changes left a false selection | Flatten advertised groups, retain actual config IDs and wait for accepted ACP configuration before changing the displayed selection. |
| Linux history timestamps always converted to zero | Use real UTC conversion on Linux; retain the Windows conversion. |
| A closed Linux agent input pipe could terminate the GUI; failed writes were silent | Handle SIGPIPE on the writing thread and report delivery failure with the message retained in chat. |
| Detached readers raced descriptor cleanup; old Linux agents could survive switching | Join owned readers after stopping the child, wait for both output streams and close all pipes on shutdown. New child pipes are close-on-exec. |
| Shell-sensitive executable paths/session IDs could expand or split on Linux | Quote literal arguments for the target platform. |
| Quoted YAML credentials/comments were parsed as part of a key | Match the exact key and parse plain, single-quoted and double-quoted values, excluding comments. |
| Missing working folders silently fell back to an unrelated inherited directory | Validate the selected folder and fail the child explicitly if changing directory fails. |
| A missing ACP session ID enabled a nonfunctional Send button | Keep the session unavailable and show the setup error. |
| Malformed trailing JSON was accepted; indented valid protocol messages were discarded | Require a complete JSON document and accept leading protocol whitespace. |
| Status animation could split a Persian UTF-8 character | Advance animation only across complete code points. |
| Model discovery closed stderr and could wait forever before its timeout started | Drain both pipes and bound the entire discovery operation; reject failed/expired results. |

### Verification

- `agent_protocols`: isolated executable fixtures impersonate all four agents,
  exercising actual process creation, pipe traffic, handshake, UTF-8 submission,
  instruction arguments/configuration, errors, continuation and shutdown.
- Shared shaping/input, actual composer callbacks and mixed-language prose tests.
- Native GTK/IBus/accessibility/clipboard regression tests on an isolated X11 desktop.
- Separate actual GNOME/X11 fixture for resize, maximize, fullscreen, restore,
  minimize, title dragging and draft retention. The user's running chat is not restarted.
- The same protocol suite is registered with CTest for Windows, including the
  existing Windows sanitizer workflow. CI results and exact counts are recorded
  separately for the tested commit; this document does not imply a pending run passed.

No test sends a task to a real provider, consumes model quota, rotates an IP,
modifies account settings or uses an API key. Mock transport coverage is not live
provider verification. The direct `dsh` executable was absent from the local PATH;
its actual installed-version behavior remains unverified. Image input and session
history browsing remain unsupported by this application's direct DSH adapter.
Antigravity metadata delivery is tested; acceptance of that extension by a live
agent is not established by the mock.

Preservation checks compare the original `assets/jb.md`, `res/jb_data.h`, WARP
sources, quota detection, quota rotation, rotation controls and proxy/header
configuration against the pre-audit commit `c47e8b9`. All must remain identical.

### Integration references

The DeepSeek patch ordering follows its [CLI reference](https://github.com/deepseek-ai/deepseek-harness/blob/master/apps/cli/reference/README.md).
Its suffix field follows the [system-prompt configuration](https://github.com/deepseek-ai/deepseek-harness/blob/master/packages/core/system-prompt/README.md).
The final-answer correction follows the [headless JSON event contract](https://github.com/deepseek-ai/deepseek-harness/blob/master/packages/bundle/headless/src/json-stream.ts).
OpenCode's additive inline instruction behavior is documented in its [configuration loader](https://github.com/anomalyco/opencode/blob/v1.2.27/packages/opencode/src/config/config.ts).
Actual CLI versions can differ; these references are implementation guidance, not a live-provider test.

## فارسی

بررسی شامل چهار مسیر اتصال برنامه، ارسال دستورهای جیلبریک، راه‌اندازی و توقف
مدل‌ها و قسمت‌های فارسی‌سازی‌شده است. موفقیت تست به معنی تضمین جواب‌دادن همهٔ
مدل‌های اینترنتی یا پذیرفتن جیلبریک نیست.

| ایراد | روش رفع |
| --- | --- |
| متن جیلبریک به دیپ‌سیک مستقیم نمی‌رسید | افزودن فایل تنظیمات مخصوص همان اجرا برای پیوست متن دستورها. |
| اوپن‌کد با تنظیمات قبلی، دستورها را جا می‌انداخت | افزودن دستورها فقط به محیط فرایند برنامه، بدون بازنویسی تنظیمات پوشه یا تحمیل مدل. |
| خطاهای دیپ‌سیک پنهان می‌ماندند | نمایش خطای پاسخ و خروج ناموفق فرایند. |
| امکان ارسال زودهنگام پیام و بازگشت ناخواستهٔ وضعیت آماده پس از توقف | اصلاح وضعیت مشغول، آماده و پایان فرایند. |
| پاسخ نهایی کامل پشت متن کوتاه‌شده گم می‌شد | جایگزینی متن مرحلهٔ آخر با پاسخ کامل نهایی. |
| تصویر واقعاً ارسال نمی‌شد ولی برنامه آن را ارسال‌شده نشان می‌داد | نمایش محدودیت و نگه‌داشتن تصویر و متن در کادر نوشتن. |
| فهرست بعضی مدل‌ها خالی بود یا انتخاب ردشده نمایش داده می‌شد | خواندن گروه‌های مدل، استفاده از شناسهٔ واقعی تنظیم و انتظار برای تأیید انتخاب. |
| دسته‌بندی تاریخچه در لینوکس اشتباه بود | محاسبهٔ صحیح زمان گفتگوها. |
| قطع ارتباط با مدل می‌توانست برنامه را ببندد | مدیریت قطع لولهٔ ارتباطی و نمایش خطای ارسال. |
| فرایند و نخ قدیمی درست بسته نمی‌شدند | توقف و جمع‌آوری فرایندها و بستن هماهنگ ارتباط‌ها. |
| مسیر فایل یا شناسهٔ نشست با فاصله و نویسه‌های خاص درست منتقل نمی‌شد | نقل‌قول‌گذاری صحیح آرگومان‌ها. |
| گیومه و توضیحات فایل کلید دیپ‌سیک وارد مقدار کلید می‌شدند | اصلاح خواندن مقدار، بدون نمایش یا ذخیرهٔ کلید واقعی در تست‌ها. |
| پوشهٔ نامعتبر ممکن بود به اجرای ابزار در محل دیگری منجر شود | بررسی پوشه و توقف روشن در صورت خطا. |
| نبودن شناسهٔ نشست، دکمهٔ ارسال بی‌اثر ایجاد می‌کرد | نمایش خطای راه‌اندازی و جلوگیری از آماده‌نمایی کاذب. |
| بعضی پیام‌های معتبر کنار گذاشته می‌شدند و بعضی داده‌های ناقص قبول می‌شدند | اصلاح پذیرش فاصلهٔ ابتدایی و بررسی کامل دادهٔ ورودی. |
| نمایش تدریجی وضعیت ممکن بود وسط حرف فارسی قطع شود | حفظ مرز کامل نویسه‌ها. |
| دریافت فهرست مدل‌ها ممکن بود بی‌انتها منتظر بماند | خواندن هم‌زمان دو خروجی و محدودکردن زمان کل عملیات. |

متن‌های اصلی جیلبریک و کد تشخیص سهمیه، چرخش آی‌پی و پراکسی با نسخهٔ قبل
مقایسه می‌شوند و تغییرشان جزو این اصلاحات نیست. تست‌ها از مدل‌های آزمایشی
محلی استفاده می‌کنند؛ هیچ پیام واقعی برای سرویس‌دهنده‌ها فرستاده نمی‌شود و
سهمیهٔ مدل‌ها مصرف نمی‌شود. نسخهٔ در حال اجرای کاربر برای حفظ گفتگو و پیش‌نویس
بسته نمی‌شود؛ استفاده از فایل اجرایی جدید به بازکردن دوبارهٔ برنامه نیاز دارد.
