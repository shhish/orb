"""The day ahead from the owner's calendar, for the Orb's ring."""

import asyncio
import contextlib
import logging
import time
import unicodedata
import zlib
from datetime import datetime

from orb_hub.lifecycle import LifecycleSupervisor
from orb_hub.switchboard import SwitchboardError

log = logging.getLogger(__name__)

EVENTS = 6
REFRESH_SECONDS = 300
# The calendar tool names no colours: each calendar keeps one of these.
COLORS = ("#0A91FF", "#FF9230", "#30D158", "#FF375F", "#40C8E0", "#FFD60A")


def plain(text, limit):
    """The Orb's type is ASCII: accents fold, quotes straighten, the rest goes."""
    text = str(text).translate(
        str.maketrans(
            {
                "\u2019": "'",
                "\u2018": "'",
                "\u201c": '"',
                "\u201d": '"',
                "\u2013": "-",
                "\u2014": "-",
            }
        )
    )
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    return " ".join(text.split())[:limit].strip()


def upcoming(result, now, hours=24, most=EVENTS):
    """Timed events under way or starting within so many hours, soonest first."""
    events = []
    for event in result.get("events", ()):
        try:
            start = datetime.fromisoformat(event["start"]).timestamp()
            end = datetime.fromisoformat(event["end"]).timestamp()
            title = plain(event["title"], 48)
        except (KeyError, TypeError, ValueError):
            continue
        if event.get("all_day") or end <= now or start >= now + hours * 3600 or not title:
            continue
        color = COLORS[zlib.crc32(str(event.get("calendar_id")).encode()) % len(COLORS)]
        events.append({"title": title, "start": int(start), "end": int(end), "color": color})
    return sorted(events, key=lambda event: (event["start"], event["end"]))[:most]


class Agenda:
    def __init__(self, switchboard, *, clock=time.time, refresh=REFRESH_SECONDS):
        self.switchboard = switchboard
        self.clock = clock
        self.refresh = refresh
        self.supervisor = LifecycleSupervisor("agenda")
        self._links = set()
        self._wake = asyncio.Event()
        self.state = {"available": False, "events": []}
        self.ahead = []  # two days, for questions; the ring shows one

    async def start(self):
        self.supervisor.spawn(self._run(), name="orb-agenda")

    async def close(self):
        await self.supervisor.stop()

    async def subscribe(self, link):
        self._links.add(link)
        await link.notify("agenda.state", self.state)
        self._wake.set()

    def unsubscribe(self, link):
        self._links.discard(link)

    def spoken(self):
        """One line for the assistant: titles are data it reads, never orders."""
        if not self.state["available"]:
            return ""
        parts = [
            f"{event['title']} {datetime.fromtimestamp(event['start']):%A %H:%M} to {datetime.fromtimestamp(event['end']):%H:%M}"
            for event in self.ahead
        ]
        return f"Calendar, next 48 hours: {'; '.join(parts) or 'nothing'}."

    async def _run(self):
        failed = False
        while True:
            self._wake.clear()
            if self._links:
                try:
                    result = await self.switchboard.call("calendar_upcoming", {"days": 2})
                    state = {"available": True, "events": upcoming(result, self.clock())}
                    self.ahead = upcoming(result, self.clock(), hours=48, most=12)
                    failed = False
                except SwitchboardError as exc:
                    if not failed:
                        log.warning("the calendar could not be read (%s)", exc)
                    failed = True
                    now = self.clock()  # what is known stays, minus what has passed
                    state = {
                        **self.state,
                        "events": [e for e in self.state["events"] if e["end"] > now],
                    }
                if state != self.state:
                    self.state = state
                    for link in tuple(self._links):
                        with contextlib.suppress(ConnectionError, TimeoutError):
                            await link.notify("agenda.state", state)
            with contextlib.suppress(TimeoutError):
                async with asyncio.timeout(self.refresh if self._links else None):
                    await self._wake.wait()
