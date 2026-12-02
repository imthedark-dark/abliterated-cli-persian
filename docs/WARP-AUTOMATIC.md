# Automatic WARP connection

## English

The launcher now reports WARP status without a connection button or rotation toggle. Startup connects automatically, retries failed connections after a delay, and periodically verifies the proxy. A missing installation automatically opens setup, where WARP is selected, locked, and required before setup can finish. Other agents remain optional. Long setup lists scroll instead of covering their footer buttons.

The connection failure reproduced on this Linux machine was `Proxy mode only supports MASQUE`: the client was configured for WireGuard. The app now selects MASQUE, explicitly configures port 40000 and proxy mode, checks registration without replacing an existing account, and waits for both connected daemon status and a successful WARP trace. A command returning success alone cannot produce a connected indicator. Worker results are applied on the UI thread, and command output reads respect their timeout.

OpenCode cannot launch through an unverified/direct connection. A quota event waits for an in-progress status check, pauses the old agent, and rotates once. Rotation preserves registration and changes tunnel keys instead of calling `registration new` on an already registered client. It compares the actual exit IP before and after reconnecting, with at most four attempts. Only a verified change resumes the same session; failure remains visible. Drafts and attachments survive recovery.

Verification on 2026-12-03 (Asia/Tehran):

- Deterministic tests cover startup, required setup, retries, quota signals from stderr/new log bytes, proxy routing, changed/unchanged IPs, operation serialization, retained drafts and process timeouts. WARP, installation and agent operations are mocked in these tests.
- A separate **live** harness linked the production WARP/platform/session objects and actually connected through the local proxy, changed the exit IP, and verified that the proxy still worked afterwards. Only Cloudflare trace requests were made; no model-provider quota was consumed.
- Fresh OS installation was not performed because WARP was already installed. The Linux installer script was syntax-checked; authorization denial and required-setup behavior are covered without modifying OS packages.
- Deliberately exhausting a provider quota was not tested. A changed network IP cannot establish that an account- or model-based limit has been lifted.

Cloudflare documents the [MASQUE requirement for local proxy mode](https://developers.cloudflare.com/cloudflare-one/team-and-resources/devices/cloudflare-one-client/configure/modes/#local-proxy-mode) and the [signed Linux package source](https://pkg.cloudflareclient.com/).

## فارسی

<div dir="rtl">

دکمهٔ اتصال و کلید چرخش حذف شدند؛ وارپ با شروع برنامه خودکار وصل می‌شود و فقط وضعیت آن نمایش داده می‌شود. اگر نصب نباشد، صفحهٔ نصب خودکار باز می‌شود. وارپ در این صفحه اجباری است و انتخاب آن برداشته نمی‌شود؛ انتخاب سایر ایجنت‌ها اختیاری باقی مانده است.

علت وصل‌نشدن روی این دستگاه، ناسازگاری پروتکل وایرگارد با حالت پراکسی نسخهٔ فعلی وارپ بود. تنظیم پروتکل اصلاح شد و برنامه اکنون علاوه بر وضعیت سرویس، عبور واقعی ترافیک از وارپ را بررسی می‌کند. موفقیت ظاهری فرمان اتصال کافی نیست.

در خطای سهمیه، جلسهٔ قبلی متوقف می‌شود و تغییر واقعی آی‌پی بررسی می‌شود. تلاش‌ها محدود به چهار بار هستند؛ اگر آی‌پی تغییر نکند، برنامه موفقیت اعلام نمی‌کند. ثبت‌نام وارپ، پیش‌نویس و پیوست‌های ارسال‌نشده حفظ می‌شوند.

اتصال و تغییر آی‌پی با کد واقعی برنامه روی همین دستگاه موفق بودند و پراکسی پس از تغییر نیز کار کرد. برای این آزمایش هیچ درخواست مدل ارسال نشد. مسیر خطای سهمیه با دادهٔ آزمایشی بررسی شد؛ مصرف عمدی سقف واقعی مدل‌ها انجام نشد و رفع محدودیت‌های مبتنی بر حساب یا مدل تضمین نمی‌شود. چون وارپ از قبل نصب بود، حذف و نصب دوبارهٔ بستهٔ سیستم انجام نشد.

</div>
