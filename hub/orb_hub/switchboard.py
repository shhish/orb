"""Calls to the Mac's shared tools as the Orb's own Switchboard client."""

import asyncio
import contextlib
import json
from pathlib import Path


class SwitchboardError(Exception):
    """The outcome or code only: tool messages can carry the owner's text."""


class Switchboard:
    def __init__(self, executable=None, *, client="orb", timeout=20):
        # launchd's PATH has no ~/.local/bin.
        self.executable = executable or str(Path.home() / ".local" / "bin" / "sb")
        self.client = client
        self.timeout = timeout

    async def call(self, tool, params):
        try:
            process = await asyncio.create_subprocess_exec(
                self.executable,
                "--client",
                self.client,
                "call",
                tool,
                "--json",
                json.dumps(params),
                stdin=asyncio.subprocess.DEVNULL,
                stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.DEVNULL,
            )
        except OSError as exc:
            raise SwitchboardError("missing") from exc
        try:
            async with asyncio.timeout(self.timeout):
                output, _ = await process.communicate()
        except TimeoutError as exc:
            raise SwitchboardError("timeout") from exc
        finally:
            if process.returncode is None:
                with contextlib.suppress(ProcessLookupError):
                    process.kill()
                await process.wait()
        try:
            result = json.loads(output)
        except ValueError as exc:
            raise SwitchboardError("unreadable") from exc
        # Success has many words ("ok", "queued", "already_done"); failure always carries an error.
        if (
            not isinstance(result, dict)
            or result.get("error")
            or result.get("status") in {"error", "approval_required"}
        ):
            error = result.get("error") if isinstance(result, dict) else None
            code = error.get("code") if isinstance(error, dict) else None
            raise SwitchboardError(str(code or "refused")[:40])
        return result
