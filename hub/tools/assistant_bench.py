"""Measure the last capture frame to a room receipt or the first answer PCM frame.

Run from the repo root with PYTHONPATH=hub and the hub's Python environment.
The Home bridge and transport are always fakes. Claude is opt-in.
"""

import argparse
import asyncio
import math
import statistics
import struct
import tempfile
import time
from collections import Counter
from pathlib import Path

from orb_hub.assistant import Assistant, ClaudeCli
from orb_hub.envelope import LinkError
from orb_hub.native_speech import NativeSpeech, NativeSpeechError
from orb_hub.rooms import RoomService
from orb_hub.session_store import SessionStore
from orb_hub.speech import SpeechSender
from orb_hub.speech_synth import SpeechService
from orb_hub.voice import CachedWhisper, VoiceService

ROOM_PHRASES = (
    "Turn the lights on",
    "Turn off the lights",
    "Lights out",
    "A bit brighter",
    "Make the living room lights a bit dimmer",
    "A lot dimmer",
    "Set the living room lights to half brightness",
    "Turn on the couch lamp",
    "Bedroom lights off",
    "Evening scene",
)
QUESTIONS = (
    "What's the weather?",
    "Why is the sky blue?",
    "How many moons does Mars have?",
    "Tell me a short joke",
    "Who invented the World Wide Web?",
)


class BenchHome:
    def __init__(self, delay):
        self.delay = delay
        self.rooms = [{"id": "r1", "name": "Living Room"}, {"id": "r2", "name": "Bedroom"}]
        self.scenes = [{"id": "s1", "name": "Evening"}]
        self.accessories = [
            {
                "id": key,
                "name": name,
                "room": room,
                "kind": "light",
                "state": {"on": True, "brightness": 60},
                "writable": ["on", "brightness"],
            }
            for key, name, room in (("a1", "Couch Lamp", "r1"), ("a2", "Bedroom Lamp", "r2"))
        ]

    def snapshot(self, _device):
        return {"rooms": self.rooms, "accessories": self.accessories, "scenes": self.scenes, "available": True}

    async def request(self, _device, method, params):
        await asyncio.sleep(self.delay)
        if method == "home.scene":
            return {"accepted": True, "id": params["id"]}
        light = next(item for item in self.accessories if item["id"] == params["id"])
        light["state"].update(params["values"])
        return {"id": light["id"], "state": light["state"].copy()}


class BenchClaude:
    async def stream(self, _device, _prompt):
        await asyncio.sleep(0.01)
        yield "Here is the short answer."
        await asyncio.sleep(0.01)
        yield " This sentence follows in the same speech stream."

    async def close(self):
        pass


class BenchLink:
    device_id = "orb-bench"

    def __init__(self):
        self.speech = SpeechSender(self.notify, self.audio)
        self.speech.configure({"formats": ["pcm_s16le"], "rates": [16000], "prebuffer_ms": 150}, voice=True)
        self.reply_kind = None
        self.receipt = None

    async def notify(self, method, params):
        if method == "voice.reply":
            self.reply_kind = params["kind"]
            if self.receipt.done():
                return
            if self.reply_kind == "error":
                self.receipt.set_exception(LinkError("internal", params["text"]))
            elif self.reply_kind == "room" and params["final"]:
                self.receipt.set_result(time.monotonic())
        elif method == "voice.error" and not self.receipt.done():
            self.receipt.set_exception(LinkError(params["code"], "Benchmark transcription failed"))

    async def audio(self, _stream, frame):
        if frame[0] != 2:
            raise ValueError("Expected a speech frame")
        if not self.receipt.done():
            self.receipt.set_result(time.monotonic())

    async def stop_speech(self):
        if stream := self.speech.stream:
            self.speech.stopped({"stream": stream, "reason": "stop"})


async def bench(options, data_dir):
    speech = SpeechService()
    await speech.start()
    voices = await speech.list_installed_voices()
    input_voice = next(
        (voice.name for voice in voices if voice.lang == "en_US" and voice.name.startswith("Samantha")),
        speech.selected_voice,
    )
    # Input generation, CLI and MLX initialization are outside the sample window.
    pcm = {
        phrase: await speech.synthesize_audio_pcm(phrase, voice=input_voice, rate=16000)
        for phrase in (*ROOM_PHRASES, *QUESTIONS)
    }
    if not all(pcm.values()):
        raise RuntimeError("macOS speech synthesis produced empty input audio")
    whisper = CachedWhisper()
    native = NativeSpeech() if options.native is not False else None
    if native and not native.available:
        if options.native:
            raise RuntimeError("Native helper unavailable. Build it with make speechd or set ORB_SPEECHD.")
        native = None
    phrase = ""

    def fake_transcriber(_pcm):
        return phrase

    if not options.fake_transcription and not (whisper.ready or native):
        raise RuntimeError("Cached Whisper is unavailable. Pass --fake-transcription to measure the plumbing.")
    voice = VoiceService(fake_transcriber if options.fake_transcription else whisper, native=native)
    home = BenchHome(options.home_delay_ms / 1000)
    store = SessionStore(data_dir)
    rooms = RoomService(store, home.snapshot)
    assistant = Assistant(
        home, rooms, ClaudeCli(data_dir) if options.live_claude else BenchClaude(), speech, native=native
    )
    link = BenchLink()
    loop = asyncio.get_running_loop()

    async def trial(stream, expected_kind):
        link.receipt = loop.create_future()
        link.reply_kind = None
        timing = None

        def route(sid, text, measured):
            nonlocal timing
            timing = measured
            assistant.start(link, sid, text, measured)

        await voice.begin(
            link,
            {"stream": stream, "target": "assistant"},
            link.notify,
            on_transcript=route,
        )
        pcm_input = pcm[phrase]
        speech.cache.clear()
        for sequence, offset in enumerate(range(0, len(pcm_input), 1024)):
            if sequence:
                await asyncio.sleep(0.032)
            await voice.frame(link, struct.pack(">BHI", 1, stream, sequence) + pcm_input[offset : offset + 1024])
        end = time.monotonic()
        await voice.end(link, {"stream": stream})
        receipt = await asyncio.wait_for(link.receipt, 120)
        if link.reply_kind != expected_kind:
            raise RuntimeError(f"Phrase routed to {link.reply_kind}, expected {expected_kind}: {phrase}")
        stages = timing.stages()
        await assistant.cancel(link)
        return (receipt - end) * 1000, stages, timing.stt, timing.tts

    try:
        if native:
            try:
                await native.ready()
            except NativeSpeechError:
                native.log_fallback()
        fallback = "fake transcriber (real PCM energy gate)" if options.fake_transcription else "cached Whisper"
        transcriber = f"native STT/TTS with {fallback} and say fallback" if native else f"{fallback} and say TTS"
        claude = "live Claude" if options.live_claude else "fake Claude"
        print(
            f"{transcriber}, {claude}, macOS TTS ({input_voice} input), fake Home writes at {options.home_delay_ms:g} ms",
            flush=True,
        )
        phrase = ROOM_PHRASES[0]
        await trial(1, "room")
        phrase = QUESTIONS[0]
        await trial(2, "answer")
        stream = 2
        for label, kind, phrases in (
            ("Room commands → final reply", "room", ROOM_PHRASES),
            ("Questions → first audio", "answer", QUESTIONS),
        ):
            trials = []
            for _ in range(options.repeats):
                for phrase in phrases:
                    stream += 1
                    trials.append(await trial(stream, kind))
            samples = [trial[0] for trial in trials]
            p90 = sorted(samples)[math.ceil(len(samples) * 0.9) - 1]
            print(
                f"{label} (n={len(samples)}): median {statistics.median(samples):.1f} ms, p90 {p90:.1f} ms", flush=True
            )
            for stage in trials[0][1]:
                if stage == "total_ms":
                    continue  # The benchmark ends answer samples at the first audio chunk.
                values = [value for trial in trials if (value := trial[1][stage]) is not None]
                if values:
                    print(f"  {stage}: median {statistics.median(values):.1f}", flush=True)
            print(f"  STT {dict(Counter(t[2] for t in trials))}, TTS {dict(Counter(t[3] for t in trials))}", flush=True)
    finally:
        await voice.close()
        await assistant.close()
        if native:
            await native.close()
        await link.speech.close()
        await speech.stop()
        store.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--home-delay-ms", type=float, default=40)
    parser.add_argument("--live-claude", action="store_true", help="use the installed Claude CLI and your login")
    parser.add_argument("--fake-transcription", action="store_true", help="measure routing without cached Whisper")
    parser.add_argument(
        "--native", action=argparse.BooleanOptionalAction, default=None, help="use orb-speechd (default when built)"
    )
    options = parser.parse_args()
    if not 1 <= options.repeats <= (65535 - 2) // (len(ROOM_PHRASES) + len(QUESTIONS)):
        parser.error("repeats must be positive and fit in the voice stream ID space")
    if not math.isfinite(options.home_delay_ms) or options.home_delay_ms < 0:
        parser.error("Home write delay must be finite and nonnegative")
    with tempfile.TemporaryDirectory(prefix="orb-assistant-bench-") as directory:
        asyncio.run(bench(options, Path(directory)))


if __name__ == "__main__":
    main()
