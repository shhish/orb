"""Connection-local, versioned surface interest; legacy peers remain unrestricted."""

STREAMS = {"agents", "usage", "nowplaying", "weather", "home"}
EVENT_STREAM = {
    "session.update": "agents",
    "session.remove": "agents",
    "sessions.summary": "agents",
    "agent.stream": "agents",
    "usage.snapshot": "usage",
    "weather.state": "weather",
    "nowplaying.snapshot": "nowplaying",
    "home.snapshot": "home",
    "home.update": "home",
}


def wants(link, stream):
    interest = getattr(link, "interest", None)
    return interest is None or interest.wants(stream)


def allowed(link, method, params=None):
    interest = getattr(link, "interest", None)
    if method == "home.snapshot" and "room" in getattr(link, "caps", ()):
        return True  # Room aliases must follow their Home snapshot even off the Home surface.
    if method == "sessions.snapshot" and interest is not None and interest.streams is not None:
        # Finish an admitted chunk group even if a swipe changes interest.
        return (
            bool(params and params.get("urgent"))
            or wants(link, "agents")
            or interest.snapshot_open
            or not link.power.have_sessions
        )
    if method == "prefs.update" and interest is not None and interest.streams is not None:
        return not interest.background
    stream = EVENT_STREAM.get(method)
    return stream is None or wants(link, stream)


def duplicate_progress(link, old, value, stream):
    """Only suppress fields whose exact replacement is already in a stream.

    State transitions and identity/permission metadata must reach Session users,
    including approvals. Streamless and legacy clients still need every field.
    """
    interest = getattr(link, "interest", None)
    if interest is None or interest.streams is None or old is None or stream is None:
        return False
    changed = {key for key in value if value[key] != old.get(key)}
    mirrors = {
        "summary": stream["assistant"]["text"],
        "updated": stream["at"],
    }
    return (
        stream["state"] == value["state"]
        and bool(changed)
        and changed <= mirrors.keys()
        and ("summary" not in changed or bool(value["summary"]))
        and all(value[key] == mirrors[key] for key in changed)
    )


class Interest:
    def __init__(self, link):
        self.link = link
        self.streams = None
        self.background = False
        self.snapshot_open = False

    def wants(self, stream):
        return self.streams is None or (not self.background and stream in self.streams)

    def configure(self, value, *, replay=True):
        if "interest_v1" not in self.link.caps or not isinstance(value, dict):
            return False
        streams = value.get("streams")
        if (
            set(value) != {"version", "streams", "background"}
            or type(value.get("version")) is not int
            or value["version"] != 1
            or type(value.get("background")) is not bool
            or not isinstance(streams, list)
            or len(streams) > len(STREAMS)
            or any(not isinstance(s, str) or s not in STREAMS for s in streams)
            or len(set(streams)) != len(streams)
        ):
            return False
        waking = self.streams is not None and self.background and not value["background"]
        before = {s for s in STREAMS if self.wants(s)}
        self.streams, self.background = frozenset(streams), value["background"]
        entered = {s for s in STREAMS if self.wants(s)} - before
        if replay and (entered or waking):
            self.link.lifecycle.spawn(self.replay(entered, waking=waking), name="orb-interest-replay")
        return True

    async def replay(self, entered, *, waking=False):
        # Re-check after awaits: a fast swipe may already have left the page.
        sessions = self.link.services.sessions
        sessions.refresh_interest(self.link, entered, waking=waking and not self.background)
        for stream in ("home", "nowplaying"):
            provider = getattr(self.link.services, stream, None)
            if stream in entered and self.wants(stream) and stream in self.link.caps and provider:
                await provider.subscribe(self.link)
