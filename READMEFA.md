# AnyEM (`gbe_fork-plus`)

**زیرساخت اجرای چندنفرهٔ آفلاین (LAN و VPN خصوصی) برای بازی‌های Steamworks، سرویس Epic Online Services (EOS)، پلتفرم PROS / Hydra5 و Xbox GDK روی ویندوز.**

پروژهٔ **AnyEM** یک انشعاب توسعه‌یافته و تخصصی از [GBE Fork](https://github.com/Detanup01/gbe_fork) (مبتنی بر [Goldberg Emulator](https://gitlab.com/Mr_Goldberg/goldberg_emulator)) است که با هدف حذف وابستگی به اینترنت عمومی و سرورهای ابری ناشران در شبکه‌های محلی (LAN) و شبکه‌های خصوصی مجازی (WireGuard، Tailscale، ZeroTier، Radmin VPN و غیره) طراحی شده است. هر بازیکن نسخهٔ مستقل بازی را روی سیستم خود اجرا می‌کند و شبیه‌ساز تمام مراحل احراز هویت آفلاین، بررسی مالکیت DLCها، کشف همتایان، لیست دوستان، لابی و Party، کدهای دعوت Cross-Play، بررسی‌های NAT/STUN/TURN و تبادل کلیدهای رمزنگاری جلسه را به‌صورت مستقیم بین همتایان شبکه مدیریت می‌کند.

[ماتریس قابلیت‌ها](#ماتریس-قابلیتها-و-زیرسیستمها) · [معماری فنی](#معماری-فنی-زیرسیستمها) · [پورت‌ها و فایل‌های مشترک](#پورتهای-شبکه-و-فایلهای-پیکربندی-مشترک) · [راهنمای بازی‌های Steam](#راهاندازی-بازیهای-steamworks) · [راهنمای Epic / EOS و SnowRunner](#راهاندازی-بازیهای-epic--eos-و-کوآپ-snowrunner-pros) · [ساخت از سورس](#ساخت-از-سورس-build) · [عیب‌یابی تخصصی](#عیبیابی-و-لاگهای-تشخیصی) · [English README](README.md)

---

## ماتریس قابلیت‌ها و زیرسیستم‌ها

| زیرسیستم | فایل‌های خروجی | دامنهٔ پوشش فنی |
| --- | --- | --- |
| **هستهٔ Steamworks** | `steam_api64.dll`، `steam_api.dll`، `steamclient(64).dll` | پیاده‌سازی کامل رابط‌های Steamworks (همگام با آخرین تغییرات upstream)، شبکهٔ همتابه‌همتای UDP/TCP مبتنی بر Protocol Buffers، لابی، دعوت‌نامه، Rich Presence، آمار، اچیومنت، DLC و اعمال قواعد شبکهٔ محلی روی Winsock در بیلد Experimental. |
| **Overlay داخل بازی ویندوز** | `experimental/<arch>/steam_api*.dll` | هوک گرافیکی `InGameOverlay` (پشتیبانی از DX9/DX10/DX11/DX12/OpenGL/Vulkan) با رابط `Dear ImGui` (`Shift+Tab`)، رندر بدون قفل از کش نمایشی، افزودن زندهٔ IPv4 و پورت UDP دوستان، کلید تغییر وضعیت کشف خودکار LAN در حین بازی، و **رابط کامل فارسی راست‌به‌چپ (RTL)** همراه با شکل‌دهی بافتی حروف فارسی. |
| **شبیه‌ساز استاندارد Epic Online Services (EOS)** | `EOSSDK-Win64-Shipping.dll`، `EOSSDK-Win32-Shipping.dll` | پوشش کامل **۶۴۵ تابع Flat C ABI** در هر دو معماری `x64` و `x86`؛ لاگین آفلاین `EOS_Auth` (پشتیبانی از نسخه‌های قدیمی و جدید `ApiVersion` و صدور توکن JWT امضاشده با HS256)، `EOS_Connect`، `EOS_UserInfo`، `EOS_Friends`، `EOS_Presence`، `EOS_Ecom` (مالکیت DLCها)، `EOS_Sessions`، `EOS_Lobby` و `EOS_P2P` روی کانال‌های رمزنگاری‌شدهٔ Monocypher. |
| **شبیه‌ساز PROS / Hydra5 + سرور STUN/TURN محلی** | `epic/x64/pros.sdk.x64.dll` | پوشش کامل **۴۴۸ اکسپورت با ترتیب Ordinal دقیق (`@1..@448`)** مطابق نسخهٔ `v5.17.507.0`؛ استخراج خودکار شناسهٔ اکانت از توکن JWT شبیه‌ساز EOS، پاسخ‌دهندهٔ دوپورتی **RFC-5389 STUN و RFC-5766 TURN** روی `127.0.0.1`، هوک هوشمند IAT تابع `getaddrinfo` برای رفع قفل `"No Internet"`، پل اختیاری **Mod Browser (`mod.io`)** (`SnowRunner.Parameters` + همگام‌سازی `authentication.json`)، و شبکهٔ P2P برای Presence، ساخت Party چهارنفره، **کد دعوت ۵ کاراکتری Cross-Play**، جلسات Matchmaking، تبادل آدرس‌های ICE و اشتراک کلیدهای ۱۶ بایتی شبکه (`HydraUserNetworkKey`) — تست و تأییدشده روی کوآپ **SnowRunner**. |
| **لانچرهای دسکتاپ یکپارچه** | `SteamEM_x64/x86.exe`، `EpicLAN_x64/x86.exe` | تحلیلگر هدر و جدول Import فایل‌های PE (`Steamworks`، `EOS`، `PROS / Hydra5`، `XGameRuntime`)، تزریق و جایگزینی خودکار DLLهای شبیه‌ساز با بکاپ‌گیری ایمن (`*.original.dll`)، خنثی‌سازی پروکسی‌لودرهای قدیمی (`winmm.dll`)، تولید خودکار آرگومان‌های `-EpicPortal`، پشتیبانی از `{endpoint}` برای سرورهای Direct IP و همگام‌سازی یکپارچهٔ لیست IP همتایان. |
| **شبیه‌ساز Xbox GDK Runtime** | `xbox_gdk/<arch>/XGameRuntime.dll` | پیاده‌سازی محلی APIهای پایهٔ `XGameRuntime` شامل `XGameRuntimeInitialize`، صف‌های ناهمگام `XAsyncBlock`، `XUser`، `XPackage`، `XStore`، `XGameSave` و `XGameUi` برای راه‌اندازی آفلاین عناوین GDK. |

---

## معماری فنی زیرسیستم‌ها

### ۱. لایهٔ شبکهٔ Steamworks و کشف مستقیم همتا روی VPN (`dll/`، `overlay_experimental/`)

در بسیاری از شبکه‌های VPN مسیریابی‌شده (L3 Routed Tunnels)، بسته‌های Broadcast زیرشبکه عبور داده نمی‌شوند. به همین دلیل AnyEM کشف همتا را به دو مسیر مستقل تفکیک کرده است:

1. **کشف مستقیم Unicast با UDP (پیش‌فرض فعال):** شبیه‌ساز فهرست مقاصد ذخیره‌شده در `%APPDATA%\AnyEM\custom_broadcasts.txt` را (که بین لانچر و پنل `Shift+Tab` مشترک است و تغییراتش در لحظه خوانده می‌شود) از طریق جدول مسیریابی سیستم‌عامل هدف قرار می‌دهد. هر همتا با ارسال `SteamID`، `AppID` و پورت TCP اختصاصی خود پاسخ می‌دهد.
2. **کشف خودکار Broadcast شبکهٔ محلی (قابل تغییر حین اجرا):** در ابتدای اجرای بازی غیرفعال است تا ترافیک VPN ایزوله بماند و کاربر می‌تواند هر زمان از تب **شبکه (Network)** در Overlay آن را روشن یا خاموش کند، بدون آنکه اتصال‌های فعال قطع شوند.
3. **رندر غیرمسدودکننده و موتور فارسی‌ساز Overlay:** در [steam_overlay.cpp](overlay_experimental/steam_overlay.cpp)، هنگام قفل بودن Mutex اصلی کالبک‌های Steam، پنل از آخرین تصویر کش‌شدهٔ وضعیت دوستان و شبکه رسم می‌شود تا افت فریم ایجاد نشود. ماژول [persian_shaper.hpp](overlay_experimental/overlay/persian_shaper.hpp) اتصال حروف فارسی/عربی و چیدمان راست‌به‌چپ ویجت‌ها را انجام می‌دهد و هم‌زمان رشته‌های فنی مانند `IPv4:Port` را به‌صورت چپ‌به‌راست نمایش می‌دهد.

[پیاده‌سازی شبکه](dll/network.cpp) · [قالب پیام‌های Protobuf](dll/net.proto) · [منطق لابی](dll/steam_matchmaking.cpp) · [سورس Overlay](overlay_experimental/steam_overlay.cpp) · [موتور شکل‌دهی فارسی](overlay_experimental/overlay/persian_shaper.hpp)

---

### ۲. شبیه‌ساز استاندارد Epic Online Services (`eos_emu/`)

کتابخانه‌های `EOSSDK-Win64-Shipping.dll` و `EOSSDK-Win32-Shipping.dll` مستقیماً جایگزین DLL رسمی اپیک در پوشهٔ بازی می‌شوند و نیازی به نصب Epic Games Launcher یا اتصال اینترنت ندارند:

- **سازگاری پس‌رو با `ApiVersion`های مختلف:** ساختارهای ورودی در نسخه‌های قدیمی و جدید SDK اپیک طول متفاوتی دارند (مانند `EOS_Auth_LoginOptions` نسخهٔ ۲ و `EOS_Auth_Credentials` نسخهٔ ۳ در بازی‌های قدیمی‌تر در برابر نسخه‌های جدید). لایهٔ C ABI تمام فیلدها را دقیقاً بر اساس `ApiVersion` اعلام‌شده توسط بازی می‌خواند تا خطای دسترسی به حافظه یا `EOS_InvalidParameters` رخ ندهد.
- **لاگین آفلاین و صدور توکن JWT استاندارد (HS256):** تابع `EOS_Auth_Login` هر نوع اعتبارنامهٔ ورودی (از جمله آرگومان‌های `-EpicPortal` و `-AUTH_TYPE=exchangecode`) را به‌صورت آفلاین پذیرفته و شناسه‌های پایدار ۳۲ کاراکتری هگزادسیمال (`EOS_EpicAccountId` و `EOS_ProductUserId`) تولید می‌کند. تابع `EOS_Auth_CopyUserAuthToken` یک توکن واقعی JWT امضاشده با HMAC-SHA256 حاوی `"sub":"<32_hex_eaid>"` صادر می‌کند که هم بین همتایان شبکه قابل راستی‌آزمایی است و هم توسط سرویس‌های جانبی مثل PROS پذیرفته می‌شود.
- **کانال‌های همتابه‌همتای رمزنگاری‌شده:** کشف همتایان روی پورت‌های UDP `55789..55798` انجام شده و ارتباط بین بازیکنان با رمزنگاری احرازهویت‌شدهٔ Monocypher (`X25519`، `ChaCha20-Poly1305` و `BLAKE2b`) برای همگام‌سازی لیست دوستان، وضعیت آنلاین (`Presence`)، لابی‌ها، سشن‌ها و ترافیک `EOS_P2P` برقرار می‌شود.

[هستهٔ پلتفرم EOS](eos_emu/src/core/platform.cpp) · [احراز هویت و JWT](eos_emu/src/interfaces/auth.cpp) · [مسیریاب پیام شبکه](eos_emu/src/net/message_router.cpp) · [ردیاب تماس‌های JSONL](eos_emu/src/core/tracer.cpp)

---

### ۳. شبیه‌ساز PROS / Hydra5 و سرور محلی STUN/TURN (`pros_emu/`)

بازی‌های مبتنی بر موتور Saber / Swarm (مانند **SnowRunner**) علاوه‌بر `EOSSDK`، از کتابخانهٔ **Prism Ray Online Services (`pros.sdk.x64.dll`)** برای مدیریت حساب، دریافت پیکربندی سرور، Presence، سیستم Party، کد دعوت Cross-Play و Matchmaking استفاده می‌کنند و پیش از فعال کردن دکمهٔ Co-op، تست اتصال UDP به سرورهای ابری STUN/TURN انجام می‌دهند. در شبکهٔ بدون اینترنت، شکست هر یک از این دو بخش باعث قفل شدن بخش چندنفره با پیام `"No Internet"` می‌شود. ماژول `pros_emu` هر دو لایه را داخل `pros.sdk.x64.dll` حل کرده است:

```
+-----------------------------------------------------------------------------+
|                        فرآیند بازی (مانند SnowRunner.exe)                    |
|                                                                             |
|  ۱. EOS_Auth_Login -> دریافت توکن HS256 JWT از EOSSDK (حاوی sub=<eaid>)    |
|           |                                                                 |
|           v                                                                 |
|  ۲. prosdk_user_connect_epic_online_services(auth, jwt)                     |
|     - استخراج خودکار فیلد "sub" و پیوند قطعی EOS ID <-> pros_<16hex>        |
|     - گذار استاندارد وضعیت: Offline (0) -> Connecting (1) -> Connected (2)  |
|     - تحویل وضعیت اکانت لینک‌شده (state=2, link_state=2) و لایهٔ پیکربندی   |
|           |                                                                 |
|           +---> ۳. هوک هوشمند PE IAT روی WS2_32.dll!getaddrinfo             |
|           |        - هدایت دامنه‌های STUN/TURN ابری به 127.0.0.1:<port>     |
|           |        - عبور دست‌نخوردهٔ آدرس‌های عددی IPv4 بازیکنان شبکه       |
|           |        - پاسخ‌دهندهٔ دوپورتی RFC-5389/5766 با تشخیص خودکار       |
|           |          بهترین IP کارت شبکهٔ LAN/VPN در XOR-MAPPED-ADDRESS     |
|           |                                                                 |
|           +---> ۴. شبکهٔ همتابه‌همتای PROS P2P (پورت‌های UDP 55790..55793)  |
|                    - همگام‌سازی Presence، گروه ۴نفره (Party) و دعوت‌نامه‌ها  |
|                    - تولید و پذیرش کد ۵ کاراکتری Cross-Play Join Code       |
|                    - همگام‌سازی سشن Matchmaking، کاندیداهای ICE و تولید     |
|                      کلیدهای ۱۶ بایتی مشترک رمزنگاری (HydraUserNetworkKey)  |
+-----------------------------------------------------------------------------+
```

- **تطابق ۱۰۰٪ باینری با ABI نسخهٔ `v5.17.507.0`:** اندازه، آفست فیلدها، قوانین آزادسازی حافظهٔ Heap و امضای رجیستری تمام callbackها (`ProsdkAccountStatus` با اندازهٔ `0x50`، `Hydra5PartySettingsInput` با اندازهٔ `0x28` و فیلد بولین `is_joinable` در آفست `+0x10`، `Hydra5PartyCreateParams` با اندازهٔ `0x38`، `Hydra5PartyStatus` با اندازهٔ `0x50`، `Hydra5SessionMember` با اندازهٔ `0x80` و `Hydra5MatchmakeSessionStatus` با اندازهٔ `0xA0`) دقیقاً منطبق بر باینری اصلی پیاده‌سازی شده‌اند.
- **پاسخ‌دهندهٔ محلی RFC-5389 STUN و RFC-5766 TURN ([stun_local.cpp](pros_emu/src/stun_local.cpp)):** با پیمایش کارت‌های شبکهٔ فعال ویندوز (`GetAdaptersAddresses`) بهترین IPv4 فیزیکی LAN یا تانل VPN را شناسایی کرده و به بسته‌های `Binding Request`، `Allocate`، `Refresh`، `CreatePermission` و `ChannelBind` همراه با امضای `MESSAGE-INTEGRITY` (HMAC-SHA1) و `FINGERPRINT` استاندارد (CRC-32 XOR `0x5354554E`) پاسخ می‌دهد.

[تعاریف ساختارهای باینری PROS](pros_emu/src/pros_types.h) · [موتور اجرایی PROS/Hydra5](pros_emu/src/pros_runtime.cpp) · [شبکهٔ P2P همتایان PROS](pros_emu/src/pros_p2p.cpp) · [سرور STUN/TURN محلی و هوک Winsock](pros_emu/src/stun_local.cpp) · [جدول ۴۴۸ اکسپورت](pros_emu/src/pros_exports.def)

---

### ۴. لانچرهای هوشمند `AnyEM` و `EpicLAN` (`tools/steamem_launcher/win/`)

هر دو لانچر از یک موتور مشترک بازرسی PE و مدیریت همتایان استفاده می‌کنند:

- **تشخیص خودکار پلتفرم و معماری:** با تحلیل هدر PE (`x64` یا `x86`) و جدول Import فایل اجرایی بازی، وابستگی به `Steamworks`، `EOSSDK`، `PROS / Hydra5` و `XGameRuntime` را شناسایی می‌کند.
- **تزریق خودکار و ایمن DLLها در `EpicLAN`:** هنگام اجرای بازی‌های Epic/PROS، لانچر به‌صورت خودکار از DLLهای اصلی بازی نسخهٔ پشتیبان با پسوند `*.original.dll` تهیه می‌کند، لودرهای پروکسی قدیمی و ناسازگار (مانند `winmm.dll` مربوط به کرک‌های آنلاین قدیمی) را به `winmm.dll.onlinefix_bak` تغییر نام می‌دهد، آخرین بیلد `EOSSDK` و `pros.sdk.x64.dll` را در کنار فایل اجرایی بازی قرار می‌دهد و آرگومان‌های استاندارد `-EpicPortal -AUTH_TYPE=exchangecode -epicusername=... -epicuserid=...` را تزریق می‌کند.
- **همگام‌سازی یکپارچهٔ لیست همتایان (Peers):** با افزودن IP شبکهٔ خصوصی دوستتان در لانچر `EpicLAN` (فیلد پورت اختیاری است و پیش‌فرض روی `55789` تنظیم می‌شود)، آدرس همتا هم‌زمان در تمام فایل‌های مشترک `%APPDATA%\SteamEM\` ثبت می‌گردد تا هر سه لایهٔ `Steamworks`، `EOSSDK` و `PROS` بدون نیاز به تنظیم تکراری به هم متصل شوند.

[کد رابط کاربری لانچر](tools/steamem_launcher/win/launcher.cpp) · [بازرسی PE و تزریق خودکار DLL](tools/steamem_launcher/win/game_launch.cpp) · [پارسر مشترک Endpointها](helpers/common_helpers/peer_endpoints.hpp)

---

## پورت‌های شبکه و فایل‌های پیکربندی مشترک

در اولین اجرای هر بازی، دسترسی شبکه را در **Windows Defender Firewall** برای هر دو پروفایل **Private** و **Public** مجاز (Allow) کنید (بسیاری از کارت‌های شبکهٔ مجازی VPN در ویندوز در دستهٔ Unidentified / Public قرار می‌گیرند).

| پروتکل و پورت | زیرسیستم | کاربرد فنی |
| --- | --- | --- |
| `UDP 47584` (پیش‌فرض) | Steamworks (`dll/`) | اعلان کشف همتایان، سیگنالینگ لابی و پیام‌های سریع شبکهٔ SteamEM |
| `TCP <پورت پویا>` | Steamworks (`dll/`) | کانال پایدار انتقال پیام‌های لابی، تیکت‌ها و جریان‌های دادهٔ Steamworks |
| `UDP 55789..55798` | EOS (`eos_emu/`) | کشف همتایان اپیک، کانال امن Monocypher، لیست دوستان، Presence، لابی و P2P |
| `UDP 55790..55793` | PROS (`pros_emu/`) | همگام‌سازی همتابه‌همتای Hydra5 (Presence، Party، کد ۵ حرفی، دعوت‌نامه و سشن کوآپ؛ ۴ پورت برای پشتیبانی از اجرای هم‌زمان تا ۴ نمونه روی یک سیستم) |
| `UDP 127.0.0.1:<پویا>` | STUN/TURN محلی (`pros_emu/`) | پاسخ‌دهندهٔ داخلی Loopback برای عبور آفلاین از تست‌های NAT/ICE موتور بازی |

**مسیر فایل‌های پیکربندی کاربر در ویندوز (`%APPDATA%\SteamEM\`):**

- `account_name.txt` — نام نمایشی بازیکن (مشترک بین لانچر، `EOSSDK` و `pros.sdk.x64.dll`).
- `custom_broadcasts.txt` — فهرست IP/پورت همتایان برای ارسال مستقیم Unicast روی VPN (خوانده‌شده در لحظه توسط Steamworks، EOS و PROS).
- `eos_peers.txt` و `epic_lan_endpoints.txt` — مقاصد ذخیره‌شدهٔ همتایان و سرورهای `EpicLAN`.
- `modio.ini` — اعتبارنامه‌های اختیاری `mod.io` کاربر (`api_key` و `access_token`) برای فعال‌سازی **Mod Browser** داخل بازی SnowRunner.

---

## راه‌اندازی بازی‌های Steamworks

1. **تطابق نسخه و معماری:** مطمئن شوید نسخهٔ بازی روی تمام سیستم‌ها یکسان است. برای داشتن پنل داخل بازی (`Shift+Tab`) از خروجی پوشهٔ `experimental/x64/steam_api64.dll` (برای بازی‌های ۶۴ بیتی) یا `experimental/x86/steam_api.dll` (برای بازی‌های ۳۲ بیتی) استفاده کنید.
2. **استخراج رابط‌ها (`steam_interfaces.txt`):** از DLL اصلی بازی بکاپ بگیرید. ابزار `generate_interfaces_x64.exe` (یا `_x86.exe`) را روی **DLL اصلی بازی** اجرا کنید و فایل تولیدشدهٔ `steam_interfaces.txt` را در پوشهٔ `steam_settings/` در کنار DLL بازی قرار دهید. سپس DLL شبیه‌ساز را جایگزین DLL اصلی کنید و در صورت نیاز شناسهٔ بازی را در `steam_settings/steam_appid.txt` بنویسید. ([راهنمای ابزار استخراج رابط‌ها](post_build/README.generate_interfaces.md) · [نمونهٔ فایل‌های تنظیمات](post_build/steam_settings.EXAMPLE/))
3. **فعال‌سازی Overlay و زبان فارسی:**
   در فایل `steam_settings/configs.overlay.ini` بنویسید:
   ```ini
   [overlay::general]
   enable_experimental_overlay=1
   ```
   و در فایل `steam_settings/configs.user.ini` برای هر بازیکن یک نام و شناسهٔ مستقل تنظیم کنید (برای فارسی شدن پنل، مقدار `language=persian` را قرار دهید):
   ```ini
   [user::general]
   account_name=PlayerOne
   language=persian
   ```
4. **اتصال به دوستان:** پس از اتصال به LAN یا VPN، وارد بازی شوید، کلید `Shift+Tab` را بزنید، در تب **شبکه (Network)** آدرس IPv4 دوستتان را وارد کنید (پورت پیش‌فرض `47584` است) و روی **پیدا کردن دوست** کلیک کنید. سپس از منوی چندنفرهٔ داخل خود بازی لابی بسازید یا به لابی دوستتان بپیوندید.

![پیش‌نمایش پنل داخل بازی SteamEM در ویندوز](overlay-preview.png)

---

## راه‌اندازی بازی‌های Epic / EOS و کوآپ SnowRunner (PROS)

### الف) اجرای خودکار از طریق لانچر `EpicLAN` (روش پیشنهادی)

1. فایل `build/win/vs2026/release/epic/EpicLAN_x64.exe` را روی هر سیستم اجرا کنید.
2. برای هر بازیکن یک **نام کاربری (Display Name) متفاوت** در لانچر تنظیم کنید (شناسه‌های شبکهٔ `EOS_EpicAccountId` و `PROS ID` به‌صورت قطعی از نام دستگاه و نام کاربری مشتق می‌شوند و نباید بین دو بازیکن یکسان باشند).
3. **در شبکهٔ LAN محلی:** نیازی به وارد کردن هیچ IP نیست.
   **در شبکهٔ VPN (مانند Radmin VPN، ZeroTier، Tailscale یا WireGuard):** در بخش **Peers** لانچر، آدرس IPv4 شبکهٔ خصوصی دوستتان را اضافه کنید (فیلد پورت را می‌توانید خالی بگذارید تا پیش‌فرض `55789` لحاظ شود).
4. فایل اجرایی بازی (مثلاً `C:\Games\SnowRunner\Sources\Bin\SnowRunner.exe`) را به لیست اضافه کرده و روی **Launch** کلیک کنید. لانچر به‌صورت خودکار بکاپ فایل‌های اصلی، کپی `EOSSDK` و `pros.sdk.x64.dll`، خنثی‌سازی پروکسی‌های مزاحم و ارسال آرگومان‌های `-EpicPortal` را انجام می‌دهد.

### ب) نحوهٔ اتصال به دوستان داخل بازی SnowRunner

> **نکته دربارهٔ کادر PROS سمت راست منوی اصلی:** کادر کوچک **PROS** در سمت راست منوی اصلی بازی (کلید `P`) در نسخهٔ اورجینال هم صرفاً مخصوص انتقال ابری فایل سیو تک‌نفره بین کنسول‌ها از طریق سایت `prismray.io` و QR Code است و هیچ ارتباطی با آنلاین بودن یا Co-op ندارد. تمام بخش چندنفره از گزینهٔ **`START CO-OP`** در منوی سمت چپ انجام می‌شود.

1. از منوی **`SETTINGS -> GAME`** مطمئن شوید گزینهٔ **`Crossplay`** روی **`ON`** قرار دارد.
2. **روش اول — کد دعوت ۵ کاراکتری (Invite Code / Crossplay Code — سریع‌ترین و مطمئن‌ترین روش):**
   - **میزبان (Host):** از منوی سمت چپ وارد **`START CO-OP`** شود -> اسلات سیو را انتخاب کند -> روی **`Create Private Game`** (یا `Create Public Game`) کلیک کند تا وارد نقشه/گاراژ شود. سپس کلید **`ESC`** را بزند، وارد **`MANAGE PARTY`** شود و **کد ۵ حرفی دعوت** (مثلاً `EWF8K`) را برای دوستان بفرستد.
   - **مهمان‌ها (Clients):** در منوی اصلی وارد **`START CO-OP`** شوند -> روی **`Enter Code`** (یا **`MANAGE PARTY -> Enter Code`**) کلیک کنند و کد ۵ حرفی میزبان را وارد نمایند. بازی بلافاصله بازیکن را عضو Party میزبان کرده و به‌طور خودکار وارد جلسهٔ کوآپ و گاراژ میزبان می‌کند.
3. **روش دوم — دعوت مستقیم از لیست دوستان آنلاین (`Friends / Invite`):**
   - زمانی که هر دو سیستم روی یک LAN باشند یا آی‌پی VPN یکدیگر را در لانچر ثبت کرده باشند، شبیه‌ساز `EOSSDK` به‌صورت خودکار بازیکنان هم‌شبکه را در لیست **Friends** به‌عنوان **Online** نمایش می‌دهد. میزبان پس از ورود به دنیای Co-op می‌تواند از منوی **`ESC -> MANAGE PARTY`** روی نام دوست خود کلیک کرده و مستقیم **`Invite`** بفرستد.

### ج) بازی‌ها و سرورهای اختصاصی مبتنی بر Direct IP (`{endpoint}`)

برای بازی‌هایی که بدون نیاز به Matchmaking، آدرس سرور را از طریق خط فرمان دریافت می‌کنند (مانند سرورهای اختصاصی Unreal Engine)، آدرس `IPv4:port` سرور را در بخش **Servers** لانچر `EpicLAN` ثبت و انتخاب کنید و متغیر `{endpoint}` را در بخش **Launch options** قرار دهید تا هنگام اجرا با آدرس سرور جایگزین شود.

### د) فعال‌سازی Mod Browser و دانلود مادها از `mod.io` در SnowRunner

به‌صورت پیش‌فرض در حالت آفلاین، چون رشتهٔ `ProjectCustomParameters` در پیکربندی `SnowRunner.Parameters` خالی است، سرور `g-306.modapi.io` پاسخ `HTTP 401` می‌دهد و موتور بازی با ورود به حالت آفلاین (`areModsPermitted = 0`) خطای `"User generated content is prohibited in your account."` را نمایش می‌دهد.

برای فعال‌سازی کامل **MOD BROWSER** با حساب رایگان شخصی خود در `mod.io`:

1. وارد `https://mod.io/me/access` شوید، کلید ۳۲ کاراکتری **API Key** را از بخش **API Access** کپی کرده و در بخش **OAuth 2 Management** یک توکن با دسترسی **Read + Write** بسازید.
2. فایل `%APPDATA%\SteamEM\modio.ini` را ایجاد کنید (یا ابزار `Setup_Modio.bat` را اجرا کنید، یا فایل `modio.ini` را کنار `pros.sdk.x64.dll` قرار دهید):
   ```ini
   [modio]
   api_key=<your_32_char_modio_api_key>
   access_token=<your_modio_oauth2_read_write_token>
   ```
   *(متغیرهای محیطی `MODIO_API_KEY` و `MODIO_ACCESS_TOKEN` نیز پشتیبانی شده و بالاترین اولویت را دارند.)*
3. بازی را از طریق `EpicLAN_x64.exe` اجرا کنید. ماژول `pros.sdk.x64.dll` کلید `ProjectCustomParameters` را تحویل داده و فایل `%USERPROFILE%\Documents\My Games\SnowRunner\base\Mods\.modio\authentication.json` را (همراه با دریافت پروفایل واقعی `/v1/me` و زمان انقضای معتبر مبتنی بر `GetTickCount64()`) به‌صورت خودکار همگام‌سازی می‌کند تا بخش Mod Browser بدون خطای prohibited باز شود.

---

## ساخت از سورس (Build)

### ۱. دریافت وابستگی‌های `third-party`

ابزارهای کمکی بیلد و کتابخانه‌های پیش‌نیاز در شاخه‌های `third-party` مخزن اصلی GBE قرار دارند. اگر کلون فعلی شما فاقد محتوای `third-party/` است، فرمان زیر را در PowerShell از ریشهٔ پروژه اجرا کنید:

```powershell
git clone --recurse-submodules https://github.com/Detanup01/gbe_fork.git ../gbe-upstream
if ($LASTEXITCODE -ne 0) { throw 'Could not clone the upstream dependencies.' }

robocopy '..\gbe-upstream\third-party' '.\third-party' /E /XD .git /XF .git
if ($LASTEXITCODE -ge 8) { throw 'Could not copy the upstream dependencies.' }
```

*(در لینوکس: `rsync -a --exclude=.git ../gbe-upstream/third-party/ ./third-party/`)*

### ۲. بیلد روی ویندوز (Visual Studio 2026 / MSVC)

پیش‌نیاز: نصب **Visual Studio 2026** (یا Build Tools سازگار) به همراه Workload توسعهٔ دسکتاپ **Desktop development with C++** و **Windows SDK**. سپس از محیط Command Prompt در ریشهٔ مخزن اجرا کنید:

```bat
build_win_premake.bat --deps
build_win_premake.bat
```

خط اول کتابخانه‌های وابسته (`protobuf`، `zlib`، `mbedtls`، `curl`، `ingame_overlay` و غیره) را کامپایل می‌کند و خط دوم تمام تارگت‌های `x64` و `Win32` (`x86`) را در هر دو پیکربندی `Debug` و `Release` می‌سازد و با گواهی تست دیجیتال امضا می‌کند (برای افزودن معماری `ARM64` سوئیچ `--arm64` را به هر دو فرمان بدهید). خروجی‌های نهایی Release در مسیر `build/win/vs2026/release/` تولید می‌شوند:

| زیرپوشهٔ خروجی Release | فایل‌های تولیدشده |
| --- | --- |
| `regular/<x64\|x86>/` | کتابخانهٔ استاندارد `steam_api64.dll` و `steam_api.dll` |
| `experimental/<x64\|x86>/` | کتابخانهٔ Experimental شامل پنل Overlay ویندوز، قواعد Winsock و `steamclient(64).dll` |
| `steamclient_experimental/` | لودر `steamclient_loader_*.exe`، `GameOverlayRenderer(64).dll` و ماژول‌های کمکی |
| `epic/` | لانچرهای `EpicLAN_x64.exe` و `EpicLAN_x86.exe` |
| `epic/x64/` | شبیه‌سازهای `EOSSDK-Win64-Shipping.dll` (۶۴ بیتی) و `pros.sdk.x64.dll` |
| `epic/x86/` | شبیه‌ساز `EOSSDK-Win32-Shipping.dll` (۳۲ بیتی) |
| `xbox_gdk/<x64\|x86>/` | شبیه‌ساز `XGameRuntime.dll` |
| `tools/steamem_launcher/` | لانچرهای دسکتاپ `SteamEM_x64.exe` و `SteamEM_x86.exe` |
| `tools/generate_interfaces/` | ابزار استخراج رابط‌ها `generate_interfaces_x64.exe` و `generate_interfaces_x86.exe` |
| `tools/lobby_connect/` | ابزار خط فرمان کشف و اتصال به لابی `lobby_connect_x64.exe` و `lobby_connect_x86.exe` |

### ۳. بیلد روی لینوکس

تارگت‌های Steamworks در لینوکس با اسکریپت `bash build_linux_premake.sh --deps && bash build_linux_premake.sh` از طریق Premake5 و GNU Make ساخته می‌شوند. تارگت‌های اختصاصی ویندوز (`EpicLAN`، `EOSSDK-Win*`، `pros.sdk.x64.dll` و `XGameRuntime.dll`) روی لینوکس/Steam Deck از طریق Proton و تنظیم `WINEDLLOVERRIDES` قابل استفاده هستند.

---

## عیب‌یابی و لاگ‌های تشخیصی

| نشانه / سناریو | ابزار یا فایل لاگ تشخیصی | راه‌حل فنی |
| --- | --- | --- |
| **پنل `Shift+Tab` در بازی‌های Steam باز نمی‌شود** | فایل `overlay-startup.log` در پوشهٔ ذخیرهٔ بازی | مطمئن شوید از DLL شاخهٔ `experimental/<arch>/` متناسب با معماری بازی استفاده کرده‌اید و `enable_experimental_overlay=1` در `steam_settings/configs.overlay.ini` فعال است. |
| **بازی SnowRunner آفلاین می‌ماند یا کد ۵ حرفی وصل نمی‌شود** | فایل `pros_emu.log` در کنار `SnowRunner.exe` | بررسی کنید در ابتدای `pros_emu.log` خطوط `[STUN] Local RFC-5389 STUN/TURN responder active`، `getaddrinfo=1` و `[P2P] Mesh started on UDP port 55790` ثبت شده باشند. مطمئن شوید فایل‌های پروکسی قدیمی مثل `winmm.dll` در پوشهٔ بازی فعال نباشند، نام کاربری هر بازیکن متفاوت باشد، گزینهٔ **Crossplay** داخل تنظیمات بازی روشن باشد و پورت‌های UDP `55789..55798` در فایروال ویندوز باز باشند. |
| **بررسی دقیق فراخوانی‌ها و کالبک‌های EOS** | متغیرهای محیطی `EOSR_TRACE=full` و `EOSR_TRACE_DIR=<path>` | تمام فراخوانی‌های `EOS_*`، نسخه‌های `ApiVersion`، شناسه‌های همبستگی و نتایج کالبک‌ها را به‌صورت ساختاریافته در `runtime.json` و `trace.jsonl` ثبت می‌کند. |
| **تست هم‌زمان دو نسخه از بازی روی یک کامپیوتر** | متغیر محیطی `PROS_INSTANCE_ID=ClientB` و پوشهٔ مجزای `EOSR_DATA_DIR` | امکان اجرای هم‌زمان Host و Client روی یک سیستم را با شناسه‌های مجزا و پرش خودکار پورت شبکه (`55790` به `55791`) فراهم می‌کند. |
| **بخش Mod Browser در SnowRunner خطای `User generated content is prohibited` می‌دهد** | بررسی خطوط `[MODIO]` در `pros_emu.log` و فایل `%APPDATA%\SteamEM\modio.ini` | کلید `api_key` و توکن OAuth 2 با دسترسی Read+Write را از `https://mod.io/me/access` در `%APPDATA%\SteamEM\modio.ini` ثبت کنید (یا `Setup_Modio.bat` را اجرا نمایید)، از باز بودن اتصال HTTPS به `g-306.modapi.io` مطمئن شوید و بازی را با `EpicLAN_x64.exe` اجرا کنید. |
| **دوست روی VPN در حالت Searching می‌ماند** | بررسی `%APPDATA%\SteamEM\custom_broadcasts.txt` | ابتدا با `ping <VPN_IP>` برقراری مسیر بین دو سیستم را در سطح سیستم‌عامل تأیید کنید، پروفایل Public فایروال ویندوز را روی کارت شبکهٔ مجازی VPN بررسی نمایید و از یکسان بودن بیلد بازی در هر دو طرف مطمئن شوید. |

---

## پروژه‌های پایه و مجوز انتشار

- **[Goldberg Emulator](https://gitlab.com/Mr_Goldberg/goldberg_emulator)** و **[GBE Fork (`Detanup01/gbe_fork`)](https://github.com/Detanup01/gbe_fork)** — پایهٔ معماری شبیه‌سازی Steamworks، زیرساخت بیلد Premake و ابزارهای جانبی.
- **[InGameOverlay](https://github.com/Nemirtingas/ingame_overlay)** و **[Dear ImGui](https://github.com/ocornut/imgui)** — هوک مسیر رندر گرافیکی و رابط کاربری پنل داخل بازی.
- **[Microsoft Detours](https://github.com/microsoft/Detours)** و **[Protocol Buffers](https://protobuf.dev/overview/)** — هوک توابع Win32 و سریال‌سازی پیام‌های شبکه.
- **[Monocypher](https://monocypher.org/)** — موتور رمزنگاری سبک و احرازهویت‌شده (`X25519`، `ChaCha20-Poly1305`، `BLAKE2b`) در `eos_emu`.
- **[پروژه‌های Nemirtingas](https://gitlab.com/Nemirtingas)** و **[EOS Reimagined](https://github.com/anishgoyal1108/EOS-Reimagined)** — منابع الهام و مراجع معماری شبکهٔ محلی EOS و طراحی لانچر.

سورس این پروژه تحت مجوز **[LGPL-3.0-or-later](LICENSE)** منتشر می‌شود. فهرست کامل مجوزهای کتابخانه‌های شخص ثالث در **[CREDITS.md](CREDITS.md)** و تاریخچهٔ تغییرات مخزن پایه در **[CHANGELOG.md](CHANGELOG.md)** درج شده است.
