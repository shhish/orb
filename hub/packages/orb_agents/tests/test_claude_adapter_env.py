"""The child environment keeps Claude's default sign-in reachable."""

from pathlib import Path

from orb_agents import StateStore
from orb_agents.claude import ClaudeAdapter


def test_default_config_dir_is_not_forced(tmp_path):
    adapter = ClaudeAdapter(StateStore(), env={"PATH": "/usr/bin", "CLAUDECODE": "1"})
    environment = adapter._environment()
    assert "CLAUDE_CONFIG_DIR" not in environment
    assert "CLAUDECODE" not in environment
    assert adapter.config_dir == Path.home() / ".claude"


def test_custom_config_dir_is_passed(tmp_path):
    adapter = ClaudeAdapter(StateStore(), env={"PATH": "/usr/bin"}, config_dir=tmp_path)
    assert adapter._environment()["CLAUDE_CONFIG_DIR"] == str(tmp_path)
