import asyncio
import contextlib
import os
import struct
import sys
from types import SimpleNamespace

import pytest
from conftest import voice_pcm
from test_home import wait_until

from orb_hub import native_speech
from orb_hub.native_speech import DEFAULT_BINARY, NativeSpeech, NativeSpeechError
from orb_hub.voice import VoiceService

# A real pipe peer that speaks the documented wire format without Speech.framework.
_FAKE_HELPER = """
import struct, sys
from pathlib import Path

wire = struct.Struct(">BII")
source, sink = sys.stdin.buffer, sys.stdout.buffer
log = Path(sys.argv[1])
sessions = {}

def send(kind, key, payload=b""):
    packet = wire.pack(kind, key, len(payload)) + payload
    # Deliberately split header and payload over writes.
    sink.write(packet[:3])
    sink.flush()
    sink.write(packet[3:])
    sink.flush()

send(0x80, 0, b"Test Voice")
while header := source.read(wire.size):
    kind, key, size = wire.unpack(header)
    data = source.read(size)
    with log.open("a") as out:
        print(kind, key, size, file=out)
    if kind == 1:
        sessions[key] = bytearray()
    elif kind == 2:
        sessions[key].extend(data)
    elif kind == 3:
        send(0x81, key, sessions.pop(key))
    elif kind == 4:
        sessions.pop(key, None)
    elif kind == 5:
        rate, name_len = struct.unpack(">IB", data[:5])
        name = data[5:5+name_len]
        text = data[5+name_len:]
        if text == b"crash":
            sys.exit(1)
        assert rate == 24000 and name == b"Test Voice"
        send(0x82, key, b"\\x01\\x00")
        if text != b"cancel":
            send(0x82, key, b"\\x02\\x00")
            send(0x83, key)
"""


async def source(*chunks):
    for chunk in chunks:
        yield chunk


async def test_client_framing_multiplexes_streams_and_stops_cancelled_requests(tmp_path):
    log = tmp_path / "frames"
    client = NativeSpeech((sys.executable, "-u", "-c", _FAKE_HELPER, str(log)))
    release = asyncio.Event()

    async def delayed():
        yield b"one "
        await release.wait()
        yield b"more"

    try:
        process = await client.ready()
        assert client.selected_voice == "Test Voice"
        task = asyncio.create_task(client.transcribe(delayed()))
        try:
            await wait_until(lambda: log.exists() and "2 1 4" in log.read_text())
            assert not task.done()
            assert await client.transcribe(source(b"two ")) == "two "
            audio = [part async for part in client.synthesize("ok", rate=24000, voice="Test Voice")]
            assert audio == [b"\x01\x00", b"\x02\x00"]
            async with contextlib.aclosing(client.synthesize("cancel", rate=24000, voice="Test Voice")) as stream:
                assert await anext(stream) == b"\x01\x00"
            await wait_until(lambda: "6 4 0" in log.read_text())
            release.set()
            assert await task == "one more"
            assert (await client.ready()).proc.pid == process.proc.pid
        finally:
            task.cancel()
            await asyncio.gather(task, return_exceptions=True)
    finally:
        await client.close()


async def test_client_crash_fails_in_flight_and_restarts_after_backoff(tmp_path, monkeypatch):
    now = 10.0
    monkeypatch.setattr(native_speech, "time", SimpleNamespace(monotonic=lambda: now))
    client = NativeSpeech((sys.executable, "-u", "-c", _FAKE_HELPER, str(tmp_path / "frames")))
    try:
        first = (await client.ready()).proc.pid
        async with contextlib.aclosing(client.synthesize("crash", rate=24000, voice="Test Voice")) as stream:
            with pytest.raises(NativeSpeechError):
                await anext(stream)
        await wait_until(lambda: client._connection is None)
        with pytest.raises(NativeSpeechError):
            await client.ready()
        now += 2
        assert (await client.ready()).proc.pid != first
        assert await client.transcribe(source(b"new!")) == "new!"
    finally:
        await client.close()


@pytest.mark.parametrize(("native_text", "activity"), [("Lights on", True), ("", True), ("Lights on", False)])
async def test_assistant_streams_capture_before_release_and_keeps_gate(native_text, activity):
    class Fake:
        available = True

        def __init__(self):
            self.frames = asyncio.Queue()

        async def transcribe(self, frames):
            async for frame in frames:
                self.frames.put_nowait(frame)
            return native_text

    helper = Fake()
    fallback = []
    voice = VoiceService(lambda pcm: fallback.append(pcm) or "Whisper", native=helper)
    events = asyncio.Queue()
    routes = asyncio.Queue()

    async def emit(method, params):
        events.put_nowait((method, params))

    def route(stream, text, timing):
        routes.put_nowait((stream, text, timing.stt))

    try:
        await voice.begin("orb", {"stream": 1, "target": "assistant"}, emit, on_transcript=route)
        pcm = voice_pcm() if activity else bytes(9600)
        for sequence, offset in enumerate(range(0, len(pcm), 1024)):
            chunk = pcm[offset : offset + 1024]
            await voice.frame("orb", struct.pack(">BHI", 1, 1, sequence) + chunk)
            assert await asyncio.wait_for(helper.frames.get(), 1) == chunk
        assert events.empty()
        await voice.end("orb", {"stream": 1})
        method, data = await asyncio.wait_for(events.get(), 1)
        if native_text and activity:
            assert (method, data) == ("voice.result", {"stream": 1, "text": native_text})
            assert routes.get_nowait() == (1, native_text, "native")
        else:
            assert method == "voice.error" and data["code"] == "no_speech"
            assert routes.empty()
        assert fallback == []
    finally:
        await voice.close()


async def test_missing_helper_uses_whisper_and_logs_once(tmp_path, caplog):
    helper = NativeSpeech((str(tmp_path / "missing"),))
    voice = VoiceService(lambda _: "whisper result", native=helper)
    events = asyncio.Queue()

    async def emit(method, params):
        events.put_nowait((method, params))

    try:
        for stream in (1, 2):
            await voice.begin("orb", {"stream": stream, "target": "assistant"}, emit, on_transcript=lambda *_: None)
            pcm = voice_pcm()
            for sequence, offset in enumerate(range(0, len(pcm), 1024)):
                await voice.frame("orb", struct.pack(">BHI", 1, stream, sequence) + pcm[offset : offset + 1024])
            await voice.end("orb", {"stream": stream})
            assert await asyncio.wait_for(events.get(), 1) == (
                "voice.result",
                {"stream": stream, "text": "whisper result"},
            )
        assert caplog.text.count("configured speech fallback") == 1
    finally:
        await voice.close()
        await helper.close()


@pytest.mark.skipif(
    os.environ.get("ORB_SPEECHD_LIVE") != "1" or not DEFAULT_BINARY.is_file(),
    reason="Build orb-speechd and set ORB_SPEECHD_LIVE=1 for the local Speech framework test",
)
async def test_live_native_speech():
    client = NativeSpeech((str(DEFAULT_BINARY),))
    try:
        for rate in (16000, 24000):
            pcm = b"".join([part async for part in client.synthesize("Turn off the bedroom lights.", rate=rate)])
            assert len(pcm) > rate // 2 and any(pcm)
            if rate == 16000:
                spoken = pcm

        async def timed_pcm():
            for offset in range(0, len(spoken), 1024):
                if offset:
                    await asyncio.sleep(0.032)
                yield spoken[offset : offset + 1024]

        assert "bedroom lights" in (await client.transcribe(timed_pcm())).casefold()
    finally:
        await client.close()
