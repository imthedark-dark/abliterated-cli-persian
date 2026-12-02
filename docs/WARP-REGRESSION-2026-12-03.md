# Additional regression tests — 2026-12-03

## English

The additional fixtures reproduced 14 failing assertions before the fixes. They exposed these problems:

| Problem | Fix |
| --- | --- |
| Ordinary quota settings, informational messages and disk quota errors could initiate network recovery. | Detect explicit provider-limit phrases and error identifiers, and exclude disk quota lines. |
| An underscored provider error such as `rate_limit_exceeded` could be missed. | Recognize explicit structured error identifiers as well as human-readable failures. |
| A quota error split between log reads could disappear. | Preserve a bounded suffix of the incomplete line between reads. |
| A truncated log skipped its new first error. | Reset the cursor and partial line when the log becomes smaller. |
| Numeric-looking strings that were not IP addresses could verify a WARP trace. | Validate IPv4 and IPv6 with the operating system's address parser. |

Log files are read in small chunks instead of allocating their entire contents. Each read scans the current file snapshot, including its final error if the agent exits during that frame. Content replacement that does not reduce the file size is not detected by the truncation check.

The Linux suite now has **435 assertions** across five CTest suites: 32 WARP backend, 90 agent/process protocol, 153 text/input, 43 composer, 31 automatic WARP UI, and 86 prose checks. This adds **35 assertions** to the previous 400. The separate native GTK/IBus integration suite has **39 checks** covering Persian typing, large paste/copy, selection, shortcuts, IME composition/cancellation, accessibility, popups and resize.

Additional coverage includes transient proxy failure, disconnection after success, failure midway through rotation, 500 overlapping operation requests while a worker is blocked, queued prompt/attachment preservation, duplicate recovery frames, closed-output process timeouts and output larger than a pipe buffer. The WARP and agent suites were repeated 20 times each. AddressSanitizer and UndefinedBehaviorSanitizer were run on those two backend suites; this is not a claim that every GUI path was sanitized locally.

All provider, installer and WARP failures in these tests are simulated. No real provider requests, quota exhaustion, WARP reconnection or package installation were performed for this additional test pass. The earlier live connection/IP-rotation evidence is documented separately in [Automatic WARP connection](WARP-AUTOMATIC.md).

Reproduce with a built application and a dedicated test display:

```sh
cmake -S . -B build
cmake --build build --parallel 1
xvfb-run -a ctest --test-dir build --output-on-failure
ctest --test-dir build -R '^(warp_backend|agent_protocols)$' --repeat until-fail:20 --output-on-failure
python3 tests/run_i18n_tests.py build unused native
/usr/bin/python3 tests/run_native_composer_tests.py build/native-verification
```

## فارسی

<div dir="rtl">

آزمون‌های تازه پنج ایراد را آشکار کردند: واکنش اشتباه به پیام‌های عادی سهمیه یا پرشدن فضای دیسک، تشخیص‌ندادن بعضی شناسه‌های خطا، گم‌شدن خطایی که در چند بخش نوشته شده، نادیده‌گرفتن خطای ابتدای گزارش پس از کوتاه‌شدن فایل، و پذیرفتن نشانی نامعتبر به‌عنوان آی‌پی وارپ. برای هر مورد اصلاح و آزمون جلوگیری از تکرار اضافه شد.

تعداد بررسی‌های مجموعهٔ اصلی از ۴۰۰ به ۴۳۵ رسید. ۳۹ بررسی جداگانهٔ کادر بومی لینوکس نیز تایپ فارسی، پیست متن بلند، انتخاب و کپی، میان‌برها، ورودی ترکیبی، دسترس‌پذیری و تغییر اندازه را پوشش می‌دهند.

قطع اتصال، خطای میانهٔ بازیابی، ۵۰۰ درخواست هم‌پوشان، حفظ صف پیام‌ها و پیوست‌ها، جلوگیری از ادامهٔ دوبارهٔ یک جلسه، مهلت پایان پردازش و خروجی حجیم هم بررسی شدند. آزمون‌های وارپ و پردازش ایجنت‌ها هرکدام ۲۰ بار تکرار شدند و بررسی خطاهای حافظه نیز روی همین دو بخش انجام شد.

در این مرحله درخواست واقعی به مدل‌ها ارسال نشد، سهمیه مصرف نشد و اتصال سیستم یا بسته‌های نصب‌شده تغییر نکردند. خطاهای اتصال و سهمیه شبیه‌سازی شدند؛ نتیجهٔ اتصال واقعی مرحلهٔ قبل در گزارش جداگانه ثبت شده است. تشخیص کوتاه‌شدن گزارش، جایگزینی فایلی را که اندازه‌اش کم نشده پوشش نمی‌دهد.

</div>
