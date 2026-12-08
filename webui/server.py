"""Independent single-administrator console for DeepSuki QQNT."""
from __future__ import annotations

import asyncio
import base64
import binascii
from collections import deque
import hashlib
import hmac
import html
import json
import os
from pathlib import Path
import re
import secrets
import sqlite3
import time
from urllib.parse import urljoin, urlsplit, urlunsplit

from aiohttp import ClientError, ClientSession, ClientTimeout, WSMsgType, web
import console_log
from qsign_install import Installer

ROOT = Path(__file__).parent
DATA = Path(os.environ.get("DEEPSUKI_WEBUI_DATA", ROOT / "data"))
ONEBOT = os.environ.get("DEEPSUKI_ONEBOT_URL", "http://127.0.0.1:5700").rstrip("/")
ONEBOT_WS_URL = os.environ.get("DEEPSUKI_ONEBOT_WS_URL", "")
ONEBOT_TOKEN = os.environ.get("DEEPSUKI_ONEBOT_TOKEN", "")
MANAGEMENT_URL = os.environ.get("DEEPSUKI_QQNT_MANAGEMENT_URL", "").rstrip("/")
MANAGEMENT_TOKEN = os.environ.get("DEEPSUKI_QQNT_MANAGEMENT_TOKEN", "")
QSIGN_URL = os.environ.get("DEEPSUKI_QSIGN_URL", "http://127.0.0.1:18080").rstrip("/")
QSIGN_MANAGEMENT_TOKEN = os.environ.get("DEEPSUKI_QSIGN_MANAGEMENT_TOKEN", "")
QR_FILE = os.environ.get("DEEPSUKI_QQNT_QR_FILE", "")
ADMIN_PASSWORD = os.environ.get("DEEPSUKI_WEBUI_PASSWORD", "")
SECURE_COOKIE = os.environ.get("DEEPSUKI_WEBUI_SECURE_COOKIE", "0") == "1"
SESSION_SECONDS = 12 * 60 * 60
MAX_IMAGE_BYTES = 4 * 1024 * 1024
MAX_PARTS = 40
MAX_TEXT = 4000


def sequence_of(value):
    if isinstance(value, bool):
        return None
    try:
        number = int(value)
    except (TypeError, ValueError):
        return None
    if number <= 0 or number > 2**63 - 1:
        return None
    return number


def load_faces():
    path = ROOT / "faces.json"
    if not path.exists():
        path = ROOT / "src" / "data" / "faces.json"
    if not path.exists():
        raise SystemExit("Missing faces.json")
    faces = {}
    for row in json.loads(path.read_text(encoding="utf-8")):
        if isinstance(row, dict) and isinstance(row.get("id"), int) and isinstance(row.get("name"), str) and row["name"]:
            faces[row["id"]] = row["name"]
    if not faces:
        raise SystemExit("faces.json is empty")
    return faces


FACES = load_faces()


def clean_name(value):
    if not isinstance(value, str):
        return ""
    cleaned = "".join(ch for ch in value if ch.isprintable() and ch not in "\r\n\t")
    return " ".join(cleaned.split())[:32]


def mention_display(value):
    name = clean_name(value) if isinstance(value, str) else ""
    if not name or name.startswith("@"):
        return name
    return f"@{name}"


def face_id_of(value):
    if isinstance(value, bool):
        return None
    if isinstance(value, int):
        number = value
    elif isinstance(value, str) and value.isdigit() and len(value) <= 6:
        number = int(value)
    else:
        return None
    return number if number in FACES else None


def image_type(data):
    if data.startswith(b"\x89PNG\r\n\x1a\n"):
        return "image/png"
    if data.startswith(b"\xff\xd8\xff"):
        return "image/jpeg"
    if data.startswith((b"GIF87a", b"GIF89a")):
        return "image/gif"
    if data.startswith(b"RIFF") and data[8:12] == b"WEBP":
        return "image/webp"
    return None


def backfill_sequences(db):
    rows = db.execute(
        "SELECT id, event_key FROM messages WHERE sequence IS NULL AND event_key LIKE '%:seq:%'").fetchall()
    for row_id, key in rows:
        marker = ":seq:"
        index = key.rfind(marker)
        if index < 0:
            continue
        number = sequence_of(key[index + len(marker):])
        if number:
            db.execute("UPDATE messages SET sequence=? WHERE id=? AND sequence IS NULL", (number, row_id))


def segment_preview(segment):
    if not isinstance(segment, dict):
        return ""
    kind = segment.get("type")
    data = segment.get("data") if isinstance(segment.get("data"), dict) else {}
    if kind == "text":
        value = data.get("text")
        return value if isinstance(value, str) else ""
    if kind == "image":
        return "[图片]"
    if kind == "face":
        face_id = face_id_of(data.get("id"))
        name = FACES.get(face_id) if face_id is not None else None
        if name:
            return f"[{name}]"
        number = data.get("id")
        if isinstance(number, int) and not isinstance(number, bool) and 0 <= number <= 100000:
            return f"[表情 {number}]"
        if isinstance(number, str) and number.isdigit() and len(number) <= 6:
            return f"[表情 {number}]"
        return "[表情]"
    if kind == "at":
        if data.get("qq") == "all":
            return "@全体成员"
        name = clean_name(data.get("name")) if isinstance(data.get("name"), str) else ""
        if name:
            return f"@{name}"
        qq = data.get("qq")
        if isinstance(qq, (str, int)) and not isinstance(qq, bool) and str(qq).isdigit():
            return f"@{qq}"
        return "@"
    if kind == "mface":
        summary = data.get("summary")
        if isinstance(summary, str) and summary.strip():
            return clean_name(summary) or "[商城表情]"
        return "[商城表情]"
    if kind == "reply":
        return ""
    return {"record": "[语音]", "video": "[视频]", "file": "[文件]", "dice": "[骰子]", "rps": "[猜拳]", "poke": "[戳一戳]"}.get(
        kind, "[消息]")


def preview_text(segments):
    if not isinstance(segments, list):
        return ""
    text = "".join(segment_preview(segment) for segment in segments)
    return " ".join(text.split())[:80]


def lookup_quote(db, account, kind, peer, reply_id, cache):
    if isinstance(reply_id, bool) or not isinstance(reply_id, (str, int)):
        return None
    reply_id = str(reply_id).strip()
    if not reply_id.isdigit() or len(reply_id) > 20:
        return None
    key = ("quote", account, kind, peer, reply_id)
    if key in cache:
        return cache[key]
    row = db.execute("""SELECT id, display_name, segments, timestamp FROM messages
        WHERE account=? AND kind=? AND peer=? AND source_message_id=?
        ORDER BY id DESC LIMIT 1""", (account, kind, peer, reply_id)).fetchone()
    if not row:
        sequence = sequence_of(reply_id)
        if sequence:
            row = db.execute("""SELECT id, display_name, segments, timestamp FROM messages
                WHERE account=? AND kind=? AND peer=? AND sequence=?
                ORDER BY id DESC LIMIT 1""", (account, kind, peer, sequence)).fetchone()
    quote = None
    if row:
        try:
            stored = json.loads(row[2])
        except (TypeError, ValueError):
            stored = []
        quote = {"local_id": row[0], "name": row[1] or "", "text": preview_text(stored) or "空消息", "time": row[3]}
    cache[key] = quote
    return quote


def sender_name(db, account, kind, peer, qq, cache):
    key = ("name", account, kind, peer, str(qq))
    if key in cache:
        return cache[key]
    row = db.execute("""SELECT display_name FROM messages
        WHERE account=? AND kind=? AND peer=? AND sender=? AND display_name!=''
        ORDER BY timestamp DESC, id DESC LIMIT 1""", (account, kind, peer, str(qq))).fetchone()
    name = clean_name(row[0]) if row and row[0] and row[0] != str(qq) else ""
    cache[key] = name
    return name


def public_segment(segment):
    # The browser fetches image bytes by authenticated message ID, not raw QQ URLs.
    if not isinstance(segment, dict) or not isinstance(segment.get("type"), str):
        return None
    kind = segment["type"]
    data = segment.get("data") if isinstance(segment.get("data"), dict) else {}
    if kind == "image":
        return {"type": "image", "data": {}}
    copied = {}
    if kind == "text":
        value = data.get("text")
        copied = {"text": value if isinstance(value, str) else ""}
    elif kind == "face":
        face_id = data.get("id")
        if face_id is not None and not isinstance(face_id, bool):
            copied["id"] = str(face_id)
        if data.get("raw_type") in ("small_emoji", "big_emoji"):
            copied["raw_type"] = data["raw_type"]
    elif kind == "at":
        qq = data.get("qq")
        if qq == "all":
            copied["qq"] = "all"
        elif isinstance(qq, (str, int)) and not isinstance(qq, bool) and str(qq).isdigit() and len(str(qq)) <= 20:
            copied["qq"] = str(qq)
        name = clean_name(data["name"]) if isinstance(data.get("name"), str) else ""
        if name:
            copied["name"] = name
    elif kind == "reply":
        reply_id = data.get("id")
        if isinstance(reply_id, (str, int)) and not isinstance(reply_id, bool):
            copied["id"] = str(reply_id)
    elif kind == "mface":
        summary = data.get("summary")
        if isinstance(summary, str) and summary.strip():
            copied["summary"] = clean_name(summary) or "[商城表情]"
    elif kind not in ("record", "video", "file", "dice", "rps", "poke"):
        return None
    return {"type": kind, "data": copied}


def present_segments(db, account, kind, peer, segments, cache=None):
    if cache is None:
        cache = {}
    if not isinstance(segments, list):
        return []
    output = []
    for segment in segments:
        copied = public_segment(segment)
        if not copied:
            continue
        data = copied["data"]
        if copied["type"] == "reply" and data.get("id"):
            quote = lookup_quote(db, account, kind, peer, data["id"], cache)
            if quote:
                data["quote"] = quote
        elif copied["type"] == "at" and data.get("qq") not in (None, "all") and not data.get("name"):
            name = sender_name(db, account, kind, peer, data["qq"], cache)
            if name:
                data["name"] = name
        output.append(copied)
    return output


def normalize_parts(data, kind):
    parts = data.get("parts")
    if parts is None:
        text = data.get("text", "")
        if not isinstance(text, str) or len(text) > MAX_TEXT:
            raise web.HTTPBadRequest(text="请输入不超过 4000 字的消息或选择图片")
        parts = [{"type": "text", "text": text}] if text.strip() else []
    if not isinstance(parts, list) or len(parts) > MAX_PARTS:
        raise web.HTTPBadRequest(text="消息段过多")
    segments = []
    total = 0
    for part in parts:
        if not isinstance(part, dict):
            raise web.HTTPBadRequest(text="消息段无效")
        part_type = part.get("type")
        if part_type == "text":
            value = part.get("text", "")
            if not isinstance(value, str):
                raise web.HTTPBadRequest(text="消息段无效")
            total += len(value)
            if total > MAX_TEXT:
                raise web.HTTPBadRequest(text="请输入不超过 4000 字的消息或选择图片")
            if value:
                segments.append({"type": "text", "data": {"text": value}})
        elif part_type == "at":
            if kind != "group":
                raise web.HTTPBadRequest(text="只有群聊可以@")
            qq = part.get("qq")
            if qq == "all":
                segments.append({"type": "at", "data": {"qq": "all"}})
            elif isinstance(qq, str) and qq.isdigit() and qq != "0" and len(qq) <= 20:
                payload = {"qq": qq}
                name = mention_display(part.get("name"))
                if name:
                    payload["name"] = name
                segments.append({"type": "at", "data": payload})
            else:
                raise web.HTTPBadRequest(text="@对象无效")
        elif part_type == "face":
            face_id = face_id_of(part.get("id"))
            if face_id is None:
                raise web.HTTPBadRequest(text="表情无效")
            segments.append({"type": "face", "data": {"id": str(face_id)}})
        else:
            raise web.HTTPBadRequest(text="不支持的消息段")
    return segments


def has_outgoing_content(segments):
    for segment in segments:
        if segment["type"] == "reply":
            continue
        if segment["type"] == "text" and not segment["data"]["text"].strip():
            continue
        return True
    return False


def reply_segment(db, account, kind, peer, reply_to):
    if isinstance(reply_to, bool) or not isinstance(reply_to, (str, int)):
        raise web.HTTPBadRequest(text="回复目标无效")
    reply_to = str(reply_to).strip()
    if not reply_to.isdigit() or reply_to == "0" or len(reply_to) > 20:
        raise web.HTTPBadRequest(text="回复目标无效")
    row = db.execute("""SELECT sender, timestamp, segments FROM messages
        WHERE account=? AND kind=? AND peer=? AND source_message_id=?
        ORDER BY id DESC LIMIT 1""", (account, kind, peer, reply_to)).fetchone()
    if not row:
        raise web.HTTPBadRequest(text="只能回复本会话里已保存的消息")
    payload = {"id": reply_to}
    if isinstance(row[0], str) and row[0].isdigit():
        payload["qq"] = row[0]
    if isinstance(row[1], int) and row[1] > 0:
        payload["time"] = row[1]
    try:
        stored = json.loads(row[2])
    except (TypeError, ValueError):
        stored = []
    preview = preview_text(stored)
    if preview:
        payload["text"] = preview
    return {"type": "reply", "data": payload}


def decode_image(value):
    if not isinstance(value, str) or len(value) > ((MAX_IMAGE_BYTES + 2) // 3) * 4:
        raise web.HTTPBadRequest(text="图片过大或格式无效")
    try:
        raw = base64.b64decode(value, validate=True)
    except (ValueError, binascii.Error):
        raise web.HTTPBadRequest(text="图片编码无效")
    if not raw or len(raw) > MAX_IMAGE_BYTES or not image_type(raw):
        raise web.HTTPBadRequest(text="只支持不超过 4 MB 的 PNG、JPEG、GIF 或 WebP 图片")
    return raw


def database():
    DATA.mkdir(parents=True, exist_ok=True, mode=0o700)
    db = sqlite3.connect(DATA / "messages.sqlite3")
    db.execute("PRAGMA journal_mode=WAL")
    db.execute("""CREATE TABLE IF NOT EXISTS messages (
        id INTEGER PRIMARY KEY, event_key TEXT UNIQUE, account TEXT NOT NULL,
        kind TEXT NOT NULL, peer TEXT NOT NULL, sender TEXT NOT NULL,
        display_name TEXT NOT NULL, timestamp INTEGER NOT NULL,
        segments TEXT NOT NULL, direction TEXT NOT NULL,
        delivery TEXT NOT NULL DEFAULT 'received', source_message_id TEXT,
        sequence INTEGER
    )""")
    columns = {row[1] for row in db.execute("PRAGMA table_info(messages)")}
    if "source_message_id" not in columns:
        db.execute("ALTER TABLE messages ADD COLUMN source_message_id TEXT")
    if "sequence" not in columns:
        db.execute("ALTER TABLE messages ADD COLUMN sequence INTEGER")
    db.execute("CREATE INDEX IF NOT EXISTS messages_conversation ON messages(account, kind, peer, id)")
    db.execute("CREATE INDEX IF NOT EXISTS messages_source ON messages(account, kind, peer, source_message_id)")
    db.execute("CREATE INDEX IF NOT EXISTS messages_sequence ON messages(account, kind, peer, sequence)")
    backfill_sequences(db)
    db.execute("CREATE TABLE IF NOT EXISTS metadata (key TEXT PRIMARY KEY, value TEXT NOT NULL)")
    db.execute("""CREATE TABLE IF NOT EXISTS contacts (
        account TEXT NOT NULL, kind TEXT NOT NULL, peer TEXT NOT NULL, name TEXT NOT NULL,
        PRIMARY KEY(account, kind, peer))""")
    db.execute("""CREATE TABLE IF NOT EXISTS message_media (
        message_id INTEGER NOT NULL, segment_index INTEGER NOT NULL, content_type TEXT NOT NULL,
        data BLOB NOT NULL, PRIMARY KEY(message_id, segment_index))""")
    db.commit()
    return db


def message_parts(event):
    kind = event.get("message_type")
    if kind not in ("private", "group") or not event.get("self_id"):
        return None
    sender = str(event.get("user_id", ""))
    if kind == "private" and sender == str(event["self_id"]):
        # QQNT self events do not currently include the private peer.
        return None
    peer = str(event.get("group_id") if kind == "group" else sender)
    if not sender or not peer or peer == "None":
        return None
    account = str(event["self_id"])
    msgid = str(event.get("message_id", ""))
    sequence = sequence_of(event.get("real_id"))
    key = (f"{account}:{kind}:{peer}:seq:{sequence}" if sequence
           else f"{account}:{kind}:{peer}:id:{msgid}" if msgid else None)
    sender_info = event.get("sender") or {}
    segments = event.get("message", [])
    if isinstance(segments, str):
        segments = [{"type": "text", "data": {"text": segments}}]
    if not isinstance(segments, list):
        segments = []
    return (key, account, kind, peer, sender,
            str(sender_info.get("card") or sender_info.get("nickname") or sender),
            int(event.get("time") or time.time()), json.dumps(segments, ensure_ascii=False),
            "out" if sender == account else "in", msgid or None, sequence)


def save_event(db, event):
    parts = message_parts(event)
    if not parts:
        return False
    source_id = parts[9]
    if source_id and db.execute("""SELECT 1 FROM messages WHERE account=? AND kind=? AND peer=?
        AND source_message_id=?""", (parts[1], parts[2], parts[3], source_id)).fetchone():
        return False
    cur = db.execute("""INSERT OR IGNORE INTO messages
        (event_key,account,kind,peer,sender,display_name,timestamp,segments,direction,source_message_id,sequence)
        VALUES (?,?,?,?,?,?,?,?,?,?,?)""", parts)
    db.commit()
    return cur.rowcount > 0


def authorized(request):
    token = request.cookies.get("ds_session", "")
    session = request.app["sessions"].get(token)
    if not session or session["expires"] < time.time():
        request.app["sessions"].pop(token, None)
        return False
    return True


@web.middleware
async def guard(request, handler):
    if request.path.startswith("/api/") and request.path not in ("/api/login", "/api/session"):
        if not authorized(request):
            raise web.HTTPUnauthorized(text="需要登录")
        if request.method not in ("GET", "HEAD"):
            session = request.app["sessions"][request.cookies["ds_session"]]
            if not hmac.compare_digest(request.headers.get("X-CSRF-Token", ""), session["csrf"]):
                raise web.HTTPForbidden(text="请求验证失败")
    response = await handler(request)
    response.headers["X-Content-Type-Options"] = "nosniff"
    response.headers["Referrer-Policy"] = "no-referrer"
    response.headers["Content-Security-Policy"] = "default-src 'self'; connect-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'; frame-ancestors 'none'; base-uri 'none'"
    if request.path.startswith("/api/avatars/"):
        response.headers["Cache-Control"] = "private, max-age=3600"
    elif request.path.startswith("/api/"):
        response.headers["Cache-Control"] = "no-store"
    return response


async def session_info(request):
    if not authorized(request):
        return web.json_response({"authenticated": False})
    session = request.app["sessions"][request.cookies["ds_session"]]
    return web.json_response({"authenticated": True, "csrf": session["csrf"]})


async def login(request):
    ip = request.remote or "unknown"
    now = time.monotonic()
    attempts = [t for t in request.app["attempts"].get(ip, []) if now - t < 60]
    if len(attempts) >= 5:
        raise web.HTTPTooManyRequests(text="登录尝试过多，请稍后再试")
    request.app["attempts"][ip] = attempts + [now]
    try:
        payload = await request.json()
    except (ValueError, json.JSONDecodeError):
        raise web.HTTPBadRequest(text="请求格式无效")
    if not isinstance(payload, dict):
        raise web.HTTPBadRequest(text="请求格式无效")
    password = payload.get("password", "")
    if not isinstance(password, str) or not hmac.compare_digest(
        hashlib.sha256(password.encode()).digest(), hashlib.sha256(ADMIN_PASSWORD.encode()).digest()
    ):
        raise web.HTTPUnauthorized(text="密码错误")
    request.app["attempts"].pop(ip, None)
    token, csrf = secrets.token_urlsafe(32), secrets.token_urlsafe(32)
    request.app["sessions"][token] = {"csrf": csrf, "expires": time.time() + SESSION_SECONDS}
    response = web.json_response({"authenticated": True, "csrf": csrf})
    response.set_cookie("ds_session", token, httponly=True, secure=SECURE_COOKIE,
                        samesite="Strict", max_age=SESSION_SECONDS, path="/")
    return response


async def logout(request):
    request.app["sessions"].pop(request.cookies.get("ds_session", ""), None)
    response = web.json_response({"ok": True})
    response.del_cookie("ds_session", path="/")
    return response


async def qr_image(request):
    if MANAGEMENT_URL and MANAGEMENT_TOKEN:
        result = await management_action(request.app, "qr")
        try:
            image = base64.b64decode(result.get("png_base64", ""), validate=True)
        except (ValueError, binascii.Error):
            raise web.HTTPBadGateway(text="二维码响应无效")
        if len(image) > 2 * 1024 * 1024 or not image.startswith(b"\x89PNG\r\n\x1a\n"):
            raise web.HTTPBadGateway(text="二维码响应无效")
        return web.Response(body=image, content_type="image/png", headers={"Cache-Control": "no-store"})
    if not QR_FILE:
        raise web.HTTPNotFound(text="未配置 QQNT 管理接口或二维码文件")
    try:
        path = Path(QR_FILE)
        image = path.read_bytes()
        if len(image) > 2 * 1024 * 1024 or not image.startswith(b"\x89PNG\r\n\x1a\n"):
            raise ValueError("invalid PNG")
    except (OSError, ValueError):
        raise web.HTTPNotFound(text="暂无登录二维码")
    return web.Response(body=image, content_type="image/png", headers={"Cache-Control": "no-store"})


async def action(app, name, params=None):
    headers = {"Authorization": f"Bearer {ONEBOT_TOKEN}"} if ONEBOT_TOKEN else {}
    try:
        async with app["http"].post(f"{ONEBOT}/{name}", json=params or {}, headers=headers) as response:
            data = await response.json(content_type=None)
            if response.status != 200 or data.get("status") != "ok":
                message = data.get("message", "") if isinstance(data, dict) else ""
                if name == "qzone_list_feeds" and message == "QZone rejected the request (code -10000)":
                    raise web.HTTPBadGateway(text="QQ 空间动态接口暂时受限（-10000），请稍后重试")
                raise web.HTTPBadGateway(text="OneBot 请求失败")
            result = data.get("data")
            if name == "get_login_info" and isinstance(result, dict) and result.get("user_id"):
                remember_account(app, str(result["user_id"]))
            return result
    except (asyncio.TimeoutError, ClientError, OSError, ValueError):
        raise web.HTTPBadGateway(text="OneBot 无法连接或响应无效")


async def management_action(app, name, params=None):
    if not MANAGEMENT_URL or not MANAGEMENT_TOKEN:
        raise web.HTTPServiceUnavailable(text="未配置 QQNT 管理接口")
    headers = {"Authorization": f"Bearer {MANAGEMENT_TOKEN}"}
    try:
        method = app["http"].get if params is None else app["http"].post
        kwargs = {"headers": headers}
        if params is not None:
            kwargs["json"] = params
        async with method(f"{MANAGEMENT_URL}/management/{name}", **kwargs) as response:
            data = await response.json(content_type=None)
            if response.status != 200:
                raise web.HTTPBadGateway(text="QQNT 管理接口鉴权或连接失败")
            if data.get("status") != "ok":
                # Error text is produced by QQNT's management service and contains no config contents.
                raise web.HTTPBadRequest(text=str(data.get("message") or "管理请求失败")[:240])
            return data.get("data")
    except (asyncio.TimeoutError, ClientError, OSError, ValueError):
        raise web.HTTPBadGateway(text="QQNT 管理接口不可达")


async def management_proxy(request):
    name = request.match_info["operation"]
    allowed_get = {"status", "capabilities", "config", "logs", "suki"}
    allowed_post = {"validate", "save", "login/start", "logout", "suki/save"}
    if request.method == "GET" and name in allowed_get:
        return web.json_response(await management_action(request.app, name))
    if request.method == "POST" and name in allowed_post:
        payload = await request.json()
        if not isinstance(payload, dict):
            raise web.HTTPBadRequest(text="请求格式无效")
        if name == "login/start" and await qqnt_sign_health(request.app) in ("unavailable", "unhealthy"):
            raise web.HTTPServiceUnavailable(text="QQNT 使用的签名服务不可用，请先设置或部署签名服务")
        return web.json_response(await management_action(request.app, name, payload))
    raise web.HTTPNotFound()


async def qsign_management_proxy(request):
    management_token = request.app["qsign_installer"].management_token
    if not management_token:
        raise web.HTTPServiceUnavailable(text="未配置签名服务管理令牌")
    operation = request.match_info["operation"]
    get_allowed = {"config", "capabilities", "status"}
    post_allowed = {"validate", "save"}
    if request.method == "GET" and operation in get_allowed:
        method, kwargs = request.app["http"].get, {}
    elif request.method == "POST" and operation in post_allowed:
        payload = await request.json()
        if not isinstance(payload, dict):
            raise web.HTTPBadRequest(text="请求格式无效")
        method, kwargs = request.app["http"].post, {"json": payload}
    else:
        raise web.HTTPNotFound()
    try:
        async with method(f"{QSIGN_URL}/management/v1/{operation}",
                          headers={"Authorization": f"Bearer {management_token}"}, **kwargs) as response:
            data = await response.json(content_type=None)
            if response.status == 409:
                raise web.HTTPConflict(text="签名服务配置已被修改，请重新加载")
            if response.status != 200:
                raise web.HTTPBadGateway(text="签名服务管理请求失败")
            return web.json_response(data)
    except (asyncio.TimeoutError, ClientError, OSError, ValueError):
        raise web.HTTPBadGateway(text="签名服务管理接口不可达")


async def qsign_install_status(request):
    return web.json_response(request.app["qsign_installer"].snapshot())


async def qsign_install_start(request):
    try:
        await request.app["qsign_installer"].begin()
    except ValueError as exc:
        raise web.HTTPBadRequest(text=str(exc))
    return web.json_response(request.app["qsign_installer"].snapshot(), status=202)


async def qqnt_sign_health(app):
    """Check the effective QQNT signer, when the WebUI can address it reliably."""
    try:
        managed = await management_action(app, "status")
    except web.HTTPException:
        return "unknown"
    try:
        sign_url = managed.get("sign_url") if isinstance(managed, dict) else None
        if not isinstance(sign_url, str) or not sign_url or managed.get("sign_url_hidden"):
            return "unknown"
        signer = urlsplit(sign_url)
        manager = urlsplit(MANAGEMENT_URL)
        if signer.scheme not in ("http", "https") or not signer.hostname or signer.username or signer.password:
            return "unknown"
        if signer.hostname in ("127.0.0.1", "localhost", "::1") and manager.hostname not in ("127.0.0.1", "localhost", "::1"):
            return "unknown"
        path = signer.path.rstrip("/")
        path = (path[:-5] if path.endswith("/sign") else "") + "/healthz"
        health_url = urlunsplit((signer.scheme, signer.netloc, path, "", ""))
        async with app["http"].get(health_url, timeout=ClientTimeout(total=3), allow_redirects=False) as response:
            if response.status == 200:
                return "healthy"
            return "unhealthy" if response.status >= 500 else "unknown"
    except (asyncio.TimeoutError, ClientError, OSError, ValueError):
        return "unavailable"


async def status(request):
    result = {"qq": "unknown", "onebot": "unavailable", "qsign": "unavailable",
              "event_stream": request.app["connected"]}
    try:
        qq_status = await action(request.app, "get_status")
        result.update(onebot="available", qq="online" if qq_status and qq_status.get("online") else "offline",
                      account=None, version=None)
        try:
            result["account"] = await action(request.app, "get_login_info")
        except web.HTTPException:
            pass
        try:
            result["version"] = await action(request.app, "get_version_info")
        except web.HTTPException:
            pass
    except web.HTTPException:
        pass
    try:
        async with request.app["http"].get(f"{QSIGN_URL}/healthz") as response:
            result["qsign"] = "healthy" if response.status == 200 else "unhealthy"
        management_token = request.app["qsign_installer"].management_token
        if management_token:
            async with request.app["http"].get(
                f"{QSIGN_URL}/management/v1/status",
                headers={"Authorization": f"Bearer {management_token}"},
            ) as response:
                if response.status == 200:
                    result["qsign_management"] = await response.json()
                else:
                    result["qsign_management_error"] = "管理接口不可用或鉴权失败"
    except (asyncio.TimeoutError, ClientError, OSError):
        pass
    result["login_sign"] = await qqnt_sign_health(request.app)
    return web.json_response(result)


def record_log(app, level, source, message, category="service"):
    timestamp_ms = time.time_ns() // 1_000_000
    app["logs"].append({"time": timestamp_ms // 1000, "time_ms": timestamp_ms, "level": level,
                        "source": source, "category": category, "message": message})


async def logs(request):
    items = list(request.app["logs"])
    qqnt_available = False
    qqnt_dropped = None
    if MANAGEMENT_URL and MANAGEMENT_TOKEN:
        try:
            result = await management_action(request.app, "logs")
            if isinstance(result, dict) and isinstance(result.get("items"), list):
                items.extend(result["items"])
                qqnt_available = True
                if isinstance(result.get("dropped"), int) and result["dropped"] >= 0:
                    qqnt_dropped = result["dropped"]
        except web.HTTPException:
            pass
    def event_time(item):
        value = item.get("time_ms")
        if isinstance(value, (int, float)):
            return value
        value = item.get("time", 0)
        return value * 1000 if isinstance(value, (int, float)) else 0
    ordered = sorted(enumerate(items), key=lambda pair: (event_time(pair[1]), pair[0]), reverse=True)
    return web.json_response({"items": [item for _, item in ordered[:1200]], "qqnt_available": qqnt_available, "qqnt_dropped": qqnt_dropped})


async def conversations(request):
    db = request.app["db"]
    rows = db.execute("""SELECT m.kind, m.peer,
        COALESCE(c.name, CASE WHEN m.kind='private' AND m.direction='in' THEN m.display_name ELSE m.peer END),
        m.timestamp, m.segments, m.direction
        FROM (
            SELECT kind, peer, display_name, timestamp, segments, direction, id, account,
                   ROW_NUMBER() OVER (PARTITION BY kind, peer ORDER BY timestamp DESC, id DESC) AS rn
            FROM messages WHERE account=?
        ) m
        LEFT JOIN contacts c ON c.account=m.account AND c.kind=m.kind AND c.peer=m.peer
        WHERE m.rn=1
        ORDER BY m.timestamp DESC, m.id DESC
        LIMIT 200""",
        (request.app["account"],)).fetchall()
    cache = {}
    account = request.app["account"]
    return web.json_response({"items": [{"kind": r[0], "peer": r[1], "name": r[2],
        "time": r[3], "message": present_segments(db, account, r[0], r[1], json.loads(r[4]), cache),
        "direction": r[5]} for r in rows]})


async def messages(request):
    kind, peer = request.match_info["kind"], request.match_info["peer"]
    if kind not in ("private", "group") or not peer.isdigit():
        raise web.HTTPBadRequest(text="会话无效")
    args = [request.app["account"], kind, peer]
    where = ""
    if "before_time" in request.query or "before_id" in request.query:
        try:
            before_time, before_id = int(request.query["before_time"]), int(request.query["before_id"])
            if before_time < 0 or before_id <= 0:
                raise ValueError()
        except (KeyError, ValueError):
            raise web.HTTPBadRequest(text="历史游标无效")
        where = " AND (timestamp < ? OR (timestamp = ? AND id < ?))"
        args.extend([before_time, before_time, before_id])
    rows = request.app["db"].execute("""SELECT id,sender,display_name,timestamp,segments,direction,delivery,source_message_id
        FROM messages WHERE account=? AND kind=? AND peer=?""" + where +
        " ORDER BY timestamp DESC,id DESC LIMIT 101", args).fetchall()
    has_more = len(rows) > 100
    rows = rows[:100]
    cache = {}
    account = request.app["account"]
    items = [{"id": r[0], "sender": r[1], "name": r[2], "time": r[3],
              "message": present_segments(request.app["db"], account, kind, peer, json.loads(r[4]), cache),
              "direction": r[5], "delivery": r[6], "source_id": r[7]} for r in reversed(rows)]
    cursor = {"time": items[0]["time"], "id": items[0]["id"]} if has_more and items else None
    return web.json_response({"items": items, "next_cursor": cursor})


async def fetch_image(app, ref):
    if not isinstance(ref, str):
        raise web.HTTPNotFound()
    if ref.startswith("base64://"):
        raw = decode_image(ref.removeprefix("base64://"))
    else:
        try:
            parsed = urlsplit(ref)
            port = parsed.port
        except ValueError:
            raise web.HTTPNotFound(text="图片来源不受支持")
        # Only the QQNT-resolved HTTPS media host is accepted; no redirects.
        if (parsed.scheme != "https" or parsed.hostname != "multimedia.nt.qq.com.cn"
                or parsed.username or parsed.password or port not in (None, 443)):
            raise web.HTTPNotFound(text="图片来源不受支持")
        try:
            async with app["http"].get(ref, allow_redirects=False) as response:
                if response.status != 200 or (response.content_length or 0) > MAX_IMAGE_BYTES:
                    raise web.HTTPBadGateway(text="图片获取失败")
                chunks = bytearray()
                async for chunk in response.content.iter_chunked(65536):
                    chunks.extend(chunk)
                    if len(chunks) > MAX_IMAGE_BYTES:
                        raise web.HTTPBadGateway(text="图片内容过大")
                raw = bytes(chunks)
        except (ClientError, asyncio.TimeoutError, OSError):
            raise web.HTTPBadGateway(text="图片获取失败")
        if len(raw) > MAX_IMAGE_BYTES or not image_type(raw):
            raise web.HTTPBadGateway(text="图片内容无效或过大")
    return raw


async def cache_message_images(app, message_id):
    row = app["db"].execute("SELECT segments FROM messages WHERE id=?", (message_id,)).fetchone()
    if not row:
        return
    for index, segment in enumerate(json.loads(row[0])):
        if not isinstance(segment, dict) or segment.get("type") != "image":
            continue
        if app["db"].execute("SELECT 1 FROM message_media WHERE message_id=? AND segment_index=?",
                             (message_id, index)).fetchone():
            continue
        data = segment.get("data") or {}
        if not isinstance(data, dict):
            continue
        try:
            raw = await fetch_image(app, data.get("url") or data.get("file") or "")
        except web.HTTPException:
            continue
        app["db"].execute("INSERT OR IGNORE INTO message_media(message_id,segment_index,content_type,data) VALUES(?,?,?,?)",
                          (message_id, index, image_type(raw), raw))
        app["db"].commit()


def queue_media(app, message_id):
    try:
        app["media_queue"].put_nowait(message_id)
    except asyncio.QueueFull:
        # The image can still be requested on demand while the upstream URL remains valid.
        pass


async def media_worker(app):
    while True:
        message_id = await app["media_queue"].get()
        try:
            await cache_message_images(app, message_id)
        except (TypeError, ValueError, sqlite3.Error):
            pass
        finally:
            app["media_queue"].task_done()


async def message_image(request):
    try:
        message_id, index = int(request.match_info["id"]), int(request.match_info["index"])
        if index < 0:
            raise ValueError()
    except ValueError:
        raise web.HTTPBadRequest(text="图片标识无效")
    row = request.app["db"].execute("SELECT segments FROM messages WHERE id=? AND account=?",
                                   (message_id, request.app["account"])).fetchone()
    if not row:
        raise web.HTTPNotFound()
    segments = json.loads(row[0])
    if index >= len(segments) or not isinstance(segments[index], dict) or segments[index].get("type") != "image":
        raise web.HTTPNotFound()
    cached = request.app["db"].execute("SELECT data FROM message_media WHERE message_id=? AND segment_index=?",
                                       (message_id, index)).fetchone()
    if cached:
        raw = cached[0]
    else:
        data = segments[index].get("data") or {}
        if not isinstance(data, dict):
            raise web.HTTPNotFound()
        raw = await fetch_image(request.app, data.get("url") or data.get("file") or "")
        request.app["db"].execute("INSERT OR IGNORE INTO message_media(message_id,segment_index,content_type,data) VALUES(?,?,?,?)",
                                  (message_id, index, image_type(raw), raw))
        request.app["db"].commit()
    return web.Response(body=raw, content_type=image_type(raw), headers={"Cache-Control": "private, no-store"})


async def sync_history(request):
    kind, peer = request.match_info["kind"], request.match_info["peer"]
    if kind not in ("private", "group") or not peer.isdigit():
        raise web.HTTPBadRequest(text="会话无效")
    login_data = await action(request.app, "get_login_info")
    if not login_data or not login_data.get("user_id"):
        raise web.HTTPConflict(text="QQ 未在线")
    account = str(login_data["user_id"])
    params = {"user_id" if kind == "private" else "group_id": int(peer), "count": 20}
    if kind == "group":
        latest = request.app["db"].execute("""SELECT source_message_id FROM messages
            WHERE account=? AND kind='group' AND peer=? AND source_message_id IS NOT NULL
            ORDER BY timestamp DESC,id DESC LIMIT 1""", (account, peer)).fetchone()
        if not latest:
            raise web.HTTPConflict(text="尚无可定位的群消息，无法确定历史序号")
        try:
            message_id = int(latest[0])
            detail = await action(request.app, "get_msg", {"message_id": message_id})
            sequence = int((detail or {}).get("real_id", 0))
        except (ValueError, TypeError, web.HTTPException):
            raise web.HTTPConflict(text="群消息序号不可用；收到新消息后可重试")
        if sequence <= 0:
            raise web.HTTPConflict(text="群消息序号不可用；收到新消息后可重试")
        params["message_seq"] = sequence
    result = await action(request.app, "get_friend_msg_history" if kind == "private" else "get_group_msg_history", params)
    added = 0
    for item in (result or {}).get("messages", []):
        if not isinstance(item, dict) or not item.get("message_id"):
            continue
        sender = item.get("sender") or {}
        sender_id = str(sender.get("user_id") or item.get("user_id") or "")
        segments = item.get("message", [])
        if isinstance(segments, str):
            segments = [{"type": "text", "data": {"text": segments}}]
        if not isinstance(segments, list):
            continue
        sequence = sequence_of(item.get("real_id"))
        key = (f"{account}:{kind}:{peer}:seq:{sequence}" if sequence
               else f"{account}:{kind}:{peer}:id:{item['message_id']}")
        source_id = str(item["message_id"])
        if request.app["db"].execute("""SELECT 1 FROM messages WHERE account=? AND kind=? AND peer=?
            AND source_message_id=?""", (account, kind, peer, source_id)).fetchone():
            continue
        row = (key, account, kind, peer, sender_id,
               str(sender.get("card") or sender.get("nickname") or sender_id),
               int(item.get("time") or 0), json.dumps(segments, ensure_ascii=False),
               "out" if sender_id == account else "in", source_id, sequence)
        cursor = request.app["db"].execute("""INSERT OR IGNORE INTO messages
            (event_key,account,kind,peer,sender,display_name,timestamp,segments,direction,source_message_id,sequence)
            VALUES (?,?,?,?,?,?,?,?,?,?,?)""", row)
        added += cursor.rowcount
        if cursor.rowcount:
            queue_media(request.app, cursor.lastrowid)
    request.app["db"].commit()
    return web.json_response({"added": added})


async def send_message(request):
    kind, peer = request.match_info["kind"], request.match_info["peer"]
    if kind not in ("private", "group") or not peer.isdigit():
        raise web.HTTPBadRequest(text="会话无效")
    data = await request.json()
    if not isinstance(data, dict):
        raise web.HTTPBadRequest(text="请求格式无效")
    image = data.get("image")
    segments = normalize_parts(data, kind)
    raw_image = decode_image(image) if image else None
    if not has_outgoing_content(segments) and raw_image is None:
        raise web.HTTPBadRequest(text="请输入不超过 4000 字的消息、表情或图片")
    login_data = await action(request.app, "get_login_info")
    if not login_data or not login_data.get("user_id"):
        raise web.HTTPConflict(text="QQ 未在线")
    account = str(login_data["user_id"])
    reply_to = data.get("reply_to")
    if reply_to not in (None, ""):
        segments.insert(0, reply_segment(request.app["db"], account, kind, peer, reply_to))
    if raw_image is not None:
        segments.append({"type": "image", "data": {"file": "base64://" + base64.b64encode(raw_image).decode("ascii")}})
    params = {"user_id" if kind == "private" else "group_id": int(peer),
              "message": segments}
    result = await action(request.app, "send_private_msg" if kind == "private" else "send_group_msg", params)
    event = {"self_id": login_data["user_id"], "user_id": login_data["user_id"],
             "group_id": int(peer) if kind == "group" else None, "message_type": kind,
             "message_id": (result or {}).get("message_id"), "time": int(time.time()),
             "sender": {"nickname": "我"}, "message": params["message"]}
    if kind == "private":
        event["user_id"] = int(peer)
    parts = message_parts(event)
    if parts:
        parts = (*parts[:8], "out", parts[9], parts[10])
        cursor = request.app["db"].execute("""INSERT OR IGNORE INTO messages
            (event_key,account,kind,peer,sender,display_name,timestamp,segments,direction,source_message_id,sequence,delivery)
            VALUES (?,?,?,?,?,?,?,?,?,?,?,'sent')""", parts)
        request.app["db"].commit()
        if cursor.rowcount:
            queue_media(request.app, cursor.lastrowid)
    return web.json_response({"ok": True})


AVATAR_HOSTS = {"q1.qlogo.cn", "q.qlogo.cn", "thirdqq.qlogo.cn", "p.qlogo.cn"}
AVATAR_BYTES = 512 * 1024


def avatar_url(kind, peer):
    if kind == "user":
        return f"https://q1.qlogo.cn/g?b=qq&nk={peer}&s=100"
    if kind == "group":
        return f"https://p.qlogo.cn/gh/{peer}/{peer}/100"
    raise web.HTTPNotFound(text="暂无头像")


def avatar_allowed(app, kind, peer):
    account = app.get("account") or ""
    if not account:
        return False
    if kind == "user" and peer == account:
        return True
    db = app["db"]
    if kind == "group":
        query = """SELECT 1 FROM contacts WHERE account=? AND kind='group' AND peer=?
            UNION ALL SELECT 1 FROM messages WHERE account=? AND kind='group' AND peer=? LIMIT 1"""
        args = (account, peer, account, peer)
    else:
        query = """SELECT 1 FROM contacts WHERE account=? AND kind='private' AND peer=?
            UNION ALL SELECT 1 FROM messages WHERE account=? AND (peer=? OR sender=?) LIMIT 1"""
        args = (account, peer, account, peer, peer)
    return db.execute(query, args).fetchone() is not None


def next_avatar_url(current, location):
    try:
        target = urlsplit(urljoin(current, location))
        port = target.port
    except ValueError:
        raise web.HTTPBadGateway(text="头像获取失败")
    host = (target.hostname or "").lower()
    if (target.scheme != "https" or host not in AVATAR_HOSTS or target.username or target.password
            or port not in (None, 443)):
        raise web.HTTPBadGateway(text="头像获取失败")
    return urlunsplit((target.scheme, target.netloc, target.path, target.query, ""))


async def fetch_avatar_bytes(app, kind, peer):
    cache = app.setdefault("avatars", {})
    key = kind + ":" + peer
    cached = cache.get(key)
    if cached and cached[0] > time.time():
        return cached[1], cached[2]
    lock = app.setdefault("avatar_lock", asyncio.Semaphore(4))
    async with lock:
        cached = cache.get(key)
        if cached and cached[0] > time.time():
            return cached[1], cached[2]
        url = avatar_url(kind, peer)
        for _ in range(4):
            try:
                async with app["http"].get(url, allow_redirects=False) as response:
                    if response.status in (301, 302, 303, 307, 308):
                        url = next_avatar_url(url, response.headers.get("Location", ""))
                        continue
                    if response.status != 200 or (response.content_length or 0) > AVATAR_BYTES:
                        raise web.HTTPBadGateway(text="头像获取失败")
                    chunks = bytearray()
                    async for chunk in response.content.iter_chunked(16384):
                        chunks.extend(chunk)
                        if len(chunks) > AVATAR_BYTES:
                            raise web.HTTPBadGateway(text="头像获取失败")
                    raw = bytes(chunks)
            except (ClientError, asyncio.TimeoutError, OSError):
                raise web.HTTPBadGateway(text="头像获取失败")
            content_type = image_type(raw)
            if not content_type:
                raise web.HTTPBadGateway(text="头像获取失败")
            if len(cache) > 300:
                cache.clear()
            cache[key] = (time.time() + 6 * 3600, content_type, raw)
            return content_type, raw
        raise web.HTTPBadGateway(text="头像获取失败")


async def avatar(request):
    kind, peer = request.match_info["kind"], request.match_info["peer"]
    if kind not in ("user", "group") or not peer.isdigit() or not 5 <= len(peer) <= 12:
        raise web.HTTPBadRequest(text="头像标识无效")
    if not avatar_allowed(request.app, kind, peer):
        raise web.HTTPNotFound(text="暂无头像")
    content_type, raw = await fetch_avatar_bytes(request.app, kind, peer)
    return web.Response(body=raw, content_type=content_type, headers={"Cache-Control": "private, max-age=3600"})


async def console_settings(request):
    # Presence only. Addresses and credentials stay on the server.
    return web.json_response({
        "onebot_token_set": bool(ONEBOT_TOKEN),
        "management_configured": bool(MANAGEMENT_URL and MANAGEMENT_TOKEN),
        "qsign_url_overridden": "DEEPSUKI_QSIGN_URL" in os.environ,
        "qsign_management_configured": bool(request.app["qsign_installer"].management_token),
        "secure_cookie": SECURE_COOKIE,
        "qr_file_configured": bool(QR_FILE),
        "onebot_ws_override": bool(ONEBOT_WS_URL),
    })


async def contacts(request):
    result = {}
    for key, name in (("friends", "get_friend_list"), ("groups", "get_group_list")):
        try:
            result[key] = await action(request.app, name) or []
        except web.HTTPException:
            result[key] = []
    if request.app["account"]:
        rows = []
        for item in result["friends"]:
            if isinstance(item, dict) and item.get("user_id"):
                rows.append((request.app["account"], "private", str(item["user_id"]),
                             str(item.get("remark") or item.get("nickname") or item["user_id"])))
        for item in result["groups"]:
            if isinstance(item, dict) and item.get("group_id"):
                rows.append((request.app["account"], "group", str(item["group_id"]),
                             str(item.get("group_name") or item["group_id"])))
        request.app["db"].executemany("INSERT OR REPLACE INTO contacts(account,kind,peer,name) VALUES(?,?,?,?)", rows)
        request.app["db"].commit()
    return web.json_response(result)


async def group_members(request):
    peer = request.match_info["peer"]
    if not peer.isdigit():
        raise web.HTTPBadRequest(text="会话无效")
    result = await action(request.app, "get_group_member_list", {"group_id": int(peer)})
    if not isinstance(result, list):
        raise web.HTTPBadGateway(text="群成员列表无效")
    members = []
    for item in result[:3000]:
        if not isinstance(item, dict) or item.get("user_id") in (None, ""):
            continue
        user_id = str(item["user_id"])
        if not user_id.isdigit() or user_id == "0":
            continue
        card = item.get("card")
        nickname = item.get("nickname")
        name = clean_name(card) if isinstance(card, str) else ""
        if not name and isinstance(nickname, str):
            name = clean_name(nickname)
        members.append({"user_id": user_id, "name": name or user_id})
    return web.json_response({"members": members})


def parse_qzone_object(result):
    body = (result or {}).get("body", "")
    if not isinstance(body, str):
        raise web.HTTPBadGateway(text="空间响应格式无效")
    try:
        parsed = json.loads(body)
    except ValueError:
        start, end = body.find("("), body.rfind(")")
        if start < 0 or end <= start:
            raise web.HTTPBadGateway(text="空间响应格式无效")
        try:
            parsed = json.loads(body[start + 1:end])
        except ValueError:
            raise web.HTTPBadGateway(text="空间响应格式无效")
    if not isinstance(parsed, dict) or parsed.get("code") != 0:
        raise web.HTTPBadGateway(text="空间接口返回错误")
    return parsed


def parse_qzone_page(result):
    return parse_qzone_object(result).get("data")


ZONE_TID = re.compile(r"[0-9A-Za-z_-]{1,64}$")
FEED_IMAGE_HOSTS = ("photo.store.qq.com", "qpic.cn")


def zone_text(value, limit):
    if not isinstance(value, str):
        return ""
    text = value.replace("\r\n", "\n").replace("\r", "\n")
    text = re.sub(r"(?i)<br\s*/?>", "\n", text)
    text = re.sub(r"<[^>]*>", "", text)
    text = html.unescape(text)
    text = "".join(ch for ch in text if ch in "\n\t" or ord(ch) >= 32)
    return text.strip()[:limit]


def zone_time(value):
    if isinstance(value, bool):
        return None
    if isinstance(value, (int, float)):
        number = int(value)
    elif isinstance(value, str) and value.isdigit():
        number = int(value)
    else:
        return None
    if number > 10_000_000_000:
        number //= 1000
    if number < 1_000_000_000 or number > 4_000_000_000:
        return None
    return number


def zone_user_id(value):
    text = str(value) if isinstance(value, int) and not isinstance(value, bool) else value if isinstance(value, str) else ""
    return text if text.isdigit() and text != "0" and len(text) <= 12 else ""


def remember_feed_image(app, raw, now):
    if not isinstance(raw, str) or not raw or len(raw) > 2000:
        return None
    try:
        url = urlsplit(raw.strip())
    except ValueError:
        return None
    host = (url.hostname or "").lower().rstrip(".")
    if (url.scheme not in ("http", "https") or not host or url.username or url.password or
            url.port not in (None, 80, 443)):
        return None
    if not any(host == suffix or host.endswith("." + suffix) for suffix in FEED_IMAGE_HOSTS):
        return None
    cache = app["qzone_photos"]
    for key in list(cache):
        if cache[key]["expires"] < now:
            del cache[key]
    while len(cache) > 400:
        del cache[next(iter(cache))]
    handle = secrets.token_urlsafe(18)
    cache[handle] = {"url": urlunsplit(("https", host, url.path, url.query, "")),
                     "account": app["account"], "expires": now + 300}
    return handle


def normalize_feeds(app, parsed, pos):
    msglist = parsed.get("msglist") or []
    if not isinstance(msglist, list):
        raise web.HTTPBadGateway(text="说说列表格式无效")
    now = time.time()
    items = []
    for item in msglist[:20]:
        if not isinstance(item, dict):
            continue
        tid = item.get("tid")
        if not isinstance(tid, str) or not ZONE_TID.fullmatch(tid):
            continue
        images = []
        pics = item.get("pic") if isinstance(item.get("pic"), list) else []
        for pic in pics[:9]:
            if not isinstance(pic, dict):
                continue
            handle = None
            for key in ("url2", "url3", "url1", "url", "smallurl"):
                handle = remember_feed_image(app, pic.get(key), now)
                if handle:
                    break
            if handle:
                images.append(handle)
        content = zone_text(item.get("content"), 4000)
        if not content and not images:
            continue
        comments = []
        raw_comments = item.get("commentlist") if isinstance(item.get("commentlist"), list) else []
        for comment in raw_comments[:30]:
            if not isinstance(comment, dict):
                continue
            comment_text = zone_text(comment.get("content"), 1000)
            if not comment_text:
                continue
            comment_id = comment.get("tid")
            comments.append({
                "id": comment_id if isinstance(comment_id, str) and ZONE_TID.fullmatch(comment_id) else "",
                "content": comment_text,
                "name": zone_text(comment.get("name") or comment.get("nick"), 40),
                "user_id": zone_user_id(comment.get("uin")),
                "time": zone_time(comment.get("createTime")),
            })
        items.append({
            "tid": tid,
            "content": content,
            "time": zone_time(item.get("createTime")),
            "name": zone_text(item.get("name") or item.get("nickname"), 40),
            "user_id": zone_user_id(item.get("uin")),
            "source": zone_text(item.get("source_name"), 24),
            "images": images,
            "comments": comments,
        })
    shown = msglist[:20]
    return {"items": items, "next_pos": pos + len(shown), "has_more": len(shown) >= 20}


async def qzone_feeds(request):
    raw_pos = request.rel_url.query.get("pos", "0")
    if not raw_pos.isdigit() or int(raw_pos) > 500:
        raise web.HTTPBadRequest(text="分页位置无效")
    pos = int(raw_pos)
    await action(request.app, "get_login_info")
    parsed = parse_qzone_object(await action(request.app, "qzone_list_feeds", {"pos": pos}))
    return web.json_response(normalize_feeds(request.app, parsed, pos))


async def qzone_albums(request):
    await action(request.app, "get_login_info")
    return web.json_response({"data": parse_qzone_page(await action(request.app, "qzone_list_albums"))})


async def qzone_photos(request):
    album_id = request.match_info["album_id"]
    if not album_id or len(album_id) > 200:
        raise web.HTTPBadRequest(text="相册标识无效")
    await action(request.app, "get_login_info")
    data = parse_qzone_page(await action(request.app, "qzone_list_photos", {"album_id": album_id}))
    if not isinstance(data, dict) or not isinstance(data.get("photoList"), list):
        raise web.HTTPBadGateway(text="空间照片列表格式无效")
    now = time.time()
    cache = request.app["qzone_photos"]
    for key in list(cache):
        if cache[key]["expires"] < now:
            del cache[key]
    while len(cache) > 400:
        del cache[next(iter(cache))]
    photos = []
    for item in data["photoList"][:100]:
        if not isinstance(item, dict):
            continue
        raw_url = item.get("pre") or item.get("url") or ""
        thumbnail = None
        if isinstance(raw_url, str):
            try:
                url = urlsplit(raw_url)
                if (url.scheme in ("http", "https") and url.hostname and
                    url.hostname.endswith(".photo.store.qq.com") and
                    not url.username and not url.password and url.port in (None, 80, 443)):
                    thumbnail = secrets.token_urlsafe(18)
                    cache[thumbnail] = {"url": urlunsplit(("https", url.hostname, url.path, url.query, "")),
                                        "account": request.app["account"], "expires": now + 300}
            except ValueError:
                pass
        photos.append({"id": str(item.get("lloc") or ""), "name": str(item.get("name") or ""),
                       "thumbnail": thumbnail})
    return web.json_response({"photos": photos, "total": data.get("totalInAlbum")})


async def qzone_thumbnail(request):
    entry = request.app["qzone_photos"].get(request.match_info["handle"])
    if not entry or entry["expires"] < time.time() or entry["account"] != request.app["account"]:
        raise web.HTTPNotFound()
    try:
        async with request.app["http"].get(entry["url"], allow_redirects=False,
                                           headers={"Referer": "https://user.qzone.qq.com/"}) as response:
            if response.status != 200 or (response.content_length or 0) > MAX_IMAGE_BYTES:
                raise web.HTTPBadGateway(text="照片加载失败")
            data = bytearray()
            async for chunk in response.content.iter_chunked(65536):
                data.extend(chunk)
                if len(data) > MAX_IMAGE_BYTES:
                    raise web.HTTPBadGateway(text="照片过大")
    except (ClientError, asyncio.TimeoutError, OSError):
        raise web.HTTPBadGateway(text="照片加载失败")
    content_type = image_type(data)
    if not content_type:
        raise web.HTTPBadGateway(text="照片内容无效")
    return web.Response(body=bytes(data), content_type=content_type, headers={"Cache-Control": "private, no-store"})


async def qzone_modify(request):
    operation = request.match_info["operation"]
    names = {"create_album": ("qzone_create_album", ("name", "description")),
             "delete_album": ("qzone_delete_album", ("album_id",)),
             "delete_photo": ("qzone_delete_photo", ("album_id", "photo_id")),
             "delete_post": ("qzone_delete", ("tid",)),
             "comment": ("qzone_comment", ("tid", "content", "user_id"))}
    if operation not in names:
        raise web.HTTPNotFound()
    body = await request.json()
    if not isinstance(body, dict):
        raise web.HTTPBadRequest(text="请求格式无效")
    name, keys = names[operation]
    params = {key: body[key] for key in keys if key in body}
    for key, value in params.items():
        if key == "user_id":
            if not isinstance(value, int) or isinstance(value, bool) or value <= 0:
                raise web.HTTPBadRequest(text="QQ 号无效")
        elif not isinstance(value, str) or len(value) > 4000:
            raise web.HTTPBadRequest(text="参数格式无效")
    return web.json_response({"ok": True, "data": await action(request.app, name, params)})


async def qzone_publish(request):
    body = await request.json()
    text = body.get("text", "") if isinstance(body, dict) else ""
    images = body.get("images", []) if isinstance(body, dict) else []
    visibility = body.get("visibility", "public") if isinstance(body, dict) else "public"
    if visibility not in ("public", "friends", "private"):
        raise web.HTTPBadRequest(text="可见范围无效")
    if not isinstance(images, list) or len(images) > 9:
        raise web.HTTPBadRequest(text="最多选择 9 张图片")
    if not isinstance(text, str) or len(text) > 4000 or (not text.strip() and not images):
        raise web.HTTPBadRequest(text="请输入不超过 4000 字的说说或选择图片")
    encoded = []
    total = 0
    for value in images:
        raw = decode_image(value)
        total += len(raw)
        if total > 4 * 1024 * 1024:
            raise web.HTTPBadRequest(text="图片总大小不能超过 4 MB")
        encoded.append("base64://" + base64.b64encode(raw).decode("ascii"))
    result = await action(request.app, "qzone_publish", {"content": text, "images": encoded, "visibility": visibility})
    return web.json_response({"ok": True, "data": result})


async def events_worker(app):
    parts = urlsplit(ONEBOT)
    ws_scheme = "wss" if parts.scheme == "https" else "ws"
    url = ONEBOT_WS_URL or f"{ws_scheme}://{parts.netloc}/event"
    headers = {"Authorization": f"Bearer {ONEBOT_TOKEN}"} if ONEBOT_TOKEN else {}
    while True:
        try:
            async with app["http"].ws_connect(url, headers=headers, heartbeat=25) as ws:
                app["connected"] = True
                record_log(app, "info", "onebot", "事件连接已建立")
                async for msg in ws:
                    if msg.type == WSMsgType.TEXT:
                        try:
                            event = json.loads(msg.data)
                            if event.get("post_type") == "message":
                                if event.get("self_id"):
                                    remember_account(app, str(event["self_id"]))
                                if save_event(app["db"], event):
                                    queue_media(app, app["db"].execute("SELECT last_insert_rowid()").fetchone()[0])
                        except (ValueError, TypeError):
                            pass
        except (ClientError, OSError, asyncio.TimeoutError):
            pass
        finally:
            if app["connected"]:
                record_log(app, "warn", "onebot", "事件连接已断开，可能存在消息缺口")
            app["connected"] = False
        await asyncio.sleep(5)


async def start(app):
    app["db"] = database()
    row = app["db"].execute("SELECT value FROM metadata WHERE key='account'").fetchone()
    app["account"] = row[0] if row else ""
    app["http"] = ClientSession(timeout=ClientTimeout(total=12))
    await app["qsign_installer"].ensure_running()
    app["media_queue"] = asyncio.Queue(maxsize=128)
    app["media_worker"] = asyncio.create_task(media_worker(app))
    app["worker"] = asyncio.create_task(events_worker(app))


def remember_account(app, account):
    if app["account"] != account:
        app["account"] = account
        app["db"].execute("INSERT OR REPLACE INTO metadata(key,value) VALUES('account',?)", (account,))
        app["db"].commit()


async def cleanup(app):
    app["worker"].cancel()
    app["media_worker"].cancel()
    await asyncio.gather(app["worker"], app["media_worker"], return_exceptions=True)
    if app["qsign_installer"].task and not app["qsign_installer"].task.done():
        app["qsign_installer"].task.cancel()
        await asyncio.gather(app["qsign_installer"].task, return_exceptions=True)
    await app["http"].close()
    app["db"].close()


def create_app():
    app = web.Application(middlewares=[guard], client_max_size=6 * 1024 * 1024)
    app["sessions"], app["attempts"], app["connected"] = {}, {}, False
    app["qzone_photos"] = {}
    app["avatars"] = {}
    app["avatar_lock"] = asyncio.Semaphore(4)
    app["logs"] = deque(maxlen=200)
    app["qsign_installer"] = Installer(DATA, QSIGN_URL, QSIGN_MANAGEMENT_TOKEN,
                                        lambda level, message: record_log(app, level, "qsign", message, "signing"))
    app.router.add_get("/api/session", session_info)
    app.router.add_post("/api/login", login)
    app.router.add_post("/api/logout", logout)
    app.router.add_get("/api/login/qr", qr_image)
    app.router.add_route("*", "/api/management/{operation:.+}", management_proxy)
    app.router.add_get("/api/qsign/install", qsign_install_status)
    app.router.add_post("/api/qsign/install", qsign_install_start)
    app.router.add_route("*", "/api/qsign/{operation}", qsign_management_proxy)
    app.router.add_get("/api/status", status)
    app.router.add_get("/api/logs", logs)
    app.router.add_get("/api/settings", console_settings)
    app.router.add_get("/api/avatars/{kind}/{peer}", avatar)
    app.router.add_get("/api/contacts", contacts)
    app.router.add_get("/api/conversations", conversations)
    app.router.add_get("/api/conversations/{kind}/{peer}", messages)
    app.router.add_get("/api/conversations/group/{peer}/members", group_members)
    app.router.add_get("/api/messages/{id}/images/{index}", message_image)
    app.router.add_post("/api/conversations/{kind}/{peer}", send_message)
    app.router.add_post("/api/conversations/{kind}/{peer}/history", sync_history)
    app.router.add_get("/api/qzone/feeds", qzone_feeds)
    app.router.add_get("/api/qzone/albums", qzone_albums)
    app.router.add_get("/api/qzone/albums/{album_id}/photos", qzone_photos)
    app.router.add_get("/api/qzone/thumbnails/{handle}", qzone_thumbnail)
    app.router.add_post("/api/qzone/publish", qzone_publish)
    app.router.add_post("/api/qzone/actions/{operation}", qzone_modify)
    app.router.add_get("/", lambda _: web.FileResponse(ROOT / "dist" / "index.html"))
    app.router.add_static("/assets/", ROOT / "dist" / "assets")
    app.on_startup.append(start)
    app.on_cleanup.append(cleanup)
    return app


def validate_upstream_url(value, allowed_schemes):
    try:
        parts = urlsplit(value)
        if (parts.scheme not in allowed_schemes or not parts.hostname or parts.username or
                parts.password or parts.fragment or "access_token" in parts.query.lower()):
            raise ValueError()
        _ = parts.port
    except ValueError as exc:
        raise SystemExit("Invalid upstream URL; use a supported URL without credentials") from exc


if __name__ == "__main__":
    console_log.init_console()
    logger = console_log.get_logger("deepsuki.webui", tag="webui")
    if len(ADMIN_PASSWORD) < 12:
        logger.error("DEEPSUKI_WEBUI_PASSWORD must contain at least 12 characters")
        raise SystemExit(1)
    validate_upstream_url(ONEBOT, {"http", "https"})
    validate_upstream_url(QSIGN_URL, {"http", "https"})
    if MANAGEMENT_URL:
        validate_upstream_url(MANAGEMENT_URL, {"http", "https"})
    if ONEBOT_WS_URL:
        validate_upstream_url(ONEBOT_WS_URL, {"ws", "wss"})
    listen_host = os.environ.get("DEEPSUKI_WEBUI_HOST", "127.0.0.1")
    listen_port = int(os.environ.get("DEEPSUKI_WEBUI_PORT", "6099"))
    display_host = "127.0.0.1" if listen_host in {"0.0.0.0", "::", ""} else listen_host
    display_url = f"http://{display_host}:{listen_port}"
    logger.success(f"WebUI listening on http://{listen_host}:{listen_port}")
    if os.environ.get("DEEPSUKI_WEBUI_QUIET_BANNER") != "1":
        console_log.print_webui_login_card(
            url=display_url,
            password=ADMIN_PASSWORD,
            footer="凭据来源：环境变量 DEEPSUKI_WEBUI_PASSWORD（Docker 部署保存在 .env.stack）。",
        )
    web.run_app(create_app(), host=listen_host, port=listen_port, access_log=None, print=None)
