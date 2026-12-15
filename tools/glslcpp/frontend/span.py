"""Immutable normalized-source locations used by the semantic frontier."""

from __future__ import annotations

import bisect
import functools
from dataclasses import dataclass


@dataclass(frozen=True, slots=True)
class SourceSpan:
    program_key: str
    start: int
    end: int
    start_line: int
    start_column: int
    end_line: int
    end_column: int


@functools.lru_cache(maxsize=32)
def _newline_offsets(source: str) -> tuple[int, ...]:
    """Newline positions, indexed once per distinct source text."""
    return tuple(index for index, character in enumerate(source) if character == "\n")


def _line_column(offsets: tuple[int, ...], index: int) -> tuple[int, int]:
    line = bisect.bisect_left(offsets, index) + 1
    previous = offsets[line - 2] if line > 1 else -1
    return line, index - previous


def span_at(program_key: str, source: str, start: int = 0, end: int | None = None) -> SourceSpan:
    """Return a normalized-source span, clamped to the supplied source."""
    end = len(source) if end is None else max(start, min(end, len(source)))
    start = max(0, min(start, len(source)))
    offsets = _newline_offsets(source)
    start_line, start_column = _line_column(offsets, start)
    end_line, end_column = _line_column(offsets, end)
    return SourceSpan(
        program_key, start, end,
        start_line, start_column,
        end_line, end_column,
    )
