from __future__ import annotations

import asyncio
import ctypes
import json
import os
import sys
import threading
import uuid
from datetime import UTC, datetime
from pathlib import Path

import pytest

from orb_agents import AgentManager
from orb_agents.claude import (
    ClaudeAdapter,
    _desktop_pids,
    _transcript_metadata,
    parse_agent_record,
)
from orb_agents.hooks import HookServer
from orb_agents.models import (
    AgentError,
    Session,
    SessionUnavailable,
    UnsupportedOperation,
)
from orb_agents.process_table import _ProcBSDInfo, _read_process_table
from orb_agents.store import StateStore

FAKE = Path(__file__).parent / "fixtures" / "claude_fake.py"


async def until(predicate, timeout_seconds=3):
    async with asyncio.timeout(timeout_seconds):
        while not predicate():  # noqa: ASYNC110 - poll the public snapshot in a subprocess integration test
            await asyncio.sleep(0.005)


@pytest.fixture
def store():
    return StateStore()


@pytest.fixture
async def adapter(store, tmp_path):
    instance = ClaudeAdapter(
        store,
        executable=[sys.executable, str(FAKE)],
        config_dir=tmp_path / "config",
        env={"PATH": os.environ["PATH"]},
    )
    yield instance
    await instance.close()
    await store.close()


@pytest.mark.parametrize(
    ("record", "state", "waiting"),
    [
        ({"status": "busy"}, "working", None),
        (
            {"status": "waiting", "waitingFor": "permission_prompt"},
            "needs_approval",
            "permission_prompt",
        ),
        ({"status": "waiting", "waitingFor": "Question"}, "waiting_input", "Question"),
        ({"status": "waiting"}, "waiting_input", None),
        ({"status": "idle"}, "idle", None),
        ({"state": "done"}, "done", None),
        ({"state": "failed"}, "error", None),
    ],
)
def test_discovery_status_mapping(record, state, waiting):
    session = parse_agent_record(
        {"sessionId": "id", "cwd": "/tmp/test", "name": "Session", **record}
    )
    assert session.id == "claude:id"
    assert session.state == state
    assert session.waiting_for == waiting


def test_discovery_bad_id_and_timestamp():
    assert parse_agent_record({"sessionId": 22}) is None
    session = parse_agent_record({"sessionId": "id", "updatedAt": 1_000_000_000_000})
    assert session.updated_at == datetime.fromtimestamp(1_000_000_000, UTC)
    assert (
        parse_agent_record(
            {"sessionId": "id", "updatedAt": "invalid"}
        ).updated_at.tzinfo
        is UTC
    )


def test_discovery_without_updated_at_uses_native_start_time_for_new_session():
    # The installed `agents --json` serializer has startedAt, not updatedAt.
    started = datetime(2026, 10, 27, 12, tzinfo=UTC)
    record = {
        "sessionId": "id",
        "status": "idle",
        "startedAt": started.timestamp() * 1000,
    }
    session = parse_agent_record(record)
    assert session.updated_at == started
    previous = Session("claude:id", "claude", "cli", "Task", "/tmp", updated_at=started)
    assert (
        parse_agent_record(record, previous=previous).updated_at == previous.updated_at
    )


@pytest.mark.parametrize(
    ("record", "expected"),
    [
        (
            {"name": "ESP32 device detection", "title": "Older alias"},
            "ESP32 device detection",
        ),
        ({"title": "Older alias"}, "Older alias"),
        ({"name": "  ", "title": "Usable alias"}, "Usable alias"),
        ({"name": {"private": "body"}, "title": 17}, "First prompt"),
        ({}, "First prompt"),
    ],
)
def test_discovery_title_precedence_and_partial_metadata(record, expected):
    previous = Session("claude:id", "claude", "cli", "First prompt", "/tmp/project")
    session = parse_agent_record({"sessionId": "id", **record}, previous=previous)
    assert session.title == expected
    assert session.cwd == previous.cwd


def test_discovery_unknown_title_is_not_a_project_or_provider_name():
    session = parse_agent_record({"sessionId": "id", "cwd": "/tmp/project"})
    assert session.title == ""
    assert session.cwd == "/tmp/project"


def test_desktop_origin_uses_process_ancestry_without_arguments():
    assert _desktop_pids(
        {
            1: (0, "/sbin/launchd"),
            2: (1, "/Applications/Claude.app/Contents/MacOS/Claude"),
            3: (2, "claude"),
            4: (1, "/usr/bin/zsh"),
            5: (4, "claude"),
            6: (7, "cycle"),
            7: (6, "cycle"),
        }
    ) == {2, 3}


def test_native_process_table_reads_same_uid_and_uses_executable_paths():
    claude_path = b"/Applications/Claude.app/Contents/MacOS/Claude"
    path_reads = []

    class Libproc:
        def proc_listallpids(self, buffer, size):
            pids = [2, 3, 4, 5, 6, 0]
            if buffer is not None:
                assert size >= ctypes.sizeof(ctypes.c_int) * len(pids)
                buffer[: len(pids)] = pids
            return len(pids)

        def proc_pidinfo(self, pid, flavor, arg, buffer, size):
            assert flavor == 3 and arg == 0
            assert size == 136
            if pid == 5:  # Exited between the list and the read.
                return 0
            info = ctypes.cast(buffer, ctypes.POINTER(_ProcBSDInfo)).contents
            info.pid = pid if pid != 6 else 1
            info.ppid = 2 if pid == 3 else 1
            info.uid = 501 if pid != 4 else 502
            info.comm = b"claude" if pid == 3 else b"Claude"
            return size

        def proc_pidpath(self, pid, buffer, size):
            path_reads.append(pid)
            if pid == 2:
                buffer.value = claude_path
                return len(claude_path)
            return 0

    processes = _read_process_table(Libproc(), 501)
    assert processes == {2: (1, os.fsdecode(claude_path)), 3: (2, "claude")}
    assert path_reads == [2, 3]
    assert _desktop_pids(processes) == {2, 3}


async def test_discovery_reconciliation_uses_idle_and_active_intervals(
    store, tmp_path, monkeypatch
):
    ticks = 0.0
    calls = []
    process_reads = []

    async def capture(*args):
        assert args == ("agents", "--json")
        calls.append(ticks)
        return json.dumps(
            [{"sessionId": "timed", "name": str(ticks), "pid": 2}]
        ).encode()

    def process_table():
        process_reads.append(ticks)
        return {2: (1, "/Applications/Claude.app/Contents/MacOS/Claude")}

    adapter = ClaudeAdapter(store, config_dir=tmp_path, clock=lambda: ticks)
    manager = AgentManager(store=store, adapters={"claude": adapter})
    monkeypatch.setattr(adapter, "_capture", capture)
    monkeypatch.setattr("orb_agents.claude.read_process_table", process_table)
    try:
        first_listing = await adapter.refresh()
        assert first_listing[0].origin == "desktop app"
        ticks = 59.99
        assert await adapter.refresh() is first_listing
        ticks = 60.0
        await manager.refresh()
        assert store.get("claude:timed").title == "60.0"

        manager.set_poll_active(True)
        ticks = 74.99
        await manager.refresh()
        assert calls == [0.0, 60.0]
        ticks = 75.0
        await manager.refresh()
        assert store.get("claude:timed").title == "75.0"

        manager.set_poll_active(False)
        ticks = 90.0
        await manager.refresh()
        assert calls == [0.0, 60.0, 75.0]
        ticks = 135.0
        await manager.refresh()
        assert calls == process_reads == [0.0, 60.0, 75.0, 135.0]
    finally:
        await manager.close()


async def test_discovery_failure_stays_visible_without_respawning(
    store, tmp_path, monkeypatch
):
    ticks = 0.0
    calls = []

    async def capture(*args):
        calls.append(ticks)
        return b"not json"

    adapter = ClaudeAdapter(store, config_dir=tmp_path, clock=lambda: ticks)
    manager = AgentManager(store=store, adapters={"claude": adapter})
    monkeypatch.setattr(adapter, "_capture", capture)
    try:
        for now in (0.0, 10.0, 59.0, 60.0):
            ticks = now
            await manager.refresh()
            assert manager.health["claude"] == "Discovery unavailable (AgentError)"
        assert calls == [0.0, 60.0]
    finally:
        await manager.close()


def test_transcript_only_last_assistant_text_and_bounded(tmp_path):
    native_id = str(uuid.uuid4())
    project = tmp_path / "projects" / "test"
    project.mkdir(parents=True)
    transcript = project / f"{native_id}.jsonl"
    with transcript.open("w") as target:
        target.write("x" * 150_000 + "\n")
        target.write(
            json.dumps(
                {
                    "type": "assistant",
                    "message": {
                        "content": [
                            {"type": "text", "text": "Last text " + "x" * 600},
                            {"type": "tool_use", "input": {"content": "SECRET"}},
                        ]
                    },
                }
            )
            + "\n"
        )
        target.write(
            json.dumps({"type": "user", "message": {"content": "USER SECRET"}}) + "\n"
        )
        target.write('{"unfinished')
    title, text, timestamp = _transcript_metadata(tmp_path, native_id)
    assert title == ""
    assert len(text) == 300
    assert text.startswith("Last text")
    assert "SECRET" not in text
    assert timestamp.tzinfo is UTC
    assert _transcript_metadata(tmp_path, "../../*") == ("", "", None)


def test_transcript_title_uses_first_user_text_from_bounded_head(tmp_path):
    native_id = str(uuid.uuid4())
    project = tmp_path / "projects" / "test"
    project.mkdir(parents=True)
    records = [
        {"type": "user", "isMeta": True, "message": {"content": "System context"}},
        {
            "type": "user",
            "message": {"content": [{"type": "tool_result", "content": "Tool output"}]},
        },
        {
            "type": "user",
            "message": {
                "content": [
                    {
                        "type": "text",
                        "text": "Detect ESP32\n token=throwaway-secret " + "x" * 500,
                    }
                ]
            },
        },
        {"type": "user", "message": {"content": "Later user prompt"}},
        {"type": "assistant", "message": {"content": "Finished"}},
    ]
    transcript = project / f"{native_id}.jsonl"
    transcript.write_text("".join(json.dumps(record) + "\n" for record in records))
    title, text, _ = _transcript_metadata(tmp_path, native_id)
    assert title.startswith("Detect ESP32 token=[redacted]")
    assert len(title) == 120
    assert "throwaway-secret" not in title
    assert "Later" not in title
    assert text == "Finished"


async def test_discovery_merges_hook_title_arriving_during_transcript_read(
    store, tmp_path, monkeypatch
):
    entered, release = threading.Event(), threading.Event()

    def metadata(*args):
        entered.set()
        assert release.wait(2)
        return "", "", None

    async def capture(*args, **kwargs):
        return (
            json.dumps([{"sessionId": "racing", "status": "busy"}]).encode()
            if args[0] == "agents"
            else b""
        )

    adapter = ClaudeAdapter(store, config_dir=tmp_path)
    monkeypatch.setattr(adapter, "_capture", capture)
    monkeypatch.setattr("orb_agents.claude._transcript_metadata", metadata)
    refresh = asyncio.create_task(adapter.refresh())
    try:
        assert await asyncio.to_thread(entered.wait, 2)
        await HookServer(store, "throwaway-hook-key-01234567890123456789").handle(
            {
                "session_id": "racing",
                "hook_event_name": "UserPromptSubmit",
                "cwd": "/tmp/project",
                "prompt": "Detect the board",
            }
        )
        release.set()
        await refresh
        session = store.get("claude:racing")
        assert session.title == "Detect the board"
        assert session.cwd == "/tmp/project"
        assert len(store.sessions()) == 1
    finally:
        release.set()
        await refresh
        await adapter.close()


async def test_the_orbs_own_assistant_is_not_an_agent(store, tmp_path, monkeypatch):
    async def capture(*args, **kwargs):
        return json.dumps(
            [
                {"sessionId": "mine", "cwd": "/tmp/project"},
                {"sessionId": "voice", "cwd": "/data/hub/orb-assistant-zv58ab"},
            ]
        ).encode()

    adapter = ClaudeAdapter(store, config_dir=tmp_path)
    monkeypatch.setattr(adapter, "_capture", capture)
    await adapter.refresh()
    assert [session.id for session in store.sessions()] == ["claude:mine"]
    await adapter.close()


async def test_discovery_and_sources_share_transcript_path_cache(
    store, tmp_path, monkeypatch
):
    native_id = str(uuid.uuid4())
    projects = tmp_path / "projects"
    original = projects / "original" / f"{native_id}.jsonl"
    original.parent.mkdir(parents=True)
    original.write_text(
        json.dumps({"type": "assistant", "message": {"content": "First"}}) + "\n"
    )
    ticks = 0.0
    adapter = ClaudeAdapter(store, config_dir=tmp_path, clock=lambda: ticks)
    glob = Path.glob
    searches = []

    def count_glob(path, pattern):
        if path == projects:
            searches.append(pattern)
        return glob(path, pattern)

    async def capture(*args, **kwargs):
        return (
            json.dumps([{"sessionId": native_id}]).encode()
            if args[0] == "agents"
            else b""
        )

    monkeypatch.setattr(Path, "glob", count_glob)
    monkeypatch.setattr(adapter, "_capture", capture)
    await adapter.refresh()
    assert store.get(f"claude:{native_id}").last_assistant_message == "First"
    assert adapter.transcript_sources(store.sessions())[0].path == original
    ticks += 60
    await adapter.refresh()
    assert len(searches) == 1

    moved = projects / "moved" / original.name
    moved.parent.mkdir()
    original.rename(moved)
    moved.write_text(
        json.dumps({"type": "assistant", "message": {"content": "Second"}}) + "\n"
    )
    assert adapter.transcript_sources(store.sessions())[0].path == moved
    ticks += 60
    await adapter.refresh()
    assert store.get(f"claude:{native_id}").last_assistant_message == "Second"
    assert len(searches) == 2
    await adapter.close()


@pytest.mark.parametrize("hook_before_listing", [False, True])
async def test_discovery_uses_prompt_until_real_name_is_available(
    store, tmp_path, monkeypatch, hook_before_listing
):
    native_id = str(uuid.uuid4())
    project = tmp_path / "projects" / "test"
    project.mkdir(parents=True)
    (project / f"{native_id}.jsonl").write_text(
        json.dumps({"type": "user", "message": {"content": "Detect the board"}}) + "\n"
    )
    record = {"sessionId": native_id, "cwd": "/tmp/project", "status": "busy"}
    ticks = 0.0

    async def capture(*args, **kwargs):
        return json.dumps([record]).encode() if args[0] == "agents" else b""

    adapter = ClaudeAdapter(store, config_dir=tmp_path, clock=lambda: ticks)
    monkeypatch.setattr(adapter, "_capture", capture)
    try:
        if hook_before_listing:
            await HookServer(store, "throwaway-hook-key-01234567890123456789").handle(
                {
                    "session_id": native_id,
                    "hook_event_name": "UserPromptSubmit",
                    "cwd": "/tmp/project",
                    "prompt": "A later turn seen before discovery",
                }
            )
        await adapter.refresh()
        assert store.get(f"claude:{native_id}").title == "Detect the board"
        record["name"] = "ESP32 device detection"
        ticks += 60
        await adapter.refresh()
        assert store.get(f"claude:{native_id}").title == "ESP32 device detection"
        record.pop("name")
        ticks += 60
        await adapter.refresh()
        assert store.get(f"claude:{native_id}").title == "ESP32 device detection"
    finally:
        await adapter.close()


async def test_discovery_tracks_departed_sessions(store, tmp_path):
    ticks = 0.0
    records = [
        {
            "sessionId": "observed",
            "cwd": str(tmp_path),
            "kind": "interactive",
            "name": "Observed",
            "status": "busy",
        }
    ]
    adapter = ClaudeAdapter(
        store,
        executable=[sys.executable, str(FAKE)],
        config_dir=tmp_path,
        env={"PATH": os.environ["PATH"], "ORB_FAKE_AGENTS": json.dumps(records)},
        clock=lambda: ticks,
    )
    try:
        await adapter.refresh()
        assert store.get("claude:observed").state == "working"
        adapter.env["ORB_FAKE_AGENTS"] = "[]"
        ticks += 60
        await adapter.refresh()
        assert store.get("claude:observed").state == "done"
    finally:
        await adapter.close()


async def test_discovery_names_owned_session_without_resetting_state(
    adapter, store, tmp_path, monkeypatch
):
    session = await adapter.start(str(tmp_path), "First prompt")
    await until(lambda: store.get(session.id).state == "idle")

    async def capture(*args, **kwargs):
        return (
            json.dumps(
                [
                    {
                        "sessionId": session.id.removeprefix("claude:"),
                        "name": "Real owned name",
                        "status": "busy",
                    }
                ]
            ).encode()
            if args[0] == "agents"
            else b""
        )

    monkeypatch.setattr(adapter, "_capture", capture)
    await adapter.refresh()
    current = store.get(session.id)
    assert current.title == "Real owned name"
    assert current.title_source == "name"
    assert current.origin == "hub-started"
    assert current.state == "idle"


async def test_discovery_malformed_does_not_erase_previous(store, tmp_path):
    adapter = ClaudeAdapter(
        store,
        executable=[sys.executable, str(FAKE)],
        config_dir=tmp_path,
        env={"ORB_FAKE_AGENTS": "not json"},
    )
    with pytest.raises(AgentError, match="discovery"):
        await adapter.refresh()
    await adapter.close()


async def test_discovery_collects_split_json(store, tmp_path):
    adapter = ClaudeAdapter(
        store,
        executable=[sys.executable, str(FAKE)],
        config_dir=tmp_path,
        env={
            "ORB_FAKE_SPLIT": "1",
            "ORB_FAKE_AGENTS": json.dumps([{"sessionId": "split", "status": "busy"}]),
        },
    )
    try:
        await adapter.refresh()
        assert store.get("claude:split").state == "working"
    finally:
        await adapter.close()


async def test_discovery_output_is_bounded(store, tmp_path):
    adapter = ClaudeAdapter(
        store,
        executable=[sys.executable, str(FAKE)],
        config_dir=tmp_path,
        env={"ORB_FAKE_OVERSIZE": "1"},
    )
    try:
        with pytest.raises(AgentError, match="size limit"):
            await adapter.refresh()
    finally:
        await adapter.close()


async def test_owned_start_and_send_are_persistent(adapter, store, tmp_path):
    session = await adapter.start(str(tmp_path), "first", model="fake-cheapest")
    assert session.origin == "hub-started"
    await until(lambda: store.get(session.id).state == "idle")
    assert store.get(session.id).last_assistant_message == "Reply to first"
    await adapter.send(session.id, "second")
    await until(
        lambda: store.get(session.id).last_assistant_message == "Reply to second"
    )
    assert adapter.owns(session.id)
    await adapter.close()
    assert store.get(session.id).state == "done"
    assert all(
        child.process.returncode is not None for child in adapter._owned.values()
    )


async def test_send_does_not_overwrite_result_received_during_drain(
    adapter, store, tmp_path, monkeypatch
):
    session = await adapter.start(str(tmp_path), "first")
    await until(lambda: store.get(session.id).state == "idle")
    writer = adapter._owned[session.id].process.stdin
    original_drain = writer.drain

    async def delayed_drain():
        await original_drain()
        await until(
            lambda: store.get(session.id).last_assistant_message == "Reply to raced"
        )

    monkeypatch.setattr(writer, "drain", delayed_drain)
    await adapter.send(session.id, "raced")
    assert store.get(session.id).last_assistant_message == "Reply to raced"
    assert store.get(session.id).state == "idle"


async def test_user_send_rechecks_permission_state_at_write_boundary(
    adapter, store, tmp_path
):
    from dataclasses import replace

    session = await adapter.start(str(tmp_path), "first")
    await until(lambda: store.get(session.id).state == "idle")
    assert adapter.can_message(session.id)
    owned = adapter._owned[session.id]
    await owned.lock.acquire()
    task = asyncio.create_task(adapter.send(session.id, "synthetic followup"))
    await asyncio.sleep(0)
    current = store.get(session.id)
    store.update(replace(current, state="needs_approval"))
    owned.lock.release()
    with pytest.raises(SessionUnavailable, match="no longer accept"):
        await task
    assert store.get(session.id).state == "needs_approval"
    assert store.get(session.id).last_assistant_message == "Reply to first"
    assert not adapter.can_message(session.id)


async def test_close_during_spawn_reaps_child_without_sending(
    adapter, store, tmp_path, monkeypatch
):
    original_create = asyncio.create_subprocess_exec
    starting = asyncio.Event()
    release = asyncio.Event()
    children = []

    async def delayed_create(*args, **kwargs):
        starting.set()
        await release.wait()
        process = await original_create(*args, **kwargs)
        children.append(process)
        return process

    monkeypatch.setattr(asyncio, "create_subprocess_exec", delayed_create)
    launch = asyncio.create_task(adapter.start(str(tmp_path), "never send this"))
    await starting.wait()
    await adapter.close()
    release.set()
    with pytest.raises(SessionUnavailable, match="closed while starting"):
        await launch
    assert len(children) == 1
    assert children[0].returncode is not None
    assert not store.sessions()


@pytest.mark.parametrize("decision", ["allow", "deny"])
async def test_permission_request_and_resolution(adapter, store, tmp_path, decision):
    events = []

    async def collect():
        async for event in store.events():
            events.append(event)

    consumer = asyncio.create_task(collect())
    await asyncio.sleep(0)
    try:
        session = await adapter.start(str(tmp_path), "approve")
        await until(lambda: store.pending_approvals())
        request = store.pending_approvals()[0]
        assert request.session_id == session.id
        assert request.tool == "Write"
        assert "PRIVATE FILE CONTENT" not in request.summary
        assert store.get(session.id).state == "needs_approval"
        with pytest.raises(SessionUnavailable, match="permission"):
            await adapter.send(session.id, "new")
        await store.approve(request.request_id, decision, "Reviewed")
        await until(lambda: store.get(session.id).state == "idle")
        assert store.get(session.id).last_assistant_message == decision
        assert any(event.type == "approval.resolved" for event in events)
        await until(lambda: any(event.type == "turn.completed" for event in events))
        assert any(event.type == "turn.completed" for event in events)
        assert "PRIVATE FILE CONTENT" not in str([event.to_dict() for event in events])
    finally:
        consumer.cancel()
        await asyncio.gather(consumer, return_exceptions=True)


async def test_permission_timeout_denies(adapter, store, tmp_path):
    adapter.approval_timeout = 0.03
    session = await adapter.start(str(tmp_path), "approve")
    await until(lambda: store.get(session.id).last_assistant_message == "deny")
    assert store.pending_approvals() == []


async def test_external_cancel_clears_approval(adapter, store, tmp_path):
    session = await adapter.start(str(tmp_path), "cancel")
    await until(lambda: store.get(session.id).last_assistant_message == "Cancelled")
    assert store.pending_approvals() == []


async def test_send_answers_claude_question_without_permission_approval(
    adapter, store, tmp_path
):
    session = await adapter.start(str(tmp_path), "question")
    await until(lambda: store.get(session.id).state == "waiting_input")
    assert store.get(session.id).waiting_for == "q1: Which color?"
    assert store.pending_approvals() == []
    assert "PRIVATE CHOICE DETAILS" not in str(store.sessions())
    await adapter.send(session.id, "Blue")
    await until(
        lambda: store.get(session.id).last_assistant_message == "Answered: Blue"
    )
    assert adapter._owned[session.id].question is None


async def test_multiple_claude_questions_require_all_question_ids(
    adapter, store, tmp_path
):
    session = await adapter.start(str(tmp_path), "multi-question")
    await until(lambda: store.get(session.id).state == "waiting_input")
    for invalid in ("Blue", '{"q1":"Blue"}', '{"q1":"Blue","q2":2}'):
        with pytest.raises(AgentError) as exc:
            await adapter.send(session.id, invalid)
        assert exc.value.code == "bad_request"
    assert store.get(session.id).state == "waiting_input"
    await adapter.send(session.id, '{"q1":"Blue","q2":"Large"}')
    await until(
        lambda: store.get(session.id).last_assistant_message == "Answered: Blue, Large"
    )


async def test_question_timeout_denies(adapter, store, tmp_path):
    adapter.approval_timeout = 0.02
    session = await adapter.start(str(tmp_path), "question")
    await until(lambda: store.get(session.id).last_assistant_message == "deny")
    assert adapter._owned[session.id].question is None


@pytest.mark.parametrize("prompt", ["question-cancel", "question-result"])
async def test_question_resolved_externally_is_removed(
    adapter, store, tmp_path, prompt
):
    session = await adapter.start(str(tmp_path), prompt)
    await until(lambda: store.get(session.id).state == "idle")
    assert adapter._owned[session.id].question is None
    await adapter.send(session.id, "later")
    await until(
        lambda: store.get(session.id).last_assistant_message == "Reply to later"
    )


async def test_invalid_question_schema_is_denied(adapter, store, tmp_path):
    session = await adapter.start(str(tmp_path), "bad-question")
    await until(lambda: store.get(session.id).last_assistant_message == "deny")
    assert store.pending_approvals() == []


async def test_unknown_control_request_gets_explicit_error(adapter, store, tmp_path):
    session = await adapter.start(str(tmp_path), "unknown")
    await until(lambda: store.get(session.id).last_assistant_message == "unsupported")
    assert store.pending_approvals() == []


@pytest.mark.parametrize("prompt", ["exit", "corrupt", "malformed-control"])
async def test_process_failure_is_visible(adapter, store, tmp_path, prompt):
    session = await adapter.start(str(tmp_path), prompt)
    await until(lambda: store.get(session.id).state == "error")
    with pytest.raises(SessionUnavailable):
        await adapter.send(session.id, "next")


async def test_provider_error_body_is_not_exposed(adapter, store, tmp_path):
    session = await adapter.start(str(tmp_path), "api-error")
    await until(lambda: store.get(session.id).state == "error")
    assert "authentication is unavailable" in store.get(session.id).waiting_for
    assert "PRIVATE PROVIDER BODY" not in str(store.sessions())


async def test_initialization_timeout_cleans_child(store, tmp_path):
    adapter = ClaudeAdapter(
        store,
        executable=[sys.executable, str(FAKE)],
        config_dir=tmp_path,
        env={"ORB_FAKE_HANG": "1"},
        startup_timeout=0.05,
    )
    try:
        with pytest.raises(TimeoutError):
            await adapter.start(str(tmp_path), "hello")
        assert all(
            child.process.returncode is not None for child in adapter._owned.values()
        )
    finally:
        await adapter.close()


@pytest.mark.parametrize("experimental", [False, True])
async def test_existing_session_send_never_guesses_inbox(store, experimental):
    adapter = ClaudeAdapter(store, experimental_inbox=experimental)
    with pytest.raises(UnsupportedOperation):
        await adapter.send("claude:owner-session", "message")
    await adapter.close()


@pytest.mark.parametrize("text", ["", " ", "x" * 8193])
async def test_invalid_send_text(adapter, text):
    with pytest.raises(ValueError):
        await adapter.send("claude:missing", text)


def test_hooks_mode_requires_explicit_settings(store):
    with pytest.raises(ValueError, match="explicit settings"):
        ClaudeAdapter(store, permission_transport="hooks")
    with pytest.raises(ValueError, match="stdio or hooks"):
        ClaudeAdapter(store, permission_transport="invalid")


@pytest.mark.parametrize("prompt", ["approve", "question"])
async def test_decision_delivery_waits_for_claude_write_failure(
    adapter, store, tmp_path, monkeypatch, prompt
):
    session = await adapter.start(str(tmp_path), prompt)
    await until(
        lambda: store.get(session.id).state in {"needs_approval", "waiting_input"}
    )
    entered, release = asyncio.Event(), asyncio.Event()

    async def fail_write(owned, message):
        entered.set()
        await release.wait()
        raise BrokenPipeError("throwaway provider disconnected")

    monkeypatch.setattr(adapter, "_write", fail_write)
    if prompt == "approve":
        operation = store.approve(store.pending_approvals()[0].request_id, "allow")
    else:
        operation = adapter.answer_question(
            session.id, store.get(session.id).question_id, "Blue"
        )
    reply = asyncio.create_task(operation)
    try:
        await asyncio.wait_for(entered.wait(), 1)
        assert not reply.done()
        release.set()
        with pytest.raises(AgentError) as error:
            await reply
        assert error.value.code == "delivery_failed"
    finally:
        release.set()
        await asyncio.gather(reply, return_exceptions=True)


@pytest.mark.parametrize("reuse_request_id", [False, True])
async def test_claude_old_question_id_cannot_answer_replacement(
    adapter, store, tmp_path, reuse_request_id
):
    session = await adapter.start(str(tmp_path), "question")
    await until(lambda: store.get(session.id).state == "waiting_input")
    question_id = store.get(session.id).question_id
    assert question_id
    owned = adapter._owned[session.id]
    old = owned.question
    await adapter._handle(
        owned, {"type": "control_cancel_request", "request_id": old.request_id}
    )
    await until(
        lambda: owned.question is None and old.request_id not in owned.approvals
    )
    await adapter._handle(
        owned,
        {
            "type": "control_request",
            "request_id": old.request_id if reuse_request_id else "new-question",
            "request": {
                "subtype": "can_use_tool",
                "tool_name": "AskUserQuestion",
                "input": {"questions": [{"question": "Which animal?"}]},
            },
        },
    )
    await until(lambda: owned.question is not None)
    with pytest.raises(AgentError) as error:
        await adapter.answer_question(session.id, question_id, "Blue")
    assert error.value.code == "stale_question"
    assert not owned.question.answer.done()


def test_hook_reconciliation_has_a_floor():
    from orb_agents import claude as module

    assert module.HOOK_RECONCILE_FLOOR >= 5.0
    assert module.HOOK_RECONCILE_FLOOR < module._ACTIVE_RECONCILE_INTERVAL


def flags(command):
    return {
        name: command[command.index(name) + 1]
        for name in ("--permission-mode", "--permission-prompts", "--setting-sources")
    }


@pytest.mark.asyncio
@pytest.mark.parametrize("unattended", [False, True])
async def test_only_an_unattended_start_gets_auto_mode_and_owner_settings(
    adapter, tmp_path, monkeypatch, unattended
):
    seen = []
    spawn_process = asyncio.create_subprocess_exec

    async def record(*command, **kwargs):
        seen.append(list(command))
        return await spawn_process(*command, **kwargs)

    monkeypatch.setattr(asyncio, "create_subprocess_exec", record)
    options = {"unattended": True} if unattended else {}
    await adapter.start(str(tmp_path), "first", **options)
    [command] = [c for c in seen if "--session-id" in c]
    if unattended:
        assert flags(command) == {
            "--permission-mode": "auto",
            "--permission-prompts": "none",
            "--setting-sources": "user,project",
        }
        assert "--strict-mcp-config" not in command and "--settings" not in command
    else:
        assert flags(command) == {
            "--permission-mode": "manual",
            "--permission-prompts": "host",
            "--setting-sources": "",
        }
        assert "--strict-mcp-config" in command


@pytest.mark.asyncio
@pytest.mark.parametrize("unattended", [False, True])
async def test_unattended_session_ends_itself_once_idle(
    adapter, store, tmp_path, monkeypatch, unattended
):
    monkeypatch.setattr("orb_agents.claude.UNATTENDED_IDLE", 0.2)
    options = {"unattended": True} if unattended else {}
    session = await adapter.start(str(tmp_path), "first", **options)
    process = adapter._owned[session.id].process
    if unattended:
        async with asyncio.timeout(5):
            await process.wait()
        assert store.get(session.id).state == "done"
    else:
        await asyncio.sleep(0.6)
        assert process.returncode is None
