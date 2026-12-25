import asyncio
import json
import logging
import struct
import sys
from datetime import datetime
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock

import pytest
from conftest import voice_pcm
from test_home import wait_until
from test_sessions import session

from orb_hub import envelope
from orb_hub.assistant import (
    Assistant,
    ClaudeCli,
    Handoff,
    load_projects,
    parse_handoff,
    parse_room_command,
    parse_session_message,
    parse_timer,
    run_room_command,
    select_project,
)
from orb_hub.envelope import LinkError
from orb_hub.link import Link
from orb_hub.native_speech import NativeSpeech
from orb_hub.rooms import RoomService
from orb_hub.session_store import SessionStore
from orb_hub.sessions import SessionHub
from orb_hub.voice import VoiceService


def light(key, name, room, kind="light", writable=("on", "brightness")):
    return {
        "id": key,
        "name": name,
        "room": room,
        "kind": kind,
        "reachable": True,
        "state": {"on": True, "brightness": 60},
        "writable": writable,
    }


class FakeHome:
    def __init__(self):
        self.writes = []
        self.rooms = [
            {"id": "rl", "name": "Living Room"},
            {"id": "rk", "name": "Kitchen"},
            {"id": "rb", "name": "Bedroom"},
        ]
        self.accessories = [
            light("a1", "Couch Lamp", "rl"),
            light("a2", "Kitchen Ceiling", "rk", "switch", ("on",)),
            light("a3", "Bedroom Lamp", "rb"),
            light("a4", "Fan", "rl", "fan"),
            light("a5", "Floor Switch", "rl", "switch", ("on",)),
        ]
        self.scenes = [
            {"id": "s1", "name": "Evening"},
            {"id": "s2", "name": "Night"},
            {"id": "s3", "name": "Lights Off"},
        ]

    def snapshot(self, _device):
        return {"rooms": self.rooms, "accessories": self.accessories, "scenes": self.scenes, "available": True}

    async def request(self, device, method, params):
        self.writes.append((device, method, params))
        if method == "home.scene":
            return {"accepted": True, "id": params["id"]}
        return {"id": params["id"], "state": params["values"]}


@pytest.fixture
def home_rooms(tmp_path):
    home = FakeHome()
    store = SessionStore(tmp_path)
    yield home, RoomService(store, home.snapshot)
    store.close()


@pytest.mark.parametrize(
    ("phrase", "action", "value", "name", "ids"),
    [
        ("lights on", "power", True, "Living Room", "a1 a5"),
        ("Turn off the lights.", "power", False, "Living Room", "a1 a5"),
        ("lights out", "power", False, "Living Room", "a1 a5"),
        ("lights off", "power", False, "Living Room", "a1 a5"),
        ("switch the light on", "power", True, "Living Room", "a1 a5"),
        ("please turn on the lights!", "power", True, "Living Room", "a1 a5"),
        ("brighter", "relative", 20, "Living Room", "a1 a5"),
        ("dimmer", "relative", -20, "Living Room", "a1 a5"),
        ("dim this a bit", "relative", -20, "Living Room", "a1 a5"),
        ("a bit brighter", "relative", 20, "Living Room", "a1 a5"),
        ("a lot brighter", "relative", 40, "Living Room", "a1 a5"),
        ("dimmer a lot", "relative", -40, "Living Room", "a1 a5"),
        ("dim a lot", "relative", -40, "Living Room", "a1 a5"),
        ("make it a little dimmer", "relative", -20, "Living Room", "a1 a5"),
        ("50 percent", "level", 50, "Living Room", "a1 a5"),
        ("half", "level", 50, "Living Room", "a1 a5"),
        ("full brightness", "level", 100, "Living Room", "a1 a5"),
        ("set the lights to 25%", "level", 25, "Living Room", "a1 a5"),
        ("set to fifty percent", "level", 50, "Living Room", "a1 a5"),
        ("set this to thirty-five percent brightness", "level", 35, "Living Room", "a1 a5"),
        ("dim the lights 10 percent", "level", 10, "Living Room", "a1 a5"),
        ("turn on the lamp", "power", True, "Couch Lamp", "a1"),
        ("couch lamp off", "power", False, "Couch Lamp", "a1"),
        ("turn on the couc lamp", "power", True, "Couch Lamp", "a1"),
        ("make the couch lamp a lot brighter", "relative", 40, "Couch Lamp", "a1"),
        ("set couch lamp to half", "level", 50, "Couch Lamp", "a1"),
        ("Bedroom lights off", "power", False, "Bedroom", "a3"),
        ("bedroom lights to 60 percent", "level", 60, "Bedroom", "a3"),
        ("turn on the kitchen lights", "power", True, "Kitchen", "a2"),
        ("Evening", "scene", "s1", "Evening", ""),
        ("night scene", "scene", "s2", "Night", ""),
        ("activate the Evening scene", "scene", "s1", "Evening", ""),
        ("lights off scene", "scene", "s3", "Lights Off", ""),
        ("run the scene lights off", "scene", "s3", "Lights Off", ""),
    ],
)
def test_room_command_parser(home_rooms, phrase, action, value, name, ids):
    home, rooms = home_rooms
    command = parse_room_command(phrase, rooms.state("one"), home.snapshot("one"))
    assert (command.action, command.value, command.name) == (action, value, name)
    assert [item["id"] for item in command.lights] == ids.split()


@pytest.mark.parametrize(
    "phrase",
    [
        "what's the weather",
        "can I turn the lights off tomorrow",
        "are the lights on",
        "why is the bedroom brighter",
        "what does full brightness mean",
        "set the timer for a second",
        "105 percent",
        "minus twenty percent",
        "turn the fan on",
        "turn on bedroom lamp",
        "night scene tomorrow",
        "open the door",
        "run lights off",
        "turn on the lightbulb factory",
    ],
)
def test_conversation_is_not_a_room_command(home_rooms, phrase):
    home, rooms = home_rooms
    assert parse_room_command(phrase, rooms.state("one"), home.snapshot("one")) is None


@pytest.mark.parametrize(
    ("phrase", "seconds"),
    [
        ("timer for 5 minutes", 300),
        ("set a 30 second timer", 30),
        ("10 minute timer", 600),
        ("a timer for a minute", 60),
        ("set a thirty-second timer", 30),
        ("timer for ninety seconds", 90),
        ("set a one hundred and twenty second timer", 120),
        ("1440 minute timer", 86400),
        ("1441 minute timer", None),
        ("0 second timer", None),
        ("86401 second timer", None),
        ("15 hour timer", 54000),
        ("25 hour timer", None),
        ("how long is a five minute timer", None),
        ("time for a walk", None),
    ],
)
def test_timer_parser(phrase, seconds):
    assert parse_timer(phrase) == seconds


async def test_room_writes_skip_read_only_and_use_accepted_brightness(home_rooms):
    home, rooms = home_rooms
    device = "one"
    command = parse_room_command("Dim this a bit", rooms.state(device), home.snapshot(device))
    assert await run_room_command(home, device, command) == "Living Room at 40%"
    assert home.writes == [(device, "home.set", {"id": "a1", "values": {"on": True, "brightness": 40}})]
    power = parse_room_command("lights out", rooms.state(device), home.snapshot(device))
    assert await run_room_command(home, device, power) == "Living Room lights off"
    assert {params["id"] for _, _, params in home.writes[1:]} == {"a1", "a5"}
    scene = parse_room_command("Evening", rooms.state(device), home.snapshot(device))
    assert await run_room_command(home, device, scene) == "Evening is on"
    assert home.writes[-1] == (device, "home.scene", {"id": "s1"})


class FakeClaude:
    def __init__(self):
        self.unblock = asyncio.Event()
        self.cancelled = asyncio.Event()
        self.prompts = []

    async def stream(self, device, prompt):
        self.prompts.append((device, prompt))
        try:
            yield "First sentence."
            await self.unblock.wait()
            yield " The second sentence."
        finally:
            self.cancelled.set()

    async def close(self):
        pass


class FakeSpeech:
    available = True
    selected_voice = "Test voice"

    async def render_pcm(self, text, *, rate):
        async def chunks():
            yield b"\x01\x00" * 80

        return text, chunks()


@pytest.fixture
async def flow(tmp_path, home_rooms):
    home, rooms = home_rooms
    claude = FakeClaude()
    sessions = SessionHub(tmp_path / "sessions")
    assistant = Assistant(
        home,
        rooms,
        claude,
        FakeSpeech(),
        sessions=sessions,
        local_time=lambda: datetime(2026, 12, 12, 16, 5),
        house_mode=lambda: "Evening",
    )
    voice = VoiceService(lambda _: "A private question?")
    assistant.publish_job = sessions.publish_assistant_job
    ws = SimpleNamespace(send_str=AsyncMock(), send_bytes=AsyncMock())
    services = SimpleNamespace(
        sessions=sessions,
        voice=voice,
        cfg=SimpleNamespace(request_timeout=2),
        assistant=assistant,
        speech=None,
    )
    link = Link(services, ws, "test", "127.0.0.1")
    link.state, link.device_id, link.caps = "online", "one", {"cards", "voice", "home", "room"}
    sessions.attach(link)
    try:
        yield link, services, home, claude
    finally:
        await voice.close()
        await assistant.close()
        await link.speech.close()
        await sessions.close()


def events(link, method=None):
    values = [envelope.parse(call.args[0]) for call in link.ws.send_str.await_args_list]
    return [value for value in values if method is None or value.m == method]


async def capture(link, voice, text, stream=1):
    voice.transcriber = lambda _: text
    assert await link._extension_request("voice.begin", {"stream": stream, "target": "assistant"}) == {}
    pcm = voice_pcm()
    for i, offset in enumerate(range(0, len(pcm), 800)):
        await voice.frame(link, struct.pack(">BHI", 1, stream, i) + pcm[offset : offset + 800])
    assert await link._extension_request("voice.end", {"stream": stream}) == {}


def configure_speech(link):
    link.speech.configure({"formats": ["pcm_s16le"], "rates": [16000, 24000], "prebuffer_ms": 150}, voice=True)


async def test_assistant_streams_first_sentence_before_final_and_uses_one_pcm_stream(flow, caplog):
    link, services, home, claude = flow
    caplog.set_level(logging.INFO)
    configure_speech(link)
    await capture(link, services.voice, "A private question?")
    await wait_until(lambda: link.ws.send_bytes.await_count == 1)
    assert [evt.m for evt in events(link)][:3] == ["voice.result", "voice.reply", "voice.speak"]
    assert events(link, "voice.speak")[0].p["text"] == "First sentence."
    assert not any(event.p["final"] for event in events(link, "voice.reply"))
    assert claude.prompts == [
        (
            "one",
            "Room: Living Room. Local time: 2026-12-12 16:05, Saturday. House mode: Evening.\n\nA private question?",
        )
    ]
    assert services.voice.active_count == 0
    assert home.writes == []
    claude.unblock.set()
    await wait_until(lambda: bool(events(link, "voice.speak.end")))
    assert len(events(link, "voice.speak")) == 1
    frames = [struct.unpack(">BHI", call.args[0][:7]) for call in link.ws.send_bytes.await_args_list]
    assert frames == [(2, 1, 0), (2, 1, 1)]
    assert events(link, "voice.speak.end")[0].p == {"stream": 1, "chunks": 2}
    assert events(link, "voice.reply")[-1].p == {
        "stream": 1,
        "kind": "answer",
        "text": "First sentence. The second sentence.",
        "final": True,
    }
    await wait_until(lambda: "Assistant latency" in caplog.text)
    assert caplog.text.count("Assistant latency") == 1 and "A private question?" not in caplog.text


@pytest.mark.parametrize("new_target", ["time", "assistant"])
async def test_new_voice_begin_stops_pcm_and_discards_pending_answer(flow, new_target):
    link, services, _, claude = flow
    configure_speech(link)
    await capture(link, services.voice, "A private question?")
    await wait_until(lambda: link.ws.send_bytes.await_count == 1)
    await link._extension_request("voice.begin", {"stream": 2, "target": new_target})
    assert events(link, "voice.speak.stop")[0].p == {"stream": 1}
    assert claude.cancelled.is_set()
    count = len(events(link))
    claude.unblock.set()
    await asyncio.sleep(0)
    assert len(events(link)) == count
    assert link.ws.send_bytes.await_count == 1
    assert services.voice.active_count == 1


async def test_assistant_timer_and_room_with_text_only(flow):
    link, services, home, claude = flow
    configure_speech(link)
    await capture(link, services.voice, "timer for five minutes")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    assert events(link, "assistant.timer")[0].p == {"stream": 1, "seconds": 300}
    assert events(link, "voice.reply")[0].p == {"stream": 1, "kind": "timer", "text": "5-minute timer", "final": True}
    await capture(link, services.voice, "Bedroom lights off", stream=2)
    await wait_until(lambda: len(events(link, "voice.reply")) == 2)
    assert events(link, "voice.reply")[-1].p["text"] == "Bedroom lights off"
    assert home.writes == [("one", "home.set", {"id": "a3", "values": {"on": False}})]
    assert not events(link, "voice.speak")
    assert not claude.prompts


async def test_answer_uses_say_fallback_when_native_helper_is_missing(flow, tmp_path, caplog):
    link, services, _, claude = flow
    configure_speech(link)
    native = NativeSpeech((str(tmp_path / "missing-speechd"),))
    services.assistant.native = native
    try:
        await capture(link, services.voice, "A private question?")
        await wait_until(lambda: link.ws.send_bytes.await_count == 1)
        assert events(link, "voice.speak")[0].p["voice"] == "Test voice"
        claude.unblock.set()
        await wait_until(lambda: bool(events(link, "voice.speak.end")))
        assert caplog.text.count("configured speech fallback") == 1
    finally:
        await native.close()


async def test_cancelling_reply_allows_confirmed_home_write_to_finish(flow):
    link, services, home, _ = flow
    started, finish = asyncio.Event(), asyncio.Event()
    request = home.request

    async def delayed(*args):
        started.set()
        await finish.wait()
        return await request(*args)

    home.request = delayed
    await capture(link, services.voice, "Bedroom lights on")
    async with asyncio.timeout(2):
        await started.wait()
    await link._extension_request("voice.begin", {"stream": 2, "target": "time"})
    finish.set()
    await wait_until(lambda: bool(home.writes))
    assert home.writes == [("one", "home.set", {"id": "a3", "values": {"on": True}})]
    assert not events(link, "voice.reply")


async def test_home_error_is_reported_without_claude_or_raw_payload(flow):
    link, services, home, claude = flow
    home.request = AsyncMock(side_effect=LinkError("timeout", "private relay payload"))
    await capture(link, services.voice, "lights on")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    assert events(link, "voice.reply")[0].p == {"stream": 1, "kind": "error", "text": "That timed out.", "final": True}
    assert home.request.await_count == 2
    assert not claude.prompts


_FAKE_CLI = """
import json, os, sys, time
from pathlib import Path
assert not list(Path.cwd().iterdir())
assert os.environ["CLAUDE_CODE_DISABLE_CLAUDE_MDS"] == "1"
count = 0
for line in sys.stdin:
    count += 1
    message = json.loads(line)
    assert message["type"] == "user" and message["message"]["role"] == "user"
    prompt = message["message"]["content"]
    if prompt == "exit":
        sys.exit(1)
    delta = {"type": "text_delta", "text": f"{count}. {prompt}"}
    print(json.dumps({"type": "stream_event", "event": {"type": "content_block_delta", "delta": delta}}), flush=True)
    if prompt == "wait":
        time.sleep(0.04)
    print(json.dumps({"type": "result", "subtype": "success", "result": "do not duplicate"}), flush=True)
"""


async def test_claude_processes_are_isolated_reused_drained_and_restarted(tmp_path):
    cli = ClaudeCli(tmp_path, executable=sys.executable, args=("-u", "-c", _FAKE_CLI), idle_seconds=0.15)

    async def ask(device, text):
        return "".join([part async for part in cli.stream(device, text)])

    try:
        assert list(tmp_path.iterdir()) == []
        assert await ask("a", "one") == "1. one"
        assert await ask("a", "two") == "2. two"
        assert await ask("b", "one") == "1. one"
        turn = cli.stream("a", "wait")
        assert await anext(turn) == "3. wait"
        await turn.aclose()
        assert await ask("a", "after") == "4. after"
        with pytest.raises(LinkError):
            await ask("a", "exit")
        assert await ask("a", "new") == "1. new"
        await wait_until(lambda: not cli._threads)
        assert await ask("b", "idle") == "1. idle"
    finally:
        await cli.close()
    assert list(tmp_path.iterdir()) == []


@pytest.mark.parametrize(
    ("text", "expected"),
    [
        ("Start a session on my Mac and fix the iPlex crash.", Handoff("claude", "Fix the iPlex crash.")),
        ("start a session and fix it", Handoff("claude", "Fix it")),
        ("start a session to update Orb", Handoff("claude", "Update Orb")),
        ("start a session on my Mac to check logs", Handoff("claude", "Check logs")),
        ("Start a session on my Mac, and check logs", Handoff("claude", "Check logs")),
        ("On my Mac, tidy up the README", Handoff("claude", "Tidy up the README")),
        ("on my mac: summarize the failing tests", Handoff("claude", "Summarize the failing tests")),
        ("on my Mac inspect the build", Handoff("claude", "Inspect the build")),
        ("have Codex run the tests", Handoff("codex", "Run the tests")),
        ("ask codex to fix iPlex", Handoff("codex", "Fix iPlex")),
        ("Ask Claude Code to review the Orb diff", Handoff("claude", "Review the Orb diff")),
        ("have claude code look at the Swift code", Handoff("claude", "Look at the Swift code")),
        ("tell Codex to document the API", Handoff("codex", "Document the API")),
        ("on my Mac, use Codex to inspect the logs", Handoff("codex", "Use Codex to inspect the logs")),
        ("please ask Codex to  check  the docs  ", Handoff("codex", "Check  the docs")),
        ("HAVE CODEX review the Symbols API", Handoff("codex", "Review the Symbols API")),
        ("ask Claude Code to inspect the codex bridge", Handoff("codex", "Inspect the codex bridge")),
        ("tell Claude Code to “review this”", Handoff("claude", "“Review this”")),
        ("what's Claude?", None),
        ("Can Codex help with this?", None),
        ("how do I start a session on my Mac and run tests?", None),
        ("what would happen if I ask Codex to fix it?", None),
        ("start a session", None),
        ("start a session on my Mac to", None),
        ("Ask Codex to …", None),
        ("on my Mac,", None),
        ("there is a bug on my Mac, fix it", None),
        ("ask Claude a question", None),
        ("tell me about Codex", None),
        ("have Codexical play a song", None),
        ("Have you tried Claude Code?", None),
        ("lights out", None),
        ("", None),
    ],
)
def test_handoff_intent(text, expected):
    assert parse_handoff(text) == expected


def test_configured_projects_must_be_an_existing_absolute_directory(tmp_path, monkeypatch):
    root = tmp_path / "projects"
    root.mkdir()
    assumed_home = tmp_path / "home"
    assumed_home.mkdir()
    monkeypatch.setattr(Path, "home", lambda: assumed_home)
    config = tmp_path / "assistant.json"
    assert load_projects(config) == assumed_home.resolve()
    for value in ("projects", str(tmp_path / "absent"), None, False, str(config)):
        config.write_text(json.dumps({"projects": value}))
        assert load_projects(config) == assumed_home.resolve()
    config.write_text(json.dumps({"projects": str(root)}))
    assert load_projects(config) == root.resolve()


def test_project_match_uses_immediate_dirs_and_rejects_external_symlinks(tmp_path):
    root = (tmp_path / "projects").resolve()
    root.mkdir()
    orb, ui, outside = root / "Orb", root / "Orb-Home_UI.v2", tmp_path / "outside"
    for path in (orb, ui, outside, orb / "Nested"):
        path.mkdir()
    (root / "Outside Project").symlink_to(outside, target_is_directory=True)
    (root / "Local Alias").symlink_to(ui, target_is_directory=True)
    (root / "README").touch()
    assert select_project(root, "have Codex fix the ORB home-ui v2 app") == (ui, ui.name)
    assert select_project(root, "ask Claude Code to fix Orb") == (orb, orb.name)
    assert select_project(root, "on my Mac, repair local-alias") == (ui, "Local Alias")
    for text in ("check the weather", "fix Outside Project", "inspect Nested", "read README"):
        assert select_project(root, text) == (root, "")


@pytest.mark.parametrize(
    ("text", "kind", "prompt", "model"),
    [
        ("Have Codex fix Orb", "codex", "Fix Orb", None),
        ("Ask Claude Code to fix Orb", "claude", "Fix Orb", "opus"),
    ],
)
async def test_handoff_starts_agent_and_speaks_ack(flow, tmp_path, text, kind, prompt, model):
    link, services, _, claude = flow
    configure_speech(link)
    project = tmp_path / "Orb"
    project.mkdir()
    assistant = services.assistant
    assistant.projects = tmp_path.resolve()
    assistant.start_session = AsyncMock(return_value={"id": "job", "state": "busy"})
    await capture(link, services.voice, text)
    await wait_until(lambda: bool(events(link, "voice.speak.end")))
    assistant.start_session.assert_awaited_once_with(kind, str(project.resolve()), prompt, model)
    assert [event.p for event in events(link, "voice.reply")] == [
        {"stream": 1, "kind": "handoff", "text": "On it", "final": True}
    ]
    assert events(link, "voice.speak")[0].p["text"] == "On it"
    assert [event.p for event in events(link, "assistant.job")] == [
        {"session": "job", "title": "Orb", "state": "running"}
    ]
    assert not claude.prompts


async def test_handoff_without_agents_reports_the_specified_error(flow):
    link, services, _, claude = flow
    await capture(link, services.voice, "Tell Codex to update the README")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    assert events(link, "voice.reply")[0].p == {
        "stream": 1,
        "kind": "error",
        "text": "Agents aren't running on the Mac",
        "final": True,
    }
    assert not claude.prompts


@pytest.mark.parametrize("failure", ["fast", "while_speaking", "after_reply"])
async def test_handoff_start_failure_receipt_or_private_log(flow, tmp_path, caplog, failure):
    link, services, _, claude = flow
    release = asyncio.Event()

    async def rejected(*_):
        if failure != "fast":
            await release.wait()
        raise LinkError("internal", "Private prompt and path")

    if failure == "while_speaking":
        configure_speech(link)
        render = services.assistant.speech.render_pcm

        async def delayed(text, *, rate):
            if text == "On it":
                await asyncio.Event().wait()
            return await render(text, rate=rate)

        services.assistant.speech.render_pcm = delayed
    services.assistant.projects = tmp_path.resolve()
    services.assistant.start_session = rejected

    await capture(link, services.voice, "Have Codex check the logs")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    if failure == "after_reply":
        await wait_until(
            lambda: all(task.get_name() != "orb-assistant" for task in services.assistant.supervisor.tasks)
        )
    release.set()
    await wait_until(lambda: "Agent hand-off start failed" in caplog.text)
    if failure != "after_reply":
        await wait_until(lambda: events(link, "voice.reply")[-1].p["kind"] == "error")
    kinds = [event.p["kind"] for event in events(link, "voice.reply")]
    assert (
        kinds
        == {
            "fast": ["error"],
            "while_speaking": ["handoff", "error"],
            "after_reply": ["handoff"],
        }[failure]
    )
    assert all(event.p["final"] for event in events(link, "voice.reply"))
    assert "Private prompt and path" not in caplog.text
    assert not events(link, "assistant.job")
    assert not claude.prompts


async def test_handoff_jobs_fan_out_only_to_starting_device_room_links(flow, tmp_path):
    link, services, _, _ = flow
    now = 100.0
    assistant = services.assistant
    assistant.clock = lambda: now
    assistant.projects = tmp_path.resolve()
    assistant.start_session = AsyncMock(
        side_effect=[
            {"id": "first", "state": "idle"},
            {"id": "second", "state": "waiting"},
        ]
    )

    def peer(device, caps):
        ws = SimpleNamespace(send_str=AsyncMock(), send_bytes=AsyncMock())
        other = Link(services, ws, "test", "127.0.0.1")
        other.state, other.device_id, other.caps = "online", device, caps
        services.sessions.attach(other)
        return other

    sibling = peer("one", {"home", "room"})
    legacy = peer("one", {"home"})
    stranger = peer("other", {"home", "room"})
    await capture(link, services.voice, "Start a session to check the logs")
    await wait_until(lambda: bool(events(sibling, "assistant.job")))
    assistant.update_job("first", "busy")
    assistant.update_job("first", "waiting")
    assistant.update_job("first", "busy")
    assistant.update_job("first", "done")
    assistant.update_job("first", "idle")
    assistant.update_job("unknown", "waiting")
    now += 1
    await capture(link, services.voice, "Have Codex check the code", stream=2)
    await wait_until(lambda: len(events(sibling, "assistant.job")) == 5)
    assistant.update_job("second", "error")
    await wait_until(lambda: len(events(sibling, "assistant.job")) == 6)
    expected = [
        {"session": "first", "title": "Claude Code", "state": state}
        for state in ("running", "waiting", "running", "done")
    ] + [{"session": "second", "title": "Codex", "state": state} for state in ("waiting", "failed")]
    assert [event.p for event in events(link, "assistant.job")] == expected
    assert [event.p for event in events(sibling, "assistant.job")] == expected
    assert not events(legacy, "assistant.job")
    assert not events(stranger, "assistant.job")
    assert assistant.recent_job("one") == expected[-1]
    now += 3601
    assert assistant.recent_job("one") is None


async def test_job_retention_and_utf8_title_bound(tmp_path):
    now = 0.0
    name = "é" * 40
    (tmp_path / name).mkdir()
    starts = AsyncMock(side_effect=[{"id": str(i), "state": "busy"} for i in range(9)])
    notices = []
    assistant = Assistant(
        None,
        None,
        FakeClaude(),
        projects=tmp_path.resolve(),
        start_session=starts,
        clock=lambda: now,
        publish_job=lambda device, job: notices.append((device, job)),
    )
    try:
        for _ in range(9):
            assert await assistant._start_job("orb", Handoff("codex", "Fix the project"), f"Fix {name}")
        assert list(assistant._jobs) == [str(i) for i in range(1, 9)]
        assert assistant.recent_job("orb") == {"session": "8", "title": "é" * 32, "state": "running"}
        assistant.update_job("0", "done")
        assert len(notices) == 9
        now += 24 * 3600 + 1
        assistant.update_job("8", "waiting")
        assert assistant._jobs == {}
        assert len(notices) == 9
    finally:
        await assistant.close()


def test_claude_cli_finds_the_binary_launchd_cannot(monkeypatch, tmp_path):
    # launchd's PATH lacks ~/.local/bin; the assistant must resolve the CLI the
    # way the agents integration does, or every question fails under the hub.
    from pathlib import Path

    import orb_agents.usage

    from orb_hub.assistant import ClaudeCli

    monkeypatch.setattr(orb_agents.usage, "resolve_claude_binary", lambda: Path("/opt/claude/bin/claude"))
    assert ClaudeCli(tmp_path).executable == "/opt/claude/bin/claude"
    assert ClaudeCli(tmp_path, executable="/custom/claude").executable == "/custom/claude"


@pytest.fixture
def message_targets():
    return [
        session("iplex", agent="claude", project="iPlex", title="Playback check", can_message=True),
        session("iplex-ui", agent="claude", project="iPlex-UI.V2", title="Screen work", can_message=True),
        session("stocks", agent="codex", project="Stocks", title="Watchlist", can_message=True),
        session("stocks-app", agent="codex", project="Stocks App", title="Markets", can_message=True),
        session("switchboard", agent="codex", project="Switchboard", title="Server work", can_message=True),
    ]


@pytest.mark.parametrize(
    ("text", "key", "body"),
    [
        ("tell the iPlex session to run the tests again", "iplex", "Run the tests again"),
        ("tell iPlex session that the tests passed.", "iplex", "The tests passed."),
        ("Tell the Playback Check session to re-run unit tests", "iplex", "Re-run unit tests"),
        ("tell iPlex to run the tests", "iplex", "Run the tests"),
        ("tell iPlex to ask the Stocks session to check its logs", "iplex", "Ask the Stocks session to check its logs"),
        ("tell iplex to check the Codex adapter", "iplex", "Check the Codex adapter"),
        ("tell Claude in iPlex to run tests", "iplex", "Run tests"),
        ("Tell Claude Code in Playback Check: review the logs", "iplex", "Review the logs"),
        ("tell CODEX in Stocks run tests", "stocks", "Run tests"),
        ("tell Codex in Stocks App run tests", "stocks-app", "Run tests"),
        ("tell Codex in Stocks, run tests", "stocks", "Run tests"),
        ("tell Codex in Stocks session to run tests", "stocks", "Run tests"),
        ("tell Codex in Stocks ask the iPlex session to run tests", "stocks", "Ask the iPlex session to run tests"),
        ("ask the Switchboard session whether the checks passed?", "switchboard", "Whether the checks passed?"),
        ("Ask the Switchboard session to review the logs", "switchboard", "Review the logs"),
        ("ask the Switchboard session about the latest changes", "switchboard", "About the latest changes?"),
        ("message the iPlex UI v2: run the tests now", "iplex-ui", "Run the tests now"),
        ("please message stocks_app:  the benchmark is ready ", "stocks-app", "The benchmark is ready"),
        ("message iPlex: «rerun»", "iplex", "«Rerun»"),
        ("tell the Claude iPlex UI v2 session to run checks", "iplex-ui", "Run checks"),
    ],
)
def test_session_message_intent(message_targets, text, key, body):
    intent = parse_session_message(text, message_targets)
    assert intent.text == body
    assert [match["id"] for match in intent.matches] == [key]


@pytest.mark.parametrize(
    "text",
    [
        "tell me a joke",
        "tell me about Codex",
        "tell me to ask the iPlex session to run tests",
        "tell me what the Stocks session was doing",
        "what's Claude?",
        "have Codex fix iPlex",
        "tell Codex to fix the iPlex session to handle errors",
        "ask Claude Code to check the Stocks session about permissions",
        "start a session on my Mac and run tests",
        "tell Nonexistent to run tests",
        "tell iPlex that the tests passed",
        "tell Codex in Stocks",
        "tell Codex in Stocks to",
        "message iPlex:",
        "message iPlex the tests are passing",
        "what can I message iPlex:",
    ],
)
def test_non_message_intent_keeps_other_routes(message_targets, text):
    assert parse_session_message(text, message_targets) is None


def test_session_message_missing_ambiguous_and_provider_narrowing(message_targets):
    projects = message_targets + [
        session("iplex-codex", agent="codex", project="iPlex", title="Tests"),
        session("codex-project", agent="codex", project="Codex"),
        session("two", agent="codex", project="Other", title="Playback check"),
    ]
    missing = parse_session_message("tell the Missing session to run tests", projects)
    assert (missing.name, missing.matches) == ("Missing", ())
    wrong_provider = parse_session_message("tell Claude in Missing Project to run tests", projects)
    assert (wrong_provider.name, wrong_provider.matches) == ("Missing Project", ())
    missing_project = parse_session_message("tell the Codex Missing session to run tests", projects)
    assert not missing_project.matches
    codex_project = parse_session_message("tell Codex in Codex to run tests", projects)
    assert [match["id"] for match in codex_project.matches] == ["codex-project"]
    assert [match["id"] for match in parse_session_message("tell iPlex to run tests", projects).matches] == [
        "iplex",
        "iplex-codex",
    ]
    assert [match["id"] for match in parse_session_message("tell Codex in iPlex run tests", projects).matches] == [
        "iplex-codex"
    ]
    assert [match["id"] for match in parse_session_message("message Playback Check: run tests", projects).matches] == [
        "iplex",
        "two",
    ]


@pytest.mark.parametrize("status", ["queued", "delivered"])
async def test_assistant_session_message_uses_send_path_and_speaks_sent(flow, status):
    link, services, _, claude = flow
    configure_speech(link)
    await services.sessions.upsert_session(
        session("agent", agent="codex", project="iPlex", state="idle", can_message=True)
    )
    await services.sessions.set_prefs("one", {"idle_minutes": 0})
    page = services.sessions.list_sessions("one", {"include": "idle"})
    assert [value["id"] for value in page["sessions"]] == ["agent"]
    handler = AsyncMock(return_value={"accepted": True, "status": status, "reason": "Accepted by fake provider"})
    services.sessions.register_message_handler("agent", handler)
    services.assistant.start_session = AsyncMock()
    await capture(link, services.voice, "Tell the iPlex session to run the tests again")
    await wait_until(lambda: bool(events(link, "voice.speak.end")))
    handler.assert_awaited_once_with("one", "Run the tests again", stream=None)
    assert [event.p for event in events(link, "voice.reply")] == [
        {"stream": 1, "kind": "message", "text": "Sent to iPlex", "final": True}
    ]
    assert events(link, "voice.speak")[0].p["text"] == "Sent"
    services.assistant.start_session.assert_not_called()
    assert not claude.prompts


@pytest.mark.parametrize(
    ("phrase", "expected"),
    [
        ("Tell the Missing session to rerun the tests", "No Missing session is running"),
        ("Tell the Playback Check session to rerun the tests", "Which session: iPlex or Stocks?"),
        ("Tell the Observer session to rerun the tests", "No Observer session is running"),
        ("Tell the Disabled session to rerun the tests", "No Disabled session is running"),
    ],
)
async def test_assistant_session_address_errors_are_private_and_send_nothing(flow, phrase, expected):
    link, services, _, claude = flow
    entries = (
        ("iplex", "codex", "iPlex", "Playback Check", True),
        ("stocks", "codex", "Stocks", "Playback Check", True),
        ("observer", "codex", "Observer", "Observed session", False),
        ("hidden", "claude", "Disabled", "Hidden session", True),
    )
    handler = AsyncMock()
    for key, agent, project, title, can_message in entries:
        await services.sessions.upsert_session(
            session(key, agent=agent, project=project, title=title, state="busy", can_message=can_message)
        )
        services.sessions.register_message_handler(key, handler)
    await services.sessions.set_prefs("one", {"sources": {"claude": False}})
    services.assistant.start_session = AsyncMock()
    await capture(link, services.voice, phrase)
    await wait_until(lambda: bool(events(link, "voice.reply")))
    assert [event.p for event in events(link, "voice.reply")] == [
        {"stream": 1, "kind": "error", "text": expected, "final": True}
    ]
    handler.assert_not_called()
    services.assistant.start_session.assert_not_called()
    assert not claude.prompts


async def test_assistant_session_send_surfaces_existing_delivery_error(flow):
    link, services, _, claude = flow
    await services.sessions.upsert_session(session("agent", project="iPlex", can_message=True))
    handler = AsyncMock(side_effect=LinkError("busy", "Agent could not accept this message"))
    services.sessions.register_message_handler("agent", handler)
    await capture(link, services.voice, "Message iPlex: rerun tests")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    assert events(link, "voice.reply")[0].p == {
        "stream": 1,
        "kind": "error",
        "text": "Agent could not accept this message",
        "final": True,
    }
    handler.assert_awaited_once_with("one", "Rerun tests", stream=None)
    assert not claude.prompts


async def test_new_capture_stops_session_reply_while_confirmed_delivery_settles(flow):
    link, services, _, _ = flow
    await services.sessions.upsert_session(session("agent", project="iPlex", can_message=True))
    entered, finish, accepted = asyncio.Event(), asyncio.Event(), asyncio.Event()

    async def handle(_device, _text, *, stream):
        entered.set()
        await finish.wait()
        accepted.set()

    services.sessions.register_message_handler("agent", handle)
    await capture(link, services.voice, "Tell iPlex to rerun tests")
    await asyncio.wait_for(entered.wait(), 2)
    await link._extension_request("voice.begin", {"stream": 2, "target": "time"})
    finish.set()
    await asyncio.wait_for(accepted.wait(), 2)
    assert not events(link, "voice.reply")


def test_asking_a_session_keeps_the_question():
    from orb_hub.assistant import parse_session_message

    sessions = [{"id": "codex:2", "agent": "codex", "title": "Stocks", "project": "Stocks", "can_message": True}]
    assert parse_session_message("Ask the Stocks session whether CI passed", sessions).text == "Whether CI passed?"
    assert (
        parse_session_message("Ask the Stocks session about the flaky test", sessions).text == "About the flaky test?"
    )
    assert parse_session_message("Ask the Stocks session to rerun CI", sessions).text == "Rerun CI"


class AwayClaude(FakeClaude):
    """The claude command when its sign-in has run out."""

    async def stream(self, device, prompt):
        raise LinkError("unauthorized", "Claude could not answer right now")
        yield


class FakeDesk:
    def __init__(self):
        self.held = []

    def hold(self, device, stream, todo):
        self.held.append(todo.title)

    def forget(self, device, stream):
        pass

    def keep_all(self, device, todos):
        self.held += [todo.title for todo in todos]


async def test_signed_out_claude_is_named_and_a_todo_survives_it(flow):
    link, services, _, _ = flow
    services.assistant.claude, services.assistant.todos = AwayClaude(), FakeDesk()
    link.caps.add("say")
    await capture(link, services.voice, "Tell me a story")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    reply = events(link, "voice.reply")[-1].p
    assert (reply["kind"], reply["text"]) == ("error", "Claude is signed out on the Mac.")
    await capture(link, services.voice, "Note to self, return the library books", stream=2)
    await wait_until(lambda: events(link, "voice.reply")[-1].p["kind"] == "todo")
    assert services.assistant.todos.held == ["Note to self, return the library books"]


async def test_the_model_can_fill_in_a_card(flow):
    link, services, _, claude = flow

    async def stream(device, prompt):
        for piece in ("TODO|Call the", " bank|2026-12-18"):
            yield piece

    claude.stream, services.assistant.todos = stream, FakeDesk()
    link.caps.add("say")
    await capture(link, services.voice, "I called the bank to my to-do list for Friday")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    reply = events(link, "voice.reply")[-1].p
    assert reply["kind"] == "todo" and reply["todo"]["title"] == "Call the bank"
    assert reply["todo"]["stops"][reply["todo"]["stop"]] == "Friday"


async def test_play_a_game_by_name(flow):
    link, services, _, claude = flow
    link.caps.add("say")
    await capture(link, services.voice, "Let's play Echo.")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    assert events(link, "assistant.play")[0].p == {"stream": 1, "game": "echo"}
    assert events(link, "voice.reply")[-1].p["kind"] == "game"
    assert not claude.prompts


async def test_a_timer_and_a_todo_said_together_both_happen(flow):
    link, services, _, claude = flow

    async def stream(device, prompt):
        yield "TIMER|600\nTODO|Eggs|today\nBoth done."

    claude.stream, services.assistant.todos = stream, FakeDesk()
    link.caps.add("say")
    await capture(link, services.voice, "Ten minutes for the pasta and put eggs down for today")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    assert events(link, "assistant.timer")[0].p["seconds"] == 600
    assert services.assistant.todos.held == ["Eggs"] and events(link, "voice.reply")[-1].p["kind"] == "todo"


async def test_two_things_said_at_once_are_both_kept(flow):
    link, services, _, claude = flow

    async def stream(device, prompt):
        yield "TODO|Milk and eggs|inbox\nREMIND|Call the bank|2026-12-13T09:00"

    claude.stream, services.assistant.todos = stream, FakeDesk()
    link.caps.add("say")
    await capture(link, services.voice, "Add milk and eggs and remind me at nine to call the bank")
    await wait_until(lambda: bool(events(link, "voice.reply")))
    assert services.assistant.todos.held == ["Milk and eggs", "Call the bank"]
    assert events(link, "voice.reply")[-1].p["todo"]["list"] == "Reminders"
