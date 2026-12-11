#!/usr/bin/env python3
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "scripts"))

from fntech2_meta import base_metadata  # noqa: E402


def main() -> int:
    print(base_metadata()["version"])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
