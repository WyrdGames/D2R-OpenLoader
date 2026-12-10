"""The one writer for parity output: it is private, so no write may land in a git work tree."""

from __future__ import annotations

import json
import tempfile
import time
from pathlib import Path, PureWindowsPath
from typing import IO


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


def open_file(path: Path | str, mode: str = "w") -> IO:
    real = resolve(path)
    real.parent.mkdir(parents=True, exist_ok=True)
    return real.open(mode, encoding=None if "b" in mode else "utf-8")


def write_text(path: Path | str, text: str) -> None:
    with open_file(path) as fh:
        fh.write(text)


def write_json(path: Path | str, obj: object) -> None:
    write_text(path, json.dumps(obj, indent=1) + "\n")


def write_jsonl(path: Path | str, records: list[dict]) -> None:
    write_text(path, "".join(json.dumps(r, separators=(",", ":")) + "\n" for r in records))


def remove(path: Path) -> None:
    """Drops an earlier run's output file; a symlink is removed itself, never its target."""
    (resolve(path.parent) / path.name).unlink(missing_ok=True)
