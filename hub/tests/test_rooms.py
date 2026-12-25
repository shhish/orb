import asyncio
import json
import struct
from unittest.mock import AsyncMock

import pytest
import test_home
from conftest import voice_pcm
from fake_device import paired_device
from test_home import TOKEN, alias, home_parts, next_event, wait_until

from orb_hub.envelope import LinkError
from orb_hub.rooms import DEFAULT_GROUPS, RoomService, load_groups
from orb_hub.session_store import SessionStore
from orb_hub.voice import VoiceService

home_relay = test_home.relay


async def test_room_selection_groups_motion_and_persistence(tmp_path):
    names = ("living ROOM", "Dining", "Kitchen", "Office", "Bedroom", "Bathroom", "Admin")
    home = {"rooms": [{"id": f"r{i}", "name": name} for i, name in enumerate(names)]}
    now = 1000
    store = SessionStore(tmp_path)
    rooms = RoomService(store, lambda _: home, clock=lambda: now)
    state = rooms.state("one")
    assert state["current"] == "living-room"
    assert state["rooms"] == [
        {"id": "living-room", "name": "Living Room", "home_rooms": ["r0"], "auto": True},
        {"id": "dining", "name": "Dining", "home_rooms": ["r1"], "auto": True},
        {"id": "kitchen", "name": "Kitchen", "home_rooms": ["r2"], "auto": True},
        {"id": "office", "name": "Office", "home_rooms": ["r3"], "auto": True},
        {"id": "bedroom", "name": "Bedroom", "home_rooms": ["r4"], "auto": True},
        {"id": "bathroom", "name": "Bathroom", "home_rooms": ["r5"], "auto": False},
    ]
    rooms.motion("r3", now - 120)
    rooms.motion("r4", now - 2)
    rooms.motion("r4", now - 10)  # An out-of-order reading must not move the clock backwards.
    rooms.motion("r2", now - 5)
    rooms.motion("r5")
    assert await rooms.moved("one", 2999) == {"current": "living-room", "source": "last"}
    assert await rooms.moved("one", 3000) == {"current": "bedroom", "source": "motion"}
    assert rooms.state("two")["current"] == "living-room"
    assert await rooms.pick("one", "bathroom") == {"current": "bathroom"}
    now += 119
    assert await rooms.moved("one", 5000) == {"current": "bathroom", "source": "last"}
    with pytest.raises(LinkError, match="not_found"):
        await rooms.pick("one", "admin")
    store.close()

    reopened = SessionStore(tmp_path)
    try:
        rooms = RoomService(reopened, lambda _: home)
        assert rooms.state("one")["current"] == "bathroom"
        assert rooms.state("one")["source"] == "last"
        empty = rooms.state("one", {"rooms": []})
        assert empty == {"rooms": [], "current": "", "source": "last"}
        assert rooms.state("one")["current"] == "bathroom"
    finally:
        reopened.close()


async def test_room_motion_includes_exact_cutoff_and_expires(tmp_path):
    now = 500
    store = SessionStore(tmp_path)
    home = {"rooms": [{"id": "r1", "name": "Office"}, {"id": "r2", "name": "Bedroom"}]}
    rooms = RoomService(store, lambda _: home, clock=lambda: now)
    try:
        rooms.motion("r2", 380)
        assert await rooms.moved("a", 3001) == {"current": "bedroom", "source": "motion"}
        now += 1
        assert await rooms.moved("b", 3001) == {"current": "office", "source": "last"}
    finally:
        store.close()


async def test_manual_only_rooms_need_a_pick_and_groups_fit_device(tmp_path):
    home = {"rooms": [{"id": f"r{n}", "name": "Bathroom"} for n in reversed(range(5))]}
    store = SessionStore(tmp_path)
    rooms = RoomService(store, lambda _: home)
    try:
        state = rooms.state("one")
        assert state["current"] == ""
        assert state["rooms"][0]["home_rooms"] == ["r0", "r1", "r2", "r3"]
        rooms.motion("r0")
        assert await rooms.moved("one", 3000) == {"current": "", "source": "last"}
        await rooms.pick("one", "bathroom")
        assert rooms.state("one")["current"] == "bathroom"
    finally:
        store.close()


def test_room_config_is_case_insensitive_and_invalid_files_fall_back(tmp_path):
    path = tmp_path / "rooms.json"
    assert load_groups(path) == DEFAULT_GROUPS
    data = [{"id": "upstairs", "name": "Upstairs", "home_rooms": ["HOME Office"], "auto": False}]
    path.write_text(json.dumps(data))
    (override,) = load_groups(path)
    assert (override.id, override.name, override.home_rooms, override.auto) == (
        "upstairs",
        "Upstairs",
        ("home office",),
        False,
    )
    for invalid in (
        data * 2,
        [data[0] | {"home_rooms": ["Admin"]}],
        [data[0] | {"auto": 1}],
        [data[0] | {"id": "spaces here"}],
        [data[0] | {"home_rooms": ["Office", "office"]}],
        [data[0] | {"extra": 2}],
    ):
        path.write_text(json.dumps(invalid))
        assert load_groups(path) == DEFAULT_GROUPS


async def test_room_hello_validation_and_motion_on_the_wire(make_hub, short_tmp, home_relay, monkeypatch):
    token_dir = short_tmp / "data" / "home"
    token_dir.mkdir(parents=True, mode=0o700)
    token = token_dir / "homerelay.token"
    token.write_text(TOKEN)
    token.chmod(0o600)
    monkeypatch.setenv("HOMERELAY_URL", home_relay.url)
    hub = await make_hub(home_enabled=True)
    hub.voice = VoiceService(lambda _: "Lights on")
    await wait_until(lambda: hub.home.available)
    device = await paired_device(hub)

    async def reconnect(client, caps, **extra):
        await client.disconnect()
        await client.connect()
        return (await client.hello(caps=caps, **extra))["r"]["caps"]

    try:
        assert await reconnect(device, ["cards", "voice", "room"]) == ["cards", "voice"]
        assert (await device.request("room.pick", {"id": "office"}))["e"]["code"] == "unsupported"
        assert (await device.request("voice.begin", {"stream": 1, "target": "assistant"}))["e"]["code"] == "unsupported"

        offer = ["home", "room", "interest_v1", "power_hint"]
        assert await reconnect(
            device,
            offer,
            interest={"version": 1, "streams": [], "background": True},
            power_hint="background",
            ping_interval_s=45,
        ) == sorted(offer)
        chunks = await home_parts(device)
        method, room = await device.event()
        assert method == "room.state" and room["current"] == "living-room"
        home_aliases = {item["id"] for chunk in chunks for item in chunk["rooms"]}
        assert all(set(group["home_rooms"]) <= home_aliases for group in room["rooms"])
        for method, params, code in (
            ("room.pick", {}, "bad_request"),
            ("room.pick", {"id": "office", "extra": 1}, "bad_request"),
            ("room.pick", {"id": 1}, "bad_request"),
            ("room.pick", {"id": "é"}, "bad_request"),
            ("room.pick", {"id": "missing"}, "not_found"),
            ("room.moved", {}, "bad_request"),
            ("room.moved", {"carried_ms": True}, "bad_request"),
            ("room.moved", {"carried_ms": 3.0}, "bad_request"),
            ("room.moved", {"carried_ms": -1}, "bad_request"),
            ("room.moved", {"carried_ms": 2**32}, "bad_request"),
            ("room.moved", {"carried_ms": 3000, "room": "bedroom"}, "bad_request"),
        ):
            assert (await device.request(method, params))["e"]["code"] == code

        assert (await device.request("room.pick", {"id": "office"}))["r"] == {"current": "office"}
        assert await device.event() == ("room.state", room | {"current": "office", "source": "pick"})
        bedroom = hub.home.accessories[alias("a", "sensor")]["room"]
        assert bedroom not in hub.home.room_service._motion  # Already true in the initial snapshot.
        for value in (False, True, True):
            await hub.home._event(
                "characteristic",
                {
                    "accessoryId": "sensor",
                    "characteristic": "occupancy",
                    "value": value,
                },
            )
        assert hub.home.room_service._motion[bedroom] > 0
        assert (await device.request("room.moved", {"carried_ms": 3000}))["r"] == {
            "current": "bedroom",
            "source": "motion",
        }
        assert await device.event() == ("room.state", room | {"current": "bedroom", "source": "motion"})
    finally:
        await device.aclose()


async def test_room_is_not_negotiated_when_home_bridge_is_disabled(hub):
    device = await paired_device(hub)
    try:
        await device.disconnect()
        await device.connect()
        assert (await device.hello(caps=["home", "room"]))["r"]["caps"] == []
    finally:
        await device.aclose()


async def test_handoff_job_replays_only_after_a_room_hello_and_within_an_hour(
    make_hub, short_tmp, home_relay, monkeypatch
):
    token_dir = short_tmp / "data" / "home"
    token_dir.mkdir(parents=True, mode=0o700)
    token = token_dir / "homerelay.token"
    token.write_text(TOKEN)
    token.chmod(0o600)
    config = short_tmp / "data" / "assistant.json"
    config.write_text(json.dumps({"projects": str(short_tmp)}))
    monkeypatch.setenv("HOMERELAY_URL", home_relay.url)
    hub = await make_hub(home_enabled=True)
    hub.voice = VoiceService(lambda _: "Have Codex fix the build.")
    assert hub.assistant.projects == short_tmp.resolve()
    hub.assistant.start_session = AsyncMock(return_value={"id": "codex:test", "state": "busy"})
    now = 4000.0
    hub.assistant.clock = lambda: now
    device = await paired_device(hub)
    caps = ["cards", "home", "room", "voice"]

    async def reconnect(offer):
        await device.disconnect()
        await device.connect()
        assert (await device.hello(caps=offer))["r"]["caps"] == sorted(offer)

    try:
        await reconnect(caps)
        assert (await device.request("voice.begin", {"stream": 1, "target": "assistant"}))["ok"]
        pcm = voice_pcm()
        for seq, offset in enumerate(range(0, len(pcm), 1024)):
            await device.ws.send_bytes(struct.pack(">BHI", 1, 1, seq) + pcm[offset : offset + 1024])
        assert (await device.request("voice.end", {"stream": 1}))["ok"]
        job = {"session": "codex:test", "title": "Codex", "state": "running"}
        assert await next_event(device, "assistant.job") == job
        hub.assistant.update_job("codex:test", "done")
        job["state"] = "done"
        assert await next_event(device, "assistant.job") == job

        now += 3599
        await reconnect(["home"])
        await home_parts(device)
        with pytest.raises(TimeoutError):
            await asyncio.wait_for(next_event(device, "assistant.job"), 0.1)
        await reconnect(caps)
        assert await next_event(device, "assistant.job") == job

        now += 2
        await reconnect(caps)
        await next_event(device, "room.state")
        with pytest.raises(TimeoutError):
            await asyncio.wait_for(next_event(device, "assistant.job"), 0.1)
        hub.assistant.start_session.assert_awaited_once_with("codex", str(short_tmp.resolve()), "Fix the build.", None)
    finally:
        await device.aclose()
