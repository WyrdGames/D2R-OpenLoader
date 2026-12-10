"""The one writer for parity output: it is private, so no write may land in a git work tree."""

from __future__ import annotations

import contextlib
import json
import os
import re
import secrets
import shutil
import tempfile
import time
from collections.abc import Iterator
from pathlib import Path, PureWindowsPath
from typing import IO


RUN_DIR = re.compile(r"\d{8}T\d{6}Z-")


class OutputRefused(ValueError):
    """An output path or path component that must not be written."""


def resolve(path: Path | str) -> Path:
    """path with every symlink followed; refused when that lies inside a git work tree."""
    real = Path(path).resolve()
    for parent in (real, *real.parents):
        if (parent / ".git").exists():
            raise OutputRefused(f"output {path} resolves to {real}, inside the git work tree {parent}")
    return real


def component(name: str) -> str:
    """A name from a config or a case that is appended to an output path: one plain path component."""
    if name == ".." or PureWindowsPath(name).parts != (name,):
        raise OutputRefused(f"{name!r} cannot name an output file or directory")
    return name


def join(root: Path, *names: str) -> Path:
    return root.joinpath(*(component(n) for n in names))


def make_dir(path: Path | str) -> Path:
    real = resolve(path)
    real.mkdir(parents=True, exist_ok=True)
    return real


def new_dir(parent: Path | str) -> Path:
    """A directory no earlier run has written to."""
    stamp = time.strftime("%Y%m%dT%H%M%SZ-", time.gmtime())
    return Path(tempfile.mkdtemp(prefix=stamp, dir=make_dir(parent)))


def remove_runs(parent: Path | str) -> None:
    """Deletes the directories new_dir made under parent, and nothing else."""
    real = resolve(parent)
    if real.is_dir():
        for child in real.iterdir():
            if RUN_DIR.match(child.name) and child.is_dir() and not child.is_symlink():
                shutil.rmtree(child)


def _target(path: Path | str) -> Path:
    real = resolve(path)
    real.parent.mkdir(parents=True, exist_ok=True)
    return real


@contextlib.contextmanager
def replacing(path: Path | str) -> Iterator[IO[str]]:
    """A new text file that takes path's place on success, so an inode another name shares is never written."""
    real = _target(path)
    tmp = real.with_name(f".{secrets.token_hex(8)}.tmp")
    try:
        with tmp.open("x", encoding="utf-8") as fh:
            yield fh
        os.replace(tmp, real)
    finally:
        tmp.unlink(missing_ok=True)


def new_log(path: Path | str) -> IO[bytes]:
    """A new file for a child process to stream into, never an existing inode."""
    real = _target(path)
    real.unlink(missing_ok=True)
    return real.open("xb")


def write_text(path: Path | str, text: str) -> None:
    with replacing(path) as fh:
        fh.write(text)


def write_json(path: Path | str, obj: object) -> None:
    write_text(path, json.dumps(obj, indent=1) + "\n")


def write_jsonl(path: Path | str, records: list[dict]) -> None:
    write_text(path, "".join(json.dumps(r, separators=(",", ":")) + "\n" for r in records))


def remove(path: Path) -> None:
    """Drops an earlier run's output file; a symlink is removed itself, never its target."""
    (resolve(path.parent) / path.name).unlink(missing_ok=True)
