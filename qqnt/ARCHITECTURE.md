# QQNT Architecture

The `qqnt` library is self-contained inside `qqnt/` with no dependency on
`core/`, `product/`, or `private/`. It builds on C++23, OpenSSL 3 (`OpenSSL::Crypto`),
Trantor (`Trantor::Trantor`), zlib (`ZLIB::ZLIB`), and `nlohmann_json`.

## Layering

1. **Crypto & Codecs (`crypto/`, `codec/`, `wtlogin/`, `platform/`)**:
   - TEA, MD5, `secp192k1` ECDH, `prime256v1` (P-256) ECDH + AES-256-GCM (`nt_login.hpp`), big-endian wire Reader/Writer, bounded TLV codecs, minimal protobuf Reader/Writer (`mini_proto.hpp`), P12/P13 service framing, SSO heads, bounded zlib inflation, `wtlogin.trans_emp`, `wtlogin.login` command 9, and `ClientProfile` (`windows`/`linux`/`macos`).
2. **Transport & Signing (`msf/`, `sign/`)**:
   - `MsfClient`: direct TCP and HTTP `CONNECT` proxy transport on a caller-owned `trantor::EventLoop`.
   - `QSignClient`: bounded async HTTP signing client with `signWithTimeout` and cancellation IDs; uses command whitelist (`sign/whitelist.hpp`).
   - `SsoTransport`: async SSO request multiplexer (`seq` correlation, timers, `Heartbeat.Alive`, whitelist signing, push routing). `transmit()` re-verifies credential availability before building `D2Key` frames so clearing credentials mid-sign never emits an unkeyed packet.
3. **Session & Identity (`session/`)**:
   - `SessionStore` & `CredentialStore`: non-copyable in-memory credential vaults using `OPENSSL_cleanse` on reset/replacement/destruction.
   - `keystore_file`: JSON keystore (`Uin`, `Uid`, `Guid`, `WLoginSigs.A2/D2/D2Key`) written by `BotSession::saveKeystore`. `qqnt_onebot` loads it on startup and calls `startWithCredentials` before falling back to a QR code. Ticket bytes are not logged.
   - `QrLoginFlow`: pure state machine distinguishing `Authenticated` (valid `A2`/`D2`/`D2Key`) from `Online` (strictly gated on `SsoInfoSync` `"register success"`).
   - `BotSession`: production async session orchestrating QR generation (`0x31`), polling (`0x12`), command-9 ticket exchange, `0x119` decryption, `SsoInfoSync` registration, periodic `SsoHeartBeat` (270s), `KickNT`, `UnRegister` logout, and sealed `HttpConn.0x6ff_501` requests without exposing `A2`.
4. **Protocol Codecs & Runtime (`protocol/`, `runtime/`)**:
   - `system_services`, `contact_services`, `group_operations`, `message_codec`, `rich_media`, `group_fs`, `long_msg`, `qzone`: OIDB/TRPC codecs for system sync, friends/groups, messaging, NTV2 rich media, group/offline files, long-message forwards, and QZone HTTP helpers.
   - `highway/`: BDH frame codec and async HTTP chunk upload. `BotSession::uploadHighway` inserts the A2 login signature and does not return it.
   - `runtime/media_pipeline`: resolves `base64://`, `file://`, and `http(s)://` resources off the event-loop thread, then uploads through SSO + Highway before `PbSendMsg`.
   - `BotClient`: multi-listener facade over `BotSession` providing thread-safe `ContactCache` (UIN<->UID learning + lazy friend/member UID resolution), bounded `MessageIdStore` (mapping compact OneBot `int64_t` `message_id` <-> QQ sequences), and `addListener`/`removeListener` snapshot dispatch.
5. **Protocol Adapters, CLI Tools & Native C ABI (`net/`, `onebot11/`, `milky/`, `native/`, `util/`, `tools/`)**:
   - `net/http_ws_util`: shared HTTP/1.1 parser and RFC6455 WebSocket frame/handshake utilities over Trantor (avoiding Drogon's process-wide singleton).
   - `onebot11::OneBot11Server`: authenticated HTTP GET/POST actions, Forward WebSocket (`/`, `/api`, `/event`), Reverse WebSocket, HTTP webhooks (with optional HMAC-SHA1 `X-Signature`), bidirectional CQ-code & JSON segment codecs, and lifecycle/heartbeat/message/notice/request events.
   - `milky::MilkyServer`: `POST /api/{endpoint}` and `/event` WebSocket adapter backed by `BotClient`.
   - `util/qr_code`: ISO/IEC 18004 Byte-mode QR Code encoder (`QrCode`) supporting terminal ANSI/Unicode/ASCII rendering and ZLIB grayscale PNG export.
   - `tools/qqnt_onebot` (`qqnt_onebot.exe`): standalone OneBot 11 CLI daemon that renders the scannable QR code in terminal + PNG (`qrcode.png`, auto-removed after login/exit without printing raw QR URLs/signatures), exposes HTTP/WebSocket endpoints pre- and post-login, auto-refreshes expired QR codes, and warms up friend/group caches upon `Online`.
   - `native/qqnt_api.h`: pure C ABI (`ds_qqnt_*`) owning an isolated `EventLoopThread`, `BotSession`, `BotClient`, and optional `OneBot11Server`/`MilkyServer`.

## Event-loop ownership and lifetime

`MsfClient`, `QSignClient`, `SsoTransport`, `BotSession`, `OneBot11Server`, and
`MilkyServer` run operations on a caller-supplied `trantor::EventLoop*`. The
caller must keep that loop running until these objects are stopped and
destroyed. Synchronous self-reentrant lock deadlocks during connection teardown
are avoided by swapping/clearing tracked connection maps before closing
sockets. `ds_qqnt_*` handles manage their own `EventLoopThread` and block on
loop teardown inside `ds_qqnt_destroy`.

## Security and redaction boundaries

- Never write `A2`, `D2`, `D2Key`, `A1`, `tgtgtKey`, ephemeral ECDH private keys, QR signatures, QR URLs, cookies, or `accessToken` values to stdout/stderr or logs (`qqnt_probe` reports only byte lengths and status).
- Automated integration tests use loopback fixtures and placeholder identities. A limited real-account session has also been exercised; this does not establish complete feature coverage.
