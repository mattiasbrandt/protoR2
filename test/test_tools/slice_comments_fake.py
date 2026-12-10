"""The one in-memory stand-in for GitHub's issue comments (#612).

tools/slice_comments.py reaches GitHub through one adapter with two verbs:
list an issue's comments, and PATCH a comment. FakeGitHub answers both from
memory, and install() puts it behind slice_comments.github(), the seam every
tool's comment reads and edits go through: make_brief, epic_slice,
accept_slice --log and wait_worker are all tested against this one fake.

It also fails on request, in the four ways the edit path has to tell apart:
a list that fails, a PATCH that fails, a PATCH that answers OK but writes
nothing, and a read-back that fails after a PATCH went through.
"""

from __future__ import annotations

import sys
from pathlib import Path
from typing import Callable
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import slice_comments  # noqa: E402

UPDATED_AT = "2026-12-10T12:00:00Z"


class FakeGitHub:
    """Issues' comments in memory, oldest first, and every PATCH made."""

    def __init__(self):
        self._issues: dict[int, list[slice_comments.Comment]] = {}
        self._next_id = 100
        self.patches: list[tuple[int, str]] = []
        self.reads = 0
        # Called with the read's number (1-based) before each list answers:
        # a test changes the store there, the way a worker edits its comment
        # between two of the waiter's reads.
        self.on_read: Callable[[int], None] | None = None
        # The read's number -> fail it. A PATCH that fails, or answers OK and
        # writes nothing (a bad write that still returned 200).
        self.fail_read: Callable[[int], bool] | None = None
        self.fail_patch = False
        self.drop_patches = False

    def install(self, test) -> "FakeGitHub":
        """Answer slice_comments.github() for the rest of `test`."""
        patcher = mock.patch.object(slice_comments, "github", lambda: self)
        patcher.start()
        test.addCleanup(patcher.stop)
        return self

    def add(self, issue: int, body: str, updated_at: str = UPDATED_AT) -> int:
        """Post a comment on `issue`; returns its id."""
        self._next_id += 1
        self._issues.setdefault(issue, []).append(
            slice_comments.Comment(self._next_id, body, updated_at))
        return self._next_id

    def body(self, comment_id: int) -> str:
        return self._find(comment_id)[1].body

    def set_body(self, comment_id: int, body: str, updated_at: str | None = None) -> None:
        """Edit a comment as someone other than the tool under test would."""
        comments, old = self._find(comment_id)
        comments[comments.index(old)] = slice_comments.Comment(
            comment_id, body, updated_at or old.updated_at)

    def bodies(self, issue: int) -> list[str]:
        return [c.body for c in self._issues.get(issue, [])]

    def _find(self, comment_id: int):
        for comments in self._issues.values():
            for comment in comments:
                if comment.id == comment_id:
                    return comments, comment
        raise KeyError(comment_id)

    # --- the adapter's two verbs ---------------------------------------------

    def comments(self, issue: int) -> list[slice_comments.Comment]:
        self.reads += 1
        if self.on_read is not None:
            self.on_read(self.reads)
        if self.fail_read is not None and self.fail_read(self.reads):
            raise slice_comments.GitHubError(f"listing the comments of #{issue} failed: HTTP 502")
        return list(self._issues.get(issue, []))

    def patch(self, comment_id: int, body: str) -> None:
        if self.fail_patch:
            raise slice_comments.GitHubError(f"PATCH of comment {comment_id} failed: HTTP 403")
        self.patches.append((comment_id, body))
        if not self.drop_patches:
            self.set_body(comment_id, body)
