"""Weather on the existing per-link delivery worker, independent of agent cards."""

import asyncio
import logging
import time

from orb_hub.lifecycle import LifecycleSupervisor
from orb_hub.weather import WeatherLocation, WeatherProvider

log = logging.getLogger(__name__)


class WeatherBridge:
    def __init__(self, sessions, location=None, *, provider=None):
        self.sessions = sessions
        self.provider = provider or WeatherProvider(location)
        self._wake = asyncio.Event()
        self._worker = None
        self.lifecycle = LifecycleSupervisor("weather")
        self._logged_errors: dict[tuple[type, str], float] = {}

    def _log_error(self, error: Exception) -> None:
        key = (type(error), str(error))
        now = time.monotonic()
        last = self._logged_errors.get(key, 0.0)
        if now - last >= 300.0:
            self._logged_errors[key] = now
            log.warning("weather worker error (%s)", type(error).__name__, exc_info=error)
        else:
            log.warning("weather worker error (%s) (throttled)", type(error).__name__)

    async def start(self):
        await self.provider.start()
        self.sessions.set_weather_provider(self.snapshot)
        self._worker = self.lifecycle.run(self._run, name="orb-weather")

    async def stop(self):
        await self.lifecycle.stop()
        self._worker = None
        self.sessions.set_weather_provider(None)
        await self.provider.stop()

    def snapshot(self, device_id):
        unit = self.sessions.get_prefs(device_id)["units"]["temperature"]
        return self.provider.snapshot(unit)

    def subscribe(self, link):
        self.sessions.subscribe_weather(link)
        self._wake.set()

    def set_location(self, location: dict | None):
        self.provider.set_location(WeatherLocation(**location) if location else None)
        # Publish loading/off before awaiting a remote request, so clearing the
        # setting cannot leave the previous city's reading visible.
        self.publish()
        self._wake.set()

    def publish(self):
        self.sessions.publish_weather()

    async def _run(self):
        backoff = 1.0
        while True:
            self._wake.clear()
            units = ()
            try:
                units = self.sessions.weather_units()
                await self.provider.tick(units)
                self.publish()
                backoff = 1.0
            except asyncio.CancelledError:
                raise
            except Exception as error:  # noqa: BLE001 - worker boundary prevents local error from terminating loop
                self._log_error(error)
                self.provider.mark_failed(units if units else ("C", "F"))
                try:
                    self.publish()
                except Exception as pub_error:  # noqa: BLE001
                    log.debug("failed publishing weather failure state: %s", pub_error)
                await asyncio.sleep(backoff)
                backoff = min(backoff * 2, 60.0)
                continue
            try:
                async with asyncio.timeout(1):
                    await self._wake.wait()
            except TimeoutError:
                pass
