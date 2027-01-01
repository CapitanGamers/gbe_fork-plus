# AnyEM (`gbe_fork-plus`)

**Offline-capable LAN and private-VPN multiplayer runtime for Steamworks, Epic Online Services (EOS), PROS / Hydra5, and Xbox GDK PC titles.**

AnyEM is an extended fork of [GBE Fork](https://github.com/Detanup01/gbe_fork) (built on the original [Goldberg Emulator](https://gitlab.com/Mr_Goldberg/goldberg_emulator)) engineered for zero-internet local networks and routed private VPNs (WireGuard, Tailscale, ZeroTier, Radmin VPN). Each player runs their own local installation of a game while AnyEM emulates platform authentication, ownership queries, friend/presence discovery, lobby and party signaling, NAT/STUN checks, and peer-to-peer session handshakes directly across your LAN or VPN.

[Capabilities](#capabilities) · [Architecture](#architecture) · [Ports & shared state](#ports--shared-state) · [Quick start: Steamworks](#quick-start-steamworks-games) · [Quick start: Epic / EOS & SnowRunner (PROS)](#quick-start-epic--eos--snowrunner-pros) · [Build from source](#build-from-source) · [Diagnostics & troubleshooting](#diagnostics--troubleshooting) · [راهنمای فارسی](READMEFA.md)

---

## Capabilities

| Subsystem | Binaries | Technical Scope |
| --- | --- | --- |
| **Steamworks Runtime** | `steam_api64.dll`, `steam_api.dll`, `steamclient64.dll`, `steamclient.dll` | Local Steamworks interface dispatch, protobuf-framed UDP/TCP peer mesh, lobbies, P2P networking, rich presence, stats/achievements, DLCs, and Winsock LAN destination rules (Experimental build). |
| **In-Game Windows Overlay** | `experimental/<arch>/steam_api*.dll` | `InGameOverlay` (DX9/DX10/DX11/DX12/OpenGL/Vulkan) + `Dear ImGui` panel (`Shift+Tab`), non-blocking cached UI snapshots, live unicast IPv4 + UDP port peer addition, runtime LAN broadcast toggle, and full Right-to-Left (RTL) Persian glyph shaping. |
| **Epic Online Services (EOS) Emulator** | `epic/x64/EOSSDK-Win64-Shipping.dll`, `epic/x86/EOSSDK-Win32-Shipping.dll` | 645 flat C ABI exports (`x64` & `x86`). Offline `EOS_Auth` (multi-version struct cascade + self-signed HS256 JWT tokens), `EOS_Connect`, `EOS_UserInfo`, `EOS_Friends`, `EOS_Presence`, `EOS_Ecom` (DLC ownership), `EOS_Sessions`, `EOS_Lobby`, `EOS_P2P`, `EOS_Stats`, `EOS_Achievements`, `EOS_TitleStorage`, and `EOS_PlayerDataStorage` over Monocypher-authenticated peer channels. |
| **PROS / Hydra5 Emulator + Local STUN/TURN** | `epic/x64/pros.sdk.x64.dll` | 448 ordinal-exact exports (`v5.17.507.0` x64 ABI). Automatic EOS JWT `"sub"` -> PROS identity bridge, embedded dual-port RFC-5389 STUN & RFC-5766 TURN UDP responder on `127.0.0.1`, selective PE IAT `getaddrinfo` redirector for offline STUN checks, optional `mod.io` Mod Browser bridge (`SnowRunner.Parameters` + `authentication.json` sync), and UDP P2P mesh for Presence, 4-player Parties, 5-character Cross-Play Invite Codes, Matchmaking Sessions, ICE candidate exchange, and shared 16-byte `HydraUserNetworkKey` derivation (validated live on **SnowRunner** Co-op). |
| **Desktop Launchers** | `SteamEM_x64.exe`, `SteamEM_x86.exe`, `EpicLAN_x64.exe`, `EpicLAN_x86.exe` | PE architecture & import analyzer (`Steamworks`, `EOS`, `PROS / Hydra5`, `XGameRuntime`), automatic runtime DLL provisioning with `.original.dll` backups, legacy proxy-loader neutralization, automatic `-EpicPortal` CLI argument synthesis, `{endpoint}` direct-IP launching, and unified peer list synchronization. |
| **Xbox GDK Runtime Shim** | `xbox_gdk/<arch>/XGameRuntime.dll` | Local flat C implementation of `XGameRuntimeInitialize`, `XAsyncBlock` completion queues, `XUser`, `XPackage`, `XStore`, `XGameSave`, and `XGameUi` for offline GDK runtime initialization. |

---

## Architecture

### 1. Steamworks Core & Direct-Unicast VPN Discovery (`dll/`, `overlay_experimental/`)

Traditional LAN emulators rely on `255.255.255.255` or subnet UDP broadcasts, which routed L3 VPN tunnels frequently drop. AnyEM decouples peer discovery into two layers:

1. **Direct Unicast Discovery (Default ON):** AnyEM reads target IPv4 endpoints from `%APPDATA%\SteamEM\custom_broadcasts.txt` (shared live between the desktop launchers and the in-game `Shift+Tab` overlay) and sends protobuf-encoded UDP announcements directly over the OS routing table. Peers respond with their `SteamID`, `AppID`, and dynamically bound TCP listen port.
2. **Automatic LAN Broadcast Discovery (Runtime Toggle):** Disabled at session start to keep VPN sessions deterministic and noise-free; can be toggled live inside the **Network** tab of the overlay without dropping established peer connections.
3. **Lock-Free Overlay Snapshots & RTL Shaping:** `overlay_experimental/steam_overlay.cpp` renders from cached display state whenever game callbacks hold the global Steam mutex, preventing frame hitches. `overlay_experimental/overlay/persian_shaper.hpp` performs contextual Unicode Arabic/Persian joining and RTL layout mirroring while keeping IPv4 addresses and ports in standard LTR digit order.

[Network transport](dll/network.cpp) · [Protobuf schema](dll/net.proto) · [Lobby matchmaking](dll/steam_matchmaking.cpp) · [Overlay implementation](overlay_experimental/steam_overlay.cpp) · [Persian glyph shaper](overlay_experimental/overlay/persian_shaper.hpp)

### 2. Epic Online Services (EOS) Offline Runtime (`eos_emu/`)

`EOSSDK-Win64-Shipping.dll` and `EOSSDK-Win32-Shipping.dll` replace Epic's shipping SDK DLLs in-place without requiring the Epic Games Launcher or internet access:

- **`ApiVersion`-Aware ABI Cascade:** Games compiled against older or newer EOS SDK releases pass different struct sizes (e.g., legacy `EOS_Auth_LoginOptions` v2 / `EOS_Auth_Credentials` v3 vs. modern SDK headers). `eos_emu` validates and reads fields strictly up to the caller's declared `ApiVersion`.
- **Self-Signed HS256 JWT Tokens:** `EOS_Auth_Login` succeeds offline for any credential type (including `-EpicPortal` exchange codes with `Id="unused"`) and mints deterministic 32-hex `EOS_EpicAccountId` and `EOS_ProductUserId` handles. `EOS_Auth_CopyUserAuthToken` issues a valid HS256-signed JWT (`{"iss":"eosr","sub":"<32_hex_eaid>"}`) verifiable across LAN/VPN peers and consumable by third-party publisher backends (such as PROS).
- **Encrypted Peer Mesh:** Peers discover each other over UDP ports `55789..55798` via LAN broadcast and unicast peer lists (`eos_peers.txt` / `custom_broadcasts.txt`), establishing authenticated channels using embedded Monocypher primitives (`X25519`, `ChaCha20-Poly1305`, `BLAKE2b`) to synchronize `EOS_Friends`, `EOS_UserInfo`, `EOS_Presence`, `EOS_Lobby`, `EOS_Sessions`, and `EOS_P2P` packets.

[EOS platform core](eos_emu/src/core/platform.cpp) · [EOS Auth & JWT](eos_emu/src/interfaces/auth.cpp) · [EOS P2P & router](eos_emu/src/net/message_router.cpp) · [EOS JSONL tracer](eos_emu/src/core/tracer.cpp)

### 3. PROS / Hydra5 SDK Emulator & Local STUN/TURN Stack (`pros_emu/`)

Titles built on Saber Interactive's Swarm/Redstone engine (such as **SnowRunner**) layer **Prism Ray Online Services (`pros.sdk.x64.dll`)** and WebRTC/ICE STUN/TURN checks on top of `EOSSDK`. On an offline LAN, two separate mechanisms normally block multiplayer with `"No Internet"`: cloud PROS REST/WebSocket authentication failing, and UDP DNS/STUN binding probes timing out. `pros_emu` resolves both cleanly inside `pros.sdk.x64.dll`:

```
+---------------------------------------------------------------------------+
|                         Game Process (e.g. SnowRunner.exe)                |
|                                                                           |
|  1. EOS_Auth_Login -> EOS_Auth_CopyUserAuthToken (HS256 JWT, sub=<eaid>)  |
|           |                                                               |
|           v                                                               |
|  2. prosdk_user_connect_epic_online_services(auth, jwt)                   |
|     - Decodes JWT "sub" -> binds pros_<16hex> == EOS EpicAccountId        |
|     - Transitions Offline (0) -> Connecting (1) -> Connected (2)          |
|     - Reports Account state=2, link_state=2, SnowRunner.Parameters layer  |
|           |                                                               |
|           +---> 3. Winsock PE IAT Hook (WS2_32!getaddrinfo)               |
|           |        - STUN/TURN hostnames -> 127.0.0.1:<local_stun_port>   |
|           |        - Numeric peer IPv4 literals -> pass through untouched |
|           |        - Local RFC-5389/5766 responder returns best LAN/VPN   |
|           |          IPv4 in XOR-MAPPED-ADDRESS + HMAC-SHA1 + CRC-32      |
|           |                                                               |
|           +---> 4. PROS UDP P2P Mesh (Ports 55790..55793)                 |
|                    - Syncs Presence, 4-player Party, 5-char Join Code     |
|                    - Syncs Matchmaking Session + ICE candidate member_data|
|                    - Derives shared 16-byte HydraUserNetworkKey           |
+---------------------------------------------------------------------------+
```

- **Binary-Exact x64 ABI (`pros_types.h`, `pros_runtime.cpp`):** Every struct size, field offset, heap allocator/release rule, and async callback register layout (`ProsdkAccountStatus` `0x50`B, `Hydra5PartySettingsInput` `0x28`B, `Hydra5PartyCreateParams` `0x38`B, `Hydra5PartyStatus` `0x50`B, `Hydra5SessionMember` `0x80`B, `Hydra5MatchmakeSessionStatus` `0xA0`B) matches `pros.sdk.x64.dll` `v5.17.507.0`.
- **Dual-Port RFC-5389 STUN & RFC-5766 TURN Responder (`stun_local.cpp`):** Enumerates active Windows network adapters via `GetAdaptersAddresses` to select the primary physical LAN or VPN IPv4 address (filtering out loopback/APIPA/virtual-switch noise), answers Binding (`0x0001`), Allocate (`0x0003`), Refresh (`0x0004`), CreatePermission (`0x0008`), and ChannelBind (`0x0009`) requests on `127.0.0.1`, and appends valid `MESSAGE-INTEGRITY` (`0x0008`) and IEEE CRC-32 `FINGERPRINT` (`0x8028`) attributes.

[PROS ABI definitions](pros_emu/src/pros_types.h) · [PROS/Hydra5 runtime](pros_emu/src/pros_runtime.cpp) · [PROS UDP P2P mesh](pros_emu/src/pros_p2p.cpp) · [Local STUN/TURN & IAT hook](pros_emu/src/stun_local.cpp) · [448 ordinal exports](pros_emu/src/pros_exports.def)

### 4. Unified Desktop Launchers (`tools/steamem_launcher/win/`)

`SteamEM_x64.exe` and `EpicLAN_x64.exe` share a common Win32 inspection and launch engine (`game_launch.cpp` / `launcher.cpp`):

- **PE Binary & Dependency Inspection:** Parses the target executable's PE headers (`x64` vs `x86`) and import directory to detect Steamworks, EOS (`EOSSDK-Win*-Shipping.dll`), PROS (`pros.sdk.x64.dll`), and Xbox GDK (`XGameRuntime.dll`).
- **Automated Safe Provisioning (`EpicLAN`):** When launching an EOS or EOS+PROS game, `EpicLAN` automatically backs up original SDK binaries to `*.original.dll`, neutralizes conflicting third-party proxy DLLs (such as legacy `winmm.dll` loaders -> `winmm.dll.onlinefix_bak`), deploys the matching architecture `EOSSDK` and `pros.sdk.x64.dll` from the `epic/` build folder, and constructs `-EpicPortal -AUTH_TYPE=exchangecode` launch parameters using your configured display name and deterministic account ID.
- **Unified Peer Synchronization:** Adding a friend's VPN IPv4 in either `SteamEM` or `EpicLAN` (port is optional in `EpicLAN` and defaults to `55789`) automatically synchronizes `%APPDATA%\SteamEM\custom_broadcasts.txt`, `eos_peers.txt`, and `epic_lan_endpoints.txt` so Steamworks, EOS, and PROS P2P meshes all discover the peer simultaneously.

[Launcher UI & peer sync](tools/steamem_launcher/win/launcher.cpp) · [PE inspector & DLL provisioner](tools/steamem_launcher/win/game_launch.cpp) · [Shared endpoint parser](helpers/common_helpers/peer_endpoints.hpp)

---

## Ports & Shared State

Allow the target game executable through **Windows Defender Firewall** (both *Private* and *Public* profiles if your VPN adapter is classified as an unidentified/public network).

| Protocol & Port | Subsystem | Purpose |
| --- | --- | --- |
| `UDP 47584` (default) | Steamworks (`dll/`) | Peer discovery announcements and lobby broadcast/unicast signaling |
| `TCP <ephemeral>` | Steamworks (`dll/`) | Reliable peer-to-peer lobby chat, auth tickets, and Steam networking streams |
| `UDP 55789..55798` | EOS Emulator (`eos_emu/`) | EOS peer discovery, encrypted channel handshake, Friends/Presence/Lobby/P2P relay |
| `UDP 55790..55793` | PROS Emulator (`pros_emu/`) | Hydra5 Presence, Party, 5-char Join Code, Invite, and Matchmaking Session P2P sync (4 ports allow up to 4 instances on one PC) |
| `UDP 127.0.0.1:<ephemeral>` | Local STUN/TURN (`pros_emu/`) | Loopback-only RFC-5389/5766 responder for offline NAT/ICE health checks |

**Shared user configuration files under `%APPDATA%\SteamEM\`:**

- `account_name.txt` — Display name shared by launchers, `EOSSDK`, and `pros.sdk.x64.dll`.
- `custom_broadcasts.txt` — Unicast peer IPv4/port list read live by Steamworks, `EOSSDK`, and `pros.sdk.x64.dll`.
- `eos_peers.txt` / `epic_lan_endpoints.txt` — Saved EpicLAN peer/server endpoints.
- `modio.ini` — Optional user `mod.io` credentials (`api_key` and `access_token`) used by `pros.sdk.x64.dll` and `EpicLAN_x64.exe` to unlock SnowRunner's in-game Mod Browser.

---

## Quick Start: Steamworks Games

1. **Match versions & architecture:** Ensure every player runs the identical game build. Pick `experimental/x64/steam_api64.dll` (64-bit) or `experimental/x86/steam_api.dll` (32-bit) to include the Windows in-game overlay.
2. **Generate `steam_interfaces.txt`:** Back up the game's original `steam_api(64).dll`. Drag or pass the **original** DLL to `tools/generate_interfaces/generate_interfaces_x64.exe` (or `_x86.exe`) and place the generated `steam_interfaces.txt` inside `steam_settings/` next to the game DLL. Copy the SteamEM `steam_api(64).dll` in place of the original DLL and put the game's App ID in `steam_settings/steam_appid.txt` if required. ([Interface generator guide](post_build/README.generate_interfaces.md) · [Example settings](post_build/steam_settings.EXAMPLE/))
3. **Configure overlay & player identity:**
   Create `steam_settings/configs.overlay.ini`:
   ```ini
   [overlay::general]
   enable_experimental_overlay=1
   ```
   Create `steam_settings/configs.user.ini` (ensure each player has a distinct `account_name` and `account_steamid`):
   ```ini
   [user::general]
   account_name=PlayerOne
   language=english
   ```
   *(Set `language=persian` for the RTL Persian overlay interface.)*
4. **Connect & play:** Connect all PCs to the same LAN or VPN, start the game, press `Shift+Tab`, open **Network**, enter your friend's VPN IPv4 (leave port blank for `47584` or enter their displayed UDP port), and click **Find friend**. Host or join a lobby normally through the game's multiplayer menu.

![SteamEM's Windows overlay showing Friends, Network, Achievements, History, and Settings](overlay-preview.png)

---

## Quick Start: Epic / EOS & SnowRunner (PROS)

### A. Automated Launch via `EpicLAN` (Recommended for EOS & SnowRunner)

1. Run `build/win/vs2026/release/epic/EpicLAN_x64.exe` on each PC.
2. Set a **unique Display Name** on each machine (this deterministically derives each player's unique `EOS_EpicAccountId` and `PROS` user ID).
3. **If playing over VPN (Radmin VPN, ZeroTier, Tailscale, WireGuard):** Add your friend's VPN IPv4 under **Peers** (port is optional and defaults to `55789`). On a flat local LAN subnet, discovery is automatic.
4. Add the game executable (e.g., `C:\Games\SnowRunner\Sources\Bin\SnowRunner.exe`) to **Library** and click **Launch**:
   - `EpicLAN` automatically backs up original `EOSSDK-Win*-Shipping.dll` and `pros.sdk.x64.dll` to `*.original.dll`, deploys the SteamEM emulator DLLs, neutralizes conflicting proxy `winmm.dll` loaders if present, and launches the game with `-EpicPortal` offline authentication arguments.

### B. Connecting to Friends in SnowRunner Co-op

> **Note on the Main Menu `PROS` widget:** The `PROS` box on the right side of SnowRunner's Main Menu (`P` key) is exclusively for Saber's website QR Cloud-Save transfer (`prismray.io`) and is unrelated to multiplayer. All multiplayer functionality runs through **`START CO-OP`** on the left menu.

1. In SnowRunner, confirm **`SETTINGS -> GAME -> Crossplay`** is set to **`ON`**.
2. **Method 1 — 5-Character Cross-Play Invite Code (Fastest & works across all routed VPNs):**
   - **Host:** Click **`START CO-OP`** -> choose Save Slot -> click **`Create Private Game`** (or `Create Public Game`). Once loaded into the Garage/Map, press **`ESC -> MANAGE PARTY`** to view the **5-character Invite Code** (e.g., `EWF8K`) and share it with friends.
   - **Client(s):** Click **`START CO-OP`** -> **`Enter Code`** (or **`MANAGE PARTY -> Enter Code`**), enter the Host's 5-character code, and confirm. The client joins the Host's party and transitions automatically into the Host's Co-op session.
3. **Method 2 — Direct EOS Friends List & Party Invite:**
   - With both players online on the same LAN or configured VPN peer list, `EOSSDK` automatically populates peers in the **Friends** list as **Online**. The Host can open **`ESC -> MANAGE PARTY`**, select the friend from the Friends list, and send a direct **Invite**.

### C. Direct-IP / Dedicated Server Titles (`{endpoint}`)

For Unreal Engine or native-LAN titles that connect via command-line server address rather than EOS/PROS matchmaking, add the server's `IPv4:port` under **Servers** in `EpicLAN` and include `{endpoint}` in **Launch options**; `EpicLAN` substitutes the selected server address at launch.

### D. Enabling SnowRunner's In-Game Mod Browser (`mod.io`)

By default in offline PROS mode, SnowRunner receives an empty `ProjectCustomParameters` string from `SnowRunner.Parameters`, causing `g-306.modapi.io` to return HTTP `401`, which forces the game into offline UGC fallback (`areModsPermitted = 0`) and displays `"User generated content is prohibited in your account."`.

To unlock the native in-game **MOD BROWSER** with your own free `mod.io` account:

1. Sign in at `https://mod.io/me/access`, copy your 32-character **API Key** under **API Access**, and generate an **OAuth 2 Access Token** with **Read + Write** scope under **OAuth 2 Management**.
2. Create `%APPDATA%\SteamEM\modio.ini` (or run the bundled `Setup_Modio.bat`, or place `modio.ini` next to `pros.sdk.x64.dll`):
   ```ini
   [modio]
   api_key=<your_32_char_modio_api_key>
   access_token=<your_modio_oauth2_read_write_token>
   ```
   *(Environment variables `MODIO_API_KEY` and `MODIO_ACCESS_TOKEN` are also supported and take highest precedence.)*
3. Launch SnowRunner via `EpicLAN_x64.exe`. `pros.sdk.x64.dll` supplies `ProjectCustomParameters` to the game and automatically synchronizes `%USERPROFILE%\Documents\My Games\SnowRunner\base\Mods\.modio\authentication.json` (including a live `/v1/me` profile check and valid `GetTickCount64()` expiration timestamp) so the Mod Browser opens directly with zero "prohibited" lockouts.

---

## Build from Source

### 1. Third-Party Dependencies

Prebuilt dependency headers/archives follow upstream GBE's `third-party` tree. If cloning a source-only branch without `third-party/` populated, bootstrap it once from PowerShell in the repository root:

```powershell
git clone --recurse-submodules https://github.com/Detanup01/gbe_fork.git ../gbe-upstream
if ($LASTEXITCODE -ne 0) { throw 'Could not clone upstream dependencies.' }

robocopy '..\gbe-upstream\third-party' '.\third-party' /E /XD .git /XF .git
if ($LASTEXITCODE -ge 8) { throw 'Could not copy upstream dependencies.' }
```

*(On Linux: `rsync -a --exclude=.git ../gbe-upstream/third-party/ ./third-party/`.)*

### 2. Windows Build (Visual Studio 2026 / MSVC)

Install **Visual Studio 2026** (or C++ Build Tools) with the **Desktop development with C++** workload and Windows SDK, then run:

```bat
build_win_premake.bat --deps
build_win_premake.bat
```

Pass `--arm64` to both commands if the ARM64 MSVC toolchain is installed. All binaries are post-processed with custom DOS stubs and Authenticode test-signed automatically. Release artifacts are emitted under `build/win/vs2026/release/`:

| Release Subdirectory | Generated Binaries |
| --- | --- |
| `regular/<x64\|x86>/` | Standard `steam_api64.dll` / `steam_api.dll` |
| `experimental/<x64\|x86>/` | Experimental `steam_api64.dll` / `steam_api.dll` (with In-Game Overlay & Winsock rules) + `steamclient(64).dll` |
| `steamclient_experimental/` | `steamclient_loader_*.exe`, `GameOverlayRenderer(64).dll`, `extra_dlls/` |
| `epic/` | `EpicLAN_x64.exe`, `EpicLAN_x86.exe` |
| `epic/x64/` | `EOSSDK-Win64-Shipping.dll`, `pros.sdk.x64.dll` |
| `epic/x86/` | `EOSSDK-Win32-Shipping.dll` |
| `xbox_gdk/<x64\|x86>/` | `XGameRuntime.dll` |
| `tools/steamem_launcher/` | `SteamEM_x64.exe`, `SteamEM_x86.exe` |
| `tools/generate_interfaces/` | `generate_interfaces_x64.exe`, `generate_interfaces_x86.exe` |
| `tools/lobby_connect/` | `lobby_connect_x64.exe`, `lobby_connect_x86.exe` |

### 3. Linux Build

Upstream Steamworks targets build on Linux via Premake5 and GNU Make (`bash build_linux_premake.sh --deps && bash build_linux_premake.sh`). Note that `EpicLAN`, `SteamEM` Win32 launchers, `pros.sdk.x64.dll`, and `XGameRuntime.dll` are Windows-specific PE targets (playable on Linux/Proton via Wine DLL overrides).

---

## Diagnostics & Troubleshooting

| Runtime / Symptom | Diagnostic Log / Environment Variable | Resolution |
| --- | --- | --- |
| **Steam Overlay (`Shift+Tab`) does not appear** | Check `overlay-startup.log` in the game's save/settings folder | Verify the DLL is from `experimental/<arch>/`, architecture matches the game (`x64` vs `x86`), and `enable_experimental_overlay=1` is set in `steam_settings/configs.overlay.ini`. |
| **PROS / SnowRunner stays offline or cannot join code** | Check `pros_emu.log` next to `SnowRunner.exe` | Confirm `[STUN] Local RFC-5389 STUN/TURN responder active`, `[STUN] Winsock IAT hook status: getaddrinfo=1`, and `[P2P] Mesh started on UDP port 55790` appear in `pros_emu.log`. Ensure `winmm.dll` proxy loaders from older fixes are removed/renamed, each player has a distinct username, **Crossplay** is **ON**, and UDP ports `55789..55798` are allowed in Windows Firewall on the VPN adapter. |
| **Inspecting every EOS SDK call & callback** | Set `EOSR_TRACE=full` and `EOSR_TRACE_DIR=<folder>` | Emits `runtime.json` and structured `trace.jsonl` recording every `EOS_*` call, `ApiVersion`, correlation ID, and async completion payload. |
| **Multi-instance testing on a single PC** | Set `PROS_INSTANCE_ID=ClientB` (PROS) / separate `EOSR_DATA_DIR` | Allows running Host and Client processes side-by-side on one machine with isolated identities and automatic loopback port hopping (`55790` -> `55791`). |
| **SnowRunner Mod Browser says "User generated content is prohibited in your account."** | Inspect `[MODIO]` lines in `pros_emu.log` and `%APPDATA%\SteamEM\modio.ini` | Configure a valid `mod.io` `api_key` and Read+Write `access_token` (from `https://mod.io/me/access`) in `%APPDATA%\SteamEM\modio.ini` (or run `Setup_Modio.bat`), confirm outbound HTTPS access to `g-306.modapi.io`, and launch via `EpicLAN_x64.exe`. |
| **VPN peers stuck on Searching** | Inspect `%APPDATA%\SteamEM\custom_broadcasts.txt` | Verify `ping <friend_vpn_ip>` succeeds, confirm the VPN interface is not blocked by Windows Firewall (*Public* network profile rules often block UDP by default), and verify both players run the exact same game build. |

---

## Credits & License

- **[Goldberg Emulator](https://gitlab.com/Mr_Goldberg/goldberg_emulator)** & **[GBE Fork (`Detanup01/gbe_fork`)](https://github.com/Detanup01/gbe_fork)** — Core Steamworks emulation architecture, build scripts, and tooling.
- **[InGameOverlay](https://github.com/Nemirtingas/ingame_overlay)** & **[Dear ImGui](https://github.com/ocornut/imgui)** — DirectX/OpenGL/Vulkan rendering hooks and overlay UI toolkit.
- **[Microsoft Detours](https://github.com/microsoft/Detours)** & **[Protocol Buffers](https://protobuf.dev/overview/)** — Win32 API hooking and network wire serialization.
- **[Monocypher](https://monocypher.org/)** — Embedded authenticated cryptography (`X25519`, `ChaCha20-Poly1305`, `BLAKE2b`) in `eos_emu`.
- **[Nemirtingas Epic Emulator / Launcher](https://gitlab.com/Nemirtingas)** & **[EOS Reimagined](https://github.com/anishgoyal1108/EOS-Reimagined)** — Architectural references for offline EOS peer networking and launcher workflows.

Licensed under **[LGPL-3.0-or-later](LICENSE)**. Third-party dependency notices are listed in **[CREDITS.md](CREDITS.md)** and upstream history in **[CHANGELOG.md](CHANGELOG.md)**.
