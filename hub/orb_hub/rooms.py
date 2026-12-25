"""Per-device room selection over the Home model visible to that device."""

import asyncio
import json
import logging
import re
import time
from dataclasses import dataclass

from orb_hub import models
from orb_hub.envelope import LinkError

log = logging.getLogger(__name__)
CARRY_MIN_MS = 3000
MOTION_MAX_AGE = 120
MAX_HOME_ROOMS = 4
ID = re.compile(r"[A-Za-z0-9_-]{1,16}")


@dataclass(frozen=True)
class RoomGroup:
    id: str
    name: str
    home_rooms: tuple[str, ...]
    auto: bool


# Common names; `<hub-data>/rooms.json` says what a home really has (docs/protocol.md).
DEFAULT_GROUPS = (
    RoomGroup("living-room", "Living Room", ("living room",), True),
    RoomGroup("dining", "Dining", ("dining",), True),
    RoomGroup("kitchen", "Kitchen", ("kitchen",), True),
    RoomGroup("office", "Office", ("office",), True),
    RoomGroup("bedroom", "Bedroom", ("bedroom",), True),
    RoomGroup("bathroom", "Bathroom", ("bathroom",), False),
)


def room_id(value):
    if not isinstance(value, str) or not ID.fullmatch(value):
        raise LinkError("bad_request", "Invalid Orb room ID")
    return value


def load_groups(path):
    try:
        with path.open("rb") as file:
            # A compact room configuration never needs more than this.
            raw = json.loads(file.read(16385))
            if file.tell() > 16384 or not isinstance(raw, list) or not 1 <= len(raw) <= 8:
                raise ValueError
        groups, ids, home_names = [], set(), set()
        for row in raw:
            keys = {"id", "name", "home_rooms", "auto"}
            models.fields(row, keys, keys)
            key = room_id(row["id"])
            name = models.text(row["name"], 32).strip()
            members = row["home_rooms"]
            if key in ids or not name or not isinstance(members, list) or not 1 <= len(members) <= MAX_HOME_ROOMS:
                raise ValueError
            names = tuple(models.text(member, 32).casefold() for member in members)
            if any(not member.strip() or member == "admin" for member in names):
                raise ValueError
            if len(set(names)) != len(names) or home_names.intersection(names):
                raise ValueError
            groups.append(RoomGroup(key, name, names, models.boolean(row["auto"])))
            ids.add(key)
            home_names.update(names)
        return tuple(groups)
    except FileNotFoundError:
        pass
    except (OSError, ValueError, LinkError, RecursionError):
        log.warning("Invalid room configuration, using defaults")
    return DEFAULT_GROUPS


class RoomService:
    def __init__(self, store, snapshot, groups=DEFAULT_GROUPS, *, clock=time.time):
        self.store = store
        self.snapshot = snapshot
        self.groups = groups
        self.clock = clock
        self._motion = {}
        self._sources = {}
        self._selection_lock = asyncio.Lock()

    def motion(self, home_room, observed_at=None):
        now = self.clock()
        observed = now if observed_at is None else min(now, observed_at)
        if observed >= now - MOTION_MAX_AGE:
            self._motion[home_room] = max(observed, self._motion.get(home_room, observed))

    def retain_motion(self, home_rooms):
        cutoff = self.clock() - MOTION_MAX_AGE
        self._motion = {key: at for key, at in self._motion.items() if key in home_rooms and at >= cutoff}

    def state(self, device, snapshot=None):
        if snapshot is None:
            snapshot = self.snapshot(device)
        by_name = {}
        for room in snapshot["rooms"]:
            by_name.setdefault(room["name"].casefold(), []).append(room["id"])
        rooms = []
        for group in self.groups:
            aliases = [alias for name in group.home_rooms for alias in sorted(by_name.get(name, ()))]
            if aliases:
                rooms.append(
                    {"id": group.id, "name": group.name, "home_rooms": aliases[:MAX_HOME_ROOMS], "auto": group.auto}
                )
        saved = self.store.get_room(device)
        if any(room["id"] == saved for room in rooms):
            return {"rooms": rooms, "current": saved, "source": self._sources.get(device, "last")}
        fallback = next((room["id"] for room in rooms if room["auto"]), "")
        return {"rooms": rooms, "current": fallback, "source": "last"}

    async def pick(self, device, key):
        async with self._selection_lock:
            if not any(room["id"] == key for room in self.state(device)["rooms"]):
                raise LinkError("not_found", "Unknown Orb room")
            await self._select(device, key, "pick")
        return {"current": key}

    async def moved(self, device, carried_ms):
        async with self._selection_lock:
            state = self.state(device)
            current, source = state["current"], "last"
            if carried_ms >= CARRY_MIN_MS:
                cutoff = self.clock() - MOTION_MAX_AGE
                candidates = (
                    (self._motion.get(alias, float("-inf")), room["id"])
                    for room in state["rooms"]
                    if room["auto"]
                    for alias in room["home_rooms"]
                )
                observed, key = max(candidates, key=lambda item: item[0], default=(float("-inf"), ""))
                if observed >= cutoff:
                    current, source = key, "motion"
                    await self._select(device, current, source)
            if source == "last":
                self._sources.pop(device, None)
        return {"current": current, "source": source}

    async def _select(self, device, key, source):
        if self.store.get_room(device) != key:
            await self.store.set_room(device, key)
        self._sources[device] = source

    async def request(self, device, method, params):
        if method == "room.pick":
            models.fields(params, {"id"}, {"id"})
            return await self.pick(device, room_id(params["id"]))
        models.fields(params, {"carried_ms"}, {"carried_ms"})
        carried = params["carried_ms"]
        if type(carried) is not int or not 0 <= carried <= 0xFFFFFFFF:
            raise LinkError("bad_request", "carried_ms must be a nonnegative 32-bit integer")
        return await self.moved(device, carried)
