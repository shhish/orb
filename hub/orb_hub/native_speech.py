"""Shared client for the local orb-speechd pipe protocol in native/orb-speechd/main.swift."""

import asyncio
import contextlib
import itertools
import logging
import os
import shutil
import struct
import time
from dataclasses import dataclass, field
from enum import IntEnum
from pathlib import Path

from orb_hub.lifecycle import LifecycleSupervisor, finish_shutdown

log = logging.getLogger(__name__)
DEFAULT_BINARY = Path(__file__).resolve().parents[1] / "native/orb-speechd/build/orb-speechd"
HEADER = struct.Struct(">BII")
MAX_PAYLOAD = 4096
# A sentence can be prepared while an earlier one plays. Keep the pipe reader
# able to demultiplex STT and other devices even if this consumer is slow.
MAX_QUEUED_FRAMES = 4096


class Kind(IntEnum):
    BEGIN = 1
    PCM = 2
    END = 3
    CANCEL = 4
    SPEAK = 5
    STOP = 6
    READY = 0x80
    TRANSCRIPT = 0x81
    AUDIO = 0x82
    DONE = 0x83
    ERROR = 0x84


class NativeSpeechError(Exception):
    pass


@dataclass
class _Request:
    frames: asyncio.Queue = field(default_factory=asyncio.Queue)
    terminal: bool = False
    overflowed: bool = False

    def accept(self, kind, payload=b""):
        if self.terminal:
            return
        if self.frames.qsize() >= MAX_QUEUED_FRAMES:
            self.overflowed = True
            while not self.frames.empty():
                self.frames.get_nowait()
            kind, payload = Kind.ERROR, b""
        self.terminal = kind != Kind.AUDIO
        self.frames.put_nowait((kind, payload))


@dataclass
class _Connection:
    proc: asyncio.subprocess.Process
    ready: asyncio.Future
    requests: dict = field(default_factory=dict)
    dead: bool = False


class NativeSpeech:
    def __init__(self, command=None, *, startup_seconds=20, reply_seconds=5, retry_seconds=1):
        self.command = (
            tuple(command) if command is not None else (os.environ.get("ORB_SPEECHD") or str(DEFAULT_BINARY),)
        )
        self.startup_seconds = startup_seconds
        self.reply_seconds = reply_seconds
        self.retry_seconds = retry_seconds
        self.selected_voice = None
        self.supervisor = LifecycleSupervisor("native speech")
        self._connection = None
        self._startup = None
        self._closed = False
        self._logged_fallback = False
        self._failures = 0
        self._retry_at = 0.0
        self._ids = itertools.count(1)

    @property
    def available(self):
        return not self._closed and shutil.which(self.command[0]) is not None

    def log_fallback(self):
        if not self._logged_fallback:
            self._logged_fallback = True
            log.warning("Native Orb speech unavailable, using the configured speech fallback")

    def warm(self):
        """Prepare on first compatible hello, or lazily during the first request."""
        if self._closed or self._connection or (self._startup and not self._startup.done()):
            return
        if time.monotonic() >= self._retry_at and self.available:
            self._startup = self.supervisor.spawn(self._connect(), name="orb-speechd-start")

    def _backoff(self):
        self._failures = min(self._failures + 1, 6)
        self._retry_at = time.monotonic() + min(30, self.retry_seconds * 2 ** (self._failures - 1))

    async def _connect(self):
        try:
            proc = await asyncio.create_subprocess_exec(
                *self.command,
                stdin=asyncio.subprocess.PIPE,
                stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.DEVNULL,
            )
        except OSError:
            self._backoff()
            return
        conn = _Connection(proc, asyncio.get_running_loop().create_future())
        self._connection = conn
        self.supervisor.spawn(self._read(conn), name="orb-speechd-read")
        if self._closed:
            self._kill(proc)
        try:
            async with asyncio.timeout(self.startup_seconds):
                await asyncio.shield(conn.ready)
        except TimeoutError:
            self._kill(proc)

    async def ready(self):
        """Wait for the helper's startup receipt or raise a sanitized provider error."""
        self.warm()
        if self._startup and not self._startup.done():
            await asyncio.shield(self._startup)
        conn = self._connection
        if not conn or conn.dead or not conn.ready.done() or not conn.ready.result():
            raise NativeSpeechError("Native speech unavailable")
        return conn

    @staticmethod
    def _kill(proc):
        if proc.returncode is None:
            with contextlib.suppress(ProcessLookupError):
                proc.kill()

    async def _read(self, conn):
        proc = conn.proc
        try:
            while True:
                header = await proc.stdout.readexactly(HEADER.size)
                raw_kind, key, size = HEADER.unpack(header)
                if size > MAX_PAYLOAD:
                    raise ValueError
                kind = Kind(raw_kind)
                data = await proc.stdout.readexactly(size)
                if not conn.ready.done():
                    if kind != Kind.READY or key != 0 or size > 256:
                        raise ValueError
                    voice = data.decode()
                    self.selected_voice = voice if 1 <= size <= 64 and voice.isprintable() else None
                    conn.ready.set_result(True)
                elif kind in (Kind.TRANSCRIPT, Kind.AUDIO, Kind.DONE, Kind.ERROR) and key:
                    if request := conn.requests.get(key):
                        request.accept(kind, data)
                        if kind != Kind.ERROR:
                            self._failures = 0
                else:
                    raise ValueError
        except (OSError, asyncio.IncompleteReadError, ValueError):
            pass
        finally:
            conn.dead = True
            if not conn.ready.done():
                conn.ready.set_result(False)
            for request in conn.requests.values():
                request.accept(Kind.ERROR)
            self._kill(proc)
            # Drain any unread stdout before waiting for a pipe transport to close.
            try:
                await finish_shutdown(proc.communicate(), name="orb-speechd-reap")
            finally:
                self._connection = None
                if not self._closed:
                    self._backoff()

    async def _send(self, conn, key, kind, payload=b""):
        if conn.dead:
            raise NativeSpeechError("Native speech disconnected")
        try:
            conn.proc.stdin.write(HEADER.pack(kind, key, len(payload)) + payload)
            async with asyncio.timeout(2):
                await conn.proc.stdin.drain()
        except (OSError, TimeoutError):
            self._kill(conn.proc)
            raise NativeSpeechError("Native speech write failed") from None

    @contextlib.asynccontextmanager
    async def _request(self, kind, cancel, payload=b""):
        conn = await self.ready()
        key = next(self._ids)
        request = _Request()
        conn.requests[key] = request
        try:
            await self._send(conn, key, kind, payload)
            yield conn, key, request
        finally:
            conn.requests.pop(key, None)
            if not request.terminal or request.overflowed:
                with contextlib.suppress(NativeSpeechError):
                    await self._send(conn, key, cancel)

    async def _receive(self, conn, request):
        try:
            async with asyncio.timeout(self.reply_seconds):
                kind, data = await request.frames.get()
        except TimeoutError:
            self._kill(conn.proc)
            raise NativeSpeechError("Native speech reply timed out") from None
        if kind == Kind.ERROR:
            raise NativeSpeechError("Native speech request failed")
        return kind, data

    async def transcribe(self, frames):
        """Feed frames as captured. Exhausting the iterable finalizes the request."""
        async with self._request(Kind.BEGIN, Kind.CANCEL) as (conn, key, request):
            async for frame in frames:
                if request.terminal:
                    break
                await self._send(conn, key, Kind.PCM, frame)
            if not request.terminal:
                await self._send(conn, key, Kind.END)
            kind, data = await self._receive(conn, request)
            if kind != Kind.TRANSCRIPT:
                raise NativeSpeechError("Invalid native transcript")
            try:
                return data.decode()
            except UnicodeError:
                raise NativeSpeechError("Invalid native transcript") from None

    async def synthesize(self, text, *, rate, voice=None):
        """Yield helper PCM as it arrives. Closing the iterator stops synthesis."""
        name = (voice or "").encode()
        payload = struct.pack(">IB", rate, len(name)) + name + text.encode()
        async with self._request(Kind.SPEAK, Kind.STOP, payload) as (conn, _, request):
            while True:
                kind, data = await self._receive(conn, request)
                if kind == Kind.DONE and not data:
                    return
                if kind != Kind.AUDIO or not data or len(data) > 1024 or len(data) % 2:
                    raise NativeSpeechError("Invalid native speech audio")
                yield data

    async def close(self):
        self._closed = True
        if self._startup and not self._startup.done():
            # Let process creation finish before stopping its pipe owner.
            if self._connection:
                self._kill(self._connection.proc)
            await asyncio.gather(self._startup, return_exceptions=True)
        if self._connection:
            self._kill(self._connection.proc)
        await self.supervisor.stop()
