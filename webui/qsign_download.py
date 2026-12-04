"""Bounded concurrent downloads with mirror selection and mandatory integrity checks."""
import asyncio
import hashlib
import re
import time

from aiohttp import ClientSession, ClientTimeout

CHUNK = 65536
RANGE = re.compile(r"^bytes (\d+)-(\d+)/(\d+)$")


async def _probe(session, label, url, expected_size):
    start = time.monotonic()
    try:
        async with session.get(url, headers={"Range": f"bytes=0-{CHUNK - 1}", "Accept-Encoding": "identity"},
                               timeout=ClientTimeout(total=10)) as response:
            match = RANGE.fullmatch(response.headers.get("Content-Range", ""))
            if response.status == 206 and match:
                first, last, total = map(int, match.groups())
                if first != 0 or last != min(CHUNK, expected_size) - 1 or total != expected_size:
                    return None
                ranged = True
            elif response.status == 200 and response.content_length in (None, expected_size):
                ranged = False
            else:
                return None
            sample = await response.content.read(CHUNK)
            if not sample:
                return None
            return label, url, ranged, len(sample) / max(time.monotonic() - start, .001)
    except Exception:
        return None


async def download(sources, target, expected_size, expected_hash, progress):
    """Probe sources, download in four ranges where supported, verify full-file SHA-256."""
    async with ClientSession(timeout=ClientTimeout(total=1200, sock_connect=20, sock_read=90),
                             auto_decompress=False) as session:
        candidates = await asyncio.gather(*(_probe(session, label, url, expected_size) for label, url in sources))
        candidates = sorted((x for x in candidates if x), key=lambda x: x[3], reverse=True)
        if not candidates:
            raise RuntimeError("没有可用的下载线路")
        candidates = [attempt for candidate in candidates for attempt in
                      ([candidate, (candidate[0], candidate[1], False, candidate[3])] if candidate[2] else [candidate])]
        for label, url, ranged, _ in candidates:
            progress(0, expected_size, label, "download")
            try:
                if ranged:
                    with target.open("w+b") as output:
                        downloaded = 0
                        async def fetch_range(start, end):
                            nonlocal downloaded
                            async with session.get(url, headers={"Range": f"bytes={start}-{end}", "Accept-Encoding": "identity"}) as response:
                                match = RANGE.fullmatch(response.headers.get("Content-Range", ""))
                                if response.status != 206 or not match or tuple(map(int, match.groups())) != (start, end, expected_size):
                                    raise ValueError("invalid range response")
                                offset = start
                                async for chunk in response.content.iter_chunked(CHUNK):
                                    if offset + len(chunk) > end + 1:
                                        raise ValueError("range exceeds expected length")
                                    output.seek(offset)
                                    output.write(chunk)
                                    offset += len(chunk)
                                    downloaded += len(chunk)
                                    progress(downloaded, expected_size, label, "download")
                                if offset != end + 1:
                                    raise ValueError("incomplete range")
                        part = (expected_size + 3) // 4
                        tasks = [asyncio.create_task(fetch_range(start, min(start + part, expected_size) - 1))
                                 for start in range(0, expected_size, part)]
                        try:
                            await asyncio.gather(*tasks)
                        except BaseException:
                            for task in tasks:
                                task.cancel()
                            await asyncio.gather(*tasks, return_exceptions=True)
                            raise
                else:
                    async with session.get(url, headers={"Accept-Encoding": "identity"}) as response:
                        response.raise_for_status()
                        size = 0
                        with target.open("wb") as output:
                            async for chunk in response.content.iter_chunked(CHUNK):
                                size += len(chunk)
                                if size > expected_size:
                                    raise ValueError("download exceeds expected length")
                                output.write(chunk)
                                progress(size, expected_size, label, "download")
                        if size != expected_size:
                            raise ValueError("incomplete download")
                progress(expected_size, expected_size, label, "verify")
                def digest():
                    h = hashlib.sha256()
                    with target.open("rb") as stream:
                        for block in iter(lambda: stream.read(1024 * 1024), b""):
                            h.update(block)
                    return h.hexdigest()
                if target.stat().st_size != expected_size or await asyncio.to_thread(digest) != expected_hash:
                    raise ValueError("download SHA-256 mismatch")
                return label
            except (Exception, asyncio.CancelledError) as error:
                target.unlink(missing_ok=True)
                if isinstance(error, asyncio.CancelledError):
                    raise
        raise RuntimeError("所有下载线路均不可用或未通过校验")
